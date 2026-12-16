// remote_fs.h - GUI 用的远端文件系统 + 机器状态采样
//
// 为什么单独开一条 SSH 连接：
//   SshShell 的读线程靠 8~20ms 轮询通道，SFTP 的大目录列举/传输会长时间占用
//   libssh2 会话，如果共用一条连接，终端会出现明显的输入/输出卡顿。这里所有
//   libssh2 调用都跑在自己的工作线程上，终端完全不受影响。
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <libssh2_sftp.h>

#include "protected_secret.h"
#include "operation_cancel.h"
#include "reconnect.h"
#include "ssh_session.h"

namespace rshell {

class SftpClient;
struct DownloadCheckpoint;

// 列目录得到的一项
struct RemoteEntry {
    std::string name;
    std::string path;  // 完整路径
    std::uint64_t size = 0;
    unsigned int mode = 0;
    std::int64_t mtime = 0;

    bool isDir() const;
    bool isLink() const;
    bool isFile() const;
};

// 底部状态栏展示的远端指标（Linux 系数据最全，其它系统可能只有部分）
struct RemoteStats {
    bool valid = false;
    std::string host;
    std::string os;
    int cores = 0;
    double load1 = 0.0;
    double load5 = 0.0;
    double load15 = 0.0;
    double cpuPercent = -1.0;  // 负值表示这次算不出来
    std::uint64_t memTotalKb = 0;
    std::uint64_t memAvailKb = 0;
    std::uint64_t diskTotalKb = 0;
    std::uint64_t diskUsedKb = 0;
    std::uint64_t uptimeSec = 0;
    int latencyMs = -1;  // 采样命令的往返耗时
    std::string error;
};

enum class FsEventKind {
    Ready,     // 独立连接已就绪（canWrite 表示 SFTP 可用）
    Reconnecting, // 保留队列，等待独立连接恢复
    Failed,    // 连接失败，message 是原因
    Listing,   // 列目录结果
    Started,   // 一项传输开始：path 是远端路径，total 是总字节，message 是文件名
    Progress,  // 传输进度：path 是远端路径，bytes/total 是已传输/总字节
    Done,      // 单个操作成功，message 是给人看的说明
    Cancelled, // 下载被用户取消
    Error,     // 操作失败，message 是原因
};

struct FsEvent {
    FsEventKind kind = FsEventKind::Error;
    std::string path;
    std::string message;
    std::uint64_t bytes = 0;  // Progress：已传输字节
    std::uint64_t total = 0;  // Started/Progress：总字节（0 表示未知）
    std::string localPath;     // 本地源或目标，供重试使用
    std::string currentFile;   // 文件夹中正在处理的条目
    std::uint64_t filesDone = 0;
    std::uint64_t filesSkipped = 0;
    bool directory = false;
    bool queued = false;
    bool outcomeUnknown = false; // 已发出写请求，断线后不能确定远端结果
    // 方向：true 表示上传。上传和下载可能并发（同一远端路径也有可能出现），
    // UI 侧按 path + 方向两项匹配任务，避免进度写到别的条目上。
    bool upload = false;
    // 取消开关同时标识一次传输，避免同路径任务的事件混淆。
    std::shared_ptr<std::atomic<bool>> cancel;
    std::vector<RemoteEntry> entries;
    std::uint64_t requestId = 0;
};

struct RemoteFsCallbacks {
    // 排队通知在调用线程触发，其余通常在工作线程；GUI 侧统一 PostMessage 回 UI。
    std::function<void(const FsEvent&)> onEvent;
    std::function<void(const RemoteStats&)> onStats;
    // 冲突时返回 true 跳过当前文件，false 取消整个文件夹传输。
    std::function<bool(const std::string&)> onConflict;
};

class RemoteFs {
public:
    RemoteFs();
    ~RemoteFs();

    RemoteFs(const RemoteFs&) = delete;
    RemoteFs& operator=(const RemoteFs&) = delete;

    void setCallbacks(RemoteFsCallbacks callbacks);
    // 采样周期（秒），0 表示不采样
    void setSampleInterval(int seconds) { sampleInterval_ = seconds; }
    // SFTP 子系统起不来时的重开节奏（毫秒）；默认取 ReconnectPolicy
    void setSftpRetryDelayMs(int ms) { sftpRetryDelayMs_ = ms; }

    // 建立独立连接；之前若在运行会先停掉
    void start(const ConnectionOptions& options);
    // 可从 UI 线程请求停止；libssh2 清理仍由工作线程执行。
    void requestStop();
    void stop();

    bool running() const { return running_.load(); }
    bool ready() const { return ready_.load(); }
    bool sftpReady() const { return sftpReady_.load(); }

    // 以下都是异步入队，结果通过 onEvent 返回
    void listDir(const std::string& path, std::uint64_t requestId = 0);
    void mkdir(const std::string& path);
    // 新建空文件；同名文件已存在时失败，不覆盖原文件
    void createFile(const std::string& path);
    void remove(const std::string& path, bool isDir);
    void rename(const std::string& from, const std::string& to);
    // cancel 非空时，每块数据前检查；中断后保留半截文件供显式续传。
    void download(const std::string& remotePath, const std::string& localPath,
                  std::shared_ptr<std::atomic<bool>> cancel = nullptr, bool resume = false);
    void upload(const std::string& localPath, const std::string& remotePath,
                std::shared_ptr<std::atomic<bool>> cancel = nullptr, bool resume = false);
    void uploadDirectory(const std::string& localPath, const std::string& remotePath,
                         std::shared_ptr<std::atomic<bool>> cancel, bool resume);
    void downloadDirectory(const std::string& remotePath, const std::string& localPath,
                           std::shared_ptr<std::atomic<bool>> cancel, bool resume);
    void sampleNow();

    // ---- 拖动下载用的按需读取 ----
    // 拖动时不在本地落临时文件：资源管理器在目的目录建好文件后按块向 IStream 要数据，
    // 这里把每次「读一块」调度到文件线程执行（libssh2 会话只能有一个线程碰）。
    class Reader {
    public:
        ~Reader();
        Reader(const Reader&) = delete;
        Reader& operator=(const Reader&) = delete;

        // 顺序读：返回读到的字节数，0 表示读完或出错（出错时 error 非空）
        std::size_t read(char* buffer, std::size_t capacity, std::string* error);
        // 提前关掉远端句柄（取消时用）
        void close();
        std::uint64_t size() const;

    private:
        friend class RemoteFs;
        // 句柄等可变状态单独放在堆上：读取任务排进队列后即使调用方超时返回、
        // Reader 被销毁，排队的任务仍然只碰这块共享状态，不会踩到悬空对象。
        struct State;
        Reader(RemoteFs& fs, std::string path);
        bool open(std::string* error);

        RemoteFs& fs_;
        std::shared_ptr<State> state_;
    };

    // 打开一个远端文件准备按需读；失败返回 nullptr 并写入 error
    std::shared_ptr<Reader> openReader(const std::string& remotePath, std::string* error);

    // ---- AI 工具用的同步接口 ----
    // 全部排进文件线程执行并等待结果；失败时 error 非空。
    // 这些方法可能从 AI 工作线程调用，与面板操作共用同一条连接。
    struct ExecOutcome {
        bool ok = false;  // 命令是否跑完（不代表退出码为 0）
        int exitCode = -1;
        std::string output;
        bool truncated = false;
        std::string error;
    };
    ExecOutcome execSync(const std::string& command, int timeoutMs, std::size_t maxOutputBytes,
                         const CancelCheck& shouldCancel = {});
    bool readFileSync(const std::string& path, std::size_t maxBytes, std::string& out,
                      bool& truncated, std::string& error, const CancelCheck& shouldCancel = {});
    bool writeFileSync(const std::string& path, const std::string& content, std::string& error,
                       const CancelCheck& shouldCancel = {});
    bool listDirSync(const std::string& path, std::vector<RemoteEntry>& out, std::string& error,
                     const CancelCheck& shouldCancel = {});
    // 建目录（含上级），目录已存在也算成功。只走 SFTP，不碰 libssh2 会话，
    // 所以可以在后台线程里和界面同时用（会话历史保存要用）。
    bool mkdirSync(const std::string& path, std::string& error, const CancelCheck& shouldCancel = {});
    // SFTP 单文件传输（同步）：本机 ↔ 远端。走 SFTP 数据通道，内容不经过模型。
    // bytes 回填实际传输字节数；上传中断且已发出写请求时 error 提示结果未知。
    bool uploadFileSync(const std::string& localPath, const std::string& remotePath,
                        std::uint64_t& bytes, std::string& error, int timeoutMs,
                        const CancelCheck& shouldCancel = {});
    bool downloadFileSync(const std::string& remotePath, const std::string& localPath,
                          std::uint64_t& bytes, std::string& error, int timeoutMs,
                          const CancelCheck& shouldCancel = {});
    // 连接时解析出的家目录（SFTP realpath），不可用时为空
    std::string homePath() const;

private:
    friend struct RemoteFsTestAccess;
    using Task = std::function<void()>;

    void post(Task task, bool transfer = false, bool first = false);
    // 超时/取消后尚未开始的任务不会执行；已开始的 IO 通过作用域查询共享取消状态。
    bool runSync(Task task, int timeoutMs = 20000, const CancelCheck& shouldCancel = {},
                 const std::function<bool()>& canRetry = {});
    void queueListing(const std::string& path, std::uint64_t requestId,
                      std::uint64_t generation, bool retry);
    void queueDownload(const std::string& remotePath, const std::string& localPath,
                       const std::shared_ptr<std::atomic<bool>>& cancel, bool resume,
                       std::shared_ptr<DownloadCheckpoint> checkpoint, bool retry);
    void queueUpload(const std::string& localPath, const std::string& remotePath,
                     const std::shared_ptr<std::atomic<bool>>& cancel, bool resume, bool retry);
    void workerLoop();
    std::string connectChannel();
    void closeChannel();
    // SSH 那条还活着、只是 SFTP 子系统没起来：在同一个会话上重开 SFTP
    bool reopenSftp();
    bool transportLost() const;
    void executeTask(Task task);
    // Called only at a quiescent SFTP boundary, on the connection's worker.
    void serviceInteractions();
    void sampleIfDue();
    void runSample();
    // 在自有连接上执行命令并抓取 stdout（不碰进程的 stdout）
    bool execCapture(const std::string& command, std::string& out, int timeoutMs, int* latencyMs,
                     int* exitCode = nullptr, std::size_t maxOutputBytes = 0,
                     bool* truncated = nullptr, std::string* error = nullptr,
                     bool* commandSent = nullptr);

    RemoteFsCallbacks callbacks_;
    std::thread worker_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<Task> tasks_;
    std::deque<Task> transferTasks_;
    bool servicingInteractions_ = false;
    bool transportLost_ = false;
    std::uint64_t channelGeneration_ = 0; // 远端句柄只属于创建它的连接
    std::chrono::steady_clock::time_point nextSample_{};
    // SFTP 子系统下次重开的时刻；SFTP 就绪时是空值
    std::chrono::steady_clock::time_point sftpRetryAt_{};
    int sftpRetryDelayMs_ = ReconnectPolicy::sftpRetryDelayMs;

    std::unique_ptr<SshSession> session_;
    std::unique_ptr<SftpClient> sftp_;
    ConnectionOptions options_;   // 非敏感字段（host/port/user/keyPath/timeout）
    ProtectedSecret password_;    // 登录密码只以密文形式留在这里
    ProtectedSecret keyPassphrase_;  // 私钥口令同理，建连时才 reveal

    std::atomic<bool> running_{false};
    std::atomic<bool> ready_{false};
    std::atomic<bool> sftpReady_{false};
    std::atomic<bool> recovering_{false};
    std::atomic<bool> statsPending_{false};
    std::atomic<std::uint64_t> listingGeneration_{0};
    std::atomic<int> sampleInterval_{5};
    std::string homePath_;  // 连接时 SFTP 解析出的家目录（会话历史拼路径用）
};

}  // namespace rshell

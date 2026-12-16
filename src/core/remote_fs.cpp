// remote_fs.cpp
#include "remote_fs.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <libssh2_sftp.h>

#ifdef _WIN32
#include <winsock2.h>
#else
#include <sys/socket.h>
#endif

#include "credential_store.h"
#include "reconnect.h"
#include "secret.h"
#include "sftp_client.h"
#include "util.h"

namespace rshell {

namespace {

// 采样脚本：只用 POSIX sh 支持的语法，尽量兼容 busybox / dash。
// ##X 是分段标记，解析时按标记切块；两次读 /proc/stat 用来算 CPU 占用率。
const char* kSampleScript =
    "LC_ALL=C\n"
    "echo '##HOST'; hostname 2>/dev/null || uname -n 2>/dev/null\n"
    "echo '##OS'; (sed -n 's/^PRETTY_NAME=\"\\{0,1\\}\\(.*\\)\"\\{0,1\\}$/\\1/p' /etc/os-release "
    "2>/dev/null | head -n 1) || uname -sr 2>/dev/null\n"
    "echo '##UP'; cut -d. -f1 /proc/uptime 2>/dev/null\n"
    "echo '##LOAD'; cut -d' ' -f1-3 /proc/loadavg 2>/dev/null\n"
    "echo '##CORES'; (nproc 2>/dev/null || grep -c '^processor' /proc/cpuinfo 2>/dev/null)\n"
    "echo '##CPU'; grep '^cpu ' /proc/stat 2>/dev/null\n"
    "sleep 0.3\n"
    "echo '##CPU2'; grep '^cpu ' /proc/stat 2>/dev/null\n"
    "echo '##MEM'; grep -E '^(MemTotal|MemAvailable|MemFree):' /proc/meminfo 2>/dev/null\n"
    "echo '##DISK'; df -kP / 2>/dev/null | tail -n 1\n"
    "echo '##END'\n";

std::vector<std::string> splitLines(const std::string& text) {
    std::vector<std::string> lines;
    std::string current;
    for (char ch : text) {
        if (ch == '\n') {
            if (!current.empty() && current.back() == '\r') current.pop_back();
            lines.push_back(current);
            current.clear();
        } else {
            current.push_back(ch);
        }
    }
    if (!current.empty()) lines.push_back(current);
    return lines;
}

// 只接受纯十进制、且不溢出的字段——和 `in >> std::uint64_t` 在第一个读不了的
// 字段上置 failbit、于是 while 停下来的行为一致
bool fieldToU64(const std::string& token, std::uint64_t& out) {
    if (token.empty()) return false;
    for (char ch : token) {
        if (ch < '0' || ch > '9') return false;
    }
    errno = 0;
    const unsigned long long value = std::strtoull(token.c_str(), nullptr, 10);
    if (errno == ERANGE) return false;
    out = static_cast<std::uint64_t>(value);
    return true;
}

// /proc/stat 的 cpu 行：cpu user nice system idle iowait irq softirq steal ...
bool parseCpuLine(const std::string& line, std::uint64_t& idleTicks, std::uint64_t& totalTicks) {
    const std::vector<std::string> words = splitFields(line);
    if (words.empty() || words[0] != "cpu") return false;
    std::vector<std::uint64_t> fields;
    for (std::size_t i = 1; i < words.size(); ++i) {
        std::uint64_t value = 0;
        if (!fieldToU64(words[i], value)) break;
        fields.push_back(value);
    }
    if (fields.size() < 4) return false;
    totalTicks = 0;
    for (std::uint64_t v : fields) totalTicks += v;
    idleTicks = fields[3] + (fields.size() > 4 ? fields[4] : 0);  // idle + iowait
    return true;
}

}  // namespace

bool RemoteEntry::isDir() const { return (mode & LIBSSH2_SFTP_S_IFMT) == LIBSSH2_SFTP_S_IFDIR; }
bool RemoteEntry::isLink() const { return (mode & LIBSSH2_SFTP_S_IFMT) == LIBSSH2_SFTP_S_IFLNK; }
bool RemoteEntry::isFile() const { return (mode & LIBSSH2_SFTP_S_IFMT) == LIBSSH2_SFTP_S_IFREG; }

RemoteFs::RemoteFs() = default;

RemoteFs::~RemoteFs() { stop(); }

void RemoteFs::setCallbacks(RemoteFsCallbacks callbacks) { callbacks_ = std::move(callbacks); }

void RemoteFs::post(Task task, bool transfer, bool first) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_.load()) return;
        auto& queue = transfer ? transferTasks_ : tasks_;
        if (first) queue.push_front(std::move(task));
        else queue.push_back(std::move(task));
    }
    cv_.notify_one();
}

// 外部线程只入队并等待；libssh2 会话始终由文件线程独占。
bool RemoteFs::runSync(Task task, int timeoutMs, const CancelCheck& shouldCancel,
                       const std::function<bool()>& canRetry) {
    if (!running_.load() || (shouldCancel && shouldCancel())) return false;
    using Clock = std::chrono::steady_clock;
    struct Job {
        std::mutex mutex;
        std::condition_variable cv;
        bool done = false;
        std::atomic<bool> abandoned{false};
        bool started = false;
        bool retry = false;
        bool waitedForRecovery = false;
        Clock::time_point deadline;
        CancelCheck shouldCancel;
    };
    const auto timeout = std::chrono::milliseconds(std::max(timeoutMs, 1));
    const auto recoveryDeadline = Clock::now() + std::chrono::minutes(2);
    // 只重做一次明确可重试的任务；排队等待连接与实际 IO 各有自己的时限。
    for (int attempt = 0; attempt < 2 && running_.load(); ++attempt) {
        auto job = std::make_shared<Job>();
        job->deadline = Clock::now() + timeout;
        job->waitedForRecovery = recovering_.load() || attempt > 0;
        job->shouldCancel = shouldCancel;
        post([this, job, task, timeout, recoveryDeadline, retry = attempt == 0 ? canRetry : nullptr]() {
            {
                std::lock_guard<std::mutex> lock(job->mutex);
                if (job->abandoned || !running_.load() ||
                    Clock::now() >= (job->waitedForRecovery ? recoveryDeadline : job->deadline) ||
                    (job->shouldCancel && job->shouldCancel())) {
                    job->abandoned = true;
                    job->done = true;
                    job->cv.notify_all();
                    return;
                }
                if (job->waitedForRecovery) job->deadline = Clock::now() + timeout;
                job->started = true;
            }
            OperationCancelScope cancellation([job]() {
                return job->abandoned.load() || Clock::now() >= job->deadline;
            });
            try {
                if (task) task();
            } catch (...) {
                // 被取消或清理失败时也要唤醒调用者。
            }
            {
                std::lock_guard<std::mutex> lock(job->mutex);
                job->retry = !job->abandoned.load() && retry && transportLost() && retry();
                job->done = true;
            }
            job->cv.notify_all();
        });
        std::unique_lock<std::mutex> lock(job->mutex);
        while (!job->done && running_.load() && !(shouldCancel && shouldCancel())) {
            if (!job->started && recovering_.load()) job->waitedForRecovery = true;
            const auto deadline = !job->started && job->waitedForRecovery ? recoveryDeadline : job->deadline;
            if (Clock::now() >= deadline) break;
            job->cv.wait_until(lock, std::min(deadline, Clock::now() + std::chrono::milliseconds(50)));
        }
        const bool finished = job->done && !job->abandoned;
        if (!finished) job->abandoned = true;
        job->shouldCancel = {};
        if (!finished || !job->retry) return finished;
    }
    return false;
}

void RemoteFs::start(const ConnectionOptions& options) {
    stop();

    options_ = options;
    // 口令单独以密文保存；options_ 里只留 host/port/user/keyPath 这类非敏感字段
    password_.assignUtf8(options_.password);
    wipeString(options_.password);
    keyPassphrase_.assignUtf8(options_.keyPassphrase);
    wipeString(options_.keyPassphrase);
    // 建连超时压短一点：断开时 worker 最多等这么久
    if (options_.timeoutSec > 10 || options_.timeoutSec <= 0) options_.timeoutSec = 10;
    ready_ = false;
    sftpReady_ = false;
    recovering_ = true;
    sftpRetryAt_ = {};
    {
        std::lock_guard<std::mutex> lock(mutex_);
        homePath_.clear();
        running_ = true;
    }
    worker_ = std::thread([this]() { workerLoop(); });
}

void RemoteFs::requestStop() {
    running_ = false;
    ++listingGeneration_;
    cv_.notify_all();
}

void RemoteFs::stop() {
    requestStop();
    if (worker_.joinable()) worker_.join();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        tasks_.clear();
        transferTasks_.clear();
    }
    statsPending_ = false;
    password_.clear();  // 断开后不再需要这两份口令
    keyPassphrase_.clear();
}

void RemoteFs::listDir(const std::string& path, std::uint64_t requestId) {
    queueListing(path, requestId, ++listingGeneration_, true);
}

void RemoteFs::queueListing(const std::string& path, std::uint64_t requestId,
                            std::uint64_t generation, bool retry) {
    post([this, path, requestId, generation, retry]() {
        if (generation != listingGeneration_.load()) return;
        FsEvent event;
        event.kind = FsEventKind::Listing;
        event.path = path;
        event.requestId = requestId;
        if (!sftp_) {
            event.kind = FsEventKind::Error;
            event.message = "SFTP 尚未就绪";
            if (generation == listingGeneration_.load() && callbacks_.onEvent) callbacks_.onEvent(event);
            return;
        }
        try {
            std::vector<RemoteEntry> entries;
            for (const SftpEntry& item : sftp_->listDir(path)) {
                RemoteEntry e;
                e.name = item.name;
                e.path = item.path.empty() ? remoteJoin(path, item.name) : item.path;
                e.size = item.size;
                e.mode = item.mode;
                e.mtime = item.mtime;
                entries.push_back(std::move(e));
            }
            // 目录在前，其余按名字排序（不区分大小写）
            std::sort(entries.begin(), entries.end(),
                      [](const RemoteEntry& a, const RemoteEntry& b) {
                          if (a.isDir() != b.isDir()) return a.isDir();
                          return toLower(a.name) < toLower(b.name);
                      });
            event.entries = std::move(entries);
        } catch (const std::exception& ex) {
            if (retry && transportLost() && running_.load()) {
                queueListing(path, requestId, generation, false);
                return;
            }
            event.kind = FsEventKind::Error;
            event.message = ex.what();
        }
        if (generation == listingGeneration_.load() && callbacks_.onEvent) callbacks_.onEvent(event);
    });
}

void RemoteFs::mkdir(const std::string& path) {
    post([this, path]() {
        FsEvent event;
        event.kind = FsEventKind::Done;
        event.path = path;
        try {
            if (!sftp_) throw Error("SFTP 尚未就绪");
            sftp_->mkdir(path, 0755);
            event.message = "已创建 " + remoteBaseName(path);
        } catch (const std::exception& ex) {
            event.kind = FsEventKind::Error;
            event.message = ex.what();
        }
        if (callbacks_.onEvent) callbacks_.onEvent(event);
    });
}

void RemoteFs::createFile(const std::string& path) {
    post([this, path]() {
        FsEvent event;
        event.kind = FsEventKind::Done;
        event.path = path;
        try {
            if (!sftp_) throw Error("SFTP 尚未就绪");
            // 新建只允许创建不存在的路径，避免手滑覆盖远端已有文件
            if (sftp_->exists(path)) throw Error("同名文件已存在：" + remoteBaseName(path));
            sftp_->writeFileContent(path, std::string());
            event.message = "已创建 " + remoteBaseName(path);
        } catch (const std::exception& ex) {
            event.kind = FsEventKind::Error;
            event.message = std::string("新建文件失败：") + ex.what();
        }
        if (callbacks_.onEvent) callbacks_.onEvent(event);
    });
}

void RemoteFs::remove(const std::string& path, bool isDir) {
    post([this, path, isDir]() {
        FsEvent event;
        event.kind = FsEventKind::Done;
        event.path = path;
        try {
            if (!sftp_) throw Error("SFTP 尚未就绪");
            if (isDir)
                sftp_->rmdir(path);
            else
                sftp_->removeFile(path);
            event.message = "已删除 " + remoteBaseName(path);
        } catch (const std::exception& ex) {
            event.kind = FsEventKind::Error;
            event.message = ex.what();
        }
        if (callbacks_.onEvent) callbacks_.onEvent(event);
    });
}

void RemoteFs::rename(const std::string& from, const std::string& to) {
    post([this, from, to]() {
        FsEvent event;
        event.kind = FsEventKind::Done;
        event.path = to;
        try {
            if (!sftp_) throw Error("SFTP 尚未就绪");
            sftp_->rename(from, to);
            event.message = "已重命名为 " + remoteBaseName(to);
        } catch (const std::exception& ex) {
            event.kind = FsEventKind::Error;
            event.message = ex.what();
        }
        if (callbacks_.onEvent) callbacks_.onEvent(event);
    });
}

void RemoteFs::download(const std::string& remotePath, const std::string& localPath,
                        std::shared_ptr<std::atomic<bool>> cancel, bool resume) {
    if (!cancel) cancel = std::make_shared<std::atomic<bool>>(false);
    queueDownload(remotePath, localPath, cancel, resume, std::make_shared<DownloadCheckpoint>(), true);
}

void RemoteFs::queueDownload(const std::string& remotePath, const std::string& localPath,
                             const std::shared_ptr<std::atomic<bool>>& cancel, bool resume,
                             std::shared_ptr<DownloadCheckpoint> checkpoint, bool retry) {
    post([this, remotePath, localPath, cancel, resume, checkpoint = std::move(checkpoint), retry]() {
        FsEvent started; started.kind = FsEventKind::Started; started.path = remotePath;
        started.localPath = localPath; started.cancel = cancel; started.message = remoteBaseName(remotePath);
        if (callbacks_.onEvent) callbacks_.onEvent(started);
        FsEvent event;
        event.kind = FsEventKind::Done;
        event.path = remotePath;
        bool cancelled = false;
        try {
            if (cancel && cancel->load()) throw Error("传输已取消");
            if (!sftp_) throw Error("SFTP 尚未就绪");
            TransferOptions options;
            options.showProgress = false;
            options.resume = resume;
            options.onYield = [this]() { serviceInteractions(); };
            // 每 ~100ms 把已传输字节数抛回 UI 线程，供进度条使用
            options.onProgress = [this, remotePath, cancel](std::uint64_t done, std::uint64_t total) {
                FsEvent progress;
                progress.kind = FsEventKind::Progress;
                progress.path = remotePath;
                progress.bytes = done;
                progress.total = total;
                progress.cancel = cancel;
                if (callbacks_.onEvent) callbacks_.onEvent(progress);
            };
            if (cancel) {
                options.cancelled = [cancel]() { return cancel->load(); };
            }
            const TransferResult result = sftp_->download(remotePath, localPath, options, checkpoint.get());
            event.message =
                "已下载 " + remoteBaseName(remotePath) + "（" + formatBytes(result.bytes) + "）";
        } catch (const std::exception& ex) {
            // 保留半截文件，用户可以显式选择续传。
            cancelled = cancel && cancel->load();
            if (!cancelled && retry && running_.load() && transportLost() &&
                (checkpoint->local.empty() || checkpoint->valid)) {
                started.queued = true;
                if (callbacks_.onEvent) callbacks_.onEvent(started);
                queueDownload(remotePath, localPath, cancel, resume, checkpoint, false);
                return;
            }
            event.kind = cancelled ? FsEventKind::Cancelled : FsEventKind::Error;
            event.message = cancelled ? ("已取消下载 " + remoteBaseName(remotePath))
                                      : std::string("下载失败：") + ex.what();
        }
        event.cancel = cancel;
        if (callbacks_.onEvent) callbacks_.onEvent(event);
    }, true, !retry);
}

// ---------------------------------------------------------------- 拖动下载：按需读

struct RemoteFs::Reader::State {
    std::string path;
    LIBSSH2_SFTP_HANDLE* handle = nullptr;  // 只在文件线程上访问
    std::uint64_t size = 0;
    std::uint64_t generation = 0;
    std::atomic<bool> opened{false};
    std::atomic<bool> exhausted{false};
    std::atomic<bool> closed{false};
};

RemoteFs::Reader::Reader(RemoteFs& fs, std::string path)
    : fs_(fs), state_(std::make_shared<State>()) {
    state_->path = std::move(path);
}

RemoteFs::Reader::~Reader() { close(); }

std::uint64_t RemoteFs::Reader::size() const { return state_ ? state_->size : 0; }

bool RemoteFs::Reader::open(std::string* error) {
    struct Job {
        std::shared_ptr<State> state;
        std::string error;
    };
    auto job = std::make_shared<Job>();
    job->state = state_;
    RemoteFs* fs = &fs_;
    const bool done = fs->runSync([job, fs]() {
        auto& st = *job->state;
        try {
            if (!fs->sftp_) throw Error("SFTP 尚未就绪");
            std::uint64_t size = 0;
            st.handle = fs->sftp_->openReadHandle(st.path, size);
            st.size = size;
            st.generation = fs->channelGeneration_;
            st.opened = true;
            // The synchronous caller may already have timed out and destroyed
            // its Reader while OPEN was finishing on this worker.
            if (st.closed.load()) {
                st.opened = false;
                fs->sftp_->closeReadHandle(st.handle);
                st.handle = nullptr;
                job->error = "远端文件已关闭";
            }
        } catch (const std::exception& ex) {
            job->error = ex.what();
        }
    });
    if (!done) {
        if (error) *error = "等待文件通道超时";
        return false;
    }
    if (!job->error.empty()) {
        if (error) *error = job->error;
        return false;
    }
    return true;
}

std::size_t RemoteFs::Reader::read(char* buffer, std::size_t capacity, std::string* error) {
    if (error) error->clear();
    if (!state_ || !buffer || capacity == 0) return 0;
    if (state_->exhausted || state_->closed) return 0;

    struct Job {
        std::shared_ptr<State> state;
        std::vector<char> data;  // 数据先落在任务自己身上，超时返回也不会写坏调用方的缓冲区
        std::size_t got = 0;
        std::string error;
    };
    auto job = std::make_shared<Job>();
    job->state = state_;
    job->data.resize(capacity);
    RemoteFs* fs = &fs_;
    const bool done = fs->runSync([job, fs]() {
        auto& st = *job->state;
        try {
            if (!st.handle || st.closed) throw Error("远端文件已关闭");
            if (!fs->sftp_ || st.generation != fs->channelGeneration_)
                throw Error("文件连接已更换，请重新拖动下载");
            job->got = fs->sftp_->readHandle(st.handle, job->data.data(), job->data.size());
            if (job->got == 0) st.exhausted = true;
        } catch (const std::exception& ex) {
            job->error = ex.what();
            st.exhausted = true;
        }
    }, 30000, [state = state_]() { return state->closed.load(); });
    if (!done) {
        if (error) *error = "读取超时";
        return 0;
    }
    if (!job->error.empty()) {
        if (error) *error = job->error;
        return 0;
    }
    if (job->got == 0) return 0;
    memcpy(buffer, job->data.data(), job->got);
    return job->got;
}

void RemoteFs::Reader::close() {
    if (!state_) return;
    state_->closed = true;
    if (!state_->opened.exchange(false)) return;
    struct Job {
        std::shared_ptr<State> state;
    };
    auto job = std::make_shared<Job>();
    job->state = state_;
    RemoteFs* fs = &fs_;
    // Cleanup must not expire behind a long-running transfer/AI command. Unlike
    // an operation requested by a user, closing a handle is always safe to run
    // later; shared state keeps it alive without blocking the OLE caller.
    fs->post([job, fs]() {
        auto& st = *job->state;
        if (st.handle) {
            if (fs->sftp_ && st.generation == fs->channelGeneration_)
                fs->sftp_->closeReadHandle(st.handle);
            st.handle = nullptr;
        }
    });
}

std::shared_ptr<RemoteFs::Reader> RemoteFs::openReader(const std::string& remotePath,
                                                       std::string* error) {
    auto reader = std::shared_ptr<Reader>(new Reader(*this, remotePath));
    if (!reader->open(error)) return nullptr;
    return reader;
}

void RemoteFs::upload(const std::string& localPath, const std::string& remotePath,
                      std::shared_ptr<std::atomic<bool>> cancel, bool resume) {
    if (!cancel) cancel = std::make_shared<std::atomic<bool>>(false);
    FsEvent queued; queued.kind = FsEventKind::Started; queued.path = remotePath;
    queued.upload = true; queued.message = localBaseName(localPath); queued.cancel = cancel;
    queued.localPath = localPath; queued.queued = true;
    if (callbacks_.onEvent) callbacks_.onEvent(queued);
    queueUpload(localPath, remotePath, cancel, resume, true);
}

void RemoteFs::queueUpload(const std::string& localPath, const std::string& remotePath,
                           const std::shared_ptr<std::atomic<bool>>& cancel, bool resume, bool retry) {
    post([this, localPath, remotePath, cancel, resume, retry]() {
        // 先报一次 Started，UI 才有东西可显示（总字节取本地文件大小，
        // 取不到就留 0，进度条退化成「上传中…」而不是一直空着）
        FsEvent started;
        started.kind = FsEventKind::Started;
        started.path = remotePath;
        started.upload = true;
        started.message = localBaseName(localPath);
        started.cancel = cancel;
        started.localPath = localPath;
        {
            std::error_code ec;
            started.total = fs::file_size(utf8ToPath(localPath), ec);
            if (ec) started.total = 0;
        }
        if (callbacks_.onEvent) callbacks_.onEvent(started);

        FsEvent event;
        event.kind = FsEventKind::Done;
        event.path = remotePath;
        event.upload = true;
        bool cancelled = false;
        bool writeStarted = false;
        try {
            if (cancel && cancel->load()) throw Error("传输已取消");
            if (!sftp_) throw Error("SFTP 尚未就绪");
            TransferOptions options;
            options.showProgress = false;
            options.resume = resume;
            options.onYield = [this]() { serviceInteractions(); };
            // 和下载一样按 ~100ms 把已传字节抛回 UI 线程
            options.onProgress = [this, remotePath, cancel](std::uint64_t done, std::uint64_t total) {
                FsEvent progress;
                progress.kind = FsEventKind::Progress;
                progress.path = remotePath;
                progress.upload = true;
                progress.bytes = done;
                progress.total = total;
                progress.cancel = cancel;
                if (callbacks_.onEvent) callbacks_.onEvent(progress);
            };
            if (cancel) options.cancelled = [cancel]() { return cancel->load(); };
            const TransferResult result = sftp_->upload(localPath, remotePath, options, &writeStarted);
            event.message =
                "已上传 " + localBaseName(localPath) + "（" + formatBytes(result.bytes) + "）";
        } catch (const std::exception& ex) {
            // 保留半截文件供显式续传。
            cancelled = cancel && cancel->load();
            if (!cancelled && !writeStarted && retry && running_.load() && transportLost()) {
                started.queued = true;
                if (callbacks_.onEvent) callbacks_.onEvent(started);
                queueUpload(localPath, remotePath, cancel, resume, false);
                return;
            }
            event.kind = cancelled ? FsEventKind::Cancelled : FsEventKind::Error;
            event.outcomeUnknown = writeStarted && transportLost();
            event.message = cancelled ? ("已取消上传 " + localBaseName(localPath))
                                      : std::string("上传失败：") + ex.what();
            if (event.outcomeUnknown && !cancelled)
                event.message += "；请先检查远端文件再重试";
        }
        event.cancel = cancel;
        if (callbacks_.onEvent) callbacks_.onEvent(event);
    }, true, !retry);
}

namespace {
void checkTreeCancelled(const std::shared_ptr<std::atomic<bool>>& cancel) {
    if (cancel && cancel->load()) throw Error("传输已取消");
}

struct TreeProgress {
    std::uint64_t done = 0;
    std::uint64_t skipped = 0;
    std::function<void(const std::string&, std::uint64_t, std::uint64_t)> report;
    std::function<bool(const std::string&)> conflict;
};

void uploadDirectoryTree(SftpClient& sftp, const fs::path& local, const std::string& remote,
                         const TransferOptions& options,
                         const std::shared_ptr<std::atomic<bool>>& cancel, TreeProgress& progress) {
    checkTreeCancelled(cancel);
    if (options.onYield) options.onYield();
    SftpEntry existing;
    if (sftp.stat(remote, existing)) {
        if (!existing.isDir() || existing.isSymlink()) throw Error("远端目标不是普通目录：" + remote);
    } else {
        sftp.mkdir(remote, 0755, false);
    }
    std::error_code ec;
    fs::directory_iterator it(local, ec), end;
    if (ec) throw Error("无法读取本地目录：" + ec.message());
    for (; it != end; it.increment(ec)) {
        if (ec) throw Error("读取本地目录失败：" + ec.message());
        checkTreeCancelled(cancel);
        if (options.onYield) options.onYield();
        const auto status = it->symlink_status(ec);
        if (ec) throw Error("读取本地文件属性失败：" + ec.message());
        if (fs::is_symlink(status)) continue;
        const std::string child = remoteJoin(remote, pathToUtf8(it->path().filename()));
        if (fs::is_directory(status)) uploadDirectoryTree(sftp, it->path(), child, options, cancel, progress);
        else if (fs::is_regular_file(status)) {
            SftpEntry target;
            const bool exists = sftp.stat(child, target);
            if (exists && !target.isFile())
                throw Error("远端目标不是普通文件：" + child);
            progress.report(child, progress.done, progress.skipped);
            if (exists && !options.resume) {
                if (!progress.conflict || !progress.conflict(child)) {
                    if (cancel) cancel->store(true);
                    throw Error("已取消文件夹传输");
                }
                ++progress.skipped;
                progress.report(child, progress.done, progress.skipped);
                continue;
            }
            sftp.upload(pathToUtf8(it->path()), child, options);
            ++progress.done;
            progress.report(child, progress.done, progress.skipped);
        }
    }
    if (ec) throw Error("读取本地目录失败：" + ec.message());
}

void downloadDirectoryTree(SftpClient& sftp, const std::string& remote, const fs::path& local,
                           const TransferOptions& options,
                           const std::shared_ptr<std::atomic<bool>>& cancel, TreeProgress& progress) {
    checkTreeCancelled(cancel);
    if (options.onYield) options.onYield();
    std::error_code ec;
    if (fs::is_symlink(fs::symlink_status(local, ec))) throw Error("本地目录不能是符号链接");
    ec.clear();
    fs::create_directories(local, ec);
    if (ec) throw Error("无法创建本地目录：" + ec.message());
    for (const SftpEntry& entry : sftp.listDir(remote, options.onYield)) {
        checkTreeCancelled(cancel);
        if (options.onYield) options.onYield();
        if (entry.name.empty() || entry.name == "." || entry.name == ".." ||
            findFirstOf(entry.name, "/\\:") != std::string::npos)
            throw Error("远端目录包含无效文件名");
        const fs::path child = local / utf8ToPath(entry.name);
        if (fs::is_symlink(fs::symlink_status(child, ec))) throw Error("本地目标不能是符号链接");
        ec.clear();
        if (entry.isSymlink()) continue;
        if (entry.isDir()) downloadDirectoryTree(sftp, entry.path, child, options, cancel, progress);
        else if (entry.isFile()) {
            progress.report(entry.path, progress.done, progress.skipped);
            if (!options.resume && fs::exists(child, ec)) {
                if (!progress.conflict || !progress.conflict(pathToUtf8(child))) {
                    if (cancel) cancel->store(true);
                    throw Error("已取消文件夹传输");
                }
                ++progress.skipped;
                progress.report(entry.path, progress.done, progress.skipped);
                continue;
            }
            if (ec) throw Error("检查本地目标失败：" + ec.message());
            sftp.download(entry.path, pathToUtf8(child), options);
            ++progress.done;
            progress.report(entry.path, progress.done, progress.skipped);
        }
    }
}
}  // namespace

void RemoteFs::uploadDirectory(const std::string& localPath, const std::string& remotePath,
                               std::shared_ptr<std::atomic<bool>> cancel, bool resume) {
    if (!cancel) cancel = std::make_shared<std::atomic<bool>>(false);
    FsEvent queued; queued.kind = FsEventKind::Started; queued.path = remotePath;
    queued.upload = true; queued.directory = true; queued.queued = true;
    queued.message = localBaseName(localPath); queued.localPath = localPath; queued.cancel = cancel;
    if (callbacks_.onEvent) callbacks_.onEvent(queued);
    post([this, localPath, remotePath, cancel, resume]() {
        OperationCancelScope cancellation([cancel]() { return cancel && cancel->load(); });
        FsEvent event; event.kind = FsEventKind::Started; event.path = remotePath;
        event.upload = true; event.message = localBaseName(localPath); event.cancel = cancel;
        event.localPath = localPath; event.directory = true;
        if (callbacks_.onEvent) callbacks_.onEvent(event);
        try {
            if (!sftp_) throw Error("SFTP 尚未就绪");
            TransferOptions options; options.showProgress = false; options.overwrite = false;
            options.resume = resume;
            options.onYield = [this]() { serviceInteractions(); };
            options.cancelled = [cancel]() { return cancel && cancel->load(); };
            TreeProgress progress;
            progress.conflict = callbacks_.onConflict;
            progress.report = [this, remotePath, cancel](const std::string& current, std::uint64_t done, std::uint64_t skipped) {
                FsEvent update; update.kind = FsEventKind::Progress; update.path = remotePath;
                update.upload = true; update.directory = true; update.cancel = cancel;
                update.currentFile = current; update.filesDone = done; update.filesSkipped = skipped;
                if (callbacks_.onEvent) callbacks_.onEvent(update);
            };
            uploadDirectoryTree(*sftp_, utf8ToPath(localPath), remotePath, options, cancel, progress);
            event.kind = FsEventKind::Done; event.message = "文件夹上传完成：" + localBaseName(localPath);
        } catch (const std::exception& ex) {
            event.kind = cancel && cancel->load() ? FsEventKind::Cancelled : FsEventKind::Error;
            event.message = std::string("文件夹上传未完成：") + ex.what();
        }
        if (callbacks_.onEvent) callbacks_.onEvent(event);
    }, true);
}

void RemoteFs::downloadDirectory(const std::string& remotePath, const std::string& localPath,
                                 std::shared_ptr<std::atomic<bool>> cancel, bool resume) {
    if (!cancel) cancel = std::make_shared<std::atomic<bool>>(false);
    post([this, remotePath, localPath, cancel, resume]() {
        OperationCancelScope cancellation([cancel]() { return cancel && cancel->load(); });
        FsEvent started; started.kind = FsEventKind::Started; started.path = remotePath;
        started.localPath = localPath; started.directory = true; started.cancel = cancel;
        started.message = remoteBaseName(remotePath);
        if (callbacks_.onEvent) callbacks_.onEvent(started);
        FsEvent event; event.kind = FsEventKind::Done; event.path = remotePath;
        event.cancel = cancel; event.localPath = localPath; event.directory = true;
        try {
            if (!sftp_) throw Error("SFTP 尚未就绪");
            TransferOptions options; options.showProgress = false; options.overwrite = false;
            options.resume = resume;
            options.onYield = [this]() { serviceInteractions(); };
            options.cancelled = [cancel]() { return cancel && cancel->load(); };
            TreeProgress progress;
            progress.conflict = callbacks_.onConflict;
            progress.report = [this, remotePath, cancel](const std::string& current, std::uint64_t done, std::uint64_t skipped) {
                FsEvent update; update.kind = FsEventKind::Progress; update.path = remotePath;
                update.directory = true; update.cancel = cancel; update.currentFile = current;
                update.filesDone = done; update.filesSkipped = skipped;
                if (callbacks_.onEvent) callbacks_.onEvent(update);
            };
            downloadDirectoryTree(*sftp_, remotePath, utf8ToPath(localPath), options, cancel, progress);
            event.message = "文件夹下载完成：" + remoteBaseName(remotePath);
        } catch (const std::exception& ex) {
            event.kind = cancel && cancel->load() ? FsEventKind::Cancelled : FsEventKind::Error;
            event.message = std::string("文件夹下载未完成：") + ex.what();
        }
        if (callbacks_.onEvent) callbacks_.onEvent(event);
    }, true);
}

void RemoteFs::sampleNow() { statsPending_ = true; }

std::string RemoteFs::homePath() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return homePath_;
}

bool RemoteFs::transportLost() const {
    return transportLost_ || (sftp_ && sftp_->interrupted());
}

void RemoteFs::executeTask(Task task) {
    try {
        if (task) task();
    } catch (...) {
        // Operations report their own result; keep the connection worker alive.
    }
}

void RemoteFs::sampleIfDue() {
    const int interval = sampleInterval_.load();
    if (!running_.load() || interval <= 0) return;
    const auto now = std::chrono::steady_clock::now();
    if (!statsPending_.load() && now < nextSample_) return;
    statsPending_ = false;
    runSample();
    nextSample_ = std::chrono::steady_clock::now() + std::chrono::seconds(interval);
}

void RemoteFs::serviceInteractions() {
    if (servicingInteractions_ || !running_.load() || operationCancelled() || transportLost() ||
        !sftp_ || !sftp_->readyToYield()) return;

    servicingInteractions_ = true;
    struct RestoreFlag {
        bool& flag;
        ~RestoreFlag() { flag = false; }
    } restoreFlag{servicingInteractions_};
    // A transfer's cancellation belongs only to that transfer. Interactive jobs
    // retain their own cancellation/deadline and the connection's stop signal.
    OperationCancelOverride cancellation([this]() { return !running_.load(); });
    struct RestoreMode {
        LIBSSH2_SESSION* session;
        int previous;
        ~RestoreMode() { libssh2_session_set_blocking(session, previous); }
    } mode{session_->raw(), libssh2_session_get_blocking(session_->raw())};
    libssh2_session_set_blocking(mode.session, 1);

    const auto budget = std::chrono::steady_clock::now() + std::chrono::milliseconds(8);
    for (int count = 0; count < 4 && running_.load(); ++count) {
        Task task;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (tasks_.empty()) break;
            task = std::move(tasks_.front());
            tasks_.pop_front();
        }
        executeTask(std::move(task));
        if (!running_.load() || transportLost() || !sftp_->readyToYield()) break;
        if (std::chrono::steady_clock::now() >= budget) break;
    }
    if (running_.load() && !transportLost() && sftp_->readyToYield()) sampleIfDue();
    // Never resume the paused file's request over an unrelated partial packet.
    // Normal SFTP exits flush these packets; fail closed if that invariant fails.
    if (!sftp_->readyToYield() && !transportLost()) {
        transportLost_ = true;
#ifdef _WIN32
        shutdown(session_->socketFd(), SD_BOTH);
#else
        shutdown(session_->socketFd(), SHUT_RDWR);
#endif
    }
    if (!running_.load() || transportLost())
        throw Error("文件通道已中断，传输未完成");
}

std::string RemoteFs::connectChannel() {
    ConnectionOptions conn = options_;
    conn.password = password_.revealUtf8();
    conn.keyPassphrase = keyPassphrase_.revealUtf8();
    session_ = std::make_unique<SshSession>(std::move(conn));
    session_->connect();
    session_->enableTransportKeepAlive();
    if (!running_.load()) return {};

    // SFTP 打不开不算致命：终端还能用，只是左侧文件面板不可用
    std::string sftpError;
    std::string homePath;
    try {
        sftp_ = std::make_unique<SftpClient>(*session_);
        sftp_->open();
        try {
            homePath = sftp_->homeDir();
        } catch (...) {
            homePath = ".";
        }
    } catch (const std::exception& ex) {
        sftpError = ex.what();
        transportLost_ = transportLost();
        sftp_.reset();
    }
    if (transportLost()) throw Error(sftpError.empty() ? "SFTP 初始化时连接中断" : sftpError);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        homePath_ = std::move(homePath);
    }
    return sftpError;
}

void RemoteFs::closeChannel() {
    ready_ = false;
    sftpReady_ = false;
    ++channelGeneration_;
    if (session_ && session_->raw()) {
        if (transportLost() || !running_.load()) {
#ifdef _WIN32
            shutdown(session_->socketFd(), SD_BOTH);
#else
            shutdown(session_->socketFd(), SHUT_RDWR);
#endif
        }
        libssh2_session_set_timeout(session_->raw(), 500);
    }
    sftp_.reset();
    session_.reset();
    transportLost_ = false;
}

// SSH 那条还活着、只是 SFTP 子系统没起来：在同一个会话上重开 SFTP。
// 返回 true 表示这次起来了；false 表示还没好（会话本身断了交给断线分支）。
bool RemoteFs::reopenSftp() {
    if (!session_ || !running_.load()) return false;
    std::unique_ptr<SftpClient> client = std::make_unique<SftpClient>(*session_);
    try {
        client->open();
    } catch (const std::exception&) {
        return false;
    }
    if (transportLost() || client->interrupted()) return false;
    std::string home;
    try {
        home = client->homeDir();
    } catch (...) {
        home.clear();
    }
    sftp_ = std::move(client);
    sftpReady_ = true;
    if (!home.empty()) {
        std::lock_guard<std::mutex> lock(mutex_);
        homePath_ = std::move(home);
    }
    return true;
}

void RemoteFs::workerLoop() {
    OperationCancelScope lifetime([this]() { return !running_.load(); });
    const auto report = [this](FsEventKind kind, const std::string& message,
                               const std::string& path = {}) {
        FsEvent event;
        event.kind = kind;
        event.message = message;
        event.path = path;
        if (callbacks_.onEvent) callbacks_.onEvent(event);
    };
    int attempts = 0;
    bool retrying = false;
    bool restoreSftp = false;
    std::string failure;

    while (running_.load()) {
        if (transportLost()) {
            recovering_ = true;
            restoreSftp = sftpReady_.load();
            closeChannel();
            failure = "文件连接中断";
            retrying = true;
            report(FsEventKind::Reconnecting, failure);
        }
        if (!ready_.load()) {
            if (retrying) {
                if (!ReconnectPolicy::shouldRetry(attempts) ||
                    !ReconnectPolicy::retryableError(failure)) break;
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait_for(lock, std::chrono::milliseconds(ReconnectPolicy::delayMs(attempts++)),
                             [this]() { return !running_.load(); });
                if (!running_.load()) break;
            }
            try {
                const std::string sftpError = connectChannel();
                if (!running_.load()) break;
                // 恢复时等 SFTP 本身可用才放行原队列。
                if (restoreSftp && !sftpError.empty()) throw Error(sftpError);
                sftpReady_ = sftp_ != nullptr;
                ready_ = true;
                recovering_ = false;
                attempts = 0;
                retrying = false;
                nextSample_ = std::chrono::steady_clock::now() + std::chrono::seconds(1);
                // SSH 活着、SFTP 没起来：把原因报出去，然后按慢节奏自己再试，
                // 不停在「文件失败」上等用户点按钮。
                sftpRetryAt_ = sftpError.empty()
                                   ? std::chrono::steady_clock::time_point{}
                                   : std::chrono::steady_clock::now() +
                                         std::chrono::milliseconds(sftpRetryDelayMs_);
                report(sftpError.empty() ? FsEventKind::Ready : FsEventKind::Reconnecting,
                       sftpError, homePath());
            } catch (const std::exception& ex) {
                closeChannel();
                failure = ex.what();
                if (!retrying && running_.load() && ReconnectPolicy::retryableError(failure))
                    report(FsEventKind::Reconnecting, failure);
                retrying = true;
                continue;
            }
        }
        Task task;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait_for(lock, std::chrono::milliseconds(120),
                         [this]() { return !running_.load() || !tasks_.empty() || !transferTasks_.empty(); });
            if (!running_.load()) break;
            if (session_->socketClosed()) {
                transportLost_ = true;
                continue;
            }
            // SSH 层保活：SFTP 那条会话可能长时间零请求，按间隔发一次，
            // 穿过 NAT/防火墙的空闲超时，也尽早暴露半开连接。
            if (!session_->sendKeepAlive()) {
                transportLost_ = true;
                continue;
            }
            if (!tasks_.empty()) {
                task = std::move(tasks_.front());
                tasks_.pop_front();
            } else if (!transferTasks_.empty()) {
                task = std::move(transferTasks_.front());
                transferTasks_.pop_front();
            }
        }
        if (task) executeTask(std::move(task));
        // SFTP 子系统没起来：SSH 那条还活着，按慢节奏在同一个会话上重开
        if (ready_.load() && !sftpReady_.load() && !transportLost() &&
            std::chrono::steady_clock::now() >= sftpRetryAt_) {
            sftpRetryAt_ = std::chrono::steady_clock::now() +
                           std::chrono::milliseconds(sftpRetryDelayMs_);
            if (reopenSftp()) report(FsEventKind::Ready, {}, homePath());
        }
        if (!transportLost()) sampleIfDue();
    }

    closeChannel();
    recovering_ = false;
    std::deque<Task> pending, transfers;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_.exchange(false)) return;
        pending.swap(tasks_);
        transfers.swap(transferTasks_);
    }
    // 文件任务用原有失败/取消事件收尾；同步任务看到连接停止就释放等待者。
    for (auto& task : pending) executeTask(std::move(task));
    for (auto& task : transfers) executeTask(std::move(task));
    report(FsEventKind::Failed, failure);
}

void RemoteFs::runSample() {
    if (!session_ || !running_.load()) return;

    std::string out;
    int latency = -1;
    const bool ok = execCapture(kSampleScript, out, 4000, &latency);

    RemoteStats stats;
    stats.latencyMs = latency;
    if (!ok) {
        stats.error = "采样失败";
        if (callbacks_.onStats) callbacks_.onStats(stats);
        return;
    }

    enum class Section { None, Host, Os, Up, Load, Cores, Cpu, Cpu2, Mem, Disk };
    Section section = Section::None;
    std::uint64_t idle1 = 0, total1 = 0, idle2 = 0, total2 = 0;

    for (const std::string& raw : splitLines(out)) {
        const std::string line = trim(raw);
        if (line.empty()) continue;
        if (line.rfind("##", 0) == 0) {
            const std::string tag = line.substr(2);
            if (tag == "HOST") section = Section::Host;
            else if (tag == "OS") section = Section::Os;
            else if (tag == "UP") section = Section::Up;
            else if (tag == "LOAD") section = Section::Load;
            else if (tag == "CORES") section = Section::Cores;
            else if (tag == "CPU") section = Section::Cpu;
            else if (tag == "CPU2") section = Section::Cpu2;
            else if (tag == "MEM") section = Section::Mem;
            else if (tag == "DISK") section = Section::Disk;
            else section = Section::None;
            continue;
        }
        switch (section) {
            case Section::Host:
                if (stats.host.empty()) stats.host = line;
                break;
            case Section::Os:
                if (stats.os.empty()) stats.os = line;
                break;
            case Section::Up:
                stats.uptimeSec = std::strtoull(line.c_str(), nullptr, 10);
                break;
            case Section::Load: {
                // 三个负载值。一个字符都没吃进去就停；中途吃进去一半也停——
                // 和原来 `in >> double` 连读三个的成败边界一致
                const std::vector<std::string> words = splitFields(line);
                double* targets[] = {&stats.load1, &stats.load5, &stats.load15};
                for (std::size_t i = 0; i < words.size() && i < 3; ++i) {
                    const std::string& word = words[i];
                    double value = 0.0;
                    const std::size_t used = parseDecimal(word, value);
                    if (used == 0) break;
                    *targets[i] = value;
                    if (used != word.size()) break;
                }
                break;
            }
            case Section::Cores:
                stats.cores = std::atoi(line.c_str());
                break;
            case Section::Cpu:
                parseCpuLine(line, idle1, total1);
                break;
            case Section::Cpu2:
                parseCpuLine(line, idle2, total2);
                break;
            case Section::Mem: {
                const auto colon = line.find(':');
                if (colon == std::string::npos) break;
                const std::string key = line.substr(0, colon);
                const std::uint64_t value = std::strtoull(line.c_str() + colon + 1, nullptr, 10);
                if (key == "MemTotal") stats.memTotalKb = value;
                else if (key == "MemAvailable") stats.memAvailKb = value;
                else if (key == "MemFree" && stats.memAvailKb == 0) stats.memAvailKb = value;
                break;
            }
            case Section::Disk: {
                // df 的一行：文件系统名 块数 已用 可用 使用率，五个字段都得在
                const std::vector<std::string> words = splitFields(line);
                if (words.size() >= 5) {
                    stats.diskTotalKb = std::strtoull(words[1].c_str(), nullptr, 10);
                    stats.diskUsedKb = std::strtoull(words[3].c_str(), nullptr, 10);
                }
                break;
            }
            default:
                break;
        }
    }

    if (total2 > total1 && total1 > 0) {
        const double dTotal = static_cast<double>(total2 - total1);
        const double dIdle = static_cast<double>(idle2 - idle1);
        stats.cpuPercent = std::clamp((dTotal - dIdle) * 100.0 / dTotal, 0.0, 100.0);
    }

    stats.valid = !stats.host.empty() || stats.memTotalKb > 0 || stats.diskTotalKb > 0;
    if (callbacks_.onStats) callbacks_.onStats(stats);
}

bool RemoteFs::execCapture(const std::string& command, std::string& out, int timeoutMs,
                           int* latencyMs, int* exitCode, std::size_t maxOutputBytes,
                           bool* truncated, std::string* error, bool* commandSent) {
    const auto fail = [error](const std::string& why) {
        if (error) *error = why;
        return false;
    };
    if (!session_) return fail("远端连接未建立");
    LIBSSH2_SESSION* raw = session_->raw();
    if (!raw) return fail("远端会话已失效");

    if (exitCode) *exitCode = -1;
    if (truncated) *truncated = false;
    if (maxOutputBytes == 0) maxOutputBytes = static_cast<std::size_t>(-1);

    const auto started = std::chrono::steady_clock::now();
    if (operationCancelled()) return fail("任务已停止");

    LIBSSH2_CHANNEL* channel = libssh2_channel_open_session(raw);
    if (!channel) {
        const int code = libssh2_session_last_errno(raw);
        transportLost_ = sshTransportError(code) || session_->socketClosed();
        return fail("打开 exec 通道失败（" + std::to_string(code) + "）");
    }
    if (operationCancelled()) {
        const long previous = libssh2_session_get_timeout(raw);
        libssh2_session_set_timeout(raw, 500);
        libssh2_channel_free(channel);
        libssh2_session_set_timeout(raw, previous);
        return fail("任务已停止");
    }
    if (commandSent) *commandSent = true;
    const int execResult = libssh2_channel_exec(channel, command.c_str());
    if (execResult != 0) {
        transportLost_ = sshTransportError(execResult) || session_->socketClosed();
        libssh2_channel_free(channel);
        return fail(transportLost_ ? "连接中断，命令可能已执行。请先检查远端结果，勿直接重试。"
                                   : "exec 请求被拒绝（" + std::to_string(execResult) + "）");
    }

    libssh2_session_set_blocking(raw, 0);
    std::vector<char> buf(16 * 1024);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    int spin = 0;
    bool ok = true;
    std::string why;

    // 同一段输出缓冲：命令的 stderr 也读出来并进（不读的话远端写满管道会卡住，
    // 表现出来就是“第一条命令成功、第二条一直超时”）。
    auto drain = [&](int stream) {
        ssize_t n = libssh2_channel_read_ex(channel, stream, buf.data(), buf.size());
        bool active = false;
        // Bound each drain so continuous stdout cannot starve cancellation,
        // stderr or the command deadline.
        for (int chunks = 0; n > 0 && chunks < 16; ++chunks) {
            active = true;
            const std::size_t chunk = static_cast<std::size_t>(n);
            const std::size_t room =
                out.size() < maxOutputBytes ? maxOutputBytes - out.size() : 0;
            if (room == 0) {
                if (truncated) *truncated = true;
            } else if (chunk > room) {
                out.append(buf.data(), room);
                if (truncated) *truncated = true;
            } else {
                out.append(buf.data(), chunk);
            }
            n = chunks < 15 ? libssh2_channel_read_ex(channel, stream, buf.data(), buf.size())
                            : LIBSSH2_ERROR_EAGAIN;
        }
        if (n < 0 && n != LIBSSH2_ERROR_EAGAIN) {
            if (sshTransportError(static_cast<int>(n))) transportLost_ = true;
            ok = false;
            why = "读取输出失败（" + std::to_string(n) + "）";
            return false;
        }
        return active;
    };

    for (;;) {
        if (!running_.load() || operationCancelled()) {
            ok = false;
            why = running_.load() ? "任务已停止" : "连接已断开";
            break;
        }
        bool active = drain(0);
        active = drain(1) || active;
        if (!ok) break;
        if (libssh2_channel_eof(channel) == 1) break;
        if (std::chrono::steady_clock::now() > deadline) {
            ok = false;
            why = "等待远端输出超时（" + std::to_string(timeoutMs) + " ms）";
            break;
        }
        if (!active) {
            std::this_thread::sleep_for(std::chrono::milliseconds(++spin % 20 == 0 ? 20 : 5));
        }
    }

    if (latencyMs) {
        *latencyMs = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                                 started)
                .count());
    }

    // Retry close/free to completion, while still allowing stop to shorten the
    // cleanup deadline. Abandoning EAGAIN leaves libssh2 channel state alive.
    const bool sawEof = libssh2_channel_eof(channel) == 1;
    const long previousTimeout = libssh2_session_get_timeout(raw);
    auto finish = [&](auto call) {
        auto until = std::chrono::steady_clock::now() +
            std::chrono::milliseconds(!ok || operationCancelled() ? 500 : std::max(previousTimeout, 500L));
        int rc;
        while ((rc = call()) == LIBSSH2_ERROR_EAGAIN) {
            if (operationCancelled())
                until = std::min(until, std::chrono::steady_clock::now() + std::chrono::milliseconds(500));
            if (std::chrono::steady_clock::now() >= until) {
                transportLost_ = true;
#ifdef _WIN32
                shutdown(session_->socketFd(), SD_BOTH);
#else
                shutdown(session_->socketFd(), SHUT_RDWR);
#endif
                return call();
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (sshTransportError(rc)) transportLost_ = true;
        return rc;
    };
    finish([&]() { return libssh2_channel_close(channel); });
    // 退出码在 close 之后取：exit-status 请求可能比 EOF 晚到，抢在 close 前读会拿到 -1
    if (exitCode && ok && sawEof) *exitCode = libssh2_channel_get_exit_status(channel);
    finish([&]() { return libssh2_channel_free(channel); });
    libssh2_session_set_blocking(raw, 1);
    if (transportLost_)
        return fail("连接中断，命令可能已执行。请先检查远端结果，勿直接重试。");
    if (!ok && error) *error = why.empty() ? "命令执行失败" : why;
    return ok;
}
// ---------------------------------------------------------------- AI 工具的同步接口
//
// 这几个方法会从 AI 工作线程调用，而 libssh2 会话只能由文件线程触碰，
// 所以统一走 runSync。取消/超时会撤销未开始的任务，已开始的任务可能仍在收尾，
// 因此结果缓冲区一律用 shared_ptr 持有，不能捕获栈上变量的引用。

RemoteFs::ExecOutcome RemoteFs::execSync(const std::string& command, int timeoutMs,
                                         std::size_t maxOutputBytes,
                                         const CancelCheck& shouldCancel) {
    ExecOutcome outcome;
    if (!running_.load()) {
        outcome.error = "远端连接尚未建立";
        return outcome;
    }

    struct State {
        std::string output;
        int exitCode = -1;
        bool truncated = false;
        bool ok = false;
        bool sent = false;
        std::string error;
    };
    auto state = std::make_shared<State>();
    // 打开通道与发出 exec 各自最多用 10 秒；命令执行另有独立时限。
    const int waitMs = std::max(timeoutMs, 1000) + 25000;

    const bool finished = runSync(
        [this, state, command, timeoutMs, maxOutputBytes]() {
            *state = State{};
            try {
                state->ok = execCapture(command, state->output, timeoutMs, nullptr,
                                        &state->exitCode, maxOutputBytes, &state->truncated,
                                        &state->error, &state->sent);
                if (!state->ok && state->error.empty()) state->error = "命令执行失败或超时";
            } catch (const std::exception& ex) {
                state->ok = false;
                state->error = ex.what();
            }
        },
        waitMs, shouldCancel, [state]() { return !state->sent && !state->ok; });

    if (!finished) {
        outcome.error = shouldCancel && shouldCancel() ? "任务已停止" : "等待远端响应超时";
        return outcome;
    }

    outcome.ok = state->ok;
    outcome.exitCode = state->exitCode;
    outcome.output = std::move(state->output);
    outcome.truncated = state->truncated;
    outcome.error = std::move(state->error);
    return outcome;
}

bool RemoteFs::readFileSync(const std::string& path, std::size_t maxBytes, std::string& out,
                            bool& truncated, std::string& error, const CancelCheck& shouldCancel) {
    truncated = false;
    error.clear();
    if (!running_.load()) {
        error = "远端连接尚未建立";
        return false;
    }
    if (maxBytes == 0) maxBytes = static_cast<std::size_t>(-1);

    struct State {
        std::string data;
        bool truncated = false;
        bool ok = false;
        std::string error;
    };
    auto state = std::make_shared<State>();

    const bool finished = runSync(
        [this, state, path, maxBytes]() {
            *state = State{};
            if (!sftp_) {
                state->error = "SFTP 尚未就绪";
                return;
            }
            LIBSSH2_SFTP_HANDLE* handle = nullptr;
            try {
                std::uint64_t size = 0;
                handle = sftp_->openReadHandle(path, size);
                std::vector<char> buffer(32 * 1024);
                for (;;) {
                    const std::size_t room = maxBytes - state->data.size();
                    // Reaching the budget alone is not truncation. Probe for
                    // one extra byte so exact-size files remain readable.
                    const std::size_t request = room < buffer.size() ? room + 1 : buffer.size();
                    const std::size_t got = sftp_->readHandle(handle, buffer.data(), request);
                    if (got == 0) break;
                    if (got > room) {
                        state->data.append(buffer.data(), room);
                        state->truncated = true;
                        break;
                    }
                    state->data.append(buffer.data(), got);
                }
                sftp_->closeReadHandle(handle);
                handle = nullptr;
                state->ok = true;
            } catch (const std::exception& ex) {
                if (handle) sftp_->closeReadHandle(handle);
                state->error = ex.what();
            }
        },
        60000, shouldCancel, [state]() { return !state->ok; });

    if (!finished) {
        error = shouldCancel && shouldCancel() ? "任务已停止" : "等待远端响应超时";
        return false;
    }
    if (!state->ok) {
        error = state->error.empty() ? "读取失败" : state->error;
        return false;
    }
    out = std::move(state->data);
    truncated = state->truncated;
    return true;
}

bool RemoteFs::writeFileSync(const std::string& path, const std::string& content,
                             std::string& error, const CancelCheck& shouldCancel) {
    error.clear();
    if (!running_.load()) {
        error = "远端连接尚未建立";
        return false;
    }

    struct State {
        bool ok = false;
        std::string error;
    };
    auto state = std::make_shared<State>();

    const bool finished = runSync(
        [this, state, path, content]() {
            if (!sftp_) {
                state->error = "SFTP 尚未就绪";
                return;
            }
            try {
                sftp_->writeFileContent(path, content);
                state->ok = true;
            } catch (const std::exception& ex) {
                state->error = transportLost()
                    ? "连接中断，写入结果未知。请先检查远端文件，勿直接重试。"
                    : ex.what();
            }
        },
        60000, shouldCancel);

    if (!finished) {
        error = shouldCancel && shouldCancel() ? "任务已停止" : "等待远端响应超时";
        return false;
    }
    if (!state->ok) {
        error = state->error.empty() ? "写入失败" : state->error;
        return false;
    }
    return true;
}

bool RemoteFs::uploadFileSync(const std::string& localPath, const std::string& remotePath,
                              std::uint64_t& bytes, std::string& error, int timeoutMs,
                              const CancelCheck& shouldCancel) {
    error.clear();
    bytes = 0;
    if (!running_.load()) {
        error = "远端连接尚未建立";
        return false;
    }

    struct State {
        bool ok = false;
        bool writeStarted = false;
        std::uint64_t bytes = 0;
        std::string error;
    };
    auto state = std::make_shared<State>();

    const bool finished = runSync(
        [this, state, localPath, remotePath, shouldCancel]() {
            if (!sftp_) {
                state->error = "SFTP 尚未就绪";
                return;
            }
            try {
                TransferOptions options;
                options.showProgress = false;
                options.onYield = [this]() { serviceInteractions(); };
                // upload/download 内部会再套一层 OperationCancelScope(options.cancelled)，
                // 回调里若再调 operationCancelled() 会重新进入这层 scope 而自我递归。
                // 先捕获 runSync 已装好的取消检查（任务期限/连接停止），回调里用它。
                const CancelCheck outerCancel = operationCancelCheck;
                options.cancelled = [shouldCancel, outerCancel]() {
                    return (shouldCancel && shouldCancel()) || (outerCancel && outerCancel());
                };
                const TransferResult result =
                    sftp_->upload(localPath, remotePath, options, &state->writeStarted);
                state->bytes = result.bytes;
                state->ok = true;
            } catch (const std::exception& ex) {
                // 已发出写请求后断线：远端可能已写入一部分，结果未知。
                state->error = (state->writeStarted && transportLost())
                                   ? "连接中断，上传结果未知。请先检查远端文件，勿直接重试。"
                                   : ex.what();
            }
        },
        std::max(timeoutMs, 1000), shouldCancel);

    if (!finished) {
        error = shouldCancel && shouldCancel() ? "任务已停止" : "等待远端响应超时";
        return false;
    }
    if (!state->ok) {
        error = state->error.empty() ? "上传失败" : state->error;
        return false;
    }
    bytes = state->bytes;
    return true;
}

bool RemoteFs::downloadFileSync(const std::string& remotePath, const std::string& localPath,
                                std::uint64_t& bytes, std::string& error, int timeoutMs,
                                const CancelCheck& shouldCancel) {
    error.clear();
    bytes = 0;
    if (!running_.load()) {
        error = "远端连接尚未建立";
        return false;
    }

    struct State {
        bool ok = false;
        std::uint64_t bytes = 0;
        std::string error;
    };
    auto state = std::make_shared<State>();

    const bool finished = runSync(
        [this, state, remotePath, localPath, shouldCancel]() {
            if (!sftp_) {
                state->error = "SFTP 尚未就绪";
                return;
            }
            try {
                TransferOptions options;
                options.showProgress = false;
                options.onYield = [this]() { serviceInteractions(); };
                // 同 uploadFileSync：先捕获 runSync 的取消检查，避免回调自我递归。
                const CancelCheck outerCancel = operationCancelCheck;
                options.cancelled = [shouldCancel, outerCancel]() {
                    return (shouldCancel && shouldCancel()) || (outerCancel && outerCancel());
                };
                const TransferResult result = sftp_->download(remotePath, localPath, options);
                state->bytes = result.bytes;
                state->ok = true;
            } catch (const std::exception& ex) {
                state->error = ex.what();
            }
        },
        std::max(timeoutMs, 1000), shouldCancel);

    if (!finished) {
        error = shouldCancel && shouldCancel() ? "任务已停止" : "等待远端响应超时";
        return false;
    }
    if (!state->ok) {
        error = state->error.empty() ? "下载失败" : state->error;
        return false;
    }
    bytes = state->bytes;
    return true;
}

bool RemoteFs::listDirSync(const std::string& path, std::vector<RemoteEntry>& out,
                           std::string& error, const CancelCheck& shouldCancel) {
    error.clear();
    out.clear();
    if (!running_.load()) {
        error = "远端连接尚未建立";
        return false;
    }

    struct State {
        std::vector<RemoteEntry> entries;
        bool ok = false;
        std::string error;
    };
    auto state = std::make_shared<State>();

    const bool finished = runSync(
        [this, state, path]() {
            *state = State{};
            if (!sftp_) {
                state->error = "SFTP 尚未就绪";
                return;
            }
            try {
                for (const SftpEntry& item : sftp_->listDir(path)) {
                    RemoteEntry entry;
                    entry.name = item.name;
                    entry.path = item.path.empty() ? remoteJoin(path, item.name) : item.path;
                    entry.size = item.size;
                    entry.mode = item.mode;
                    entry.mtime = item.mtime;
                    state->entries.push_back(std::move(entry));
                }
                std::sort(state->entries.begin(), state->entries.end(),
                          [](const RemoteEntry& a, const RemoteEntry& b) {
                              if (a.isDir() != b.isDir()) return a.isDir();
                              return toLower(a.name) < toLower(b.name);
                          });
                state->ok = true;
            } catch (const std::exception& ex) {
                state->error = ex.what();
            }
        },
        30000, shouldCancel, [state]() { return !state->ok; });

    if (!finished) {
        error = shouldCancel && shouldCancel() ? "任务已停止" : "等待远端响应超时";
        return false;
    }
    if (!state->ok) {
        error = state->error.empty() ? "列目录失败" : state->error;
        return false;
    }
    out = std::move(state->entries);
    return true;
}

bool RemoteFs::mkdirSync(const std::string& path, std::string& error, const CancelCheck& shouldCancel) {
    error.clear();
    if (path.empty()) {
        error = "缺少目录路径";
        return false;
    }
    if (!running_.load()) {
        error = "远端连接尚未建立";
        return false;
    }

    struct State {
        bool ok = false;
        std::string error;
    };
    auto state = std::make_shared<State>();

    const bool finished = runSync(
        [this, state, path]() {
            if (!sftp_) {
                state->error = "SFTP 尚未就绪";
                return;
            }
            try {
                // parents=true：一次把 ~/.rshell/sessions 建出来
                sftp_->mkdir(path, 0755, true);
                state->ok = true;
            } catch (const std::exception& ex) {
                // 已经存在不算失败：会话目录会被反复使用
                try {
                    sftp_->listDir(path);
                    state->ok = true;
                    return;
                } catch (...) {
                }
                state->error = ex.what();
            }
        },
        20000, shouldCancel);

    if (!finished) {
        error = shouldCancel && shouldCancel() ? "任务已停止" : "等待远端响应超时";
        return false;
    }
    if (!state->ok) {
        error = state->error.empty() ? "建目录失败" : state->error;
        return false;
    }
    return true;
}

}  // namespace rshell

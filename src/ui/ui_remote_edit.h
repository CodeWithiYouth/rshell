// ui_remote_edit.h - 远端文件的本地编辑副本：命名、文本判定与自动回传状态机
//
// 流程：右键「编辑」→ 下载到 ~/.rshell/edit/<路径哈希>/<文件名> → 用编辑器打开 →
// 定时比较本地大小/时间，编辑器停手约 1 秒后自动传回远端。
// 本地目录按远端完整路径哈希分桶，不同目录下的同名文件不会互相覆盖。
//
// 这一层不认 App：当前连接、状态栏文案、消息框、传输任务表和编辑器选择窗口都
// 由宿主交进来（Host）。下载 / 上传本身仍走 RemoteFs，任务表仍归 ui_transfers。
#pragma once

#ifdef _WIN32

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "remote_fs.h"  // RemoteEntry / RemoteFs

namespace rshell::edit {

// 一份正在跟踪的本地编辑副本。
struct File {
    UINT_PTR connectionId = 0;
    std::string remote;
    std::wstring local;
    std::wstring name;
    std::weak_ptr<RemoteFs> fs;  // 标签关闭后自动失效，别把连接吊在后台
    bool downloading = false;
    bool uploading = false;
    bool dirty = false;  // 本地副本与上次同步的内容不一致
    bool failed = false;
    bool observed = false;
    // 基线：最近一次与远端一致时本地文件的大小/时间
    std::uint64_t syncedSize = 0;
    FILETIME syncedWrite{};
    // 最近观察到的本地状态：用来判断编辑器是否已经停止写入
    std::uint64_t seenSize = 0;
    FILETIME seenWrite{};
    // 本次上传开始时的快照：传完发现文件又变了就再排一次
    std::uint64_t uploadSize = 0;
    FILETIME uploadWrite{};
    ULONGLONG changedAt = 0;
    ULONGLONG lastScan = 0;
    ULONGLONG retryAt = 0;
    std::shared_ptr<std::atomic<bool>> cancel;
};

struct State {
    std::vector<File> files;
    std::wstring editorPath;  // 空 = 用系统默认程序打开
};

State& state();

// 宿主能力：模块自己够不到的东西。
struct Host {
    HWND (*mainWindow)() = nullptr;   // 启动编辑器的 owner
    UINT_PTR (*connectionId)() = nullptr;
    bool (*foreground)() = nullptr;   // 当前标签是不是前台
    void (*status)(const std::wstring& text, bool error, ULONGLONG durationMs) = nullptr;
    void (*warn)(const std::wstring& title, const std::wstring& text) = nullptr;
    void (*error)(const std::wstring& title, const std::wstring& text,
                  const std::wstring& detail) = nullptr;
    void (*saveLayout)() = nullptr;
    void (*addDownloadTask)(const std::string& remote, const std::wstring& name,
                            std::uint64_t total,
                            const std::shared_ptr<std::atomic<bool>>& cancel) = nullptr;
};
void configure(const Host& host);

// ---------------------------------------------------------------- 命名与判定

std::string pathHash(const std::string& path);            // 远端路径 -> 本地分桶名
std::wstring localName(const std::string& remotePath);     // 远端文件名 -> Windows 文件名
std::wstring localPathFor(const std::string& remotePath);  // 完整的本地副本路径
bool sameFileTime(const FILETIME& a, const FILETIME& b);
bool readLocalFileState(const std::wstring& path, std::uint64_t& size, FILETIME& write);
bool looksLikeTextFile(const std::filesystem::path& path);  // 开头有 NUL 就当二进制
std::wstring editorDisplayName();

// ---------------------------------------------------------------- 任务表

File* find(UINT_PTR connectionId, const std::string& remote);
void drop(UINT_PTR connectionId);  // 连接关闭：取消并移除该连接的全部副本

// ---------------------------------------------------------------- 状态机

// 下载 / 回传结束的统一收尾；返回 true 表示这个事件属于编辑流程。
bool finishDownload(const std::string& remote, bool ok);
bool finishUpload(const std::string& remote, bool ok, bool outcomeUnknown = false);

void poll();  // 定时扫描本地副本，编辑器停手后自动回传

// 右键「编辑」：下载到本地副本并启动编辑器。entry 必须来自文件面板当前选中项。
void editSelected(const RemoteEntry& entry, bool fsReady, UINT_PTR connectionId,
                  const std::shared_ptr<RemoteFs>& fs, bool systemDefault);

void chooseEditor();  // 「选择文本编辑器…」

}  // namespace rshell::edit

#endif  // _WIN32

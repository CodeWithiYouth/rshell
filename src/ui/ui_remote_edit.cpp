#include "ui_remote_edit.h"

#include <commdlg.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cwchar>

#include "util.h"  // toWide / toUtf8 / homeDirectory / formatBytes / BinaryFile

namespace rshell::edit {

namespace {

State g_state;
Host g_host;

constexpr std::uint64_t kMaxEditableBytes = 8ull * 1024 * 1024;
constexpr ULONGLONG kEditScanMs = 900;     // 多久看一次本地副本
constexpr ULONGLONG kEditQuietMs = 900;    // 编辑器停手多久才回传，避免写一半就上传
constexpr ULONGLONG kEditRetryMs = 15000;  // 回传失败后的自动重试间隔

void status(const std::wstring& text, bool error = false, ULONGLONG durationMs = 4000) {
    if (g_host.status) g_host.status(text, error, durationMs);
}

}  // namespace

State& state() { return g_state; }

void configure(const Host& host) { g_host = host; }

// ---------------------------------------------------------------- 命名与判定

std::string pathHash(const std::string& path) {
    // FNV-1a：只用来给本地目录分桶，不涉及安全
    std::uint64_t hash = 1469598103934665603ull;
    for (unsigned char byte : path) {
        hash ^= byte;
        hash *= 1099511628211ull;
    }
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(hash));
    return text;
}

// 远端文件名不能直接当 Windows 文件名：斜杠、冒号、保留名都要换掉
std::wstring localName(const std::string& remotePath) {
    std::wstring name = toWide(remoteBaseName(remotePath));
    if (name.empty() || name == L"." || name == L"..") name = L"remote-file";
    for (wchar_t& ch : name) {
        if (ch < 32 || wcschr(L"<>:\\\"/|?*", ch) != nullptr) ch = L'_';
    }
    const std::string stem = toLower(toUtf8(name.substr(0, name.find(L'.'))));
    static const char* const reserved[] = {"con",  "prn",  "aux",  "nul",  "com1", "com2",
                                          "com3", "com4", "com5", "com6", "com7", "com8",
                                          "com9", "lpt1", "lpt2", "lpt3", "lpt4", "lpt5",
                                          "lpt6", "lpt7", "lpt8", "lpt9"};
    for (const char* item : reserved) {
        if (stem == item) {
            name = L"_" + name;
            break;
        }
    }
    if (name.size() > 96) {
        const std::size_t dot = findLastOfW(name, L".");
        const std::wstring ext =
            (dot != std::wstring::npos && name.size() - dot <= 12) ? name.substr(dot) : L"";
        name = name.substr(0, 96 - ext.size()) + ext;
    }
    return name;
}

std::wstring localPathFor(const std::string& remotePath) {
    const fs::path dir =
        utf8ToPath(homeDirectory()) / L".rshell" / L"edit" / toWide(pathHash(remotePath));
    return (dir / localName(remotePath)).wstring();
}

bool sameFileTime(const FILETIME& a, const FILETIME& b) {
    return a.dwLowDateTime == b.dwLowDateTime && a.dwHighDateTime == b.dwHighDateTime;
}

bool readLocalFileState(const std::wstring& path, std::uint64_t& size, FILETIME& write) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return false;
    size = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    write = data.ftLastWriteTime;
    return true;
}

// 下载完成后的粗判：开头一小段有 NUL 就当二进制，别把它塞进文本编辑器
bool looksLikeTextFile(const std::filesystem::path& path) {
    BinaryFile in;
    if (!in.openRead(pathToUtf8(path))) return false;
    char buffer[8192];
    const std::size_t count = in.read(buffer, sizeof(buffer));  // 只看开头 8 KB
    if (count == 0) return true;
    const auto* bytes = reinterpret_cast<const unsigned char*>(buffer);
    if (count >= 2 && ((bytes[0] == 0xFF && bytes[1] == 0xFE) ||
                       (bytes[0] == 0xFE && bytes[1] == 0xFF))) {
        return true;  // UTF-16 BOM：NUL 是正常的
    }
    if (count >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF) {
        return std::memchr(buffer + 3, '\0', count - 3) == nullptr;
    }
    return std::memchr(buffer, '\0', count) == nullptr;
}

std::wstring editorDisplayName() {
    if (g_state.editorPath.empty()) return L"系统默认程序";
    const std::wstring name = fs::path(g_state.editorPath).filename().wstring();
    return name.empty() ? g_state.editorPath : name;
}

// ---------------------------------------------------------------- 任务表

File* find(UINT_PTR connectionId, const std::string& remote) {
    for (auto& edit : g_state.files) {
        if (edit.connectionId == connectionId && edit.remote == remote) return &edit;
    }
    return nullptr;
}

void drop(UINT_PTR connectionId) {
    for (auto& edit : g_state.files) {
        if (edit.connectionId == connectionId && edit.cancel) edit.cancel->store(true);
    }
    g_state.files.erase(
        std::remove_if(g_state.files.begin(), g_state.files.end(),
                       [connectionId](const File& edit) {
                           return edit.connectionId == connectionId;
                       }),
        g_state.files.end());
}

// ---------------------------------------------------------------- 状态机

namespace {

bool launchEditor(const std::wstring& local, bool systemDefault) {
    INT_PTR result = 0;
    if (!systemDefault && !g_state.editorPath.empty()) {
        const std::wstring arguments = L"\"" + local + L"\"";
        result = reinterpret_cast<INT_PTR>(ShellExecuteW(g_host.mainWindow(), L"open",
                                                         g_state.editorPath.c_str(),
                                                         arguments.c_str(), nullptr,
                                                         SW_SHOWNORMAL));
    } else {
        result = reinterpret_cast<INT_PTR>(ShellExecuteW(g_host.mainWindow(), L"open",
                                                         local.c_str(), nullptr, nullptr,
                                                         SW_SHOWNORMAL));
    }
    return result > 32;
}

}  // namespace

bool finishDownload(const std::string& remote, bool ok) {
    File* edit = g_host.connectionId ? find(g_host.connectionId(), remote) : nullptr;
    if (!edit || !edit->downloading) return false;
    edit->downloading = false;
    if (!ok) {
        const std::wstring name = edit->name;
        g_state.files.erase(g_state.files.begin() + (edit - g_state.files.data()));
        status(L"无法下载 " + name + L" 用于编辑", true);
        return true;
    }

    const std::wstring name = edit->name;
    const std::wstring local = edit->local;
    if (!looksLikeTextFile(utf8ToPath(toUtf8(local)))) {
        std::error_code ec;
        fs::remove(utf8ToPath(toUtf8(local)), ec);
        g_state.files.erase(g_state.files.begin() + (edit - g_state.files.data()));
        status(name + L" 看起来是二进制文件，未打开编辑器", true);
        if (g_host.foreground && g_host.foreground() && g_host.warn) {
            g_host.warn(L"无法编辑此文件",
                        L"「" + name +
                            L"」看起来不是文本文件。\n可以先用右键菜单里的「下载到本地…」保存，再用其它程序打开。");
        }
        return true;
    }

    std::uint64_t size = 0;
    FILETIME write{};
    if (readLocalFileState(local, size, write)) {
        edit->syncedSize = edit->seenSize = size;
        edit->syncedWrite = edit->seenWrite = write;
        edit->observed = true;
    }
    edit->dirty = false;
    edit->failed = false;
    edit->retryAt = 0;

    if (launchEditor(local, false)) {
        status(L"已打开 " + name + L"，保存后会自动上传到远端", false, 8000);
    } else {
        status(L"无法启动编辑器：" + editorDisplayName(), true);
        if (g_host.foreground && g_host.foreground() && g_host.error) {
            g_host.error(L"无法启动编辑器",
                         L"请确认编辑器还在原来的位置，或在文件面板右键「选择文本编辑器…」重新指定。",
                         g_state.editorPath.empty() ? L"系统默认程序没有打开这个文件。"
                                                    : g_state.editorPath);
        }
    }
    return true;
}

// 回传结束：成功就把当前状态记成新基线；失败保留本地修改并延后重试
bool finishUpload(const std::string& remote, bool ok, bool outcomeUnknown) {
    File* edit = g_host.connectionId ? find(g_host.connectionId(), remote) : nullptr;
    if (!edit || !edit->uploading) return false;
    if (outcomeUnknown) {
        // 远端可能已改动；保留本地副本，停止这个编辑任务的自动回传。
        g_state.files.erase(g_state.files.begin() + (edit - g_state.files.data()));
        return true;
    }
    edit->uploading = false;
    edit->cancel.reset();
    if (!ok) {
        edit->failed = true;
        edit->dirty = true;
        edit->retryAt = GetTickCount64() + kEditRetryMs;
        return true;
    }

    edit->syncedSize = edit->uploadSize;
    edit->syncedWrite = edit->uploadWrite;
    edit->failed = false;
    edit->retryAt = 0;
    // 上传期间编辑器可能又写了一次：保持 dirty，等下一轮再传
    std::uint64_t size = 0;
    FILETIME write{};
    if (readLocalFileState(edit->local, size, write) &&
        (size != edit->syncedSize || !sameFileTime(write, edit->syncedWrite))) {
        edit->seenSize = size;
        edit->seenWrite = write;
        edit->observed = true;
        edit->dirty = true;
        edit->changedAt = GetTickCount64();
    } else {
        edit->dirty = false;
    }
    status(L"已把 " + edit->name + L" 的修改保存到远端", false, 6000);
    return true;
}

void poll() {
    if (g_state.files.empty()) return;
    const ULONGLONG now = GetTickCount64();
    const UINT_PTR connection = g_host.connectionId ? g_host.connectionId() : 0;
    for (auto it = g_state.files.begin(); it != g_state.files.end();) {
        if (it->downloading || it->uploading) {
            ++it;
            continue;
        }
        if (now - it->lastScan < kEditScanMs) {
            ++it;
            continue;
        }
        it->lastScan = now;
        std::shared_ptr<RemoteFs> remote = it->fs.lock();
        if (!remote) {
            it = g_state.files.erase(it);
            continue;
        }
        std::uint64_t size = 0;
        FILETIME write{};
        if (!readLocalFileState(it->local, size, write)) {
            // 本地副本被删掉了（用户手动清理或编辑器改名），停止跟踪
            it = g_state.files.erase(it);
            continue;
        }
        if (!it->observed || size != it->seenSize || !sameFileTime(write, it->seenWrite)) {
            it->seenSize = size;
            it->seenWrite = write;
            it->observed = true;
            if (size != it->syncedSize || !sameFileTime(write, it->syncedWrite)) {
                it->dirty = true;
                it->changedAt = now;
            } else {
                it->dirty = false;
            }
        }
        if (!remote->running() || !it->dirty || now - it->changedAt < kEditQuietMs ||
            now < it->retryAt) {
            ++it;
            continue;
        }

        it->uploading = true;
        it->uploadSize = it->seenSize;
        it->uploadWrite = it->seenWrite;
        it->cancel = std::make_shared<std::atomic<bool>>(false);
        if (g_host.foreground && g_host.foreground() && it->connectionId == connection) {
            status(L"正在把 " + it->name + L" 的修改保存到远端…");
        }
        remote->upload(toUtf8(it->local), it->remote, it->cancel);
        ++it;
    }
}

void editSelected(const RemoteEntry& entry, bool fsReady, UINT_PTR connectionId,
                  const std::shared_ptr<RemoteFs>& fs, bool systemDefault) {
    if (!entry.isFile()) {
        status(L"请先选择一个文件再编辑", true);
        return;
    }
    if (!fsReady) {
        if (g_host.warn) g_host.warn(L"SFTP 未就绪", L"文件通道还没连上，请稍后再试。");
        return;
    }

    // 已经在编辑同一个文件：直接重新打开本地副本，别再下载一次覆盖未保存的修改
    if (File* open = find(connectionId, entry.path)) {
        if (open->downloading) {
            status(L"文件还在下载，完成后会自动打开编辑器…", false, 6000);
            return;
        }
        if (launchEditor(open->local, systemDefault)) {
            status(L"已打开 " + open->name + L"，保存后会自动上传到远端", false, 8000);
        } else {
            status(L"无法启动编辑器：" + editorDisplayName(), true);
        }
        return;
    }

    if (entry.size > kMaxEditableBytes) {
        if (g_host.warn) {
            g_host.warn(L"文件太大",
                        L"「" + toWide(entry.name) + L"」有 " + toWide(formatBytes(entry.size)) +
                            L"，超过在线编辑上限 8 MB。\n请先用右键菜单里的「下载到本地…」保存。");
        }
        return;
    }

    const std::wstring local = localPathFor(entry.path);
    std::error_code ec;
    fs::create_directories(utf8ToPath(toUtf8(local)).parent_path(), ec);
    fs::remove(utf8ToPath(toUtf8(local)), ec);  // 清掉上次遗留的副本，免得和这次下载混在一起

    auto cancel = std::make_shared<std::atomic<bool>>(false);
    File edit;
    edit.connectionId = connectionId;
    edit.remote = entry.path;
    edit.local = local;
    edit.name = toWide(entry.name);
    edit.fs = fs;
    edit.downloading = true;
    edit.cancel = cancel;
    g_state.files.push_back(std::move(edit));

    if (g_host.addDownloadTask)
        g_host.addDownloadTask(entry.path, toWide(entry.name), entry.size, cancel);
    fs->download(entry.path, toUtf8(local), cancel);
    status(L"正在下载 " + toWide(entry.name) + L" 以便编辑…");
}

void chooseEditor() {
    std::vector<wchar_t> path(4096, L'\0');
    if (!g_state.editorPath.empty()) {
        wcsncpy_s(path.data(), path.size(), g_state.editorPath.c_str(), _TRUNCATE);
    }
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_host.mainWindow ? g_host.mainWindow() : nullptr;
    ofn.lpstrFile = path.data();
    ofn.nMaxFile = static_cast<DWORD>(path.size());
    ofn.lpstrFilter = L"程序 (*.exe)\0*.exe\0所有文件\0*.*\0\0";
    ofn.lpstrTitle = L"选择文本编辑器";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (!GetOpenFileNameW(&ofn)) return;

    g_state.editorPath = path.data();
    if (g_host.saveLayout) g_host.saveLayout();
    status(L"文本编辑器已设置为 " + editorDisplayName(), false, 8000);
}

}  // namespace rshell::edit

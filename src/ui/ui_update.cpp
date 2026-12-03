// ui_update.cpp - 检查更新的界面部分（对外语义见 ui_update.h）
#include "ui_update.h"

#ifdef _WIN32

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <string>
#include <thread>

#include "ui_dialog.h"  // 字体由 dlg::configureFonts() 交下来
#include "ui_gdi.h"
#include "ui_log.h"
#include "ui_message.h"
#include "ui_metrics.h"
#include "ui_post.h"
#include "ui_theme.h"
#include "util.h"

namespace rshell::updateui {

namespace {

// 状态栏怎么写、主窗口要不要重排、程序是不是正在退出（见 ui_update.h 的 Host）
Host g_host;

HFONT tinyFont() { return dlg::style().fonts.tiny; }

// 发布页：GitHub 那边拿不到返回值、或者还没检查过时，胶囊就指这里
constexpr char kReleasesPage[] = "https://github.com/CodeWithiYouth/rshell/releases";

// 当前程序自己的路径：更新助手要把这个文件换掉。取不到就返回空串
std::wstring executablePath() {
    wchar_t executable[32768]{};
    const DWORD length =
        GetModuleFileNameW(nullptr, executable, static_cast<DWORD>(std::size(executable)));
    if (!length || length >= std::size(executable)) return std::wstring();
    return std::wstring(executable, length);
}

void status(const std::wstring& text, bool error) {
    if (g_host.status) g_host.status(text, error);
}

}  // namespace

void configure(const Host& host) { g_host = host; }

void seedFallback(State& state) {
    if (!state.tag.empty()) return;
    state.tag = std::string("v") + appVersion();
    state.url = kReleasesPage;
}

void start(State& state, HWND window, bool manual) {
    if (!window) return;
    state.checkManual = manual;
    std::thread([window]() {
        ReleaseInfo info = fetchLatestRelease(appVersion());
        if (g_host.closing && g_host.closing()) return;
        ui::postPayload(window, kAvailableMessage, 0, new ReleaseInfo(std::move(info)));
    }).detach();
}

// 收到检查结果：版本胶囊始终指向最新发布；有新版时额外用强调色并提示一次
void handleResult(State& state, HWND window, const ReleaseInfo& info) {
    const std::wstring current = toWide(appVersion());
    const bool manual = state.checkManual;
    state.checkManual = false;

    if (!info.ok) {
        guiLog("检查更新失败：" + info.error);
        if (manual) {
            msg::messageInfo(L"检查更新失败",
                             L"没能连上 GitHub：\n" + toWide(info.error) +
                                 L"\n\n可以稍后再试，或直接打开 " + toWide(kReleasesPage));
        }
        return;
    }
    guiLog("检查更新：" + info.tag + "（当前 " + std::string(appVersion()) + "）");
    // 不管有没有新版，都把最新发布号挂在标题栏：点一下就能去 Release 页面
    if (!info.tag.empty()) {
        state.tag = info.tag;
        state.url = info.url.empty() ? std::string(kReleasesPage) : info.url;
        state.newer = info.newer;
        state.release = info;
        if (g_host.relayout) g_host.relayout();
    }
    if (!info.newer) {
        if (manual)
            msg::messageInfo(L"已是最新版本", L"当前版本 " + current + L"，没有更新的发布。");
        return;
    }

    status(L"发现新版本 " + toWide(info.tag) + L"，点标签栏右上角可以查看", false);
    if (manual) prompt(state, window);
}

msg::MessageSpec promptSpec(const ReleaseInfo& info) {
    msg::MessageSpec spec;
    spec.kind = 3;
    spec.title = L"发现新版本 " + toWide(info.tag);
    spec.text = L"当前版本 " + toWide(appVersion()) + L"，最新版本 " + toWide(info.tag) +
                L"。是否下载更新并重启？\n\n更新将关闭当前连接和正在进行的传输。";
    spec.buttons = {L"是", L"GitHub", L"否"};
    spec.defaultIndex = 2;
    return spec;
}

void prompt(State& state, HWND window) {
    if (!state.newer) {
        openInBrowser(state.url);
        return;
    }
    const int choice = msg::showMessage(promptSpec(state.release));
    if (choice == 0) beginDownload(state, window);
    else if (choice == 1) openInBrowser(state.url);
}

void beginDownload(State& state, HWND window) {
    if (state.downloading) {
        status(L"正在下载更新，请稍候…", false);
        return;
    }
    const std::wstring path = executablePath();
    if (path.empty()) {
        msg::messageError(L"无法更新", L"无法确定当前程序的位置。");
        return;
    }
    const ReleaseInfo release = state.release;
    state.downloading = true;
    status(L"正在下载并校验 " + toWide(release.tag) + L" …", false);
    std::thread([window, release, path]() {
        std::unique_ptr<UpdateDownload> result(new UpdateDownload(downloadRelease(release, path)));
        // 交出去之后就读不到 stagedPath 了，先把半截文件的路径记下来
        const std::wstring staged = result->stagedPath;
        const bool closing = g_host.closing && g_host.closing();
        const bool delivered =
            closing ? false : ui::postPayload(window, kDownloadedMessage, 0, result.release());
        if (!delivered && !staged.empty()) DeleteFileW(staged.c_str());
    }).detach();
}

void finishDownload(State& state, HWND window, const UpdateDownload* result) {
    state.downloading = false;
    if (!result) return;
    if (g_host.closing && g_host.closing()) {
        if (!result->stagedPath.empty()) DeleteFileW(result->stagedPath.c_str());
        return;
    }
    if (!result->ok) {
        status(L"更新下载失败", true);
        msg::messageError(L"更新失败", L"无法下载或验证更新，当前程序没有改变。",
                          toWide(result->error));
        return;
    }
    std::string error;
    const std::wstring path = executablePath();
    if (path.empty() || !launchUpdateHelper(path, result->stagedPath, error)) {
        DeleteFileW(result->stagedPath.c_str());
        status(L"更新启动失败", true);
        msg::messageError(L"更新失败", L"无法启动更新助手，当前程序没有改变。", toWide(error));
        return;
    }
    PostMessageW(window, WM_CLOSE, 0, 0);
}

// 版本提示：贴在连接状态药丸左边，点一下打开发布页。
// 有新版本时用强调色和 ↑；没有新版时显示当前发布号，保持可点击。
void paintChip(HDC dc, int titleHeight, int pillLeft, State& state) {
    if (state.tag.empty()) {
        state.chip = RECT{};
        return;
    }
    const std::wstring label = (state.newer ? L"↑ " : L"") + toWide(state.tag);
    const int chipH = dp(20);
    const int chipW = ui::textWidth(dc, label, tinyFont()) + dp(18);
    state.chip = RECT{pillLeft - dp(8) - chipW, (titleHeight - chipH) / 2, pillLeft - dp(8),
                      (titleHeight - chipH) / 2 + chipH};
    const std::uint32_t chipBg =
        state.newer ? ui::mix(ui::accent, ui::bgPanel, state.chipHover ? 0.68 : 0.84)
                    : (state.chipHover ? ui::bgHover : ui::bgCard);
    const std::uint32_t chipBorder =
        state.newer ? ui::mix(ui::accent, ui::bgPanel, 0.45) : ui::borderSoft;
    ui::fillRoundRect(dc, state.chip, chipH / 2, chipBg, chipBorder);
    ui::drawText(dc, label, state.chip, state.newer ? ui::accent : ui::textDim, tinyFont(),
                 DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

bool chipHit(const State& state, POINT client) {
    return !IsRectEmpty(&state.chip) && PtInRect(&state.chip, client) != FALSE;
}

bool hoverChip(State& state, POINT client) {
    const bool hit = chipHit(state, client);
    if (hit == state.chipHover) return false;
    state.chipHover = hit;
    return true;
}

std::wstring hoverHint(const State& state) {
    if (!state.chipHover || state.tag.empty()) return std::wstring();
    return state.newer ? L"点击选择更新方式"
                       : L"点击打开 " + toWide(state.tag) + L" 的 Release 页面";
}

void clickChip(State& state, HWND window) {
    guiLog("点击更新提示：" + state.url);
    prompt(state, window);
}

}  // namespace rshell::updateui

#endif  // _WIN32

#include "ui_statusbar.h"

#include <algorithm>
#include <string>
#include <vector>

#include "ui_dialog.h"      // 收起 / 重连那两颗小按钮
#include "ui_gdi.h"         // fillRect / drawHLine / fillCircle / drawText / textWidth / wrappedHeight
#include "ui_metrics.h"     // dp()
#include "ui_text.h"        // formatPercent
#include "ui_theme.h"       // 颜色与 mix
#include "util.h"           // toWide

namespace rshell::statusui {
namespace {

std::wstring formatLoad(double value) {
    wchar_t buf[32];
    swprintf_s(buf, L"%.2f", value);
    return buf;
}

std::wstring formatGigabytes(std::uint64_t kb) {
    wchar_t buf[32];
    swprintf_s(buf, L"%.1fG", kb / 1048576.0);
    return buf;
}

// 详情弹窗是本模块自己的窗口：句柄和文案都收在这里，宿主只经 hint() 看得见
HWND s_hint = nullptr;
std::wstring s_hintText;
HFONT s_hintFont = nullptr;

LRESULT CALLBACK hintProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCDESTROY && s_hint == hwnd) s_hint = nullptr;
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        ui::fillRoundRect(dc, rc, dp(8), ui::bgCard, ui::border);
        InflateRect(&rc, -dp(12), -dp(10));
        ui::drawText(dc, s_hintText, rc, ui::text, s_hintFont, DT_LEFT | DT_TOP | DT_WORDBREAK);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

std::wstring statsLine(const RemoteStats& s) {
    if (!s.valid) return std::wstring();
    std::wstring out = L"负载 " + formatLoad(s.load1) + L"  " + formatLoad(s.load5) + L"  " +
                       formatLoad(s.load15);
    if (s.cpuPercent >= 0) out += L"   ·   CPU " + formatPercent(s.cpuPercent);
    if (s.memTotalKb > 0) {
        const std::uint64_t used = s.memTotalKb > s.memAvailKb ? s.memTotalKb - s.memAvailKb : 0;
        out += L"   ·   内存 " + formatGigabytes(used) + L"/" + formatGigabytes(s.memTotalKb);
    }
    if (s.diskTotalKb > 0) {
        out += L"   ·   磁盘 " +
               formatPercent(static_cast<double>(s.diskUsedKb) * 100.0 /
                             static_cast<double>(s.diskTotalKb));
    }
    if (s.latencyMs >= 0) out += L"   ·   " + std::to_wstring(s.latencyMs) + L" ms";
    return out;
}

std::wstring termInfoText(const State& state) {
    return std::to_wstring(state.termCols) + L" × " + std::to_wstring(state.termRows) +
           L"   ·   回滚 " + std::to_wstring(state.termScrollback) + L"   ·   字号 " +
           std::to_wstring(state.fontSize);
}

std::wstring connectionText(const State& state) {
    const bool connected = state.shellRunning;
    std::wstring text = state.connecting ? L"终端连接中" : (connected ? L"终端已连" : L"终端已断开");
    if (connected) {
        text += state.fsReady ? L" · 文件已连" :
                (state.fsRecoveryPending ? L" · 文件重试中" :
                 (state.fsFailed ? L" · 文件失败" : L" · 文件连接中"));
    }
    if (!state.session.empty()) text += L" · " + toWide(state.session);
    return text;
}

std::wstring detailsText(const State& state) {
    std::wstring text = connectionText(state);
    if (state.fsFailed && !state.fsError.empty())
        text += L"\n文件通道：" + toWide(state.fsError).substr(0, 400) + L"\n可在文件面板重试。";
    if (state.noticeActive) text += L"\n" + state.notice.substr(0, 400);
    if (state.stats && state.stats->valid) {
        const RemoteStats& stats = *state.stats;
        text += L"\n" + toWide(stats.host) + L" · " + toWide(stats.os) +
                L" · " + std::to_wstring(stats.cores) + L" 核\n" + statsLine(stats);
        text += L"\n采样耗时包含远端命令执行，不等同于纯网络 RTT。";
    }
    text += L"\n终端 " + termInfoText(state);
    text += state.vaultUnlocked ? L"\n保险库已解锁：密钥仍在内存中" :
        (state.vaultFile ? L"\n保险库已锁定" : L"\n保险库未创建");
    if (state.transfers && transfersui::failedCount(*state.transfers))
        text += L"\n存在失败传输，点击右侧传输入口查看。";
    return text;
}

std::wstring compactStatsText(HDC dc, const State& state, int width) {
    if (!state.stats || !state.stats->valid || width <= 0) return L"";
    const RemoteStats& stats = *state.stats;
    std::vector<std::wstring> parts;
    if (stats.cpuPercent >= 0) parts.push_back(L"CPU " + formatPercent(stats.cpuPercent));
    if (stats.memTotalKb > 0) {
        const auto used = stats.memTotalKb - std::min(stats.memTotalKb, stats.memAvailKb);
        parts.push_back(L"内存 " + formatPercent(100.0 * used / stats.memTotalKb));
    }
    const std::wstring disk = stats.diskTotalKb > 0 ?
        L"磁盘 " + formatPercent(100.0 * stats.diskUsedKb / stats.diskTotalKb) : L"";
    if (!disk.empty()) parts.push_back(disk);
    if (stats.latencyMs >= 0) parts.push_back(L"采样 " + std::to_wstring(stats.latencyMs) + L"ms");
    for (;;) {
        std::wstring text;
        for (const auto& part : parts) { if (!text.empty()) text += L"   "; text += part; }
        if (ui::textWidth(dc, text, state.fonts.ui) <= width || parts.empty()) return text;
        const auto diskPart = std::find(parts.begin(), parts.end(), disk);
        if (!disk.empty() && diskPart != parts.end()) parts.erase(diskPart);
        else parts.pop_back();
    }
}

Layout statusGeometry(const State& state, const RECT& client) {
    Layout layout;
    const int y = client.bottom - state.height;
    const int top = y + dp(4), bottom = client.bottom - dp(4);
    layout.connection = RECT{dp(24), y, std::clamp<int>(client.right / 4, dp(160), dp(240)), client.bottom};
    layout.transfer = RECT{client.right - dp(182), top, client.right - dp(14), bottom};
    int right = layout.transfer.left - dp(12);
    if (state.vaultUnlocked) {
        layout.vault = RECT{right - dp(108), top, right, bottom};
        right = layout.vault.left - dp(12);
    }
    if ((!state.connecting && !state.shellRunning && state.sessionSelected) ||
        (state.shellRunning && state.fsFailed && !state.fsRecoveryPending)) {
        layout.reconnect = RECT{right - dp(76), top, right, bottom};
        right = layout.reconnect.left - dp(12);
    }
    const int left = layout.connection.right + dp(16);
    if (state.noticeError && !state.notice.empty() && right - left >= dp(56)) {
        layout.dismiss = RECT{right - dp(22), top, right, bottom};
        right = layout.dismiss.left - dp(4);
    }
    layout.content = RECT{left, y, std::max(left, right), client.bottom};
    return layout;
}

transfersui::Hit hitTransfers(const transfersui::Panel& panel, const State& state, HWND hwnd,
                              const POINT& pt) {
    transfersui::Hit hit;
    if (!hwnd) return hit;
    if (state.height > 0) {
        RECT client{};
        GetClientRect(hwnd, &client);
        const RECT chip = statusGeometry(state, client).transfer;
        if (chip.right > chip.left && PtInRect(&chip, pt)) {
            hit.chip = true;
            return hit;
        }
    }
    return transfersui::hit(panel, hwnd, pt);
}

int transferIdAt(const transfersui::Panel& panel, int index) {
    if (index < 0 || index >= static_cast<int>(panel.tasks.size())) return 0;
    return panel.tasks[static_cast<std::size_t>(index)].id;
}

void paintStatusBar(HDC dc, const RECT& client, const State& state) {
    const int h = state.height;
    if (h <= 0) return;
    const int y = client.bottom - h;
    const Layout layout = statusGeometry(state, client);
    ui::fillRect(dc, RECT{0, y, client.right, client.bottom}, ui::bgPanel);
    ui::drawHLine(dc, 0, client.right, y, ui::border);
    if (state.dotGlow > 0.0f)
        ui::fillCircle(dc, dp(14), y + h / 2, dp(7),
                       ui::mix(ui::bgPanel, state.dotColor, state.dotGlow * 0.35));
    ui::fillCircle(dc, dp(14), y + h / 2, dp(3), state.dotColor);
    ui::drawText(dc, connectionText(state), layout.connection, ui::text, state.fonts.ui,
                 DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    ui::fillRect(dc, RECT{layout.content.left - dp(8), y + dp(10), layout.content.left - dp(8) + 1,
                          client.bottom - dp(10)}, ui::borderSoft);

    const std::wstring content = state.noticeActive ? state.notice :
        (state.showTermInfo ? termInfoText(state) :
         compactStatsText(dc, state, layout.content.right - layout.content.left));
    ui::drawText(dc, content, layout.content,
                 state.noticeActive && state.noticeError ? ui::danger : ui::textDim,
                 state.fonts.ui, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    if (layout.dismiss.right > layout.dismiss.left)
        dlg::paintButton(dc, layout.dismiss, L"×", false, state.hoverAction == 2, false, false, true);
    if (layout.reconnect.right > layout.reconnect.left)
        dlg::paintButton(dc, layout.reconnect, state.shellRunning ? L"重试文件" : L"重新连接",
                         false, state.hoverAction == 1, false, false, true);
    if (layout.vault.right > layout.vault.left) {
        ui::fillRoundRect(dc, layout.vault, dp(5), ui::mix(ui::accent, ui::bgPanel, 0.85));
        ui::drawText(dc, L"保险库 已解锁", layout.vault, ui::textDim, state.fonts.ui,
                     DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    if (state.transfers)
        transfersui::drawChip(dc, *state.transfers, layout.transfer, state.transfers->hoverChip,
                              state.fonts.transfers);
}

void showStatusHint(HINSTANCE inst, HWND owner, const POINT& point, const State& state) {
    RECT client;
    GetClientRect(owner, &client);
    if (point.y < client.bottom - state.height) return;
    static bool registered = false;
    constexpr wchar_t name[] = L"RshellStatusHint";
    if (!registered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = hintProc;
        wc.hInstance = inst;
        wc.lpszClassName = name;
        registered = RegisterClassW(&wc) != 0;
        if (!registered) return;
    }
    if (!s_hint)
        s_hint = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
            name, L"", WS_POPUP, 0, 0, 0, 0, owner, nullptr, inst, nullptr);
    if (!s_hint) return;
    s_hintText = detailsText(state);
    s_hintFont = state.fonts.ui;
    POINT anchor{point.x, client.bottom - state.height - dp(6)};
    ClientToScreen(owner, &anchor);
    MONITORINFO monitor{sizeof(MONITORINFO)};
    if (!GetMonitorInfoW(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), &monitor)) return;
    const int width = std::min<int>(dp(400), monitor.rcWork.right - monitor.rcWork.left - dp(20));
    HDC dc = GetDC(owner);
    const int textHeight = ui::wrappedHeight(dc, s_hintText, s_hintFont, width - dp(24));
    ReleaseDC(owner, dc);
    const int height = std::min<int>(textHeight + dp(20), monitor.rcWork.bottom - monitor.rcWork.top - dp(20));
    const int x = std::clamp<int>(anchor.x, monitor.rcWork.left + dp(10), monitor.rcWork.right - width - dp(10));
    const int y = std::max<int>(monitor.rcWork.top + dp(10), anchor.y - height);
    SetWindowPos(s_hint, HWND_TOPMOST, x, y, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(s_hint, nullptr, FALSE);
}

void hideStatusHint() {
    if (s_hint) ShowWindow(s_hint, SW_HIDE);
}

HWND hint() { return s_hint; }

}  // namespace rshell::statusui
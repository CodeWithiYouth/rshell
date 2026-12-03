// ui_mcp_approval.cpp - MCP 高危工具的悬浮审批卡（对外语义见 ui_mcp_approval.h）
#include "ui_mcp_approval.h"

#ifdef _WIN32

#include <windowsx.h>

#include <algorithm>
#include <cstdint>
#include <deque>
#include <utility>
#include <vector>

#include "ui_dialog.h"  // 卡片画法、字体、实例都从 dlg::style() 拿
#include "ui_gdi.h"
#include "ui_metrics.h"
#include "ui_post.h"
#include "ui_theme.h"
#include "util.h"

namespace rshell::mcpui {

namespace {

constexpr wchar_t kCardClass[] = L"RshellMcpApprovalCard";

// 主窗口在哪、是不是正在退出（见 ui_mcp_approval.h 的 Host）
Host g_host;

// 卡片用的字体就是对话框层那份：正文用 ui，命令正文用等宽 mono
HFONT uiFont() { return dlg::style().fonts.ui; }
HFONT monoFont() { return dlg::style().fonts.mono; }

HWND hostWindow() { return g_host.mainWindow ? g_host.mainWindow() : nullptr; }

LRESULT CALLBACK cardProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

// 卡片自己的状态：一条待确认请求 + 它的那个窗口
struct Card {
    Request* request = nullptr;
    HWND window = nullptr;
    HWND command = nullptr;
    std::wstring title;
    std::wstring subtitle;
    std::wstring header;
    std::wstring body;
    int headerHeight = 0;
    int hover = -1;  // 0=允许 1=拒绝
    bool finished = false;
};

std::deque<Request*> g_queue;
Card* g_card = nullptr;

// 唤醒等在另一头的 HTTP 线程。这份 Request 由调用方交出，这里负责 delete。
void resolveRequest(Request* request, bool approved) {
    if (!request) return;
    {
        std::lock_guard<std::mutex> lock(request->decision->mutex);
        request->decision->decided = true;
        request->decision->approved = approved;
    }
    request->decision->cv.notify_all();
    delete request;
}

void finishCard(bool approved) {
    Card* state = g_card;
    if (!state || state->finished) return;
    state->finished = true;
    Request* request = state->request;
    state->request = nullptr;
    resolveRequest(request, approved);
    if (state->window && IsWindow(state->window)) DestroyWindow(state->window);
}

// 卡片底部那两个按钮：右下角是「拒绝」，「允许」在它左边
Buttons buttonsAt(const RECT& rc) {
    const int w = dp(96);
    const int h = dp(32);
    const int gap = dp(10);
    const int margin = dp(20);
    const int y = rc.bottom - margin - h;
    Buttons buttons;
    buttons.deny = RECT{rc.right - margin - w, y, rc.right - margin, y + h};
    buttons.allow = RECT{buttons.deny.left - gap - w, y, buttons.deny.left - gap, y + h};
    return buttons;
}

bool cardFollowsMain() {
    const HWND window = hostWindow();
    return window && IsWindow(window) && IsWindowVisible(window) && !IsIconic(window);
}

// 后台请求到达时如果主窗口最小化/隐藏，先把它恢复出来，再把卡片贴到右上角。
// 这里不额外调用 SetForegroundWindow：卡片本身置顶，主窗口恢复后用户能看到。
void raiseMainWindow() {
    const HWND window = hostWindow();
    if (!window || !IsWindow(window)) return;
    if (IsIconic(window)) {
        ShowWindow(window, SW_RESTORE);
    } else if (!IsWindowVisible(window)) {
        ShowWindow(window, SW_SHOW);
    }
}

RECT workArea(bool followMain) {
    POINT cursor{};
    GetCursorPos(&cursor);
    const HMONITOR monitor =
        followMain ? MonitorFromWindow(hostWindow(), MONITOR_DEFAULTTONEAREST)
                   : MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    RECT work{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    if (GetMonitorInfoW(monitor, &info)) work = info.rcWork;
    return work;
}

// 卡片贴在主窗口右上角（标题栏下方）；主窗口不在时退回鼠标所在显示器的右上角。
void placeAt(int width, int height, bool followMain, int& x, int& y, RECT& work) {
    work = workArea(followMain);
    RECT anchor{};
    if (followMain && GetWindowRect(hostWindow(), &anchor)) {
        x = std::min<int>(anchor.right, work.right) - width - dp(24);
        y = std::max<int>(anchor.top, work.top) + dp(64);
    } else {
        x = static_cast<int>(work.right) - width - dp(24);
        y = static_cast<int>(work.top) + dp(64);
    }
    x = std::clamp(x, static_cast<int>(work.left), static_cast<int>(work.right) - width);
    y = std::clamp(y, static_cast<int>(work.top), static_cast<int>(work.bottom) - height);
}

void paintContent(HDC dc, HWND hwnd) {
    auto* state = reinterpret_cast<Card*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!state) return;
    RECT rc;
    GetClientRect(hwnd, &rc);
    RECT textRc{dp(20), dp(56), rc.right - dp(20), dp(56) + state->headerHeight};
    ui::drawText(dc, state->header, textRc, ui::text, uiFont(),
                 DT_LEFT | DT_TOP | DT_WORDBREAK);
    const Buttons buttons = buttonsAt(rc);
    dlg::paintButton(dc, buttons.allow, L"允许执行", false, state->hover == 0, false, false, true);
    dlg::paintButton(dc, buttons.deny, L"拒绝", true, state->hover == 1, false, false, true);
}

void paintCard(HWND hwnd) {
    auto* state = reinterpret_cast<Card*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!state) return;
    dlg::paintDialog(hwnd, state->title, state->subtitle, [&](HDC dc) {
        paintContent(dc, hwnd);
    });
}

void layoutCard(Card* state) {
    if (!state || !state->window || !state->command) return;
    RECT rc;
    GetClientRect(state->window, &rc);
    const int left = dp(20);
    const int right = rc.right - dp(20);
    const int top = dp(56) + state->headerHeight + dp(10);
    const int bottom = std::max<int>(top + dp(48), static_cast<int>(rc.bottom) - dp(64));
    MoveWindow(state->command, left, top, std::max(dp(40), right - left), bottom - top, TRUE);
}

// 卡片不是模态的，也不设 owner：主窗口最小化时它仍然能显示在桌面上。
void showCard(Request* request) {
    if (!request) return;
    if (g_card) {
        g_queue.push_back(request);
        return;
    }

    // 主窗口最小化/隐藏时先把界面恢复出来，否则用户只能看到一个孤立的审批卡。
    raiseMainWindow();

    static bool registered = false;
    if (!registered) {
        dlg::registerWindowClass(cardProc, kCardClass, CS_DROPSHADOW);
        registered = true;
    }

    auto* state = new Card();
    state->request = request;
    state->title = request->info.dangerous ? L"MCP 危险操作确认" : L"MCP 高危操作确认";
    state->subtitle = L"确认后才会发送到远端";

    const std::wstring host =
        request->hostLabel.empty() ? std::wstring(L"当前会话") : toWide(request->hostLabel);
    state->header = L"目标主机：" + host;
    if (!request->intent.empty()) {
        bool intentTruncated = false;
        const std::string intent = truncateUtf8(request->intent, 200, intentTruncated);
        state->header += L"\n操作意图：" + toWide(intent + (intentTruncated ? "…" : ""));
    }
    // run_command 的 detail 就是完整命令，不再重复显示「执行命令：首行」。
    // write_file 才需要 path/大小这种摘要。
    if (request->info.name == "write_file") {
        state->header += L"\n" + toWide(request->info.summary);
    }
    state->header += L"\n外部 MCP 客户端请求执行以下操作：";
    // 只读 EDIT 只认 CRLF；命令里的 LF 直接塞进去会被拼成一行。
    {
        const std::wstring wide = toWide(request->info.detail);
        state->body.reserve(wide.size() + wide.size() / 16 + 8);
        for (wchar_t ch : wide) {
            if (ch == L'\n' && (state->body.empty() || state->body.back() != L'\r')) {
                state->body.push_back(L'\r');
            }
            state->body.push_back(ch);
        }
    }

    const bool followMain = cardFollowsMain();
    const RECT work = workArea(followMain);
    const int width = dp(560);
    const int clampedWidth = std::min(width, static_cast<int>(work.right - work.left) - dp(24));

    const int textWidthPx = clampedWidth - dp(40);
    HDC dc = GetDC(hostWindow());
    HFONT font = uiFont() ? uiFont() : monoFont();
    const int measured = ui::wrappedHeight(dc, state->header, font, textWidthPx);
    ReleaseDC(hostWindow(), dc);
    state->headerHeight = std::min<int>(std::max<int>(dp(22), measured), dp(170));

    int height = std::max(dp(360), dp(56) + state->headerHeight + dp(170));
    height = std::min(height, dp(560));
    height = std::min(height, static_cast<int>(work.bottom - work.top) - dp(24));
    int x = 0;
    int y = 0;
    RECT placedWork{};
    placeAt(clampedWidth, height, followMain, x, y, placedWork);

    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kCardClass,
                                state->title.c_str(),
                                WS_POPUP | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, x, y,
                                clampedWidth, height, nullptr, nullptr, dlg::style().instance,
                                state);
    if (!hwnd) {
        resolveRequest(request, false);
        delete state;
        return;
    }
    g_card = state;
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
}

LRESULT CALLBACK cardProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* state = reinterpret_cast<Card*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    if (msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORSTATIC) {
        HDC dc = reinterpret_cast<HDC>(wp);
        SetTextColor(dc, toColorRef(ui::text));
        SetBkColor(dc, toColorRef(dlg::bgInput));
        return reinterpret_cast<LRESULT>(dlg::editBrush());
    }

    switch (msg) {
        case WM_CREATE: {
            const auto* create = reinterpret_cast<CREATESTRUCTW*>(lp);
            state = reinterpret_cast<Card*>(create->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
            state->window = hwnd;
            state->command = CreateWindowExW(
                0, L"EDIT", L"",
                WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY |
                    ES_AUTOVSCROLL | ES_NOHIDESEL,
                0, 0, 10, 10, hwnd, nullptr, dlg::style().instance, nullptr);
            if (state->command) {
                SendMessageW(state->command, WM_SETFONT,
                             reinterpret_cast<WPARAM>(monoFont() ? monoFont() : uiFont()), TRUE);
                SetWindowTextW(state->command, state->body.c_str());
            }
            layoutCard(state);
            return 0;
        }
        case WM_SIZE:
            layoutCard(state);
            return 0;
        case WM_PAINT:
            paintCard(hwnd);
            return 0;
        case WM_PRINTCLIENT: {
            HDC dc = reinterpret_cast<HDC>(wp);
            RECT rc;
            GetClientRect(hwnd, &rc);
            ui::fillRect(dc, rc, dlg::bgCard);
            dlg::paintFrame(dc, rc, state ? state->title : std::wstring(),
                            state ? state->subtitle : std::wstring(), dlg::closeHover(hwnd));
            paintContent(dc, hwnd);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_MOUSEMOVE: {
            if (!state) return 0;
            dlg::trackCloseHover(hwnd, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            RECT rc;
            GetClientRect(hwnd, &rc);
            const Buttons buttons = buttonsAt(rc);
            const POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            const int hover = PtInRect(&buttons.allow, pt) ? 0
                              : (PtInRect(&buttons.deny, pt) ? 1 : -1);
            if (hover != state->hover) {
                state->hover = hover;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            RECT rc;
            GetClientRect(hwnd, &rc);
            const POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (dlg::isOnCloseButton(hwnd, pt)) {
                finishCard(false);
                return 0;
            }
            const Buttons buttons = buttonsAt(rc);
            if (PtInRect(&buttons.deny, pt)) {
                finishCard(false);
                return 0;
            }
            if (PtInRect(&buttons.allow, pt)) {
                finishCard(true);
                return 0;
            }
            return 0;
        }
        case WM_NCHITTEST: return dlg::hitTestDialog(hwnd, lp);
        case WM_CLOSE:
            finishCard(false);
            return 0;
        case WM_NCDESTROY: {
            if (state) {
                // 系统直接销毁（退出、桌面切换）时按拒绝处理，别让 HTTP 线程悬着。
                resolveRequest(state->request, false);
                state->request = nullptr;
                if (g_card == state) g_card = nullptr;
                delete state;
            }
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            if (!g_queue.empty()) {
                Request* next = g_queue.front();
                g_queue.pop_front();
                ui::postPayload(hostWindow(), kRequestMessage, 0, next);
            }
            return 0;
        }
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

void configure(const Host& host) { g_host = host; }

Buttons buttons(const RECT& client) { return buttonsAt(client); }

bool requestApproval(const ai::ToolRequestInfo& info, const std::string& hostLabel,
                     const std::string& intent) {
    const HWND window = hostWindow();
    if (!window) return false;
    auto decision = std::make_shared<Decision>();
    auto* request = new Request{info, hostLabel, intent, decision};
    if (!ui::postPayload(window, kRequestMessage, 0, request)) return false;
    std::unique_lock<std::mutex> lock(decision->mutex);
    decision->cv.wait(lock, [&decision]() { return decision->decided; });
    return decision->approved;
}

void handleRequest(std::unique_ptr<Request> request) {
    if (!request) return;
    if (g_host.closing && g_host.closing()) {
        resolveRequest(request.release(), false);
        return;
    }
    showCard(request.release());
}

void reposition() {
    Card* state = g_card;
    if (!state || !state->window || !IsWindow(state->window)) return;
    RECT rc{};
    GetWindowRect(state->window, &rc);
    int x = 0;
    int y = 0;
    RECT work{};
    placeAt(rc.right - rc.left, rc.bottom - rc.top, cardFollowsMain(), x, y, work);
    SetWindowPos(state->window, HWND_TOPMOST, x, y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
}

void cancelPending() {
    for (Request* request : g_queue) resolveRequest(request, false);
    g_queue.clear();
    if (g_card) finishCard(false);
}

}  // namespace rshell::mcpui

#endif  // _WIN32

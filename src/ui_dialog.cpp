// ui_dialog.cpp - 自绘对话框控件层的实现（对外语义见 ui_dialog.h）
#include "ui_dialog.h"

#ifdef _WIN32

#include <windows.h>

#include <commctrl.h>
#include <dwmapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "secret.h"
#include "ui_gdi.h"
#include "ui_metrics.h"

namespace rshell::dlg {

namespace {

Style g_style;

// WM_CTLCOLOR* 要返回一个活得比这次绘制更久的画刷，所以各留一份
HBRUSH g_editBrush = nullptr;
HBRUSH g_cardBrush = nullptr;

HBRUSH keepBrush(HBRUSH* slot, std::uint32_t color) {
    if (!*slot) *slot = CreateSolidBrush(toColorRef(color));
    return *slot;
}

// 按钮的 hover 状态（owner-draw 拿不到鼠标是否停留，得自己记）
struct ButtonState {
    bool hover = false;
    bool primary = false;
};
std::unordered_map<HWND, ButtonState> g_buttons;

// 所有 EDIT / BUTTON 共用一个原过程指针（各自是同一套内建窗口类）
WNDPROC g_editProc = nullptr;
WNDPROC g_buttonProc = nullptr;

// 输入框的圆角外框矩形（键 = EDIT 的 HWND）。EDIT 的实际高度只有一行字，
// 不能拿窗口矩形反推外框，所以建控件时就记下来。
std::unordered_map<HWND, RECT> g_editFrames;

// 每个对话框的关闭按钮 hover 状态
std::unordered_map<HWND, bool> g_closeHover;

LRESULT CALLBACK dialogEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_NCDESTROY:
            g_editFrames.erase(hwnd);  // 控件销毁后别在表里留死句柄
            break;
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) {
                PostMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0);
                return 0;
            }
            if (wp == VK_RETURN) {
                PostMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0);
                return 0;
            }
            break;
        case WM_CHAR:
            // 回车/ESC 已经在上面的 WM_KEYDOWN 处理过，别再插到文本里
            if (wp == VK_RETURN || wp == VK_ESCAPE) return 0;
            break;
        default:
            break;
    }
    return CallWindowProcW(g_editProc, hwnd, msg, wp, lp);
}

LRESULT CALLBACK dialogButtonProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_NCDESTROY:
            g_buttons.erase(hwnd);
            break;
        case WM_MOUSEMOVE: {
            auto it = g_buttons.find(hwnd);
            if (it != g_buttons.end() && !it->second.hover) {
                it->second.hover = true;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            TRACKMOUSEEVENT track{};
            track.cbSize = sizeof(track);
            track.dwFlags = TME_LEAVE;
            track.hwndTrack = hwnd;
            TrackMouseEvent(&track);
            break;
        }
        case WM_MOUSELEAVE: {
            auto it = g_buttons.find(hwnd);
            if (it != g_buttons.end() && it->second.hover) {
                it->second.hover = false;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;
        }
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
            InvalidateRect(hwnd, nullptr, FALSE);
            break;
        default:
            break;
    }
    return CallWindowProcW(g_buttonProc ? g_buttonProc : DefWindowProcW, hwnd, msg, wp, lp);
}

}  // namespace

void configureHost(HINSTANCE instance, HICON appIcon, HICON appIconSmall) {
    g_style.instance = instance;
    g_style.appIcon = appIcon;
    g_style.appIconSmall = appIconSmall;
}

void configureFonts(HWND mainWindow, HFONT uiFont, HFONT uiFontBold, HFONT titleFont,
                    HFONT tinyFont, int uiTextH) {
    g_style.mainWindow = mainWindow;
    g_style.uiFont = uiFont;
    g_style.uiFontBold = uiFontBold;
    g_style.titleFont = titleFont;
    g_style.tinyFont = tinyFont;
    g_style.uiTextH = uiTextH;
}

const Style& style() { return g_style; }

// 自绘窗口类的注册只差 style / 光标 / 背景 / 是否带程序图标：主窗口、终端、文件列表、
// 各种对话框、弹出菜单都从这里注册，实例与图标由宿主 configureHost() 交下来
bool registerWindowClass(WNDPROC proc, const wchar_t* name, UINT style, LPCWSTR cursor,
                         HBRUSH background, bool appIcon) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = style;
    wc.lpfnWndProc = proc;
    wc.hInstance = g_style.instance;
    wc.hCursor = LoadCursorW(nullptr, cursor);
    wc.hbrBackground = background;
    wc.lpszClassName = name;
    if (appIcon) {
        wc.hIcon = g_style.appIcon;
        wc.hIconSm = g_style.appIconSmall;
    }
    return RegisterClassExW(&wc) != 0;
}

HBRUSH editBrush() { return keepBrush(&g_editBrush, bgInput); }
HBRUSH cardBrush() { return keepBrush(&g_cardBrush, bgCard); }

// 把输入框换成深色、去掉系统边框；回车/ESC 交给父窗口
void styleEdit(HWND edit) {
    if (!edit) return;
    if (!g_editProc) g_editProc = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(edit, GWLP_WNDPROC));
    SetWindowLongPtrW(edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(dialogEditProc));
    SendMessageW(edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(dp(9), dp(9)));
    // EM_SETBKGNDCOLOR = WM_USER + 67（有的 SDK 头没导出这个宏）
    SendMessageW(edit, WM_USER + 67, 0, static_cast<LPARAM>(toColorRef(bgInput)));
}

void styleButton(HWND button, bool primary) {
    if (!button) return;
    if (!g_buttonProc)
        g_buttonProc = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(button, GWLP_WNDPROC));
    ButtonState state;
    state.primary = primary;
    g_buttons[button] = state;
    SetWindowLongPtrW(button, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(dialogButtonProc));
}

// 画一个自绘按钮（主按钮实心主色，次级按钮描边）
void paintButton(HDC dc, const RECT& rc, const std::wstring& label, bool primary, bool hover,
                 bool pressed, bool focused, bool enabled) {
    std::uint32_t bg = 0;
    std::uint32_t fg = 0;
    std::uint32_t border = 0;
    if (primary) {
        bg = pressed ? ui::actionPressed : (hover ? ui::actionHover : ui::action);
        fg = 0xFFFFFF;
        border = ui::mix(ui::action, ui::accent, 0.35);
        if (!enabled) {
            bg = ui::mix(ui::action, bgCard, 0.65);
            fg = ui::mix(0xFFFFFF, bgCard, 0.45);
            border = ui::borderSoft;
        }
    } else {
        bg = pressed ? ui::mix(bgBtn, 0x000000, 0.2) : (hover ? ui::bgHover : bgBtn);
        fg = enabled ? ui::text : ui::mix(ui::textFaint, bgCard, 0.5);
        border = enabled ? (hover ? ui::accent : ui::border) : ui::borderSoft;
    }
    // GDI+ 的描边以路径为中心；将右下边缘收进控件，防止描边被窗口裁掉。
    RECT outline = rc;
    if (outline.right - outline.left > 1) --outline.right;
    if (outline.bottom - outline.top > 1) --outline.bottom;
    ui::fillRoundRect(dc, outline, dp(7), bg, border);
    if (focused && enabled) {
        // 只加一圈内描边，不能再用 fillRoundRect 的填充色（会盖成黑色）
        RECT inner = outline;
        InflateRect(&inner, -dp(2), -dp(2));
        ui::fillRoundRect(dc, inner, dp(5), bg, ui::accent);
    }
    ui::drawText(dc, label, rc, fg, g_style.uiFontBold, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

// 输入框背后的圆角底板 + 描边（EDIT 本身没有边框，焦点态由这里体现）
void paintInputFrame(HDC dc, const RECT& rc, bool focused) {
    ui::fillRoundRect(dc, rc, dp(6), bgInput, focused ? ui::accent : ui::border);
}

// 圆角窗口区域：无边框窗口若不裁剪，四角会露出直角背景
void applyRoundRegion(HWND hwnd, int width, int height) {
    const int radius = dp(12);
    HRGN region = CreateRoundRectRgn(0, 0, width + 1, height + 1, radius, radius);
    SetWindowRgn(hwnd, region, TRUE);  // 成功后 region 归系统所有
}

// hovered 是参数名，不叫 closeHover：同名函数 closeHover(HWND) 就在同一个命名空间里，
// 局部遮住它会让这个函数体里再想调用变得很难读。
void paintFrame(HDC dc, const RECT& rc, const std::wstring& title, const std::wstring& subtitle,
                bool hovered) {
    ui::fillRoundRect(dc, rc, dp(12), bgCard);

    RECT titleRc{dp(20), dp(12), rc.right - dp(48), dp(36)};
    ui::drawText(dc, title, titleRc, ui::text, g_style.titleFont,
                 DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    if (!subtitle.empty()) {
        RECT subRc{dp(20), dp(32), rc.right - dp(48), dp(48)};
        ui::drawText(dc, subtitle, subRc, ui::textDim, g_style.tinyFont,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }

    // 右上角关闭按钮：一个细的 ×
    const int size = dp(28);
    RECT closeRc{rc.right - dp(10) - size, dp(10), rc.right - dp(10), dp(10) + size};
    if (hovered) ui::fillRoundRect(dc, closeRc, dp(6), ui::mix(ui::danger, bgCard, 0.82));
    const int cx = (closeRc.left + closeRc.right) / 2;
    const int cy = (closeRc.top + closeRc.bottom) / 2;
    const int arm = dp(5);
    HPEN pen = CreatePen(PS_SOLID, std::max(1, dp(1)),
                         toColorRef(hovered ? 0xFFFFFF : ui::textDim));
    HGDIOBJ oldPen = SelectObject(dc, pen);
    MoveToEx(dc, cx - arm, cy - arm, nullptr);
    LineTo(dc, cx + arm + 1, cy + arm + 1);
    MoveToEx(dc, cx - arm, cy + arm, nullptr);
    LineTo(dc, cx + arm + 1, cy - arm - 1);
    SelectObject(dc, oldPen);
    DeleteObject(pen);
}

int closeButtonSize() { return dp(28); }
int closeButtonLeft(const RECT& rc) { return rc.right - dp(10) - closeButtonSize(); }
int closeButtonTop() { return dp(10); }

bool closeHover(HWND hwnd) {
    const auto it = g_closeHover.find(hwnd);
    return it != g_closeHover.end() && it->second;
}

// 统一的对话框绘制入口：双缓冲 + 圆角卡片 + 标题
void paintDialog(HWND hwnd, const std::wstring& title, const std::wstring& subtitle,
                 const std::function<void(HDC)>& extra) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    if (rc.right <= 0 || rc.bottom <= 0) {
        EndPaint(hwnd, &ps);
        return;
    }
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);

    ui::fillRect(mem, rc, bgCard);  // 圆角区外用卡片色，避免边缘露白
    paintFrame(mem, rc, title, subtitle, closeHover(hwnd));
    if (extra) extra(mem);

    BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

// 对话框窗口：无边框 + 阴影 + 暗色 DWM 边 + 圆角，居中于 owner / 当前显示器
HWND createDialogWindow(const wchar_t* className, const std::wstring& title, int width,
                        int height) {
    // owner 取当前活动窗口（同一线程内）：在会话管理窗口里再弹提示时，
    // 提示框会挂在管理窗口上，禁用的也是它——z 序和模态行为才不会错位。
    HWND ownerWindow = GetActiveWindow();
    if (!ownerWindow || GetWindowThreadProcessId(ownerWindow, nullptr) != GetCurrentThreadId() ||
        ownerWindow == g_style.mainWindow) {
        ownerWindow = g_style.mainWindow;
    }

    // 对话框可能从后台弹出（MCP 审批、自动重连、定时器）：主窗口最小化或
    // 已经不在任何屏幕上时，不能拿它的矩形做定位，否则框会落到屏幕外。
    RECT anchorRect{};
    const bool hasAnchor =
        ownerWindow && IsWindow(ownerWindow) && IsWindowVisible(ownerWindow) &&
        !IsIconic(ownerWindow) && GetWindowRect(ownerWindow, &anchorRect) &&
        anchorRect.right > anchorRect.left && anchorRect.bottom > anchorRect.top;

    POINT anchor{};
    if (hasAnchor) {
        anchor.x = (anchorRect.left + anchorRect.right) / 2;
        anchor.y = (anchorRect.top + anchorRect.bottom) / 2;
    } else if (!GetCursorPos(&anchor)) {
        anchor.x = GetSystemMetrics(SM_CXSCREEN) / 2;
        anchor.y = GetSystemMetrics(SM_CYSCREEN) / 2;
    }

    const RECT work = workAreaAt(anchor);

    // 尺寸也收进工作区：过高的详情/审批内容会把按钮顶到屏幕外。
    width = std::max(dp(240), std::min(width, static_cast<int>(work.right - work.left) - dp(24)));
    height = std::max(dp(120), std::min(height, static_cast<int>(work.bottom - work.top) - dp(24)));

    const int x = hasAnchor ? anchorRect.left + ((anchorRect.right - anchorRect.left) - width) / 2
                            : work.left + ((work.right - work.left) - width) / 2;
    const int y = hasAnchor ? anchorRect.top + ((anchorRect.bottom - anchorRect.top) - height) / 2
                            : work.top + ((work.bottom - work.top) - height) / 2;

    HWND dlg = CreateWindowExW(0, className, title.c_str(),
                               WS_POPUP | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, CW_USEDEFAULT,
                               CW_USEDEFAULT, width, height, ownerWindow, nullptr, g_style.instance,
                               nullptr);
    if (!dlg) return nullptr;

    const BOOL dark = TRUE;
    if (FAILED(DwmSetWindowAttribute(dlg, 20, &dark, sizeof(dark)))) {
        DwmSetWindowAttribute(dlg, 19, &dark, sizeof(dark));
    }
    const int corner = 2;  // DWMWCP_ROUND
    DwmSetWindowAttribute(dlg, 33, &corner, sizeof(corner));
    applyRoundRegion(dlg, width, height);

    // 夹到工作区内，保证整个框（包括底部按钮）都能看到。
    const int clampedX =
        std::clamp(x, static_cast<int>(work.left), static_cast<int>(work.right) - width);
    const int clampedY =
        std::clamp(y, static_cast<int>(work.top), static_cast<int>(work.bottom) - height);
    SetWindowPos(dlg, HWND_TOP, clampedX, clampedY, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
    return dlg;
}

// 无边框窗口的标题区可拖动，其余交给子控件
bool isOnCloseButton(HWND hwnd, POINT pt) {
    RECT rc;
    GetClientRect(hwnd, &rc);
    RECT closeRc{closeButtonLeft(rc), closeButtonTop(), rc.right - dp(10),
                 closeButtonTop() + closeButtonSize()};
    return PtInRect(&closeRc, pt) != 0;
}

// 自绘对话框统一的命中测试：顶部 50dp 当标题栏可拖动，但关闭按钮留在客户区
LRESULT hitTestDialog(HWND hwnd, LPARAM lp) {
    POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    ScreenToClient(hwnd, &pt);
    if (isOnCloseButton(hwnd, pt)) return HTCLIENT;
    return pt.y < dp(50) ? HTCAPTION : HTCLIENT;
}

// 追踪关闭按钮 hover
void trackCloseHover(HWND hwnd, int x, int y) {
    POINT pt{x, y};
    const bool hover = isOnCloseButton(hwnd, pt);
    if (g_closeHover[hwnd] != hover) {
        g_closeHover[hwnd] = hover;
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    TRACKMOUSEEVENT track{};
    track.cbSize = sizeof(track);
    track.dwFlags = TME_LEAVE;
    track.hwndTrack = hwnd;
    TrackMouseEvent(&track);
}

// 输入框和静态文字统一走深色配色
bool handleDialogColor(UINT msg, HDC dc, HWND control, LRESULT& result) {
    switch (msg) {
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            SetTextColor(dc, toColorRef(ui::text));
            SetBkColor(dc, toColorRef(bgInput));
            result = reinterpret_cast<LRESULT>(editBrush());
            return true;
        }
        case WM_CTLCOLORSTATIC: {
            SetTextColor(dc, toColorRef(ui::textDim));
            SetBkColor(dc, toColorRef(bgCard));
            result = reinterpret_cast<LRESULT>(cardBrush());
            (void)control;
            return true;
        }
        default:
            break;
    }
    return false;
}

// owner-draw 按钮：DRAWITEMSTRUCT 直接交给 paintButton
void handleDrawItem(HWND hwnd, const DRAWITEMSTRUCT& dis) {
    if (dis.CtlType != ODT_BUTTON) return;
    wchar_t label[256] = L"";
    GetWindowTextW(dis.hwndItem, label, 256);
    HBRUSH bg = CreateSolidBrush(toColorRef(bgCard));
    FillRect(dis.hDC, &dis.rcItem, bg);
    DeleteObject(bg);

    const auto it = g_buttons.find(dis.hwndItem);
    const bool hover = it != g_buttons.end() && it->second.hover;
    const bool primary = it != g_buttons.end() && it->second.primary;
    paintButton(dis.hDC, dis.rcItem, label, primary, hover,
                (dis.itemState & ODS_SELECTED) != 0, (dis.itemState & ODS_FOCUS) != 0,
                (dis.itemState & ODS_DISABLED) == 0);
    (void)hwnd;
}

std::wstring textOf(HWND control) {
    if (!control) return std::wstring();
    // 注意：密码框（ES_PASSWORD）的 WM_GETTEXTLENGTH 返回 0（不泄露长度），
    // 所以不能先用它算缓冲区大小，否则读出来永远是空字符串。
    std::vector<wchar_t> buf(4096, L'\0');
    const int len = GetWindowTextW(control, buf.data(), static_cast<int>(buf.size()));
    std::wstring text(buf.data(), len > 0 ? static_cast<std::size_t>(len) : 0);
    // 密码框（ES_PASSWORD）也走这条路径，缓冲里是明文口令：
    // 拷进返回值之后立刻清零，别把副本留在栈/堆上。
    wipeBytes(buf.data(), buf.size() * sizeof(wchar_t));
    return text;
}

void useUiFont(HWND control) {
    SendMessageW(control, WM_SETFONT,
                 reinterpret_cast<WPARAM>(g_style.uiFont ? g_style.uiFont
                                                         : GetStockObject(DEFAULT_GUI_FONT)),
                 TRUE);
}

HWND addEdit(HWND parent, int id, const std::wstring& text, int x, int y, int w, int h,
             DWORD extraStyle) {
    // 单行 EDIT 的文字是按控件顶端对齐的：控件撑满外框（30px）时字会贴在下面/上面，
    // 看起来“没居中”。这里让 EDIT 只占一行字的高度，再在外框里垂直居中，
    // 外框（圆角底板 + 描边）由父窗口在 WM_PAINT 里画。
    const int frameH = h > 0 ? h : dp(30);
    const int inset = dp(1);
    const int editH = std::max<int>(dp(12), std::min(frameH - inset * 2, g_style.uiTextH + dp(2)));
    const int editY = y + (frameH - editH) / 2;
    HWND c = CreateWindowExW(0, L"EDIT", text.c_str(),
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | extraStyle,
                             x + inset, editY, std::max<int>(dp(10), w - inset * 2), editH, parent,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_style.instance,
                             nullptr);
    useUiFont(c);
    styleEdit(c);
    rememberEditFrame(c, RECT{x, y, x + w, y + frameH});
    return c;
}

HWND addButton(HWND parent, int id, const wchar_t* text, int x, int y, int w, int h, bool primary) {
    // owner-draw：WM_DRAWITEM 里用 paintButton 画，和主界面按钮同一套视觉
    HWND c = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                             x, y, w, h, parent,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_style.instance,
                             nullptr);
    useUiFont(c);
    styleButton(c, primary);
    return c;
}

// 自绘勾选框：系统 BS_CHECKBOX 在深色对话框里会画出浅色底，和这套 UI 不搭
void paintCheckbox(HDC dc, const RECT& rc, const std::wstring& label, bool checked, bool pressed) {
    HBRUSH bg = CreateSolidBrush(toColorRef(bgCard));
    FillRect(dc, &rc, bg);
    DeleteObject(bg);

    const int box = dp(16);
    const int top = rc.top + (rc.bottom - rc.top - box) / 2;
    const RECT boxRc{rc.left, top, rc.left + box, top + box};
    if (checked) {
        ui::fillRoundRect(dc, boxRc, dp(4), pressed ? ui::actionPressed : ui::action, ui::accent);
        HPEN pen = CreatePen(PS_SOLID, std::max<int>(1, dp(2)), toColorRef(0xFFFFFF));
        HGDIOBJ oldPen = SelectObject(dc, pen);
        POINT check[3] = {{boxRc.left + dp(4), boxRc.top + dp(8)},
                          {boxRc.left + dp(7), boxRc.top + dp(11)},
                          {boxRc.left + dp(12), boxRc.top + dp(5)}};
        Polyline(dc, check, 3);
        SelectObject(dc, oldPen);
        DeleteObject(pen);
    } else {
        ui::fillRoundRect(dc, boxRc, dp(4), bgInput, pressed ? ui::accent : ui::border);
    }

    ui::drawText(dc, label, RECT{boxRc.right + dp(8), rc.top, rc.right, rc.bottom}, ui::textDim,
                 g_style.uiFont, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

HWND addCheckbox(HWND parent, int id, const std::wstring& text, int x, int y, int w, int h) {
    HWND c = CreateWindowExW(0, L"BUTTON", text.c_str(),
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, x, y, w, h, parent,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_style.instance,
                             nullptr);
    useUiFont(c);
    return c;
}

// 输入框的圆角外框画在父窗口上：EDIT 自身背景同色，视觉上就是一个圆角输入框。
// 外框矩形在建控件时记下来（见 g_editFrames）。
void rememberEditFrame(HWND edit, const RECT& frame) { g_editFrames[edit] = frame; }

const RECT* editFrame(HWND edit) {
    const auto it = g_editFrames.find(edit);
    return it == g_editFrames.end() ? nullptr : &it->second;
}

// 点在外框的上下留白里也要能聚焦到输入框
bool focusEditAt(HWND parent, POINT pt) {
    for (const auto& pair : g_editFrames) {
        HWND edit = pair.first;
        if (!IsWindow(edit) || GetParent(edit) != parent) continue;
        if (!PtInRect(&pair.second, pt)) continue;
        if (GetFocus() != edit) {
            SetFocus(edit);
            SendMessageW(edit, EM_SETSEL, 0, -1);
        }
        return true;
    }
    return false;
}

void paintEditFrame(HDC dc, HWND parent, HWND edit) {
    if (!edit) return;
    RECT r{};
    if (const RECT* frame = editFrame(edit)) {
        r = *frame;
    } else {
        GetWindowRect(edit, &r);
        MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&r), 2);
        InflateRect(&r, dp(1), dp(1));
    }
    paintInputFrame(dc, r, GetFocus() == edit);
}

void runModalLoop(HWND dlg) {
    // 还原到自己的 owner 而不是主窗口：管理窗口里还能再弹消息框（嵌套模态）。
    // owner 可能本来就是禁用的（外层模态），关闭时必须恢复原状而不是一律启用。
    HWND owner = GetWindow(dlg, GW_OWNER);
    if (!owner || !IsWindow(owner)) owner = g_style.mainWindow;

    // 先显示并抢前台，再禁用 owner：反过来做的话，owner 被禁用时系统可能把
    // 前台交给别的程序，SetForegroundWindow 更容易失败。
    ShowWindow(dlg, SW_SHOWNORMAL);
    // 后台触发的对话框（MCP 审批、掉线重连）经常抢不到前台：先临时置顶，
    // 保证它不会被主窗口或别的程序盖住；用户真正激活它以后马上恢复普通 z 序，
    // 避免切到别的程序时它一直压在最上面。
    SetWindowPos(dlg, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetForegroundWindow(dlg);
    SetActiveWindow(dlg);
    SetFocus(dlg);
    bool keepTopmost = GetForegroundWindow() != dlg;
    if (!keepTopmost) {
        SetWindowPos(dlg, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }

    const BOOL ownerWasEnabled = owner ? IsWindowEnabled(owner) : FALSE;
    if (owner) EnableWindow(owner, FALSE);

    MSG msg;
    while (IsWindow(dlg) && GetMessageW(&msg, nullptr, 0, 0)) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (keepTopmost && GetForegroundWindow() == dlg) {
            keepTopmost = false;
            SetWindowPos(dlg, HWND_NOTOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    }
    if (owner && IsWindow(owner)) {
        EnableWindow(owner, ownerWasEnabled);
        SetForegroundWindow(owner);
    }
}

}  // namespace rshell::dlg

#endif  // _WIN32

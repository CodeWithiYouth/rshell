// ui_message.cpp - 自绘消息框的实现（对外语义见 ui_message.h）
#include "ui_message.h"

#ifdef _WIN32

#include <windows.h>

#include <windowsx.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "ui_dialog.h"
#include "ui_gdi.h"
#include "ui_metrics.h"
#include "ui_theme.h"

namespace rshell::msg {

namespace {

// 字体与宿主窗口经 dlg::style() 拿（见 ui_dialog.h）：消息框要显示等宽详情，
// 所以等宽那份也在 dlg 的 Fonts 里，这层不认 App。
const dlg::Fonts& fonts() { return dlg::style().fonts; }
HWND hostWindow() { return dlg::style().mainWindow; }

}  // namespace

// 同一时刻只可能有一个消息框。按钮布局回归测试要直接读它和 msgButtonRects()，
// 所以这份状态和那个布局函数都在对外表面上（见 ui_message.h）。
MessageState g_message;

constexpr int kMsgBtnW = 96;
constexpr int kMsgBtnH = 32;
constexpr int kMsgBtnGap = 10;
constexpr int kMsgPad = 22;

RECT msgTextRect(const RECT& rc) {
    const int height = g_message.textHeight > 0 ? g_message.textHeight : dp(22);
    return RECT{dp(kMsgPad) + dp(46), dp(54), rc.right - dp(kMsgPad), dp(54) + height};
}

RECT msgDetailRect(const RECT& rc) {
    RECT text = msgTextRect(rc);
    const int top = text.bottom + dp(10);
    const int height = std::max<int>(dp(28), g_message.detailHeight);
    return RECT{text.left, top, text.right, top + height};
}

std::vector<RECT> msgButtonRects(const RECT& rc, int count) {
    std::vector<RECT> out;
    if (count <= 0) return out;
    const int totalW = count * dp(kMsgBtnW) + (count - 1) * dp(kMsgBtnGap);
    int x = rc.right - dp(kMsgPad) - totalW;
    const int y = rc.bottom - dp(kMsgPad) - dp(kMsgBtnH);
    for (int i = 0; i < count; ++i) {
        out.push_back(RECT{x, y, x + dp(kMsgBtnW), y + dp(kMsgBtnH)});
        x += dp(kMsgBtnW) + dp(kMsgBtnGap);
    }
    return out;
}

void paintKindIcon(HDC dc, const RECT& rc, int kind) {
    const int cx = (rc.left + rc.right) / 2;
    const int cy = (rc.top + rc.bottom) / 2;
    const std::uint32_t color = kind == 1 ? ui::warn : (kind == 2 ? ui::danger : ui::accent);
    ui::fillCircle(dc, cx, cy, dp(14), ui::mix(color, dlg::bgCard, 0.22));
    const std::wstring glyph = kind == 2 ? L"×" : (kind == 1 ? L"!" : (kind == 3 ? L"?" : L"i"));
    ui::drawText(dc, glyph, rc, color, fonts().uiBold, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

void paintMessage(HWND hwnd) {
    const MessageSpec& spec = g_message.spec;
    dlg::paintDialog(hwnd, spec.title, L"", [&](HDC dc) {
        RECT rc;
        GetClientRect(hwnd, &rc);

        RECT iconRc{dp(kMsgPad), dp(60), dp(kMsgPad) + dp(34), dp(94)};
        paintKindIcon(dc, iconRc, spec.kind);

        RECT textRc = msgTextRect(rc);
        if (spec.detail.empty()) textRc.bottom = rc.bottom - dp(72);
        ui::drawText(dc, spec.text, textRc, ui::text, fonts().ui, DT_LEFT | DT_TOP | DT_WORDBREAK);

        if (!spec.detail.empty()) {
            RECT detailRc = msgDetailRect(rc);
            ui::fillRoundRect(dc, detailRc, dp(6), dlg::bgInput, ui::borderSoft);
            RECT inner = detailRc;
            InflateRect(&inner, -dp(10), -dp(8));
            ui::drawText(dc, spec.detail, inner, ui::textDim, fonts().mono,
                     DT_LEFT | DT_TOP | DT_WORDBREAK);
        }

        const auto buttons = msgButtonRects(rc, static_cast<int>(spec.buttons.size()));
        for (std::size_t i = 0; i < buttons.size(); ++i) {
            const bool primary = static_cast<int>(i) == spec.defaultIndex;
            dlg::paintButton(dc, buttons[i], spec.buttons[i], primary,
                        g_message.hover == static_cast<int>(i), false,
                        g_message.focus == static_cast<int>(i), true);
        }
    });
}

void finishMessage(int result) {
    g_message.result = result;
    if (g_message.dlg) DestroyWindow(g_message.dlg);
}

LRESULT CALLBACK messageDialogProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    LRESULT colorResult = 0;
    if (dlg::handleDialogColor(msg, reinterpret_cast<HDC>(wp), reinterpret_cast<HWND>(lp), colorResult))
        return colorResult;

    switch (msg) {
        case WM_PAINT:
            paintMessage(hwnd);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_MOUSEMOVE: {
            dlg::trackCloseHover(hwnd, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            RECT rc;
            GetClientRect(hwnd, &rc);
            const auto buttons = msgButtonRects(rc, static_cast<int>(g_message.spec.buttons.size()));
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            int hover = -1;
            for (std::size_t i = 0; i < buttons.size(); ++i) {
                if (PtInRect(&buttons[i], pt)) hover = static_cast<int>(i);
            }
            if (hover != g_message.hover) {
                g_message.hover = hover;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            RECT rc;
            GetClientRect(hwnd, &rc);
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (dlg::isOnCloseButton(hwnd, pt)) {
                finishMessage(-1);
                return 0;
            }
            const auto buttons = msgButtonRects(rc, static_cast<int>(g_message.spec.buttons.size()));
            for (std::size_t i = 0; i < buttons.size(); ++i) {
                if (PtInRect(&buttons[i], pt)) {
                    finishMessage(static_cast<int>(i));
                    return 0;
                }
            }
            return 0;
        }
        case WM_KEYDOWN: {
            const int count = static_cast<int>(g_message.spec.buttons.size());
            if (wp == VK_ESCAPE) {
                finishMessage(count > 1 ? count - 1 : -1);
                return 0;
            }
            if (wp == VK_RETURN) {
                finishMessage(g_message.focus >= 0 ? g_message.focus : g_message.spec.defaultIndex);
                return 0;
            }
            if (wp == VK_LEFT || (wp == VK_TAB && (GetKeyState(VK_SHIFT) & 0x8000))) {
                g_message.focus = (g_message.focus + count - 1) % std::max(1, count);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (wp == VK_RIGHT || wp == VK_TAB) {
                g_message.focus = (g_message.focus + 1) % std::max(1, count);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            break;
        }
        case WM_NCHITTEST: return dlg::hitTestDialog(hwnd, lp);
        case WM_CLOSE:
            finishMessage(-1);
            return 0;
        case WM_DESTROY:
            g_message.dlg = nullptr;
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// 计算合适的窗口尺寸后弹出自绘消息框，返回按钮下标（关闭/ESC 返回 -1）
int showMessage(const MessageSpec& spec) {
    static bool registered = false;
    if (!registered) {
        dlg::registerWindowClass(messageDialogProc, L"RshellMessageDialog", CS_DROPSHADOW);
        registered = true;
    }

    HDC dc = GetDC(hostWindow() ? hostWindow() : nullptr);
    // 宽度按正文长度收缩/展开，最多 520 逻辑像素
    const int rawW = ui::textWidth(dc, spec.text, fonts().ui);
    int width = std::clamp(rawW + dp(kMsgPad) * 2 + dp(46), dp(300), dp(560));
    if (!spec.detail.empty()) {
        const int detailW = ui::textWidth(dc, spec.detail, fonts().mono);
        width = std::max(width, std::min(dp(620), detailW + dp(kMsgPad) * 2 + dp(66)));
    }

    // 正文高度（DT_CALCRECT 会按给定宽度折行）
    const int textHeight = std::max<int>(
        dp(22), ui::wrappedHeight(dc, spec.text, fonts().ui, width - dp(kMsgPad) * 2 - dp(46)));

    int detailHeight = 0;
    int height = dp(54) + textHeight + dp(80);
    if (!spec.detail.empty()) {
        detailHeight = std::max<int>(
            dp(28), ui::wrappedHeight(dc, spec.detail, fonts().mono, width - dp(kMsgPad) * 2 - dp(66)));
        height += detailHeight + dp(10);
    }
    ReleaseDC(hostWindow() ? hostWindow() : nullptr, dc);

    g_message = MessageState();
    g_message.spec = spec;
    g_message.focus = spec.defaultIndex;
    g_message.textHeight = textHeight;
    g_message.detailHeight = detailHeight;

    HWND dlg = dlg::createDialogWindow(L"RshellMessageDialog", spec.title, width, height);
    if (!dlg) return -1;
    g_message.dlg = dlg;
    dlg::runModalLoop(dlg);
    return g_message.result;
}

void messageInfo(const std::wstring& title, const std::wstring& text) {
    MessageSpec spec;
    spec.kind = 0;
    spec.title = title;
    spec.text = text;
    showMessage(spec);
}

void messageWarn(const std::wstring& title, const std::wstring& text) {
    MessageSpec spec;
    spec.kind = 1;
    spec.title = title;
    spec.text = text;
    showMessage(spec);
}

// 默认参数只写在头里
void messageError(const std::wstring& title, const std::wstring& text,
                  const std::wstring& detail) {
    MessageSpec spec;
    spec.kind = 2;
    spec.title = title;
    spec.text = text;
    spec.detail = detail;
    showMessage(spec);
}

bool messageConfirm(const std::wstring& title, const std::wstring& text,
                    const std::wstring& okLabel, const std::wstring& cancelLabel) {
    MessageSpec spec;
    spec.kind = 3;
    spec.title = title;
    spec.text = text;
    spec.buttons = {okLabel, cancelLabel};
    spec.defaultIndex = 0;
    return showMessage(spec) == 0;
}

}  // namespace rshell::msg

#endif  // _WIN32

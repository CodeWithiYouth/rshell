// ui_prompt.cpp - 单行输入与口令对话框的实现（对外语义见 ui_prompt.h）
#include "ui_prompt.h"

#ifdef _WIN32

#include <windows.h>

#include <windowsx.h>

#include <commctrl.h>

#include <string>

#include "secret.h"
#include "ui_dialog.h"
#include "ui_gdi.h"
#include "ui_metrics.h"
#include "ui_theme.h"

namespace rshell::prompt {

namespace {

// ---------------------------------------------------------------- 口令对话框
//
// 同一时刻只可能开一个口令框。所有文案都由调用方交进来（SecretPrompt），这一层不知道
// 口令会存到哪里、也不该知道。

struct PasswordState {
    HWND dlg = nullptr;
    HWND edit = nullptr;
    HWND remember = nullptr;  // nullptr = 没有勾选框
    SecretPrompt spec;
    std::wstring value;  // 明文只活到调用方取走为止
    bool ok = false;
};

PasswordState g_password;

constexpr int ID_PWD_REMEMBER = 202;

// 把密码框里的明文副本抹掉。
// EDIT 的内部缓冲由系统管理，我们清不到底；这里能做到的是：在窗口销毁前
// 先把文本置空，缩短明文在控件里的存活时间，也让它不再能被 WM_GETTEXT /
// UI Automation 取到。
void scrubPasswordEdit() {
    if (!g_password.edit) return;
    // 三个调用点都会紧接着 DestroyWindow，不需要再请求重绘
    SetWindowTextW(g_password.edit, L"");
}

LRESULT CALLBACK passwordDialogProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    LRESULT colorResult = 0;
    if (dlg::handleDialogColor(msg, reinterpret_cast<HDC>(wp), reinterpret_cast<HWND>(lp),
                               colorResult))
        return colorResult;

    const bool showRemember = !g_password.spec.rememberLabel.empty();

    switch (msg) {
        case WM_CREATE: {
            g_password.edit =
                dlg::addEdit(hwnd, 201, L"", dp(104), dp(84), dp(292), dp(30), ES_PASSWORD);
            if (showRemember) {
                g_password.remember = dlg::addCheckbox(
                    hwnd, ID_PWD_REMEMBER, g_password.spec.rememberLabel, dp(72), dp(120), dp(316),
                    dp(24));
                EnableWindow(g_password.remember, TRUE);
            }
            // 没有勾选框时按钮上移，窗口也矮一些（高度见 promptSecret）
            const int buttonY = showRemember ? dp(156) : dp(132);
            dlg::addButton(hwnd, IDCANCEL, L"取消", dp(230), buttonY, dp(76), dp(32));
            dlg::addButton(hwnd, IDOK, L"连接", dp(314), buttonY, dp(74), dp(32), true);
            return 0;
        }
        case WM_PAINT: {
            dlg::paintDialog(hwnd, g_password.spec.title, g_password.spec.subtitle, [&](HDC dc) {
                ui::drawText(dc, g_password.spec.label, RECT{dp(24), dp(84), dp(100), dp(114)},
                             ui::textDim, dlg::style().fonts.ui, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                dlg::paintEditFrame(dc, hwnd, g_password.edit);
            });
            return 0;
        }
        case WM_DRAWITEM: {
            const DRAWITEMSTRUCT& dis = *reinterpret_cast<DRAWITEMSTRUCT*>(lp);
            if (dis.hwndItem == g_password.remember) {
                dlg::paintCheckbox(dis.hDC, dis.rcItem, g_password.spec.rememberLabel,
                                   g_password.spec.rememberChecked,
                                   (dis.itemState & ODS_SELECTED) != 0);
                return TRUE;
            }
            dlg::handleDrawItem(hwnd, dis);
            return TRUE;
        }
        case WM_MOUSEMOVE:
            dlg::trackCloseHover(hwnd, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;
        case WM_LBUTTONDOWN:
            dlg::focusEditAt(hwnd, POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
            return 0;
        case WM_LBUTTONUP:
            if (dlg::isOnCloseButton(hwnd, POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}))
                DestroyWindow(hwnd);
            return 0;
        case WM_SETFOCUS:
            if (g_password.edit) {
                SetFocus(g_password.edit);
                SendMessageW(g_password.edit, EM_SETSEL, 0, -1);
            }
            return 0;
        case WM_COMMAND: {
            const int id = LOWORD(wp);
            if (HIWORD(wp) == EN_SETFOCUS || HIWORD(wp) == EN_KILLFOCUS) {
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (id == ID_PWD_REMEMBER) {
                g_password.spec.rememberChecked = !g_password.spec.rememberChecked;
                InvalidateRect(g_password.remember, nullptr, FALSE);
                return 0;
            }
            if (id == IDOK) {
                g_password.value = dlg::textOf(g_password.edit);
                // 空口令没有可保存的内容，别把勾选状态带出去
                if (g_password.value.empty()) g_password.spec.rememberChecked = false;
                g_password.ok = true;
                // 值已经取到 g_password.value，先把控件里的副本清掉再销毁窗口
                scrubPasswordEdit();
                DestroyWindow(hwnd);
                return 0;
            }
            if (id == IDCANCEL) {
                scrubPasswordEdit();
                DestroyWindow(hwnd);
                return 0;
            }
            return 0;
        }
        case WM_NCHITTEST: return dlg::hitTestDialog(hwnd, lp);
        case WM_CLOSE:
            scrubPasswordEdit();
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            g_password.dlg = nullptr;
            g_password.edit = nullptr;
            g_password.remember = nullptr;
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------- 单行输入对话框

struct TextState {
    HWND dlg = nullptr;
    HWND edit = nullptr;
    std::wstring title;
    std::wstring label;
    std::wstring value;
    bool ok = false;
};

TextState g_text;

LRESULT CALLBACK textPromptProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    LRESULT colorResult = 0;
    if (dlg::handleDialogColor(msg, reinterpret_cast<HDC>(wp), reinterpret_cast<HWND>(lp),
                               colorResult))
        return colorResult;

    switch (msg) {
        case WM_CREATE:
            g_text.edit =
                dlg::addEdit(hwnd, 301, g_text.value, dp(22), dp(66), dp(376), dp(30));
            dlg::addButton(hwnd, IDCANCEL, L"取消", dp(222), dp(148), dp(80), dp(32));
            dlg::addButton(hwnd, IDOK, L"确定", dp(318), dp(148), dp(80), dp(32), true);
            return 0;
        case WM_PAINT:
            dlg::paintDialog(hwnd, g_text.title, L"", [&](HDC dc) {
                ui::drawText(dc, g_text.label, RECT{dp(22), dp(42), dp(400), dp(62)}, ui::textDim,
                             dlg::style().fonts.tiny, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                dlg::paintEditFrame(dc, hwnd, g_text.edit);
            });
            return 0;
        case WM_DRAWITEM:
            dlg::handleDrawItem(hwnd, *reinterpret_cast<DRAWITEMSTRUCT*>(lp));
            return TRUE;
        case WM_MOUSEMOVE:
            dlg::trackCloseHover(hwnd, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;
        case WM_LBUTTONUP:
            if (dlg::isOnCloseButton(hwnd, POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}))
                DestroyWindow(hwnd);
            return 0;
        case WM_NCHITTEST: return dlg::hitTestDialog(hwnd, lp);
        case WM_COMMAND:
            if (LOWORD(wp) == IDOK) {
                g_text.value = dlg::textOf(g_text.edit);
                g_text.ok = true;
                DestroyWindow(hwnd);
                return 0;
            }
            if (LOWORD(wp) == IDCANCEL) {
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_SETFOCUS:
            if (g_text.edit) {
                SetFocus(g_text.edit);
                SendMessageW(g_text.edit, EM_SETSEL, 0, -1);
            }
            return 0;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            g_text.dlg = nullptr;
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

bool promptSecret(const SecretPrompt& spec, std::wstring& value, bool* remember) {
    static bool registered = false;
    if (!registered) {
        dlg::registerWindowClass(passwordDialogProc, L"RshellPasswordDialog", CS_DROPSHADOW);
        registered = true;
    }
    g_password = PasswordState();
    g_password.spec = spec;

    const int height = spec.rememberLabel.empty() ? dp(190) : dp(214);
    HWND window = dlg::createDialogWindow(L"RshellPasswordDialog", spec.title, dp(420), height);
    if (!window) return false;
    g_password.dlg = window;
    dlg::runModalLoop(window);

    const bool ok = g_password.ok;
    if (ok) {
        value = g_password.value;
        if (remember) *remember = g_password.spec.rememberChecked;
    }
    // 对话框自己的那份副本用完就抹掉（调用方拿走的那份由它自己管）
    wipeWideString(g_password.value);
    return ok;
}

bool promptTextDialog(const std::wstring& title, const std::wstring& label, std::wstring& value) {
    static bool registered = false;
    if (!registered) {
        dlg::registerWindowClass(textPromptProc, L"RshellTextPrompt", CS_DROPSHADOW);
        registered = true;
    }
    g_text = TextState();
    g_text.title = title;
    g_text.label = label;
    g_text.value = value;

    HWND window = dlg::createDialogWindow(L"RshellTextPrompt", title, dp(420), dp(200));
    if (!window) return false;
    g_text.dlg = window;
    dlg::runModalLoop(window);
    if (g_text.ok) value = g_text.value;
    return g_text.ok;
}

}  // namespace rshell::prompt

#endif  // _WIN32

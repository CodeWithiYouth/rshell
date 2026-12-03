// ui_sessions.cpp - 会话管理窗口的实现（对外语义见 ui_sessions.h）
#include "ui_sessions.h"

#ifdef _WIN32

#include <windows.h>

#include <windowsx.h>

#include <commctrl.h>
#include <commdlg.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <string>
#include <vector>

#include "credential_store.h"
#include "proxy.h"
#include "secret.h"
#include "ui_dialog.h"
#include "ui_gdi.h"
#include "ui_gdiplus.h"
#include "ui_log.h"
#include "ui_message.h"
#include "ui_metrics.h"
#include "ui_secrets.h"
#include "ui_theme.h"
#include "util.h"

namespace rshell::sessions {

namespace {

// 字体和宿主资源由 dlg::configureHost() / configureFonts() 交下来（见 ui_dialog.h）。
// 这一层只认这几个取之即用的东西，不认 App。
HFONT uiFont() { return dlg::style().fonts.ui; }
HFONT uiFontBold() { return dlg::style().fonts.uiBold; }
HFONT tinyFont() { return dlg::style().fonts.tiny; }

// 窗口之外的那几件事都在这一份里（见 ui_sessions.h 的 Host），由 configure() 交进来。
Host g_host;

}  // namespace

// 宿主在 openManager() 之前交一次：会话清单、保险库、当前会话，和窗口之外的那几件事
void configure(const Host& host) { g_host = host; }

constexpr wchar_t kProxyCueUrl[] = L"socks5://主机:端口 或 http://主机:端口";
constexpr wchar_t kProxyCueUser[] = L"代理用户名，可留空";
constexpr wchar_t kProxyCuePass[] = L"留空=用已保存的";

// 空输入框上画提示文字；深色主题下系统 cue banner 不可见，所以自己画
static LRESULT CALLBACK proxyCueProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id,
                                     DWORD_PTR ref) {
    switch (msg) {
        case WM_PAINT: {
            const LRESULT result = DefSubclassProc(hwnd, msg, wp, lp);
            if (GetWindowTextLengthW(hwnd) == 0 && GetFocus() != hwnd) {
                HDC dc = GetDC(hwnd);
                RECT rc{};
                GetClientRect(hwnd, &rc);
                rc.left += 6;
                rc.right -= 6;
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, toColorRef(ui::textFaint));
                HGDIOBJ oldFont =
                    SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(hwnd, WM_GETFONT, 0, 0)));
                DrawTextW(dc, reinterpret_cast<const wchar_t*>(ref), -1, &rc,
                          DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                SelectObject(dc, oldFont);
                ReleaseDC(hwnd, dc);
            }
            return result;
        }
        case WM_SETFOCUS:
        case WM_KILLFOCUS: {
            const LRESULT result = DefSubclassProc(hwnd, msg, wp, lp);
            InvalidateRect(hwnd, nullptr, TRUE);
            return result;
        }
        case WM_NCDESTROY:
            RemoveWindowSubclass(hwnd, proxyCueProc, id);
            break;
        default: break;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

// State / Layout 的声明在 ui_sessions.h；这一份是窗口自己的状态。
State g_state;

constexpr int ID_MGR_NAME = 3210;
constexpr int ID_MGR_HOST = 3211;
constexpr int ID_MGR_PORT = 3212;
constexpr int ID_MGR_USER = 3213;
constexpr int ID_MGR_KEY = 3214;
constexpr int ID_MGR_NOTE = 3215;
constexpr int ID_MGR_PROXY_URL = 3216;
constexpr int ID_MGR_PROXY_USER = 3217;
constexpr int ID_MGR_PROXY_PASS = 3218;
constexpr int ID_MGR_KEEPALIVE = 3219;
constexpr int ID_MGR_BROWSE = 3220;
constexpr int ID_MGR_NEW = 3230;
constexpr int ID_MGR_SAVE = 3231;
constexpr int ID_MGR_DELETE = 3232;
constexpr int ID_MGR_CLOSE = 3233;
constexpr int ID_MGR_CONNECT = 3234;
constexpr int ID_MGR_CLEAR_PWD = 3235;

static RECT dialogWorkArea() {
    RECT work{};
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0) || work.right <= work.left ||
        work.bottom <= work.top) {
        work = RECT{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    }
    return work;
}

// 对话框不能超出工作区：小屏 + 高缩放下 820x620 换算成物理像素会大于屏幕
int windowWidth() {
    const RECT work = dialogWorkArea();
    const int limit = (work.right - work.left) - dp(24);
    return std::max(dp(700), std::min(dp(820), limit));
}

int windowHeight() {
    const RECT work = dialogWorkArea();
    const int limit = (work.bottom - work.top) - dp(24);
    return std::max(dp(480), std::min(dp(620), limit));
}

// 屏幕矮的时候按比例压缩行高，而不是把窗口撑出屏幕
static int fieldHeight() {
    const RECT work = dialogWorkArea();
    const int available = (work.bottom - work.top) - dp(24);
    const int natural = dp(620);
    if (available >= natural) return dp(30);
    const double scale = std::clamp(static_cast<double>(available) / natural, 0.65, 1.0);
    return std::max(dp(20), static_cast<int>(dp(30) * scale));
}

static int fieldGap() {
    const RECT work = dialogWorkArea();
    const int available = (work.bottom - work.top) - dp(24);
    const int natural = dp(620);
    if (available >= natural) return dp(10);
    const double scale = std::clamp(static_cast<double>(available) / natural, 0.65, 1.0);
    return std::max(dp(4), static_cast<int>(dp(10) * scale));
}
static int padX() { return dp(20); }
static int listW() { return dp(262); }
static int listTop() { return dp(96); }
static int itemH() { return dp(54); }
static int itemGap() { return dp(6); }

// 左栏列表与右栏表单的位置都从同一份布局算，绘制和建控件不会错位

Layout makeLayout() {
    Layout l;
    const int pad = padX();
    const int fieldH = fieldHeight();
    l.labelW = dp(52);
    l.left = pad + listW() + dp(26);
    const int fieldX = l.left + l.labelW;
    const int fieldRight = windowWidth() - pad;

    int y = listTop();
    l.name = RECT{fieldX, y, fieldRight, y + fieldH};
    y += fieldH + fieldGap();
    l.host = RECT{fieldX, y, fieldRight, y + fieldH};
    y += fieldH + fieldGap();
    l.port = RECT{fieldX, y, fieldX + dp(72), y + fieldH};
    l.userLabelX = l.port.right + dp(16);
    l.user = RECT{l.userLabelX + dp(38), y, fieldRight, y + fieldH};
    y += fieldH + fieldGap();
    l.key = RECT{fieldX, y, fieldRight - dp(88), y + fieldH};
    l.browse = RECT{fieldRight - dp(80), y, fieldRight, y + fieldH};
    y += fieldH + fieldGap();
    l.note = RECT{fieldX, y, fieldRight, y + fieldH};
    y += fieldH + fieldGap();

    // 代理：一个 URL 字段（socks5://host:port 或 http://host:port），
    // 用户名单独存，密码进保险库
    l.proxyUrl = RECT{fieldX, y, fieldRight, y + fieldH};
    y += fieldH + fieldGap();
    l.proxyUser = RECT{fieldX, y, fieldX + dp(150), y + fieldH};
    l.proxyPassLabelX = l.proxyUser.right + dp(14);
    l.proxyPass = RECT{l.proxyPassLabelX + dp(38), y, fieldRight, y + fieldH};
    y += fieldH + fieldGap();

    // 保活：勾选框 + 间隔（秒）
    const int boxSize = dp(16);
    l.keepAliveBox = RECT{fieldX, y + (fieldH - boxSize) / 2, fieldX + boxSize,
                          y + (fieldH - boxSize) / 2 + boxSize};
    l.keepAliveLabelX = l.keepAliveBox.right + dp(8);
    l.keepAliveSec = RECT{fieldX + dp(210), y, fieldX + dp(270), y + fieldH};
    l.keepAliveUnitX = l.keepAliveSec.right + dp(8);
    y += fieldH + fieldGap();
    l.hint = RECT{fieldX, y, fieldRight, y + dp(36)};

    // 密码状态行：左边两行说明，右边「清除密码」只在真的存过密码时可用
    l.pwdClear = RECT{fieldRight - dp(112), y + dp(42), fieldRight, y + dp(70)};
    l.pwdState = RECT{l.left, y + dp(42), l.pwdClear.left - dp(12), y + dp(74)};

    const int actionY = y + dp(84);
    l.save = RECT{fieldRight - dp(84), actionY, fieldRight, actionY + dp(32)};
    l.remove = RECT{l.save.left - dp(10) - dp(88), actionY, l.save.left - dp(10),
                    actionY + dp(32)};
    l.labelSave = RECT{fieldX, actionY, l.remove.left - dp(12), actionY + dp(32)};

    const int bottomY = windowHeight() - pad - dp(32);
    l.btnNew = RECT{pad, bottomY, pad + dp(120), bottomY + dp(32)};
    l.btnConnect = RECT{fieldRight - dp(96), bottomY, fieldRight, bottomY + dp(32)};
    l.btnClose = RECT{l.btnConnect.left - dp(10) - dp(84), bottomY, l.btnConnect.left - dp(10),
                      bottomY + dp(32)};
    l.listBottom = bottomY - dp(16);
    return l;
}
static int listMaxScroll() {
    const int n = static_cast<int>(g_host.store->sessions().size());
    const int content = n * itemH() + (n > 0 ? (n - 1) * itemGap() : 0);
    return std::max(0, content - (makeLayout().listBottom - listTop()));
}

static RECT rowRect(int index) {
    const int y = listTop() + index * (itemH() + itemGap()) - g_state.scroll;
    return RECT{padX(), y, padX() + listW(), y + itemH()};
}

static int rowFromPoint(int x, int y) {
    const int pad = padX();
    if (x < pad || x > pad + listW()) return -1;
    if (y < listTop() || y > makeLayout().listBottom) return -1;
    const int local = y - listTop() + g_state.scroll;
    if (local < 0) return -1;
    const int stride = itemH() + itemGap();
    const int index = local / stride;
    if (local - index * stride > itemH()) return -1;
    if (index < 0 || index >= static_cast<int>(g_host.store->sessions().size())) return -1;
    return index;
}

static void ensureRowVisible(int index) {
    if (index < 0) return;
    const int top = index * (itemH() + itemGap());
    const int bottom = top + itemH();
    const int viewH = makeLayout().listBottom - listTop();
    if (top - g_state.scroll < 0) g_state.scroll = top;
    if (bottom - g_state.scroll > viewH) g_state.scroll = bottom - viewH;
    g_state.scroll = std::clamp(g_state.scroll, 0, listMaxScroll());
}

// 第二行：user@host:port
static std::wstring rowDetail(const Session& s) {
    std::wstring detail;
    if (!s.user.empty()) detail += toWide(s.user) + L"@";
    detail += toWide(s.host);
    if (s.port > 0 && s.port != 22) detail += L":" + std::to_wstring(s.port);
    return detail;
}

void loadForm(const Session& s) {
    if (g_state.name) SetWindowTextW(g_state.name, toWide(s.name).c_str());
    if (g_state.host) SetWindowTextW(g_state.host, toWide(s.host).c_str());
    if (g_state.port) SetWindowTextW(g_state.port, std::to_wstring(s.port > 0 ? s.port : 22).c_str());
    if (g_state.user) SetWindowTextW(g_state.user, toWide(s.user).c_str());
    if (g_state.key) SetWindowTextW(g_state.key, toWide(s.keyPath).c_str());
    if (g_state.note) SetWindowTextW(g_state.note, toWide(s.note).c_str());
    if (g_state.proxyUrl) SetWindowTextW(g_state.proxyUrl, toWide(s.proxyUrl).c_str());
    if (g_state.proxyUser) SetWindowTextW(g_state.proxyUser, toWide(s.proxyUser).c_str());
    // 密码永远不回填：要改就重新输入，留空表示沿用保险库里的
    if (g_state.proxyPass) SetWindowTextW(g_state.proxyPass, L"");
    g_state.keepAliveOn = s.keepAliveSec > 0;
    if (g_state.keepAliveSec) {
        const int seconds = s.keepAliveSec > 0 ? s.keepAliveSec : 30;
        SetWindowTextW(g_state.keepAliveSec, std::to_wstring(seconds).c_str());
        EnableWindow(g_state.keepAliveSec, g_state.keepAliveOn ? TRUE : FALSE);
    }
    if (g_state.pwdClear) {
        SetWindowTextW(g_state.pwdClear,
                       s.keyPath.empty() ? L"清除密码" : L"清除私钥口令");
        const bool saved = s.keyPath.empty() ? s.savePassword : s.saveKeyPassphrase;
        EnableWindow(g_state.pwdClear, saved ? TRUE : FALSE);
    }
}

static Session formSession() {
    Session s;
    s.name = trim(toUtf8(dlg::textOf(g_state.name)));
    s.host = trim(toUtf8(dlg::textOf(g_state.host)));
    s.user = trim(toUtf8(dlg::textOf(g_state.user)));
    s.keyPath = trim(toUtf8(dlg::textOf(g_state.key)));
    s.note = toUtf8(dlg::textOf(g_state.note));
    s.proxyUrl = trim(toUtf8(dlg::textOf(g_state.proxyUrl)));
    s.proxyUser = trim(toUtf8(dlg::textOf(g_state.proxyUser)));
    if (g_state.keepAliveOn) {
        const int seconds = _wtoi(dlg::textOf(g_state.keepAliveSec).c_str());
        s.keepAliveSec = std::clamp(seconds > 0 ? seconds : 30, 5, 3600);
    } else {
        s.keepAliveSec = 0;
    }
    s.port = _wtoi(dlg::textOf(g_state.port).c_str());
    return s;
}

static bool formDirty() {
    if (!g_state.dlg) return false;
    Session form = formSession();
    if (form.port <= 0) form.port = 22;
    const auto& sessions = g_host.store->sessions();
    Session stored;
    stored.port = 22;
    if (g_state.selected >= 0 && g_state.selected < static_cast<int>(sessions.size()))
        stored = sessions[static_cast<std::size_t>(g_state.selected)];
    return form.name != stored.name || form.host != stored.host || form.port != stored.port ||
           form.user != stored.user || form.keyPath != stored.keyPath || form.note != stored.note ||
           form.proxyUrl != stored.proxyUrl || form.proxyUser != stored.proxyUser ||
           (g_state.proxyPass && GetWindowTextLengthW(g_state.proxyPass) > 0) ||
           form.keepAliveSec != stored.keepAliveSec;
}

static bool confirmDiscardEdits() {
    if (!formDirty()) return true;
    return msg::messageConfirm(L"放弃修改", L"表单里有还没保存的修改，切换会话会丢失它们。", L"丢弃",
                          L"继续编辑");
}
static void paintSessions(HDC dc, HWND hwnd) {
    const Layout l = makeLayout();
    const auto& sessions = g_host.store->sessions();

    // ---- 左栏 ----
    ui::drawText(dc, L"现有会话", RECT{padX(), dp(70), padX() + listW(), dp(90)},
             ui::textFaint, tinyFont(), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    const std::wstring count = std::to_wstring(sessions.size());
    const int countW = ui::textWidth(dc, count, tinyFont());
    ui::drawText(dc, count,
             RECT{padX() + listW() - countW, dp(70), padX() + listW(), dp(90)},
             ui::textFaint, tinyFont(), DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    if (sessions.empty()) {
        ui::drawText(dc, L"还没有会话。\n点左下角「新建会话」添加一个，填好地址就能直接连接。",
                 RECT{padX(), listTop(), padX() + listW(), listTop() + dp(60)},
                 ui::textFaint, tinyFont(), DT_LEFT | DT_TOP | DT_WORDBREAK);
    }
    for (int i = 0; i < static_cast<int>(sessions.size()); ++i) {
        const RECT rc = rowRect(i);
        if (rc.bottom < listTop() || rc.top > l.listBottom) continue;
        const Session& s = sessions[static_cast<std::size_t>(i)];
        const bool selected = i == g_state.selected;
        const bool hovered = i == g_state.hover;
        ui::fillRoundRect(dc, rc, dp(8),
                      selected ? ui::bgActive : (hovered ? ui::bgHover : ui::bgPanel),
                      selected ? ui::mix(ui::accent, ui::bgCard, 0.5) : 0);
        if (selected)
            ui::fillRoundRect(dc, RECT{rc.left + dp(2), rc.top + dp(12), rc.left + dp(5), rc.bottom - dp(12)},
                          dp(2), ui::accent);

        RECT nameRc{rc.left + dp(12), rc.top + dp(7), rc.right - dp(34), rc.top + dp(29)};
        ui::drawText(dc, ui::ellipsize(dc, toWide(s.name), uiFontBold(), nameRc.right - nameRc.left),
                 nameRc, selected ? ui::text : ui::textDim, uiFontBold(),
                 DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        RECT detailRc{rc.left + dp(12), rc.top + dp(28), rc.right - dp(12), rc.bottom - dp(6)};
        ui::drawText(dc, ui::ellipsize(dc, rowDetail(s), tinyFont(), detailRc.right - detailRc.left),
                 detailRc, ui::textFaint, tinyFont(),
                 DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        // 当前会话右上角的绿点（宿主没给当前会话时就不画）
        if (g_host.currentSession && !g_host.currentSession->empty() &&
            s.name == *g_host.currentSession)
            ui::fillCircle(dc, rc.right - dp(14), rc.top + dp(16), dp(3), ui::success);
    }

    const int maxScroll = listMaxScroll();
    if (maxScroll > 0) {
        const int trackTop = listTop();
        const int trackH = std::max<int>(dp(20), l.listBottom - trackTop);
        const int thumbH = std::max(dp(24), trackH * trackH / (trackH + maxScroll));
        const int thumbY = trackTop + (trackH - thumbH) * g_state.scroll / maxScroll;
        ui::fillRoundRect(dc,
                      RECT{padX() + listW() - dp(3), thumbY, padX() + listW(),
                           thumbY + thumbH},
                      dp(2), ui::mix(ui::textFaint, ui::bgCard, 0.35));
    }

    // ---- 右栏 ----
    auto label = [&](const wchar_t* text, int x, int y) {
        ui::drawText(dc, text, RECT{x, y, x + l.labelW, y + dp(30)}, ui::textDim, uiFont(),
                 DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    };
    label(L"名称", l.left, l.name.top);
    label(L"主机", l.left, l.host.top);
    label(L"端口", l.left, l.port.top);
    label(L"用户", l.userLabelX, l.port.top);
    label(L"私钥", l.left, l.key.top);
    label(L"备注", l.left, l.note.top);
    label(L"代理", l.left, l.proxyUrl.top);
    label(L"用户", l.left, l.proxyUser.top);
    label(L"密码", l.proxyPassLabelX, l.proxyPass.top);

    dlg::paintEditFrame(dc, hwnd, g_state.name);
    dlg::paintEditFrame(dc, hwnd, g_state.host);
    dlg::paintEditFrame(dc, hwnd, g_state.port);
    dlg::paintEditFrame(dc, hwnd, g_state.user);
    dlg::paintEditFrame(dc, hwnd, g_state.key);
    dlg::paintEditFrame(dc, hwnd, g_state.note);
    dlg::paintEditFrame(dc, hwnd, g_state.proxyUrl);
    dlg::paintEditFrame(dc, hwnd, g_state.proxyUser);
    dlg::paintEditFrame(dc, hwnd, g_state.proxyPass);

    // 保活行：勾选框 + 间隔（秒）
    label(L"保活", l.left, l.keepAliveSec.top);
    ui::fillRoundRect(dc, l.keepAliveBox, dp(3), g_state.keepAliveOn ? ui::action : dlg::bgInput,
                  g_state.keepAliveOn ? ui::action : ui::border);
    if (g_state.keepAliveOn)
        ui::drawText(dc, L"✓", l.keepAliveBox, 0xFFFFFF, tinyFont(),
                 DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    ui::drawText(dc, L"保持活动状态",
             RECT{l.keepAliveLabelX, l.keepAliveSec.top, l.keepAliveSec.left - dp(10),
                  l.keepAliveSec.bottom},
             ui::text, uiFont(), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    ui::drawText(dc, L"秒",
             RECT{l.keepAliveUnitX, l.keepAliveSec.top, l.keepAliveUnitX + dp(30),
                  l.keepAliveSec.bottom},
             ui::textDim, uiFont(), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    dlg::paintEditFrame(dc, hwnd, g_state.keepAliveSec);

    const RECT& hint = l.hint;
    ui::drawText(dc, L"私钥可留空（会尝试 ~/.ssh 默认密钥）；代理留空表示直连。", hint,
             ui::textFaint, tinyFont(), DT_LEFT | DT_TOP | DT_WORDBREAK);

    // 口令本体在密码保险库里，sessions.ini 只有 savepassword/savekeypassphrase 标记
    const Session* selectedSession =
        g_state.selected >= 0 && g_state.selected < static_cast<int>(g_host.store->sessions().size())
            ? &g_host.store->sessions()[static_cast<std::size_t>(g_state.selected)]
            : nullptr;
    bool passwordSaved = selectedSession && selectedSession->savePassword;
    std::wstring passwordText;
    if (selectedSession && !selectedSession->keyPath.empty()) {
        passwordSaved = selectedSession->saveKeyPassphrase;
        passwordText = passwordSaved
                           ? L"私钥口令：已保存到 " + secrets::location(*g_host.vault) +
                                 L"，连接时自动使用"
                           : L"私钥口令：未保存（连接时输入口令，可勾选记住）";
    } else if (passwordSaved) {
        passwordText = L"密码：已保存到 " + secrets::location(*g_host.vault) + L"，连接时自动使用";
    } else {
        passwordText = L"密码：未保存（连接时勾选「记住密码」即可保存）";
    }
    ui::drawText(dc, passwordText, l.pwdState, passwordSaved ? ui::success : ui::textFaint,
             tinyFont(), DT_LEFT | DT_TOP | DT_WORDBREAK);

    const std::wstring formState =
        g_state.selected >= 0 && g_state.selected < static_cast<int>(g_host.store->sessions().size())
            ? L"修改后点「保存」写回，点「连接」直接连过去。"
            : L"正在新建会话：填好后点「保存」或「连接」。";
    ui::drawText(dc, formState, l.labelSave, ui::textFaint, tinyFont(),
             DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}
static void selectRow(HWND hwnd, int index) {
    if (index == g_state.selected) return;
    if (!confirmDiscardEdits()) return;
    g_state.selected = index;
    const auto& sessions = g_host.store->sessions();
    if (index >= 0 && index < static_cast<int>(sessions.size()))
        loadForm(sessions[static_cast<std::size_t>(index)]);
    else
        loadForm(Session{});
    ensureRowVisible(index);
    InvalidateRect(hwnd, nullptr, FALSE);
}

// 会话编辑后的口令同步在 ui_secrets.{h,cpp}：secrets::syncAfterEdit()。
// 「改了什么就作废 / 只改名就搬家 / 搬家失败旧条目留不留」的判定都在那一层，
// 这里只决定要不要提示用户、要不要写日志。

// 保存表单；保存失败（校验不过）返回 false
bool saveForm(HWND hwnd) {
    Session s = formSession();
    if (s.name.empty()) s.name = s.host;
    if (s.name.empty() || s.host.empty()) {
        msg::messageWarn(L"信息不完整", L"名称和主机不能为空。");
        SetFocus(s.host.empty() ? g_state.host : g_state.name);
        return false;
    }
    if (s.port <= 0 || s.port > 65535) {
        msg::messageWarn(L"端口无效", L"端口必须在 1-65535 之间。");
        SetFocus(g_state.port);
        return false;
    }

    // 代理地址：先校验再规范化，避免把密码写进 sessions.ini
    std::string proxyPasswordFromUrl;
    if (!s.proxyUrl.empty()) {
        ProxyConfig proxy;
        std::string error;
        if (!parseProxyUrl(s.proxyUrl, proxy, error)) {
            msg::messageWarn(L"代理地址无效",
                        toWide(error) + L"\n\n示例：socks5://127.0.0.1:1080 或 http://proxy:8080");
            SetFocus(g_state.proxyUrl);
            return false;
        }
        if (!proxy.user.empty()) s.proxyUser = proxy.user;
        proxyPasswordFromUrl = proxy.password;
        s.proxyUrl = proxyToUrl(proxy);  // 去掉 URL 里的凭据，只留 scheme://host:port
    }
    if (!s.keyPath.empty()) s.keyPath = expandPath(s.keyPath);

    if (g_state.selected < 0 && g_host.store->find(s.name)) {
        msg::messageWarn(L"名称已存在", L"已经有同名会话了，换个名字，或先在左侧选中它再修改。");
        SetFocus(g_state.name);
        return false;
    }
    const auto& sessions = g_host.store->sessions();
    bool passwordDropped = false;
    std::string renamedFrom;
    if (g_state.selected >= 0 && g_state.selected < static_cast<int>(sessions.size())) {
        const Session old = sessions[static_cast<std::size_t>(g_state.selected)];
        // 改名要把口令搬到新条目名下；保险库锁着时先请用户解锁，
        // 否则读不到旧口令，只能把保存标记清掉，等于丢密码。
        if ((old.savePassword || old.saveKeyPassphrase) && old.name != s.name &&
            !g_host.vault->unlocked() && secrets::filePresent() && !g_host.unlockVault()) {
            msg::messageWarn(L"需要解锁密码保险库",
                        L"改名后要把已保存的口令迁到新条目名下，请先解锁密码保险库；"
                        L"取消解锁则本次修改不会保存。");
            return false;
        }
        // 密码与私钥口令各一条，判定一样、提示也一样：丢了哪条都要告诉用户
        for (const secrets::Kind kind : {secrets::Kind::Password, secrets::Kind::KeyPassphrase}) {
            std::string error;
            const secrets::Synced synced = secrets::syncAfterEdit(old, s, kind, &error);
            if (synced == secrets::Synced::MoveFailed)
                guiLog(std::string("迁移已保存的") + toUtf8(secrets::label(kind)) + "失败：" + error);
            if (synced != secrets::Synced::Kept && synced != secrets::Synced::Moved)
                passwordDropped = true;
        }
        if (old.name != s.name) { renamedFrom = old.name; g_host.store->remove(old.name); }
        // 代理密码作废旧条目就够，不额外提示：它只在代理地址那一栏里用得到
        secrets::syncAfterEdit(old, s, secrets::Kind::ProxyPassword);
    }

    // 新输入的代理密码（含 URL 里带的）存进保险库；新会话也走这里
    if (!s.proxyUrl.empty()) {
        std::wstring typed = g_state.proxyPass ? dlg::textOf(g_state.proxyPass) : std::wstring();
        std::string proxyPassword = typed.empty() ? proxyPasswordFromUrl : toUtf8(typed);
        if (!proxyPassword.empty()) {
            if (g_host.vault->unlocked()) {
                std::string error;
                if (saveCredential(secrets::entryTarget(s.name, secrets::Kind::ProxyPassword),
                                   proxyPassword, &error)) {
                    secrets::setSaved(s, secrets::Kind::ProxyPassword, true);
                } else {
                    guiLog("保存代理密码失败：" + error);
                }
            } else {
                guiLog("保险库未解锁，代理密码本次不保存");
            }
        }
        wipeString(proxyPassword);
    }

    g_host.store->upsert(s);
    g_host.store->save();
    if (!renamedFrom.empty()) g_host.renamed(renamedFrom, s.name);
    // 「这条会话要不要变成当前会话」只有宿主能判断（它才知道连接忙不忙）
    g_host.saved(s);

    g_state.selected = -1;
    const auto& after = g_host.store->sessions();
    for (int i = 0; i < static_cast<int>(after.size()); ++i) {
        if (after[i].name == s.name) {
            g_state.selected = i;
            break;
        }
    }
    loadForm(s);
    ensureRowVisible(g_state.selected);
    g_host.status(L"已保存会话 " + toWide(s.name) +
              (passwordDropped ? L"（旧口令已从 " + secrets::backend() + L" 删除）" : L""));
    InvalidateRect(hwnd, nullptr, FALSE);
    g_host.changed();
    return true;
}

static void deleteRow(HWND hwnd) {
    const auto& sessions = g_host.store->sessions();
    if (g_state.selected < 0 || g_state.selected >= static_cast<int>(sessions.size())) return;
    const Session removed = sessions[static_cast<std::size_t>(g_state.selected)];
    const std::string name = removed.name;
    // 私钥会话挂的叫私钥口令、其它叫密码：文案和条目名都由 kind 决定，别在这儿各写一份
    const secrets::Kind secretKind =
        removed.keyPath.empty() ? secrets::Kind::Password : secrets::Kind::KeyPassphrase;
    const bool savedSecret = secrets::saved(removed, secrets::Kind::Password) ||
                             secrets::saved(removed, secrets::Kind::KeyPassphrase);
    const std::wstring secretName = secrets::label(secretKind);
    const std::wstring passwordNote =
        savedSecret
            ? (g_host.vault->unlocked()
                   ? L"\n\n" + secrets::backend() + L" 里保存的" + secretName + L"也会一起删除。"
                   : L"\n\n这条会话的" + secretName + L"保存在密码保险库里；保险库锁定期间无法立即删除，"
                     L"下次解锁时会自动清理。")
            : std::wstring();
    if (!msg::messageConfirm(L"删除会话",
                        L"确定删除会话 “" + toWide(name) + L"” 吗？（不会影响远端主机）" +
                            passwordNote,
                        L"删除", L"取消"))
        return;
    // 会话没了，三类口令都没有归属了：一并清掉，别在保险库里留孤儿
    for (const secrets::Kind kind :
         {secrets::Kind::Password, secrets::Kind::KeyPassphrase, secrets::Kind::ProxyPassword}) {
        if (secrets::saved(removed, kind)) deleteCredential(secrets::entryTarget(name, kind));
    }
    g_host.store->remove(name);
    g_host.store->save();

    const int count = static_cast<int>(g_host.store->sessions().size());
    g_state.selected = count > 0 ? std::min(g_state.selected, count - 1) : -1;
    if (g_state.selected >= 0)
        loadForm(g_host.store->sessions()[static_cast<std::size_t>(g_state.selected)]);
    else
        loadForm(Session{});
    ensureRowVisible(g_state.selected);
    InvalidateRect(hwnd, nullptr, FALSE);
    g_host.changed();
}

// 「清除密码」：从当前后端里删掉条目，并把会话上的标记复位
static void clearSecret(HWND hwnd) {
    const auto& sessions = g_host.store->sessions();
    if (g_state.selected < 0 || g_state.selected >= static_cast<int>(sessions.size())) return;
    if (!confirmDiscardEdits()) return;
    Session session = sessions[static_cast<std::size_t>(g_state.selected)];
    // 私钥会话清的是私钥口令，其它清的是密码：同一件事，只差条目名和文案
    const secrets::Kind kind =
        session.keyPath.empty() ? secrets::Kind::Password : secrets::Kind::KeyPassphrase;
    const std::wstring what = secrets::label(kind);
    if (!secrets::saved(session, kind)) {
        msg::messageInfo(L"没有保存" + what, L"这个会话没有保存过" + what + L"。");
        return;
    }
    if (!msg::messageConfirm(L"清除" + what,
                        L"从 " + secrets::backend() + L" 里删除会话 “" + toWide(session.name) +
                            L"” 的" + what + L"？\n\n下次连接需要重新输入。",
                        L"清除", L"取消"))
        return;

    // 条目只在保险库里：锁着就先解锁；没有 vault.dat 时没有可删的条目，
    // 直接复位标记即可。
    if (!g_host.vault->unlocked() && secrets::filePresent() && !g_host.unlockVault()) return;

    std::string error;
    if (g_host.vault->unlocked() &&
        !deleteCredential(secrets::entryTarget(session.name, kind), &error)) {
        msg::messageWarn(L"清除失败", toWide(error));
        return;
    }
    secrets::setSaved(session, kind, false);
    g_host.store->upsert(session);
    g_host.store->save();
    loadForm(session);
    g_host.status(L"已清除 “" + toWide(session.name) + L"” 的保存" + what);
    InvalidateRect(hwnd, nullptr, FALSE);
}

static void newBlank(HWND hwnd) {
    if (!confirmDiscardEdits()) return;
    g_state.selected = -1;
    loadForm(Session{});
    SetFocus(g_state.name);
    InvalidateRect(hwnd, nullptr, FALSE);
}

// 连接：有改动先存盘，然后关掉管理窗口交给调用方去连
static void requestConnect(HWND hwnd) {
    Session form = formSession();
    if (form.name.empty() && form.host.empty()) {
        msg::messageWarn(L"还没有会话", L"请先在左侧选择一个会话，或新建一个。");
        return;
    }
    if (formDirty() && !saveForm(hwnd)) return;
    form = formSession();
    if (form.name.empty()) form.name = form.host;
    if (!g_host.store->find(form.name)) return;
    g_state.connectAfterClose = true;
    g_state.connectName = form.name;
    DestroyWindow(hwnd);
}
LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    LRESULT colorResult = 0;
    if (dlg::handleDialogColor(msg, reinterpret_cast<HDC>(wp), reinterpret_cast<HWND>(lp),
                               colorResult))
        return colorResult;

    switch (msg) {
        case WM_CREATE: {
            const Layout l = makeLayout();
            g_state.name = dlg::addEdit(hwnd, ID_MGR_NAME, L"", l.name.left, l.name.top,
                                 l.name.right - l.name.left, l.name.bottom - l.name.top);
            g_state.host = dlg::addEdit(hwnd, ID_MGR_HOST, L"", l.host.left, l.host.top,
                                 l.host.right - l.host.left, l.host.bottom - l.host.top);
            g_state.port =
                dlg::addEdit(hwnd, ID_MGR_PORT, L"", l.port.left, l.port.top, l.port.right - l.port.left,
                        l.port.bottom - l.port.top, ES_NUMBER);
            g_state.user = dlg::addEdit(hwnd, ID_MGR_USER, L"", l.user.left, l.user.top,
                                 l.user.right - l.user.left, l.user.bottom - l.user.top);
            g_state.key = dlg::addEdit(hwnd, ID_MGR_KEY, L"", l.key.left, l.key.top,
                                l.key.right - l.key.left, l.key.bottom - l.key.top);
            g_state.note = dlg::addEdit(hwnd, ID_MGR_NOTE, L"", l.note.left, l.note.top,
                                 l.note.right - l.note.left, l.note.bottom - l.note.top);
            g_state.proxyUrl = dlg::addEdit(hwnd, ID_MGR_PROXY_URL, L"", l.proxyUrl.left,
                                     l.proxyUrl.top, l.proxyUrl.right - l.proxyUrl.left,
                                     l.proxyUrl.bottom - l.proxyUrl.top);
            g_state.proxyUser = dlg::addEdit(hwnd, ID_MGR_PROXY_USER, L"", l.proxyUser.left,
                                      l.proxyUser.top, l.proxyUser.right - l.proxyUser.left,
                                      l.proxyUser.bottom - l.proxyUser.top);
            g_state.proxyPass = dlg::addEdit(hwnd, ID_MGR_PROXY_PASS, L"", l.proxyPass.left,
                                      l.proxyPass.top, l.proxyPass.right - l.proxyPass.left,
                                      l.proxyPass.bottom - l.proxyPass.top, ES_PASSWORD);
            g_state.keepAliveSec = dlg::addEdit(hwnd, ID_MGR_KEEPALIVE, L"30", l.keepAliveSec.left,
                                         l.keepAliveSec.top,
                                         l.keepAliveSec.right - l.keepAliveSec.left,
                                         l.keepAliveSec.bottom - l.keepAliveSec.top, ES_NUMBER);
            // 深色主题下 EM_SETCUEBANNER 不渲染，自己画占位文字
            if (g_state.proxyUrl) SetWindowSubclass(g_state.proxyUrl, proxyCueProc, 1, reinterpret_cast<DWORD_PTR>(kProxyCueUrl));
            if (g_state.proxyUser) SetWindowSubclass(g_state.proxyUser, proxyCueProc, 2, reinterpret_cast<DWORD_PTR>(kProxyCueUser));
            if (g_state.proxyPass) SetWindowSubclass(g_state.proxyPass, proxyCueProc, 3, reinterpret_cast<DWORD_PTR>(kProxyCuePass));
            auto button = [&](int id, const wchar_t* text, const RECT& rc, bool primary = false) {
                return dlg::addButton(hwnd, id, text, rc.left, rc.top, rc.right - rc.left,
                                 rc.bottom - rc.top, primary);
            };
            button(ID_MGR_BROWSE, L"浏览", l.browse);
            button(ID_MGR_SAVE, L"保存", l.save);
            button(ID_MGR_DELETE, L"删除", l.remove);
            g_state.pwdClear = button(ID_MGR_CLEAR_PWD, L"清除密码", l.pwdClear);
            button(ID_MGR_NEW, L"＋ 新建会话", l.btnNew, true);
            button(ID_MGR_CLOSE, L"关闭", l.btnClose);
            button(ID_MGR_CONNECT, L"连接", l.btnConnect, true);

            const auto& sessions = g_host.store->sessions();
            loadForm(g_state.selected >= 0 && g_state.selected < static_cast<int>(sessions.size())
                               ? sessions[static_cast<std::size_t>(g_state.selected)]
                               : Session{});
            return 0;
        }
        case WM_PAINT:
            dlg::paintDialog(hwnd, L"会话管理", L"现有会话都在左边；右侧表单选中即可编辑",
                        [&](HDC dc) { paintSessions(dc, hwnd); });
            return 0;
        case WM_DRAWITEM:
            dlg::handleDrawItem(hwnd, *reinterpret_cast<DRAWITEMSTRUCT*>(lp));
            return TRUE;
        case WM_MOUSEMOVE: {
            const POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            dlg::trackCloseHover(hwnd, pt.x, pt.y);
            const int index = rowFromPoint(pt.x, pt.y);
            if (index != g_state.hover) {
                g_state.hover = index;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            if (g_state.hover != -1) {
                g_state.hover = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONDOWN: {
            const POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (dlg::isOnCloseButton(hwnd, pt)) {
                DestroyWindow(hwnd);
                return 0;
            }
            const int index = rowFromPoint(pt.x, pt.y);
            if (index >= 0) {
                selectRow(hwnd, index);
                return 0;
            }
            // 保活勾选框
            {
                const Layout layout = makeLayout();
                if (PtInRect(&layout.keepAliveBox, pt)) {
                    g_state.keepAliveOn = !g_state.keepAliveOn;
                    if (g_state.keepAliveSec)
                        EnableWindow(g_state.keepAliveSec, g_state.keepAliveOn ? TRUE : FALSE);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            }
            dlg::focusEditAt(hwnd, pt);
            return 0;
        }
        case WM_LBUTTONDBLCLK: {
            const POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            const int index = rowFromPoint(pt.x, pt.y);
            if (index < 0) return 0;
            if (index != g_state.selected) selectRow(hwnd, index);
            requestConnect(hwnd);
            return 0;
        }
        case WM_MOUSEWHEEL: {
            const int delta = GET_WHEEL_DELTA_WPARAM(wp);
            g_state.scroll =
                std::clamp(g_state.scroll - delta * dp(40) / WHEEL_DELTA, 0, listMaxScroll());
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_KEYDOWN: {
            const int count = static_cast<int>(g_host.store->sessions().size());
            if (wp == VK_ESCAPE) {
                DestroyWindow(hwnd);
                return 0;
            }
            if (wp == VK_RETURN) {
                requestConnect(hwnd);
                return 0;
            }
            if ((wp == VK_DOWN || wp == VK_UP) && count > 0) {
                const int step = wp == VK_DOWN ? 1 : -1;
                selectRow(hwnd, std::clamp(g_state.selected + step, 0, count - 1));
                return 0;
            }
            if (wp == VK_DELETE) {
                deleteRow(hwnd);
                return 0;
            }
            if (wp == VK_INSERT) {
                newBlank(hwnd);
                return 0;
            }
            break;
        }
        case WM_COMMAND: {
            const int id = LOWORD(wp);
            const int code = HIWORD(wp);
            if (code == EN_SETFOCUS || code == EN_KILLFOCUS) {
                InvalidateRect(hwnd, nullptr, FALSE);  // 重画输入框焦点描边
                return 0;
            }
            if (id == IDOK) {
                saveForm(hwnd);
                return 0;
            }
            if (id == IDCANCEL) {
                DestroyWindow(hwnd);
                return 0;
            }
            switch (id) {
                case ID_MGR_BROWSE: {
                    wchar_t file[MAX_PATH] = L"";
                    OPENFILENAMEW ofn{};
                    ofn.lStructSize = sizeof(ofn);
                    ofn.hwndOwner = hwnd;
                    ofn.lpstrFilter = L"私钥文件\0*.*\0\0";
                    ofn.lpstrFile = file;
                    ofn.nMaxFile = MAX_PATH;
                    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
                    if (GetOpenFileNameW(&ofn)) SetWindowTextW(g_state.key, file);
                    return 0;
                }
                case ID_MGR_SAVE:
                    saveForm(hwnd);
                    return 0;
                case ID_MGR_DELETE:
                    deleteRow(hwnd);
                    return 0;
                case ID_MGR_CLEAR_PWD:
                    clearSecret(hwnd);
                    return 0;
                case ID_MGR_NEW:
                    newBlank(hwnd);
                    return 0;
                case ID_MGR_CONNECT:
                    requestConnect(hwnd);
                    return 0;
                case ID_MGR_CLOSE:
                    DestroyWindow(hwnd);
                    return 0;
                default:
                    break;
            }
            return 0;
        }
        case WM_NCHITTEST: return dlg::hitTestDialog(hwnd, lp);
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            g_state.dlg = nullptr;
            g_state.name = nullptr;
            g_state.host = nullptr;
            g_state.port = nullptr;
            g_state.user = nullptr;
            g_state.key = nullptr;
            g_state.note = nullptr;
            g_state.pwdClear = nullptr;
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void openManager(bool startBlank) {
    // 没交宿主就别开窗口：清单、文案和那六个动作全在 Host 里，缺一个都是空指针调用
    if (!g_host.store || !g_host.vault || !g_host.unlockVault || !g_host.status ||
        !g_host.changed || !g_host.renamed || !g_host.saved || !g_host.connect)
        return;

    static bool registered = false;
    if (!registered) {
        dlg::registerWindowClass(windowProc, L"RshellSessionMgr", CS_DROPSHADOW | CS_DBLCLKS);
        registered = true;
    }

    g_state = State();
    const auto& sessions = g_host.store->sessions();
    if (!startBlank) {
        // 先选中当前会话那一行，没有当前会话（或宿主没给）就选第一条
        if (g_host.currentSession) {
            for (int i = 0; i < static_cast<int>(sessions.size()); ++i) {
                if (sessions[i].name == *g_host.currentSession) {
                    g_state.selected = i;
                    break;
                }
            }
        }
        if (g_state.selected < 0 && !sessions.empty()) g_state.selected = 0;
    }

    HWND dialog = dlg::createDialogWindow(L"RshellSessionMgr", L"会话", windowWidth(), windowHeight());
    if (!dialog) return;
    g_state.dlg = dialog;
    ensureRowVisible(g_state.selected);
    dlg::runModalLoop(dialog);

    if (!g_state.connectAfterClose) return;
    const std::string name = g_state.connectName;
    g_state.connectAfterClose = false;
    g_state.connectName.clear();
    g_host.connect(name);
}

}  // namespace rshell::sessions

#endif  // _WIN32

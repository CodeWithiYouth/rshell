// ui_menu.cpp - 自绘弹出菜单的实现（对外语义见 ui_menu.h）
#include "ui_menu.h"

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

namespace rshell::popup {

namespace {

// 字体和进程实例由宿主经 dlg::configureHost() / configureFonts() 交下来（见 ui_dialog.h）。
// 这一层只认这几个取之即用的东西，不认 App。
HFONT menuFont() { return dlg::style().fonts.ui; }
HFONT menuFontBold() { return dlg::style().fonts.uiBold; }
HFONT menuTinyFont() { return dlg::style().fonts.tiny; }
HINSTANCE menuInstance() { return dlg::style().instance; }

}  // namespace

// 菜单自己的那份状态：同一时刻只会有一个菜单开着，父子两级共用它。
// 放在 namespace popup 里而不是匿名命名空间，是因为布局回归测试要直接构造它（见 ui_menu.h）。
State g_popup;

// Item / State 的声明在 ui_menu.h：调用方要自己拼菜单项，测试要直接构造状态。

int itemHeight() { return dp(30); }
int separatorHeight() { return dp(11); }
int padY() { return dp(6); }
int padX() { return dp(6); }

int contentHeight(const std::vector<Item>& items) {
    int height = padY() * 2;
    for (const Item& item : items) height += item.separator ? separatorHeight() : itemHeight();
    return height;
}

// 菜单宽度：文字 + 右侧（快捷键/子菜单箭头）一列，父子两级用同一套规则
int menuWidth(HDC dc, const std::vector<Item>& items) {
    int textW = 0;
    int tailW = 0;
    for (const Item& item : items) {
        if (item.separator) continue;
        textW = std::max(textW, ui::textWidth(dc, item.text, menuFont()));
        tailW = std::max(tailW, ui::textWidth(dc, item.shortcut, menuTinyFont()));
        if (!item.children.empty()) tailW = std::max(tailW, dp(12));
    }
    return std::max(dp(200), dp(30) + textW + (tailW > 0 ? tailW + dp(28) : 0));
}

// 第 index 项的矩形（相对弹出窗口客户区）
RECT itemRect(const std::vector<Item>& items, const RECT& client, int index) {
    int y = padY();
    for (int i = 0; i < index; ++i) {
        const Item& prev = items[static_cast<std::size_t>(i)];
        y += prev.separator ? separatorHeight() : itemHeight();
    }
    const Item& item = items[static_cast<std::size_t>(index)];
    const int h = item.separator ? separatorHeight() : itemHeight();
    return RECT{padX(), y, client.right - padX(), y + h};
}

int hitItem(const std::vector<Item>& items, HWND hwnd, POINT pt) {
    RECT client;
    GetClientRect(hwnd, &client);
    for (int i = 0; i < static_cast<int>(items.size()); ++i) {
        const Item& item = items[static_cast<std::size_t>(i)];
        if (item.separator || !item.enabled) continue;
        const RECT rc = itemRect(items, client, i);
        if (PtInRect(&rc, pt)) return i;
    }
    return -1;
}

// 二级菜单打开时，把当前项左右的内边距也算作该项。
// 否则鼠标从菜单项划向二级菜单、经过 6dp 内边距时，hitItem 会返回 -1，
// 子菜单被当成“移到空白处”立刻关掉，表现为有时划不进二级菜单。
int hitParentItem(const std::vector<Item>& items, HWND hwnd, POINT pt) {
    const int index = hitItem(items, hwnd, pt);
    if (index >= 0 || g_popup.openIndex < 0) return index;

    RECT client{};
    GetClientRect(hwnd, &client);
    if (pt.x < client.left || pt.x >= client.right) return -1;
    const RECT openRc = itemRect(items, client, g_popup.openIndex);
    if (pt.y >= openRc.top && pt.y < openRc.bottom) return g_popup.openIndex;
    return -1;
}

namespace {

constexpr wchar_t kPopupClass[] = L"RshellPopupMenu";
constexpr wchar_t kSubmenuClass[] = L"RshellPopupSubmenu";
// 鼠标离开菜单项、穿过内边距划向二级菜单时，延迟关闭子菜单；
// 鼠标进入子菜单会取消这个定时器。
constexpr UINT_PTR kSubmenuCloseTimer = 1;
constexpr UINT kSubmenuCloseDelayMs = 220;


void finish(int result) {
    // 结果一旦落定就不再改写：窗口销毁、owner 重新激活都会再收到 WM_ACTIVATE(WA_INACTIVE)，
    // 那次清场消息不能把用户真正选中的 id 覆盖成 0。
    if (g_popup.done) return;
    g_popup.result = result;
    g_popup.done = true;
}

// 上下移动但不落在分隔线/禁用项上
void moveHover(int step) {
    const int n = static_cast<int>(g_popup.items.size());
    int index = g_popup.hover;
    for (int guard = 0; guard < n; ++guard) {
        index = (index + step + n) % n;
        const Item& item = g_popup.items[static_cast<std::size_t>(index)];
        if (!item.separator && item.enabled) {
            g_popup.hover = index;
            return;
        }
    }
}

// 子菜单内部的上下移动；-1 表示还没进入任何一项
void moveChildHover(int step) {
    const int n = static_cast<int>(g_popup.childItems.size());
    if (n <= 0) return;
    int index = g_popup.childHover < 0 && step < 0 ? 0 : g_popup.childHover;
    for (int guard = 0; guard < n; ++guard) {
        index = (index + step + n) % n;
        const Item& item = g_popup.childItems[static_cast<std::size_t>(index)];
        if (!item.separator && item.enabled) {
            g_popup.childHover = index;
            return;
        }
    }
}

void paintMenu(HWND hwnd, const std::vector<Item>& items, int hover) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT client;
    GetClientRect(hwnd, &client);
    if (client.right <= 0 || client.bottom <= 0) {
        EndPaint(hwnd, &ps);
        return;
    }
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, client.right, client.bottom);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);

    ui::fillRect(mem, client, ui::bgCard);
    ui::fillRoundRect(mem, client, dp(8), ui::bgCard, ui::border);

    for (int i = 0; i < static_cast<int>(items.size()); ++i) {
        const Item& item = items[static_cast<std::size_t>(i)];
        const RECT rc = itemRect(items, client, i);
        if (item.separator) {
            ui::drawHLine(mem, rc.left + dp(6), rc.right - dp(6), (rc.top + rc.bottom) / 2,
                          ui::borderSoft);
            continue;
        }
        if (i == hover) {
            RECT hi = rc;
            hi.top += dp(1);
            hi.bottom -= dp(1);
            ui::fillRoundRect(mem, hi, dp(6), ui::bgHover);
        }
        const std::uint32_t fg =
            !item.enabled ? ui::textFaint : (item.danger ? ui::danger : ui::text);
        RECT textRc = rc;
        textRc.left += dp(12);
        textRc.right -= dp(12);
        if (!item.children.empty()) {
            // 子菜单箭头占最右一格，快捷键（如果有）往左让位
            ui::drawText(mem, L"›", RECT{textRc.right - dp(10), rc.top, textRc.right, rc.bottom},
                         ui::textDim, menuFontBold(), DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
            textRc.right -= dp(22);
        }
        if (!item.shortcut.empty()) {
            const int shortcutW = ui::textWidth(mem, item.shortcut, menuTinyFont());
            ui::drawText(mem, item.shortcut,
                         RECT{textRc.right - shortcutW, rc.top, textRc.right, rc.bottom},
                         ui::textFaint, menuTinyFont(), DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
            textRc.right -= shortcutW + dp(16);
        }
        ui::drawText(mem, ui::ellipsize(mem, item.text, menuFont(), textRc.right - textRc.left),
                     textRc, fg, menuFont(), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }

    BitBlt(dc, 0, 0, client.right, client.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

void destroySubmenu() {
    if (g_popup.hwnd) KillTimer(g_popup.hwnd, kSubmenuCloseTimer);
    if (g_popup.child && IsWindow(g_popup.child)) DestroyWindow(g_popup.child);
    g_popup.child = nullptr;
    g_popup.childItems.clear();
    g_popup.openIndex = -1;
    g_popup.childHover = -1;
}

void openSubmenu(int index) {
    if (!g_popup.hwnd || index < 0 || index >= static_cast<int>(g_popup.items.size())) return;
    const Item& item = g_popup.items[static_cast<std::size_t>(index)];
    if (item.children.empty()) {
        destroySubmenu();
        return;
    }
    if (g_popup.hwnd) KillTimer(g_popup.hwnd, kSubmenuCloseTimer);
    if (index == g_popup.openIndex && g_popup.child) return;

    destroySubmenu();
    g_popup.childItems = item.children;
    g_popup.openIndex = index;

    // 与父项上沿对齐；右边放不下就翻到左边（☰ 就在右上角，实际基本都往左翻）
    RECT client;
    GetClientRect(g_popup.hwnd, &client);
    RECT anchor = itemRect(g_popup.items, client, index);
    POINT pt{anchor.left, anchor.top - padY()};
    ClientToScreen(g_popup.hwnd, &pt);

    HDC dc = GetDC(g_popup.hwnd);
    const int width = menuWidth(dc, g_popup.childItems);
    ReleaseDC(g_popup.hwnd, dc);
    const int height = contentHeight(g_popup.childItems);

    RECT parent{};
    GetWindowRect(g_popup.hwnd, &parent);
    const RECT work = workAreaAt(pt);

    // 和父菜单重叠 1dp，不留缝隙：鼠标从菜单项划向二级菜单时不会掉进空隙。
    const int overlap = dp(1);
    int x = parent.right - overlap;
    if (x + width > work.right) x = parent.left - width + overlap;
    int y = pt.y;
    if (y + height > work.bottom) y = work.bottom - height;
    x = std::max<int>(x, work.left);
    y = std::max<int>(y, work.top);

    g_popup.child = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
                                    kSubmenuClass, L"", WS_POPUP, x, y, width, height,
                                    g_popup.hwnd, nullptr, menuInstance(), nullptr);
    if (!g_popup.child) {
        g_popup.openIndex = -1;
        g_popup.childItems.clear();
        return;
    }
    dlg::applyRoundRegion(g_popup.child, width, height);
    ShowWindow(g_popup.child, SW_SHOWNOACTIVATE);
}

// 二级菜单窗口：不抢焦点（父窗口的键盘处理继续有效），点中即返回结果
LRESULT CALLBACK submenuProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            paintMenu(hwnd, g_popup.childItems, g_popup.childHover);
            return 0;
        case WM_MOUSEMOVE: {
            // 进入二级菜单即取消父菜单的延迟关闭
            if (g_popup.hwnd) KillTimer(g_popup.hwnd, kSubmenuCloseTimer);
            const int index = hitItem(g_popup.childItems, hwnd,
                                      POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
            if (index != g_popup.childHover) {
                g_popup.childHover = index;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            const int index = hitItem(g_popup.childItems, hwnd,
                                      POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
            if (index >= 0) finish(g_popup.childItems[static_cast<std::size_t>(index)].id);
            return 0;
        }
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_CLOSE:
            finish(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CALLBACK popupProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            paintMenu(hwnd, g_popup.items, g_popup.hover);
            return 0;
        case WM_MOUSEMOVE: {
            // 指针还在父菜单里移动：先撤销可能挂起的“延迟关闭”
            KillTimer(hwnd, kSubmenuCloseTimer);
            const POINT local{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            const int index = hitParentItem(g_popup.items, hwnd, local);
            if (index != g_popup.hover) {
                g_popup.hover = index;
                g_popup.suppressed = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            if (index >= 0 && index != g_popup.suppressed &&
                !g_popup.items[static_cast<std::size_t>(index)].children.empty()) {
                openSubmenu(index);
            } else if (index >= 0 && g_popup.openIndex != index) {
                destroySubmenu();
            } else if (index < 0 && g_popup.openIndex >= 0) {
                // 移到分隔线/空白处：不要立刻收，给鼠标一点时间穿过内边距
                // 进入二级菜单；进入后子菜单会 KillTimer。
                SetTimer(hwnd, kSubmenuCloseTimer, kSubmenuCloseDelayMs, nullptr);
            }
            return 0;
        }
        case WM_TIMER:
            if (wp == kSubmenuCloseTimer) {
                KillTimer(hwnd, kSubmenuCloseTimer);
                bool keep = false;
                POINT pt{};
                if (g_popup.child && IsWindow(g_popup.child) && GetCursorPos(&pt)) {
                    RECT childRect{};
                    GetWindowRect(g_popup.child, &childRect);
                    if (PtInRect(&childRect, pt)) keep = true;
                    if (!keep) {
                        POINT local = pt;
                        ScreenToClient(hwnd, &local);
                        keep = hitParentItem(g_popup.items, hwnd, local) == g_popup.openIndex;
                    }
                }
                if (!keep) {
                    destroySubmenu();
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
            break;
        case WM_LBUTTONDOWN: {
            // 按下即选中：菜单项不需要“按住拖动”
            const int index =
                hitParentItem(g_popup.items, hwnd, POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
            if (index < 0) {
                finish(0);
                return 0;
            }
            const Item& item = g_popup.items[static_cast<std::size_t>(index)];
            if (!item.children.empty()) {
                openSubmenu(index);
                return 0;
            }
            finish(item.id);
            return 0;
        }
        case WM_KEYDOWN: {
            if (wp == VK_ESCAPE) {
                // Esc 分两级：先收子菜单，再关整个菜单
                if (g_popup.child) {
                    g_popup.suppressed = g_popup.openIndex;
                    destroySubmenu();
                    InvalidateRect(hwnd, nullptr, FALSE);
                } else {
                    finish(0);
                }
                return 0;
            }
            if (wp == VK_RIGHT) {
                if (g_popup.hover >= 0 &&
                    !g_popup.items[static_cast<std::size_t>(g_popup.hover)].children.empty()) {
                    openSubmenu(g_popup.hover);
                    g_popup.suppressed = -1;
                    if (g_popup.child) {
                        moveChildHover(1);
                        InvalidateRect(g_popup.child, nullptr, FALSE);
                    }
                }
                return 0;
            }
            if (wp == VK_LEFT) {
                if (g_popup.child) {
                    g_popup.suppressed = g_popup.openIndex;
                    destroySubmenu();
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
            if (wp == VK_RETURN || wp == VK_SPACE) {
                if (g_popup.child && g_popup.childHover >= 0) {
                    finish(g_popup.childItems[static_cast<std::size_t>(g_popup.childHover)].id);
                    return 0;
                }
                if (g_popup.hover >= 0) {
                    const Item& item = g_popup.items[static_cast<std::size_t>(g_popup.hover)];
                    if (!item.children.empty()) {
                        openSubmenu(g_popup.hover);
                        if (g_popup.child) {
                            moveChildHover(1);
                            InvalidateRect(g_popup.child, nullptr, FALSE);
                        }
                    } else {
                        finish(item.id);
                    }
                }
                return 0;
            }
            if (wp == VK_DOWN || wp == VK_UP) {
                const int step = wp == VK_DOWN ? 1 : -1;
                if (g_popup.child) {
                    moveChildHover(step);
                    InvalidateRect(g_popup.child, nullptr, FALSE);
                } else {
                    moveHover(step);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    // 键盘走过带子菜单的项时跟着展开，和鼠标悬停保持一致
                    if (g_popup.hover >= 0 &&
                        !g_popup.items[static_cast<std::size_t>(g_popup.hover)].children.empty()) {
                        openSubmenu(g_popup.hover);
                    } else {
                        destroySubmenu();
                    }
                }
                return 0;
            }
            if (wp == VK_HOME || wp == VK_END) {
                if (g_popup.child) {
                    g_popup.childHover = wp == VK_HOME ? -1 : 0;
                    moveChildHover(wp == VK_HOME ? 1 : -1);
                    InvalidateRect(g_popup.child, nullptr, FALSE);
                    return 0;
                }
                g_popup.hover = wp == VK_HOME ? -1 : 0;
                moveHover(wp == VK_HOME ? 1 : -1);
                InvalidateRect(hwnd, nullptr, FALSE);
                if (g_popup.hover >= 0 &&
                    !g_popup.items[static_cast<std::size_t>(g_popup.hover)].children.empty()) {
                    openSubmenu(g_popup.hover);
                } else {
                    destroySubmenu();
                }
                return 0;
            }
            return 0;
        }
        case WM_MOUSEACTIVATE:
            return MA_ACTIVATE;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) finish(0);
            return 0;
        case WM_CLOSE:
            finish(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
}  // namespace

// 在 owner 的 screenPt（屏幕坐标）处弹出菜单，返回被点中的 id（0 表示取消）
int run(HWND owner, POINT screenPt, const std::vector<Item>& items) {
    static bool registered = false;
    if (!registered) {
        dlg::registerWindowClass(popupProc, kPopupClass, CS_DROPSHADOW);
        dlg::registerWindowClass(submenuProc, kSubmenuClass, CS_DROPSHADOW);
        registered = true;
    }
    if (items.empty()) return 0;

    g_popup = State();
    g_popup.items = items;

    // 记下打开菜单前谁有焦点（终端或文件列表）。弹窗自己会拿走焦点，
    // 关闭后必须还回去，否则键盘会落在主窗口上——从菜单里粘贴完按回车没反应。
    HWND focusBefore = GetFocus();

    HDC dc = GetDC(owner ? owner : nullptr);
    const int width = menuWidth(dc, items);
    ReleaseDC(owner, dc);
    const int height = contentHeight(items);

    const RECT work = workAreaAt(screenPt);
    int x = screenPt.x;
    int y = screenPt.y;
    if (x + width > work.right) x = work.right - width;
    if (y + height > work.bottom) y = screenPt.y - height;  // 放不下就向上展开
    x = std::max<int>(x, work.left);
    y = std::max<int>(y, work.top);

    HWND window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kPopupClass, L"", WS_POPUP, x,
                                  y, width, height, owner, nullptr, menuInstance(), nullptr);
    if (!window) return 0;
    g_popup.hwnd = window;
    dlg::applyRoundRegion(window, width, height);

    ShowWindow(window, SW_SHOW);
    SetForegroundWindow(window);
    SetFocus(window);

    // 自己跑一个小消息循环：菜单关闭前不返回，调用方的命令分发保持同步
    MSG msg;
    while (!g_popup.done && IsWindow(window) && GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    // 先把结果取出来再销毁窗口：销毁会触发 WM_ACTIVATE(WA_INACTIVE) 走一遍清场逻辑，
    // 提前取走才不会被这次清场覆盖成 0。
    const int result = g_popup.result;
    KillTimer(window, kSubmenuCloseTimer);
    destroySubmenu();
    if (IsWindow(window)) DestroyWindow(window);
    g_popup.hwnd = nullptr;
    if (owner && IsWindow(owner)) SetForegroundWindow(owner);
    // 焦点还给菜单打开前的那个控件；只有确认它仍属于 owner 时才还，
    // 免得把焦点送回一个已经关掉的标签
    if (focusBefore && IsWindow(focusBefore) &&
        (focusBefore == owner || (owner && IsChild(owner, focusBefore)))) {
        SetFocus(focusBefore);
    } else if (owner && IsWindow(owner)) {
        SetFocus(owner);
    }
    return result;
}

}  // namespace rshell::popup

#endif  // _WIN32

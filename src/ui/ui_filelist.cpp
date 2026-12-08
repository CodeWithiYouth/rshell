#include "ui_filelist.h"

#include <algorithm>
#include <string>
#include <vector>

#include "ui_dialog.h"     // 底部那颗「重试文件连接」
#include "ui_fileicons.h"  // 类型图标：和拖动浮层用的是同一套画法
#include "ui_gdi.h"
#include "ui_metrics.h"    // dp()
#include "ui_theme.h"
#include "util.h"          // toWide / formatBytes

namespace rshell::filelistui {
namespace {

constexpr int kItemHeight = 32;
constexpr int kPadding = 4;

int maxScrollIn(const View& view, int height) {
    const int count = view.entries ? static_cast<int>(view.entries->size()) : 0;
    const int content = padding() * 2 + count * itemHeight();
    return std::max(0, content - height);
}

// 画满客户区的内容：空列表 / 加载中 / 出错各有说法，条目本身从上往下按滚动位置摆
void drawList(HDC mem, const State& state, const RECT& rc) {
    const View& view = state.view;
    const int count = view.entries ? static_cast<int>(view.entries->size()) : 0;

    if (!state.accepting) {
        const int top = std::max(dp(10), std::min(dp(72), static_cast<int>(rc.bottom) / 5));
        const int center = rc.right / 2;
        icons::paintFileIcon(mem, RECT{center - dp(16), top, center + dp(16), top + dp(32)},
                             icons::FileKind::Folder);
        const std::wstring text = state.recoveryPending ? L"文件通道正在重试…"
                                   : state.failed ? L"文件通道连接失败"
                                   : (state.connecting || state.shellRunning) ? L"文件通道连接中…"
                                                                               : L"浏览远端文件";
        ui::drawText(mem, text, RECT{dp(12), top + dp(46), rc.right - dp(12), top + dp(70)},
                     state.failed ? ui::danger : ui::textDim, state.fonts.uiBold,
                     DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        if (!state.error.empty()) {
            const int bottom = state.failed && state.shellRunning && !state.recoveryPending
                                   ? std::max(top + dp(78), static_cast<int>(rc.bottom) - dp(52))
                                   : rc.bottom;
            ui::drawText(mem, toWide(state.error),
                         RECT{dp(12), top + dp(78), rc.right - dp(12), bottom},
                         ui::textFaint, state.fonts.tiny, DT_LEFT | DT_TOP | DT_WORDBREAK);
        } else if (!state.connecting && !state.shellRunning) {
            ui::drawText(mem, L"连接主机后，在这里浏览文件\n支持上传、下载与拖放传输",
                         RECT{dp(12), top + dp(78), rc.right - dp(12), rc.bottom}, ui::textFaint,
                         state.fonts.tiny, DT_CENTER | DT_TOP | DT_WORDBREAK);
        }
        // 通道断了但终端还活着：给一颗重试按钮，省得用户去菜单里找
        const RECT retry = retryButton(state, rc);
        if (retry.right > retry.left) {
            dlg::paintButton(mem, retry, L"重试文件连接", false, false, false, false, true);
        }
    } else if (!state.error.empty()) {
        ui::drawText(mem, L"无法读取目录", RECT{dp(12), dp(10), rc.right - dp(12), dp(30)},
                     ui::danger, state.fonts.ui, DT_LEFT | DT_TOP | DT_SINGLELINE);
        ui::drawText(mem, toWide(state.error), RECT{dp(12), dp(32), rc.right - dp(12), dp(96)},
                     ui::textDim, state.fonts.tiny, DT_LEFT | DT_TOP | DT_WORDBREAK);
    } else if (count == 0 && state.loading) {
        // 高延迟链路下列目录要等，先明确告诉用户在加载，而不是画成「空目录」
        const int top = std::max(dp(10), std::min(dp(72), static_cast<int>(rc.bottom) / 5));
        const int center = rc.right / 2;
        const int box = dp(22);
        // 三个点轮流亮（跟着主窗口 530ms 的定时器重绘，不需要额外定时器）
        const int phase = static_cast<int>((GetTickCount64() / 500) % 3);
        for (int i = 0; i < 3; ++i) {
            const bool on = i == phase;
            ui::fillCircle(mem, center - dp(14) + i * dp(14), top + box / 2, on ? dp(4) : dp(3),
                           on ? ui::accent : ui::mix(ui::accent, ui::bgPanel, 0.72));
        }
        ui::drawText(mem, L"正在加载目录",
                     RECT{dp(12), top + box + dp(10), rc.right - dp(12), top + box + dp(34)},
                     ui::textDim, state.fonts.uiBold, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        ui::drawText(mem, L"远端响应慢时会多等一会儿",
                     RECT{dp(12), top + box + dp(36), rc.right - dp(12), top + box + dp(58)},
                     ui::textFaint, state.fonts.tiny, DT_CENTER | DT_TOP | DT_WORDBREAK);
    } else if (count == 0) {
        ui::drawText(mem, L"空目录", RECT{dp(12), dp(10), rc.right - dp(12), dp(30)},
                     ui::textFaint, state.fonts.tiny, DT_LEFT | DT_TOP | DT_SINGLELINE);
    } else if (state.loading) {
        // 刷新（列表还在）：顶部挂一行细提示，不遮挡已有条目
        ui::drawText(mem, L"正在刷新…", RECT{dp(12), dp(8), rc.right - dp(12), dp(28)},
                     ui::accent, state.fonts.tiny, DT_RIGHT | DT_TOP | DT_SINGLELINE);
    }

    for (int i = 0; i < count; ++i) {
        const int top = padding() + i * itemHeight() - view.scroll;
        if (top + itemHeight() < 0 || top > rc.bottom) continue;
        const RECT item{dp(2), top, rc.right - dp(2), top + itemHeight()};
        const bool selected = i == view.selected;
        const bool hovered = i == view.hover;
        if (selected || hovered) {
            ui::fillRoundRect(mem, item, dp(5), selected ? ui::bgActive : ui::bgHover);
            if (selected) {
                ui::fillRoundRect(mem, RECT{item.left, top + dp(8), item.left + dp(3),
                                            top + itemHeight() - dp(8)},
                                  dp(2), ui::accent);
            }
        }

        const RemoteEntry& entry = (*view.entries)[static_cast<std::size_t>(i)];
        // 类型图标：文件夹 / 代码 / 可执行 / 图片 / 音视频 / 压缩包 / 文档…
        const int iconSide = dp(16);
        const RECT iconBox{dp(7), top + (itemHeight() - iconSide) / 2, dp(7) + iconSide,
                           top + (itemHeight() + iconSide) / 2};
        icons::paintFileIcon(mem, iconBox, icons::fileKindOf(entry));

        const std::wstring name = toWide(entry.name);
        const std::wstring sizeText =
            entry.isDir() ? std::wstring() : toWide(formatBytes(entry.size));
        const int sizeW =
            sizeText.empty() ? 0 : ui::textWidth(mem, sizeText, state.fonts.tiny) + dp(8);
        const RECT nameRc{iconBox.right + dp(8), top, rc.right - dp(8) - sizeW, top + itemHeight()};
        ui::drawText(mem, ui::ellipsize(mem, name, state.fonts.ui, nameRc.right - nameRc.left),
                     nameRc, entry.isDir() ? ui::text : ui::textDim, state.fonts.ui,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (!sizeText.empty()) {
            ui::drawText(mem, sizeText,
                         RECT{rc.right - dp(8) - sizeW, top, rc.right - dp(8), top + itemHeight()},
                         ui::textFaint, state.fonts.tiny, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        }
    }

    const int limit = maxScrollIn(view, rc.bottom);
    if (limit > 0) {
        const int trackH = std::max<int>(dp(20), rc.bottom - padding() * 2);
        const int thumbH = std::max(dp(24), trackH * trackH / (trackH + limit));
        const int thumbY = padding() + (trackH - thumbH) * view.scroll / limit;
        ui::fillRoundRect(mem, RECT{rc.right - dp(5), thumbY, rc.right - dp(2), thumbY + thumbH},
                          dp(2), ui::mix(ui::textFaint, ui::bgApp, 0.35));
    }
}

}  // namespace

int itemHeight() { return dp(kItemHeight); }
int padding() { return dp(kPadding); }

int maxScroll(const View& view, HWND hwnd) {
    if (!hwnd) return 0;
    RECT rc{};
    GetClientRect(hwnd, &rc);
    return maxScrollIn(view, rc.bottom);
}

int indexAt(const View& view, HWND hwnd, int x, int y) {
    if (!hwnd || !view.entries) return -1;
    RECT rc{};
    GetClientRect(hwnd, &rc);
    if (x < 0 || x >= rc.right || y < 0 || y >= rc.bottom) return -1;
    const int local = y + view.scroll - padding();
    if (local < 0) return -1;
    const int index = local / itemHeight();
    if (index < 0 || index >= static_cast<int>(view.entries->size())) return -1;
    return index;
}

int findByName(const std::vector<RemoteEntry>& entries, const std::string& name) {
    if (name.empty()) return -1;
    for (std::size_t i = 0; i < entries.size(); ++i)
        if (entries[i].name == name) return static_cast<int>(i);
    return -1;
}

int ensureVisible(const View& view, int index, HWND hwnd) {
    if (!hwnd || index < 0 || !view.entries ||
        index >= static_cast<int>(view.entries->size())) return view.scroll;
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const int top = padding() + index * itemHeight();
    const int bottom = top + itemHeight();
    int scroll = view.scroll;
    if (top - scroll < 0) scroll = top;
    if (bottom - scroll > rc.bottom) scroll = bottom - rc.bottom + padding();
    return std::clamp(scroll, 0, maxScrollIn(view, rc.bottom));
}

RECT retryButton(const State& state, const RECT& rc) {
    RECT empty{};
    if (!state.failed || !state.shellRunning || state.recoveryPending) return empty;
    if (rc.bottom < dp(70)) return empty;
    const int center = rc.right / 2;
    return RECT{std::max(dp(8), center - dp(52)), rc.bottom - dp(42),
                std::min(static_cast<int>(rc.right) - dp(8), center + dp(52)), rc.bottom - dp(10)};
}

RECT retryButton(const State& state, HWND hwnd) {
    RECT rc{};
    if (!hwnd) return rc;
    GetClientRect(hwnd, &rc);
    return retryButton(state, rc);
}

void paint(HWND hwnd, const State& state) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT rc{};
    GetClientRect(hwnd, &rc);
    if (rc.right > 0 && rc.bottom > 0) {
        const HDC mem = CreateCompatibleDC(dc);
        const HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
        const HGDIOBJ oldBmp = SelectObject(mem, bmp);
        ui::fillRect(mem, rc, ui::bgPanel);
        drawList(mem, state, rc);
        BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, oldBmp);
        DeleteObject(bmp);
        DeleteDC(mem);
    }
    EndPaint(hwnd, &ps);
}

}  // namespace rshell::filelistui
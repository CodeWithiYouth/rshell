#include "ui_session_tabs.h"

#include <algorithm>

#include "ui_gdi.h"      // fillRoundRect / fillCircle / drawText
#include "ui_metrics.h"  // dp()
#include "ui_theme.h"    // 颜色常量

namespace rshell::tabsui {

Layout layout(const State& state) {
    Layout result;
    const int pad = dp(14), gap = dp(4), button = dp(28);
    const int top = state.titleH + dp(3), bottom = top + dp(30);
    const int available = std::max(dp(120), state.width - pad * 2 - button - gap);
    result.capacity = std::max(1, available / dp(156));
    const bool overflow = state.count > result.capacity;
    const int arrows = overflow ? button * 2 + gap * 2 : 0;
    result.capacity = std::max(1, (available - arrows) / dp(156));
    const int count = std::min<int>(result.capacity, state.count);
    const int tabWidth = std::min(dp(200), (available - arrows) / std::max(1, count));
    for (int i = 0; i < count; ++i)
        result.items.push_back(RECT{pad + i * tabWidth, top, pad + (i + 1) * tabWidth - gap, bottom});
    if (overflow) {
        // 溢出时箭头夹在标签和添加按钮之间：标签 < previous < next < add
        const int right = state.width - pad;
        result.add = RECT{right - button, top, right, bottom};
        result.next = RECT{result.add.left - gap - button, top, result.add.left - gap, bottom};
        result.previous = RECT{result.next.left - gap - button, top, result.next.left - gap, bottom};
    } else {
        // 添加按钮紧跟最后一个标签，并夹紧在右边距内
        int x = pad;
        if (count > 0) x = static_cast<int>(result.items.back().right) + gap;
        x = std::min(x, state.width - pad - button);
        result.add = RECT{x, top, x + button, bottom};
    }
    return result;
}

RECT stripRect(int width, int titleH) {
    const int pad = dp(14);
    return RECT{pad, titleH, width - pad, titleH + dp(36)};
}

int hit(const Layout& layout, int firstVisible, POINT pt, bool* close) {
    for (std::size_t i = 0; i < layout.items.size(); ++i) {
        const RECT& rect = layout.items[i];
        if (!PtInRect(&rect, pt)) continue;
        if (close) *close = pt.x >= rect.right - dp(26);
        return firstVisible + static_cast<int>(i);
    }
    return -1;
}

int ensureVisible(int firstVisible, int active, int count, int capacity) {
    if (active < firstVisible) firstVisible = active;
    if (active >= firstVisible + capacity) firstVisible = active - capacity + 1;
    return std::clamp(firstVisible, 0, std::max(0, count - capacity));
}

int cycleIndex(int active, int direction, int count) {
    if (count <= 0) return 0;
    return (active + direction + count) % count;
}

NavHit navHit(POINT pt, const Layout& layout, int count, int firstVisible) {
    NavHit hit;
    hit.firstVisible = firstVisible;
    if (PtInRect(&layout.add, pt)) hit.kind = Nav::Add;
    else if (PtInRect(&layout.previous, pt)) {
        hit.kind = Nav::Previous;
        hit.firstVisible = std::max(0, firstVisible - 1);
    } else if (PtInRect(&layout.next, pt)) {
        hit.kind = Nav::Next;
        hit.firstVisible = std::min(std::max(0, count - layout.capacity), firstVisible + 1);
    }
    return hit;
}

void paint(HDC dc, const State& state) {
    if (!state.visible || state.visible->empty()) return;
    const Layout strip = layout(state);
    for (std::size_t i = 0; i < strip.items.size() && i < state.visible->size(); ++i) {
        const Tab& tab = (*state.visible)[i];
        const RECT& rect = strip.items[i];
        const bool hover = PtInRect(&rect, state.mouse) != FALSE;
        ui::fillRoundRect(dc, rect, dp(6),
                          tab.active ? ui::bgActive : (hover ? ui::bgHover : ui::bgPanel),
                          tab.active ? ui::accent : ui::borderSoft);
        const auto color = tab.connecting ? ui::warn :
            (tab.running ? ui::success : (tab.error ? ui::danger : ui::textFaint));
        ui::fillCircle(dc, rect.left + dp(11), (rect.top + rect.bottom) / 2, dp(3), color);
        RECT text{rect.left + dp(22), rect.top, rect.right - dp(28), rect.bottom};
        ui::drawText(dc, tab.label, text, tab.active ? ui::text : ui::textDim,
                     tab.active ? state.boldFont : state.font,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (tab.unread && !tab.active)
            ui::fillCircle(dc, rect.right - dp(30), rect.top + dp(7), dp(2), ui::accent);
        RECT close{rect.right - dp(23), rect.top + dp(4), rect.right - dp(3), rect.bottom - dp(4)};
        if (PtInRect(&close, state.mouse)) ui::fillRoundRect(dc, close, dp(4), ui::bgHover);
        ui::drawText(dc, L"×", close, ui::textDim, state.font,
                     DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    auto button = [&](const RECT& rect, const wchar_t* label, bool enabled) {
        if (IsRectEmpty(&rect)) return;
        ui::fillRoundRect(dc, rect, dp(5),
                          enabled && PtInRect(&rect, state.mouse) ? ui::bgHover : ui::bgPanel);
        ui::drawText(dc, label, rect, enabled ? ui::text : ui::textFaint, state.boldFont,
                     DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    };
    // 添加按钮用强调色背景，更醒目
    if (!IsRectEmpty(&strip.add)) {
        const bool hover = PtInRect(&strip.add, state.mouse);
        ui::fillRoundRect(dc, strip.add, dp(5), hover ? ui::accent : ui::bgActive);
        ui::drawText(dc, L"＋", strip.add, ui::text, state.boldFont,
                     DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    button(strip.previous, L"‹", state.firstVisible > 0);
    button(strip.next, L"›", state.firstVisible + strip.capacity < state.count);
}

}  // namespace rshell::tabsui

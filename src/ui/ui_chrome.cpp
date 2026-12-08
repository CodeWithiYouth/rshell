#include "ui_chrome.h"

#include <algorithm>
#include <vector>

#include "ui_gdi.h"        // fillRect / drawHLine / fillRoundRect / fillCircle / drawText / textWidth / ellipsize
#include "ui_gdiplus.h"    // fillPoints：AI 星芒用的圆角填充多边形
#include "ui_metrics.h"    // dp()
#include "ui_theme.h"      // 颜色与 mix
#include "ui_update.h"     // 版本胶囊：paintChip 与它的矩形
#include "util.h"          // toWide

namespace rshell::chromeui {

UiMotion g_motion;

namespace {

// 标题栏按钮的矢量图标：不依赖任何字体，缺字风险为零
void drawTitleGlyph(HDC dc, int kind, const RECT& rc, std::uint32_t color, bool maximized) {
    const int cx = (rc.left + rc.right) / 2;
    const int cy = (rc.top + rc.bottom) / 2;
    HPEN pen = CreatePen(PS_SOLID, std::max(1, dp(1)), toColorRef(color));
    HGDIOBJ oldPen = SelectObject(dc, pen);
    switch (kind) {
        case 0: {  // 汉堡：三条横线
            const int w = dp(7);
            for (int i = -1; i <= 1; ++i) {
                MoveToEx(dc, cx - w, cy + i * dp(4) + (i > 0 ? 1 : 0), nullptr);
                LineTo(dc, cx + w + 1, cy + i * dp(4) + (i > 0 ? 1 : 0));
            }
            break;
        }
        case 1:  // 最小化
            MoveToEx(dc, cx - dp(5), cy, nullptr);
            LineTo(dc, cx + dp(5) + 1, cy);
            break;
        case 2: {  // 最大化 / 还原
            HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
            if (maximized) {
                Rectangle(dc, cx - dp(6), cy - dp(4), cx + dp(3), cy + dp(4) + 1);
                Rectangle(dc, cx - dp(3), cy - dp(6), cx + dp(6), cy + dp(2) + 1);
            } else {
                Rectangle(dc, cx - dp(5), cy - dp(5), cx + dp(5) + 1, cy + dp(5) + 1);
            }
            SelectObject(dc, oldBrush);
            break;
        }
        default:  // 关闭
            MoveToEx(dc, cx - dp(5), cy - dp(5), nullptr);
            LineTo(dc, cx + dp(5) + 1, cy + dp(5) + 1);
            MoveToEx(dc, cx + dp(5), cy - dp(5), nullptr);
            LineTo(dc, cx - dp(5) + 1, cy + dp(5) + 1);
            break;
    }
    SelectObject(dc, oldPen);
    DeleteObject(pen);
}

// AI 助手的图标：四角星芒（内凹的腰 + 一颗小星）。纯矢量，不依赖任何字体。
// 只画形状不画文字，因为图标按钮在窄标题栏里根本没有放文字的位置。
void drawSparkle(HDC dc, int cx, int cy, int radius, std::uint32_t color) {
    if (radius <= 0) return;
    const float r = static_cast<float>(radius);
    const float waist = r * 0.30f;  // 腰离中心越近，星芒越尖
    const float axisX[4] = {0.0f, 1.0f, 0.0f, -1.0f};  // 上 右 下 左
    const float axisY[4] = {-1.0f, 0.0f, 1.0f, 0.0f};
    std::vector<Gdiplus::PointF> pts;
    pts.reserve(8);
    for (int i = 0; i < 4; ++i) {
        const int next = (i + 1) % 4;
        pts.emplace_back(static_cast<float>(cx) + axisX[i] * r,
                         static_cast<float>(cy) + axisY[i] * r);
        pts.emplace_back(static_cast<float>(cx) + (axisX[i] + axisX[next]) * waist,
                         static_cast<float>(cy) + (axisY[i] + axisY[next]) * waist);
    }
    ui::fillPoints(dc, pts, color);
}

// 刷新图标：一段圆弧 + 箭头，纯矢量，不依赖字体里有没有 ↗↻ 这类符号
void drawRefreshGlyph(HDC dc, const RECT& rc, std::uint32_t color) {
    const int cx = (rc.left + rc.right) / 2;
    const int cy = (rc.top + rc.bottom) / 2;
    const int r = std::max(4, dp(6));
    const int penW = std::max(1, dp(1));
    HPEN pen = CreatePen(PS_SOLID, penW, toColorRef(color));
    HGDIOBJ oldPen = SelectObject(dc, pen);
    HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    // 从正上方逆时针画到右侧，留出右上角的缺口给箭头
    Arc(dc, cx - r, cy - r, cx + r + 1, cy + r + 1, cx, cy - r, cx + r, cy);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(pen);
    // 箭头：贴在上方缺口处，指向右
    POINT arrow[3] = {{cx - dp(1), cy - r - dp(3)},
                      {cx - dp(1), cy - r + dp(3)},
                      {cx + dp(4), cy - r}};
    HBRUSH brush = CreateSolidBrush(toColorRef(color));
    HGDIOBJ old = SelectObject(dc, brush);
    HGDIOBJ oldP = SelectObject(dc, GetStockObject(NULL_PEN));
    Polygon(dc, arrow, 3);
    SelectObject(dc, oldP);
    SelectObject(dc, old);
    DeleteObject(brush);
}

// 折叠/展开的箭头：往左指「收起来」，往右指「打开」
void drawChevronGlyph(HDC dc, const RECT& rc, std::uint32_t color, bool pointRight) {
    const int cx = (rc.left + rc.right) / 2;
    const int cy = (rc.top + rc.bottom) / 2;
    const int dx = dp(3);
    const int dy = dp(4);
    const int dir = pointRight ? 1 : -1;
    HPEN pen = CreatePen(PS_SOLID, std::max(1, dp(1) + (dp(1) == 0 ? 1 : 0)), toColorRef(color));
    HGDIOBJ oldPen = SelectObject(dc, pen);
    MoveToEx(dc, cx - dx * dir, cy - dy, nullptr);
    LineTo(dc, cx + dx * dir,         cy);
    LineTo(dc, cx - dx * dir, cy + dy);
    SelectObject(dc, oldPen);
    DeleteObject(pen);
}

// 电源图标：断线用（圆圈缺口 + 顶部竖线）
void drawPowerGlyph(HDC dc, const RECT& rc, std::uint32_t color) {
    const int cx = (rc.left + rc.right) / 2;
    const int cy = (rc.top + rc.bottom) / 2;
    const int r = std::max(4, dp(5));
    HPEN pen = CreatePen(PS_SOLID, std::max(1, dp(1)), toColorRef(color));
    HGDIOBJ oldPen = SelectObject(dc, pen);
    HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    // 从左上 45° 顺时针绕过底部到右上，顶部留口
    Arc(dc, cx - r, cy - r + dp(1), cx + r + 1, cy + r + 1, cx - r, cy, cx + r, cy);
    MoveToEx(dc, cx, cy - r - dp(2), nullptr);
    LineTo(dc, cx, cy - dp(1));
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(pen);
}

// 未连接时的「会话列表」图标：三条横线
void drawListGlyph(HDC dc, const RECT& rc, std::uint32_t color) {
    const int cx = (rc.left + rc.right) / 2;
    const int cy = (rc.top + rc.bottom) / 2;
    const int half = std::max(4, dp(5));
    HPEN pen = CreatePen(PS_SOLID, std::max(1, dp(1)), toColorRef(color));
    HGDIOBJ oldPen = SelectObject(dc, pen);
    for (int i = -1; i <= 1; ++i) {
        MoveToEx(dc, cx - half, cy + i * dp(4), nullptr);
        LineTo(dc, cx + half, cy + i * dp(4));
    }
    SelectObject(dc, oldPen);
    DeleteObject(pen);
}

ButtonMotion* buttonMotion(int id) {
    for (std::size_t i = 0; i < g_motion.count; ++i)
        if (g_motion.buttons[i].id == id) return &g_motion.buttons[i];
    return nullptr;
}

}  // namespace

bool motionAllowed(HWND hwnd) {
    return g_motion.enabled && IsWindowVisible(hwnd) && !IsIconic(hwnd);
}

void readMotionPreference() {
    BOOL enabled = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0);
    wchar_t disabled[2]{};
    g_motion.enabled = enabled && !GetEnvironmentVariableW(
        L"RSHELL_DISABLE_ANIMATIONS", disabled, 2);
}

bool motionActive(ULONGLONG now) {
    if (g_motion.connectionFade.active(now) || g_motion.feedback.active(now)) return true;
    for (std::size_t i = 0; i < g_motion.count; ++i) {
        const auto& b = g_motion.buttons[i];
        if (b.hover.active(now) || b.press.active(now)) return true;
    }
    return false;
}

void finishMotion(HWND hwnd) {
    for (auto& b : g_motion.buttons) { b.hover.finish(); b.press.finish(); }
    g_motion.connectionFade.finish();
    g_motion.feedback.finish();
    if (g_motion.timerArmed) KillTimer(hwnd, kMotionTimer);
    g_motion.timerArmed = false;
}

std::uint32_t connectionColor(ULONGLONG now) {
    return ui::mix(g_motion.connectionFrom, g_motion.connectionTo,
                   g_motion.connectionFade.value(now));
}

float connectionGlow(ULONGLONG now) { return 1.0f - g_motion.feedback.value(now); }

RECT motionPaintBounds(RECT bounds) {
    // GDI+ centers the outline on the path; its antialiasing reaches beyond
    // the hit rectangle. Repaint those edge pixels on every color transition.
    InflateRect(&bounds, dp(2), dp(2));
    return bounds;
}

void syncMotion(ULONGLONG now, bool animate, const MotionFrame& frame) {
    auto target = [&](int id, const RECT& bounds, bool hover, bool press) {
        auto* b = buttonMotion(id);
        if (!b) {
            if (g_motion.count == g_motion.buttons.size()) return;
            b = &g_motion.buttons[g_motion.count++];
            b->id = id;
        }
        b->bounds = motionPaintBounds(bounds);
        b->hover.to(hover ? 1.0f : 0.0f, now, animate ? 120 : 0);
        b->press.to(press ? 1.0f : 0.0f, now, animate ? 70 : 0);
        b->repaint = b->repaint || b->hover.active(now) || b->press.active(now);
    };
    for (std::size_t i = 0; i < frame.buttonCount; ++i) {
        const auto& b = frame.buttons[i];
        target(b.id, b.rc, b.hover, b.press);
    }
    RECT rc{};
    GetClientRect(frame.hwnd, &rc);
    // 标题栏几何与 paintTitleBar 画的是同一份（titleLayout 单一来源）
    const TitleLayout layout = titleLayout(rc.right, frame.titleH);
    for (int i = 0; i < 4; ++i) {
        target(kTitleMotionBase - i, layout.buttons[i], frame.hoverTitleBtn == i,
               frame.hoverTitleBtn == i && frame.pressTitleBtn == i);
    }
    target(kAiMotionId, layout.ai, frame.hoverTitleAi, frame.hoverTitleAi && frame.pressTitleAi);

    const int key = frame.connecting ? 1 : frame.shellRunning ?
        (frame.fsFailed ? 3 : frame.fsRecoveryPending ? 4 : frame.fsReady ? 2 : 5) :
        (frame.statusError ? 6 : 0);
    const std::uint32_t color = frame.connecting || key == 3 || key == 4 ? ui::warn :
        frame.shellRunning ? ui::success : frame.statusError ? ui::danger : ui::textFaint;
    const bool changedTab = g_motion.tabId != frame.tabId;
    if (changedTab || g_motion.connectionKey != key) {
        const bool transition = animate && !changedTab && g_motion.connectionKey >= 0;
        g_motion.connectionFrom = connectionColor(now);
        g_motion.connectionTo = color;
        g_motion.connectionFade.snap(transition ? 0.0f : 1.0f);
        g_motion.connectionFade.to(1.0f, now, transition ? 220 : 0);
        g_motion.feedback.snap(transition ? 0.0f : 1.0f);
        g_motion.feedback.to(1.0f, now, transition ? 600 : 0);
        g_motion.connectionKey = key;
        g_motion.tabId = frame.tabId;
        g_motion.connectionRepaint = transition;
    }
    if (!animate) finishMotion(frame.hwnd);
    else if (!g_motion.timerArmed && motionActive(now)) {
        g_motion.timerArmed = SetTimer(frame.hwnd, kMotionTimer, 16, nullptr) != 0;
        if (!g_motion.timerArmed) finishMotion(frame.hwnd);
    }
}

void updateMotion(ULONGLONG now, const MotionFrame& frame) {
    syncMotion(now, true, frame);
    for (std::size_t i = 0; i < g_motion.count; ++i) {
        auto& b = g_motion.buttons[i];
        if (b.repaint) InvalidateRect(frame.hwnd, &b.bounds, FALSE);
        b.repaint = b.hover.active(now) || b.press.active(now);
    }
    if (g_motion.connectionRepaint) {
        RECT rc{};
        GetClientRect(frame.hwnd, &rc);
        const RECT title{0, 0, rc.right, frame.titleH};
        const RECT status{0, rc.bottom - frame.statusH, rc.right, rc.bottom};
        InvalidateRect(frame.hwnd, &title, FALSE);
        InvalidateRect(frame.hwnd, &status, FALSE);
        g_motion.connectionRepaint = g_motion.connectionFade.active(now) ||
                                      g_motion.feedback.active(now);
    }
    if (!motionActive(now)) finishMotion(frame.hwnd);
}

float motionAmount(int id, bool press, ULONGLONG now) {
    const auto* b = buttonMotion(id);
    return b ? (press ? b->press.value(now) : b->hover.value(now)) : 0.0f;
}

TitleLayout titleLayout(int clientWidth, int titleH) {
    TitleLayout layout;
    const int btnW = dp(46);
    for (int i = 0; i < 4; ++i) {
        layout.buttons[i] = RECT{clientWidth - btnW * (4 - i), 0,
                                 clientWidth - btnW * (3 - i), titleH};
    }
    layout.ai = RECT{layout.buttons[0].left - dp(4) - btnW, 0,
                     layout.buttons[0].left - dp(4), titleH};
    return layout;
}

int resizeHit(POINT client, const RECT& clientRect, int border, bool zoomed) {
    if (zoomed) return 0;
    const bool left = client.x < border;
    const bool right = client.x >= clientRect.right - border;
    const bool top = client.y < border;
    const bool bottom = client.y >= clientRect.bottom - border;
    if (top && left) return HTTOPLEFT;
    if (top && right) return HTTOPRIGHT;
    if (bottom && left) return HTBOTTOMLEFT;
    if (bottom && right) return HTBOTTOMRIGHT;
    if (left) return HTLEFT;
    if (right) return HTRIGHT;
    if (top) return HTTOP;
    if (bottom) return HTBOTTOM;
    return 0;
}

std::wstring windowTitle(const std::string& session, const std::string& termTitle) {
    if (session.empty()) return L"rshell";
    std::wstring title = L"rshell - " + toWide(session);
    if (!termTitle.empty()) title += L" - " + toWide(termTitle);
    return title;
}

// 标题栏：logo + 应用名 + 当前会话 + 连接状态药丸 + 菜单/最小化/最大化/关闭
TitleLayout paintTitleBar(HDC dc, const RECT& client, const TitleState& state) {
    const int h = state.titleH;
    if (h <= 0) return {};
    const TitleLayout layout = titleLayout(client.right, h);
    ui::fillRect(dc, RECT{0, 0, client.right, h}, ui::bgPanel);
    ui::drawHLine(dc, 0, client.right, h - 1, ui::border);

    // 右侧窗口按钮（关闭 hover 变红，是 Windows 用户的肌肉记忆）
    const ULONGLONG now = GetTickCount64();
    for (int i = 0; i < 4; ++i) {
        const float hover = motionAmount(kTitleMotionBase - i, false, now);
        const float press = motionAmount(kTitleMotionBase - i, true, now);
        const std::uint32_t hoverBg = (i == 3) ? ui::danger : ui::bgHover;
        const auto bg = ui::mix(ui::bgPanel, hoverBg, hover);
        ui::fillRect(dc, layout.buttons[i], ui::mix(bg, 0x000000, press * 0.18));
        std::uint32_t glyph = ui::mix(ui::textDim, i == 3 ? 0xFFFFFF : ui::text, hover);
        drawTitleGlyph(dc, i, layout.buttons[i], glyph, state.maximized);
    }

    // AI 助手开关：紧挨菜单按钮左侧。图标按钮比文字按钮更省位置，
    // 打开面板时整块高亮，这样不用看右侧面板也知道当前状态。
    {
        const RECT chip{layout.ai.left + dp(7), dp(9), layout.ai.right - dp(7), h - dp(9)};
        const float hover = motionAmount(kAiMotionId, false, now);
        const float press = motionAmount(kAiMotionId, true, now);
        std::uint32_t chipBg = ui::bgCard;
        std::uint32_t chipBorder = ui::borderSoft;
        std::uint32_t glyph = ui::accent;
        if (state.aiOpen) {
            chipBg = ui::mix(ui::action, ui::bgPanel, 0.5);
            chipBorder = ui::mix(ui::accent, ui::bgPanel, 0.4);
            glyph = 0xFFFFFF;
        }
        chipBg = ui::mix(chipBg, state.aiOpen ? ui::mix(ui::action, ui::bgPanel, 0.22) : ui::bgHover, hover);
        chipBorder = ui::mix(chipBorder, ui::mix(ui::accent, ui::bgPanel, 0.45), hover);
        if (!state.aiOpen) glyph = ui::mix(glyph, 0xFFFFFF, hover * 0.3);
        chipBg = ui::mix(chipBg, 0x000000, press * 0.18);
        ui::fillRoundRect(dc, chip, dp(8), chipBg, chipBorder);
        const int cx = (chip.left + chip.right) / 2;
        const int cy = (chip.top + chip.bottom) / 2;
        drawSparkle(dc, cx - dp(1), cy + dp(1), dp(7), glyph);
        drawSparkle(dc, cx + dp(6), cy - dp(6), dp(3), glyph);
    }

    // logo
    const int box = dp(22);
    RECT logo{dp(14), (h - box) / 2, dp(14) + box, (h - box) / 2 + box};
    ui::fillRoundRect(dc, logo, dp(6), ui::mix(ui::accent, ui::bgPanel, 0.85),
                      ui::mix(ui::accent, ui::bgPanel, 0.55));
    ui::drawText(dc, L">_", logo, ui::accent, state.fonts.uiBold, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    // 应用名
    int x = logo.right + dp(10);
    const int appW = ui::textWidth(dc, L"rshell", state.fonts.title);
    RECT appRc{x, 0, x + appW + dp(2), h};
    ui::drawText(dc, L"rshell", appRc, ui::text, state.fonts.title);
    x = appRc.right + dp(10);

    // 连接状态药丸（宽度随文字变化）。颜色一律取动画状态机的采样值：
    // 刚变过色的过渡期内它是插值，平时就是当前状态色。
    const wchar_t* pillLabel = L"未连接";
    if (state.connecting) pillLabel = L"连接中";
    else if (state.shellRunning) pillLabel = L"已连接";
    const std::uint32_t pillColor = connectionColor(now);
    const int pillW = ui::textWidth(dc, pillLabel, state.fonts.tiny) + dp(28);
    const int pillRight = layout.ai.left - dp(8);
    const int pillLeft = pillRight - pillW;

    // 版本提示：贴在连接状态药丸左边，点一下打开发布页。
    // 画法和配色都在 ui_update.cpp：这里只告诉它画在多高、药丸左边在哪儿。
    updateui::paintChip(dc, h, pillLeft, *state.update);

    // 当前会话名（放不下就省略号；有新版本提示时给它让位）
    const int nameLimit =
        IsRectEmpty(&state.update->chip) ? pillLeft : state.update->chip.left;

    const int subMaxW = nameLimit - x - dp(12);
    if (subMaxW > dp(36)) {
        ui::fillCircle(dc, x + dp(1), h / 2, dp(2), ui::textFaint);
        x += dp(8);
        const std::wstring subtitle =
            state.session.empty() ? L"SSH 工作空间" : toWide(state.session);
        RECT subRc{x, 0, x + subMaxW, h};
        ui::drawText(dc, ui::ellipsize(dc, subtitle, state.fonts.ui, subMaxW), subRc, ui::textDim, state.fonts.ui);
    }

    const int pillH = dp(20);
    RECT pill{pillLeft, (h - pillH) / 2, pillRight, (h - pillH) / 2 + pillH};
    ui::fillRoundRect(dc, pill, pillH / 2, ui::mix(pillColor, ui::bgPanel, 0.86),
                      ui::mix(pillColor, ui::bgPanel, 0.6));
    const float feedback = connectionGlow(now);
    if (feedback > 0.0f)
        ui::fillCircle(dc, pill.left + dp(9), (pill.top + pill.bottom) / 2,
                       dp(7), ui::mix(ui::mix(pillColor, ui::bgPanel, 0.86), pillColor, feedback * 0.35));
    ui::fillCircle(dc, pill.left + dp(9), (pill.top + pill.bottom) / 2, dp(3), pillColor);
    RECT pillText{pill.left + dp(16), pill.top, pill.right - dp(4), pill.bottom};
    ui::drawText(dc, pillLabel, pillText, pillColor, state.fonts.tiny,
                 DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    return layout;
}

// 侧栏按钮：主按钮实心主色；连接后主按钮变「断开」（危险色描边）。
// 每颗按钮画什么（文字还是图标）由宿主按命令号解析好交进来，这里只管画。
void paintButtons(HDC dc, const ButtonsState& state) {
    const ULONGLONG now = GetTickCount64();
    for (std::size_t i = 0; i < state.count; ++i) {
        const Button& b = state.buttons[i];
        const RECT painted = motionPaintBounds(b.rc);
        if (!RectVisible(dc, &painted)) continue;
        const float hover = b.enabled ? motionAmount(b.id, false, now) : 0.0f;
        const float press = b.enabled ? motionAmount(b.id, true, now) : 0.0f;
        std::uint32_t bg = ui::bgCard;
        std::uint32_t fg = ui::textDim;
        std::uint32_t border = ui::borderSoft;

        const bool primarySolid = b.primary && !state.connected;
        if (primarySolid) {
            if (!b.enabled) {
                bg = ui::mix(ui::action, ui::bgApp, 0.62);
                fg = ui::mix(0xFFFFFF, ui::bgApp, 0.35);
            } else {
                bg = ui::mix(ui::mix(ui::action, ui::actionHover, hover), ui::actionPressed, press);
                fg = 0xFFFFFF;
            }
        } else if (b.primary) {
            bg = ui::mix(ui::mix(ui::bgCard, ui::bgHover, hover),
                         ui::mix(ui::bgCard, 0x000000, 0.15), press);
            fg = ui::mix(ui::danger, ui::text, 0.45);
            border = ui::mix(ui::danger, ui::bgApp, 0.45);
        } else {
            if (!b.enabled) {
                bg = ui::mix(ui::bgCard, ui::bgApp, 0.5);
                fg = ui::mix(ui::textFaint, ui::bgApp, 0.35);
            } else {
                bg = ui::mix(ui::mix(ui::bgCard, ui::bgHover, hover),
                             ui::mix(ui::bgHover, 0x000000, 0.12), press);
                fg = ui::mix(ui::textDim, ui::text, hover);
            }
        }

        ui::fillRoundRect(dc, b.rc, dp(6), bg, border);

        switch (b.glyph) {
            case Glyph::Refresh:
                drawRefreshGlyph(dc, b.rc, fg);
                break;
            case Glyph::Chevron:
                drawChevronGlyph(dc, b.rc, fg, b.chevronRight);
                break;
            case Glyph::Power:
                drawPowerGlyph(dc, b.rc, fg);
                break;
            case Glyph::List:
                drawListGlyph(dc, b.rc, fg);
                break;
            case Glyph::TextPlain:
                ui::drawText(dc, b.label, b.rc, fg, state.ui, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                break;
            case Glyph::TextBold:
            default:
                ui::drawText(dc, b.label, b.rc, fg, state.uiBold, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                break;
        }
    }
}

}  // namespace rshell::chromeui
// ui_terminal_paint.cpp - 终端网格的绘制（对外语义见 ui_terminal_paint.h）
#include "ui_terminal_paint.h"

#ifdef _WIN32

#include <algorithm>
#include <cmath>
#include <utility>

#include "ui_gdi.h"
#include "ui_metrics.h"
#include "ui_theme.h"

namespace rshell::termpaint {

namespace {

// 字体与字体挑选归界面那边（字体在 createFonts() 里建，字形缓存在那儿）
Host g_host;

// fontFor 给出 nullptr 时退回终端自己的字体
HFONT fontFor(HDC dc, char32_t ch, bool bold) {
    const HFONT chosen = g_host.fontFor ? g_host.fontFor(dc, ch, bold) : nullptr;
    if (chosen) return chosen;
    return bold ? g_host.monoBold : g_host.mono;
}

// 搜索命中的配色：当前那条用强调色，其余用暗一点的琥珀；文字色跟着反着来保证可读
constexpr std::uint32_t kHitCurrent = ui::warn;
constexpr std::uint32_t kHitOther = 0x514326;
constexpr std::uint32_t kHitTextOnCurrent = 0x10141D;

// 计算相对亮度（WCAG 公式）
double relativeLuminance(std::uint32_t color) {
    const double r = ((color >> 16) & 0xFF) / 255.0;
    const double g = ((color >> 8) & 0xFF) / 255.0;
    const double b = (color & 0xFF) / 255.0;
    const double rLin = r <= 0.03928 ? r / 12.92 : std::pow((r + 0.055) / 1.055, 2.4);
    const double gLin = g <= 0.03928 ? g / 12.92 : std::pow((g + 0.055) / 1.055, 2.4);
    const double bLin = b <= 0.03928 ? b / 12.92 : std::pow((b + 0.055) / 1.055, 2.4);
    return 0.2126 * rLin + 0.7152 * gLin + 0.0722 * bLin;
}

// 计算对比度比值（WCAG）
double contrastRatio(std::uint32_t fg, std::uint32_t bg) {
    const double l1 = relativeLuminance(fg);
    const double l2 = relativeLuminance(bg);
    const double lighter = std::max(l1, l2);
    const double darker = std::min(l1, l2);
    return (lighter + 0.05) / (darker + 0.05);
}

// 迭代降低亮度直到达到对比度（xterm.js 算法）
std::uint32_t reduceLuminance(std::uint32_t fg, std::uint32_t bg, double targetRatio) {
    int r = (fg >> 16) & 0xFF;
    int g = (fg >> 8) & 0xFF;
    int b = fg & 0xFF;
    double cr = contrastRatio((r << 16) | (g << 8) | b, bg);
    while (cr < targetRatio && (r > 0 || g > 0 || b > 0)) {
        r -= std::max(0, static_cast<int>(std::ceil(r * 0.1)));
        g -= std::max(0, static_cast<int>(std::ceil(g * 0.1)));
        b -= std::max(0, static_cast<int>(std::ceil(b * 0.1)));
        cr = contrastRatio((r << 16) | (g << 8) | b, bg);
    }
    return (r << 16) | (g << 8) | b;
}

// 迭代提高亮度直到达到对比度（xterm.js 算法）
std::uint32_t increaseLuminance(std::uint32_t fg, std::uint32_t bg, double targetRatio) {
    int r = (fg >> 16) & 0xFF;
    int g = (fg >> 8) & 0xFF;
    int b = fg & 0xFF;
    double cr = contrastRatio((r << 16) | (g << 8) | b, bg);
    while (cr < targetRatio && (r < 255 || g < 255 || b < 255)) {
        r = std::min(255, r + static_cast<int>(std::ceil((255 - r) * 0.1)));
        g = std::min(255, g + static_cast<int>(std::ceil((255 - g) * 0.1)));
        b = std::min(255, b + static_cast<int>(std::ceil((255 - b) * 0.1)));
        cr = contrastRatio((r << 16) | (g << 8) | b, bg);
    }
    return (r << 16) | (g << 8) | b;
}

// 智能对比度：xterm.js 算法，迭代调整亮度直到达到目标对比度
std::uint32_t adjustForContrast(std::uint32_t fg, std::uint32_t bg) {
    constexpr double kTargetRatio = 4.5;  // WCAG AA 标准
    const double ratio = contrastRatio(fg, bg);
    if (ratio >= kTargetRatio) return fg;  // 已满足，保持原色
    
    const double bgLum = relativeLuminance(bg);
    const double fgLum = relativeLuminance(fg);
    
    if (fgLum < bgLum) {
        // fg 比 bg 暗：先尝试减暗，不行再增亮
        const std::uint32_t resultA = reduceLuminance(fg, bg, kTargetRatio);
        const double ratioA = contrastRatio(resultA, bg);
        if (ratioA < kTargetRatio) {
            const std::uint32_t resultB = increaseLuminance(fg, bg, kTargetRatio);
            const double ratioB = contrastRatio(resultB, bg);
            return ratioA > ratioB ? resultA : resultB;
        }
        return resultA;
    } else {
        // fg 比 bg 亮：先尝试增亮，不行再减暗
        const std::uint32_t resultA = increaseLuminance(fg, bg, kTargetRatio);
        const double ratioA = contrastRatio(resultA, bg);
        if (ratioA < kTargetRatio) {
            const std::uint32_t resultB = reduceLuminance(fg, bg, kTargetRatio);
            const double ratioB = contrastRatio(resultB, bg);
            return ratioA > ratioB ? resultA : resultB;
        }
        return resultA;
    }
}

void appendUtf16(std::wstring& out, char32_t ch) {
    if (ch < 0x10000) {
        out.push_back(static_cast<wchar_t>(ch));
    } else {
        char32_t v = ch - 0x10000;
        out.push_back(static_cast<wchar_t>(0xD800 + (v >> 10)));
        out.push_back(static_cast<wchar_t>(0xDC00 + (v & 0x3FF)));
    }
}

// 组字串里的一个字符：码点、在 UTF-16 串里的下标（GCS_CURSORPOS 的单位）、列宽
struct Glyph {
    char32_t ch = U' ';
    std::size_t unit = 0;
    int width = 1;
};

std::vector<Glyph> decodeComposition(const std::wstring& text) {
    std::vector<Glyph> glyphs;
    for (std::size_t i = 0; i < text.size();) {
        char32_t ch = text[i];
        std::size_t next = i + 1;
        if (ch >= 0xD800 && ch <= 0xDBFF && i + 1 < text.size()) {
            const char32_t low = text[i + 1];
            if (low >= 0xDC00 && low <= 0xDFFF) {
                ch = 0x10000 + ((ch - 0xD800) << 10) + (low - 0xDC00);
                next = i + 2;
            }
        }
        Glyph g;
        g.ch = ch;
        g.unit = i;
        // 组字串里的拼音/汉字按终端列宽算，宽字符占两列
        g.width = std::max(1, Terminal::charWidth(ch));
        glyphs.push_back(g);
        i = next;
    }
    return glyphs;
}

// 输入法组字串（正在敲的拼音）由终端自己画在光标格上，带下划线表示「尚未提交」；
// 光标用终端自己的方块光标，跟着 IME 报告的组字位置一起闪。
// 这样光标不会被输入法的组字窗口盖住，字高行高也与网格完全对齐。
void drawComposition(HDC mem, const Frame& frame, int padX, int padY, int cw, int ch) {
    Terminal& term = *frame.term;
    const int cols = term.cols();
    const int x0 = padX + term.cursorCol() * cw;
    const int y0 = padY + term.cursorRow() * ch;

    const std::vector<Glyph> glyphs = decodeComposition(*frame.composition.text);
    std::vector<int> glyphCol;  // 每个字符相对组字串起点的列
    glyphCol.reserve(glyphs.size());
    int total = 0;
    for (const Glyph& g : glyphs) {
        glyphCol.push_back(total);
        total += g.width;
    }

    // 组字光标停在哪个字符前面（GCS_CURSORPOS 是 UTF-16 下标）
    int caretCol = total;
    for (std::size_t i = 0; i < glyphs.size(); ++i) {
        if (static_cast<int>(glyphs[i].unit) >= frame.composition.caretUnit) {
            caretCol = glyphCol[i];
            break;
        }
    }

    SetBkMode(mem, TRANSPARENT);
    SetTextAlign(mem, TA_LEFT | TA_BASELINE);
    for (std::size_t i = 0; i < glyphs.size(); ++i) {
        const Glyph& g = glyphs[i];
        const int col = glyphCol[i];
        if (col >= cols) break;
        const int x = x0 + col * cw;
        const int w = std::min(g.width, cols - col) * cw;
        ui::fillRect(mem, RECT{x, y0, x + w, y0 + ch}, term.theme().bg);

        std::wstring one;
        appendUtf16(one, g.ch);
        std::vector<INT> dx(one.size(), static_cast<INT>(w));
        HGDIOBJ oldFont = SelectObject(mem, fontFor(mem, g.ch, false));
        SetTextColor(mem, toColorRef(term.theme().fg));
        ExtTextOutW(mem, x, y0 + frame.layout.ascent, 0, nullptr, one.c_str(),
                    static_cast<UINT>(one.size()), dx.data());
        // 下划线：和真实终端一致，表示这段还没提交
        HPEN pen = CreatePen(PS_SOLID, 1, toColorRef(term.theme().fg));
        HGDIOBJ oldPen = SelectObject(mem, pen);
        MoveToEx(mem, x, y0 + ch - 2, nullptr);
        LineTo(mem, x + w, y0 + ch - 2);
        SelectObject(mem, oldPen);
        DeleteObject(pen);
        SelectObject(mem, oldFont);
    }

    // 闪烁熄灭的那半个周期不画方块，光标看起来才是在闪
    if (!frame.cursorOn) return;
    const int caret = std::clamp(caretCol, 0, std::max(0, cols - 1));
    const int cx = x0 + caret * cw;
    ui::fillRect(mem, RECT{cx, y0, cx + cw, y0 + ch}, term.theme().cursor);
    // 方块里的字符用底色再描一遍，否则光标格是空的
    for (std::size_t i = 0; i < glyphs.size(); ++i) {
        const Glyph& g = glyphs[i];
        const int col = glyphCol[i];
        if (caret < col || caret >= col + g.width) continue;
        std::wstring one;
        appendUtf16(one, g.ch);
        std::vector<INT> dx(one.size(), static_cast<INT>(g.width * cw));
        HGDIOBJ oldFont = SelectObject(mem, fontFor(mem, g.ch, false));
        SetTextColor(mem, toColorRef(term.theme().bg));
        ExtTextOutW(mem, x0 + col * cw, y0 + frame.layout.ascent, 0, nullptr, one.c_str(),
                    static_cast<UINT>(one.size()), dx.data());
        SelectObject(mem, oldFont);
        break;
    }
}

}  // namespace

bool Selection::covers(std::size_t line, int col) const {
    if (!active) return false;
    if (line < fromLine || line > toLine) return false;
    if (fromLine == toLine) return col >= fromCol && col < toCol;
    if (line == fromLine) return col >= fromCol;  // 首行：从这列起都算选中
    if (line == toLine) return col < toCol;       // 末行：到这列之前算选中
    return true;
}

void configure(const Host& host) { g_host = host; }

int compositionCells(const std::wstring& text) {
    int cells = 0;
    for (const Glyph& g : decodeComposition(text)) cells += g.width;
    return cells;
}

// 把终端网格绘制到指定 DC（WM_PAINT 与离屏渲染工具 --render 共用同一份逻辑）
void drawGrid(HDC dc, const Frame& frame, int width, int height, bool focused, bool chrome,
              const RECT* dirty) {
    Terminal& term = *frame.term;
    const Layout& layout = frame.layout;
    const int cols = term.cols();
    const int cw = layout.cellW;
    const int ch = layout.cellH;
    // chrome=true：窗口内绘制，终端是一张圆角卡片，四周留白、右侧留滚动条；
    // chrome=false：--render 离屏出图，保持 1:1 纯网格，便于回归比对。
    const int padX = chrome ? layout.padX : 0;
    const int padY = chrome ? layout.padY : 0;
    const int sbW = chrome ? layout.scrollbarW : 0;
    const int rows = std::max(1, (height - padY * 2) / (ch > 0 ? ch : 1));

    if (chrome) {
        ui::fillRect(dc, RECT{0, 0, width, height}, ui::bgApp);
        ui::fillRoundRect(dc, RECT{0, 0, width - 1, height - 1}, dp(10), term.theme().bg,
                          ui::border);
    } else {
        ui::fillRect(dc, RECT{0, 0, width, height}, term.theme().bg);
    }

    const std::size_t history = term.scrollbackCount();
    const int offset = std::min<int>(term.scrollOffset(), static_cast<int>(history));
    const std::size_t firstLine = history - static_cast<std::size_t>(offset);
    // 搜索命中先摊成一张行×列的色表：内层循环每格都要问一次，别每次都去查列表
    std::vector<std::uint32_t> searchColors;
    if (chrome && frame.search.matches && !frame.search.matches->empty()) {
        searchColors.resize(static_cast<std::size_t>(rows * cols));
        auto it = std::lower_bound(frame.search.matches->begin(), frame.search.matches->end(),
                                   firstLine,
                                   [](const TerminalMatch& m, std::size_t line) {
                                       return m.line < line;
                                   });
        for (; it != frame.search.matches->end() && it->line < firstLine + rows; ++it) {
            const bool current = it - frame.search.matches->begin() == frame.search.index;
            const std::uint32_t hitColor = current ? kHitCurrent : kHitOther;
            for (int col = it->column; col < std::min(cols, it->column + it->width); ++col)
                searchColors[(it->line - firstLine) * cols + col] = hitColor;
        }
    }
    auto searchColor = [&](int row, int col) -> std::uint32_t {
        return searchColors.empty() ? 0 : searchColors[static_cast<std::size_t>(row * cols + col)];
    };
    SetBkMode(dc, TRANSPARENT);
    // 基线对齐：不同回退字体的 ascent 不同，按基线绘制才能保证同一行文字上下对齐
    SetTextAlign(dc, TA_LEFT | TA_BASELINE);

    const int firstRow = dirty ? std::clamp(static_cast<int>(dirty->top - padY) / ch, 0, rows) : 0;
    const int lastRow =
        dirty ? std::clamp(static_cast<int>(dirty->bottom - padY + ch - 1) / ch, 0, rows) : rows;
    for (int row = firstRow; row < lastRow; ++row) {
        const std::size_t lineIndex = firstLine + static_cast<std::size_t>(row);
        const std::vector<Cell>& cells = term.lineAt(lineIndex);
        if (cells.empty()) continue;
        const int y = row * ch;
        const int ty = y + layout.ascent;

        // 1) 底色：把颜色连续的列并成一段，一段一次 ETO_OPAQUE，别一格一次
        int col = 0;
        while (col < cols) {
            std::uint32_t bg = term.theme().bg;
            if (col < static_cast<int>(cells.size())) {
                const Cell& c = cells[static_cast<std::size_t>(col)];
                bg = (c.flags & kFlagReverse) ? c.fg : c.bg;
            }
            if (searchColor(row, col)) bg = searchColor(row, col);
            if (frame.selection.covers(lineIndex, col)) bg = term.theme().selection;
            int end = col + 1;
            while (end < cols) {
                std::uint32_t other = term.theme().bg;
                if (end < static_cast<int>(cells.size())) {
                    const Cell& c = cells[static_cast<std::size_t>(end)];
                    other = (c.flags & kFlagReverse) ? c.fg : c.bg;
                }
                if (searchColor(row, end)) other = searchColor(row, end);
                if (frame.selection.covers(lineIndex, end)) other = term.theme().selection;
                if (other != bg) break;
                ++end;
            }
            SetBkColor(dc, toColorRef(bg));
            RECT r{padX + col * cw, padY + y, padX + end * cw, padY + y + ch};
            ExtTextOutW(dc, padX + col * cw, padY + y, ETO_OPAQUE, &r, L"", 0, nullptr);
            col = end;
        }

        // 2) 文字：前景色、属性、字体三者都相同才并成一段
        col = 0;
        while (col < cols && col < static_cast<int>(cells.size())) {
            const Cell& first = cells[static_cast<std::size_t>(col)];
            std::uint32_t fg = (first.flags & kFlagReverse) ? first.bg : first.fg;
            // 自动对比度：根据背景亮度调整文字颜色
            const std::uint32_t bg = (first.flags & kFlagReverse) ? first.fg : first.bg;
            fg = adjustForContrast(fg, bg);
            if (searchColor(row, col))
                fg = searchColor(row, col) == kHitCurrent ? kHitTextOnCurrent : ui::text;
            if (frame.selection.covers(lineIndex, col)) fg = term.theme().fg;
            const std::uint8_t flags = first.flags;
            const bool bold = (flags & kFlagBold) != 0;
            std::wstring text;
            std::vector<INT> dx;
            const int startCol = col;
            int end = col;
            HFONT runFont = nullptr;  // 本段实际使用的字体（缺字形时会切到回退字体）
            while (end < cols && end < static_cast<int>(cells.size())) {
                const Cell& c = cells[static_cast<std::size_t>(end)];
                std::uint32_t cfg = (c.flags & kFlagReverse) ? c.bg : c.fg;
                const std::uint32_t cellBg = (c.flags & kFlagReverse) ? c.fg : c.bg;
                cfg = adjustForContrast(cfg, cellBg);
                if (searchColor(row, end))
                    cfg = searchColor(row, end) == kHitCurrent ? kHitTextOnCurrent : ui::text;
                if (frame.selection.covers(lineIndex, end)) cfg = term.theme().fg;
                const bool sameStyle = (cfg == fg) &&
                                       ((c.flags & ~kFlagWideTail) == (flags & ~kFlagWideTail));
                if (end > startCol && !sameStyle) break;
                if (!(c.flags & kFlagWideTail)) {
                    const char32_t ch32 = c.ch == 0 ? U' ' : c.ch;
                    // 字体也要参与分段：Consolas 没有 ❯/▶/⏵ 和中文，必须换成有字形的字体
                    HFONT want = fontFor(dc, ch32, bold);
                    if (end > startCol && want != runFont) break;
                    runFont = want;
                    const std::size_t before = text.size();
                    appendUtf16(text, ch32);
                    const int cellSpan = (c.flags & kFlagWide) ? 2 : 1;
                    dx.push_back(static_cast<INT>(cellSpan * cw));
                    for (std::size_t k = before + 1; k < text.size(); ++k) dx.push_back(0);
                }
                ++end;
            }
            if (!text.empty()) {
                SetTextColor(dc, toColorRef(fg));
                HFONT textFont = runFont ? runFont : (bold ? g_host.monoBold : g_host.mono);
                HGDIOBJ oldFont = SelectObject(dc, textFont);
                // 显式给出每个字符的步进，保证与字符网格严格对齐：
                // 让 GDI 自己累加字宽会在长行上产生亚像素漂移，TUI 的边框会错位。
                ExtTextOutW(dc, padX + startCol * cw, padY + ty, 0, nullptr, text.c_str(),
                            static_cast<UINT>(text.size()), dx.data());
                if (flags & kFlagUnderline) {
                    HPEN pen = CreatePen(PS_SOLID, 1, toColorRef(fg));
                    HGDIOBJ oldPen = SelectObject(dc, pen);
                    MoveToEx(dc, padX + startCol * cw, padY + y + ch - 2, nullptr);
                    LineTo(dc, padX + end * cw, padY + y + ch - 2);
                    SelectObject(dc, oldPen);
                    DeleteObject(pen);
                }
                SelectObject(dc, oldFont);
            }
            col = end;
        }
    }

    // 光标 / 输入法组字串：正在组字时先画组字覆盖层，光标跟着 IME 的组字位置闪
    if (focused && offset == 0 && frame.composition.text && !frame.composition.text->empty()) {
        drawComposition(dc, frame, padX, padY, cw, ch);
    } else if (focused && frame.cursorOn && term.cursorVisible() && offset == 0) {
        const int cx = padX + term.cursorCol() * cw;
        const int cy = padY + term.cursorRow() * ch;
        RECT cr{cx, cy, cx + cw, cy + ch};
        HBRUSH brush = CreateSolidBrush(toColorRef(term.theme().cursor));
        FillRect(dc, &cr, brush);
        DeleteObject(brush);
        wchar_t glyph[2] = {L' ', 0};
        const std::vector<Cell>& cells =
            term.lineAt(history + static_cast<std::size_t>(term.cursorRow()));
        if (term.cursorCol() < static_cast<int>(cells.size())) {
            char32_t c = cells[static_cast<std::size_t>(term.cursorCol())].ch;
            if (c > 0 && c < 0x10000) glyph[0] = static_cast<wchar_t>(c);
        }
        SetTextColor(dc, toColorRef(term.theme().bg));
        HGDIOBJ oldFont = SelectObject(dc, fontFor(dc, static_cast<char32_t>(glyph[0]), false));
        ExtTextOutW(dc, cx, cy + layout.ascent, 0, nullptr, glyph, 1, nullptr);
        SelectObject(dc, oldFont);
    }

    // 自绘滚动条：只在有历史输出时出现，滑块位置从底部算（offset=0 贴底）
    if (chrome && sbW > 0) {
        const int visible = term.rows();
        const int maxOffset = static_cast<int>(history);
        const int total = visible + maxOffset;
        if (maxOffset > 0 && total > visible) {
            const int trackTop = padY;
            const int trackBottom = height - padY;
            const int trackH = std::max(dp(20), trackBottom - trackTop);
            const int thumbH = std::clamp(trackH * visible / total, dp(26), trackH);
            const int pos = maxOffset - offset;
            const int thumbY = trackTop + (trackH - thumbH) * pos / maxOffset;
            RECT thumb{width - sbW + dp(3), thumbY, width - dp(3), thumbY + thumbH};
            ui::fillRoundRect(dc, thumb, sbW / 2,
                              ui::mix(ui::textFaint, term.theme().bg,
                                      frame.scrollbarHot ? 0.62 : 0.34));
        }
    }
}

}  // namespace rshell::termpaint

#endif  // _WIN32

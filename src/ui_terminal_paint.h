// ui_terminal_paint.h - 终端网格的绘制：文字怎么分段、用哪个字体、光标与组字串怎么画
//
// 网格数据（Terminal）、字体（界面那边 createFonts() 建的那几份）和本次绘制的几何都在宿主那边；
// 这一层只管「把它们画成一个 DC」：底色按连续段一次性 ETO_OPAQUE 填、文字按前景色/属性/字体
// 切段、逐字符显式步进（让 GDI 自己累加字宽会在长行上产生亚像素漂移，TUI 边框会错位）、
// 下划线、搜索命中高亮、选区换选择底色、方块光标、输入法组字串覆盖层、自绘滚动条滑块。
// 什么时候重绘、双缓冲、空终端的欢迎页、--render 出 BMP，仍归主界面自己（gui_main.cpp）。
//
// 这一层不认 App：字体挑选交一个函数指针进来（字形缓存在界面那边，热路径上少一次跨 TU 调用）；
// 本次绘制的几何、选区、搜索命中、组字串状态逐次传进来，不缓存。
#pragma once

#ifdef _WIN32

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "terminal.h"  // Terminal / Cell / TerminalMatch / kFlag*

namespace rshell::termpaint {

// 本次绘制的几何。字号随 DPI 重建，这些值跟着变，所以逐次交、不在这里缓存。
struct Layout {
    int cellW = 8;      // 一格宽
    int cellH = 18;     // 一格高
    int ascent = 14;    // 基线：回退字体 ascent 不同，按基线画才对得齐
    int padX = 0;       // chrome=true 时终端是一张圆角卡片，四周留白
    int padY = 0;
    int scrollbarW = 0;  // chrome=true 时右侧留给自绘滚动条
};

// 选区：绘制时把选中的格子换成选择底色。行号含头含尾；列只在首末行生效。
// 起点可能比终点晚（往回拖鼠标），from* / to* 已经是排好序的那一头。
struct Selection {
    bool active = false;
    std::size_t fromLine = 0;
    std::size_t toLine = 0;
    int fromCol = 0;  // 首行里选中的第一列
    int toCol = 0;    // 末行里选中的最后一列（不含）

    bool covers(std::size_t line, int col) const;
};

// 搜索高亮：matches 按行有序（refreshTerminalSearch 保证），index 是当前那条。
struct Search {
    const std::vector<TerminalMatch>* matches = nullptr;
    int index = -1;  // -1 = 没有当前条
};

// 输入法组字串（正在敲的拼音，UTF-16）。caretUnit 是 IME 报的 UTF-16 下标（GCS_CURSORPOS）。
struct Composition {
    const std::wstring* text = nullptr;
    int caretUnit = 0;
};

// 一次绘制要用的全部外部状态
struct Frame {
    Terminal* term = nullptr;
    Layout layout;
    Selection selection;
    Search search;
    Composition composition;
    bool cursorOn = false;      // 光标闪烁里「亮」的那半个周期
    bool scrollbarHot = false;  // 悬停或正在拖：滑块画亮一点
};

struct Host {
    // 给一个码点挑一个真画得出它的字体：终端主字体 → 回退链 → 兜底主字体
    HFONT (*fontFor)(HDC dc, char32_t ch, bool bold) = nullptr;
    // fontFor 给出 nullptr 时用这两份（字体重建后要跟 dlg::configureFonts 一起重新交）
    HFONT mono = nullptr;
    HFONT monoBold = nullptr;
};

// 交一次宿主（字体建好之后；字体重建时重交）
void configure(const Host& host);

// 把网格画到 dc。chrome=true：窗口内绘制（圆角卡片 + 留白 + 滚动条）；
// chrome=false：1:1 纯网格（--render 出图和回归比对用）。
// dirty 非空时只画它盖到的那几行。
void drawGrid(HDC dc, const Frame& frame, int width, int height, bool focused,
              bool chrome = false, const RECT* dirty = nullptr);

// 组字串在网格上占多少列（输入法摆候选框要用）
int compositionCells(const std::wstring& text);

}  // namespace rshell::termpaint

#endif  // _WIN32

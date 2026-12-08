#include "ui_term_input.h"

#include <imm.h>

#include <algorithm>

#include "ui_metrics.h"          // dp()：滚动条滑块的最小 / 常规尺寸
#include "ui_terminal_paint.h"   // compositionCells：组字串占几格
#include "util.h"            // toUtf8：Alt+字符要转成 UTF-8

namespace rshell::terminput {
namespace {

// 方向键/Home/End：应用光标键模式下用 SS3 序列
struct LetterKey {
    WORD vk;
    char finalChar;
    const char* normal;
    const char* application;
};
constexpr LetterKey kLetterKeys[] = {
    {VK_UP, 'A', "\x1b[A", "\x1bOA"},     {VK_DOWN, 'B', "\x1b[B", "\x1bOB"},
    {VK_RIGHT, 'C', "\x1b[C", "\x1bOC"},  {VK_LEFT, 'D', "\x1b[D", "\x1bOD"},
    {VK_HOME, 'H', "\x1b[H", "\x1bOH"},   {VK_END, 'F', "\x1b[F", "\x1bOF"},
    {VK_F1, 'P', "\x1bOP", "\x1bOP"},     {VK_F2, 'Q', "\x1bOQ", "\x1bOQ"},
    {VK_F3, 'R', "\x1bOR", "\x1bOR"},     {VK_F4, 'S', "\x1bOS", "\x1bOS"},
};

// 编辑键 / F5 以上：无修饰时走 ESC[<code>~
struct TildeKey {
    WORD vk;
    int code;
    const char* plain;
};
constexpr TildeKey kTildeKeys[] = {
    {VK_INSERT, 2, "\x1b[2~"},  {VK_DELETE, 3, "\x1b[3~"},
    {VK_F5, 15, "\x1b[15~"},   {VK_F6, 17, "\x1b[17~"},
    {VK_F7, 18, "\x1b[18~"},   {VK_F8, 19, "\x1b[19~"},
    {VK_F9, 20, "\x1b[20~"},   {VK_F10, 21, "\x1b[21~"},
    {VK_F11, 23, "\x1b[23~"},  {VK_F12, 24, "\x1b[24~"},
};

// CSI 1;<mod>X 形式的修饰键编码（xterm 约定）
std::string modifierSequence(int mod, char finalChar) {
    return "\x1b[1;" + std::to_string(mod) + finalChar;
}

std::string modifierSequence(int mod, int code) {
    return "\x1b[" + std::to_string(code) + ";" + std::to_string(mod) + "~";
}

}  // namespace

std::string mouseSequence(const Metrics& m, int button, bool press, int x, int y,
                          bool shift, bool alt, bool ctrl) {
    const int cw = m.cellW > 0 ? m.cellW : 8;
    const int ch = m.cellH > 0 ? m.cellH : 18;
    const int cols = std::max(1, m.cols);
    const int rows = std::max(1, m.rows);
    const int col = std::clamp(x / cw, 0, cols - 1) + 1;
    const int row = std::clamp(y / ch, 0, rows - 1) + 1;
    const int cb = button | (shift ? 4 : 0) | (alt ? 8 : 0) | (ctrl ? 16 : 0);

    std::string seq;
    if (m.sgr) {
        seq = "\x1b[<" + std::to_string(cb) + ";" + std::to_string(col) + ";" +
              std::to_string(row) + (press ? "M" : "m");
    } else if (m.urxvt) {
        seq = "\x1b[" + std::to_string(cb + 32) + ";" + std::to_string(col) + ";" +
              std::to_string(row) + "M";
    } else {
        // X10 编码（坐标上限 223）
        seq = "\x1b[M";
        seq.push_back(static_cast<char>(32 + (press ? cb : cb + 3)));
        seq.push_back(static_cast<char>(32 + std::min(col, 223)));
        seq.push_back(static_cast<char>(32 + std::min(row, 223)));
    }
    return seq;
}

int modifierCode(bool shift, bool alt, bool ctrl) {
    int mod = 1;
    if (shift) mod += 1;
    if (alt) mod += 2;
    if (ctrl) mod += 4;
    return mod;
}

std::string specialKeySequence(unsigned vk, int mod, bool applicationCursor) {
    for (const LetterKey& k : kLetterKeys) {
        if (k.vk != vk) continue;
        if (mod != 1) return modifierSequence(mod, k.finalChar);
        return applicationCursor ? std::string(k.application) : std::string(k.normal);
    }
    for (const TildeKey& k : kTildeKeys) {
        if (k.vk != vk) continue;
        return mod != 1 ? modifierSequence(mod, k.code) : std::string(k.plain);
    }
    const int base = mod - 1;  // shift / alt / ctrl 各占低三位的 1 / 2 / 4
    switch (vk) {
        case VK_TAB:    // Shift+Tab 是 TUI 常用的反向切换键（如 Cline 的 auto-approve）
            return base & 1 ? "\x1b[Z" : "\t";
        case VK_RETURN:
            return base & 2 ? "\x1b\r" : "\r";
        case VK_ESCAPE:
            return "\x1b";
        case VK_SPACE:
            return base & 4 ? std::string(1, '\0') : std::string();
        case VK_PRIOR:  // 带修饰键时发给远端，否则留给宿主翻看历史
            return mod != 1 ? modifierSequence(mod, 5) : std::string();
        case VK_NEXT:
            return mod != 1 ? modifierSequence(mod, 6) : std::string();
        default:
            return std::string();
    }
}

std::string altCharSequence(wchar_t wc) {
    if (wc == 0x08) return "\x1b\x7f";  // Alt+Backspace
    if (wc >= 0x20 && wc != 0x7F) return "\x1b" + toUtf8(std::wstring(1, wc));
    return std::string();
}

bool charGate(wchar_t wc, bool ctrl, bool alt) {
    if (ctrl && !alt && wc >= 0x20 && wc != 0x7F) return true;
    if (wc == 0x09 || wc == 0x0D || wc == 0x1B) return true;
    return wc == 0x20 && ctrl;
}

int motionButtonCode(bool buttonMode, bool anyMode, WPARAM wp) {
    if (!buttonMode && !anyMode) return -1;
    if ((wp & MK_LBUTTON) != 0) return 32 + 0;
    if ((wp & MK_MBUTTON) != 0) return 32 + 1;
    if ((wp & MK_RBUTTON) != 0) return 32 + 2;
    if (anyMode) return 35;
    return -1;
}

std::wstring SurrogatePair::feed(wchar_t wc) {
    if (wc >= 0xD800 && wc <= 0xDBFF) {
        pending = wc;
        return std::wstring();
    }
    if (pending != 0) {
        std::wstring pair;
        pair.push_back(pending);
        pair.push_back(wc);
        pending = 0;
        return pair;
    }
    return std::wstring(1, wc);
}

std::size_t lineIndexFromY(const Metrics& m, int y) {
    const int ch = m.cellH > 0 ? m.cellH : 18;
    const int row = std::max(0, (y - m.padY) / ch);
    const std::size_t history = m.scrollback;
    const int offset = std::min<int>(m.scrollOffset, static_cast<int>(history));
    long long index = static_cast<long long>(history) - offset + row;
    if (index < 0) index = 0;
    return static_cast<std::size_t>(index);
}

int colFromX(const Metrics& m, int x) {
    const int cw = m.cellW > 0 ? m.cellW : 8;
    return std::clamp((x - m.padX) / cw, 0, m.cols - 1);
}

// 把滚动条的纵向落点换算成回滚行数（0 = 贴底）
int scrollbarTargetOffset(const Metrics& m, int clientBottom, int y) {
    const int history = static_cast<int>(m.scrollback);
    if (history <= 0) return 0;
    const int trackTop = m.padY;
    const int trackH = std::max(dp(20), clientBottom - m.padY * 2);
    const int visible = m.rows;
    const int rawThumb = trackH * visible / (visible + history);
    const int thumbH = std::min(trackH, std::max(dp(26), rawThumb));
    const int travel = std::max(1, trackH - thumbH);
    const int pos = std::clamp(y - trackTop - thumbH / 2, 0, travel);
    return std::clamp(pos * history / travel, 0, history);
}

// 自绘终端没有系统光标（没有 CreateCaret），IMM 无从得知组字窗口该摆在哪，
// 于是组字串和候选框会落到屏幕左上角 (0,0)。这里把终端光标所在的格子告诉
// 输入法：COMPOSITIONFORM / CANDIDATEFORM 用的都是客户区坐标，与
// termpaint::drawGrid 里画光标的那套坐标保持一致。
void updateImePosition(HWND hwnd, const ImeAnchor& a) {
    HIMC imc = ImmGetContext(hwnd);
    if (!imc) return;

    const int cw = a.cellW > 0 ? a.cellW : 8;
    const int ch = a.cellH > 0 ? a.cellH : 18;
    RECT rc{};
    GetClientRect(hwnd, &rc);
    // 回滚看历史时光标已被推出屏幕：至少把位置夹在客户区内，别让候选框飞出窗口
    const int maxX = std::max(a.padX, static_cast<int>(rc.right) - cw * 2);
    const int maxY = std::max(a.padY, static_cast<int>(rc.bottom) - ch);
    const int cx = std::clamp(a.padX + a.cursorCol * cw,
                              std::min(a.padX, maxX), maxX);
    const int cy = std::clamp(a.padY + a.cursorRow * ch,
                              std::min(a.padY, maxY), maxY);

    // 组字串由终端自绘，这里给输入法留个锚点：部分 IME 仍用它定位自家的辅助窗口
    COMPOSITIONFORM comp{};
    comp.dwStyle = CFS_POINT;
    comp.ptCurrentPos = POINT{cx, cy};
    ImmSetCompositionWindow(imc, &comp);

    // 候选列表：把整段组字串标成「别遮住」，输入法会贴着这块摆，
    // 而不是像 CFS_CANDIDATEPOS 那样直接压在拼音上。
    const int compCells = termpaint::compositionCells(a.composition);
    const int areaLimit = std::max(cw, static_cast<int>(rc.right) - cx);
    const int areaW = std::min(std::max(cw * 2, compCells * cw), areaLimit);
    CANDIDATEFORM cand{};
    cand.dwIndex = 0;
    cand.dwStyle = CFS_EXCLUDE;
    cand.ptCurrentPos = comp.ptCurrentPos;
    cand.rcArea = RECT{cx, cy, cx + areaW, cy + ch};
    ImmSetCandidateWindow(imc, &cand);

    // 组字串字体跟随终端字体：默认是 9pt 宋体，字高和行高都对不齐
    LOGFONTW lf{};
    if (a.font && GetObjectW(a.font, sizeof(lf), &lf) == static_cast<int>(sizeof(lf))) {
        lf.lfWeight = FW_NORMAL;
        ImmSetCompositionFontW(imc, &lf);
    }

    ImmReleaseContext(hwnd, imc);
}

SelectionRange beginSelection(const Metrics& m, int x, int y) {
    SelectionRange range;
    range.startLine = range.endLine = lineIndexFromY(m, y);
    range.startCol = range.endCol = colFromX(m, x);
    return range;
}

void extendSelection(SelectionRange& selection, const Metrics& m, int x, int y) {
    selection.endLine = lineIndexFromY(m, y);
    selection.endCol = colFromX(m, x);
    selection.active =
        selection.startLine != selection.endLine || selection.startCol != selection.endCol;
}

SelectionRange selectLine(const Metrics& m, int y, int cols) {
    SelectionRange range;
    range.startLine = range.endLine = lineIndexFromY(m, y);
    range.startCol = 0;
    range.endCol = cols;
    range.active = true;
    return range;
}

void readComposition(HWND hwnd, LPARAM flags, std::wstring& text, int& caret) {
    HIMC imc = ImmGetContext(hwnd);
    if (!imc) return;
    if (flags & GCS_COMPSTR) {
        const LONG bytes = ImmGetCompositionStringW(imc, GCS_COMPSTR, nullptr, 0);
        if (bytes > 0) {
            std::wstring value(static_cast<std::size_t>(bytes) / sizeof(wchar_t), L'\0');
            ImmGetCompositionStringW(imc, GCS_COMPSTR, value.data(), bytes);
            // IMM 报的字节数可能带上结尾的 '\0'
            while (!value.empty() && value.back() == L'\0') value.pop_back();
            text = std::move(value);
        } else {
            text.clear();
        }
        // GCS_CURSORPOS：低字是字符下标，高字是字节下标，只取低字
        caret = static_cast<int>(ImmGetCompositionStringW(imc, GCS_CURSORPOS, nullptr, 0) & 0xFFFF);
    }
    // 提交后组字串就没了，立刻退回普通光标
    if (flags & GCS_RESULTSTR) {
        text.clear();
        caret = 0;
    }
    ImmReleaseContext(hwnd, imc);
}

}  // namespace rshell::terminput
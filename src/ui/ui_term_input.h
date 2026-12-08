// ui_term_input.h - 终端输入编码与视图命中几何
//
// 鼠标上报序列（SGR / URXVT / X10 三种编码）、特殊键序列（方向 / 功能 / 编辑键
// 及其修饰组合，xterm 约定）、输入法组字窗锚定、以及「鼠标落在哪」到
// 「哪一格 / 回滚第几行 / 滚动条落点」的换算都归这里。
//
// 这一层不认 App：只收宿主抄好的视图度量（格宽格高、边距、回滚与鼠标模式）。
// GetKeyState 轮询、sendInput、选区与剪贴板、搜索 / AI / 字体路由仍是策略，
// 留在 gui_main.cpp。
#pragma once

#ifdef _WIN32

#include <windows.h>

#include <cstddef>
#include <string>

namespace rshell::terminput {

// 编码与命中要的视图度量。格宽 / 格高的兜底值（8×18）在用到它的函数里统一生效。
struct Metrics {
    int cellW = 8, cellH = 18;
    int cols = 0, rows = 0;        // 可见网格
    int padX = 0, padY = 0;        // 终端内容边距
    std::size_t scrollback = 0;    // 回滚行数
    int scrollOffset = 0;          // 已往上翻的行数（0 = 贴底）
    bool sgr = false;              // 鼠标 SGR 模式
    bool urxvt = false;            // 鼠标 URXVT 模式
};

// 鼠标上报序列。button: 0 左、1 中、2 右、64/65 滚轮；x/y 是终端客户区像素坐标。
std::string mouseSequence(const Metrics& m, int button, bool press, int x, int y,
                          bool shift, bool alt, bool ctrl);

// xterm 修饰键编码：1 + shift + 2*alt + 4*ctrl
int modifierCode(bool shift, bool alt, bool ctrl);

// 特殊键被本层消费时发给远端的序列；返回空串 = 不归这里管
// （留给宿主处理或 WM_CHAR）。mod 是 modifierCode 的结果。
std::string specialKeySequence(unsigned vk, int mod, bool applicationCursor);

// Alt+字符：发 ESC 前缀（readline / TUI 常用）。空串 = 不归这里管。
std::string altCharSequence(wchar_t wc);

// WM_CHAR 该不该吞掉：Ctrl 仍按住且字符可见（Ctrl+数字/符号派生出来的，
// 不该当普通输入；带 Alt 的是 AltGr，必须放行；0x7F 是 Ctrl+Backspace，
// 留给宿主发 ^H）、Tab/回车/ESC 已在 WM_KEYDOWN 处理过、Ctrl+空格。
bool charGate(wchar_t wc, bool ctrl, bool alt);

// 鼠标上报模式下的拖动移动：发哪颗按钮码（32+0/32+1/32+2 拖动、35 无键移动）；
// -1 = 不发。buttonMode = Button/Any 模式，anyMode = Any 模式（连无键移动也报）。
int motionButtonCode(bool buttonMode, bool anyMode, WPARAM wp);

// WM_CHAR 代理对累加器：高位代理先到、低位代理凑成整对。
struct SurrogatePair {
    wchar_t pending = 0;
    // 喂一个 wchar_t：返回完整字符（或单字符）；空 = 还在等低位代理。
    std::wstring feed(wchar_t wc);
};

// 命中几何
std::size_t lineIndexFromY(const Metrics& m, int y);  // y -> 回滚行号（0 = 最老一行）
int colFromX(const Metrics& m, int x);                // x -> 格列（夹在 0..cols-1）
int scrollbarTargetOffset(const Metrics& m, int clientBottom, int y);  // 滚动条落点 -> 回滚行数

// 鼠标拖选范围：行号相对回滚缓冲区，列已夹在网格内。active=false 表示只是点了一下。
struct SelectionRange {
    std::size_t startLine = 0, endLine = 0;
    int startCol = 0, endCol = 0;
    bool active = false;
};
SelectionRange beginSelection(const Metrics& m, int x, int y);
void extendSelection(SelectionRange& selection, const Metrics& m, int x, int y);
SelectionRange selectLine(const Metrics& m, int y, int cols);

// 读输入法当前组字串与光标位置（flags 是 WM_IME_COMPOSITION 的 lParam）。
// 组字串交给终端自绘，这里只把 IMM 的 UTF-16 内容抄出来。
void readComposition(HWND hwnd, LPARAM flags, std::wstring& text, int& caret);

// IME 锚点：把组字窗和候选列表摆到终端当前光标格上
struct ImeAnchor {
    int cellW = 8, cellH = 18, padX = 0, padY = 0;
    int cursorCol = 0, cursorRow = 0;
    std::wstring composition;  // 当前组字串（候选区宽度按它算）
    HFONT font = nullptr;      // 终端字体：组字串字体跟随它
};
void updateImePosition(HWND hwnd, const ImeAnchor& anchor);

}  // namespace rshell::terminput

#endif  // _WIN32
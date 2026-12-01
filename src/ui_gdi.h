// ui_gdi.h - GUI 各编译单元共用的绘制原语、文本度量与离屏位图
//
// 主窗口（gui_main.cpp）、AI 面板（ai_panel.cpp）、AI 标签页（ai_tab.cpp）、
// Markdown 排版（md_render.cpp）以前各自写一份 fillRect / drawText / ellipsize /
// 离屏位图：同一件事写四遍，改一处配色或一处字体兜底就会漏掉另外三处。
// 这里只放「机制」——量文字、填色块、抗锯齿圆角、离屏缓冲；
// 每个界面自己的「策略」（折行退让规则、字号、配色）仍留在各自文件里。
#pragma once

#ifdef _WIN32

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace rshell::ui {

// ---------------------------------------------------------------- GDI+ 生命周期
//
// 抗锯齿圆角/圆点走 GDI+，纯 GDI 的 RoundRect 台阶在高分屏上很明显。
// 进程级一次初始化，幂等；初始化失败时所有原语自动退回纯 GDI 路径。
// 绘制函数内部会按需懒初始化，调用方不必记得先 init（但退出时应 shutdown）。
void initGdiplus();
void shutdownGdiplus();
bool gdiplusAvailable();

// ---------------------------------------------------------------- 填充与描边
//
// 颜色统一是 0xRRGGBB（与 ui_theme.h 同一套），内部转 COLORREF。
void fillRect(HDC dc, const RECT& rc, std::uint32_t color);
// 1px 分隔线：用填充而不是 LineTo，避免画笔对齐抖动
void drawHLine(HDC dc, int x1, int x2, int y, std::uint32_t color);
// radius 会被夹到 min(w,h)/2；borderColor 为 0 时不描边
void fillRoundRect(HDC dc, const RECT& rc, int radius, std::uint32_t color,
                   std::uint32_t borderColor = 0);
void strokeRoundRect(HDC dc, const RECT& rc, int radius, std::uint32_t color);
void fillCircle(HDC dc, int centerX, int centerY, int radius, std::uint32_t color);

// ---------------------------------------------------------------- 文本
//
// font 为空时用 DC 当前选中的字体，不会崩、也不会静默换成默认字体。
// 参数一律叫 content：ui::text / ui::border 这些配色常量就在同一个 namespace 里，
// 参数叫 text 会把它们藏起来（MSVC C4459）。
int textWidth(HDC dc, std::wstring_view content, HFONT font);
void drawText(HDC dc, std::wstring_view content, RECT rc, std::uint32_t color, HFONT font,
              UINT flags = DT_LEFT | DT_VCENTER | DT_SINGLELINE);
// 字体行高；量不到时返回 fallback（调用方给，因为各处的兜底值不同）
int textHeight(HDC dc, HFONT font, int fallback);
// 按宽度折行后的文本高度（DT_CALCRECT，只量不画）
int wrappedHeight(HDC dc, std::wstring_view content, HFONT font, int width,
                  bool editControl = false);

// 省略号截断的三种取法，共用同一个二分查找：
std::wstring ellipsize(HDC dc, std::wstring_view content, HFONT font, int maxWidth);       // 保头 …
std::wstring ellipsizeTail(HDC dc, std::wstring_view content, HFONT font, int maxWidth);   // … 保尾
std::wstring ellipsizePath(HDC dc, std::wstring_view content, HFONT font, int maxWidth);   // …/尾部目录

// [pos, end) 里放得下的字符数（至少 1，绝不把代理对劈成两半）。
// 折行时「退到词尾」的策略由调用方决定，这里只负责测量。
std::size_t textFitCount(HDC dc, const std::wstring& content, std::size_t pos, std::size_t end,
                         int width, HFONT font);

// ---------------------------------------------------------------- 离屏位图
//
// 双缓冲：先在内存 DC 上画完，再整块或按脏区 BitBlt 到窗口，消除闪烁。
// 尺寸没变时复用同一块位图（每帧重建位图是 GUI 线程最大的无谓开销）。
class BackBuffer {
public:
    BackBuffer() = default;
    ~BackBuffer() { reset(); }
    BackBuffer(const BackBuffer&) = delete;
    BackBuffer& operator=(const BackBuffer&) = delete;

    // 尺寸变化时重建；失败时保证已清干净并返回 false
    bool ensure(HDC reference, int width, int height);
    void reset();

    HDC dc() const { return dc_; }
    HBITMAP bitmap() const { return bitmap_; }
    int width() const { return width_; }
    int height() const { return height_; }
    bool valid() const { return dc_ != nullptr; }

    // area 为空时拷整块，否则只拷脏区
    void blit(HDC dst, int x, int y, const RECT* area = nullptr) const;

private:
    HDC dc_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ original_ = nullptr;  // reset 时选回原位，避免删掉 DC 正选中的位图
    int width_ = 0;
    int height_ = 0;
};

// ---------------------------------------------------------------- 剪贴板
//
// CF_UNICODETEXT 的「open -> 读/写 -> 必关」这套流程。别的程序（或本进程上一次复制）
// 正占着剪贴板时 OpenClipboard 会直接失败，所以按短间隔重试几次；
// 失败返回 false，让调用方给用户明确提示，而不是静默什么都不发生。
// owner 传自己的窗口句柄；没有窗口（自绘面板）时传 nullptr。
bool clipboardWriteText(HWND owner, const std::wstring& content);
bool clipboardReadText(HWND owner, std::wstring& out);

// ---------------------------------------------------------------- DPI
// 96 基准的逻辑像素 -> 当前 DPI 的像素数
inline int scaleDpi(int value, int dpi) { return MulDiv(value, dpi > 0 ? dpi : 96, 96); }

}  // namespace rshell::ui

#endif  // _WIN32

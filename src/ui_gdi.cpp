// ui_gdi.cpp - 见 ui_gdi.h
#include "ui_gdi.h"

#ifdef _WIN32

#include <algorithm>
#include <cstring>

#include "ui_gdiplus.h"
#include "ui_theme.h"

namespace rshell::ui {

namespace {

// GDI+ 只初始化一次；失败（缺 gdiplus.dll 之类）就永久走纯 GDI 路径。
ULONG_PTR g_gdiplusToken = 0;
bool g_gdiplusReady = false;

// 圆角矩形的闭合路径：四个 90° 圆弧。fill 与 stroke 共用，避免两处各写一遍 AddArc。
// 调用前保证 w/h > 0，r 已夹到 min(w,h)/2。
void addRoundPath(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
    if (r <= 0.0f) {
        path.AddRectangle(Gdiplus::RectF(x, y, w, h));
        return;
    }
    const float d = r * 2.0f;
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

// 选中字体，函数结束时选回原来的对象。font 为空表示「用 DC 当前的字体」。
class SelectedFont {
public:
    SelectedFont(HDC dc, HFONT font) : dc_(dc) {
        if (font) original_ = SelectObject(dc, font);
    }
    ~SelectedFont() {
        if (original_) SelectObject(dc_, original_);
    }
    SelectedFont(const SelectedFont&) = delete;
    SelectedFont& operator=(const SelectedFont&) = delete;

private:
    HDC dc_;
    HGDIOBJ original_ = nullptr;
};

// 二分找出「拼上 prefix/suffix 后仍放得下」的最大字符数。
// build(text, take) 负责按各自的取法（保头 / 保尾 / 保目录）拼出候选串。
template <class Build>
std::size_t binaryFit(HDC dc, std::wstring_view content, HFONT font, int maxWidth, Build build) {
    int lo = 0;
    int hi = static_cast<int>(content.size());
    while (lo < hi) {
        const int mid = (lo + hi + 1) / 2;
        if (textWidth(dc, build(content, static_cast<std::size_t>(mid)), font) <= maxWidth)
            lo = mid;
        else
            hi = mid - 1;
    }
    return static_cast<std::size_t>(lo);
}

}  // namespace

// ---------------------------------------------------------------- GDI+ 生命周期

void initGdiplus() {
    if (g_gdiplusReady) return;
    Gdiplus::GdiplusStartupInput input;
    g_gdiplusReady = Gdiplus::GdiplusStartup(&g_gdiplusToken, &input, nullptr) == Gdiplus::Ok;
}

void shutdownGdiplus() {
    if (!g_gdiplusReady) return;
    Gdiplus::GdiplusShutdown(g_gdiplusToken);
    g_gdiplusToken = 0;
    g_gdiplusReady = false;
}

bool gdiplusAvailable() { return g_gdiplusReady; }

// ---------------------------------------------------------------- 填充与描边

void fillRect(HDC dc, const RECT& rc, std::uint32_t color) {
    HBRUSH brush = CreateSolidBrush(toColorRef(color));
    FillRect(dc, &rc, brush);
    DeleteObject(brush);
}

void drawHLine(HDC dc, int x1, int x2, int y, std::uint32_t color) {
    RECT r{x1, y, x2, y + 1};
    fillRect(dc, r, color);
}

void fillRoundRect(HDC dc, const RECT& rc, int radius, std::uint32_t color,
                   std::uint32_t borderColor) {
    initGdiplus();
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return;
    const int r = std::min(radius, std::min(w, h) / 2);

    if (!g_gdiplusReady) {
        HBRUSH brush = CreateSolidBrush(toColorRef(color));
        HGDIOBJ oldBrush = SelectObject(dc, brush);
        HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
        RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, r * 2, r * 2);
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBrush);
        DeleteObject(brush);
        if (borderColor) {
            HPEN pen = CreatePen(PS_SOLID, 1, toColorRef(borderColor));
            HGDIOBJ oldPen2 = SelectObject(dc, pen);
            HGDIOBJ oldBrush2 = SelectObject(dc, GetStockObject(NULL_BRUSH));
            RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, r * 2, r * 2);
            SelectObject(dc, oldBrush2);
            SelectObject(dc, oldPen2);
            DeleteObject(pen);
        }
        return;
    }

    Gdiplus::Graphics g(dc);
    antiAlias(g);
    Gdiplus::GraphicsPath path;
    addRoundPath(path, static_cast<float>(rc.left), static_cast<float>(rc.top),
                 static_cast<float>(w), static_cast<float>(h), static_cast<float>(r));
    Gdiplus::SolidBrush brush(gpColor(color));
    g.FillPath(&brush, &path);
    if (borderColor) {
        Gdiplus::Pen pen(gpColor(borderColor), 1.0f);
        g.DrawPath(&pen, &path);
    }
}

void strokeRoundRect(HDC dc, const RECT& rc, int radius, std::uint32_t color) {
    initGdiplus();
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return;
    const int r = std::min(radius, std::min(w, h) / 2);

    if (!g_gdiplusReady) {
        HPEN pen = CreatePen(PS_SOLID, 1, toColorRef(color));
        HGDIOBJ oldPen = SelectObject(dc, pen);
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, r * 2, r * 2);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(pen);
        return;
    }

    Gdiplus::Graphics g(dc);
    antiAlias(g);
    Gdiplus::GraphicsPath path;
    addRoundPath(path, static_cast<float>(rc.left), static_cast<float>(rc.top),
                 static_cast<float>(w), static_cast<float>(h), static_cast<float>(r));
    Gdiplus::Pen pen(gpColor(color), 1.0f);
    g.DrawPath(&pen, &path);
}

void fillCircle(HDC dc, int centerX, int centerY, int radius, std::uint32_t color) {
    if (radius <= 0) return;
    initGdiplus();
    if (!g_gdiplusReady) {
        HBRUSH brush = CreateSolidBrush(toColorRef(color));
        HGDIOBJ oldBrush = SelectObject(dc, brush);
        HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
        Ellipse(dc, centerX - radius, centerY - radius, centerX + radius + 1, centerY + radius + 1);
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBrush);
        DeleteObject(brush);
        return;
    }
    Gdiplus::Graphics g(dc);
    antiAlias(g);
    Gdiplus::SolidBrush brush(gpColor(color));
    g.FillEllipse(&brush, static_cast<float>(centerX - radius), static_cast<float>(centerY - radius),
                  static_cast<float>(radius * 2), static_cast<float>(radius * 2));
}

// ---------------------------------------------------------------- 文本

int textWidth(HDC dc, std::wstring_view content, HFONT font) {
    if (content.empty()) return 0;
    SelectedFont selected(dc, font);
    SIZE size{};
    GetTextExtentPoint32W(dc, content.data(), static_cast<int>(content.size()), &size);
    return size.cx;
}

void drawText(HDC dc, std::wstring_view content, RECT rc, std::uint32_t color, HFONT font,
              UINT flags) {
    if (content.empty()) return;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, toColorRef(color));
    SelectedFont selected(dc, font);
    DrawTextW(dc, content.data(), static_cast<int>(content.size()), &rc, flags | DT_NOPREFIX);
}

int textHeight(HDC dc, HFONT font, int fallback) {
    SelectedFont selected(dc, font);
    TEXTMETRICW metrics{};
    GetTextMetricsW(dc, &metrics);
    return metrics.tmHeight > 0 ? metrics.tmHeight : fallback;
}

int wrappedHeight(HDC dc, std::wstring_view content, HFONT font, int width, bool editControl) {
    if (content.empty() || width <= 0) return 0;
    RECT rc{0, 0, width, 0};
    SelectedFont selected(dc, font);
    UINT flags = DT_LEFT | DT_WORDBREAK | DT_CALCRECT | DT_NOPREFIX;
    if (editControl) flags |= DT_EDITCONTROL;
    DrawTextW(dc, content.data(), static_cast<int>(content.size()), &rc, flags);
    return rc.bottom - rc.top;
}

std::wstring ellipsize(HDC dc, std::wstring_view content, HFONT font, int maxWidth) {
    if (content.empty() || maxWidth <= 0) return std::wstring();
    if (textWidth(dc, content, font) <= maxWidth) return std::wstring(content);
    const std::size_t keep = binaryFit(dc, content, font, maxWidth,
                                       [](std::wstring_view t, std::size_t take) {
                                           return std::wstring(t.substr(0, take)) + L"…";
                                       });
    return std::wstring(content.substr(0, keep)) + L"…";
}

std::wstring ellipsizeTail(HDC dc, std::wstring_view content, HFONT font, int maxWidth) {
    if (content.empty() || maxWidth <= 0) return std::wstring();
    if (textWidth(dc, content, font) <= maxWidth) return std::wstring(content);
    const std::size_t keep = binaryFit(dc, content, font, maxWidth,
                                       [](std::wstring_view t, std::size_t take) {
                                           return L"…" + std::wstring(t.substr(t.size() - take));
                                       });
    if (keep == 0) return L"…";
    return L"…" + std::wstring(content.substr(content.size() - keep));
}

// 路径的中间省略：尾部（目录名本身）最有信息量，所以从右往左保留，前面补 "…/"。
// DT_PATH_ELLIPSIS 只按反斜杠切，Linux 路径用不上。
std::wstring ellipsizePath(HDC dc, std::wstring_view content, HFONT font, int maxWidth) {
    if (content.empty() || maxWidth <= 0) return std::wstring();
    if (textWidth(dc, content, font) <= maxWidth) return std::wstring(content);
    const std::size_t keep = binaryFit(dc, content, font, maxWidth,
                                       [](std::wstring_view t, std::size_t take) {
                                           return L"…/" + std::wstring(t.substr(t.size() - take));
                                       });
    if (keep == 0) return L"…";
    std::size_t from = content.size() - keep;
    // 尽量从一个目录分隔符之后开始，免得半截名字；整段都没有分隔符时保持现状
    std::size_t cut = from;
    while (cut > 0 && cut < content.size() && content[cut - 1] != L'/') ++cut;
    if (cut < content.size()) from = cut;
    return L"…/" + std::wstring(content.substr(from));
}

std::size_t textFitCount(HDC dc, const std::wstring& content, std::size_t pos, std::size_t end,
                         int width, HFONT font) {
    const std::size_t remaining = end > pos ? end - pos : 0;
    if (remaining == 0 || width <= 0) return 0;
    SelectedFont selected(dc, font);
    int fit = 0;
    SIZE size{};
    const BOOL ok = GetTextExtentExPointW(dc, content.data() + pos, static_cast<int>(remaining),
                                          width, &fit, nullptr, &size);
    if (!ok || fit <= 0) fit = 1;  // 字体没选上也别死循环
    std::size_t take = std::min(remaining, static_cast<std::size_t>(fit));
    if (take < remaining) {
        const wchar_t next = content[pos + take];
        if (next >= 0xDC00 && next <= 0xDFFF && take > 1) --take;  // 别切开代理对
    }
    return take;
}

// ---------------------------------------------------------------- 离屏位图

bool BackBuffer::ensure(HDC reference, int width, int height) {
    if (width <= 0 || height <= 0) return false;
    if (dc_ && width_ == width && height_ == height) return true;
    reset();
    dc_ = CreateCompatibleDC(reference);
    bitmap_ = CreateCompatibleBitmap(reference, width, height);
    if (!dc_ || !bitmap_) {
        reset();
        return false;
    }
    original_ = SelectObject(dc_, bitmap_);
    width_ = width;
    height_ = height;
    return true;
}

void BackBuffer::reset() {
    // 先把 DC 选中的位图换回去，否则 DeleteObject 会删掉 DC 正在用的对象
    if (dc_ && original_) SelectObject(dc_, original_);
    if (bitmap_) DeleteObject(bitmap_);
    if (dc_) DeleteDC(dc_);
    dc_ = nullptr;
    bitmap_ = nullptr;
    original_ = nullptr;
    width_ = 0;
    height_ = 0;
}

void BackBuffer::blit(HDC dst, int x, int y, const RECT* area) const {
    if (!dc_) return;
    if (area) {
        BitBlt(dst, x + area->left, y + area->top, area->right - area->left,
               area->bottom - area->top, dc_, area->left, area->top, SRCCOPY);
    } else {
        BitBlt(dst, x, y, width_, height_, dc_, 0, 0, SRCCOPY);
    }
}

namespace {

// OpenClipboard 失败是常态而不是异常：别的程序刚复制过、或者本进程上一次复制还没松手，
// 都会短暂占着。重试几次比直接报「复制失败」更符合用户预期。
template <class Fn>
bool clipboardTry(HWND owner, Fn&& action) {
    for (int attempt = 0; attempt < 6; ++attempt) {
        if (OpenClipboard(owner)) {
            const bool ok = action();
            CloseClipboard();  // 不管成败都必须关，否则整个桌面都复制不了
            return ok;
        }
        Sleep(12);
    }
    return false;
}

}  // namespace

// 参数叫 content 而不是 text：rshell::ui 里已经有一个叫 text 的颜色常量，
// 同名参数会把它挡住（MSVC C4459）
bool clipboardWriteText(HWND owner, const std::wstring& content) {
    const std::size_t bytes = (content.size() + 1) * sizeof(wchar_t);
    return clipboardTry(owner, [&]() {
        if (!EmptyClipboard()) return false;
        HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (!mem) return false;
        void* dst = GlobalLock(mem);
        if (!dst) {
            GlobalFree(mem);
            return false;
        }
        std::memcpy(dst, content.c_str(), bytes);
        GlobalUnlock(mem);
        // 成功之后这块内存归系统所有，不能再 GlobalFree
        if (SetClipboardData(CF_UNICODETEXT, mem)) return true;
        GlobalFree(mem);
        return false;
    });
}

bool clipboardReadText(HWND owner, std::wstring& out) {
    return clipboardTry(owner, [&]() {
        HANDLE data = GetClipboardData(CF_UNICODETEXT);
        if (!data) return false;
        const wchar_t* src = static_cast<const wchar_t*>(GlobalLock(data));
        if (!src) return false;
        out = src;
        GlobalUnlock(data);
        return true;
    });
}

}  // namespace rshell::ui

#endif  // _WIN32

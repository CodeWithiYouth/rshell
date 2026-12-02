// ui_fileicons.cpp - 文件类型图标的实现（对外语义见 ui_fileicons.h）
#include "ui_fileicons.h"

#ifdef _WIN32

#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

#include "ui_gdi.h"
// GDI+ 的类型从 ui_gdiplus.h 进来：它管着 objidl.h -> gdiplus.h 的引入顺序，
// 自己 #include <gdiplus.h> 会漏掉 COM 头，整套 GDI+ 都解析失败。
#include "ui_gdiplus.h"
#include "ui_metrics.h"
#include "ui_theme.h"
#include "util.h"

namespace rshell::icons {

namespace {

std::wstring lowerExtOf(const std::wstring& name) {
    const std::size_t dot = findLastOfW(name, L".");
    if (dot == std::wstring::npos || dot == 0 || dot + 1 >= name.size()) return std::wstring();
    std::wstring ext = name.substr(dot + 1);
    for (wchar_t& ch : ext) {
        if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch - L'A' + L'a');
    }
    return ext;
}

bool extIs(const std::wstring& ext, std::initializer_list<const wchar_t*> candidates) {
    if (ext.empty()) return false;
    for (const wchar_t* candidate : candidates) {
        if (ext == candidate) return true;
    }
    return false;
}

std::uint32_t fileKindColor(FileKind kind) {
    switch (kind) {
        case FileKind::Folder: return 0x58A6FF;
        case FileKind::Link: return 0xF778BA;  // 粉色：别和压缩包的金色撞
        case FileKind::Code: return 0x7EE787;
        case FileKind::Exec: return 0xFF9E64;
        case FileKind::Image: return 0xD2A8FF;
        case FileKind::Video: return 0xFF7B72;
        case FileKind::Audio: return 0x56D4DD;
        case FileKind::Archive: return 0xE3B341;
        case FileKind::Doc: return 0xC9D1D9;
        case FileKind::Pdf: return 0xF85149;
        case FileKind::Data: return 0xA5D6FF;
        case FileKind::Other: return ui::textDim;
    }
    return ui::textDim;
}

// 纸张轮廓：右上角真的折起来（「狗耳朵」），而不是把三角形贴在圆角上——
// 贴上去的做法在 16px 下会被圆角吃掉，看起来就只是一个圆角方块。
void addPagePath(Gdiplus::GraphicsPath& path, float l, float t, float r, float b, float fold,
                 float radius) {
    const float fx = r - fold;
    const float fy = t + fold;
    path.AddLine(l + radius, t, fx, t);   // 上边
    path.AddLine(fx, t, r, fy);           // 折角斜边
    path.AddLine(r, fy, r, b - radius);   // 右边
    path.AddArc(r - radius * 2.0f, b - radius * 2.0f, radius * 2.0f, radius * 2.0f, 0.0f, 90.0f);
    path.AddLine(r - radius, b, l + radius, b);
    path.AddArc(l, b - radius * 2.0f, radius * 2.0f, radius * 2.0f, 90.0f, 90.0f);
    path.AddLine(l, b - radius, l, t + radius);
    path.AddArc(l, t, radius * 2.0f, radius * 2.0f, 180.0f, 90.0f);
    path.CloseFigure();
}

void fillGraphicsPath(HDC dc, Gdiplus::GraphicsPath& path, std::uint32_t color) {
    if (!ui::gdiplusAvailable()) return;
    Gdiplus::Graphics g(dc);
    ui::antiAlias(g);
    Gdiplus::SolidBrush brush(ui::gpColor(color));
    g.FillPath(&brush, &path);
}

}  // namespace

FileKind fileKindOf(const RemoteEntry& entry) {
    if (entry.isDir()) return FileKind::Folder;
    if (entry.isLink()) return FileKind::Link;
    const std::wstring ext = lowerExtOf(toWide(entry.name));
    if (extIs(ext, {L"c", L"h", L"cc", L"cpp", L"cxx", L"hpp", L"hh", L"cs", L"go", L"rs", L"java",
                    L"kt", L"kts", L"py", L"rb", L"php", L"js", L"mjs", L"cjs", L"ts", L"tsx",
                    L"jsx", L"vue", L"svelte", L"swift", L"lua", L"pl", L"sh", L"bash", L"zsh",
                    L"fish", L"ps1", L"psm1", L"bat", L"cmd", L"sql", L"html", L"htm", L"css",
                    L"scss", L"sass", L"less", L"m", L"mm", L"json", L"jsonc", L"yml", L"yaml",
                    L"toml", L"ini", L"conf", L"cfg", L"xml", L"gradle", L"cmake"})) {
        return FileKind::Code;
    }
    if (extIs(ext, {L"exe", L"dll", L"so", L"dylib", L"o", L"obj", L"a", L"lib", L"class",
                    L"wasm", L"bin", L"elf", L"out", L"msi"})) {
        return FileKind::Exec;
    }
    if (extIs(ext, {L"png", L"jpg", L"jpeg", L"gif", L"bmp", L"webp", L"svg", L"ico", L"tif",
                    L"tiff", L"avif", L"heic", L"psd", L"xcf", L"raw", L"cr2", L"nef"})) {
        return FileKind::Image;
    }
    if (extIs(ext, {L"mp4", L"mkv", L"mov", L"avi", L"webm", L"flv", L"wmv", L"m4v", L"mpg",
                    L"mpeg", L"3gp", L"rmvb", L"vob"})) {
        return FileKind::Video;
    }
    if (extIs(ext, {L"mp3", L"wav", L"flac", L"ogg", L"oga", L"m4a", L"aac", L"opus", L"wma",
                    L"mid", L"midi", L"aiff", L"ape"})) {
        return FileKind::Audio;
    }
    if (extIs(ext, {L"zip", L"tar", L"gz", L"tgz", L"bz2", L"tbz2", L"xz", L"txz", L"7z", L"rar",
                    L"zst", L"lz4", L"cab", L"deb", L"rpm", L"apk", L"jar", L"war", L"iso"})) {
        return FileKind::Archive;
    }
    if (extIs(ext, {L"pdf"})) return FileKind::Pdf;
    if (extIs(ext, {L"csv", L"tsv", L"log", L"db", L"sqlite", L"sqlite3", L"dat", L"parquet",
                    L"dump", L"lock", L"sav", L"bak"})) {
        return FileKind::Data;
    }
    if (extIs(ext, {L"md", L"markdown", L"txt", L"rst", L"adoc", L"org", L"tex", L"doc", L"docx",
                    L"odt", L"rtf", L"pages", L"nfo", L"man"})) {
        return FileKind::Doc;
    }
    return FileKind::Other;
}

// box 取正方形边长作为 16x16 的基准网格：列表里 16px、拖动浮层里 24px，同一份代码。
void paintFileIcon(HDC dc, const RECT& box, FileKind kind) {
    const int side = std::min(box.right - box.left, box.bottom - box.top);
    if (side <= 0) return;
    if (!ui::gdiplusAvailable()) {
        ui::fillRoundRect(dc, box, std::max(1, side / 5), fileKindColor(kind));
        return;
    }
    const float unit = static_cast<float>(side) / 16.0f;
    const float x0 =
        static_cast<float>(box.left) + static_cast<float>((box.right - box.left) - side) / 2.0f;
    const float y0 =
        static_cast<float>(box.top) + static_cast<float>((box.bottom - box.top) - side) / 2.0f;
    auto px = [&](float x) { return x0 + x * unit; };
    auto py = [&](float y) { return y0 + y * unit; };
    auto at = [&](float x, float y) { return Gdiplus::PointF(px(x), py(y)); };
    auto boxOf = [&](float l, float t, float r, float b) {
        return RECT{static_cast<int>(px(l) + 0.5f), static_cast<int>(py(t) + 0.5f),
                    static_cast<int>(px(r) + 0.5f), static_cast<int>(py(b) + 0.5f)};
    };
    auto corner = [&](float radius) {
        return std::max(1, static_cast<int>(radius * unit + 0.5f));
    };

    const std::uint32_t color = fileKindColor(kind);
    // 16px 下细节是奢侈品：纸张直接铺满类型色，符号用「挖」出来的深色，
    // 这样即使只有十几个像素，也能一眼看出颜色和轮廓。
    const std::uint32_t pageFill = ui::mix(color, ui::bgPanel, 0.05);
    const std::uint32_t foldFill = ui::mix(color, 0xFFFFFF, 0.45);
    const std::uint32_t ink = ui::mix(color, ui::bgApp, 0.78);
    const std::uint32_t tintFill = ui::mix(color, ui::bgPanel, 0.28);
    const float thin = 1.15f * unit;
    const float thick = 1.45f * unit;

    if (kind == FileKind::Folder) {
        // 文件夹：上面一小块「后背」+ 下面一本「书」
        ui::fillRoundRect(dc, boxOf(2.4f, 3.4f, 8.2f, 6.8f), corner(0.9f), tintFill);
        ui::fillRoundRect(dc, boxOf(2.0f, 5.2f, 14.0f, 13.2f), corner(1.5f), color);
        return;
    }

    // 纸张：比 16x16 略瘦一点（约 0.77 的宽高比），四角圆一点点就行
    const float pageL = 2.6f, pageT = 1.0f, pageR = 13.4f, pageB = 15.0f;
    const float foldSize = 4.4f;
    Gdiplus::GraphicsPath pagePath;
    addPagePath(pagePath, px(pageL), py(pageT), px(pageR), py(pageB), foldSize * unit, 1.1f * unit);
    fillGraphicsPath(dc, pagePath, pageFill);
    // 折角本身：稍亮一档，形成层次
    ui::fillPoints(dc, {at(pageR - foldSize, pageT), at(pageR, pageT + foldSize),
                    at(pageR - foldSize, pageT + foldSize)},
               foldFill);

    switch (kind) {
        case FileKind::Code:
            // "< >"：两个尖括号各留一口气，别在中线粘成一个 X
            ui::strokePoints(dc, {at(6.2f, 6.4f), at(4.6f, 9.0f), at(6.2f, 11.6f)}, thick, ink);
            ui::strokePoints(dc, {at(9.4f, 6.4f), at(11.0f, 9.0f), at(9.4f, 11.6f)}, thick, ink);
            break;
        case FileKind::Exec:
            ui::strokePoints(dc, {at(5.0f, 5.8f), at(7.6f, 9.0f), at(5.0f, 12.2f)}, thick, ink);
            ui::strokePoints(dc, {at(8.6f, 12.2f), at(11.2f, 12.2f)}, thick, ink);
            break;
        case FileKind::Link:
            ui::strokePoints(dc, {at(5.2f, 12.0f), at(10.2f, 6.6f)}, thick, ink);
            ui::strokePoints(dc, {at(6.8f, 6.0f), at(10.6f, 6.0f), at(10.6f, 9.8f)}, thick, ink);
            break;
        case FileKind::Image:
            // 相框 + 挖出太阳和山：直接画太阳+山会被看成「人像」，加个框就稳了
            ui::fillRoundRect(dc, boxOf(4.0f, 5.4f, 12.0f, 13.2f), corner(0.9f), ink);
            ui::fillCircle(dc, static_cast<int>(px(6.9f) + 0.5f), static_cast<int>(py(7.9f) + 0.5f),
                       corner(1.05f), pageFill);
            ui::fillPoints(dc, {at(4.6f, 12.6f), at(7.4f, 9.6f), at(9.6f, 12.6f)}, pageFill);
            ui::fillPoints(dc, {at(9.0f, 12.6f), at(10.6f, 10.4f), at(11.8f, 12.6f)}, pageFill);
            break;
        case FileKind::Video:
            ui::fillPoints(dc, {at(5.8f, 5.8f), at(5.8f, 12.0f), at(11.2f, 8.9f)}, ink);
            break;
        case FileKind::Audio:
            ui::fillCircle(dc, static_cast<int>(px(6.6f) + 0.5f), static_cast<int>(py(10.8f) + 0.5f),
                       corner(1.7f), ink);
            ui::strokePoints(dc, {at(8.3f, 10.8f), at(8.3f, 5.8f), at(11.2f, 6.8f)}, thin, ink);
            break;
        case FileKind::Archive:
            // 包裹：箱体 + 一道「胶带」把页面色挖出来
            ui::fillRoundRect(dc, boxOf(4.4f, 5.2f, 11.6f, 13.0f), corner(0.8f), ink);
            ui::strokePoints(dc, {at(4.6f, 7.9f), at(11.4f, 7.9f)}, 1.3f * unit, pageFill);
            ui::strokePoints(dc, {at(8.0f, 5.4f), at(8.0f, 12.8f)}, 1.3f * unit, pageFill);
            break;
        case FileKind::Data:
            // 三根柱子：一眼就是「数据/统计」
            ui::fillRoundRect(dc, boxOf(4.9f, 9.6f, 6.3f, 12.8f), corner(0.5f), ink);
            ui::fillRoundRect(dc, boxOf(7.2f, 7.4f, 8.6f, 12.8f), corner(0.5f), ink);
            ui::fillRoundRect(dc, boxOf(9.5f, 5.2f, 10.9f, 12.8f), corner(0.5f), ink);
            break;
        case FileKind::Pdf:
            ui::strokePoints(dc, {at(4.8f, 5.8f), at(8.6f, 5.8f)}, thin, ink);
            ui::strokePoints(dc, {at(4.8f, 8.2f), at(11.2f, 8.2f)}, thin, ink);
            ui::fillRoundRect(dc, boxOf(4.8f, 10.2f, 11.2f, 12.9f), corner(0.7f), ink);
            break;
        case FileKind::Doc:
            ui::strokePoints(dc, {at(4.8f, 6.2f), at(11.2f, 6.2f)}, thin, ink);
            ui::strokePoints(dc, {at(4.8f, 8.7f), at(11.2f, 8.7f)}, thin, ink);
            ui::strokePoints(dc, {at(4.8f, 11.2f), at(11.2f, 11.2f)}, thin, ink);
            ui::strokePoints(dc, {at(4.8f, 13.6f), at(8.4f, 13.6f)}, thin, ink);
            break;
        case FileKind::Other:
        default:
            // 不认识的类型：三点省略号，配合「其它」的灰
            ui::fillCircle(dc, static_cast<int>(px(5.7f) + 0.5f), static_cast<int>(py(9.4f) + 0.5f),
                       corner(1.0f), ink);
            ui::fillCircle(dc, static_cast<int>(px(8.0f) + 0.5f), static_cast<int>(py(9.4f) + 0.5f),
                       corner(1.0f), ink);
            ui::fillCircle(dc, static_cast<int>(px(10.3f) + 0.5f), static_cast<int>(py(9.4f) + 0.5f),
                       corner(1.0f), ink);
            break;
    }
}

}  // namespace rshell::icons

#endif  // _WIN32

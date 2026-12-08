// ui_fonts.h - 字体创建、整套字体与字形回退
//
// 主窗口、AI 面板、AI 标签页、离屏预览以前各自写一遍「填 LOGFONTW +
// CreateFontIndirectW」和「从现有字体复制一份改字号」，四份写法还各不相同
// （有的强制加粗、有的设 CLEARTYPE_QUALITY、有的不设）。这里统一成同一套函数。
//
// 整套字体（终端等宽 + 界面四档）和「主字体缺字时挑哪份回退字体」也归这里：
// 字体重建、字形覆盖表与挑字结果缓存都由本模块持有，宿主只借句柄去画画。
#pragma once

#ifdef _WIN32

#include <windows.h>

#include <cstdint>
#include <string>

namespace rshell::ui {

// 按像素字号新建字体。lfHeight 取负值（按字符高度算，不含 internal leading）。
// mono = true 时固定字宽 + FF_MODERN（终端对齐靠它）；界面字体用 false。
HFONT makeFont(int pixelSize, int weight, const wchar_t* face, bool mono = false);

// 从现有字体复制一份：字号按 scale 缩放，字重/斜体可选改。
// weight < 0 表示沿用原字重；base 为空返回 nullptr。
// 质量、字符集等其余属性一律继承原字体，避免各处自己决定要不要 CLEARTYPE。
HFONT cloneFont(HFONT base, double scale, int weight = -1, bool italic = false);

// 字体是否真的装在系统里。
// 不能用 GetTextFaceW 比名字：中文系统上会返回本地化名（Microsoft YaHei -> 微软雅黑），
// 直接比较会把明明存在的字体误判成缺失。EnumFontFamiliesEx 走字体映射，能吃别名。
bool faceAvailable(HDC dc, const wchar_t* face);

// 界面与终端共用的一整套字体。字体重建时整体换掉。
struct FontSet {
    HFONT mono = nullptr;      // 终端主字体：固定字宽，列对齐靠它
    HFONT monoBold = nullptr;
    HFONT ui = nullptr;        // 界面正文
    HFONT uiBold = nullptr;
    HFONT title = nullptr;
    HFONT tiny = nullptr;
};

// 由终端主字体量出来的网格尺寸，以及界面字体的行高。
struct FontMetrics {
    int cellW = 8;
    int cellH = 18;
    int ascent = 14;
    int uiTextH = 16;  // 单行输入框按它做垂直居中
};

// 重建整套字体（先释放上一套），回退链与字形缓存一并清空。
// probe 只用来量文字尺寸；返回的句柄仍由本模块持有，退出前调 releaseFonts()。
FontSet createFontSet(HWND probe, int fontSize, FontMetrics& metrics);

void releaseFonts();

// 给一个码点挑一个真画得出它的字体：主字体 → 回退链 → 兜底主字体。
// 结果按 (码点, 粗体) 缓存；终端绘制每帧都会调。
HFONT fontForChar(HDC dc, char32_t ch, bool bold);

// 字体实际生效的字面名（诊断用）。
std::wstring faceOfFont(HDC dc, HFONT font);

}  // namespace rshell::ui

#endif  // _WIN32

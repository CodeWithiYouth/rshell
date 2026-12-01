// ui_fonts.h - 字体创建与字体探测
//
// 主窗口、AI 面板、AI 标签页、离屏预览以前各自写一遍「填 LOGFONTW +
// CreateFontIndirectW」和「从现有字体复制一份改字号」，四份写法还各不相同
// （有的强制加粗、有的设 CLEARTYPE_QUALITY、有的不设）。这里统一成两个函数。
#pragma once

#ifdef _WIN32

#include <windows.h>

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

}  // namespace rshell::ui

#endif  // _WIN32

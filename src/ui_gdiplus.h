// ui_gdiplus.h - GUI 侧直接用 GDI+ 画矢量图形时共用的样板
//
// ui_gdi.h 把 GDI+ 藏在实现后面（调用方只需要圆角矩形、圆点）。但文件图标、
// 卡片描边这类地方要自己组 GraphicsPath / Pen，绕不开 GDI+ 类型。
// 这里只共享那几行样板：颜色转换、抗锯齿设置、以及 COM 头文件的引入顺序
// （gdiplus.h 依赖 objidl.h，而 windows.h 在 WIN32_LEAN_AND_MEAN 下不包含它）。
#pragma once

#ifdef _WIN32

#include <objidl.h>
#include <ole2.h>
#include <gdiplus.h>

#include <cstdint>

#include "ui_gdi.h"

namespace rshell::ui {

// 0xRRGGBB -> GDI+ Color（与 toColorRef 同一个约定）
inline Gdiplus::Color gpColor(std::uint32_t c, int alpha = 255) {
    return Gdiplus::Color(static_cast<BYTE>(alpha), static_cast<BYTE>((c >> 16) & 0xFF),
                          static_cast<BYTE>((c >> 8) & 0xFF), static_cast<BYTE>(c & 0xFF));
}

// 每个 Graphics 都要设一遍，漏一次就是硬边
inline void antiAlias(Gdiplus::Graphics& g) {
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
}

}  // namespace rshell::ui

#endif  // _WIN32

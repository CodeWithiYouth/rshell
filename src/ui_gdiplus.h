// ui_gdiplus.h - GUI 侧直接用 GDI+ 画矢量图形时共用的样板
//
// ui_gdi.h 把 GDI+ 藏在实现后面（调用方只需要圆角矩形、圆点）。但文件图标、
// 卡片描边这类地方要自己组 GraphicsPath / Pen，绕不开 GDI+ 类型。
// 这里共享的是样板加两个矢量笔画：颜色转换、抗锯齿设置、圆头折线 strokePoints() 与
// 圆角填充多边形 fillPoints()（文件图标和 AI 星芒用的是同一对），以及 COM 头文件的引入
// 顺序（gdiplus.h 依赖 objidl.h，而 windows.h 在 WIN32_LEAN_AND_MEAN 下不包含它）。
// 别在自己文件里直接 #include <gdiplus.h>：漏了 objidl.h 整套 GDI+ 都解析失败。
#pragma once

#ifdef _WIN32

#include <objidl.h>
#include <ole2.h>
#include <gdiplus.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "ui_gdi.h"
#include "ui_theme.h"  // toColorRef：纯 GDI 兜底路径要换算成 COLORREF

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

// 圆头折线：图标里的所有笔画都靠它（圆头比方头更像手绘，小尺寸也更实）。
// GDI+ 不可用时退回普通 GDI 笔画，宽度四舍五入到整像素。
inline void strokePoints(HDC dc, const std::vector<Gdiplus::PointF>& points, float width,
                         std::uint32_t color) {
    if (points.size() < 2 || width <= 0.0f) return;
    if (!gdiplusAvailable()) {
        HPEN pen = CreatePen(PS_SOLID, std::max(1, static_cast<int>(width + 0.5f)),
                             toColorRef(color));
        HGDIOBJ oldPen = SelectObject(dc, pen);
        MoveToEx(dc, static_cast<int>(points[0].X), static_cast<int>(points[0].Y), nullptr);
        for (std::size_t i = 1; i < points.size(); ++i) {
            LineTo(dc, static_cast<int>(points[i].X), static_cast<int>(points[i].Y));
        }
        SelectObject(dc, oldPen);
        DeleteObject(pen);
        return;
    }
    Gdiplus::Graphics g(dc);
    antiAlias(g);
    Gdiplus::Pen pen(gpColor(color), width);
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    pen.SetLineJoin(Gdiplus::LineJoinRound);
    g.DrawLines(&pen, points.data(), static_cast<INT>(points.size()));
}

// 圆角填充多边形：星芒、折角纸张这类自绘形状用它，别自己拼 Polygon
inline void fillPoints(HDC dc, const std::vector<Gdiplus::PointF>& points, std::uint32_t color) {
    if (points.size() < 3) return;
    if (!gdiplusAvailable()) {
        HBRUSH brush = CreateSolidBrush(toColorRef(color));
        HGDIOBJ oldBrush = SelectObject(dc, brush);
        HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
        std::vector<POINT> pts;
        pts.reserve(points.size());
        for (const auto& p : points) {
            pts.push_back(POINT{static_cast<LONG>(p.X), static_cast<LONG>(p.Y)});
        }
        Polygon(dc, pts.data(), static_cast<int>(pts.size()));
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBrush);
        DeleteObject(brush);
        return;
    }
    Gdiplus::Graphics g(dc);
    antiAlias(g);
    Gdiplus::SolidBrush brush(gpColor(color));
    g.FillPolygon(&brush, points.data(), static_cast<INT>(points.size()));
}

}  // namespace rshell::ui

#endif  // _WIN32

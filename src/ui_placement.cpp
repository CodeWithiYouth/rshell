// ui_placement.cpp - 窗口几何的保存与还原（对外语义见 ui_placement.h）
#include "ui_placement.h"

#ifdef _WIN32

#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <exception>
#include <string>
#include <vector>

#include "ini.h"
#include "ui_metrics.h"
#include "util.h"      // parseBoolFlag
#include "win_compat.h"  // systemDpi：没有 GetDpiForMonitor 的旧系统退回这里

namespace rshell::placement {

int minTrackWidth() { return dp(760); }
int minTrackHeight() { return dp(460); }
int defaultWidth() { return dp(1120); }
int defaultHeight() { return dp(720); }

namespace {

// 取显示器 DPI：Win8.1+ 才有 GetDpiForMonitor，旧系统退回系统 DPI
UINT monitorDpi(HMONITOR monitor) {
    using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    static const GetDpiForMonitorFn getDpiForMonitor = [] {
        const HMODULE shcore = LoadLibraryW(L"Shcore.dll");
        return shcore ? reinterpret_cast<GetDpiForMonitorFn>(
                            GetProcAddress(shcore, "GetDpiForMonitor"))
                      : nullptr;
    }();
    UINT dpiX = 0, dpiY = 0;
    // 0 = MDT_EFFECTIVE_DPI
    if (getDpiForMonitor && SUCCEEDED(getDpiForMonitor(monitor, 0, &dpiX, &dpiY)) && dpiX > 0)
        return dpiX;
    return wincompat::systemDpi();
}

}  // namespace

bool parseGeometry(const std::string& raw, Saved& out) {
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (true) {
        const std::size_t comma = raw.find(',', start);
        parts.push_back(trim(raw.substr(start, comma == std::string::npos ? std::string::npos
                                                                         : comma - start)));
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    if (parts.size() != 4) return false;
    int values[4]{};
    for (int i = 0; i < 4; ++i) {
        if (parts[i].empty()) return false;
        try {
            std::size_t used = 0;
            values[i] = std::stoi(parts[i], &used);
            if (used != parts[i].size()) return false;
        } catch (const std::exception&) {
            return false;
        }
    }
    if (values[2] <= 0 || values[3] <= 0) return false;
    out.valid = true;
    out.pos = POINT{values[0], values[1]};
    out.size = SIZE{values[2], values[3]};
    return true;
}

void remember(HWND window, Saved& out) {
    // 窗口已经没了（退出路上）就别改：留着上一次读到的那份
    if (!window || !IsWindow(window)) return;
    WINDOWPLACEMENT placement{};
    placement.length = sizeof(placement);
    if (!GetWindowPlacement(window, &placement)) return;
    RECT normal{};
    // 普通窗口直接用屏幕坐标；最大化 / 最小化时当前矩形不是还原后的位置，
    // 这时取 rcNormalPosition（取消最大化后回到这里）
    if (IsZoomed(window) || IsIconic(window)) normal = placement.rcNormalPosition;
    else GetWindowRect(window, &normal);
    const int width = normal.right - normal.left;
    const int height = normal.bottom - normal.top;
    if (width <= 0 || height <= 0) return;
    // 尺寸换算成 96dpi 逻辑像素：换显示器 / 换缩放后按目标显示器的 DPI 重新折算
    const int dpi = uiDpi() > 0 ? uiDpi() : 96;
    out.valid = true;
    out.pos = POINT{normal.left, normal.top};
    out.size = SIZE{MulDiv(width, 96, dpi), MulDiv(height, 96, dpi)};
    // 最小化时 showCmd 是 SW_SHOWMINIMIZED，原本是否最大化看 WPF_RESTORETOMAXIMIZED
    out.maximized =
        placement.showCmd == SW_SHOWMAXIMIZED || (placement.flags & WPF_RESTORETOMAXIMIZED) != 0;
}

bool resolve(const Saved& saved, RECT& rect) {
    if (!saved.valid || saved.size.cx <= 0 || saved.size.cy <= 0) return false;
    // 先用保存的位置找显示器，再按这块显示器的当前 DPI 折算尺寸，
    // 换过缩放比例后窗口的视觉大小仍然接近上次。
    RECT probe{saved.pos.x, saved.pos.y, saved.pos.x + saved.size.cx,
               saved.pos.y + saved.size.cy};
    HMONITOR monitor = MonitorFromRect(&probe, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!monitor || !GetMonitorInfoW(monitor, &info)) return false;

    const int dpi = static_cast<int>(monitorDpi(monitor));
    int width = MulDiv(saved.size.cx, dpi, 96);
    int height = MulDiv(saved.size.cy, dpi, 96);
    if (width <= 0 || height <= 0) return false;
    // 和 WM_GETMINMAXINFO 的最小尺寸保持一致，损坏 / 过小的旧值不会还原成没法操作的窗口
    width = std::max(width, minTrackWidth());
    height = std::max(height, minTrackHeight());

    const RECT want{saved.pos.x, saved.pos.y, saved.pos.x + width, saved.pos.y + height};
    RECT visible{};
    if (!IntersectRect(&visible, &want, &info.rcWork)) return false;
    // 只露出一条边不算恢复成功，至少能看到一小块标题栏
    if (visible.right - visible.left < dp(80) || visible.bottom - visible.top < dp(40))
        return false;

    // 尺寸不超过工作区，位置往工作区内收，避免标题栏跑到屏幕外
    const RECT& work = info.rcWork;
    width = std::min(width, static_cast<int>(work.right - work.left));
    height = std::min(height, static_cast<int>(work.bottom - work.top));
    const int minVisibleX = std::min(dp(120), width);
    const int minVisibleY = std::min(dp(40), height);
    int lowLeft = static_cast<int>(work.left) - width + minVisibleX;
    const int highLeft = static_cast<int>(work.right) - minVisibleX;
    if (lowLeft > highLeft) lowLeft = highLeft;
    const int left = std::clamp(static_cast<int>(saved.pos.x), lowLeft, highLeft);
    const int lowTop = static_cast<int>(work.top);
    const int highTop = std::max(lowTop, static_cast<int>(work.bottom) - minVisibleY);
    const int top = std::clamp(static_cast<int>(saved.pos.y), lowTop, highTop);
    rect = RECT{left, top, left + width, top + height};
    return true;
}

void load(const std::string& iniPath, Saved& out, bool ignoreFile) {
    // 启动建窗口前读一次：位置要在 CreateWindowExW 之前交给系统，
    // 窗口尺寸也要按保存的显示器 DPI 还原，不能等 WM_CREATE。
    if (ignoreFile) return;
    const IniDoc doc = IniDoc::fromFile(iniPath);
    for (const IniEntry& entry : doc.entries()) {
        if (entry.key == "window") parseGeometry(entry.value, out);
        else if (entry.key == "windowmax") out.maximized = parseBoolFlag(entry.value, false);
    }
}

void appendIni(const Saved& saved, IniWriter& out) {
    // 位置为物理像素，尺寸为 96dpi 逻辑像素；读取时按目标显示器 DPI 折算
    if (!saved.valid) return;
    out.entry("window", std::to_string(saved.pos.x) + "," + std::to_string(saved.pos.y) + "," +
                            std::to_string(saved.size.cx) + "," + std::to_string(saved.size.cy));
    out.flag("windowmax", saved.maximized);
}

}  // namespace rshell::placement

#endif  // _WIN32

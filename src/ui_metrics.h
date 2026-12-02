// ui_metrics.h - 界面尺寸基准：DPI、dp()、显示器工作区
//
// DPI 原先存在 App 里，于是「按当前 DPI 缩放」只有 gui_main 能算：对话框层、菜单层
// 想算个尺寸就得回头抓 app 状态。这里把它单独拿出来，谁都能算，写的人只有一个入口。
#pragma once

#ifdef _WIN32

#include <windows.h>

#include "ui_gdi.h"

namespace rshell {

inline int& uiDpiSlot() {
    // 0 = 还没从窗口/监视器问到过。dp() 不会因此算出 0 尺寸（scaleDpi 按 96 兜底），
    // 但「还没问过」这个状态得留着，启动时才知道要不要先用系统 DPI。
    static int dpi = 0;
    return dpi;
}

// 唯一的写入口：非正数一律忽略，免得 dp() 算出 0 宽高
inline void setUiDpi(int dpi) {
    if (dpi > 0) uiDpiSlot() = dpi;
}

inline int uiDpi() { return uiDpiSlot(); }

// 逻辑像素 -> 当前 DPI 下的像素（缩放算法在 ui_gdi.h，终端和 AI 面板共用同一份）
inline int dp(int value) { return ui::scaleDpi(value, uiDpiSlot()); }

// 某个屏幕点所在显示器的工作区；拿不到监视器时退回整块屏幕
inline RECT workAreaAt(POINT pt) {
    MONITORINFO info{sizeof(MONITORINFO)};
    if (GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &info)) return info.rcWork;
    return RECT{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
}

}  // namespace rshell

#endif  // _WIN32

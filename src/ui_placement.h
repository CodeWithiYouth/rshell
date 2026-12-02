// ui_placement.h - 窗口几何：最小 / 默认尺寸，以及「上次关闭时在哪里」的保存与还原
//
// 上次的位置和尺寸写在 ui.ini 的 window / windowmax 两行里：
//   - 位置按物理像素存（虚拟屏幕坐标）：换缩放比例后不会漂；
//   - 尺寸按 96dpi 逻辑像素存：还原时按目标显示器的当前 DPI 重新折算，视觉大小接近上次；
//   - 上次的位置已经不在任何屏幕上（拔掉显示器、分辨率变小）时 resolve() 返回 false，
//     调用方回退到默认位置和尺寸。
//
// 最小尺寸和默认尺寸也放在这里：WM_GETMINMAXINFO、启动时的初始尺寸和还原旧几何都得用
// 同一个下限，否则「还原一个过时的小尺寸」和「不让窗口缩到没法操作」就成了两套规矩。
//
// 这一层不认 App，也不管 ui.ini 住在哪儿：路径、窗口句柄和「别碰用户真实布局」那个开关
// 全按参数交进来。
#pragma once

#ifdef _WIN32

#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "ini.h"  // IniWriter：往 ui.ini 里追加那两行

namespace rshell::placement {

// 主窗口最小尺寸 / 默认尺寸（96dpi 逻辑像素，取出来时已经按当前 DPI 换算）
int minTrackWidth();
int minTrackHeight();
int defaultWidth();
int defaultHeight();

// 上次关闭时的几何：位置用物理像素，尺寸用 96dpi 逻辑像素
struct Saved {
    bool valid = false;
    POINT pos{};
    SIZE size{};
    bool maximized = false;
};

// 解析 "left,top,width,height"（ui.ini 里那一行）。少一项、混进非数字、尺寸 <= 0 都算不对
bool parseGeometry(const std::string& raw, Saved& out);

// 从活着的窗口抓一份。最大化 / 最小化时取还原矩形，
// 所以下次取消最大化能回到最大化之前的大小。
void remember(HWND window, Saved& out);

// 保存的几何 -> 物理矩形：按所在显示器的当前 DPI 折算尺寸，按最小尺寸夹一遍，
// 并保证至少露出一小块标题栏。返回 false 表示该退回默认位置和尺寸。
bool resolve(const Saved& saved, RECT& rect);

// 从 ui.ini 读 window / windowmax。ignoreFile = 回归测试里不碰用户真实的布局文件
void load(const std::string& iniPath, Saved& out, bool ignoreFile = false);

// 写回那两行。valid 为 false 时什么都不写；其余键的顺序仍由调用方掌握。
void appendIni(const Saved& saved, IniWriter& out);

}  // namespace rshell::placement

#endif  // _WIN32

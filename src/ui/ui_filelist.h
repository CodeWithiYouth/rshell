// ui_filelist.h - 远端文件列表：一行多高、能滚到哪、点中了哪一行，以及整块画出来
//
// 列表数据（条目、选中、悬停、滚动位置）在宿主那边，绘制要用的连接状态和文案也逐次交
// 进来；这一层只认「这些条目、这个状态、这个客户区」，画成一个 DC。什么时候刷新、
// 拖放上传、右键菜单、双击打开、编辑回传仍归 gui_main.cpp。
//
// 这一层不认 App：字体、连接状态、错误文案都是参数，不在这里缓存。
#pragma once

#ifdef _WIN32

#include <windows.h>

#include <string>
#include <vector>

#include "remote_fs.h"  // RemoteEntry

namespace rshell::filelistui {

struct Fonts {
    HFONT ui = nullptr;
    HFONT uiBold = nullptr;
    HFONT tiny = nullptr;
};

// 这次要画的条目和视口
struct View {
    const std::vector<RemoteEntry>* entries = nullptr;
    int selected = -1;
    int hover = -1;
    int scroll = 0;
};

// 一次绘制要用的全部外部状态。空列表下显示哪句文案全看这几样：
// 通道可用就是列表，不可用就按「重试中 / 失败 / 连接中 / 未连接」分情况说。
struct State {
    View view;
    Fonts fonts;
    bool accepting = false;       // 文件通道可用（能列目录、能操作）
    bool loading = false;         // 列目录请求还在路上
    bool failed = false;          // 独立文件连接失败
    bool recoveryPending = false; // 正在自动重试
    bool connecting = false;      // 终端正在连接
    bool shellRunning = false;
    std::string error;            // 连接 / 列目录失败原因，UTF-8（空 = 没有）
};

int itemHeight();  // 一行多高（随 DPI 变）
int padding();     // 列表上下留白

// 客户区尺寸从 hwnd 量。窗口还没建好、或者条目表为空时，各自退化成 0 / -1。
int maxScroll(const View& view, HWND hwnd);
int indexAt(const View& view, HWND hwnd, int x, int y);
int ensureVisible(const View& view, int index, HWND hwnd);  // 返回滚过去之后的位置

// 目录刷新后按名字把选中找回来（同名的条目还在就接着选它）；名字为空或已经
// 不在了返回 -1。
int findByName(const std::vector<RemoteEntry>& entries, const std::string& name);

// 连接失败时面板底部那颗「重试文件连接」；右不比左大 = 不该画。
// 纯几何版本从客户区矩形算；带 hwnd 的版本只是替你先量好尺寸。
RECT retryButton(const State& state, const RECT& rc);
RECT retryButton(const State& state, HWND hwnd);

// 画满整块客户区：自己 BeginPaint / EndPaint，自己双缓冲
void paint(HWND hwnd, const State& state);

}  // namespace rshell::filelistui

#endif  // _WIN32
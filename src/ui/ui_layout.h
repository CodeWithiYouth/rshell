// ui_layout.h - 主窗口布局规划：每块面板分多少地方
//
// 主窗口里有六类住户（标题栏、标签条、文件侧栏、终端、AI 面板、状态栏），
// 各分多宽、摆在哪、侧栏放哪几个按钮，都在这里算成一份完整的矩形与按钮清单。
// 这一层不认 App：只收宿主抄好的客户区和一组状态旗标（折叠、记住的宽度、
// AI 停靠/全屏、传输面板高度、窗口存在性），ShowWindow / MoveWindow / 字段
// 写回仍是宿主的事。
#pragma once

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <vector>

namespace rshell::layoutui {

// 一个自绘按钮：id 由宿主交进来（这一层不认菜单编号），
// primary = 侧栏主行动按钮，secondary = 普通小按钮。
struct ButtonSpec {
    int id = 0;
    RECT rc{};
    bool primary = false;
    bool secondary = false;
};

struct State {
    RECT client{};
    bool fsCollapsed = false;
    int sidebarWanted = 0;   // 用户拖过分隔条记住的宽度；0 = 自动
    int aiDockWanted = 0;
    bool aiOpen = false;
    bool aiFull = false;
    bool aiTabAlive = false;
    int transfersPanelH = 0;  // 展开的传输列表占多高（0 = 内容区不让位）
    int uiTextH = 0;          // 路径条文字高度（编辑框垂直居中用）
    bool hasPathEdit = false;
    bool hasSearchEdit = false;
    bool searchOpen = false;
    bool shellRunning = false;
    bool connecting = false;
    bool hasSession = false;
    bool hasTerm = false;  // 重连按钮原来只在终端窗口存在时才登记
    int idFsToggle = 0;  // 五个按钮 id 由宿主交进来
    int idFsAction = 0;
    int idFsUp = 0;
    int idFsRefresh = 0;
    int idReconnect = 0;
};

struct Plan {
    bool tooSmall = false;  // 内容区不足 dp(110) 高：宿主应就此放弃本次布局
    int titleH = 0;
    int statusH = 0;
    RECT tabsRect{};
    int contentTop = 0;
    int contentBottom = 0;
    bool aiFullScreen = false;
    RECT aiRect{};
    int aiWidth = 0;  // 停靠模式实际用的 AI 宽度（0 = 未停靠）
    int sidebarW = 0;
    RECT listRect{};
    RECT fsPathRect{};
    RECT pathEditRect{};
    RECT fsSplitter{};
    RECT aiSplitter{};
    RECT searchBox{};
    RECT searchPrev{};
    RECT searchNext{};
    RECT searchClose{};
    RECT searchEditRect{};
    RECT termRect{};
    int termHeaderH = 0;
    std::vector<ButtonSpec> buttons;
};

Plan planLayout(const State& s);

}  // namespace rshell::layoutui

#endif  // _WIN32
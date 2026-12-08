// ui_session_tabs.h - 顶部会话标签条：布局、命中与绘制
//
// 标签条的几何（可见几颗、每颗在哪、溢出时前后箭头与「＋」的位置）、命中
// （点到哪颗、是不是点在关闭角）和整条绘制都归这里。
//
// 这一层不认 App：标签数量、滚动起点、每颗可见标签的文案与连接状态、字体都
// 逐次交进来。关闭 / 切换 / 新建标签的策略（先确认传输、交换 SessionState、
// 恢复焦点）留在 gui_main.cpp。
#pragma once

#ifdef _WIN32

#include <windows.h>

#include <cstddef>
#include <string>
#include <vector>

namespace rshell::tabsui {

// 一颗可见标签的显示状态。文案由宿主转成宽字符（空 = 「新标签」）。
struct Tab {
    std::wstring label;
    bool active = false;
    bool connecting = false;
    bool running = false;
    bool error = false;
    bool unread = false;
};

struct State {
    int width = 0;        // 客户区宽度
    int titleH = 0;       // 标题栏高度：标签条贴它的下沿
    int count = 0;        // 标签总数（算可见容量与溢出）
    int firstVisible = 0; // 第一颗可见标签的下标
    const std::vector<Tab>* visible = nullptr;  // 从 firstVisible 开始的可见标签
    HFONT font = nullptr, boldFont = nullptr;
    POINT mouse{-1, -1};  // 客户区坐标：hover 用
};

struct Layout {
    std::vector<RECT> items;
    RECT previous{}, next{}, add{};
    int capacity = 1;
};

Layout layout(const State& state);
RECT stripRect(int width, int titleH);  // 标签条整块：宿主做命中门禁与重绘

// 点到哪颗标签（绝对下标）；-1 = 没命中。close 返回是否点在关闭角。
int hit(const Layout& layout, int firstVisible, POINT pt, bool* close = nullptr);

// 保证活动标签落在 [firstVisible, firstVisible + capacity) 内，返回夹紧后的起点。
int ensureVisible(int firstVisible, int active, int count, int capacity);

// 按方向循环切标签（回绕）：返回目标下标。
int cycleIndex(int active, int direction, int count);

// 标签条空白处的点击落在谁头上：加号 / 前一页 / 后一页 / 空。
// firstVisible 带回夹取后的滚动起点（前后箭头一次只走一格）。
enum class Nav { None, Add, Previous, Next };
struct NavHit {
    Nav kind = Nav::None;
    int firstVisible = 0;
};
NavHit navHit(POINT pt, const Layout& layout, int count, int firstVisible);

void paint(HDC dc, const State& state);

}  // namespace rshell::tabsui

#endif  // _WIN32

// ui_menu.h - 自绘弹出菜单
//
// 系统 TrackPopupMenu 在暗色窗口上会跟随系统浅色主题：菜单被画成一条几乎没有内容的
// 细线（背景白、文字又按暗色取色），既看不清也没法点。这里用自绘弹出窗口实现同样的
// 交互：hover 高亮、右对齐快捷键、上下键/回车/Esc、点空白或失焦关闭。
// 标题栏 ☰ 主菜单、文件区右键菜单、状态卡菜单共用这一份实现。
//
// 二级菜单（Item::children 非空）用另一个同级弹窗画，父窗口始终持有焦点：
// 鼠标悬停即展开，→ 进入子菜单、← 收起，Esc 先收子菜单再关整个菜单。
//
// 这一层不认 App：字体和进程实例来自 dlg::style()（ui_dialog.h），尺寸走 ui_metrics.h
// 的 dp()，圆角和窗口类注册用 dlg 的那套机制。菜单里放什么项、点中了执行什么，
// 仍然归各个界面自己（buildMainMenu、文件区右键菜单……）。
#pragma once

#ifdef _WIN32

#include <windows.h>

#include <string>
#include <vector>

namespace rshell::popup {

struct Item {
    int id = 0;
    std::wstring text;
    std::wstring shortcut;
    bool separator = false;
    bool danger = false;
    bool enabled = true;
    // 非空 = 二级菜单：这一行只负责展开，本身不执行命令（id 通常为 0）
    std::vector<Item> children;
};

struct State {
    HWND hwnd = nullptr;
    std::vector<Item> items;
    int hover = -1;
    int result = 0;
    bool done = false;
    // 当前展开的二级菜单
    HWND child = nullptr;
    std::vector<Item> childItems;
    int openIndex = -1;    // 展开的是父级第几项
    int childHover = -1;
    int suppressed = -1;   // 被 ← 收起的项：鼠标还停在上面时不自动再展开
};

// 同一时刻只会有一个菜单开着，父子两级共用这一份状态。run() 期间由本层维护；
// 公开的代价很小，换来的好处是布局回归测试能直接构造一个菜单状态而不必真的弹窗。
extern State g_popup;

// 菜单宽度：文字 + 右侧（快捷键/子菜单箭头）一列，父子两级用同一套规则
int menuWidth(HDC dc, const std::vector<Item>& items);
int contentHeight(const std::vector<Item>& items);
// 第 index 项的矩形（相对弹出窗口客户区）
RECT itemRect(const std::vector<Item>& items, const RECT& client, int index);
int hitItem(const std::vector<Item>& items, HWND hwnd, POINT pt);
// 二级菜单打开时，hitParentItem 连左右内边距一起算进当前项，否则划不进子菜单
int hitParentItem(const std::vector<Item>& items, HWND hwnd, POINT pt);

// 在 owner 的 screenPt（屏幕坐标）处弹出菜单，返回被点中的 id（0 表示取消）
int run(HWND owner, POINT screenPt, const std::vector<Item>& items);

}  // namespace rshell::popup

#endif  // _WIN32

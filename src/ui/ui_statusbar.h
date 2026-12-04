// ui_statusbar.h - 状态栏：左侧连接状态、中间提示 / 指标、右侧按钮与传输入口，以及悬停详情窗
//
// 状态栏的文案（连接状态、远端指标、终端参数）、各块的几何（谁在哪、
// 收起 / 重连按钮的位置）、整条绘制和悬停详情弹窗都归这里；弹窗窗口由本模块
// 创建并持有，宿主只交实例句柄和锚点。
//
// 这一层不认 App：状态栏高度、连接与文件通道状态、提示是否到期、动画颜色、
// 传输面板都逐次交进来。提示过期、什么时候收弹窗、重连按钮点了做什么仍是
// 策略，留在 gui_main.cpp。
#pragma once

#ifdef _WIN32

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <string>

#include "remote_fs.h"       // RemoteStats
#include "ui_transfers.h"    // 传输面板：胶囊的绘制与命中

namespace rshell::statusui {

// 画状态栏要的两份字体：正文 + 传输胶囊。DPI 变了会重建，所以逐次交。
struct Fonts {
    HFONT ui = nullptr;
    transfersui::Fonts transfers;
};

// 一次绘制 / 命中 / 文案要用的全部外部状态。
struct State {
    Fonts fonts;
    int height = 0;                  // 状态栏高度（<=0 表示隐藏）
    // 左侧：终端与文件通道
    bool connecting = false;
    bool shellRunning = false;
    bool fsReady = false;
    bool fsFailed = false;
    bool fsRecoveryPending = false;
    bool sessionSelected = false;    // 有选中的会话：断开时也给「重新连接」
    std::string session;             // 会话名，UTF-8（空 = 不显示）
    std::string fsError;             // 文件通道错误，UTF-8（悬停详情里显示）
    // 中间：提示与指标
    const RemoteStats* stats = nullptr;
    bool noticeActive = false;       // 提示还在展示窗口内（宿主查过截止时间）
    std::wstring notice;             // 提示文案
    bool noticeError = false;        // 提示是不是错误
    bool showTermInfo = false;       // 终端参数的短暂提示期内
    int termCols = 0, termRows = 0, fontSize = 0;
    std::size_t termScrollback = 0;
    // 右侧：动作按钮与保险库
    int hoverAction = 0;             // 悬停中的动作按钮：1 重连、2 收起提示
    bool vaultUnlocked = false;
    bool vaultFile = false;          // 磁盘上有没有 vault.dat（详情文案用）
    // 状态点动画（宿主从动画状态里采好交进来）
    std::uint32_t dotColor = 0;
    float dotGlow = 0.0f;            // 连接色刚变过：1 → 0 慢慢淡出的光环
    // 传输
    const transfersui::Panel* transfers = nullptr;
};

struct Layout {
    RECT connection{}, content{}, transfer{}, vault{}, reconnect{}, dismiss{};
};

// ---------------------------------------------------------------- 文案

std::wstring statsLine(const RemoteStats& stats);  // 完整指标行（stats 无效时为空）
std::wstring termInfoText(const State& state);     // 终端参数行：cols × rows · 回滚 · 字号
std::wstring connectionText(const State& state);   // 左侧连接文案
std::wstring detailsText(const State& state);      // 悬停详情的全文
std::wstring compactStatsText(HDC dc, const State& state, int width);  // 紧凑指标：放不下先丢磁盘，再从尾部丢

// ---------------------------------------------------------------- 几何 / 命中

Layout statusGeometry(const State& state, const RECT& client);
transfersui::Hit hitTransfers(const transfersui::Panel& panel, const State& state, HWND hwnd,
                              const POINT& pt);
int transferIdAt(const transfersui::Panel& panel, int index);  // 列表下标 -> 任务号（越界返回 0）

// ---------------------------------------------------------------- 绘制 / 详情窗

void paintStatusBar(HDC dc, const RECT& client, const State& state);
// 详情弹窗：点不在状态栏里就不出现。窗口第一次调用时创建，由本模块持有。
void showStatusHint(HINSTANCE inst, HWND owner, const POINT& point, const State& state);
void hideStatusHint();
HWND hint();  // 弹窗句柄（nullptr = 还没创建过）

}  // namespace rshell::statusui

#endif  // _WIN32
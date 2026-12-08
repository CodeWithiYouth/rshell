// ui_chrome.h - 标题栏、侧栏按钮与 UI 动画状态机
//
// 动画状态机（hover/press 插值、连接状态点与药丸的颜色过渡）、标题栏几何与
// 整条绘制、侧栏按钮的矢量图标都归这里。状态机的状态归本模块所有：宿主每次
// 交一帧进来（窗口句柄、按钮清单与各自的 hover/press、连接五态）。
//
// 这一层不认 App：按钮什么时候可点（buttonEnabled）、点击落在谁头上（命中
// 测试）、窗口缩放 / 销毁时什么时候收动画仍是策略，留在 gui_main.cpp。
#pragma once

#ifdef _WIN32

#include <windows.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include "ui_animation.h"  // ui::Tween
#include "ui_theme.h"      // 颜色常量与 mix（连接色的初值）

namespace rshell::updateui {
struct State;  // 版本胶囊：只持指针、原地代画（完整定义在 ui_update.h）
}

namespace rshell::chromeui {

// ---------------------------------------------------------------- 动画状态机

constexpr UINT_PTR kMotionTimer = 0x7fff0001;
constexpr int kTitleMotionBase = -100;  // 标题栏四个窗口按钮的动画号
constexpr int kAiMotionId = -110;       // AI 开关的动画号

struct ButtonMotion {
    int id = 0;
    RECT bounds{};
    ui::Tween hover{0.0f}, press{0.0f};
    bool repaint = false;
};
struct UiMotion {
    std::array<ButtonMotion, 16> buttons{};
    std::size_t count = 0;
    UINT_PTR tabId = 0;
    int connectionKey = -1;
    std::uint32_t connectionFrom = ui::textFaint, connectionTo = ui::textFaint;
    ui::Tween connectionFade{1.0f}, feedback{1.0f};
    bool enabled = true, timerArmed = false, connectionRepaint = false;
};
extern UiMotion g_motion;  // 宿主在 WM_CREATE 里整体复位；探针按值保存恢复

// 宿主交给状态机的一帧：窗口、侧栏按钮（hover/press 已由宿主按策略算好）、
// 标题栏按钮与 AI 开关的悬停 / 按下、连接五态。
struct MotionButton {
    int id = 0;
    RECT rc{};
    bool hover = false, press = false;
};
struct MotionFrame {
    HWND hwnd = nullptr;
    int titleH = 0, statusH = 0;
    std::array<MotionButton, 16> buttons{};
    std::size_t buttonCount = 0;
    int hoverTitleBtn = -1, pressTitleBtn = -1;
    bool hoverTitleAi = false, pressTitleAi = false;
    UINT_PTR tabId = 0;
    bool connecting = false, shellRunning = false;
    bool fsFailed = false, fsRecoveryPending = false, fsReady = false;
    bool statusError = false;
};

bool motionAllowed(HWND hwnd);  // 开关启用且窗口可见、没最小化
void readMotionPreference();    // 系统动画开关 + RSHELL_DISABLE_ANIMATIONS 环境变量
void syncMotion(ULONGLONG now, bool animate, const MotionFrame& frame);
void updateMotion(ULONGLONG now, const MotionFrame& frame);  // sync + 逐块重绘
void finishMotion(HWND hwnd);   // 所有补间立刻落位，释放定时器
bool motionActive(ULONGLONG now);
float motionAmount(int id, bool press, ULONGLONG now);
std::uint32_t connectionColor(ULONGLONG now);  // 连接状态点的动画色
float connectionGlow(ULONGLONG now);           // 连接色刚变过的 1 → 0 光环
RECT motionPaintBounds(RECT bounds);           // 命中矩形外扩 dp(2)：GDI+ 描边跨在边界上

// ---------------------------------------------------------------- 标题栏

struct TitleLayout {
    RECT buttons[4]{};  // 菜单 / 最小化 / 最大化还原 / 关闭
    RECT ai{};          // AI 开关，紧挨菜单按钮左侧
};
TitleLayout titleLayout(int clientWidth, int titleH);  // 纯几何：右侧 4+1 块在哪

// 窗口标题文案：无会话 = "rshell"；有会话 = "rshell - 会话名"；
// 终端再带标题时末尾追加 " - 终端标题"。
std::wstring windowTitle(const std::string& session, const std::string& termTitle);

// 去掉非客户区之后，缩放边缘要自己判定：返回 HTTOPLEFT 之类的命中码。
// 不在边上、或者已经最大化（四边都够不着）时返回 0。
int resizeHit(POINT client, const RECT& clientRect, int border, bool zoomed);

struct Fonts {
    HFONT ui = nullptr, uiBold = nullptr, title = nullptr, tiny = nullptr;
};
struct TitleState {
    Fonts fonts;
    int titleH = 0;
    bool maximized = false;  // IsZoomed 的结果（宿主采样）
    bool aiOpen = false;
    bool connecting = false;
    bool shellRunning = false;
    std::string session;     // 当前会话名，UTF-8（空 = 显示占位文案）
    updateui::State* update = nullptr;  // 版本胶囊：宿主自持，原地代画
};
// 画整条标题栏，返回 4+1 块落在哪（宿主把它镜像回去做命中测试）
TitleLayout paintTitleBar(HDC dc, const RECT& client, const TitleState& state);

// ---------------------------------------------------------------- 侧栏按钮

// 每颗按钮怎么画：两档字重的文字，或一种矢量图标
enum class Glyph { TextBold, TextPlain, Refresh, Chevron, Power, List };
struct Button {
    int id = 0;
    RECT rc{};
    bool primary = false;
    bool enabled = true;
    Glyph glyph = Glyph::TextBold;
    bool chevronRight = false;
    std::wstring label;
};
struct ButtonsState {
    HFONT ui = nullptr, uiBold = nullptr;
    bool connected = false;
    std::array<Button, 16> buttons{};
    std::size_t count = 0;
};
void paintButtons(HDC dc, const ButtonsState& state);

}  // namespace rshell::chromeui

#endif  // _WIN32
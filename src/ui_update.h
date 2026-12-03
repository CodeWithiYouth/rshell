// ui_update.h - 检查更新在界面上的那一套：标题栏的版本胶囊、要不要下载、下载完换程序
//
// 网络和落盘（拉 /releases/latest、下载并校验 SHA-256、启动更新助手）在 update_check.{h,cpp}。
// 这一层只管界面上的那几件事：
//   - 检查在后台线程跑，结果用 kAvailableMessage 送回 UI 线程；
//   - 标题栏那颗版本胶囊：有新版本时用强调色和 ↑，没有新版时也显示当前发布号并保持可点；
//   - 点胶囊给三选一（下载 / 打开 GitHub / 否）；选了「下载」就在后台拉，结果用
//     kDownloadedMessage 送回，成功时启动更新助手并关掉主窗口；
//   - 只有用户主动点的检查才汇报「已是最新版本」和失败原因，启动时那次只写日志。
//
// 这一层不认 App：状态栏怎么写、主窗口要不要重排、程序是不是正在退出，由宿主交进来。
// 「启动时检查更新」这个开关存在 ui.ini，键名和读写仍归界面布局那一侧。
#pragma once

#ifdef _WIN32

#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "ui_message.h"    // MessageSpec：三选一那个对话框长什么样
#include "update_check.h"  // ReleaseInfo / UpdateDownload

namespace rshell::updateui {

// 主窗口收这两条消息（lParam 是堆上的 payload，UI 线程负责释放）
constexpr UINT kAvailableMessage = WM_APP + 9;
constexpr UINT kDownloadedMessage = WM_APP + 10;

// 这一层自己的状态。放在外面：胶囊的绘制 / 命中测试和检查结果的回归测试都要直接读它。
struct State {
    std::string tag;      // 胶囊上显示的发布号（空 = 还没检查过）
    std::string url;      // 点胶囊打开的页面
    ReleaseInfo release;  // 最近一次成功的检查结果，下载要用它
    bool newer = false;   // true = 比当前版本新；false = 只是当前发布的版本链接
    bool checkManual = false;  // 这次是用户主动点的
    bool downloading = false;
    RECT chip{};  // 胶囊矩形（空 = 没画）
    bool chipHover = false;
};

struct Host {
    // 状态栏提示归宿主（这一层不画主窗口）
    void (*status)(const std::wstring& text, bool error) = nullptr;
    // 胶囊宽度变了：主窗口要重排并重画
    void (*relayout)() = nullptr;
    // 程序正在退出：后台线程的结果不再投递，半截下载文件就地删掉
    bool (*closing)() = nullptr;
};

// 交一次宿主（主窗口建好之后）
void configure(const Host& host);

// 还没检查过任何发布时给胶囊一个兜底内容（当前版本号 + 发布页），不至于空着
void seedFallback(State& state);
// 后台拉一次最新发布并送回 window。manual = 用户主动点的
void start(State& state, HWND window, bool manual);
// 检查结果到了：更新胶囊的内容、状态栏提示，manual 时才弹窗
void handleResult(State& state, HWND window, const ReleaseInfo& info);
// 那个三选一（下载 / GitHub / 否）；选「下载」就往 window 投下载结果
void prompt(State& state, HWND window);
// 三选一那个对话框的内容（按钮顺序、默认落在「否」上）——回归测试直接读它
msg::MessageSpec promptSpec(const ReleaseInfo& info);
// 用户选了「是」：后台下载并校验，结果送回 window
void beginDownload(State& state, HWND window);
// 下载结果到了（result 为 nullptr = payload 没送到）：复位「正在下载」，
// 成功就启动更新助手并关掉 window
void finishDownload(State& state, HWND window, const UpdateDownload* result);

// 标题栏上的版本胶囊：画它，并把矩形记进 state（后面的会话名要给它让位）
void paintChip(HDC dc, int titleHeight, int pillLeft, State& state);
// 客户区坐标里点到胶囊了吗（没画胶囊就是没画）
bool chipHit(const State& state, POINT client);
// 更新悬停标记；真的变了才返回 true（调用方只在这时重画）
bool hoverChip(State& state, POINT client);
// 悬停时状态栏说什么；没悬停或没有胶囊时返回空串
std::wstring hoverHint(const State& state);
// 点到胶囊：记一笔日志再走那个三选一（选「下载」时结果送回 window）
void clickChip(State& state, HWND window);

}  // namespace rshell::updateui

#endif  // _WIN32

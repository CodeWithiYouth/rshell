// ui_mcp_approval.h - MCP 高危工具的悬浮审批卡
//
// MCP 的 HTTP 线程要执行高危工具（删除、重启服务、写系统目录…）时，界面这边弹一张卡让
// 用户点「允许 / 拒绝」：卡片不抢焦点、不禁用主窗口，用户可以继续操作 rshell，HTTP 线程
// 在条件变量上等点击结果。卡片不是模态的，也不设 owner —— 主窗口最小化时它照样贴在桌面上。
// 高危判定和点完之后的真正执行都在 MCP 服务那边（mcp_server.{h,cpp}），这里只管问用户。
//
// 这一层不认 App：主窗口句柄、程序是不是正在退出，由宿主交进来；
// 字体 / 实例 / 卡片画法用 dlg 层已经拿到的那一份（ui_dialog.h）。
#pragma once

#ifdef _WIN32

#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "ai_tools.h"  // ToolRequestInfo：要用户确认的那条工具请求

namespace rshell::mcpui {

// 投给主窗口的这条消息（lParam = 堆上的 Request*，界面线程接管释放）
constexpr UINT kRequestMessage = WM_APP + 14;

// HTTP 线程等的那份点击结果：界面线程点完按钮写它并 notify。
// 调用方只通过 requestApproval() 间接用它。
struct Decision {
    std::mutex mutex;
    std::condition_variable cv;
    bool decided = false;
    bool approved = false;
};

// 一条待确认的工具请求。同时排队多条时按到达顺序一张张显示。
struct Request {
    ai::ToolRequestInfo info;
    std::string hostLabel;  // 空 = 当前激活标签
    std::string intent;     // 客户端给的意图说明，可空
    std::shared_ptr<Decision> decision;
};

struct Host {
    // 卡片贴谁（右上角定位）、量文字用谁的 DC、队列里下一条投给谁
    HWND (*mainWindow)() = nullptr;
    // 程序正在退出：不弹卡片，直接按拒绝放行等待中的线程
    bool (*closing)() = nullptr;
};

// 交一次宿主（主窗口建好之后）
void configure(const Host& host);

// HTTP 线程调这里：把请求交给界面线程确认，阻塞到用户点了按钮。
// 返回 false = 拒绝（含主窗口不在、投递失败、程序正在退出）
bool requestApproval(const ai::ToolRequestInfo& info, const std::string& hostLabel,
                     const std::string& intent);

// 主窗口收到 kRequestMessage 时把 payload 交进来（这一层接管它的生死）
void handleRequest(std::unique_ptr<Request> request);

// 卡片跟着主窗口移动 / 缩放后重新贴一次（主窗口 WM_MOVE / WM_SIZE）
void reposition();

// 服务关闭、权限变更或退出：排队的请求全部按拒绝处理，正在显示的卡片关掉
void cancelPending();

// 卡片底部那两个按钮的矩形（命中测试和回归测试都读它）
struct Buttons {
    RECT allow;
    RECT deny;
};
Buttons buttons(const RECT& client);

}  // namespace rshell::mcpui

#endif  // _WIN32

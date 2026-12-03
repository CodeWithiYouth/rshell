// ui_mcp_settings.h - 内置 MCP 服务的「开不开、给什么权限、怎么连」在界面上的那一套
//
// 服务本体（只在 127.0.0.1 监听、Bearer 认证、协议与工具后端）在 src/mcp/；
// 高危操作的审批卡在 ui_mcp_approval.{h,cpp}。这一层只管菜单上那几项要做的事：
// 起停服务、改 write_file / run_command 权限、首次开启时生成访问令牌并落盘、
// 把连接信息复制到剪贴板、起不来时怎么告诉用户（启动阶段只写状态栏，
// 用户刚点过菜单才弹提示）。
//
// 这一层不认 App：主窗口、状态栏、要不要落盘、以及「按会话名找工具后端」
// 都由宿主交进来 —— 最后那个要读界面线程独有的会话标签数组，只能由界面实现。
// 「已开启 / 端口 / 令牌 / 权限」这几样是 ui.ini 的键，读写仍归界面布局那一侧。
#pragma once

#ifdef _WIN32

#include <memory>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "mcp_server.h"  // McpServer / McpServerConfig / McpHostBinding

namespace rshell::mcpui {

// 这份状态存在 App 里（它同时是 ui.ini 的那几个键），这一层只按它起停服务。
struct Server {
    bool enabled = false;
    int port = 8765;
    std::string token;  // 空 = 还没生成过；首次开启时随机生成并写进 ui.ini
    bool allowWrite = false;
    bool allowCommand = false;
    std::unique_ptr<McpServer> instance;
};

struct ServerHost {
    // 弹提示给谁、连接信息复制到哪个窗口的剪贴板
    HWND (*mainWindow)() = nullptr;
    void (*status)(const std::wstring& text, bool error) = nullptr;
    // 新生成的令牌要立刻落盘，否则下次启动又是另一个 token
    void (*saved)() = nullptr;
    // 按会话名取工具后端（host 为空 = 当前激活标签）
    bool (*resolveHost)(const std::string& host, McpHostBinding& binding, std::string& error) =
        nullptr;
};

// 交一次宿主（主窗口建好之后）
void configureServer(const ServerHost& host);

// 按 Server 里的开关起停服务。interactive=true 表示用户刚点菜单：失败弹提示，
// 成功把连接信息复制到剪贴板；false 时只写状态栏。
void applyServer(Server& server, bool interactive = false);

// 菜单「MCP 服务」：翻开关，需要落盘时自己落
void toggleServer(Server& server);
// 菜单「MCP 允许写文件 / 允许执行命令」：翻一个权限位。权限在启动时读进工具列表，
// 所以服务开着时要重开监听才生效。flag 是 Server 里那两个 bool 之一。
void togglePermission(Server& server, bool& flag);
// 菜单「复制 MCP 连接信息」
void copyConnectionInfo(Server& server);
// 退出前收尾：排队的审批按拒绝处理，服务停掉
void shutdown(Server& server);

}  // namespace rshell::mcpui

#endif  // _WIN32

// ui_mcp_settings.cpp - 内置 MCP 服务的开关、权限与连接信息（对外语义见 ui_mcp_settings.h）
#include "ui_mcp_settings.h"

#ifdef _WIN32

#include <utility>

#include "ui_gdi.h"
#include "ui_mcp_approval.h"
#include "ui_message.h"
#include "util.h"

namespace rshell::mcpui {

namespace {

// 主窗口、状态栏、落盘、会话解析（见 ui_mcp_settings.h 的 ServerHost）
ServerHost g_serverHost;

HWND main() { return g_serverHost.mainWindow ? g_serverHost.mainWindow() : nullptr; }

void status(const std::wstring& text, bool error = false) {
    if (g_serverHost.status) g_serverHost.status(text, error);
}

// 连接信息：地址 + Bearer token + 开了哪些工具。菜单里复制的就是这一段。
std::wstring connectionInfo(const Server& server) {
    std::wstring text = L"MCP 服务地址：http://127.0.0.1:" +
                        std::to_wstring(server.instance ? server.instance->port() : server.port) +
                        L"/mcp\nAuthorization: Bearer " + toWide(server.token) + L"\n\n";
    text += L"已开启工具：list_dir、read_file";
    if (server.allowWrite) text += L"、write_file";
    if (server.allowCommand) text += L"、run_command";
    text += L"\n\nhost 参数留空表示当前激活标签；填会话名可操作其它已打开的主机。";
    return text;
}

}  // namespace

void configureServer(const ServerHost& host) { g_serverHost = host; }

void applyServer(Server& server, bool interactive) {
    if (!server.enabled) {
        cancelPending();
        if (server.instance && server.instance->running()) {
            server.instance->stop();
            status(L"MCP 服务已关闭");
        }
        return;
    }
    if (!main() || (server.instance && server.instance->running())) return;

    bool newToken = false;
    if (server.token.empty()) {
        server.token = makeMcpToken();
        newToken = true;
    }
    if (!server.instance) server.instance = std::make_unique<McpServer>();

    McpServerConfig config;
    config.port = server.port;
    config.token = server.token;
    config.allowWrite = server.allowWrite;
    config.allowCommand = server.allowCommand;
    config.approveHighRisk = requestApproval;  // 高危操作弹 ui_mcp_approval 那张卡

    std::string error;
    if (!server.instance->start(config, g_serverHost.resolveHost, error)) {
        server.enabled = false;
        const std::wstring message = L"MCP 服务启动失败：" + toWide(error);
        status(message, true);
        if (interactive) msg::messageWarn(L"MCP 服务启动失败", message);
        return;
    }

    const std::wstring info = connectionInfo(server);
    status(L"MCP 服务已开启：http://127.0.0.1:" + std::to_wstring(server.instance->port()) +
           L"/mcp");
    // 令牌要落盘，下次启动才能保持同一份配置
    if (newToken && g_serverHost.saved) g_serverHost.saved();
    if (interactive) {
        if (HWND window = main()) ui::clipboardWriteText(window, info + L"\n\n（已复制到剪贴板）");
        msg::messageInfo(L"MCP 服务已开启", info + L"\n\n连接信息已复制到剪贴板。");
    }
}

void toggleServer(Server& server) {
    server.enabled = !server.enabled;
    applyServer(server, true);
    if (g_serverHost.saved) g_serverHost.saved();
}

void togglePermission(Server& server, bool& flag) {
    flag = !flag;
    // 权限在启动时读入工具列表，改动后要重开监听才会生效。
    if (server.enabled) {
        cancelPending();
        if (server.instance) server.instance->stop();
        applyServer(server, false);
    }
    if (g_serverHost.saved) g_serverHost.saved();
    status(server.enabled ? L"MCP 权限已更新" : L"已保存，MCP 服务未开启");
}

void copyConnectionInfo(Server& server) {
    if (!server.instance || !server.instance->running()) {
        msg::messageInfo(L"MCP 服务未开启", L"先在「工具」菜单里打开 MCP 服务。");
        return;
    }
    const std::wstring info = connectionInfo(server);
    const HWND window = main();
    const bool copied = window && ui::clipboardWriteText(window, info);
    msg::messageInfo(L"MCP 连接信息",
                     info + (copied ? L"\n\n已复制到剪贴板。" : L"\n\n复制失败，请手动抄写。"));
}

void shutdown(Server& server) {
    cancelPending();
    if (server.instance) {
        server.instance->stop();
        server.instance.reset();
    }
}

}  // namespace rshell::mcpui

#endif  // _WIN32

// ui_hostkey.h - 首次连接的主机指纹确认
//
// 连接跑在工作线程，确认框必须同步回界面线程（SendMessage + 自绘对话框），
// 否则弹出来的是系统 MessageBox。这一层不认 App：主窗口、退出标记和消息号由宿主交进来。
#pragma once

#ifdef _WIN32

#include <windows.h>

#include <string>

namespace rshell::hostkeyui {

// 工作线程同步等待的请求体（主窗口 WM_ASK_HOSTKEY 的 lParam）。
struct Request {
    UINT_PTR connectionId = 0;
    std::string host;
    std::string keyType;
    std::string fingerprint;
    bool accepted = false;
};

struct Host {
    HWND (*mainWindow)() = nullptr;
    bool (*closing)() = nullptr;
    UINT messageId = 0;  // 宿主自定义的确认消息
};

void configure(const Host& host);

// 在工作线程 / 界面线程都能调：同一线程直接弹框，否则把请求投给主窗口。
bool ask(const std::string& host, const std::string& keyType, const std::string& fingerprint,
         UINT_PTR connectionId);

// 只弹确认框（主窗口消息处理里调用）。
bool runDialog(const std::string& host, const std::string& keyType,
               const std::string& fingerprint);

}  // namespace rshell::hostkeyui

#endif  // _WIN32

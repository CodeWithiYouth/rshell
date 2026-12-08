#include "ui_hostkey.h"

#include "ui_message.h"  // MessageSpec / showMessage
#include "util.h"        // toWide

namespace rshell::hostkeyui {

namespace {

Host g_host;

}  // namespace

void configure(const Host& host) { g_host = host; }

bool runDialog(const std::string& host, const std::string& keyType,
               const std::string& fingerprint) {
    msg::MessageSpec spec;
    spec.kind = 1;
    spec.title = L"确认主机密钥";
    spec.text = L"该主机尚未记录在 known_hosts 中。请核对指纹，确认这是你要连接的主机：";
    spec.detail = toWide(host) + L"\n" + toWide(keyType) + L"\n" + toWide(fingerprint);
    spec.buttons = {L"取消", L"信任并连接"};
    spec.defaultIndex = 0;  // 默认停在「取消」，避免误信任
    return msg::showMessage(spec) == 1;
}

bool ask(const std::string& host, const std::string& keyType, const std::string& fingerprint,
         UINT_PTR connectionId) {
    if (g_host.closing && g_host.closing()) return false;
    const HWND mainWindow = g_host.mainWindow ? g_host.mainWindow() : nullptr;
    if (!mainWindow || !IsWindow(mainWindow)) return false;
    if (GetCurrentThreadId() == GetWindowThreadProcessId(mainWindow, nullptr)) {
        return runDialog(host, keyType, fingerprint);
    }
    Request request;
    request.connectionId = connectionId;
    request.host = host;
    request.keyType = keyType;
    request.fingerprint = fingerprint;
    SendMessageW(mainWindow, g_host.messageId, 0, reinterpret_cast<LPARAM>(&request));
    return request.accepted;
}

}  // namespace rshell::hostkeyui

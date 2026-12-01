// http_win.h - GUI 侧共享的 WinHTTP 客户端骨架
//
// rshell_core 刻意不感知 HTTP（CLI 版本不链 winhttp），所以这一层只编进 GUI
// 及其测试探针。AI 对话、联网搜索、自更新检查走的是同一套
// 「开会话 → 连接 → 建请求 → 发送 → 收响应 → 读状态码 → 读 body」流程，
// 差别只有主机、路径、头块和出错文案。
#pragma once

#ifdef _WIN32

#include <windows.h>
#include <winhttp.h>

#include <cstddef>
#include <string>

namespace rshell::net {

// session / connect / request 三层句柄共用同一个 RAII 包装
class Handle {
public:
    Handle() = default;
    explicit Handle(HINTERNET handle) : handle_(handle) {}
    ~Handle() { close(); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& other) noexcept : handle_(other.handle_) { other.handle_ = nullptr; }
    Handle& operator=(Handle&& other) noexcept {
        if (this != &other) {
            close();
            handle_ = other.handle_;
            other.handle_ = nullptr;
        }
        return *this;
    }
    // 换一个新句柄，旧的先关掉：重连同一个连接上的下一次请求时用
    void reset(HINTERNET handle = nullptr) {
        close();
        handle_ = handle;
    }
    HINTERNET get() const { return handle_; }
    explicit operator bool() const { return handle_ != nullptr; }

private:
    void close() {
        if (handle_) WinHttpCloseHandle(handle_);
        handle_ = nullptr;
    }

    HINTERNET handle_ = nullptr;
};

// 系统错误码（GetLastError）译成人能看懂的一句话；ERROR_SUCCESS 时返回空串。
// WinHTTP 的失败原因只留在这里，不写出来的话用户只能看到「请求失败」。
std::string lastErrorText();

// Win7 的 WinHttpOpen 不认 WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY，失败时退回系统默认代理；
// TLS 1.3 的标志在 Win7 上同样会被拒绝，失败时只保留 TLS 1.2。
// 超时分四段（解析 / 连接 / 发送 / 读取），后三段传 0 表示跟 timeoutMs 一样。
Handle openSession(const wchar_t* userAgent, int timeoutMs, int connectTimeoutMs = 0,
                   int sendTimeoutMs = 0, int receiveTimeoutMs = 0);

// 读 HTTP 状态码；失败返回 0（原因留在 GetLastError，用 lastErrorText 取）
DWORD queryStatus(HINTERNET request);

// 读完响应体，最多 maxBytes（0 表示不限）
std::string readAll(HINTERNET request, std::size_t maxBytes);

// 流式读取的一小步：先问「现在有多少字节」，再按实际长度读一次。
// 直接盲读（readAll）会一直等到缓冲区填满或连接关闭，服务端保持长连接时
// SSE 就变成「整段一次性到达」，逐字显示也就没了。
// ended=true 表示服务端已经发完（或读到 0 字节）；返回 false 表示读失败。
bool readSome(HINTERNET request, char* buffer, std::size_t bufferSize, std::size_t& got,
              bool& ended);

struct Request {
    const wchar_t* userAgent = L"rshell";
    const wchar_t* host = nullptr;
    const wchar_t* path = nullptr;
    const wchar_t* method = L"GET";
    std::wstring headers;  // 完整头块，自带 \r\n 分隔与结尾
    std::string body;      // 空则不带请求体
    int port = 443;
    bool https = true;     // 只有本机地址（Ollama / vLLM）才该走明文
    int timeoutMs = 15000;
    // 三段单独给时用它们，给 0 就跟着 timeoutMs
    int connectTimeoutMs = 0;
    int sendTimeoutMs = 0;
    int receiveTimeoutMs = 0;
    std::size_t maxBodyBytes = 1024u * 1024u;
    // 出错文案按调用方给，避免把「搜索」写成「GitHub」
    std::string sessionError = "无法初始化 HTTP 会话";
    std::string connectError = "无法连接服务器";
    std::string requestError = "无法创建 HTTP 请求";
    std::string sendError = "请求失败（网络或代理）";
};

struct Response {
    bool ok = false;  // 拿到状态码即为 true，HTTP 非 2xx 由调用方判断
    DWORD status = 0;
    std::string body;
    std::string error;
};

Response send(const Request& request);

}  // namespace rshell::net

#endif

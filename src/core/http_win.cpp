// http_win.cpp
#include "http_win.h"

#ifdef _WIN32

#include <algorithm>

#include "util.h"

namespace rshell::net {

std::string lastErrorText() {
    const DWORD code = GetLastError();
    if (code == ERROR_SUCCESS) return std::string();

    wchar_t* buffer = nullptr;
    const DWORD length = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
    std::string text;
    if (length && buffer) {
        text = toUtf8(std::wstring(buffer, length));
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
    }
    if (buffer) LocalFree(buffer);
    // 系统没有这条文案时（新加的错误码）至少让人知道是哪个码
    if (text.empty()) text = "错误码 " + std::to_string(code);
    return text;
}

Handle openSession(const wchar_t* userAgent, int timeoutMs, int connectTimeoutMs,
                   int sendTimeoutMs, int receiveTimeoutMs) {
    constexpr DWORD kAccessAutomaticProxy = 4;  // WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY（Win8.1+）
    constexpr DWORD kAccessDefaultProxy = 0;    // WINHTTP_ACCESS_TYPE_DEFAULT_PROXY

    HINTERNET session = WinHttpOpen(userAgent, kAccessAutomaticProxy, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        session = WinHttpOpen(userAgent, kAccessDefaultProxy, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (!session) return Handle();

    Handle handle(session);
    WinHttpSetTimeouts(session, timeoutMs, connectTimeoutMs > 0 ? connectTimeoutMs : timeoutMs,
                       sendTimeoutMs > 0 ? sendTimeoutMs : timeoutMs,
                       receiveTimeoutMs > 0 ? receiveTimeoutMs : timeoutMs);

    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
    protocols |= WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
#endif
    if (!WinHttpSetOption(session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
        DWORD tls12 = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(session, WINHTTP_OPTION_SECURE_PROTOCOLS, &tls12, sizeof(tls12));
    }
    return handle;
}

DWORD queryStatus(HINTERNET request) {
    DWORD status = 0;
    DWORD size = sizeof(status);
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX))
        return 0;
    return status;
}

std::string readAll(HINTERNET request, std::size_t maxBytes) {
    std::string out;
    char buffer[4096];
    for (;;) {
        DWORD read = 0;
        if (!WinHttpReadData(request, buffer, sizeof(buffer), &read) || read == 0) break;
        if (maxBytes == 0 || out.size() < maxBytes) out.append(buffer, read);
        if (maxBytes != 0 && out.size() >= maxBytes) break;
    }
    return out;
}

bool readSome(HINTERNET request, char* buffer, std::size_t bufferSize, std::size_t& got,
              bool& ended) {
    got = 0;
    ended = false;
    DWORD available = 0;
    if (!WinHttpQueryDataAvailable(request, &available)) return false;
    if (available == 0) {
        ended = true;  // 响应结束
        return true;
    }
    DWORD read = 0;
    const std::size_t want = std::min<std::size_t>(available, bufferSize);
    if (!WinHttpReadData(request, buffer, static_cast<DWORD>(want), &read)) return false;
    if (read == 0) {
        ended = true;
        return true;
    }
    got = read;
    return true;
}

namespace {

// 出错文案后面跟上系统给的原因：不写出来的话，用户只看到「请求失败」，
// 分不清是没网、代理不通还是证书被拒
std::string withReason(const std::string& text) {
    const std::string reason = lastErrorText();
    return reason.empty() ? text : text + "：" + reason;
}

}  // namespace

Response send(const Request& spec) {
    Response out;
    Handle session(openSession(spec.userAgent, spec.timeoutMs, spec.connectTimeoutMs,
                               spec.sendTimeoutMs, spec.receiveTimeoutMs));
    if (!session) {
        out.error = withReason(spec.sessionError);
        return out;
    }

    Handle connect(WinHttpConnect(session.get(), spec.host, static_cast<INTERNET_PORT>(spec.port),
                                  0));
    if (!connect) {
        out.error = withReason(spec.connectError);
        return out;
    }

    Handle request(WinHttpOpenRequest(connect.get(), spec.method, spec.path, nullptr,
                                      WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                      spec.https ? WINHTTP_FLAG_SECURE : 0));
    if (!request) {
        out.error = withReason(spec.requestError);
        return out;
    }

    const DWORD bodySize = static_cast<DWORD>(spec.body.size());
    void* payload = spec.body.empty() ? WINHTTP_NO_REQUEST_DATA
                                      : const_cast<char*>(spec.body.data());
    // -1 让 WinHTTP 自己按 null 结尾算头块长度
    const DWORD headerSize = spec.headers.empty() ? 0 : static_cast<DWORD>(-1L);
    const wchar_t* headers =
        spec.headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : spec.headers.c_str();
    if (!WinHttpSendRequest(request.get(), headers, headerSize, payload, bodySize, bodySize, 0) ||
        !WinHttpReceiveResponse(request.get(), nullptr)) {
        out.error = withReason(spec.sendError);
        return out;
    }

    out.status = queryStatus(request.get());
    if (out.status == 0) {
        out.error = withReason("无法读取 HTTP 状态码");
        return out;
    }
    out.ok = true;
    out.body = readAll(request.get(), spec.maxBodyBytes);
    return out;
}

}  // namespace rshell::net

#endif

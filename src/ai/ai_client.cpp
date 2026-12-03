// ai_client.cpp
#include "ai_client.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>

#include "ai_perf.h"
#include "http_win.h"
#include "reconnect.h"
#include "util.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>
#endif

namespace rshell::ai {


// ------------------------------------------------------------------ SSE 解码

void SseDecoder::feed(std::string_view chunk) {
    if (chunk.empty()) return;
    buffer_.append(chunk.data(), chunk.size());

    // 服务端迟迟不发换行时，直接丢弃，避免无上限增长
    if (buffer_.size() > kMaxBuffered) {
        buffer_.clear();
        return;
    }

    std::size_t consumed = 0;
    for (;;) {
        const std::size_t newline = buffer_.find('\n', consumed);
        if (newline == std::string::npos) break;
        std::string_view line(buffer_.data() + consumed, newline - consumed);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        consumeLine(line);
        consumed = newline + 1;
    }
    if (consumed) buffer_.erase(0, consumed);
}

void SseDecoder::finish() {
    if (!buffer_.empty()) {
        std::string_view line(buffer_);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        consumeLine(line);
        buffer_.clear();
    }
    // 规范要求空行才派发，但服务端直接断开时也要把最后一个事件交出去
    if (!data_.empty()) dispatch();
}

void SseDecoder::consumeLine(std::string_view line) {
    if (line.empty()) {
        dispatch();
        return;
    }
    if (line.front() == ':') return;  // 注释/心跳行

    const std::size_t colon = line.find(':');
    const std::string_view field = colon == std::string_view::npos ? line : line.substr(0, colon);
    std::string_view value = colon == std::string_view::npos
                                 ? std::string_view()
                                 : line.substr(colon + 1);
    if (!value.empty() && value.front() == ' ') value.remove_prefix(1);

    if (field == "data") {
        if (!data_.empty()) data_ += '\n';
        data_.append(value);
    } else if (field == "event") {
        event_.assign(value);
    }
    // id / retry 对 OpenAI 兼容接口没有意义，忽略
}

void SseDecoder::dispatch() {
    if (!data_.empty() && handler_) handler_(event_, data_);
    event_.clear();
    data_.clear();
}

// ------------------------------------------------------------------ 流累加

void ChatStreamAccumulator::handle(const std::string& event, const std::string& data) {
    (void)event;
    if (data.empty() || done_) return;
    if (data == "[DONE]") {
        done_ = true;
        return;
    }

    Json root;
    if (!Json::parse(data, root)) {
        // 单个坏块不该中断整次对话：跳过，让后续块继续
        return;
    }

    if (const Json* error = root.find("error")) {
        // error.message 有的实现给字符串，有的直接给一整个对象：后者 dump 出来给人看
        const std::string* message = error->optString("message");
        result_.error = message ? *message : error->dump();
        done_ = true;
        return;
    }

    if (const Json* usage = root.optObject("usage")) {
        // 取不到就保留已累计的值：有些实现只在最后一个块里给 usage
        result_.promptTokens = usage->optInt("prompt_tokens", result_.promptTokens);
        result_.completionTokens = usage->optInt("completion_tokens", result_.completionTokens);
    }

    const std::vector<Json>* choices = root.optArray("choices");
    if (!choices || choices->empty()) return;
    const Json& choice = choices->front();

    if (const std::string* reason = choice.optString("finish_reason")) {
        if (!reason->empty()) result_.finishReason = *reason;
    }

    const Json* delta = choice.optObject("delta");
    if (!delta) return;

    if (const std::string* content = delta->optString("content")) {
        if (!content->empty()) {
            result_.content += *content;
            if (callbacks_.onText) callbacks_.onText(*content);
        }
    }

    // DeepSeek 用 reasoning_content，另一些实现叫 reasoning
    const std::string* reasoning = delta->optString("reasoning_content");
    if (!reasoning) reasoning = delta->optString("reasoning");
    if (reasoning && !reasoning->empty()) {
        result_.reasoning += *reasoning;
        if (callbacks_.onReasoning) callbacks_.onReasoning(*reasoning);
    }

    const std::vector<Json>* toolCalls = delta->optArray("tool_calls");
    if (!toolCalls) return;

    for (const Json& entry : *toolCalls) {
        if (!entry.isObject()) continue;
        Slot& target = slots_[entry.optInt("index")];  // 没带 index 的块都并进 0 号

        if (const std::string* id = entry.optString("id")) {
            if (!id->empty()) target.id = *id;
        }

        const Json* function = entry.optObject("function");
        if (!function) continue;

        // name 与 arguments 都是分块增量，要一路拼起来才是完整的工具调用
        if (const std::string* name = function->optString("name")) target.name += *name;
        if (const std::string* arguments = function->optString("arguments")) {
            target.arguments += *arguments;
            if (callbacks_.onToolCallDelta && !arguments->empty())
                callbacks_.onToolCallDelta(target.name, *arguments);
        }
    }
}

ChatResult ChatStreamAccumulator::take() {
    for (auto& [index, slot] : slots_) {
        ToolCall call;
        call.id = slot.id.empty() ? "call_" + std::to_string(index) : slot.id;
        call.name = slot.name;
        call.arguments = slot.arguments;
        result_.toolCalls.push_back(std::move(call));
    }
    slots_.clear();

    ChatResult out = std::move(result_);
    result_ = ChatResult();
    done_ = false;
    return out;
}

#ifdef _WIN32

namespace {

// 句柄包装、系统错误文案、读数据这些都在 net（http_win.h）里。
// 这个文件只留 AI 接口特有的两件事：按 ApiConfig 配超时，以及哪些地址允许明文。

bool isLoopbackHost(const std::string& authority) {
    const std::string host = toLower(authority);
    if (host == "localhost" || host == "127.0.0.1" || host == "[::1]" || host == "::1")
        return true;
    return startsWith(host, "127.");
}

// 三段超时各是各的：连接 15 秒够了，发送要 30 秒（带工具定义的请求体不小），
// 读取那段是 SSE 两块之间的最长等待，不能跟着总超时一起收紧。
net::Handle openSession(const ApiConfig& config) {
    const std::wstring agent = toWide(config.userAgent);
    net::Handle session(net::openSession(agent.c_str(), config.connectTimeoutMs,
                                         config.connectTimeoutMs, config.sendTimeoutMs,
                                         config.idleTimeoutMs));
    if (!session) throw Error("初始化 HTTP 会话失败：" + net::lastErrorText());
    return session;
}

struct SimpleUrl {
    std::wstring host;
    std::wstring path;
    int port = 443;
    bool https = true;
};

// scheme + authority + port：模型列表和对话接口只差 path 怎么补、出错怎么报
bool parseUrlParts(const std::string& text, std::string& authority, std::string& path, int& port,
                   bool& https) {
    std::string rest = trim(text);
    if (startsWith(rest, "https://")) {
        rest = rest.substr(8);
        https = true;
        port = 443;
    } else if (startsWith(rest, "http://")) {
        rest = rest.substr(7);
        https = false;
        port = 80;
    } else {
        https = true;
        port = 443;
    }

    const std::size_t slash = rest.find('/');
    authority = slash == std::string::npos ? rest : rest.substr(0, slash);
    path = slash == std::string::npos ? std::string() : rest.substr(slash);

    // 端口只认最后一处冒号，且不能落在 IPv6 的方括号里
    if (!authority.empty() && authority.back() != ']') {
        const std::size_t colon = authority.rfind(':');
        if (colon != std::string::npos) {
            const std::string digits = authority.substr(colon + 1);
            if (!digits.empty() && std::all_of(digits.begin(), digits.end(),
                                               [](unsigned char c) { return c >= '0' && c <= '9'; })) {
                const int value = std::atoi(digits.c_str());
                if (value > 0 && value < 65536) {
                    port = value;
                    authority.erase(colon);
                }
            }
        }
    }
    return !authority.empty();
}

// 只拆 host/port/path，不像 Client::parseUrl 那样补 /chat/completions
bool parseHttpUrl(const std::string& text, SimpleUrl& out, std::string& error) {
    if (trim(text).empty()) {
        error = "地址为空";
        return false;
    }
    std::string authority, path;
    if (!parseUrlParts(text, authority, path, out.port, out.https)) {
        error = "地址缺少主机名";
        return false;
    }
    if (!out.https && !isLoopbackHost(authority)) {
        error = "模型列表地址必须使用 HTTPS（本机地址除外）";
        return false;
    }
    out.host = toWide(authority);
    out.path = toWide(path.empty() ? "/" : path);
    return true;
}

}  // namespace

ModelCatalog listModels(const ApiConfig& config, const std::string& url) {
    ModelCatalog result;
    if (config.apiKey.empty()) {
        result.error = "先填写 API Key";
        return result;
    }

    SimpleUrl target;
    std::string error;
    if (!parseHttpUrl(url, target, error)) {
        result.error = error;
        return result;
    }

    try {
        const std::wstring agent = toWide(config.userAgent);
        net::Request spec;
        spec.userAgent = agent.c_str();
        spec.host = target.host.c_str();
        spec.path = target.path.c_str();
        spec.port = target.port;
        spec.https = target.https;
        spec.timeoutMs = config.connectTimeoutMs;
        spec.sendTimeoutMs = config.sendTimeoutMs;
        spec.receiveTimeoutMs = config.idleTimeoutMs;
        spec.connectError = "连接失败";
        spec.requestError = "创建请求失败";
        spec.headers = L"Accept: application/json\r\n";
        spec.headers += L"Authorization: Bearer " + toWide(config.apiKey) + L"\r\n";
        if (!config.sessionId.empty())
            spec.headers += L"x-opencode-session: " + toWide(config.sessionId) + L"\r\n";

        const net::Response response = net::send(spec);
        perfAppend("mark sent");
        if (!response.ok) {
            result.error = response.error;
            return result;
        }
        const std::string body = response.body;
        if (response.status < 200 || response.status >= 300) {
            result.error = "HTTP " + std::to_string(response.status) +
                           (body.empty() ? std::string() : "：" + body.substr(0, 200));
            return result;
        }

        Json root;
        std::string parseError;
        if (!Json::parse(body, root, &parseError)) {
            result.error = "模型列表不是合法 JSON：" + parseError;
            return result;
        }
        // 字段名各家不一样：OpenAI 系叫 data，另一些叫 models
        const std::vector<Json>* list = root.optArray("data");
        if (!list) list = root.optArray("models");
        if (!list) {
            result.error = "模型列表格式不认识（缺少 data 数组）";
            return result;
        }

        for (const Json& item : *list) {
            if (!item.isObject()) continue;
            const std::string* id = item.optString("id");
            if (!id || id->empty()) continue;

            // 有 supported_endpoints 的（Command Code）只保留支持 chat/completions 的，
            // 否则选了 Claude 会在 /chat/completions 上直接 400
            if (const std::vector<Json>* endpoints = item.optArray("supported_endpoints")) {
                bool supported = false;
                for (const Json& entry : *endpoints) {
                    if (entry.isString() &&
                        entry.asString().find("chat/completions") != std::string::npos) {
                        supported = true;
                        break;
                    }
                }
                if (!supported) continue;
            }
            result.ids.push_back(*id);
        }
        result.ok = true;
        if (result.ids.empty()) result.error = "模型列表为空";
        return result;
    } catch (const std::exception& e) {
        result.error = e.what();
        return result;
    }
}

Client::Client(ApiConfig config) : config_(std::move(config)) {}

Client::~Client() = default;

Client::Url Client::parseUrl(const std::string& baseUrl) {
    Url url;
    if (trim(baseUrl).empty()) throw Error("未配置 API 地址");

    std::string authority, path;
    if (!parseUrlParts(baseUrl, authority, path, url.port, url.https))
        throw Error("API 地址缺少主机名");

    // 明文 HTTP 只允许本机（Ollama / vLLM 常见），其它地址一律要求 HTTPS，
    // 避免 API Key 在网络上裸奔
    if (!url.https && !isLoopbackHost(authority)) {
        throw Error("AI 接口必须使用 HTTPS（本机地址除外）");
    }

    while (!path.empty() && path.back() == '/') path.pop_back();
    if (!endsWith(path, "/chat/completions")) path += "/chat/completions";
    if (path.empty() || path.front() != '/') path.insert(path.begin(), '/');

    url.host = toWide(authority);
    url.path = toWide(path);
    return url;
}

std::string Client::buildBody(const ApiConfig& config, const std::vector<Message>& messages,
                              const std::vector<ToolSpec>& tools) {
    Json body = Json::object();
    body["model"] = Json::string(config.model);
    body["stream"] = Json::boolean(true);
    if (config.includeUsage) {
        body["stream_options"]["include_usage"] = Json::boolean(true);
    }

    Json list = Json::array();
    for (const Message& message : messages) {
        Json entry = Json::object();
        switch (message.role) {
            case Message::Role::System: entry["role"] = Json::string("system"); break;
            case Message::Role::User: entry["role"] = Json::string("user"); break;
            case Message::Role::Assistant: entry["role"] = Json::string("assistant"); break;
            case Message::Role::Tool: entry["role"] = Json::string("tool"); break;
        }

        const bool hasToolCalls = !message.toolCalls.empty();
        // assistant 带 tool_calls 时，部分实现不接受空 content 字段
        if (!message.content.empty() || !hasToolCalls) {
            entry["content"] = Json::string(message.content);
        }
        if (!message.toolCallId.empty()) {
            entry["tool_call_id"] = Json::string(message.toolCallId);
        }
        if (hasToolCalls) {
            Json calls = Json::array();
            for (const ToolCall& call : message.toolCalls) {
                Json item = Json::object();
                item["id"] = Json::string(call.id);
                item["type"] = Json::string("function");
                item["function"]["name"] = Json::string(call.name);
                item["function"]["arguments"] = Json::string(call.arguments);
                calls.push(std::move(item));
            }
            entry["tool_calls"] = std::move(calls);
        }
        list.push(std::move(entry));
    }
    body["messages"] = std::move(list);

    if (!tools.empty()) {
        Json specs = Json::array();
        for (const ToolSpec& tool : tools) {
            Json item = Json::object();
            item["type"] = Json::string("function");
            item["function"]["name"] = Json::string(tool.name);
            item["function"]["description"] = Json::string(tool.description);
            item["function"]["parameters"] = tool.parameters;
            specs.push(std::move(item));
        }
        body["tools"] = std::move(specs);
        // 逐步确认的安全模型下，并行调用会让审批队列难以表达，明确关闭
        body["parallel_tool_calls"] = Json::boolean(false);
    }

    return body.dump();
}

ChatResult Client::chat(const std::vector<Message>& messages, const std::vector<ToolSpec>& tools,
                        ChatStreamAccumulator::Callbacks callbacks,
                        const std::function<bool()>& shouldCancel) {
    if (config_.apiKey.empty()) throw Error("未配置 API Key：请在设置中填写");
    if (config_.model.empty()) throw Error("未配置模型名称");

    const Url url = parseUrl(config_.baseUrl);
    net::Handle session = openSession(config_);

    net::Handle connection(WinHttpConnect(session.get(), url.host.c_str(),
                                          static_cast<INTERNET_PORT>(url.port), 0));
    if (!connection) throw Error("连接 AI 服务失败：" + net::lastErrorText());

    const std::string body = buildBody(config_, messages, tools);

    // 显式 identity：WINHTTP_OPTION_DECOMPRESSION 要 Win8.1+，Win7 上解不了 gzip
    std::wstring headers = L"Content-Type: application/json\r\n";
    headers += L"Accept: text/event-stream\r\n";
    headers += L"Accept-Encoding: identity\r\n";
    headers += L"Authorization: Bearer " + toWide(config_.apiKey) + L"\r\n";
    // OpenCode Go 用这个头做路由和提示缓存；别的服务商不认识也无所谓，
    // 所以只在调用方显式给了 sessionId 时才发
    if (!config_.sessionId.empty()) {
        headers += L"x-opencode-session: " + toWide(config_.sessionId) + L"\r\n";
    }

    net::Handle request;
    for (int attempt = 0;; ++attempt) {
        if (shouldCancel && shouldCancel()) {
            ChatResult cancelled;
            cancelled.cancelled = true;
            return cancelled;
        }
        request.reset(WinHttpOpenRequest(connection.get(), L"POST", url.path.c_str(), nullptr,
                                         WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         url.https ? WINHTTP_FLAG_SECURE : 0));
        if (!request) throw Error("创建 HTTP 请求失败：" + net::lastErrorText());
        perfAppend("mark send");
        if (WinHttpSendRequest(request.get(), headers.c_str(), static_cast<DWORD>(headers.size()),
                               const_cast<char*>(body.data()), static_cast<DWORD>(body.size()),
                               static_cast<DWORD>(body.size()), 0)) break;
        const DWORD code = GetLastError();
        // 只重试尚未连接到 API 的请求。发送结果不明或已开始流式返回时不重放 POST。
        if ((code != ERROR_WINHTTP_CANNOT_CONNECT && code != ERROR_WINHTTP_NAME_NOT_RESOLVED) ||
            !ReconnectPolicy::shouldRetry(attempt)) {
            throw Error("发送 AI 请求失败：" + net::lastErrorText());
        }
        perfAppend("mark connect-retry");
        request.reset();
        const ULONGLONG deadline = GetTickCount64() + ReconnectPolicy::delayMs(attempt);
        while (GetTickCount64() < deadline && !(shouldCancel && shouldCancel())) Sleep(50);
    }
    if (!WinHttpReceiveResponse(request.get(), nullptr)) {
        throw Error("读取 AI 响应失败：" + net::lastErrorText());
    }

    perfAppend("mark received");
    const DWORD status = net::queryStatus(request.get());
    if (status < 200 || status >= 300) {
        const std::string text = net::readAll(request.get(), 1024u * 1024u);
        std::string detail = text;
        Json parsed;
        if (Json::parse(text, parsed)) {
            if (const Json* error = parsed.find("error")) {
                if (const std::string* message = error->optString("message")) detail = *message;
            }
        }
        if (detail.size() > 400) detail.resize(400);
        throw Error("AI 服务返回 HTTP " + std::to_string(status) +
                    (detail.empty() ? std::string() : "：" + detail));
    }

    ChatStreamAccumulator accumulator(std::move(callbacks));
    SseDecoder decoder;
    decoder.setHandler([&accumulator](const std::string& event, const std::string& data) {
        accumulator.handle(event, data);
    });

    bool cancelled = false;
    char buffer[16384];
    for (;;) {
        if (shouldCancel && shouldCancel()) {
            cancelled = true;
            break;
        }
        std::size_t got = 0;
        bool ended = false;
        if (!net::readSome(request.get(), buffer, sizeof(buffer), got, ended)) {
            // 读失败也可能是用户按了停止：先分清，否则「停止」会变成一条红色错误
            if (shouldCancel && shouldCancel()) {
                cancelled = true;
                break;
            }
            throw Error("读取 AI 响应失败：" + net::lastErrorText());
        }
        if (ended) break;  // 服务端把响应发完了
        perfAppend("read bytes=" + std::to_string(static_cast<unsigned long>(got)));
        decoder.feed(std::string_view(buffer, got));
    }
    decoder.finish();

    ChatResult result = accumulator.take();
    result.cancelled = cancelled;
    if (!result.error.empty()) throw Error("AI 服务返回错误：" + result.error);
    return result;
}

#else  // !_WIN32

Client::Client(ApiConfig config) : config_(std::move(config)) {}
Client::~Client() = default;

ChatResult Client::chat(const std::vector<Message>&, const std::vector<ToolSpec>&,
                        ChatStreamAccumulator::Callbacks, const std::function<bool()>&) {
    throw Error("AI 功能目前仅支持 Windows");
}

#endif

}  // namespace rshell::ai

// util.cpp
#include "util.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

// 这里不出现 <iostream> / <sstream> / <fstream>：util 是每个人都链的编译单元，
// 一旦它引用这些，没有控制台的 GUI 也得背上 iostream + locale 那一整套。
// 控制台输入输出在 console_io.cpp（只编进 CLI），日志走 stderr，
// 文件读写用下面的 BinaryFile（stdio 的 FILE，不拖 locale）。
#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <sys/ioctl.h>
#include <sys/types.h>  // off_t / fseeko / ftello（续传偏移可以超过 2 GB，long 不够）
#include <unistd.h>
#endif

namespace rshell {

// ---------------------------------------------------------------- 字符串
std::string trim(std::string_view s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return std::string(s.substr(b, e - b));
}

std::string toLower(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool iequals(std::string_view a, std::string_view b) {
    return a.size() == b.size() && toLower(a) == toLower(b);
}

bool startsWith(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

bool endsWith(std::string_view s, std::string_view suffix) {
    return s.size() >= suffix.size() &&
           s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::vector<std::string> split(std::string_view s, char sep) {
    std::vector<std::string> out;
    size_t start = 0;
    while (true) {
        size_t pos = s.find(sep, start);
        if (pos == std::string_view::npos) {
            out.emplace_back(s.substr(start));
            break;
        }
        out.emplace_back(s.substr(start, pos - start));
        start = pos + 1;
    }
    return out;
}

std::vector<std::string> splitFields(std::string_view text) {
    // 和 `while (iss >> word)` 等价：跳过任意个空白，取到下一个空白为止。
    std::vector<std::string> out;
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
        const std::size_t start = i;
        while (i < text.size() && !std::isspace(static_cast<unsigned char>(text[i]))) ++i;
        if (i > start) out.emplace_back(text.substr(start, i - start));
    }
    return out;
}

std::string join(const std::vector<std::string>& parts, std::string_view sep) {
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) out += sep;
        out += parts[i];
    }
    return out;
}

std::string replaceAll(std::string s, std::string_view from, std::string_view to) {
    if (from.empty()) return s;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

namespace {
// chars 很短（1~5 个字符），逐个比对比建位图 + SIMD 分派划算得多
bool inChars(std::string_view chars, char c) { return chars.find(c) != std::string_view::npos; }
bool inChars(std::wstring_view chars, wchar_t c) { return chars.find(c) != std::wstring_view::npos; }
}  // namespace

std::size_t findFirstOf(std::string_view text, std::string_view chars, std::size_t from) {
    for (std::size_t i = from; i < text.size(); ++i) {
        if (inChars(chars, text[i])) return i;
    }
    return std::string::npos;
}

std::size_t findFirstNotOf(std::string_view text, std::string_view chars, std::size_t from) {
    for (std::size_t i = from; i < text.size(); ++i) {
        if (!inChars(chars, text[i])) return i;
    }
    return std::string::npos;
}

std::size_t findLastOf(std::string_view text, std::string_view chars) {
    for (std::size_t i = text.size(); i > 0; --i) {
        if (inChars(chars, text[i - 1])) return i - 1;
    }
    return std::string::npos;
}

std::size_t findLastNotOf(std::string_view text, std::string_view chars) {
    for (std::size_t i = text.size(); i > 0; --i) {
        if (!inChars(chars, text[i - 1])) return i - 1;
    }
    return std::string::npos;
}

std::size_t findLastOfW(std::wstring_view text, std::wstring_view chars) {
    for (std::size_t i = text.size(); i > 0; --i) {
        if (inChars(chars, text[i - 1])) return i - 1;
    }
    return std::string::npos;
}

std::string base64Encode(const void* bytes, size_t len) {
    const unsigned char* data = static_cast<const unsigned char*>(bytes);
    static const char* table =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((len + 2) / 3 * 4);
    size_t i = 0;
    while (i + 2 < len) {
        unsigned int v = (static_cast<unsigned int>(data[i]) << 16) |
                         (static_cast<unsigned int>(data[i + 1]) << 8) |
                         static_cast<unsigned int>(data[i + 2]);
        out += table[(v >> 18) & 0x3F];
        out += table[(v >> 12) & 0x3F];
        out += table[(v >> 6) & 0x3F];
        out += table[v & 0x3F];
        i += 3;
    }
    if (i < len) {
        unsigned int v = static_cast<unsigned int>(data[i]) << 16;
        if (i + 1 < len) v |= static_cast<unsigned int>(data[i + 1]) << 8;
        out += table[(v >> 18) & 0x3F];
        out += table[(v >> 12) & 0x3F];
        out += (i + 1 < len) ? table[(v >> 6) & 0x3F] : '=';
        out += '=';
    }
    return out;
}

void appendHex(unsigned char byte, std::string& out, bool uppercase) {
    static const char* lower = "0123456789abcdef";
    static const char* upper = "0123456789ABCDEF";
    const char* table = uppercase ? upper : lower;
    out.push_back(table[byte >> 4]);
    out.push_back(table[byte & 0x0F]);
}

std::string hexEncode(const void* data, std::size_t bytes, bool uppercase) {
    const unsigned char* p = static_cast<const unsigned char*>(data);
    std::string out;
    out.reserve(bytes * 2);
    for (std::size_t i = 0; i < bytes; ++i) appendHex(p[i], out, uppercase);
    return out;
}

namespace {
// Base64 字符 -> 6 位值，认不出返回 -1（'=' 和空白由调用方先跳过）
int base64Value(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}
}  // namespace

std::vector<unsigned char> base64Decode(std::string_view text) {
    // PEM 里的 base64 每 70 字符换行，所以换行/空格/填充的 '=' 一律跳过。
    // 遇到不是 base64 的字符就返回空：调用方要的是「这段到底是不是 base64」。
    std::vector<unsigned char> out;
    out.reserve(text.size() / 4 * 3 + 3);
    int buffer = 0;
    int bits = 0;
    for (const char c : text) {
        if (c == '=' || c == '\r' || c == '\n' || c == ' ' || c == '\t') continue;
        const int value = base64Value(c);
        if (value < 0) return {};
        buffer = (buffer << 6) | value;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<unsigned char>((buffer >> bits) & 0xFF));
        }
    }
    return out;
}

std::wstring toWide(std::string_view utf8) {
#ifdef _WIN32
    if (utf8.empty()) return {};
    const int len = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                                        nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<std::size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), len);
    return out;
#else
    return std::wstring(utf8.begin(), utf8.end());
#endif
}

std::string toUtf8(std::wstring_view wide) {
#ifdef _WIN32
    if (wide.empty()) return {};
    const int len = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                                        nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<std::size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), len,
                        nullptr, nullptr);
    return out;
#else
    return std::string(wide.begin(), wide.end());
#endif
}

std::string truncateUtf8(std::string_view text, std::size_t maxBytes, bool& truncated) {
    truncated = text.size() > maxBytes;
    if (!truncated) return std::string(text);
    std::size_t cut = maxBytes;
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) --cut;
    return std::string(text.substr(0, cut));
}

// ---------------------------------------------------------------- 本地路径
namespace {

bool isEnvNameChar(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

std::string envValue(const std::string& name) {
    if (name.empty()) return {};
    const char* v = std::getenv(name.c_str());
    return v ? std::string(v) : std::string();
}

std::string expandVariables(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size();) {
        if (in[i] == '$' && i + 1 < in.size()) {
            if (in[i + 1] == '{') {
                size_t close = in.find('}', i + 2);
                if (close != std::string::npos) {
                    out += envValue(in.substr(i + 2, close - i - 2));
                    i = close + 1;
                    continue;
                }
            } else if (isEnvNameChar(in[i + 1])) {
                size_t j = i + 1;
                while (j < in.size() && isEnvNameChar(in[j])) ++j;
                out += envValue(in.substr(i + 1, j - i - 1));
                i = j;
                continue;
            }
        }
        if (in[i] == '%' && i + 1 < in.size()) {
            size_t close = in.find('%', i + 1);
            if (close != std::string::npos && close > i + 1) {
                std::string name = in.substr(i + 1, close - i - 1);
                bool valid = std::all_of(name.begin(), name.end(), isEnvNameChar);
                if (valid) {
                    out += envValue(name);
                    i = close + 1;
                    continue;
                }
            }
        }
        out += in[i++];
    }
    return out;
}

}  // namespace

std::string expandPath(const std::string& in) {
    if (in.empty()) return in;
    std::string out = in;
    if (out == "~") {
        out = homeDirectory();
    } else if (startsWith(out, "~/") || startsWith(out, "~\\")) {
        out = homeDirectory() + out.substr(1);
    }
    return expandVariables(out);
}

fs::path utf8ToPath(const std::string& utf8) { return fs::u8path(utf8); }

std::string pathToUtf8(const fs::path& p) { return p.u8string(); }

std::string homeDirectory() {
#ifdef _WIN32
    std::string profile = envValue("USERPROFILE");
    if (!profile.empty()) return profile;
    std::string drive = envValue("HOMEDRIVE");
    std::string path = envValue("HOMEPATH");
    if (!drive.empty() || !path.empty()) return drive + path;
#else
    std::string home = envValue("HOME");
    if (!home.empty()) return home;
#endif
    return ".";
}

// ---------------------------------------------------------------- 文件读写
namespace {

#ifdef _WIN32
// 宽字符打开：ANSI 版 fopen 吃当前代码页，中文用户名/中文文件名在代码页不是
// GBK 的机器上会打不开。原来 std::ifstream(fs::path) 正是靠宽字符才没这个问题。
std::FILE* openHandle(const std::string& pathUtf8, const wchar_t* mode) {
    const std::wstring wide = toWide(pathUtf8);
    return wide.empty() ? nullptr : _wfopen(wide.c_str(), mode);
}
#else
std::FILE* openHandle(const std::string& pathUtf8, const char* mode) {
    return pathUtf8.empty() ? nullptr : std::fopen(pathUtf8.c_str(), mode);
}
#endif

}  // namespace

BinaryFile::~BinaryFile() { close(); }

BinaryFile::BinaryFile(BinaryFile&& other) noexcept : handle_(other.handle_) {
    other.handle_ = nullptr;
}

BinaryFile& BinaryFile::operator=(BinaryFile&& other) noexcept {
    if (this != &other) {
        close();
        handle_ = other.handle_;
        other.handle_ = nullptr;
    }
    return *this;
}

bool BinaryFile::openRead(const std::string& pathUtf8) {
    close();
    handle_ = openHandle(pathUtf8, L"rb");
    return handle_ != nullptr;
}

bool BinaryFile::openWrite(const std::string& pathUtf8, bool append) {
    close();
    handle_ = openHandle(pathUtf8, append ? L"ab" : L"wb");
    return handle_ != nullptr;
}

void BinaryFile::close() {
    if (handle_) {
        std::fclose(handle_);
        handle_ = nullptr;
    }
}

std::size_t BinaryFile::read(void* dst, std::size_t bytes) {
    if (!handle_ || bytes == 0) return 0;
    return std::fread(dst, 1, bytes, handle_);
}

bool BinaryFile::write(const void* src, std::size_t bytes) {
    if (!handle_) return false;
    if (bytes == 0) return true;  // 空串也算写成功，和 out << "" 一样
    return std::fwrite(src, 1, bytes, handle_) == bytes;
}

bool BinaryFile::flush() { return handle_ != nullptr && std::fflush(handle_) == 0; }

bool BinaryFile::seek(std::uint64_t offset) {
    if (!handle_) return false;
#ifdef _WIN32
    return _fseeki64(handle_, static_cast<long long>(offset), SEEK_SET) == 0;
#else
    return fseeko(handle_, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
}

bool BinaryFile::size(std::uint64_t& bytes) const {
    if (!handle_) return false;
#ifdef _WIN32
    if (_fseeki64(handle_, 0, SEEK_END) != 0) return false;
    const long long end = _ftelli64(handle_);
    _fseeki64(handle_, 0, SEEK_SET);
#else
    if (fseeko(handle_, 0, SEEK_END) != 0) return false;
    const off_t end = ftello(handle_);
    fseeko(handle_, 0, SEEK_SET);
#endif
    if (end < 0) return false;
    bytes = static_cast<std::uint64_t>(end);
    return true;
}

bool BinaryFile::error() const { return handle_ != nullptr && std::ferror(handle_) != 0; }

bool BinaryFile::readAll(std::string& out) {
    out.clear();
    if (!handle_) return false;
    char buf[64 * 1024];
    for (;;) {
        const std::size_t got = std::fread(buf, 1, sizeof(buf), handle_);
        out.append(buf, got);
        if (got != sizeof(buf)) break;
    }
    if (error()) {
        out.clear();
        return false;
    }
    return true;
}

bool readFileBytes(const std::string& pathUtf8, std::string& out) {
    BinaryFile file;
    return file.openRead(pathUtf8) && file.readAll(out);
}

bool writeFileBytes(const std::string& pathUtf8, std::string_view data) {
    BinaryFile file;
    return file.openWrite(pathUtf8) && file.write(data.data(), data.size());
}

bool appendFileBytes(const std::string& pathUtf8, std::string_view data) {
    BinaryFile file;
    return file.openWrite(pathUtf8, true) && file.write(data.data(), data.size());
}

bool readFileLines(const std::string& pathUtf8, std::vector<std::string>& out) {
    std::string text;
    if (!readFileBytes(pathUtf8, text)) return false;
    out.clear();
    // 照搬 while (getline(in, line))：按 '\n' 切，行尾的 '\r' 去掉，
    // 文件以换行结尾时不会多出一个空行。
    std::size_t start = 0;
    for (;;) {
        const std::size_t nl = text.find('\n', start);
        if (nl == std::string::npos) break;
        std::string_view line(text.data() + start, nl - start);
        if (!line.empty() && line.back() == '\r') line = line.substr(0, line.size() - 1);
        out.emplace_back(line);
        start = nl + 1;
    }
    if (start < text.size()) {  // 末行没有换行结尾
        std::string_view line(text.data() + start, text.size() - start);
        if (!line.empty() && line.back() == '\r') line = line.substr(0, line.size() - 1);
        out.emplace_back(line);
    }
    return true;
}

// ---------------------------------------------------------------- 配置文件

std::string settingsPath(const char* envVar, const std::string& suffix) {
    if (envVar) {
        const std::string override = envValue(envVar);
        if (!override.empty()) return override;
    }
    std::string base = homeDirectory();
    if (!suffix.empty() && suffix.front() != '/') base += '/';
    return base + suffix;
}

bool ensureParentDir(const fs::path& file, std::string* error) {
    const fs::path parent = file.parent_path();
    if (parent.empty()) return true;
    std::error_code ec;
    fs::create_directories(parent, ec);
    if (ec) {
        if (error) *error = "无法创建目录 " + pathToUtf8(parent) + "：" + ec.message();
        return false;
    }
    return true;
}

bool writeFileAtomic(const fs::path& file, const std::string& data, std::string* error) {
    if (!ensureParentDir(file, error)) return false;
    fs::path temp = file;
    temp += fs::path(".tmp");

    {
        BinaryFile out;  // 出作用域就 fclose，替换这一步不会拿着一个还开着的文件
        if (!out.openWrite(pathToUtf8(temp))) {
            if (error) *error = "无法写入 " + pathToUtf8(temp) + "（目录不可写？）";
            return false;
        }
        if (!out.write(data.data(), data.size())) {
            out.close();
            std::error_code ec;
            fs::remove(temp, ec);
            if (error) *error = "写入 " + pathToUtf8(temp) + " 失败（磁盘已满？）";
            return false;
        }
    }

#ifdef _WIN32
    // WRITE_THROUGH：返回时数据已经在盘上，替换这一步不会留下半截文件
    if (!MoveFileExW(temp.c_str(), file.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD code = GetLastError();
        std::error_code ec;
        fs::remove(temp, ec);
        if (error)
            *error = "替换 " + pathToUtf8(file) + " 失败：" +
                     std::system_category().message(static_cast<int>(code));
        return false;
    }
#else
    std::error_code ec;
    fs::rename(temp, file, ec);
    if (ec) {
        fs::remove(temp, ec);
        if (error) *error = "替换 " + pathToUtf8(file) + " 失败：" + ec.message();
        return false;
    }
#endif
    return true;
}

bool parseBoolFlag(std::string_view value, bool fallback) {
    if (value.empty()) return fallback;
    if (value == "1" || iequals(value, "true") || iequals(value, "yes") || iequals(value, "on"))
        return true;
    if (value == "0" || iequals(value, "false") || iequals(value, "no") || iequals(value, "off"))
        return false;
    return fallback;
}

int parseIntRange(std::string_view value, int fallback, int min, int max) {
    const std::string text = trim(value);
    if (text.empty()) return fallback;
    try {
        std::size_t used = 0;
        const int parsed = std::stoi(text, &used);
        if (used != text.size()) return fallback;  // "12abc" 不是数字，别当成 12
        if (parsed < min || parsed > max) return fallback;
        return parsed;
    } catch (const std::exception&) {
        return fallback;
    }
}

// ---------------------------------------------------------------- 远端路径
// ---------------------------------------------------------------- 粘贴文本
std::string normalizePasteText(const std::string& text, bool bracketedPaste) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\r') {
            out.push_back('\r');
            if (i + 1 < text.size() && text[i + 1] == '\n') ++i;  // CRLF 只算一次回车
        } else if (c == '\n') {
            out.push_back('\r');
        } else if (c == '\x1b' && bracketedPaste) {
            continue;  // 见 util.h 里的说明：防止内容伪造 ESC[201~ 提前结束粘贴
        } else {
            out.push_back(c);
        }
    }
    return out;
}

// OSC 7 钩子注入脚本。printf 的格式串里只能有一层反斜杠：远端 printf 收到 \033
// 才会吐出 ESC，写成 \\033 就变成字面文本，屏幕上会露出 "\033[1A" 这种东西。
std::string buildCwdHookScript(int eraseLines) {
    const int n = eraseLines < 1 ? 1 : eraseLines;
    std::string script = "printf '\\033[" + std::to_string(n) + "A\\r\\033[J'; ";
    script +=
        // 钩子本体：每次画提示符前把 $PWD 用 OSC 7 报给本端（file://host/path）
        "__rshell_cwd(){ printf '\\033]7;file://%s%s\\033\\\\' \"${HOSTNAME:-localhost}\" \"$PWD\"; }; "
        "if [ -n \"${BASH_VERSION-}\" ]; then "
        "PROMPT_COMMAND=\"__rshell_cwd${PROMPT_COMMAND:+; $PROMPT_COMMAND}\"; "
        // 数组追加只有 zsh 认；ash 会连未执行的分支一起解析，直接写 +=(...) 会语法错误。
        // 用 eval 把 zsh 专用语法藏进字符串里，ash 只看到一条普通命令。
        "elif [ -n \"${ZSH_VERSION-}\" ]; then eval 'precmd_functions+=(__rshell_cwd)'; "
        // ash/dash/ksh 没有提示符钩子，包装 cd 在每次切换目录后上报。
        "else cd(){ command cd \"$@\"&&__rshell_cwd;}; fi; "
        "__rshell_cwd; printf '\\r\\033[2K'";
    return script;
}

// 收尾命令：stty echo 恢复回显，printf 把光标拉回行首并清掉当前行。
// 注意字符串里的 \\r / \\033 是给远端 printf 的转义文本（运行时是反斜杠 + 字母），
// 绝不能写成 "\r" / "\033"，那是真实的 CR / ESC 字节，会把这一行拆成两行。
std::string buildCwdHookRestoreEcho() { return "stty echo; printf '\\r\\033[2K'"; }

std::string buildCwdHookInput(const std::string& command, const std::string& historyTag) {
    if (historyTag.empty() || !std::all_of(historyTag.begin(), historyTag.end(), [](unsigned char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                   (c >= '0' && c <= '9') || c == '-';
        }) || findFirstOf(command, "\r\n\x1b") != std::string::npos || command.find('\0') != std::string::npos)
        throw Error("无效的 shell 初始化命令或历史标记");
    const std::string marker = " # __rshell_init_" + historyTag;
    std::string function = "__rshell_hist_" + historyTag;
    std::replace(function.begin(), function.end(), '-', '_');
    // Bash 4.4 执行期间的 HISTCMD 可能比实际历史编号多 1，不能用它定位。
    // 从同一条已匹配标记的历史输出取实际编号；临时变量限制在唯一函数内。
    // 这条初始化命令会在交互式 shell 里被回显/执行，必须控制长度：
    // OpenWrt 的 BusyBox ash 行编辑上限是 512 字节（FEATURE_EDITING_MAX_LEN=512），
    // 超长会被截断并留下一个 "> " 续行提示符。这里用短变量名/紧凑写法，
    // 让包裹后的第一阶段也稳定低于 512。
    return " if [ -n \"${BASH_VERSION-}\" ];then " + function +
        "(){ local l n;l=\"$(HISTTIMEFORMAT= builtin history 1)\";"
        "case \"$l\" in *'" + marker + "')"
        "l=\"${l#\"${l%%[0-9]*}\"}\";n=\"${l%%[[:space:]]*}\";"
        "builtin history -d \"${n%\\*}\" 2>/dev/null||:;;esac;};" +
        function + ";unset -f " + function + ";fi; " + command + marker;
}

bool isAbsoluteRemotePath(const std::string& p) { return !p.empty() && p[0] == '/'; }

std::string normalizeRemotePath(const std::string& p) {
    if (p.empty()) return ".";
    bool absolute = p[0] == '/';
    std::vector<std::string> stack;
    for (const auto& part : split(p, '/')) {
        if (part.empty() || part == ".") continue;
        if (part == "..") {
            if (!stack.empty() && stack.back() != "..") {
                stack.pop_back();
            } else if (!absolute) {
                stack.push_back("..");
            }
            continue;
        }
        stack.push_back(part);
    }
    if (stack.empty()) return absolute ? "/" : ".";
    std::string out = absolute ? "/" : "";
    out += join(stack, "/");
    return out;
}

std::string remoteJoin(const std::string& base, const std::string& rel) {
    if (rel.empty()) return normalizeRemotePath(base);
    if (isAbsoluteRemotePath(rel)) return normalizeRemotePath(rel);
    if (base.empty()) return normalizeRemotePath(rel);
    if (base == "/") return normalizeRemotePath("/" + rel);
    return normalizeRemotePath(base + "/" + rel);
}

std::string remoteBaseName(const std::string& path) {
    std::string p = path;
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    if (p == "/" || p.empty()) return p.empty() ? "." : "/";
    const size_t pos = findLastOf(p, "/");
    return (pos == std::string::npos) ? p : p.substr(pos + 1);
}

std::string localBaseName(const std::string& path) {
    const size_t pos = findLastOf(path, "/\\");
    return (pos == std::string::npos) ? path : path.substr(pos + 1);
}

std::string remoteDirName(const std::string& path) {
    std::string p = path;
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    const size_t pos = findLastOf(p, "/");
    if (pos == std::string::npos) return ".";
    if (pos == 0) return "/";
    return p.substr(0, pos);
}

void validateRemotePath(const std::string& p) {
    if (p.empty()) throw Error("远端路径不能为空");
    for (unsigned char c : p) {
        if (c < 0x20 || c == 0x7F) throw Error("远端路径包含非法控制字符");
    }
}

// ---------------------------------------------------------------- glob
bool globMatch(std::string_view pattern, std::string_view text) {
    size_t pi = 0, ti = 0;
    size_t star = std::string_view::npos;
    size_t starText = 0;
    while (ti < text.size()) {
        bool matched = false;
        if (pi < pattern.size()) {
            if (pattern[pi] == '\\' && pi + 1 < pattern.size()) {
                if (pattern[pi + 1] == text[ti]) {
                    pi += 2;
                    ++ti;
                    matched = true;
                }
            } else if (pattern[pi] == '?' || pattern[pi] == text[ti]) {
                ++pi;
                ++ti;
                matched = true;
            } else if (pattern[pi] == '*') {
                star = pi++;
                starText = ti;
                matched = true;
            }
        }
        if (matched) continue;
        if (star != std::string_view::npos) {
            pi = star + 1;
            ti = ++starText;
            continue;
        }
        return false;
    }
    while (pi < pattern.size() && pattern[pi] == '*') ++pi;
    return pi == pattern.size();
}

bool hasWildcard(std::string_view s) {
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\') {
            ++i;
            continue;
        }
        if (s[i] == '*' || s[i] == '?') return true;
    }
    return false;
}

// ---------------------------------------------------------------- 格式化

namespace {

// 一位小数的定点输出：放大成「十分位」整数再拆，不碰 printf 的 %f。
// printf 的浮点路径要链上它整套转换表（实测在 GUI 里占十几 KB），而这里只需要一位小数。
// 舍入规则是「正好一半往上」；printf 的 %.1f 是银行家舍入，
// 差别只在 1280 B 这种正好卡在 .x5 上的显示值（1.3 而不是 1.2）。
void appendOneDecimal(double value, std::string& out) {
    long long tenths = static_cast<long long>(value * 10.0 + 0.5);
    if (tenths < 0) tenths = 0;
    out += std::to_string(tenths / 10);
    out += '.';
    out += static_cast<char>('0' + tenths % 10);
}

}  // namespace

std::string formatBytes(std::uint64_t bytes) {
    static const char* units[] = {"B", "KiB", "MiB", "GiB", "TiB", "PiB"};
    if (bytes < 1024) return std::to_string(bytes) + " B";
    double value = static_cast<double>(bytes);
    int unit = 0;
    while (value >= 1024.0 && unit < 5) {
        value /= 1024.0;
        ++unit;
    }
    std::string out;
    out.reserve(16);
    appendOneDecimal(value, out);
    out += ' ';
    out += units[unit];
    return out;
}

std::string formatRate(double bytesPerSecond) {
    if (!(bytesPerSecond > 0.0) || !std::isfinite(bytesPerSecond)) return "--";
    return formatBytes(static_cast<std::uint64_t>(bytesPerSecond)) + "/s";
}

std::string formatDuration(std::uint64_t seconds) {
    char buf[32];
    if (seconds < 3600) {
        std::snprintf(buf, sizeof(buf), "%02llu:%02llu",
                      static_cast<unsigned long long>(seconds / 60),
                      static_cast<unsigned long long>(seconds % 60));
    } else {
        std::snprintf(buf, sizeof(buf), "%llu:%02llu:%02llu",
                      static_cast<unsigned long long>(seconds / 3600),
                      static_cast<unsigned long long>((seconds % 3600) / 60),
                      static_cast<unsigned long long>(seconds % 60));
    }
    return buf;
}

std::string formatProgress(std::uint64_t done, std::uint64_t total,
                           double bytesPerSecond, int barWidth) {
    if (barWidth < 4) barWidth = 4;
    if (total > 0 && done > total) done = total;
    double ratio = (total == 0) ? 0.0 : static_cast<double>(done) / static_cast<double>(total);

    int filled = static_cast<int>(ratio * barWidth);
    if (filled > barWidth) filled = barWidth;
    std::string bar;
    bar.reserve(static_cast<size_t>(barWidth) + 2);
    bar += '[';
    bar.append(static_cast<size_t>(filled), '=');
    if (filled < barWidth) {
        bar += '>';
        bar.append(static_cast<size_t>(barWidth - filled - 1), ' ');
    }
    bar += ']';

    // 百分比原来是 snprintf("%5.1f%%")：数字右对齐到 5 字符宽，再接一个 %
    std::string percent;
    percent.reserve(8);
    appendOneDecimal(ratio * 100.0, percent);
    if (percent.size() < 5) percent.insert(percent.begin(), 5 - percent.size(), ' ');

    std::string line;
    line.reserve(96);
    line += percent;
    line += "% ";
    line += bar;
    line += ' ';
    line += formatBytes(done);
    line += '/';
    line += formatBytes(total);
    if (bytesPerSecond > 0.0) {
        line += "  ";
        line += formatRate(bytesPerSecond);
        if (total > done) {
            double remain = static_cast<double>(total - done) / bytesPerSecond;
            line += "  ETA ";
            line += formatDuration(static_cast<std::uint64_t>(remain + 0.5));
        }
    }
    return line;
}

std::string formatMode(unsigned int mode) {
    std::string out(10, '-');
    unsigned int type = mode & 0170000;
    out[0] = (type == 0040000)   ? 'd'
             : (type == 0120000) ? 'l'
             : (type == 0010000) ? 'p'
             : (type == 0140000) ? 's'
                                 : '-';
    const char* rwx = "rwxrwxrwx";
    for (int i = 0; i < 9; ++i) {
        if (mode & (1u << (8 - i))) out[static_cast<size_t>(i) + 1] = rwx[i];
    }
    if (mode & 04000) out[3] = (out[3] == 'x') ? 's' : 'S';
    if (mode & 02000) out[6] = (out[6] == 'x') ? 's' : 'S';
    if (mode & 01000) out[9] = (out[9] == 'x') ? 't' : 'T';
    return out;
}

namespace {

// 零填充定宽十进制（年份可能超过 4 位，按实际位数写）
void appendFixedWidth(std::string& out, int value, int width) {
    char buf[16];
    int n = 0;
    if (value < 0) value = 0;
    do {
        buf[n++] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value > 0);
    while (n < width) buf[n++] = '0';
    while (n > 0) out += buf[--n];
}

// 自己拼「YYYY-MM-DD HH:MM[:SS]」。std::strftime 会连带把宽字符版 wcsftime 那一整套
// 拖进来（实测两个二进制各 ~7 KB），而我们要的只是零填充的年月日时分秒，
// locale 在这里没有意义（时间戳是给人看的，也是给日志用的，不跟着系统区域设置变）。
std::string formatLocalTime(std::time_t t, bool withSeconds) {
    std::tm tm{};
#ifdef _WIN32
    if (localtime_s(&tm, &t) != 0) return "-";
#else
    if (localtime_r(&t, &tm) == nullptr) return "-";
#endif
    std::string out;
    appendFixedWidth(out, tm.tm_year + 1900, 4);
    out += '-';
    appendFixedWidth(out, tm.tm_mon + 1, 2);
    out += '-';
    appendFixedWidth(out, tm.tm_mday, 2);
    out += ' ';
    appendFixedWidth(out, tm.tm_hour, 2);
    out += ':';
    appendFixedWidth(out, tm.tm_min, 2);
    if (withSeconds) {
        out += ':';
        appendFixedWidth(out, tm.tm_sec, 2);
    }
    return out;
}

}  // namespace

std::string formatTimestamp(std::int64_t unixSeconds) {
    return formatLocalTime(static_cast<std::time_t>(unixSeconds), false);
}

// ---------------------------------------------------------------- 数字解析

std::size_t parseDecimal(std::string_view text, double& value) {
    // 10 的幂。5^22 < 2^53，所以这张表里每一个数都是精确的，缩放一次到位。
    // 放在函数里是为了让 /OPT:REF 把表和函数一起丢掉：CLI 用不到 parseDecimal，
    // 表挂在文件级时它会被单独留在镜像里（实测 CLI 白占 512 字节）。
    static constexpr double kDecimalPower[] = {
        1.0,   1e1,   1e2,   1e3,   1e4,   1e5,   1e6,   1e7,   1e8,   1e9,
        1e10,  1e11,  1e12,  1e13,  1e14,  1e15,  1e16,  1e17,  1e18,  1e19,
        1e20,  1e21,  1e22,
    };
    // 有效数字收这么多位：uint64 装得下 19 位，收 18 位留出再乘 10 的余量。
    static constexpr int kSignificantDigits = 18;

    std::size_t i = 0;
    bool negative = false;
    if (i < text.size() && (text[i] == '+' || text[i] == '-')) {
        negative = text[i] == '-';
        ++i;
    }

    std::uint64_t mantissa = 0;  // 有效数字按出现顺序拼成的整数
    int kept = 0;                // 已经拼进 mantissa 的位数
    int extra = 0;               // 位数太多只能丢掉的位数（值按比例缩放回来）
    int fraction = 0;            // 小数点后的位数
    bool anyDigit = false;
    const auto take = [&](char c) {
        anyDigit = true;
        if (kept < kSignificantDigits) {
            mantissa = mantissa * 10 + static_cast<std::uint64_t>(c - '0');
            ++kept;
        } else {
            ++extra;
        }
    };

    while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
        take(text[i]);
        ++i;
    }
    if (i < text.size() && text[i] == '.') {
        ++i;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
            ++fraction;  // 小数点后每一位都要算进缩放，丢掉的位也一样
            take(text[i]);
            ++i;
        }
    }
    if (!anyDigit) return 0;  // 「.」单独出现，strtod 也一个字符都不吃

    int exponent = 0;
    if (i < text.size() && (text[i] == 'e' || text[i] == 'E')) {
        // 指数部分不成立时不吃这个 'e'：strtod 也停在 'e' 之前
        std::size_t j = i + 1;
        bool expNegative = false;
        if (j < text.size() && (text[j] == '+' || text[j] == '-')) {
            expNegative = text[j] == '-';
            ++j;
        }
        const std::size_t firstDigit = j;
        int power = 0;
        while (j < text.size() && text[j] >= '0' && text[j] <= '9') {
            if (power < 100000) power = power * 10 + (text[j] - '0');  // 大到能判断上溢就够了
            ++j;
        }
        if (j != firstDigit) {
            exponent = expNegative ? -power : power;
            i = j;
        }
    }

    if (mantissa == 0) {
        value = negative ? -0.0 : 0.0;
        return i;
    }
    const int scale = exponent + extra - fraction;
    if (scale > 309) {  // 和 strtod 一样饱和成无穷
        value = negative ? -HUGE_VAL : HUGE_VAL;
        return i;
    }
    if (scale < -323) {  // 和 strtod 一样下溢成 0
        value = negative ? -0.0 : 0.0;
        return i;
    }

    double result = static_cast<double>(mantissa);
    int rest = scale;
    while (rest > 22) {
        result *= kDecimalPower[22];
        rest -= 22;
    }
    while (rest < -22) {
        result /= kDecimalPower[22];
        rest += 22;
    }
    result = rest >= 0 ? result * kDecimalPower[static_cast<std::size_t>(rest)]
                       : result / kDecimalPower[static_cast<std::size_t>(-rest)];
    value = negative ? -result : result;
    return i;
}

// ---------------------------------------------------------------- 终端
bool stdoutIsTty() {
#ifdef _WIN32
    return _isatty(_fileno(stdout)) != 0;
#else
    return isatty(STDOUT_FILENO) != 0;
#endif
}

bool stdinIsTty() {
#ifdef _WIN32
    // 不能用 _isatty：重定向到 NUL 时它也返回真（NUL 是字符设备），
    // 结果 CLI 会去读控制台口令并一直等不到输入。只有真正的控制台句柄才算交互。
    HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
    if (h == INVALID_HANDLE_VALUE || h == nullptr) return false;
    DWORD mode = 0;
    return GetConsoleMode(h, &mode) != 0;
#else
    return isatty(STDIN_FILENO) != 0;
#endif
}

void initConsole() {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (hOut != INVALID_HANDLE_VALUE && GetConsoleMode(hOut, &mode)) {
        SetConsoleMode(hOut, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }
#endif
}

namespace {
PromptHooks g_prompts{};
}

void setPromptHooks(PromptHooks hooks) { g_prompts = hooks; }

const PromptHooks* promptHooks() {
    return (g_prompts.readLine && g_prompts.readPassword) ? &g_prompts : nullptr;
}

std::string readLine(const std::string& prompt) {
    if (!g_prompts.readLine) throw Error("当前界面没有可用的交互式输入");
    return g_prompts.readLine(prompt);
}

std::string readPassword(const std::string& prompt) {
    if (!g_prompts.readPassword) throw Error("当前界面没有可用的交互式输入");
    return g_prompts.readPassword(prompt);
}

double monotonicSeconds() {
    using clock = std::chrono::steady_clock;
    static const auto start = clock::now();
    return std::chrono::duration<double>(clock::now() - start).count();
}

std::string isoNow() { return formatLocalTime(std::time(nullptr), true); }

// ---------------------------------------------------------------- 日志

namespace {

// 日志只是「一行文本加个换行」，用 C 的 stderr 就够。
// 走 std::cerr 的话，凡是链上 util.obj 的程序（包括没有控制台的 GUI）
// 都得连带链上 iostream 与它依赖的 locale。
void writeStderrLine(const std::string& text) {
    std::fwrite(text.data(), 1, text.size(), stderr);
    std::fputc('\n', stderr);
    std::fflush(stderr);  // 和原来的 std::endl 一样，不攒着
}

}  // namespace

Logger& Logger::instance() {
    static Logger logger;
    return logger;
}

void Logger::info(const std::string& msg) {
    if (level_ == LogLevel::Quiet) return;
    writeStderrLine(msg);
}

void Logger::debug(const std::string& msg) {
    if (level_ != LogLevel::Verbose) return;
    writeStderrLine(dim("[debug] " + msg));
}

void Logger::warn(const std::string& msg) {
    if (level_ == LogLevel::Quiet) return;
    writeStderrLine(yellow("[警告] " + msg));
}

void Logger::error(const std::string& msg) {
    writeStderrLine(red("[错误] " + msg));
}

namespace {
bool colorEnabled() {
    static const bool enabled = [] {
#ifdef _WIN32
        // 颜色都写到 stderr：只有真正的控制台、并且成功开启 VT 转义处理时才上色。
        // Windows 7 的 SetConsoleMode 不认识 ENABLE_VIRTUAL_TERMINAL_PROCESSING，
        // 直接输出 ANSI 会露出 “[32m” 这样的原始转义序列。
        HANDLE h = GetStdHandle(STD_ERROR_HANDLE);
        DWORD mode = 0;
        if (h == INVALID_HANDLE_VALUE || h == nullptr || !GetConsoleMode(h, &mode)) return false;
        if ((mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0) return true;
        return SetConsoleMode(h, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0;
#else
        return isatty(STDERR_FILENO) != 0;
#endif
    }();
    return enabled;
}
}  // namespace

std::string colorize(const std::string& text, const char* ansiCode) {
    if (!colorEnabled()) return text;
    return std::string("\x1b[") + ansiCode + "m" + text + "\x1b[0m";
}

std::string green(const std::string& s) { return colorize(s, "32"); }
std::string red(const std::string& s) { return colorize(s, "31"); }
std::string yellow(const std::string& s) { return colorize(s, "33"); }
std::string cyan(const std::string& s) { return colorize(s, "36"); }
std::string bold(const std::string& s) { return colorize(s, "1"); }
std::string dim(const std::string& s) { return colorize(s, "2"); }

}  // namespace rshell



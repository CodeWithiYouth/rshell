// util.h - 与平台/SSH 无关的通用工具
#pragma once

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace rshell {

namespace fs = std::filesystem;

// rshell 统一的错误类型：main() 捕获后打印 message 并以非零码退出
class Error : public std::runtime_error {
public:
    explicit Error(const std::string& what) : std::runtime_error(what) {}
};

// ---------------------------------------------------------------- 字符串
std::string trim(std::string_view s);
std::string toLower(std::string_view s);
bool iequals(std::string_view a, std::string_view b);
bool startsWith(std::string_view s, std::string_view prefix);
bool endsWith(std::string_view s, std::string_view suffix);
std::vector<std::string> split(std::string_view s, char sep);
std::string join(const std::vector<std::string>& parts, std::string_view sep);
// 按空白切字段（连续空白算一个，不产生空字段）——和 `iss >> word` 的切法一样。
// 用它而不是 istringstream：后者会把 iostream + locale + num_get 那一整套
// （约 30 KB）拖进每一个用到它的二进制，包括根本没有控制台的 GUI。
std::vector<std::string> splitFields(std::string_view text);
std::string replaceAll(std::string s, std::string_view from, std::string_view to);
// 定长字符集的查找。别用 string::find_first_of / find_last_not_of 那一族：它们会实例化
// <xutility> 里的 SIMD 分派（_Find_meow_of / _Find_seq，按 1/2/4 字节元素各一套），
// 实测光这一族在 GUI 里就占 14.9 KB，而我们每次要扫的字符集只有 1~5 个字符。
// 语义和 string 版一致：找不到返回 std::string::npos。
std::size_t findFirstOf(std::string_view text, std::string_view chars, std::size_t from = 0);
std::size_t findFirstNotOf(std::string_view text, std::string_view chars, std::size_t from = 0);
std::size_t findLastOf(std::string_view text, std::string_view chars);
std::size_t findLastNotOf(std::string_view text, std::string_view chars);
std::size_t findLastOfW(std::wstring_view text, std::wstring_view chars);  // GUI 用 std::wstring
// Base64：SSH 指纹、代理 Basic 认证、私钥 ciphername 都编/解同一套
std::string base64Encode(const void* data, std::size_t bytes);
inline std::string base64Encode(std::string_view text) {
    return base64Encode(text.data(), text.size());
}
// 解码：跳过换行、空格和填充的 '='（PEM 里的 base64 每 70 字符换行）。
// 出现非 base64 字符时返回空 vector，表示「这不是 base64」而不是「解出一半」。
std::vector<unsigned char> base64Decode(std::string_view text);

// 字节 → 十六进制文本：校验和、下载校验、令牌都用它（默认小写，比对时两边一致）
std::string hexEncode(const void* data, std::size_t bytes, bool uppercase = false);
// 单个字节追加到已有文本后面——百分号编码这种逐字节拼装的写法用它
void appendHex(unsigned char byte, std::string& out, bool uppercase = false);

// UTF-8 <-> UTF-16；非 Windows 构建按字节直通
std::wstring toWide(std::string_view utf8);
std::string toUtf8(std::wstring_view wide);

// 按 UTF-8 字符边界截断到 maxBytes 字节，不把多字节字符劈成半个。
// truncated 为引用，返回是否真的发生了截断，由调用方决定怎么标注省略。
std::string truncateUtf8(std::string_view text, std::size_t maxBytes, bool& truncated);

// 同上，需要省略号时用：截断了才补 "…"
inline std::string truncateUtf8(std::string_view text, std::size_t maxBytes) {
    bool truncated = false;
    std::string cut = truncateUtf8(text, maxBytes, truncated);
    return truncated ? cut + "…" : cut;
}

// ---------------------------------------------------------------- 本地路径
// 展开 ~ / ~/xxx、$VAR、${VAR}、%VAR%
std::string expandPath(const std::string& in);
fs::path utf8ToPath(const std::string& utf8);
std::string pathToUtf8(const fs::path& p);
std::string homeDirectory();

// ---------------------------------------------------------------- 文件读写
// 自己的 FILE 包装，不用 <fstream>：fstream 会连带拖上 locale 那一整套
// （wsetlocale / get_qualified_locale / basic_ios / num_get，实测每个二进制 ~17 KB），
// 而这里要的只是「打开、读几字节、写几字节」。语义照搬原来用到的那几种流：
// 二进制、seek 到任意偏移、追加或截断、读失败与写失败分开判。
// 路径一律传 UTF-8（fs::path 用 pathToUtf8() 转），Windows 内部再转成宽字符。
class BinaryFile {
public:
    BinaryFile() = default;
    ~BinaryFile();
    BinaryFile(BinaryFile&& other) noexcept;
    BinaryFile& operator=(BinaryFile&& other) noexcept;
    BinaryFile(const BinaryFile&) = delete;
    BinaryFile& operator=(const BinaryFile&) = delete;

    // append=false 相当于 ios::trunc（不存在就建，存在就清空）
    bool openRead(const std::string& pathUtf8);
    bool openWrite(const std::string& pathUtf8, bool append = false);
    void close();
    bool open() const { return handle_ != nullptr; }

    // 返回真正读到的字节数：0 表示到了文件尾或出错（用 error() 区分）
    std::size_t read(void* dst, std::size_t bytes);
    // 写满 bytes 才算成功（磁盘满在这里暴露，和 out.write() 之后查 !out 一样）
    bool write(const void* src, std::size_t bytes);
    bool writeText(std::string_view text) { return write(text.data(), text.size()); }
    // 把缓冲区里的数据真正落到盘上；写不下（磁盘满）在这里暴露
    bool flush();
    bool seek(std::uint64_t offset);
    bool size(std::uint64_t& bytes) const;
    bool error() const;
    // 读到文件尾；out 先清空
    bool readAll(std::string& out);

private:
    std::FILE* handle_ = nullptr;
};

// 整个文件读进 / 写出一段字节；打不开就返回 false（不抛）。
bool readFileBytes(const std::string& pathUtf8, std::string& out);
bool writeFileBytes(const std::string& pathUtf8, std::string_view data);
bool appendFileBytes(const std::string& pathUtf8, std::string_view data);
// 按行读整个文件，语义和「while (getline(in, line))」一致：
// 行尾的 '\r' 去掉，末尾换行不会多出一个空行。打不开返回 false。
bool readFileLines(const std::string& pathUtf8, std::vector<std::string>& out);

// ---------------------------------------------------------------- 配置文件
// ~/.rshell/<suffix>，可以用环境变量指向别处（回归测试用它读写临时文件，便携安装也用它）。
// envVar 为空表示不给环境变量覆盖。
std::string settingsPath(const char* envVar, const std::string& suffix);

// 建好文件的父目录。失败时写 error 并返回 false。
bool ensureParentDir(const fs::path& file, std::string* error);

// 先写同目录的 .tmp 再替换目标：写一半时掉电或磁盘满，不会把原来能用的配置毁掉。
bool writeFileAtomic(const fs::path& file, const std::string& data, std::string* error);

// 配置里的开关：1/true/yes/on 为真，0/false/no/off 为假，认不出来的按 fallback
// （各文件默认值不同：ai.ini 的 save_sessions 默认开，config 的 progress 默认关）。
bool parseBoolFlag(std::string_view value, bool fallback);

// 配置里的数字：解析失败或落在 [min,max] 之外时返回 fallback。
int parseIntRange(std::string_view value, int fallback, int min, int max);

// ---------------------------------------------------------------- 远端 POSIX 路径
// 都不会访问远端，只做纯字符串运算
std::string remoteJoin(const std::string& base, const std::string& rel);
std::string remoteBaseName(const std::string& path);
// 取本地路径的文件名（同时接受 / 与 \ 作为分隔符）
std::string localBaseName(const std::string& path);
std::string remoteDirName(const std::string& path);
bool isAbsoluteRemotePath(const std::string& p);
std::string normalizeRemotePath(const std::string& p);
// 验证路径中不含控制字符，避免把奇怪内容写进日志/终端
void validateRemotePath(const std::string& p);

// ---------------------------------------------------------------- glob
// 支持 * ? 以及反斜杠转义，语义与 POSIX fnmatch 的常见子集一致
bool globMatch(std::string_view pattern, std::string_view text);
bool hasWildcard(std::string_view s);

// ---------------------------------------------------------------- 格式化
std::string formatBytes(std::uint64_t bytes);          // 1.2 MiB
std::string formatRate(double bytesPerSecond);         // 3.4 MiB/s
std::string formatDuration(std::uint64_t seconds);     // 01:23 / 1:02:03
std::string formatProgress(std::uint64_t done, std::uint64_t total,
                           double bytesPerSecond, int barWidth = 28);
std::string formatMode(unsigned int mode);             // -rw-r--r-- / drwxr-xr-x
std::string formatTimestamp(std::int64_t unixSeconds); // 2026-10-20 14:30

// ---------------------------------------------------------------- 数字解析
// 十进制 → double。返回吃进去的字符数（0 = 开头就不是数字），剩下多少由调用方
// 自己判断 —— 和 strtod 的 end 参数一个意思，调用方靠它区分「不是数字」和
// 「中途只吃了一半」。
//
// 不用 libc 的 strtod：它为了「任何输入都精确舍入」把大整数除法、十进制幂表和
// locale 锁整套带进来，实测只在 GUI 里就占 12,288 字节。rshell 要解析的数字只有
// 两处：JSON 里的（token 数、耗时、工具参数）和 /proc 的负载值。
//
// 精度：按顺序收最多 18 位有效数字，多余的位只记数量、按比例缩放。收进来的位数
// 在 2^53 以内、且缩放只用 10 的幂（double 精确到 1e22）时结果是正确舍入的，
// 和 strtod 逐位相同；|指数| 超过 22 时改成连乘，误差几个 ULP 以内。
// 不认十六进制浮点（0x1p3）、inf、nan —— 两处调用方递过来的都是已经框好的
// 十进制词元（JSON 的数字、按空白切开的 /proc 字段），轮不到这些写法。
std::size_t parseDecimal(std::string_view text, double& value);

// ---------------------------------------------------------------- 终端
bool stdoutIsTty();
bool stdinIsTty();
void initConsole();  // Windows: UTF-8 代码页 + 打开 ANSI 转义

// 「问用户」这件事的注入点。
//
// 认证流程要问口令、要确认主机指纹，但「怎么问」属于调用方：CLI 用控制台，
// GUI 用自己的对话框。以前 core 直接调 std::cin/std::cout —— 于是 GUI 也
// 被迫链上整套 iostream + locale，尽管它一个字符都不会往控制台上写。
// 现在 core 只认这张函数表，实现放在各自的调用方编译单元里：
// CLI 在 console_io.cpp 装控制台版本，GUI 不装（走不到这些分支）。
struct PromptHooks {
    std::string (*readLine)(const std::string& prompt) = nullptr;
    std::string (*readPassword)(const std::string& prompt) = nullptr;
};

void setPromptHooks(PromptHooks hooks);
const PromptHooks* promptHooks();  // 没装时返回 nullptr，调用方据此换别的路径

// 走已装的钩子；没装就抛错，而不是默默去读一个不存在的控制台。
std::string readLine(const std::string& prompt);
std::string readPassword(const std::string& prompt);

double monotonicSeconds();
std::string isoNow();

// 自旋等待里的一小段睡眠（SSH/SFTP 的非阻塞轮询用它）。
// 名字比 sleep_for(milliseconds(ms)) 短，也让「等多久」这件事有个共同的出处。
inline void sleepMs(int ms) {
    if (ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

// ---------------------------------------------------------------- 日志
enum class LogLevel { Quiet, Normal, Verbose };

class Logger {
public:
    static Logger& instance();
    void setLevel(LogLevel level) { level_ = level; }
    LogLevel level() const { return level_; }
    bool verbose() const { return level_ == LogLevel::Verbose; }
    // 输出到 stderr，避免污染 stdout 上的数据流
    void info(const std::string& msg);
    void debug(const std::string& msg);
    void warn(const std::string& msg);
    void error(const std::string& msg);

private:
    LogLevel level_ = LogLevel::Normal;
};

inline Logger& log() { return Logger::instance(); }

// 终端颜色（非 tty 时自动禁用）
std::string colorize(const std::string& text, const char* ansiCode);
std::string green(const std::string& s);
std::string red(const std::string& s);
std::string yellow(const std::string& s);
std::string cyan(const std::string& s);
std::string bold(const std::string& s);
std::string dim(const std::string& s);

// 粘贴文本归一化：CRLF / LF / CR 统一成 \r（远端 shell 的一次回车）。
// bracketedPaste 时再剥掉 ESC —— 括号粘贴靠 ESC[201~ 分界，内容自带该序列
// 就能提前"越狱"，让后面的文本被远端当成用户输入直接执行。
std::string normalizePasteText(const std::string& text, bool bracketedPaste);

// 构造"注入 OSC 7 钩子"的远程命令。注入第 1 步的 `stty -echo` 一定会被远端 tty
// 回显，而且可能不止一行（多行提示符、PROMPT_COMMAND 打印、shell 报错都算），
// 所以开头先用 ESC[<n>A 回到注入起点行首、再 ESC[J 清到屏尾，一次擦干净。
// eraseLines 是"注入起点 → 当前光标"差的行数，由调用方用终端模型数出来（≥1）。
std::string buildCwdHookScript(int eraseLines);

// 注入收尾：恢复回显并清空当前行。和 buildCwdHookScript 一样，printf 的格式串里
// 只能有一层反斜杠。如果这里写成了真实的 CR 字节，远端 tty 的 ICRNL 会把它变成
// 换行，`printf '` 的单引号就悬空，bash 直接掉进 PS2 续行——屏幕上会多出一个 "> "。
std::string buildCwdHookRestoreEcho();
// 初始化输入包装：Bash 仅移除带本次唯一标记的当前历史项，不改用户历史设置。
std::string buildCwdHookInput(const std::string& command, const std::string& historyTag);

}  // namespace rshell

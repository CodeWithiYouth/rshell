// test_main.cpp - 纯函数单元测试（不依赖网络/SSH 服务器）
#include <algorithm>
#include <atomic>
#include <cmath>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "config.h"
#include "credential_store.h"
#include "protected_secret.h"
#include "reconnect.h"
#include "version_compare.h"
#include "session_store.h"
#include "ssh_session.h"
#include "terminal.h"
#include "util.h"
#include "vault.h"
#ifdef _WIN32
#include <windows.h>
#include "ai_agent.h"
#include "ai_client.h"
#include "ai_json.h"
#include "ai_settings.h"
#include "ai_search.h"
#include "ai_session.h"
#include "ai_tools.h"
#include "md.h"
#include "mcp_protocol.h"
#include "proxy.h"
#include "dnd_virtual_file.h"
#include "win_compat.h"
#endif

using namespace rshell;

namespace {

int g_checks = 0;
int g_failed = 0;

void checkImpl(bool ok, const char* expr, const char* file, int line, const std::string& detail) {
    ++g_checks;
    if (ok) return;
    ++g_failed;
    std::cerr << "FAIL " << file << ":" << line << "  " << expr;
    if (!detail.empty()) std::cerr << "  [" << detail << "]";
    std::cerr << "\n";
}

template <typename A, typename B>
void checkEqImpl(const A& actual, const B& expected, const char* expr, const char* file, int line) {
    std::ostringstream oss;
    oss << "actual=" << actual << " expected=" << expected;
    checkImpl(actual == expected, expr, file, line, oss.str());
}

#define CHECK(cond) checkImpl((cond), #cond, __FILE__, __LINE__, "")
#define CHECK_EQ(actual, expected) checkEqImpl((actual), (expected), #actual " == " #expected, __FILE__, __LINE__)

void testStrings() {
    CHECK_EQ(trim("  hi \t\r\n"), std::string("hi"));
    CHECK_EQ(trim(""), std::string(""));
    CHECK_EQ(toLower("AbC"), std::string("abc"));
    CHECK(iequals("HeLLo", "hello"));
    CHECK(!iequals("hello", "hell"));
    CHECK(startsWith("rshell.exe", "rshell"));
    CHECK(endsWith("rshell.exe", ".exe"));
    CHECK(!endsWith("rshell", ".exe"));

    std::vector<std::string> parts = split("a,b,,c", ',');
    CHECK_EQ(parts.size(), static_cast<size_t>(4));
    CHECK_EQ(parts[0], std::string("a"));
    CHECK_EQ(parts[2], std::string(""));
    CHECK_EQ(join(parts, "-"), std::string("a-b--c"));
    CHECK_EQ(replaceAll("a/b\\c", "\\", "/"), std::string("a/b/c"));
}

void testRemotePaths() {
    CHECK_EQ(normalizeRemotePath("/a/./b/../c"), std::string("/a/c"));
    CHECK_EQ(normalizeRemotePath("a//b/"), std::string("a/b"));
    CHECK_EQ(normalizeRemotePath("/"), std::string("/"));
    CHECK_EQ(normalizeRemotePath(""), std::string("."));
    CHECK_EQ(normalizeRemotePath("../a"), std::string("../a"));

    CHECK_EQ(remoteJoin("/etc", "nginx"), std::string("/etc/nginx"));
    CHECK_EQ(remoteJoin("/etc/nginx", "../ssh"), std::string("/etc/ssh"));
    CHECK_EQ(remoteJoin("/", "tmp"), std::string("/tmp"));
    CHECK_EQ(remoteJoin("/etc", "/var/log"), std::string("/var/log"));
    CHECK_EQ(remoteJoin("a", "b"), std::string("a/b"));

    CHECK_EQ(remoteBaseName("/var/log/syslog"), std::string("syslog"));
    CHECK_EQ(remoteBaseName("/var/log/"), std::string("log"));
    CHECK_EQ(remoteBaseName("/"), std::string("/"));
    CHECK_EQ(remoteDirName("/var/log/syslog"), std::string("/var/log"));
    CHECK_EQ(remoteDirName("syslog"), std::string("."));
    CHECK_EQ(remoteDirName("/syslog"), std::string("/"));

    CHECK_EQ(localBaseName("C:\\Users\\me\\file.txt"), std::string("file.txt"));
    CHECK_EQ(localBaseName("/tmp/file.txt"), std::string("file.txt"));
    CHECK_EQ(localBaseName("file.txt"), std::string("file.txt"));

    CHECK(isAbsoluteRemotePath("/tmp"));
    CHECK(!isAbsoluteRemotePath("tmp/a"));
    CHECK(!isAbsoluteRemotePath(""));
}

void testGlob() {
    CHECK(globMatch("*", "anything"));
    CHECK(globMatch("*", ""));
    CHECK(globMatch("*.txt", "notes.txt"));
    CHECK(!globMatch("*.txt", "notes.txt.bak"));
    CHECK(globMatch("file?.log", "file1.log"));
    CHECK(!globMatch("file?.log", "file10.log"));
    CHECK(globMatch("a*b*c", "aXbYc"));
    CHECK(globMatch("exact", "exact"));
    CHECK(!globMatch("exact", "exactly"));
    CHECK(globMatch("\\*literal", "*literal"));
    CHECK(!globMatch("\\*literal", "xliteral"));

    CHECK(hasWildcard("*.log"));
    CHECK(hasWildcard("a?b"));
    CHECK(!hasWildcard("plain.txt"));
    CHECK(!hasWildcard("escaped\\*star"));
}

void testFormatting() {
    CHECK_EQ(formatBytes(0), std::string("0 B"));
    CHECK_EQ(formatBytes(1023), std::string("1023 B"));
    CHECK_EQ(formatBytes(1024), std::string("1.0 KiB"));
    CHECK_EQ(formatBytes(1536), std::string("1.5 KiB"));
    CHECK_EQ(formatBytes(50ull * 1024 * 1024), std::string("50.0 MiB"));

    CHECK_EQ(formatRate(0.0), std::string("--"));
    CHECK_EQ(formatRate(-1.0), std::string("--"));
    CHECK_EQ(formatRate(2048.0), std::string("2.0 KiB/s"));

    CHECK_EQ(formatDuration(0), std::string("00:00"));
    CHECK_EQ(formatDuration(65), std::string("01:05"));
    CHECK_EQ(formatDuration(3661), std::string("1:01:01"));

    CHECK_EQ(formatMode(0644), std::string("-rw-r--r--"));
    CHECK_EQ(formatMode(0040755), std::string("drwxr-xr-x"));
    CHECK_EQ(formatMode(0120777), std::string("lrwxrwxrwx"));
    CHECK_EQ(formatMode(0104755), std::string("-rwsr-xr-x"));
    CHECK_EQ(formatMode(0), std::string("----------"));
}


// 自己写的十进制解析（产物里已经没有 strtod 了）：这里把 libc 的 strtod 当参照对拍。
void testDecimalParsing() {
    const auto want = [](const std::string& text) {
        char* end = nullptr;
        const double value = std::strtod(text.c_str(), &end);
        return std::make_pair(value, static_cast<std::size_t>(end - text.c_str()));
    };
    const auto got = [](const std::string& text) {
        double value = 0.0;
        const std::size_t used = parseDecimal(text, value);
        return std::make_pair(value, used);
    };

    // 实际会出现的写法：整数、小数、科学计数法、正负号、前导零
    static const char* kCommon[] = {
        "0", "1", "-1", "+1", "-0", "123", "123456789", "9007199254740991",
        "0.5", ".5", "+.5", "0.25", "-0.5", "0.1", "0.7", "3.14159265358979",
        "1.5e3", "-1.5e3", "1e-3", "1E+5", "2.5e-10", "1e22", "1e-22",
        "00.100", "1e0", "1234567.891", "1000000", "0.000001", "1e6", "123456789012345678",
    };
    for (const char* text : kCommon) {
        CHECK_EQ(got(text).second, want(text).second);
        CHECK(got(text).first == want(text).first);  // 这个范围内两边都是正确舍入
    }

    // strtod 停在哪儿就停在哪儿：调用方靠这个分清「不是数字」和「只吃了一半」。
    // 十六进制浮点（0x1p3）和 inf / nan 不在对拍范围里：两处调用方递过来的都是
    // 已经框好的十进制词元，轮不到那些写法。
    static const char* kPartial[] = {".", "-", "-.", "e5", "E", "1e", "1e+", "1.2.3",
                                     "1abc", "1e5x", "1 2", "(1)", "abc1"};
    for (const char* text : kPartial) {
        CHECK_EQ(got(text).second, want(text).second);
        CHECK(got(text).first == want(text).first);
    }

    // 生成一串普通十进制逐个对拍：位数不超过 12、指数在 ±15 以内时只用一次
    // 乘/除 10 的幂，结果应该和 strtod 逐位相同，不是「差不多」
    std::uint32_t seed = 20261203u;
    for (int round = 0; round < 2000; ++round) {
        seed = seed * 2654435761u + 1u;
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%s%llu.%06llue%d", (seed & 1u) ? "-" : "",
                      static_cast<unsigned long long>(seed % 1000000ull),
                      static_cast<unsigned long long>((seed >> 12) % 1000000ull),
                      static_cast<int>(seed % 31u) - 15);
        CHECK_EQ(got(buf).second, want(buf).second);
        CHECK(got(buf).first == want(buf).first);
    }

    // 10 的幂表之外要连乘，允许几个 ULP 的差；上溢、下溢和 strtod 一样饱和
    static const char* kExtreme[] = {"1.7976931348623157e308", "1e308", "1e309",
                                     "1e-400", "1.2e100", "-2.5e-100", "-1e310"};
    for (const char* text : kExtreme) {
        const auto a = got(text);
        const auto b = want(text);
        CHECK_EQ(a.second, b.second);
        if (b.first == 0.0 || !std::isfinite(b.first)) {
            CHECK(a.first == b.first);
            continue;
        }
        CHECK(std::fabs(a.first - b.first) <= std::fabs(b.first) * 1e-12);
    }

    // 大数整数：JSON 里的 token 计数这类要能精确还原
    double big = 0.0;
    CHECK_EQ(parseDecimal("1099511627776", big), static_cast<std::size_t>(13));
    CHECK(big == 1099511627776.0);
    CHECK(parseDecimal("1e100000", big) == 8);
    CHECK(big == HUGE_VAL);
    CHECK(parseDecimal("0.000", big) == 5);
    CHECK(big == 0.0);
}

// 这次瘦身换掉的几件标准库工具，都拿它们原来的参照实现当对照跑一遍
void testFileIoAndSearchHelpers() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "rshell_fileio_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const std::string base = pathToUtf8(dir);

    // --- 定长字符集查找：和 string 自己的 find_*_of 逐一对齐
    const char* samples[] = {
        "", "a", "/", "//", "/a/b", "a/b/", "C:\\dir\\file.txt", " \t= ", "0123456789",
        "1.9-rc1", "  \r\n  ", "a,b,c", "\r\n\x1b[2J", "中文/路径",
    };
    const char* sets[] = {"/", "/\\", "/\\:", " \t=", "0123456789", " \t\r", " \t*", "\r\n\x1b", "."};
    for (const char* sample : samples) {
        const std::string text(sample);
        for (const char* set : sets) {
            const std::string chars(set);
            CHECK_EQ(findFirstOf(text, chars), text.find_first_of(chars));
            CHECK_EQ(findFirstOf(text, chars, 2), text.find_first_of(chars, 2));
            CHECK_EQ(findFirstNotOf(text, chars), text.find_first_not_of(chars));
            CHECK_EQ(findFirstNotOf(text, chars, 1), text.find_first_not_of(chars, 1));
            CHECK_EQ(findLastOf(text, chars), text.find_last_of(chars));
            CHECK_EQ(findLastNotOf(text, chars), text.find_last_not_of(chars));
        }
    }
    CHECK_EQ(findLastOfW(std::wstring(L"archive.tar.gz"), L"."),
             std::wstring(L"archive.tar.gz").find_last_of(L"."));
    CHECK_EQ(findLastOfW(std::wstring(L"C:\\dir\\f"), L"\\/"),
             std::wstring(L"C:\\dir\\f").find_last_of(L"\\/"));
    CHECK_EQ(findLastOfW(std::wstring(L"no-dot"), L"."), std::string::npos);

    // --- splitFields：和 istringstream >> 的切法对齐（原来 config 用的就是它）
    const char* splits[] = {"", " ", "a", "a b", "  a  b  ", "a\tb\nc", "a\t\tb", "\ta\n",
                            "中文 路径 x"};
    for (const char* input : splits) {
        std::istringstream iss(input);
        std::vector<std::string> want;
        std::string word;
        while (iss >> word) want.push_back(word);
        const std::vector<std::string> got = splitFields(input);
        CHECK_EQ(got.size(), want.size());
        for (std::size_t i = 0; i < want.size() && i < got.size(); ++i) CHECK_EQ(got[i], want[i]);
    }

    // --- BinaryFile：打开 / 读写 / 追加 / 截断 / 定位 / 出错
    std::string all;
    char buf[8] = {0};
    {
        const std::string file = base + "/roundtrip.bin";
        BinaryFile out;
        CHECK(out.openWrite(file));
        CHECK(out.write("abc", 3));
        CHECK(out.flush());
        out.close();
        CHECK(!out.open());

        BinaryFile in;
        CHECK(in.openRead(file));
        std::uint64_t size = 0;
        CHECK(in.size(size));
        CHECK_EQ(size, 3ull);
        CHECK_EQ(in.read(buf, sizeof(buf)), 3u);
        CHECK_EQ(std::string(buf, 3), std::string("abc"));
        CHECK_EQ(in.read(buf, sizeof(buf)), 0u);  // 到文件尾，不是错误
        CHECK(!in.error());

        CHECK(out.openWrite(file, true));  // 追加
        CHECK(out.writeText("def"));
        out.close();
        CHECK(readFileBytes(file, all));
        CHECK_EQ(all, std::string("abcdef"));

        CHECK(out.openWrite(file));  // 默认截断
        CHECK(out.writeText("x"));
        out.close();
        CHECK(readFileBytes(file, all));
        CHECK_EQ(all, std::string("x"));

        CHECK(in.openRead(file));
        CHECK(in.seek(0));
        CHECK_EQ(in.read(buf, 1), 1u);
        CHECK_EQ(buf[0], 'x');
        CHECK(in.seek(1 << 20));  // 续传用的大偏移：越过文件尾不报错，读到 0
        CHECK_EQ(in.read(buf, 4), 0u);

        CHECK(writeFileBytes(file, std::string()));  // 空内容 = 空文件，不是失败
        CHECK(readFileBytes(file, all));
        CHECK(all.empty());

        CHECK(!readFileBytes(base + "/missing.bin", all));      // 不存在：返回 false
        CHECK(!writeFileBytes(base + "/nope/deep.bin", "x"));   // 目录不存在：返回 false
    }

    // --- readFileLines：和「while (getline) 再剥行尾 \r」对齐（ini / config 原来就这么读）
    const char* contents[] = {"",   "\n",     "a",          "a\n",        "a\nb",
                              "a\nb\n", "a\r\nb\r\n", "a\r\n\r\nb",  "\n\n",
                              "a\n\n",     "中文\n第二行\r\n", "no-newline-at-end"};
    for (const char* content : contents) {
        const std::string file = base + "/lines.txt";
        CHECK(writeFileBytes(file, std::string(content)));
        std::vector<std::string> got;
        CHECK(readFileLines(file, got));

        std::vector<std::string> want;
        std::istringstream iss(content);
        std::string raw;
        while (std::getline(iss, raw)) {
            if (!raw.empty() && raw.back() == '\r') raw.pop_back();
            want.push_back(raw);
        }
        CHECK_EQ(got.size(), want.size());
        for (std::size_t i = 0; i < want.size() && i < got.size(); ++i) CHECK_EQ(got[i], want[i]);
    }

    // --- writeFileAtomic：写、覆盖、不留 .tmp、父目录自己建
    {
        const std::string file = base + "/atomic.cfg";
        std::string error;
        CHECK(writeFileAtomic(utf8ToPath(file), "first", &error));
        CHECK(error.empty());
        CHECK(readFileBytes(file, all));
        CHECK_EQ(all, std::string("first"));
        CHECK(writeFileAtomic(utf8ToPath(file), "second", &error));
        CHECK(readFileBytes(file, all));
        CHECK_EQ(all, std::string("second"));
        CHECK(!fs::exists(utf8ToPath(file + ".tmp")));
        CHECK(writeFileAtomic(utf8ToPath(base + "/sub/dir/x.cfg"), "y", &error));
        CHECK(readFileBytes(base + "/sub/dir/x.cfg", all));
        CHECK_EQ(all, std::string("y"));
    }

    // --- 时间文本：和 strftime 的 %Y-%m-%d %H:%M 对齐（含 1970 之前）
    const std::int64_t epochs[] = {0, 1, 951782400, 1700000000, 2147483647, 9999999999, -1, -86400};
    for (const std::int64_t epoch : epochs) {
        std::time_t t = static_cast<std::time_t>(epoch);
        std::tm tm{};
#ifdef _WIN32
        if (localtime_s(&tm, &t) != 0) continue;
#else
        if (localtime_r(&t, &tm) == nullptr) continue;
#endif
        char want[32];
        std::strftime(want, sizeof(want), "%Y-%m-%d %H:%M", &tm);
        CHECK_EQ(formatTimestamp(epoch), std::string(want));
    }
    CHECK_EQ(isoNow().size(), 19u);  // YYYY-MM-DD HH:MM:SS
}

void testRemoteTarget() {
    RemoteTarget t = parseRemoteTarget("deploy@example.com:/var/log");
    CHECK_EQ(t.user, std::string("deploy"));
    CHECK_EQ(t.host, std::string("example.com"));
    CHECK(t.hasPath);
    CHECK_EQ(t.path, std::string("/var/log"));

    t = parseRemoteTarget("deploy@example.com");
    CHECK_EQ(t.user, std::string("deploy"));
    CHECK_EQ(t.host, std::string("example.com"));
    CHECK(!t.hasPath);

    t = parseRemoteTarget("web:/tmp/a.txt");
    CHECK_EQ(t.host, std::string("web"));
    CHECK(t.hasPath);
    CHECK_EQ(t.path, std::string("/tmp/a.txt"));

    t = parseRemoteTarget("/var/log/syslog");
    CHECK(t.host.empty());
    CHECK(t.hasPath);
    CHECK_EQ(t.path, std::string("/var/log/syslog"));

    t = parseRemoteTarget("webbox");
    CHECK_EQ(t.host, std::string("webbox"));
    CHECK(!t.hasPath);
    CHECK(t.path.empty());

    t = parseRemoteTarget("web:");
    CHECK_EQ(t.host, std::string("web"));
    CHECK(!t.hasPath);

    t = parseRemoteTarget("~");
    CHECK(t.hasPath);
    CHECK_EQ(t.path, std::string("~"));
}

void testModeParsing() {
    CHECK_EQ(parseModeString("644"), 0644u);
    CHECK_EQ(parseModeString("0644"), 0644u);
    CHECK_EQ(parseModeString(" 755 "), 0755u);
    CHECK_EQ(parseModeString("0"), 0u);
    CHECK_EQ(parseModeString("4755"), 04755u);

    bool threw = false;
    try {
        parseModeString("abc");
    } catch (const Error&) {
        threw = true;
    }
    CHECK(threw);

    threw = false;
    try {
        parseModeString("999");
    } catch (const Error&) {
        threw = true;
    }
    CHECK(threw);

    threw = false;
    try {
        parseModeString("");
    } catch (const Error&) {
        threw = true;
    }
    CHECK(threw);
}

std::string writeTempFile(const std::string& name, const std::string& content) {
    fs::path path = fs::temp_directory_path() / name;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << content;
    out.close();
    return pathToUtf8(path);
}

void testSshConfig() {
    const std::string config =
        "# 全局默认\n"
        "User globaluser\n"
        "Port 2200\n"
        "\n"
        "Host web\n"
        "    HostName 192.168.1.10\n"
        "    User deploy\n"
        "    Port 2222\n"
        "    IdentityFile ~/.ssh/id_web\n"
        "\n"
        "Host *.example.com\n"
        "    User alice\n"
        "\n"
        "Host db\n"
        "    HostName 10.0.0.2\n"
        "\n"
        "Match host web\n"
        "    User shouldBeIgnored\n";

    const std::string path = writeTempFile("rshell_test_ssh_config", config);
    SshConfig cfg = SshConfig::load(path);
    CHECK(cfg.loaded());

    HostConfig host;
    CHECK(cfg.lookup("web", host));
    CHECK_EQ(host.hostName, std::string("192.168.1.10"));
    CHECK_EQ(host.user, std::string("deploy"));
    CHECK_EQ(host.port, 2222);
    CHECK(endsWith(host.identityFile, "id_web"));
    CHECK_EQ(host.alias, std::string("web"));

    HostConfig wildcard;
    CHECK(cfg.lookup("api.example.com", wildcard));
    CHECK_EQ(wildcard.hostName, std::string("api.example.com"));
    CHECK_EQ(wildcard.user, std::string("alice"));
    CHECK_EQ(wildcard.port, 2200);  // 来自全局段

    HostConfig db;
    CHECK(cfg.lookup("db", db));
    CHECK_EQ(db.hostName, std::string("10.0.0.2"));
    CHECK_EQ(db.user, std::string("globaluser"));
    CHECK_EQ(db.port, 2200);

    HostConfig unknown;
    CHECK(!cfg.lookup("unknown.host", unknown));
    CHECK_EQ(unknown.hostName, std::string("unknown.host"));

    std::vector<std::string> names = cfg.hostNames();
    CHECK_EQ(names.size(), static_cast<size_t>(2));
    CHECK_EQ(names[0], std::string("web"));
    CHECK_EQ(names[1], std::string("db"));

    fs::remove(utf8ToPath(path));
}

void testRshellSettings() {
    const std::string config =
        "# rshell 配置\n"
        "[default]\n"
        "user = root\n"
        "port = 2222\n"
        "timeout = 45\n"
        "progress = false\n"
        "downloaddir = ~/Downloads\n"
        "\n"
        "[alias web]\n"
        "host = 10.0.0.9\n"
        "user = deploy\n"
        "port = 2022\n";

    const std::string path = writeTempFile("rshell_test_settings", config);
    RshellSettings settings = loadRshellSettings(path);

    CHECK_EQ(settings.defaultUser, std::string("root"));
    CHECK_EQ(settings.defaultPort, 2222);
    CHECK_EQ(settings.timeoutSec, 45);
    CHECK(!settings.progress);
    CHECK(settings.color);
    CHECK(endsWith(settings.downloadDir, "Downloads"));

    auto it = settings.aliases.find("web");
    CHECK(it != settings.aliases.end());
    if (it != settings.aliases.end()) {
        CHECK_EQ(it->second.host, std::string("10.0.0.9"));
        CHECK_EQ(it->second.user, std::string("deploy"));
        CHECK_EQ(it->second.port, 2022);
    }

    // 缺失文件时返回默认值
    RshellSettings fallback = loadRshellSettings(path + ".missing");
    CHECK_EQ(fallback.defaultPort, 0);
    CHECK_EQ(fallback.timeoutSec, 20);

    fs::remove(utf8ToPath(path));
}

// 会话文件只记 savepassword 标记，密码本体存在密码保险库里
void testSessionStorePasswordFlag() {
    const std::string ini =
        "# rshell 会话\n"
        "[session:prod]\n"
        "host = 10.0.0.5\n"
        "user = root\n"
        "port = 2222\n"
        "savepassword=1\n"
        "savekeypassphrase=1\n"
        "\n"
        "[session:plain]\n"
        "host = 10.0.0.6\n";
    const std::string path = writeTempFile("rshell_test_sessions.ini", ini);

    SessionStore store = SessionStore::load(path);
    CHECK_EQ(store.sessions().size(), static_cast<std::size_t>(2));
    const Session* prod = store.find("prod");
    CHECK(prod != nullptr);
    if (prod) {
        CHECK(prod->savePassword);
        CHECK(prod->saveKeyPassphrase);
        CHECK_EQ(prod->port, 2222);
    }
    const Session* plain = store.find("plain");
    CHECK(plain != nullptr);
    if (plain) {
        CHECK(!plain->savePassword);
        CHECK(!plain->saveKeyPassphrase);
    }

    // 写回时同样只有标记，文件里不该出现任何口令
    Session changed;
    changed.name = "plain";
    changed.host = "10.0.0.6";
    changed.savePassword = true;
    changed.saveKeyPassphrase = true;
    store.upsert(changed);
    CHECK(store.save());

    std::ifstream in(utf8ToPath(path), std::ios::binary);
    std::ostringstream content;
    content << in.rdbuf();
    in.close();  // Windows 上文件还开着时删不掉
    const std::string saved = content.str();
    CHECK(saved.find("savepassword=1") != std::string::npos);
    CHECK(saved.find("savekeypassphrase=1") != std::string::npos);
    CHECK(saved.find("savepassword=0") == std::string::npos);

    SessionStore reloaded = SessionStore::load(path);
    const Session* again = reloaded.find("plain");
    CHECK(again != nullptr);
    if (again) {
        CHECK(again->savePassword);
        CHECK(again->saveKeyPassphrase);
    }

    std::error_code ec;
    fs::remove(utf8ToPath(path), ec);
    CHECK(!ec);
}

// 私钥是否带口令：GUI 连接前用它决定是否弹口令框
void testPrivateKeyNeedsPassphrase() {
    const std::string plain = writeTempFile(
        "rshell_key_plain.pem",
        "-----BEGIN RSA PRIVATE KEY-----\nAAAA\n-----END RSA PRIVATE KEY-----\n");
    CHECK(!privateKeyNeedsPassphrase(plain));

    const std::string encrypted = writeTempFile(
        "rshell_key_enc.pem",
        "-----BEGIN RSA PRIVATE KEY-----\n"
        "Proc-Type: 4,ENCRYPTED\n"
        "DEK-Info: AES-128-CBC,00000000000000000000000000000000\n"
        "\nAAAA\n-----END RSA PRIVATE KEY-----\n");
    CHECK(privateKeyNeedsPassphrase(encrypted));

    std::error_code ec;
    fs::remove(utf8ToPath(plain), ec);
    ec.clear();
    fs::remove(utf8ToPath(encrypted), ec);
    CHECK(!ec);
}

// 条目名 + 未接保险库时读写都失败（不再回退到 Windows 凭据管理器）
void testCredentialStore() {
    CHECK_EQ(credentialTarget("prod"), std::string("rshell/prod"));
    CHECK_EQ(credentialTarget(""), std::string("rshell/"));
    CHECK_EQ(keyPassphraseTarget("prod"),
             std::string("rshell/prod/key-passphrase"));

    setCredentialVault(nullptr);
    CHECK(!credentialVaultActive());

    const std::string target = "rshell/no-vault";
    const std::string password = "p@ss 中文 word";
    std::string error;
    CHECK(!saveCredential(target, password, &error));
    CHECK(!error.empty());

    std::string loaded;
    CHECK(!loadCredential(target, loaded, &error));
    CHECK(!hasCredential(target));
    CHECK(!deleteCredential(target, &error));
}

// 保险库接成后端之后：保存/读取/删除都只由保险库承担
void testCredentialVaultRouting() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "rshell_vault_routing";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    Vault vault;
    std::string error;
    CHECK(Vault::create((dir / "routing.rvault").wstring(), L"routing-master", vault, 1000,
                        &error));
    CHECK(vault.unlocked());
    CHECK(!credentialVaultActive());  // 没接上之前不算激活

    setCredentialVault(&vault);
    CHECK(credentialVaultActive());

    const std::string target = "rshell/unit-routing-test";
    const std::string password = "p@ss 中文 routing";
    CHECK(saveCredential(target, password, &error));
    CHECK(vault.has(target));  // 口令真的落在保险库里

    std::string loaded;
    CHECK(loadCredential(target, loaded, &error));
    CHECK_EQ(loaded, password);
    wipeString(loaded);
    CHECK(hasCredential(target));

    // 空密码等于删除：避免下次静默用旧口令
    CHECK(saveCredential(target, "", &error));
    CHECK(!vault.has(target));
    CHECK(!hasCredential(target));
    CHECK(deleteCredential(target, &error));  // 条目不存在也算成功

    // 删除后保险库里不留条目
    CHECK(saveCredential(target, password, &error));
    CHECK(deleteCredential(target, &error));
    CHECK(!vault.has(target));
    CHECK(!hasCredential(target));

    // 断开后端：所有读写都失败，不会偷偷写别的地方
    setCredentialVault(nullptr);
    CHECK(!credentialVaultActive());
    CHECK(!loadCredential(target, loaded, &error));
    CHECK(!saveCredential(target, password, &error));

    // 锁着的保险库即使接上也不生效（Vault::unlocked() 是路由的前提）
    vault.lock();
    setCredentialVault(&vault);
    CHECK(!credentialVaultActive());
    CHECK(!loadCredential(target, loaded, &error));
    CHECK(!saveCredential(target, password, &error));
    setCredentialVault(nullptr);

    fs::remove_all(dir, ec);
}

// 内存口令容器：内部只放密文，reveal 还原原文，clear 之后什么都不剩
void testProtectedSecret() {
    ProtectedSecret secret;
    CHECK(secret.empty());
    CHECK(secret.reveal().empty());
    CHECK(!secret.encrypted());

    const std::wstring password = L"p@ss 中文 word 1234567890";
    secret.assign(password);
    CHECK(!secret.empty());
    CHECK(secret.reveal() == password);
#ifdef _WIN32
    // DPAPI 可用时，内部缓冲里不该再是明文
    CHECK(secret.encrypted());
    CHECK(secret.raw() != password);
    CHECK(secret.rawBytes() % 8 == 0);
    if (!secret.locked()) {
        // 工作集配额被别的进程吃光时 VirtualLock 会失败，不算功能错误
        std::cout << "SKIP VirtualLock 未生效（工作集配额不足）\n";
    }
#endif

    // 8 字节对齐边界：补齐用的 0 不能带进 reveal 的结果
    for (std::size_t len : {1u, 2u, 4u, 5u, 8u, 9u, 17u}) {
        const std::wstring plain(len, L'x');
        secret.assign(plain);
        const std::wstring back = secret.reveal();
        CHECK(back == plain);
        CHECK_EQ(back.size(), len);
    }

    // 重新 assign 覆盖旧口令
    secret.assign(L"second");
    CHECK(secret.reveal() == std::wstring(L"second"));

    // 先用长口令再换短口令：复用的解密工作区不能带出上一次的尾巴
    secret.assign(L"a-much-longer-password-1234567890");
    CHECK(secret.reveal() == std::wstring(L"a-much-longer-password-1234567890"));
    secret.assign(L"short");
    CHECK(secret.reveal() == std::wstring(L"short"));

    // UTF-8 入口：中文密码往返不能损坏
    const std::string utf8Password = "p@ss \xe4\xb8\xad\xe6\x96\x87 word";
    secret.assignUtf8(utf8Password);
    CHECK(secret.revealUtf8() == utf8Password);

    secret.clear();
    CHECK(secret.empty());
    CHECK(secret.reveal().empty());

    // 移动之后密文仍可解
    secret.assign(L"move-me");
    ProtectedSecret moved(std::move(secret));
    CHECK(moved.reveal() == std::wstring(L"move-me"));
    CHECK(secret.empty());
}

// 保险库：文件格式 + 主密码 + 篡改检测 + 改密码
void testVault() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "rshell_vault_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    auto readAll = [](const std::wstring& p) {
        std::ifstream in(fs::path(p), std::ios::binary);
        return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in),
                                         std::istreambuf_iterator<char>());
    };
    auto writeAll = [](const std::wstring& p, const std::vector<std::uint8_t>& data) {
        std::ofstream out(fs::path(p), std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(data.data()),
                  static_cast<std::streamsize>(data.size()));
    };

    const std::wstring path = (dir / "main.rvault").wstring();
    const std::wstring password = L"correct horse 中文 battery";
    std::string error;

    // --- 创建：返回时已解锁，文件已落盘
    Vault vault;
    CHECK(Vault::create(path, password, vault, 2000, &error));
    CHECK(error.empty());
    CHECK(vault.unlocked());
    CHECK(vault.names().empty());
    CHECK(fs::exists(fs::path(path)));

    Vault rejected;
    CHECK(!Vault::create(L"", password, rejected, 2000, &error));
    CHECK(!Vault::create((dir / "nopwd.rvault").wstring(), L"", rejected, 2000, &error));
    CHECK(!rejected.unlocked());

    // 默认路径落在 %LOCALAPPDATA%\rshell\vault.dat
    const std::wstring defaultFile = Vault::defaultPath();
    CHECK(defaultFile.find(L"vault.dat") != std::wstring::npos);
    CHECK(defaultFile.find(L"rshell") != std::wstring::npos);

    // --- 写入条目（含中文与空串）后保存
    vault.set("user@host:22", "s3cret!");
    vault.set("中文会话名", "p@ss 中文 word");
    vault.set("empty-secret", "");
    CHECK_EQ(vault.names().size(), static_cast<std::size_t>(3));
    CHECK(vault.has("user@host:22"));
    CHECK(!vault.has("missing"));
    std::string got;
    CHECK(vault.get("user@host:22", got));
    CHECK_EQ(got, std::string("s3cret!"));
    CHECK(vault.get("empty-secret", got));
    CHECK_EQ(got, std::string(""));
    CHECK(!vault.get("missing", got));
    CHECK(vault.save(&error));

    // 文件里不能出现明文口令
    std::vector<std::uint8_t> bytes = readAll(path);
    CHECK(bytes.size() > 32);
    CHECK(bytes.size() < 4096);
    const std::string raw(bytes.begin(), bytes.end());
    CHECK(raw.find("s3cret!") == std::string::npos);
    CHECK(raw.find("p@ss") == std::string::npos);

    // --- 重新打开：条目完整
    Vault reopened;
    error.clear();
    CHECK(Vault::open(path, password, reopened, &error));
    CHECK(reopened.unlocked());
    CHECK_EQ(reopened.names().size(), static_cast<std::size_t>(3));
    CHECK(reopened.get("中文会话名", got));
    CHECK_EQ(got, std::string("p@ss 中文 word"));

    // 同样的主密码、不同的库：随机盐保证两份文件不一样
    Vault second;
    const std::wstring path2 = (dir / "second.rvault").wstring();
    CHECK(Vault::create(path2, password, second, 2000, &error));
    CHECK(readAll(path2) != bytes);

    // 默认迭代次数：文件头要如实记录，且建/开都能走通
    Vault defaultIters;
    const std::wstring path3 = (dir / "default_iters.rvault").wstring();
    const auto started = std::chrono::steady_clock::now();
    CHECK(Vault::create(path3, L"默认迭代口令", defaultIters, kVaultDefaultIterations, &error));
    const auto spent = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - started)
                           .count();
    std::cout << "vault 默认 KDF（600k 次 PBKDF2）耗时：" << spent << " ms\n";
    const std::vector<std::uint8_t> header = readAll(path3);
    CHECK(header.size() > 16);
    const std::uint32_t storedIters =
        static_cast<std::uint32_t>(header[12]) |
        (static_cast<std::uint32_t>(header[13]) << 8) |
        (static_cast<std::uint32_t>(header[14]) << 16) |
        (static_cast<std::uint32_t>(header[15]) << 24);
    CHECK_EQ(storedIters, kVaultDefaultIterations);
    Vault defaultOpened;
    CHECK(Vault::open(path3, L"默认迭代口令", defaultOpened, &error));
    CHECK(defaultOpened.unlocked());

    // --- 错误口令 / 不存在的文件
    Vault wrong;
    error.clear();
    CHECK(!Vault::open(path, L"wrong password", wrong, &error));
    CHECK(!error.empty());
    CHECK(!wrong.unlocked());
    error.clear();
    CHECK(!Vault::open((dir / "missing.rvault").wstring(), password, wrong, &error));
    CHECK(!error.empty());

    // --- 篡改检测
    auto tampered = bytes;
    tampered[tampered.size() - 20] ^= 0x01;  // 条目区密文
    writeAll(path, tampered);
    CHECK(!Vault::open(path, password, wrong, &error));

    tampered = bytes;
    tampered[16] ^= 0x01;  // salt（会被 slot 的 AAD 覆盖）
    writeAll(path, tampered);
    CHECK(!Vault::open(path, password, wrong, &error));

    tampered = bytes;
    tampered[12] ^= 0x01;  // 迭代次数（同样在 AAD 里）
    writeAll(path, tampered);
    CHECK(!Vault::open(path, password, wrong, &error));

    tampered = bytes;
    tampered[8] = 99;  // version 改高
    writeAll(path, tampered);
    error.clear();
    CHECK(!Vault::open(path, password, wrong, &error));
    CHECK(error.find("更高版本") != std::string::npos);

    tampered = bytes;
    tampered.resize(tampered.size() / 2);  // 截断
    writeAll(path, tampered);
    CHECK(!Vault::open(path, password, wrong, &error));

    tampered = bytes;
    tampered.push_back(0x00);  // 尾部多余数据
    writeAll(path, tampered);
    CHECK(!Vault::open(path, password, wrong, &error));

    writeAll(path, bytes);  // 复原
    CHECK(Vault::open(path, password, reopened, &error));

    // --- 删条目
    CHECK(reopened.remove("empty-secret"));
    CHECK(!reopened.has("empty-secret"));
    CHECK(!reopened.remove("empty-secret"));
    CHECK(reopened.save(&error));

    // --- 换主密码：条目不变，旧口令失效
    CHECK(reopened.changeMasterPassword(L"新主密码 pass", &error));
    Vault oldPwd, newPwd;
    CHECK(!Vault::open(path, password, oldPwd, &error));
    CHECK(Vault::open(path, L"新主密码 pass", newPwd, &error));
    CHECK_EQ(newPwd.names().size(), static_cast<std::size_t>(2));
    CHECK(newPwd.get("user@host:22", got));
    CHECK_EQ(got, std::string("s3cret!"));

    // --- 锁定：DEK 与条目都丢掉，save 被拒绝
    newPwd.lock();
    CHECK(!newPwd.unlocked());
    CHECK(!newPwd.has("user@host:22"));
    CHECK(!newPwd.get("user@host:22", got));
    error.clear();
    CHECK(!newPwd.save(&error));
    CHECK(!error.empty());

    // 锁定后重新打开仍然可用
    Vault relocked;
    CHECK(Vault::open(path, L"新主密码 pass", relocked, &error));
    CHECK(relocked.has("user@host:22"));

    // --- TPM：未启用时 openWithTpm 干净失败（不崩、不误放行）
    Vault viaTpm;
    error.clear();
    CHECK(!Vault::openWithTpm(path, viaTpm, &error));
    CHECK(!error.empty());
    CHECK(!viaTpm.unlocked());

    // 界面在弹出解锁框之前只读文件头，判断要不要给「用 TPM 解锁」按钮
    CHECK(!Vault::tpmSlotPresent(path));
    CHECK(!Vault::tpmSlotPresent((dir / "missing.rvault").wstring()));

    // 真机 TPM 会弹 Windows 安全确认框，只在显式设置环境变量时才跑
    if (std::getenv("RSHELL_TEST_TPM") != nullptr && Vault::tpmAvailable()) {
        // TPM slot 的字节开销固定：type1+flags1+reserved2+len4+nonce12 + 256(OAEP)
        std::error_code sizeEc;
        const std::uintmax_t sizeBefore = fs::file_size(path, sizeEc);
        bool ok = relocked.enableTpm(&error);
        if (!ok) std::cout << "  enableTpm 失败：" << error << "\n";
        CHECK(ok);
        CHECK_EQ(fs::file_size(path, sizeEc), sizeBefore + 276);
        CHECK(relocked.hasTpmSlot());
        CHECK(Vault::tpmSlotPresent(path));
        Vault tpmOpened;
        const auto tpmStart = std::chrono::steady_clock::now();
        ok = Vault::openWithTpm(path, tpmOpened, &error);
        const long long tpmMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - tpmStart).count();
        std::cout << "vault TPM 解锁耗时：" << tpmMs << " ms\n";
        if (!ok) std::cout << "  openWithTpm 失败：" << error << "\n";
        CHECK(ok);
        CHECK(tpmOpened.unlocked());
        CHECK(tpmOpened.get("user@host:22", got));
        CHECK_EQ(got, std::string("s3cret!"));
        // TPM 解锁之外，主密码依然可用
        Vault stillPwd;
        ok = Vault::open(path, L"新主密码 pass", stillPwd, &error);
        if (!ok) std::cout << "  主密码回退失败：" << error << "\n";
        CHECK(ok);

        // TPM 密钥按文件路径派生：换路径后 TPM slot 失效，主密码仍可用，
        // 重新 enableTpm 可以恢复（对应“把 vault.dat 搬到别处”的场景）
        const std::wstring movedPath = (dir / "moved.rvault").wstring();
        std::error_code copyEc;
        fs::copy_file(path, movedPath, fs::copy_options::overwrite_existing, copyEc);
        Vault movedTpm;
        CHECK(!Vault::openWithTpm(movedPath, movedTpm, &error));
        Vault movedPwd;
        ok = Vault::open(movedPath, L"新主密码 pass", movedPwd, &error);
        if (!ok) std::cout << "  换路径后主密码打开失败：" << error << "\n";
        CHECK(ok);
        CHECK(movedPwd.get("user@host:22", got));
        CHECK_EQ(got, std::string("s3cret!"));
        ok = movedPwd.enableTpm(&error);
        if (!ok) std::cout << "  换路径后重新 enableTpm 失败：" << error << "\n";
        CHECK(ok);
        CHECK(Vault::tpmSlotPresent(movedPath));
        CHECK(Vault::openWithTpm(movedPath, movedTpm, &error));
        CHECK(movedTpm.disableTpm(&error));

        ok = tpmOpened.disableTpm(&error);
        if (!ok) std::cout << "  disableTpm 失败：" << error << "\n";
        CHECK(ok);
        CHECK(!tpmOpened.hasTpmSlot());
        CHECK(!Vault::tpmSlotPresent(path));
        Vault noTpm;
        CHECK(!Vault::openWithTpm(path, noTpm, &error));
    } else {
        std::cout << "SKIP TPM 解锁（未设置 RSHELL_TEST_TPM 或本机无 TPM）\n";
    }

    fs::remove_all(dir, ec);
}

void testTerminalBasics() {
    Terminal term(10, 3);
    term.feed("hello");
    CHECK_EQ(term.plainLine(0), std::string("hello"));
    CHECK_EQ(term.cursorCol(), 5);
    CHECK_EQ(term.cursorRow(), 0);

    // CR/LF 与自动滚动
    term.feed("\r\nworld");
    CHECK_EQ(term.plainLine(1), std::string("world"));
    CHECK_EQ(term.cursorRow(), 1);

    // 光标定位（1 基）
    term.feed("\x1b[3;4HX");
    CHECK_EQ(term.cursorRow(), 2);
    CHECK_EQ(term.cursorCol(), 4);
    CHECK_EQ(term.plainLine(2), std::string("   X"));

    // 擦除整屏
    term.feed("\x1b[2J");
    CHECK_EQ(term.plainLine(0), std::string(""));
    CHECK_EQ(term.plainLine(2), std::string(""));

    // 自动换行
    Terminal wrap(10, 3);
    wrap.feed("abcdefghijkl");
    CHECK_EQ(wrap.plainLine(0), std::string("abcdefghij"));
    CHECK_EQ(wrap.plainLine(1), std::string("kl"));
}

void testTerminalColors() {
    Terminal term(20, 3);
    term.feed("\x1b[31mR\x1b[0mN");
    CHECK_EQ(term.lineAt(0)[0].fg, term.theme().palette[1]);
    CHECK_EQ(term.lineAt(0)[1].fg, term.theme().fg);

    term.feed("\x1b[38;5;196mX");
    CHECK_EQ(term.lineAt(0)[2].fg, static_cast<std::uint32_t>(0xFF0000));

    term.feed("\x1b[48;2;1;2;3mY");
    CHECK_EQ(term.lineAt(0)[3].bg, static_cast<std::uint32_t>(0x010203));

    term.feed("\x1b[1;4;7mZ");
    const Cell& cell = term.lineAt(0)[4];
    CHECK((cell.flags & kFlagBold) != 0);
    CHECK((cell.flags & kFlagUnderline) != 0);
    CHECK((cell.flags & kFlagReverse) != 0);

    term.feed("\x1b[0m");
    CHECK_EQ(term.plainLine(0).substr(2), std::string("XYZ"));
}

void testTerminalWideAndScrollback() {
    Terminal term(10, 2);
    term.feed("\xE4\xB8\xAD" "a");  // 中 + a
    CHECK((term.lineAt(0)[0].flags & kFlagWide) != 0);
    CHECK((term.lineAt(0)[1].flags & kFlagWideTail) != 0);
    CHECK_EQ(term.lineAt(0)[2].ch, static_cast<char32_t>(U'a'));

    Terminal scroll(10, 2);
    scroll.feed("a\r\nb\r\nc");
    CHECK_EQ(scroll.scrollbackCount(), static_cast<std::size_t>(1));
    CHECK_EQ(scroll.plainLine(0), std::string("a"));
    CHECK_EQ(scroll.plainLine(1), std::string("b"));
    CHECK_EQ(scroll.plainLine(2), std::string("c"));

    scroll.scrollView(1);
    CHECK_EQ(scroll.scrollOffset(), 1);
    scroll.noteOutput();
    CHECK_EQ(scroll.scrollOffset(), 0);
}

void testTerminalFragmentedUtf8() {
    // 网络分包不能影响文字、宽字符网格、颜色或控制序列的解析结果。
    const std::string output = "A中文🙂\x1b[31m红\x1b[0m\r\n"
                               "┌─┐\x1b]0;中文🙂title\x1b\\"
                               "\x1b]7;file://host/中文\x07\x1b[6n";
    Terminal whole(32, 3);
    whole.feed(output);
    const std::string response = whole.takeResponse();
    auto checkSame = [&](Terminal& fragmented) {
        bool cellsEqual = fragmented.lineCount() == whole.lineCount();
        for (std::size_t row = 0; row < whole.lineCount() && cellsEqual; ++row) {
            const auto& expected = whole.lineAt(row);
            const auto& actual = fragmented.lineAt(row);
            cellsEqual = actual.size() == expected.size();
            for (std::size_t col = 0; col < expected.size() && cellsEqual; ++col)
                cellsEqual = actual[col].ch == expected[col].ch &&
                             actual[col].fg == expected[col].fg &&
                             actual[col].bg == expected[col].bg &&
                             actual[col].flags == expected[col].flags;
        }
        CHECK(cellsEqual);
        CHECK_EQ(fragmented.cursorCol(), whole.cursorCol());
        CHECK_EQ(fragmented.cursorRow(), whole.cursorRow());
        CHECK_EQ(fragmented.title(), whole.title());
        CHECK_EQ(fragmented.cwd(), whole.cwd());
        CHECK_EQ(fragmented.takeResponse(), response);
    };
    for (std::size_t split = 0; split <= output.size(); ++split) {
        Terminal fragmented(32, 3);
        fragmented.feed(output.substr(0, split));
        fragmented.feed("");
        fragmented.feed(output.substr(split));
        checkSame(fragmented);
    }
    Terminal bytes(32, 3);
    for (char byte : output) bytes.feed(std::string(1, byte));
    checkSame(bytes);
    CHECK_EQ(bytes.plainLine(0), std::string("A中文🙂红"));
    CHECK_EQ(bytes.plainLine(1), std::string("┌─┐"));

    // 不完整字符遇到控制字节或非法续字节后丢弃，不能污染后面的输入。
    for (const std::string control : {std::string("\r\n"), std::string("\x1b[31m"),
                                      std::string("\x7f")}) {
        Terminal interrupted(16, 3);
        interrupted.feed("\xe4");
        interrupted.feed(control);
        interrupted.feed("\xb8\xad");
        interrupted.feed("中文🙂");
        const std::size_t row = control == "\r\n" ? 1 : 0;
        CHECK_EQ(interrupted.plainLine(row), std::string("中文🙂"));
    }
    Terminal invalid(16, 3);
    invalid.feed("\xe4");
    invalid.feed("X中文");
    CHECK_EQ(invalid.plainLine(0), std::string("X中文"));
    invalid.feed("\xf0\x9f");
    invalid.reset();
    invalid.feed("\x99\x82" "OK");
    CHECK_EQ(invalid.plainLine(0), std::string("OK"));
}

void testTerminalResizeKeepsContent() {
    // 窗口缩小时优先裁掉光标下方的空白行：已有输出不应被整段推进历史
    Terminal term(20, 12);
    term.feed("line1\r\nline2\r\nline3");
    CHECK_EQ(term.plainLine(0), std::string("line1"));
    CHECK_EQ(term.plainLine(2), std::string("line3"));

    term.resize(20, 6);
    CHECK_EQ(term.scrollbackCount(), static_cast<std::size_t>(0));
    CHECK_EQ(term.plainLine(0), std::string("line1"));
    CHECK_EQ(term.plainLine(2), std::string("line3"));

    // 纯空白行不进历史（否则最大化/还原一次就塞进几十行）
    Terminal blank(10, 8);
    blank.resize(10, 4);
    CHECK_EQ(blank.scrollbackCount(), static_cast<std::size_t>(0));

    // 列宽变化（AI 面板停靠 / 取消停靠）不能把已有文本截断：
    // 变窄时软换行，变宽时再并回原来的折行位置
    Terminal reflow(20, 12);
    reflow.feed("0123456789abcdefghijTAIL\r\nsecond line\r\n");
    CHECK_EQ(reflow.plainLine(0), std::string("0123456789abcdefghij"));
    CHECK_EQ(reflow.plainLine(1), std::string("TAIL"));
    reflow.resize(8, 12);
    CHECK_EQ(reflow.plainLine(0), std::string("01234567"));
    CHECK_EQ(reflow.plainLine(1), std::string("89abcdef"));
    CHECK_EQ(reflow.plainLine(2), std::string("ghijTAIL"));
    CHECK_EQ(reflow.plainLine(3), std::string("second l"));
    reflow.resize(20, 12);
    CHECK_EQ(reflow.plainLine(0), std::string("0123456789abcdefghij"));
    CHECK_EQ(reflow.plainLine(1), std::string("TAIL"));
    CHECK_EQ(reflow.plainLine(2), std::string("second line"));
    CHECK_EQ(reflow.scrollbackCount(), static_cast<std::size_t>(0));

    // 反复停靠/取消停靠也不能把折行标记丢掉（丢了下一次就并不回来）
    for (int round = 0; round < 3; ++round) {
        reflow.resize(8, 12);
        reflow.resize(20, 12);
        CHECK_EQ(reflow.plainLine(0), std::string("0123456789abcdefghij"));
        CHECK_EQ(reflow.plainLine(1), std::string("TAIL"));
        CHECK_EQ(reflow.plainLine(2), std::string("second line"));
    }

    // 行数不够时折出来的行进历史，但一个字都不能丢
    Terminal squeeze(20, 5);
    squeeze.feed("0123456789abcdefghijTAIL\r\nsecond line\r\n");
    squeeze.resize(8, 5);
    std::string all;
    for (std::size_t i = 0; i < squeeze.lineCount(); ++i) all += squeeze.plainLine(i) + "\n";
    CHECK(all.find("01234567") != std::string::npos);
    CHECK(all.find("89abcdef") != std::string::npos);
    CHECK(all.find("ghijTAIL") != std::string::npos);
    CHECK(all.find("second l") != std::string::npos);
    CHECK(all.find("ine") != std::string::npos);
}

void testTerminalResizeLongHistory() {
    Terminal wide(16, 3);
    wide.feed("AB中文🙂CD");
    wide.resize(6, 3);
    CHECK_EQ(wide.plainLine(0), std::string("AB中文"));
    CHECK_EQ(wide.plainLine(1), std::string("🙂CD"));
    CHECK((wide.lineAt(1)[0].flags & kFlagWide) != 0);
    CHECK((wide.lineAt(1)[1].flags & kFlagWideTail) != 0);
    wide.resize(16, 3);
    CHECK_EQ(wide.plainLine(0), std::string("AB中文🙂CD"));

    Terminal term(24, 4, 2000);
    for (int i = 0; i < 1800; ++i)
        term.feed("row" + std::to_string(i) + "中文🙂\r\n");
    CHECK(term.scrollbackCount() > 1500);
    const std::size_t history = term.scrollbackCount();
    std::vector<std::string> original;
    for (std::size_t row = 0; row < term.lineCount(); ++row)
        original.push_back(term.plainLine(row));

    // 未重排的旧前缀和最近的宽字符行都要保留，反复改变列宽不会丢行/并错行。
    for (int round = 0; round < 3; ++round) {
        term.resize(18, 4);
        term.resize(24, 4);
        CHECK_EQ(term.scrollbackCount(), history);
        bool sameText = term.lineCount() == original.size();
        for (std::size_t row = 0; row < original.size() && sameText; ++row)
            sameText = term.plainLine(row) == original[row];
        CHECK(sameText);
        CHECK_EQ(term.lineAt(history - 1)[7].ch, static_cast<char32_t>(U'中'));
        CHECK((term.lineAt(history - 1)[8].flags & kFlagWideTail) != 0);
    }

    // 缩放后继续输出，回滚上限、淘汰顺序和文本搜索仍然一致。
    for (int i = 1800; i < 2200; ++i)
        term.feed("row" + std::to_string(i) + "中文🙂\r\n");
    CHECK_EQ(term.scrollbackCount(), static_cast<std::size_t>(2000));
    CHECK_EQ(term.plainLine(0), std::string("row197中文🙂"));
    CHECK(term.findAll(U"row0中").empty());
    CHECK_EQ(term.findAll(U"row2199中文🙂").size(), static_cast<std::size_t>(1));
    term.scrollView(2000);
    CHECK_EQ(term.scrollOffset(), 2000);
    term.scrollToBottom();
    CHECK_EQ(term.scrollOffset(), 0);
}

void testTerminalAltScreenAndMisc() {
    Terminal term(10, 3);
    term.feed("main");
    term.feed("\x1b[?1049h");
    term.feed("alt");
    CHECK_EQ(term.plainLine(0), std::string("alt"));

    term.feed("\x1b[?1049l");
    CHECK_EQ(term.plainLine(0), std::string("main"));

    // 光标可见性：备用屏（vim / btop 等 TUI）同样要显示光标，
    // 显不显示完全交给应用的 DECSET/DECRST 25，否则 TUI 里永远没有光标
    CHECK(term.cursorVisible());
    term.feed("\x1b[?25l");
    CHECK(!term.cursorVisible());
    term.feed("\x1b[?25h");
    CHECK(term.cursorVisible());
    term.feed("\x1b[?1049h");
    CHECK(term.cursorVisible());  // 进备用屏也要有光标
    term.feed("\x1b[?25l");
    CHECK(!term.cursorVisible());  // 应用点名隐藏时才隐藏
    term.feed("\x1b[?1049l");
    CHECK(term.cursorVisible());  // 回到主屏恢复可见，不被 TUI 遗留的 ?25l 带走

    // ?1049l 还要把光标恢复到进入前的行：TUI 退出后 shell 的提示符才接着原来的
    // 输入行往下走，而不是停在 vim / less 最后待过的屏幕中间盖住已有内容
    Terminal pos(12, 4);
    pos.feed("one\r\n$ ");
    CHECK_EQ(pos.cursorRow(), 1);
    CHECK_EQ(pos.cursorCol(), 2);
    pos.feed("\x1b[?1049h");
    pos.feed("\x1b[3;7Halt");
    CHECK_EQ(pos.cursorRow(), 2);
    pos.feed("\x1b[?1049l");
    CHECK_EQ(pos.cursorRow(), 1);
    CHECK_EQ(pos.cursorCol(), 2);
    CHECK_EQ(pos.plainLine(0), std::string("one"));

    // ?47l / ?1047l 按 xterm 的语义不动光标：沿用备用屏里的位置
    Terminal keep(12, 4);
    keep.feed("one\r\ntwo");
    keep.feed("\x1b[?47h");
    keep.feed("\x1b[2;1Hx");
    keep.feed("\x1b[?47l");
    CHECK_EQ(keep.cursorRow(), 1);
    CHECK_EQ(keep.cursorCol(), 1);
    CHECK_EQ(keep.plainLine(1), std::string("two"));  // 主屏内容照旧

    // 窗口标题
    term.feed("\x1b]0;hello title\x07");
    CHECK_EQ(term.title(), std::string("hello title"));

    // OSC 7：远端 shell 上报的工作目录（file://host/path），GUI 用它让文件面板跟随 cd
    Terminal cwdTerm(20, 4);
    CHECK(cwdTerm.cwd().empty());
    CHECK(!cwdTerm.takeCwdChange());
    cwdTerm.feed("\x1b]7;file://host/home/user/project\x07");
    CHECK_EQ(cwdTerm.cwd(), std::string("/home/user/project"));
    CHECK(cwdTerm.takeCwdChange());
    CHECK(!cwdTerm.takeCwdChange());  // 同一目录反复上报不重复触发
    cwdTerm.feed("\x1b]7;file:///var/log\x1b\\");  // 空 host + ST 结尾
    CHECK_EQ(cwdTerm.cwd(), std::string("/var/log"));
    CHECK(cwdTerm.takeCwdChange());
    cwdTerm.feed("\x1b]7;file://host/home/a%20b\x07");  // 百分号编码
    CHECK_EQ(cwdTerm.cwd(), std::string("/home/a b"));
    // 标题类 OSC 不影响目录
    cwdTerm.feed("\x1b]2;dircase\x07");
    CHECK_EQ(cwdTerm.title(), std::string("dircase"));
    CHECK_EQ(cwdTerm.cwd(), std::string("/home/a b"));
    // 没有路径的报文忽略
    cwdTerm.feed("\x1b]7;file://host\x07");
    CHECK_EQ(cwdTerm.cwd(), std::string("/home/a b"));
    // 全复位（ESC c）清掉目录：换会话后不会误跟随旧连接的位置
    cwdTerm.feed("\x1b" "c");
    CHECK(cwdTerm.cwd().empty());

    // 注入 OSC 7 钩子的三步序列：第 1 步的 `stty -echo` 一定会被远端 tty 回显，
    // 擦几行由本地终端模型数出来（注入起点 → 当前光标），回到起点行首再清到屏尾
    {
        Terminal hook(40, 6);
        hook.feed("user@host:~$ ");
        const long long startLine =
            static_cast<long long>(hook.scrollbackCount()) + hook.cursorRow();
        hook.feed(" stty -echo\r\n");  // 第 1 步：tty 把命令回显在提示符后面并换行
        const long long nowLine =
            static_cast<long long>(hook.scrollbackCount()) + hook.cursorRow();
        const int erase = static_cast<int>(nowLine - startLine);
        CHECK_EQ(erase, 1);
        hook.feed("\x1b[" + std::to_string(erase) + "A\r\x1b[J");  // 第 2 步开头
        hook.feed("\x1b]7;file://host/home/user\x07");
        hook.feed("\r\x1b[2K");
        hook.feed("user@host:~$ ");  // 第 3 步之后 shell 重画提示符
        CHECK(hook.textRange(0, 0, 5, 40).find("stty") == std::string::npos);
        CHECK_EQ(hook.plainLine(0), std::string("user@host:~$"));  // plainLine 去掉行尾空格
    }

    // 远端在注入期间多打了一行（precmd 输出之类）：ESC[<n>A + ESC[J 一次擦两行
    {
        Terminal hook(40, 6);
        hook.feed("user@host:~$ ");
        const long long startLine =
            static_cast<long long>(hook.scrollbackCount()) + hook.cursorRow();
        hook.feed(" stty -echo\r\n");
        hook.feed("motd line\r\n");  // 远端多出来的一行
        const long long nowLine =
            static_cast<long long>(hook.scrollbackCount()) + hook.cursorRow();
        const int erase = static_cast<int>(nowLine - startLine);
        CHECK_EQ(erase, 2);
        hook.feed("\x1b[" + std::to_string(erase) + "A\r\x1b[J");
        hook.feed("user@host:~$ ");
        CHECK(hook.textRange(0, 0, 5, 40).find("stty") == std::string::npos);
        CHECK(hook.textRange(0, 0, 5, 40).find("motd") == std::string::npos);
    }

    // 注入脚本本身：printf 格式串只能有一层反斜杠。写成 \\033 远端 printf 打印的
    // 就是字面的 "\033[1A"，屏幕上的 stty 残留正是这么留下来的
    {
        const std::string script = buildCwdHookScript(2);
        CHECK_EQ(script.substr(0, 26), std::string("printf '\\033[2A\\r\\033[J'; "));
        CHECK(script.find("\\033]7;file://%s%s\\033\\\\") != std::string::npos);
        CHECK(script.find("\\\\033") == std::string::npos);  // 不该出现双层反斜杠
        CHECK_EQ(buildCwdHookScript(0).substr(0, 24), std::string("printf '\\033[1A\\r\\033[J'"));
        // zsh 的数组追加语法必须藏在 eval 字符串里，否则 ash 解析到未执行分支也会报错
        CHECK(script.find("eval 'precmd_functions+=(__rshell_cwd)'") != std::string::npos);
        CHECK(script.find("then precmd_functions") == std::string::npos);
        // 没有提示符钩子的 shell（ash/dash）用包装 cd 跟随目录
        CHECK(script.find("else cd(){ command cd \"$@\"&&__rshell_cwd;}") != std::string::npos);
        // OpenWrt ash 的整行上限 512 字节：钩子 + 确认帧要留出余量
        CHECK(buildCwdHookScript(2).size() + 96 < 512);
        // 脚本里不能夹带真实的 CR / ESC 字节：那是发给远端 printf 的转义文本，
        // 混进真字节会把命令行拆开（bash 掉进 PS2 续行，屏幕上多一个 "> "）
        CHECK(script.find('\r') == std::string::npos);
        CHECK(script.find('\x1b') == std::string::npos);
        const std::string restore = buildCwdHookRestoreEcho();
        CHECK_EQ(restore, std::string("stty echo; printf '\\r\\033[2K'"));
        CHECK(restore.find('\r') == std::string::npos);    // 真正的回车由调用方补
        CHECK(restore.find('\x1b') == std::string::npos);
        const std::string input=buildCwdHookInput(restore,"test-unique-3");
        CHECK(input.front()==' ');
        CHECK(input.find(restore)!=std::string::npos);
        CHECK(input.find("builtin history -d \"${n%\\*}\"")!=std::string::npos);
        CHECK(input.find("$HISTCMD")==std::string::npos);
        CHECK(input.find("unset -f __rshell_hist_test_unique_3")!=std::string::npos);
        CHECK(input.find(" # __rshell_init_test-unique-3")!=std::string::npos);
        CHECK(input.find("history -c")==std::string::npos);
        CHECK(input.find("HISTCONTROL=")==std::string::npos && input.find("HISTIGNORE=")==std::string::npos);
        // OpenWrt BusyBox ash 的行编辑上限是 512 字节：第一阶段包裹后必须留出余量
        CHECK(buildCwdHookInput(std::string(110, 'x'), "test-unique-1").size() < 512);
        bool invalid=false;
        try { buildCwdHookInput("stty echo","bad'; tag"); } catch(const Error&) { invalid=true; }
        CHECK(invalid);
        invalid=false;
        try { buildCwdHookInput("stty echo\nother-command","valid-tag"); } catch(const Error&) { invalid=true; }
        CHECK(invalid);
    }

    // 私有集成确认可跨任意分包；恢复初始化画面时保留新目录、标题和尺寸。
    {
        Terminal integration(24,4);
        integration.feed("LOGIN\r\n$ ");
        Terminal snapshot=integration;
        const std::string ack="\x1b]777;rshell-cwd;42:1\x07";
        for (char byte : ack) integration.feed(std::string(1,byte));
        auto acknowledgements=integration.takeShellIntegrationAcks();
        CHECK_EQ(acknowledgements.size(),static_cast<std::size_t>(1));
        CHECK_EQ(acknowledgements.front(),std::string("42:1"));
        CHECK(integration.takeShellIntegrationAcks().empty());
        integration.feed(std::string(240,'x')+"stty -echo\r\n\x1b]7;file://localhost/new-dir\x07\x1b]0;new-title\x07");
        integration.resize(30,5);
        integration.restoreDisplay(std::move(snapshot));
        CHECK_EQ(integration.cols(),30); CHECK_EQ(integration.rows(),5);
        CHECK_EQ(integration.cwd(),std::string("/new-dir"));
        CHECK_EQ(integration.title(),std::string("new-title"));
        CHECK_EQ(integration.plainLine(0),std::string("LOGIN"));
        for (std::size_t row=0;row<integration.lineCount();++row)
            CHECK(integration.plainLine(row).find("stty")==std::string::npos);
        for (int i=0;i<12;++i) integration.feed(ack);
        CHECK_EQ(integration.takeShellIntegrationAcks().size(),static_cast<std::size_t>(8));
        integration.feed(ack); integration.reset();
        CHECK(integration.takeShellIntegrationAcks().empty());
    }

    // 光标位置查询响应
    term.feed("\x1b[2;3H\x1b[6n");
    CHECK_EQ(term.takeResponse(), std::string("\x1b[2;3R"));

    // 插入/删除行
    Terminal lines(8, 3);
    lines.feed("one\r\ntwo\r\nthree");
    lines.feed("\x1b[1;1H\x1b[L");
    CHECK_EQ(lines.plainLine(0), std::string(""));
    CHECK_EQ(lines.plainLine(1), std::string("one"));

    // 选择文本
    CHECK_EQ(lines.textRange(1, 0, 1, 3), std::string("one"));
}

void testTerminalTuiCompat() {
    // DEC Special Graphics：ESC ( 0 后 l/q/k/x 变成制表符
    Terminal dec(12, 3);
    dec.feed("\x1b(0lqqqk\x1b(Babc");
    CHECK_EQ(dec.plainLine(0),
             std::string("\xE2\x94\x8C\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x90" "abc"));
    dec.feed("\r\nx");
    CHECK_EQ(dec.plainLine(1), std::string("x"));

    // SO/SI 切换 G1/G0
    Terminal g1(10, 2);
    g1.feed("\x1b)0\x0elqk\x0f" "a");
    CHECK_EQ(g1.plainLine(0), std::string("\xE2\x94\x8C\xE2\x94\x80\xE2\x94\x90" "a"));

    // REP（CSI b）重复上一个字符
    Terminal rep(10, 2);
    rep.feed("\xE2\x94\x80\x1b[4b");  // ─ 重复 5 次
    CHECK_EQ(rep.plainLine(0), std::string("\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80"));

    // 鼠标 / 光标键 / 焦点上报模式
    Terminal modes(10, 2);
    CHECK(modes.mouseMode() == MouseMode::None);
    modes.feed("\x1b[?1000h");
    CHECK(modes.mouseMode() == MouseMode::X10);
    modes.feed("\x1b[?1002h\x1b[?1006h");
    CHECK(modes.mouseMode() == MouseMode::Button);
    CHECK(modes.mouseSgr());
    modes.feed("\x1b[?1003h");
    CHECK(modes.mouseMode() == MouseMode::Any);
    modes.feed("\x1b[?1003l\x1b[?1000l");
    CHECK(modes.mouseMode() == MouseMode::None);
    CHECK(!modes.applicationCursorKeys());
    modes.feed("\x1b[?1h");
    CHECK(modes.applicationCursorKeys());
    modes.feed("\x1b[?1004h");
    CHECK(modes.focusReporting());

    // VS16：把前一个字符升级为双宽，保持列对齐
    Terminal vs(10, 2);
    vs.feed("\xE2\x9A\xA0\xEF\xB8\x8F" "x");  // ⚠️ + x
    CHECK((vs.lineAt(0)[0].flags & kFlagWide) != 0);
    CHECK((vs.lineAt(0)[1].flags & kFlagWideTail) != 0);
    CHECK_EQ(vs.lineAt(0)[2].ch, static_cast<char32_t>(U'x'));

    // 字符宽度：emoji 双宽，制表符/歧义宽度符号单宽
    CHECK_EQ(Terminal::charWidth(0x1F600), 2);
    CHECK_EQ(Terminal::charWidth(0x26A1), 2);
    CHECK_EQ(Terminal::charWidth(0x2500), 1);
    CHECK_EQ(Terminal::charWidth(0x2502), 1);
    CHECK_EQ(Terminal::charWidth(0x25CB), 1);
    CHECK_EQ(Terminal::charWidth(0x4E2D), 2);
    CHECK_EQ(Terminal::charWidth(0xFE0F), 0);

    // CSI > 4 ; 1 m 是 xterm 的 modifyOtherKeys，不是 SGR；
    // 误当作 SGR 4;1 会把之后所有空白画上下划线（屏幕上像一条条横线）
    Terminal keyMode(10, 2);
    keyMode.feed("\x1b[>4;1m\x1b[1;1H\x1b[38;2;255;255;255m\x1b[49m    ");
    CHECK_EQ(keyMode.lineAt(0)[0].flags & (kFlagUnderline | kFlagBold), 0);
    keyMode.feed("\x1b[0m\x1b[4m\x1b[2;1Hu");
    CHECK((keyMode.lineAt(1)[0].flags & kFlagUnderline) != 0);  // 普通 CSI 4 m 仍然有效

    // DECRQM（CSI ? Ps $ p）报告模式状态，程序无需等超时
    Terminal rqm(10, 2);
    rqm.feed("\x1b[?2026$p");
    CHECK_EQ(rqm.takeResponse(), std::string("\x1b[?2026;0$y"));
    rqm.feed("\x1b[?2004h\x1b[?2004$p");
    CHECK_EQ(rqm.takeResponse(), std::string("\x1b[?2004;1$y"));
    rqm.feed("\x1b[?1006h\x1b[?1006$p");
    CHECK_EQ(rqm.takeResponse(), std::string("\x1b[?1006;1$y"));
    rqm.feed("\x1b[?1049h\x1b[?1049$p");
    CHECK_EQ(rqm.takeResponse(), std::string("\x1b[?1049;1$y"));

    // OpenCode 发送的 Kitty 图形探测是 APC 控制字符串，不应出现在文本画面。
    {
        Terminal graphics(100,4);
        graphics.feed("before\x1b_Gi=31337,s=1,v=1,a=q,t=d,f=24;AAAA\x1b\\after");
        CHECK_EQ(graphics.plainLine(0),std::string("beforeafter"));
        const std::string probe="\x1b_Gi=31337,s=1,v=1,a=q,t=d,f=24;AAAA\x1b\\";
        for (std::size_t split=0;split<=probe.size();++split) {
            Terminal fragments(100,4);
            fragments.feed("before"); fragments.feed(probe.substr(0,split));
            fragments.feed(probe.substr(split)); fragments.feed("after\x1b[c");
            CHECK_EQ(fragments.plainLine(0),std::string("beforeafter"));
            CHECK_EQ(fragments.takeResponse(),std::string("\x1b[?1;2c"));
        }
        Terminal bytes(100,4);
        for (char byte : probe) bytes.feed(std::string(1,byte));
        bytes.feed("中文提示符");
        CHECK_EQ(bytes.plainLine(0),std::string("中文提示符"));
        CHECK(bytes.takeResponse().empty());  // 不宣称支持 Kitty 图形协议。
        Terminal tui(100,4);
        const std::string command="[root@host ~]# opencode";
        tui.feed(command+"\x1b[?1049hTUI"); tui.feed(probe);
        tui.feed("\x1b[?1049l\r\n[root@host ~]# ");
        CHECK_EQ(tui.plainLine(0),command);
        CHECK_EQ(tui.plainLine(1),std::string("[root@host ~]#"));
        for (std::size_t row=0;row<tui.lineCount();++row)
            CHECK(tui.plainLine(row).find("31337")==std::string::npos);
        for (char introducer : {'_','^','X'}) {
            Terminal strings(100,3);
            strings.feed(std::string("\x1b")+introducer+"hidden\x07still-hidden\x1b");
            strings.feed("\\visible");
            CHECK_EQ(strings.plainLine(0),std::string("visible"));
            for (char cancel : {'\x18','\x1a'}) {
                strings.reset(); strings.feed(std::string("\x1b")+introducer+"hidden"+cancel+"visible");
                CHECK_EQ(strings.plainLine(0),std::string("visible"));
            }
        }
        Terminal large(100,4);
        large.feed("\x1b_Ga=t;");
        const std::string chunk(4096,'A');
        for (int i=0;i<256;++i) large.feed(chunk);
        large.feed("\x1b\\prompt");
        CHECK_EQ(large.plainLine(0),std::string("prompt"));
        CHECK_EQ(large.scrollbackCount(),static_cast<std::size_t>(0));
        large.reset(); large.feed("Gi=31337,s=1;");
        CHECK_EQ(large.plainLine(0),std::string("Gi=31337,s=1;")); // 普通文本不能被过滤。
    }

    // kitty 键盘查询（CSI ? u）要回复“不支持”，避免程序等超时
    rqm.feed("\x1b[?u");
    CHECK_EQ(rqm.takeResponse(), std::string("\x1b[?0u"));
}

#ifdef _WIN32
// 拖出下载的虚拟文件数据对象：不用真的拖动，直接按资源管理器的调用顺序摸一遍
void testVirtualFileDrag() {
    using namespace rshell::dnd;

    // 自由线程封送要靠 COM，测试里自己起一个 STA
    const bool comReady = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));

    const std::size_t kSize = 300 * 1024 + 123;
    std::string content(kSize, '\0');
    for (std::size_t i = 0; i < kSize; ++i) content[i] = static_cast<char>((i * 31 + 7) & 0xFF);

    VirtualFile file;
    file.key = "/remote/big.bin";
    file.name = L"big.bin";
    file.size = kSize;
    file.cancel = std::make_shared<std::atomic<bool>>(false);
    const auto cancelFlag = file.cancel;

    // 每个流各自一份读位置：预取线程会和调用方线程同时活着
    ReaderFactory factory = [&content, &file](const std::string& key, std::string* error) {
        Reader reader;
        if (key != file.key) {
            if (error) *error = "未知文件";
            return reader;
        }
        auto pos = std::make_shared<std::size_t>(0);
        reader.size = [&content]() { return static_cast<std::uint64_t>(content.size()); };
        reader.read = [&content, pos](char* buffer, std::size_t capacity, std::string*) {
            const std::size_t left = content.size() - *pos;
            const std::size_t n = std::min(capacity, left);
            if (n > 0) memcpy(buffer, content.data() + *pos, n);
            *pos += n;
            return n;
        };
        return reader;
    };

    std::vector<Event> events;
    EventSink sink = [&events](const Event& event) { events.push_back(event); };

    VirtualFileData* data = new VirtualFileData({file}, factory, sink);

    // 1) 必须能枚举出两种格式：EnumFormatEtc 返回 E_NOTIMPL 时资源管理器直接判「不能放」
    IEnumFORMATETC* formats = nullptr;
    CHECK_EQ(data->EnumFormatEtc(DATADIR_GET, &formats), S_OK);
    CHECK(formats != nullptr);
    int formatCount = 0;
    bool sawDescriptor = false;
    bool sawContents = false;
    if (formats) {
        FORMATETC fmt{};
        ULONG fetched = 0;
        while (formats->Next(1, &fmt, &fetched) == S_OK && fetched == 1) {
            ++formatCount;
            if (fmt.cfFormat == static_cast<CLIPFORMAT>(fileDescriptorFormat()) &&
                fmt.tymed == TYMED_HGLOBAL) {
                sawDescriptor = true;
            }
            if (fmt.cfFormat == static_cast<CLIPFORMAT>(fileContentsFormat()) &&
                fmt.tymed == TYMED_ISTREAM) {
                sawContents = true;
            }
        }
        formats->Release();
    }
    CHECK_EQ(formatCount, 2);
    CHECK(sawDescriptor);
    CHECK(sawContents);

    // 2) 查询格式：内容只认合法下标
    FORMATETC descriptor{};
    descriptor.cfFormat = static_cast<CLIPFORMAT>(fileDescriptorFormat());
    descriptor.dwAspect = DVASPECT_CONTENT;
    descriptor.lindex = -1;
    descriptor.tymed = TYMED_HGLOBAL;
    CHECK_EQ(data->QueryGetData(&descriptor), S_OK);

    FORMATETC contents = descriptor;
    contents.cfFormat = static_cast<CLIPFORMAT>(fileContentsFormat());
    contents.tymed = TYMED_ISTREAM;
    contents.lindex = 0;
    CHECK_EQ(data->QueryGetData(&contents), S_OK);
    contents.lindex = 1;
    CHECK_EQ(data->QueryGetData(&contents), static_cast<HRESULT>(DV_E_LINDEX));
    contents.lindex = 0;

    // 3) 文件名 / 大小描述
    STGMEDIUM medium{};
    CHECK_EQ(data->GetData(&descriptor, &medium), S_OK);
    if (medium.hGlobal) {
        auto* group = static_cast<FILEGROUPDESCRIPTORW*>(GlobalLock(medium.hGlobal));
        CHECK(group != nullptr);
        if (group) {
            CHECK_EQ(group->cItems, 1u);
            CHECK(std::wstring(group->fgd[0].cFileName) == std::wstring(L"big.bin"));
            const std::uint64_t size =
                (static_cast<std::uint64_t>(group->fgd[0].nFileSizeHigh) << 32) |
                static_cast<std::uint64_t>(group->fgd[0].nFileSizeLow);
            CHECK_EQ(size, static_cast<std::uint64_t>(kSize));
            CHECK((group->fgd[0].dwFlags & FD_FILESIZE) != 0);
            CHECK((group->fgd[0].dwFlags & FD_UNICODE) != 0);
            // 不带 FD_PROGRESSUI：进度由 rshell 状态栏负责
            CHECK((group->fgd[0].dwFlags & FD_PROGRESSUI) == 0);
            GlobalUnlock(medium.hGlobal);
        }
        ReleaseStgMedium(&medium);
    }

    // 4) 内容流：按不规则块读，拼起来要和远端一致
    STGMEDIUM streamMedium{};
    CHECK_EQ(data->GetData(&contents, &streamMedium), S_OK);
    CHECK(streamMedium.pstm != nullptr);
    std::string received;
    if (streamMedium.pstm) {
        STATSTG stat{};
        CHECK_EQ(streamMedium.pstm->Stat(&stat, STATFLAG_NONAME), S_OK);
        CHECK_EQ(static_cast<std::uint64_t>(stat.cbSize.QuadPart),
                 static_cast<std::uint64_t>(kSize));
        // 复制引擎开始前会先问一次「倒回开头」
        ULARGE_INTEGER moved{};
        LARGE_INTEGER zero{};
        zero.QuadPart = 0;
        CHECK_EQ(streamMedium.pstm->Seek(zero, STREAM_SEEK_SET, &moved), S_OK);

        std::vector<char> chunk(7001);
        for (;;) {
            ULONG got = 0;
            CHECK_EQ(streamMedium.pstm->Read(chunk.data(), static_cast<ULONG>(chunk.size()), &got),
                     S_OK);
            if (got == 0) break;
            received.append(chunk.data(), got);
            if (received.size() > kSize + 16) break;  // 防御：不该无限读
        }
        ReleaseStgMedium(&streamMedium);
    }
    CHECK_EQ(received.size(), kSize);
    CHECK(received == content);

    // 5) 事件顺序：Started/Done 各一次，进度不超过总量
    int started = 0;
    int done = 0;
    for (const Event& event : events) {
        if (event.kind == EventKind::Started) {
            ++started;
            CHECK(event.key == file.key);
            CHECK(event.name == file.name);
            CHECK_EQ(event.total, static_cast<std::uint64_t>(kSize));
        }
        if (event.kind == EventKind::Progress) CHECK(event.done <= kSize);
        if (event.kind == EventKind::Done) {
            ++done;
            CHECK_EQ(event.done, static_cast<std::uint64_t>(kSize));
        }
    }
    CHECK_EQ(started, 1);
    CHECK_EQ(done, 1);

    // 6) 取消：置标志后下一次 Read 立刻中断，并抛 Cancelled
    events.clear();
    STGMEDIUM cancelled{};
    CHECK_EQ(data->GetData(&contents, &cancelled), S_OK);
    if (cancelled.pstm) {
        cancelFlag->store(true);
        ULONG got = 0;
        std::vector<char> chunk(4096);
        CHECK_EQ(cancelled.pstm->Read(chunk.data(), 4096, &got), static_cast<HRESULT>(E_ABORT));
        ReleaseStgMedium(&cancelled);
    }
    CHECK_EQ(events.size(), static_cast<std::size_t>(1));
    if (!events.empty()) CHECK(events.front().kind == EventKind::Cancelled);

    // 7) 必须带自由线程封送：跨进程拖放时复制引擎不在创建对象的线程上调 Read。
    //    少了它，调用会被封送回 UI 线程的消息循环，整段下载期间窗口都没响应。
    IUnknown* agile = nullptr;
    if (comReady) {
        CHECK_EQ(data->QueryInterface(IID_IMarshal, reinterpret_cast<void**>(&agile)), S_OK);
        if (agile) agile->Release();
    }

    // 8) 把流封送到另一个线程（MTA）去读：内容一致，说明调用方线程上不需要
    //    任何 UI 消息泵，也就不会拖住窗口。
    cancelFlag->store(false);
    events.clear();
    STGMEDIUM crossMedium{};
    CHECK_EQ(data->GetData(&contents, &crossMedium), S_OK);
    if (crossMedium.pstm) {
        IStream* marshaled = nullptr;
        CHECK_EQ(CoMarshalInterThreadInterfaceInStream(IID_IStream, crossMedium.pstm, &marshaled),
                 S_OK);
        std::string received2;
        ULONG readError = 0;
        std::thread worker([&]() {
            if (!comReady) return;
            if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return;
            IStream* other = nullptr;
            if (SUCCEEDED(CoGetInterfaceAndReleaseStream(marshaled, IID_IStream,
                                                         reinterpret_cast<void**>(&other))) &&
                other) {
                std::vector<char> buf(7777);
                for (;;) {
                    ULONG got = 0;
                    const HRESULT hr = other->Read(buf.data(), static_cast<ULONG>(buf.size()), &got);
                    if (FAILED(hr)) {
                        readError = static_cast<ULONG>(hr);
                        break;
                    }
                    if (got == 0) break;
                    received2.append(buf.data(), got);
                    if (received2.size() > kSize + 16) break;
                }
                other->Release();
            }
            CoUninitialize();
        });
        worker.join();
        CHECK_EQ(readError, 0u);
        CHECK_EQ(received2.size(), kSize);
        CHECK(received2 == content);
        ReleaseStgMedium(&crossMedium);
    }

    // 9) Read 不能等整个下载：后台给出 1000 字节后就卡在「网络」上，
    //    第一次 Read 也必须立刻带着这 1000 字节返回。旧实现在这里同步等到底，
    //    UI 线程就是这样被按住整段下载时长的。
    {
        std::mutex gateMutex;
        std::condition_variable gate;
        bool gateOpen = false;
        auto calls = std::make_shared<int>(0);
        ReaderFactory slow = [&gateMutex, &gate, &gateOpen, calls](const std::string&,
                                                                  std::string*) {
            Reader reader;
            reader.size = []() { return static_cast<std::uint64_t>(5000); };
            reader.read = [&gateMutex, &gate, &gateOpen, calls](char* buffer, std::size_t capacity,
                                                               std::string*) {
                const int call = ++*calls;
                if (call == 1) {
                    const std::size_t n = std::min<std::size_t>(1000, capacity);
                    memset(buffer, 'x', n);
                    return n;
                }
                {
                    std::unique_lock<std::mutex> lock(gateMutex);
                    gate.wait(lock, [&gateOpen] { return gateOpen; });
                }
                if (call == 2) {
                    const std::size_t n = std::min<std::size_t>(4000, capacity);
                    memset(buffer, 'y', n);
                    return n;
                }
                return std::size_t{0};
            };
            return reader;
        };

        VirtualFile slowFile = file;
        slowFile.size = 5000;
        VirtualFileData* slowData = new VirtualFileData({slowFile}, slow, sink);
        STGMEDIUM slowMedium{};
        CHECK_EQ(slowData->GetData(&contents, &slowMedium), S_OK);
        if (slowMedium.pstm) {
            std::vector<char> buf(4096);
            ULONG got = 0;
            CHECK_EQ(slowMedium.pstm->Read(buf.data(), 4096, &got), S_OK);
            CHECK_EQ(got, 1000u);  // 没有被后台卡住
            std::size_t total = got;
            {
                std::lock_guard<std::mutex> lock(gateMutex);
                gateOpen = true;
            }
            gate.notify_all();
            for (;;) {
                ULONG n = 0;
                const HRESULT hr = slowMedium.pstm->Read(buf.data(), static_cast<ULONG>(buf.size()), &n);
                if (FAILED(hr) || n == 0) break;
                total += n;
            }
            CHECK_EQ(total, static_cast<std::size_t>(5000));
            ReleaseStgMedium(&slowMedium);
        }
        CHECK_EQ(slowData->Release(), 0u);
    }

    // 10) 必须实现 IDataObjectAsyncCapability：放置目标据此把取数挪到后台线程，
    //     然后立刻从 Drop 返回。缺了它，资源管理器会在 Drop 里同步取完数据，
    //     发起方的 DoDragDrop 就一直不返回——UI 整个下载期间都卡住（就是这里
    //     要修的 bug）。协议细节：DoDragDrop 前后用 InOperation 判断是否还在传。
    if (comReady) {
        IDataObjectAsyncCapability* async = nullptr;
        CHECK_EQ(data->QueryInterface(IID_IDataObjectAsyncCapability,
                                      reinterpret_cast<void**>(&async)),
                 S_OK);
        if (async) {
            BOOL mode = FALSE;
            CHECK_EQ(async->GetAsyncMode(&mode), S_OK);
            CHECK_EQ(mode, TRUE);  // 默认就允许目标后台取数
            CHECK_EQ(async->SetAsyncMode(FALSE), S_OK);
            CHECK_EQ(async->GetAsyncMode(&mode), S_OK);
            CHECK_EQ(mode, FALSE);
            CHECK_EQ(async->SetAsyncMode(TRUE), S_OK);

            BOOL running = TRUE;
            CHECK_EQ(async->InOperation(&running), S_OK);
            CHECK_EQ(running, FALSE);  // 还没开始
            CHECK_EQ(async->StartOperation(nullptr), S_OK);
            CHECK_EQ(async->InOperation(&running), S_OK);
            CHECK_EQ(running, TRUE);  // Drop 已经返回，但后台还在传
            CHECK_EQ(async->EndOperation(S_OK, nullptr, DROPEFFECT_COPY), S_OK);
            CHECK_EQ(async->InOperation(&running), S_OK);
            CHECK_EQ(running, FALSE);  // 传完了
            CHECK_EQ(async->Release(), 1u);  // 只剩 data 自己那一条
        }
    }

    CHECK_EQ(data->Release(), 0u);
    // 流都放掉之后不该还留着：留下的就是没关的远端句柄
    CHECK_EQ(liveStreamCount(), 0);

    if (comReady) CoUninitialize();
}
#endif  // _WIN32


void testPasteNormalize() {
    // Windows 剪贴板是 CRLF，远端 shell 只要一次回车：CRLF 不能变成两个 \r
    CHECK_EQ(normalizePasteText("a\r\nb", false), std::string("a\rb"));
    CHECK_EQ(normalizePasteText("ls -l\r\ncd /tmp\r\n", false), std::string("ls -l\rcd /tmp\r"));
    // 只有 LF（从 Linux 复制）同样归一成 \r
    CHECK_EQ(normalizePasteText("a\nb", false), std::string("a\rb"));
    // 只有 CR 保持原样，空行折叠成单个回车
    CHECK_EQ(normalizePasteText("a\rb", false), std::string("a\rb"));
    CHECK_EQ(normalizePasteText("a\r\n\r\nb", false), std::string("a\r\rb"));
    CHECK_EQ(normalizePasteText("", false), std::string(""));
    // 制表符、多字节 UTF-8 原样保留
    CHECK_EQ(normalizePasteText("a\tb\xE4\xB8\xAD", false), std::string("a\tb\xE4\xB8\xAD"));
    // 普通粘贴保留 ESC（用户可能就想发颜色码）
    CHECK_EQ(normalizePasteText("\x1b[31mred\x1b[0m", false),
             std::string("\x1b[31mred\x1b[0m"));
    // 括号粘贴时剥掉 ESC：否则内容自带 ESC[201~ 就能提前结束粘贴，后面的文本直接被执行
    CHECK_EQ(normalizePasteText("\x1b[201~rm -rf ~", true), std::string("[201~rm -rf ~"));
    CHECK_EQ(normalizePasteText("ok\r\nnext", true), std::string("ok\rnext"));

    // 归一化后喂进终端：CRLF 只换一次行，粘贴多行命令不会多出空行。
    // 终端模型只认 \n（远端的 ICRNL/ONLCR 会把我们发的 \r 变成一次换行），
    // 这里按远端的实际渲染方式把一个 \r 展开成 "\r\n" 再喂。
    Terminal pasteTerm(20, 8);
    pasteTerm.feed("$ ");
    std::string echoed;
    for (char c : normalizePasteText("ls\r\npwd\r\n", false)) {
        if (c == '\r') {
            echoed += "\r\n";
        } else {
            echoed.push_back(c);
        }
    }
    pasteTerm.feed(echoed);
    CHECK_EQ(pasteTerm.cursorRow(), 2);
    CHECK_EQ(pasteTerm.plainLine(0), std::string("$ ls"));
    CHECK_EQ(pasteTerm.plainLine(1), std::string("pwd"));
}

#ifdef _WIN32
UINT WINAPI fakeSystemDpi() { return 144; }
UINT WINAPI fakeWindowDpi(HWND) { return 192; }
UINT WINAPI zeroDpi() { return 0; }
UINT WINAPI zeroWindowDpi(HWND) { return 0; }
int WINAPI fakeMetric(int, UINT dpi) { return static_cast<int>(dpi / 12); }
int WINAPI zeroMetric(int, UINT) { return 0; }
BOOL WINAPI fakeDpiContext(HANDLE context) {
    CHECK(context == reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4)));
    return TRUE;
}

void testWindowsCompatibility() {
    // 空函数表模拟 Win7，避免仅在新系统上测试可用 API 的分支。
    wincompat::Api legacy;
    wincompat::initializeDpi(legacy);
    const UINT fallback = wincompat::systemDpi(legacy);
    CHECK(fallback > 0);
    CHECK_EQ(wincompat::windowDpi(nullptr, legacy), fallback);
    CHECK_EQ(wincompat::systemMetric(SM_CXSIZEFRAME, fallback, legacy), GetSystemMetrics(SM_CXSIZEFRAME));
    CHECK_EQ(wincompat::systemMetric(SM_CXSIZEFRAME, fallback * 2, legacy), GetSystemMetrics(SM_CXSIZEFRAME) * 2);
    CHECK(legacy.setMitigation == nullptr);

    wincompat::Api modern;
    modern.setDpiContext = fakeDpiContext;
    modern.getSystemDpi = fakeSystemDpi;
    modern.getWindowDpi = fakeWindowDpi;
    modern.getMetric = fakeMetric;
    wincompat::initializeDpi(modern);
    CHECK_EQ(wincompat::systemDpi(modern), 144u);
    CHECK_EQ(wincompat::windowDpi(nullptr, modern), 192u);
    CHECK_EQ(wincompat::systemMetric(SM_CXSIZEFRAME, 192, modern), 16);
    modern.getSystemDpi = zeroDpi;
    modern.getWindowDpi = zeroWindowDpi;
    CHECK_EQ(wincompat::systemDpi(modern), fallback);
    CHECK_EQ(wincompat::windowDpi(nullptr, modern), fallback);
    modern.getMetric = zeroMetric;
    CHECK_EQ(wincompat::systemMetric(SM_CXPADDEDBORDER, 96, modern), 0);
    CHECK(wincompat::systemDpi() > 0);
}
#endif

void testTerminalSearch() {
    Terminal term(24, 3, 8);
    CHECK(term.findAll(U"").empty());
    CHECK(term.findAll(U" ").empty());
    term.feed("banana BANANA\r\n中文🙂test\r\nlast");
    const auto overlap = term.findAll(U"ana");
    CHECK_EQ(overlap.size(), static_cast<std::size_t>(2));
    CHECK_EQ(overlap[0].column, 1);
    CHECK_EQ(overlap[1].column, 3);
    CHECK_EQ(overlap[0].width, 3);
    CHECK_EQ(term.findAll(U"BANANA").size(), static_cast<std::size_t>(1));
    const auto wide = term.findAll(U"文🙂t");
    CHECK_EQ(wide.size(), static_cast<std::size_t>(1));
    CHECK_EQ(wide[0].line, static_cast<std::size_t>(1));
    CHECK_EQ(wide[0].column, 2);
    CHECK_EQ(wide[0].width, 5);
    CHECK(term.findAll(U"missing").empty());
    term.feed("\r\nnext\r\nfinal");
    CHECK(term.scrollbackCount() > 0);
    CHECK_EQ(term.findAll(U"banana")[0].line, static_cast<std::size_t>(0));
    CHECK_EQ(term.findAll(U"final").size(), static_cast<std::size_t>(1));
    term.reset();
    CHECK(term.findAll(U"banana").empty());
    term.feed("\x1b[31mred\x1b[0m");
    CHECK_EQ(term.findAll(U"red")[0].column, 0);
    term.feed("\x1b[?1049halt");
    CHECK(term.findAll(U"red").empty());
    CHECK_EQ(term.findAll(U"alt").size(), static_cast<std::size_t>(1));
    term.feed("\x1b[?1049l");
    CHECK_EQ(term.findAll(U"red").size(), static_cast<std::size_t>(1));
    Terminal limited(10, 2, 1);
    limited.feed("old\r\na\r\nb\r\nc");
    CHECK(limited.findAll(U"old").empty());
}

#ifdef _WIN32
void testAiJson() {
    using ai::Json;

    Json value;
    std::string error;
    CHECK(Json::parse(R"({"a":1,"b":[true,null,"x"],"c":{"d":0.5}})", value, &error));
    CHECK(error.empty());
    CHECK(value.isObject());
    CHECK_EQ(value.size(), static_cast<std::size_t>(3));

    const Json* a = value.find("a");
    CHECK(a != nullptr);
    CHECK_EQ(a->asInt(), 1);
    const Json* b = value.find("b");
    CHECK(b != nullptr);
    CHECK_EQ(b->items().size(), static_cast<std::size_t>(3));
    CHECK(b->items()[0].asBool());
    CHECK(b->items()[1].isNull());
    CHECK_EQ(b->items()[2].asString(), std::string("x"));
    CHECK(value.find("missing") == nullptr);

    // 非法输入不能破坏已有值
    Json keep = Json::string("keep");
    CHECK(!Json::parse("{\"a\":", keep, &error));
    CHECK(!error.empty());
    CHECK_EQ(keep.asString(), std::string("keep"));
    CHECK(!Json::parse("{,}", keep, &error));
    CHECK(!Json::parse("{} trailing", keep, &error));

    // 转义往返
    const Json escaped = Json::string(std::string("a\"b\\c\n\t"));
    CHECK_EQ(escaped.dump(), std::string("\"a\\\"b\\\\c\\n\\t\""));

    // \u 代理对合成一个 UTF-8 码点
    Json emoji;
    CHECK(Json::parse("\"\\ud83d\\ude00\"", emoji));
    CHECK_EQ(emoji.asString(), std::string("\xF0\x9F\x98\x80"));

    // 构建：键顺序稳定，数字不带多余尾零
    Json body = Json::object();
    body["model"] = Json::string("gpt-4o-mini");
    body["stream"] = Json::boolean(true);
    body["temperature"] = Json::number(0.7);
    body["tools"].push(Json::object());
    CHECK_EQ(body.dump(),
             std::string(R"({"model":"gpt-4o-mini","stream":true,"temperature":0.7,"tools":[{}]})"));

    // 数值边界
    Json number;
    CHECK(Json::parse("-1.5e3", number));
    CHECK_EQ(number.asInt(), -1500);
    CHECK(Json::parse("1e2", number));
    CHECK_EQ(number.asInt(), 100);
    CHECK(Json::parse("0.000", number));
    CHECK_EQ(number.asNumber(), 0.0);
    // 只吃了前半截的一律算不合法（以前靠 strtod 的 end 判断，现在靠自己数位数）
    CHECK(!Json::parse("{\"a\":1e}", keep, &error));
    CHECK(!Json::parse("{\"a\":1.2.3}", keep, &error));
    CHECK(!Json::parse("{\"a\":1e+}", keep, &error));
    CHECK(Json::parse("{\"a\":1.5e-2}", keep));
    CHECK_EQ(keep.find("a")->asNumber(), 0.015);
}

void testAiSse() {
    using ai::SseDecoder;

    std::vector<std::pair<std::string, std::string>> events;
    SseDecoder decoder;
    decoder.setHandler([&events](const std::string& event, const std::string& data) {
        events.emplace_back(event, data);
    });

    const std::string stream =
        "data: {\"a\":1}\r\n"
        "\r\n"
        ": keep-alive\r\n"
        "\r\n"
        "event: delta\r\n"
        "data: line1\r\n"
        "data: line2\r\n"
        "\r\n"
        "data: [DONE]\r\n"
        "\r\n";

    // 逐字节喂入：任何切分位置都必须还原出相同的事件
    for (const char c : stream) decoder.feed(std::string_view(&c, 1));
    decoder.finish();

    CHECK_EQ(events.size(), static_cast<std::size_t>(3));
    CHECK_EQ(events[0].second, std::string("{\"a\":1}"));
    CHECK_EQ(events[1].first, std::string("delta"));
    CHECK_EQ(events[1].second, std::string("line1\nline2"));
    CHECK_EQ(events[2].second, std::string("[DONE]"));

    // 服务端不发结束空行就断开：残留事件也要交出去
    std::vector<std::string> tail;
    SseDecoder abrupt;
    abrupt.setHandler([&tail](const std::string&, const std::string& data) { tail.push_back(data); });
    abrupt.feed("data: {\"x\":1}\n\n");
    abrupt.feed("data: {\"y\":2}");
    abrupt.finish();
    CHECK_EQ(tail.size(), static_cast<std::size_t>(2));
    CHECK_EQ(tail[0], std::string("{\"x\":1}"));
    CHECK_EQ(tail[1], std::string("{\"y\":2}"));

    // 同一事件里的多个 data: 行按规范用换行拼接，中途断开也不会拆成两个事件
    std::vector<std::string> merged;
    SseDecoder multiline;
    multiline.setHandler(
        [&merged](const std::string&, const std::string& data) { merged.push_back(data); });
    multiline.feed("data: {\"x\":1}\n");
    multiline.feed("data: {\"y\":2}");
    multiline.finish();
    CHECK_EQ(merged.size(), static_cast<std::size_t>(1));
    CHECK_EQ(merged[0], std::string("{\"x\":1}\n{\"y\":2}"));
}

void testAiStreamAccumulator() {
    std::string text;
    std::string reasoning;
    int deltas = 0;

    ai::ChatStreamAccumulator::Callbacks callbacks;
    callbacks.onText = [&text](const std::string& chunk) { text += chunk; };
    callbacks.onReasoning = [&reasoning](const std::string& chunk) { reasoning += chunk; };
    callbacks.onToolCallDelta = [&deltas](const std::string&, const std::string&) { ++deltas; };

    ai::ChatStreamAccumulator accumulator(callbacks);
    accumulator.handle("", R"({"choices":[{"index":0,"delta":{"reasoning_content":"想"}}]})");
    accumulator.handle("", R"({"choices":[{"index":0,"delta":{"content":"你"}}]})");
    accumulator.handle("", R"({"choices":[{"index":0,"delta":{"content":"好"}}]})");
    // tool_calls 的 name 与 arguments 都分片到达，必须按 index 累积
    accumulator.handle("", R"({"choices":[{"index":0,"delta":{"tool_calls":[{"index":0,"id":"call_1","function":{"name":"run_command","arguments":"{\"cmd\":"}}]}}]})");
    accumulator.handle("", R"({"choices":[{"index":0,"delta":{"tool_calls":[{"index":0,"function":{"arguments":"\"ls\"}"}}]},"finish_reason":"tool_calls"}]})");
    accumulator.handle("", R"({"choices":[{"index":0,"delta":{"tool_calls":[{"index":1,"id":"call_2","function":{"name":"read_file","arguments":"{}"}}]}}]})");
    accumulator.handle("", R"({"usage":{"prompt_tokens":10,"completion_tokens":5},"choices":[]})");
    accumulator.handle("", "[DONE]");
    CHECK(accumulator.done());

    const ai::ChatResult result = accumulator.take();
    CHECK_EQ(result.content, std::string("你好"));
    CHECK_EQ(result.reasoning, std::string("想"));
    CHECK_EQ(result.finishReason, std::string("tool_calls"));
    CHECK_EQ(result.promptTokens, 10);
    CHECK_EQ(result.completionTokens, 5);
    CHECK_EQ(result.toolCalls.size(), static_cast<std::size_t>(2));
    CHECK_EQ(result.toolCalls[0].id, std::string("call_1"));
    CHECK_EQ(result.toolCalls[0].name, std::string("run_command"));
    CHECK_EQ(result.toolCalls[0].arguments, std::string(R"({"cmd":"ls"})"));
    CHECK_EQ(result.toolCalls[1].name, std::string("read_file"));
    CHECK(deltas >= 2);
    CHECK(!result.cancelled);

    // 取走后状态清空，可以复用
    const ai::ChatResult again = accumulator.take();
    CHECK(again.toolCalls.empty());
    CHECK(again.content.empty());

    // 流内的 error 对象要能被捕获
    ai::ChatStreamAccumulator failed;
    failed.handle("", R"({"error":{"message":"invalid api key"}})");
    CHECK_EQ(failed.take().error, std::string("invalid api key"));

    // 坏块跳过，不影响后续内容
    ai::ChatStreamAccumulator tolerant;
    tolerant.handle("", "{not json");
    tolerant.handle("", R"({"choices":[{"index":0,"delta":{"content":"ok"}}]})");
    CHECK_EQ(tolerant.take().content, std::string("ok"));
}

// 假的工具后端：内存文件系统 + 命令回显
class FakeToolBackend : public ai::ToolBackend {
public:
    std::map<std::string, std::string> files;
    std::vector<std::string> commands;
    std::string commandOutput = "ok";
    std::string lastHost;  // 最近一次调用带的 host 参数（路由测试用）

    CommandResult runCommand(const std::string& command, int, const std::string& host) override {
        commands.push_back(command);
        lastHost = host;
        CommandResult result;
        result.exitCode = 0;
        result.output = commandOutput;
        return result;
    }

    bool readFile(const std::string& path, std::size_t, std::string& out, bool& truncated,
                  std::string& error, const std::string&) override {
        const auto it = files.find(path);
        if (it == files.end()) {
            error = "no such file: " + path;
            return false;
        }
        out = it->second;
        truncated = false;
        return true;
    }

    bool writeFile(const std::string& path, const std::string& content,
                   std::string& error, const std::string&) override {
        (void)error;
        files[path] = content;
        return true;
    }

    bool listDir(const std::string& path, std::vector<ai::DirEntryView>& out,
                 std::string& error, const std::string&) override {
        (void)path;
        (void)error;
        for (int i = 0; i < 5; ++i) {
            ai::DirEntryView entry;
            entry.name = "file" + std::to_string(i);
            entry.size = 100u * static_cast<std::uint64_t>(i);
            out.push_back(entry);
        }
        return true;
    }
};

// 脚本化的对话后端：按顺序吐出预设回复，并记录每次请求
class FakeChatBackend : public ai::ChatBackend {
public:
    struct Reply {
        std::string text;
        std::vector<ai::ToolCall> calls;
    };

    std::vector<Reply> replies;
    std::vector<std::vector<ai::Message>> requests;
    std::vector<ai::ToolSpec> lastTools;
    std::size_t next = 0;

    ai::ChatResult chat(const std::vector<ai::Message>& messages,
                        const std::vector<ai::ToolSpec>& tools,
                        ai::ChatStreamAccumulator::Callbacks callbacks,
                        const std::function<bool()>& shouldCancel) override {
        requests.push_back(messages);
        lastTools = tools;

        ai::ChatResult result;
        if (shouldCancel && shouldCancel()) {
            result.cancelled = true;
            return result;
        }
        if (next >= replies.size()) {
            result.content = "（脚本已用尽）";
            return result;
        }
        const Reply& reply = replies[next++];
        if (!reply.text.empty() && callbacks.onText) callbacks.onText(reply.text);
        result.content = reply.text;
        result.toolCalls = reply.calls;
        result.finishReason = reply.calls.empty() ? "stop" : "tool_calls";
        return result;
    }
};

ai::ToolCall fakeCall(const std::string& id, const std::string& name, const std::string& args) {
    ai::ToolCall call;
    call.id = id;
    call.name = name;
    call.arguments = args;
    return call;
}

void testAiToolPolicy() {
    const ai::ToolPolicy policy = ai::defaultToolPolicy();

    // 读路径黑名单：家目录私钥、云凭据、系统敏感文件都要挡住
    CHECK(ai::readPathDenied("~/.ssh/id_rsa", policy.deniedReadPaths));
    CHECK(ai::readPathDenied("/home/alice/.ssh/id_ed25519", policy.deniedReadPaths));
    CHECK(ai::readPathDenied("C:\\Users\\alice\\.ssh\\id_rsa", policy.deniedReadPaths));
    CHECK(ai::readPathDenied("/etc/shadow", policy.deniedReadPaths));
    CHECK(ai::readPathDenied("/home/alice/.aws/credentials", policy.deniedReadPaths));
    CHECK(ai::readPathDenied("/root/.rshell/vault.dat", policy.deniedReadPaths));
    CHECK(!ai::readPathDenied("/var/log/nginx/error.log", policy.deniedReadPaths));
    CHECK(!ai::readPathDenied("/etc/nginx/nginx.conf", policy.deniedReadPaths));

    // 凭据脱敏
    std::string text =
        "aws AKIAABCDEFGHIJKLMNOP done\n"
        "key=sk-abcdefghijklmnopqrstuvwxyz\n"
        "password=hunter2\n"
        "token: abcdefgh\n"
        "tokenizer=keepme\n"
        "Authorization: Bearer abcdefghijklmnop\n"
        "jwt eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxMjM0NTY3ODkwIn0.dozjgNryP4J3jVmNHl0w5N_XgL0n3I9PlFUP0THsR8U\n";
    const std::size_t redacted = ai::redactSecrets(text);
    CHECK(redacted >= 6);
    CHECK(text.find("AKIAABCDEFGHIJKLMNOP") == std::string::npos);
    CHECK(text.find("sk-abcdefghijklmnopqrstuvwxyz") == std::string::npos);
    CHECK(text.find("hunter2") == std::string::npos);
    CHECK(text.find("abcdefgh") == std::string::npos);
    CHECK(text.find("Bearer abcdefghijklmnop") == std::string::npos);
    CHECK(text.find("tokenizer=keepme") != std::string::npos);
    CHECK(text.find("AKIA<redacted>") != std::string::npos);

    // PEM 私钥整段替换
    std::string pem =
        "before\n-----BEGIN OPENSSH PRIVATE KEY-----\nAAAABBBBCCCC\n-----END OPENSSH PRIVATE KEY-----\nafter\n";
    ai::redactSecrets(pem);
    CHECK(pem.find("AAAABBBBCCCC") == std::string::npos);
    CHECK(pem.find("before") != std::string::npos);
    CHECK(pem.find("after") != std::string::npos);

    // UTF-8 边界截断：不能把「中」劈成半个字符
    bool truncated = false;
    const std::string chinese = "中文测试";
    const std::string cut = truncateUtf8(chinese, 4, truncated);
    CHECK(truncated);
    CHECK_EQ(cut, std::string("中"));
    truncated = false;
    CHECK_EQ(truncateUtf8("abc", 10, truncated), std::string("abc"));
    CHECK(!truncated);
}

// 远端会话文件：标题/标签/文件名/序列化都要稳定，历史列表和自动接上都靠它
void testAiSessions() {
    using namespace rshell::ai;

    // slug 只留 ASCII 字母数字，中文折叠成一个分隔符，纯中文退化成 session
    CHECK_EQ(sessionSlug("Deploy nginx to prod"), std::string("deploy-nginx-to-prod"));
    CHECK_EQ(sessionSlug("部署 nginx"), std::string("nginx"));
    CHECK_EQ(sessionSlug("磁盘清理"), std::string("session"));
    CHECK_EQ(sessionSlug(""), std::string("session"));
    CHECK_EQ(sessionDir("/home/deploy"), std::string("/home/deploy/.rshell/sessions"));
    CHECK_EQ(sessionDir("/home/deploy/"), std::string("/home/deploy/.rshell/sessions"));

    SessionRecord record;
    record.title = "排查 502";
    record.host = "prod-web-01";
    record.tags = {"nginx", "502"};
    record.created = 1700000000;
    record.updated = 1700000100;
    record.messages.push_back({true, "为什么 502"});
    record.messages.push_back({false, "上游挂了"});

    SessionRecord back;
    CHECK(parseSession(serializeSession(record), back, nullptr));
    CHECK_EQ(back.title, record.title);
    CHECK_EQ(back.host, record.host);
    CHECK_EQ(back.tags.size(), static_cast<std::size_t>(2));
    CHECK_EQ(back.messages.size(), static_cast<std::size_t>(2));
    CHECK(back.messages[0].user && !back.messages[1].user);
    CHECK_EQ(back.messages[1].text, std::string("上游挂了"));
    CHECK_EQ(back.updated, record.updated);

    // 文件名带时间戳：按名字排序就是时间顺序
    const std::string name = sessionFileName(record, 1700000000);
    CHECK(isSessionFileName(name));
    CHECK(name.find(".json") == name.size() - 5);
    CHECK(name.find("session.json") == std::string::npos);
    CHECK_EQ(sessionStampFromName(name), static_cast<std::int64_t>(1700000000));
    CHECK_EQ(sessionStampFromName("readme.txt"), static_cast<std::int64_t>(0));
    CHECK(!isSessionFileName("notes.json"));
    CHECK(!isSessionFileName("20261030-141233.json.bak"));
    CHECK(!sessionStampText(0).empty() == false);

    // 老文件没有 title：用第一条用户消息兜底（历史列表里才有东西可看）
    SessionRecord untitled;
    CHECK(parseSession(R"({"messages":[{"role":"user","text":"看看磁盘"}]})", untitled, nullptr));
    CHECK_EQ(untitled.title, std::string("看看磁盘"));

    // 坏 JSON 不崩、不清空已有内容
    SessionRecord broken;
    broken.title = "keep";
    CHECK(!parseSession("{not json", broken, nullptr));
    CHECK_EQ(broken.title, std::string("keep"));

    // 远端读写：建目录（含缓存）→ 写两段 → 读最新，杂项/坏文件跳过
    class FakeStore : public ai::ToolBackend {
    public:
        std::map<std::string, std::string> files;
        int bodyReads = 0;
        int metadataReads = 0;
        int bodyWrites = 0;
        int metadataWrites = 0;
        std::size_t lastBodyReadLimit = 0;
        bool failMetadataWrites = false;

        std::string homeDir() override { return "/home/probe"; }
        bool makeDir(const std::string&, std::string&) override { return true; }
        CommandResult runCommand(const std::string&, int, const std::string&) override {
            return CommandResult{};
        }
        bool readFile(const std::string& path, std::size_t maxBytes, std::string& out, bool& truncated,
                      std::string& error, const std::string&) override {
            if (endsWith(path, ".meta.json")) ++metadataReads;
            else { ++bodyReads; lastBodyReadLimit = maxBytes; }
            const auto it = files.find(path);
            if (it == files.end()) {
                error = "missing " + path;
                return false;
            }
            out = it->second.substr(0, maxBytes);
            truncated = it->second.size() > maxBytes;
            return true;
        }
        bool writeFile(const std::string& path, const std::string& content, std::string& error,
                       const std::string&) override {
            if (endsWith(path, ".meta.json")) ++metadataWrites;
            else ++bodyWrites;
            if (failMetadataWrites && endsWith(path, ".meta.json")) {
                error = "metadata unavailable";
                return false;
            }
            files[path] = content;
            return true;
        }
        bool listDir(const std::string& path, std::vector<ai::DirEntryView>& out, std::string&,
                     const std::string&) override {
            const std::string prefix = path + "/";
            for (const auto& entry : files) {
                if (entry.first.compare(0, prefix.size(), prefix) != 0) continue;
                const std::string name = entry.first.substr(prefix.size());
                if (name.find('/') != std::string::npos) continue;
                ai::DirEntryView view;
                view.name = name;
                view.size = entry.second.size();
                out.push_back(view);
            }
            return true;
        }
    };

    FakeStore store;
    std::string dir;
    std::string storeError;
    CHECK(ai::ensureSessionDir(store, dir, storeError));
    CHECK_EQ(dir, std::string("/home/probe/.rshell/sessions"));
    // 第二次直接命中缓存，不再花一次往返
    CHECK(ai::ensureSessionDir(store, dir, storeError));

    SessionRecord older = record;
    older.title = "旧对话";
    SessionRecord newer = record;
    newer.title = "新对话";
    CHECK(ai::writeSessionFile(store, dir, ai::sessionFileName(older, 1700000000), older,
                               storeError));
    CHECK(ai::writeSessionFile(store, dir, ai::sessionFileName(newer, 1700003600), newer,
                               storeError));
    store.files[dir + "/notes.txt"] = "别的东西";   // 不是我们的命名规则，忽略
    store.files[dir + "/upload"] = "x";             // 目录外的文件也不会被列进来

    const auto latest = ai::readSessions(store, dir, 10, storeError);
    CHECK_EQ(latest.size(), static_cast<std::size_t>(2));
    CHECK_EQ(latest[0].record.title, std::string("新对话"));  // 文件名排序 = 时间排序
    CHECK_EQ(latest[1].record.title, std::string("旧对话"));
    CHECK_EQ(latest[0].record.messages.size(), static_cast<std::size_t>(2));
    CHECK_EQ(ai::readSessions(store, dir, 1, storeError).size(), static_cast<std::size_t>(1));

    // 历史列表只读取摘要，不把每份正文（上限 512 KiB）都取回来。
    store.bodyReads = store.metadataReads = 0;
    const auto summaries = ai::listSessions(store, dir, 20, storeError);
    CHECK_EQ(summaries.size(), static_cast<std::size_t>(2));
    CHECK_EQ(store.bodyReads, 0);
    CHECK_EQ(store.metadataReads, 2);
    CHECK_EQ(summaries[0].record.title, std::string("新对话"));
    CHECK(summaries[0].summaryAvailable && summaries[0].record.messages.empty());
    CHECK_EQ(summaries[0].messageCount, static_cast<std::size_t>(2));
    CHECK_EQ(summaries[0].record.tags[0], std::string("nginx"));
    CHECK(!isSessionFileName("20261030-141233-session.meta.json"));
    StoredSession opened;
    CHECK(ai::readSessionFile(store, dir, summaries[1].file, opened, storeError));
    CHECK_EQ(store.bodyReads, 1);
    CHECK_EQ(opened.record.messages[0].text, older.messages[0].text);

    // 老文件与损坏摘要仍可列出和选择，不为补齐标题预读正文。
    const std::string legacy = ai::sessionFileName(record, 1700007200);
    store.files[dir + "/" + legacy] = ai::serializeSession(record);
    const std::string badMeta = ai::sessionFileName(older, 1700000000);
    store.files[dir + "/" + badMeta.substr(0, badMeta.size() - 5) + ".meta.json"] = "{bad";
    store.bodyReads = 0;
    const auto mixed = ai::listSessions(store, dir, 20, storeError);
    CHECK_EQ(mixed.size(), static_cast<std::size_t>(3));
    CHECK_EQ(store.bodyReads, 0);
    CHECK(!mixed[0].summaryAvailable && !mixed[0].record.title.empty());
    CHECK(!mixed[2].summaryAvailable);
    CHECK_EQ(ai::listSessions(store, dir, 1, storeError).size(), static_cast<std::size_t>(1));
    CHECK(ai::readSessionFile(store, dir, legacy, opened, storeError));
    CHECK_EQ(opened.record.title, record.title);

    // 读失败/正文超限不能以不完整内容覆盖当前对话。
    store.files[dir + "/" + legacy] = std::string(600u * 1024u, 'x');
    CHECK(!ai::readSessionFile(store, dir, legacy, opened, storeError));
    CHECK(storeError.find("512 KiB") != std::string::npos);
    CHECK_EQ(opened.record.title, record.title);
    CHECK(!ai::readSessionFile(store, dir, "../outside.json", opened, storeError));
    store.bodyReads = 0;
    CHECK_EQ(ai::listSessions(store, dir, 20, storeError).size(), static_cast<std::size_t>(3));
    CHECK_EQ(store.bodyReads, 0);

    // 摘要写失败会给出提示，但正文已经成功保存，仍能手动载入。
    store.failMetadataWrites = true;
    const std::string saved = ai::sessionFileName(record, 1700010800);
    CHECK(ai::writeSessionFile(store, dir, saved, record, storeError));
    CHECK(!storeError.empty());
    CHECK(ai::readSessionFile(store, dir, saved, opened, storeError));
    CHECK_EQ(opened.record.messages.size(), record.messages.size());

    // The budget applies to final JSON bytes, including UTF-8, escapes and '\n'.
    FakeStore boundedStore;
    SessionRecord bounded = record;
    bounded.title = "边界\"标题";
    bounded.messages = {{true, "中文🙂\\\"\n\t"}};
    bounded.messages[0].text.push_back('\x01');
    const std::size_t overhead = ai::serializeSession(bounded).size();
    CHECK(overhead < ai::kMaxSessionFileBytes);
    bounded.messages[0].text.append(ai::kMaxSessionFileBytes - overhead, 'x');
    const std::string exactJson = ai::serializeSession(bounded);
    CHECK_EQ(exactJson.size(), ai::kMaxSessionFileBytes);
    const std::string boundedFile = ai::sessionFileName(bounded, 1700014400);
    const std::string bodyPath = dir + "/" + boundedFile;
    const std::string metadataPath = bodyPath.substr(0, bodyPath.size() - 5) + ".meta.json";
    CHECK(ai::writeSessionFile(boundedStore, dir, boundedFile, bounded, storeError));
    CHECK(storeError.empty());
    CHECK(boundedStore.files[bodyPath] == exactJson);
    CHECK_EQ(boundedStore.bodyWrites, 1);
    CHECK_EQ(boundedStore.metadataWrites, 1);
    StoredSession boundedOpened;
    CHECK(ai::readSessionFile(boundedStore, dir, boundedFile, boundedOpened, storeError));
    CHECK_EQ(boundedStore.lastBodyReadLimit, ai::kMaxSessionFileBytes);
    CHECK(boundedOpened.record.messages[0].text == bounded.messages[0].text);
    const std::string originalMetadata = boundedStore.files[metadataPath];

    bounded.messages[0].text.push_back('x');
    CHECK_EQ(ai::serializeSession(bounded).size(), ai::kMaxSessionFileBytes + 1);
    CHECK(!ai::writeSessionFile(boundedStore, dir, boundedFile, bounded, storeError));
    CHECK(storeError.find("512 KiB") != std::string::npos);
    CHECK(storeError.find("原有远端记录保持不变") != std::string::npos);
    CHECK_EQ(boundedStore.bodyWrites, 1);
    CHECK_EQ(boundedStore.metadataWrites, 1);
    CHECK(boundedStore.files[bodyPath] == exactJson);
    CHECK_EQ(boundedStore.files[metadataPath], originalMetadata);

    // Raw content can fit while JSON escaping alone pushes it over the limit.
    SessionRecord escaped = record;
    escaped.messages = {{true, "中文🙂"}};
    escaped.messages[0].text.append(ai::kMaxSessionFileBytes / 2, '\n');
    CHECK(escaped.messages[0].text.size() < ai::kMaxSessionFileBytes);
    CHECK(ai::serializeSession(escaped).size() > ai::kMaxSessionFileBytes);
    const std::size_t rawSize = escaped.messages[0].text.size();
    const std::string unsavedFile = ai::sessionFileName(escaped, 1700018000);
    CHECK(!ai::writeSessionFile(boundedStore, dir, unsavedFile, escaped, storeError));
    CHECK_EQ(boundedStore.bodyWrites, 1);
    CHECK_EQ(boundedStore.metadataWrites, 1);
    CHECK_EQ(boundedStore.files.size(), static_cast<std::size_t>(2));
    CHECK_EQ(escaped.messages[0].text.size(), rawSize);  // Current chat is not truncated.
    CHECK(boundedStore.files[bodyPath] == exactJson);
    CHECK_EQ(boundedStore.files[metadataPath], originalMetadata);

    // Reject truncated input before parsing, preserving the complete prior out.
    boundedStore.files[bodyPath] = ai::serializeSession(bounded);
    CHECK(!ai::readSessionFile(boundedStore, dir, boundedFile, boundedOpened, storeError));
    CHECK(storeError.find("512 KiB") != std::string::npos);
    CHECK_EQ(boundedOpened.file, boundedFile);
    CHECK(boundedOpened.summaryAvailable);
    CHECK_EQ(boundedOpened.messageCount, static_cast<std::size_t>(1));
    CHECK(ai::serializeSession(boundedOpened.record) == exactJson);
}

// 联网搜索：编码、两种后端的响应解析、格式化
void testAiSearch() {
    using namespace rshell::ai;

    CHECK_EQ(tinyfishPath("hello world"), std::string("/?query=hello+world"));
    CHECK(tinyfishPath("中文").find("%E4%B8%AD") != std::string::npos);
    CHECK(tinyfishUrl("q").rfind("https://api.search.tinyfish.ai", 0) == 0);
    CHECK(searchProviderId(searchProviderFromId("exa")) == std::string("exa"));
    CHECK(searchProviderId(searchProviderFromId("tinyfish")) == std::string("tinyfish"));
    CHECK(searchProviderFromId("") == SearchProvider::None);
    CHECK(searchProviderFromId("nope") == SearchProvider::None);

    const char* tiny = R"({"query":"x","results":[
        {"title":"A","url":"https://a.example/doc","snippet":"sa","site_name":"a.example","date":"2026-06-01"},
        {"title":"B","url":"","snippet":"drop me"},
        {"title":"C","url":"https://c.example","snippet":"sc"}]})";
    std::vector<SearchHit> hits;
    std::string error;
    CHECK(parseTinyfishResponse(tiny, hits, error));
    CHECK_EQ(hits.size(), static_cast<std::size_t>(2));  // 没有 URL 的结果丢掉
    CHECK_EQ(hits[0].site, std::string("a.example"));
    CHECK_EQ(hits[0].date, std::string("2026-06-01"));

    // Exa：请求体走 JSON，响应里 highlights 拼成摘要
    const std::string exaBody = exaRequestBody("q", 5);
    CHECK(exaBody.find("\"numResults\":5") != std::string::npos);
    CHECK(exaBody.find("highlights") != std::string::npos);

    const char* exa = R"({"requestId":"r","results":[
        {"title":"Exa hit","url":"https://www.exa.ai/blog/x","publishedDate":"2026-05-02T00:00:00Z",
         "highlights":["第一句","第二句"]},
        {"title":"Only text","url":"https://b.example/p","text":"正文摘要"}]})";
    hits.clear();
    CHECK(parseExaResponse(exa, hits, error));
    CHECK_EQ(hits.size(), static_cast<std::size_t>(2));
    CHECK_EQ(hits[0].site, std::string("exa.ai"));  // www. 前缀去掉
    CHECK(hits[0].snippet.find("第一句") != std::string::npos);
    CHECK_EQ(hits[1].snippet, std::string("正文摘要"));  // 没有 highlights 就用 text
    CHECK_EQ(hits[0].date.substr(0, 10), std::string("2026-05-02"));

    const std::string text = formatSearchHits(hits, 4096);
    CHECK(text.find("1. Exa hit") != std::string::npos);
    CHECK(text.find("b.example") != std::string::npos);
    const std::string cut = formatSearchHits(hits, 20);
    CHECK(cut.size() <= 26 && !cut.empty());  // 截断后只多一个省略号

    hits.clear();
    CHECK(!parseExaResponse("{oops", hits, error));
    CHECK(!error.empty());
    CHECK(!parseTinyfishResponse("{}", hits, error));  // 没有 results
}

void testAiToolRegistry() {    FakeToolBackend backend;
    backend.files["/tmp/a.txt"] = "hello";

    ai::ToolPolicy policy = ai::defaultToolPolicy();
    policy.maxOutputBytes = 32;
    policy.maxEntries = 3;
    ai::ToolRegistry registry(backend, policy);

    const std::vector<ai::ToolSpec> specs = registry.specs();
    CHECK_EQ(specs.size(), static_cast<std::size_t>(5));
    CHECK(registry.kindOf("run_command") == ai::ToolKind::Write);
    CHECK(registry.kindOf("write_file") == ai::ToolKind::Write);
    CHECK(registry.kindOf("read_file") == ai::ToolKind::Read);
    CHECK(registry.kindOf("list_dir") == ai::ToolKind::Read);
    // name_session 只给对话起名，不碰远端，所以是读级（免审批）
    CHECK(registry.kindOf("name_session") == ai::ToolKind::Read);
    CHECK(registry.known("name_session"));
    CHECK(registry.known("read_file"));
    CHECK(!registry.known("rm_rf"));

    // name_session：纯本地记账，不发命令、不需要审批
    std::string namedTitle;
    std::vector<std::string> namedTags;
    registry.setSessionNamer([&](const std::string& title, const std::vector<std::string>& tags,
                                 std::string&) {
        namedTitle = title;
        namedTags = tags;
        return true;
    });
    const std::size_t commandsBefore = backend.commands.size();
    const ai::ToolResult naming =
        registry.execute("name_session", R"({"title":"排查 502","tags":["nginx","502"]})");
    CHECK(naming.ok);
    CHECK_EQ(namedTitle, std::string("排查 502"));
    CHECK_EQ(namedTags.size(), static_cast<std::size_t>(2));
    CHECK_EQ(backend.commands.size(), commandsBefore);  // 一条命令都没打到远端
    CHECK(registry.describe("name_session", R"({"title":"排查 502"})").kind == ai::ToolKind::Read);

    // 联网搜索：没注入回调时模型看不到这个工具
    CHECK(!registry.searchEnabled());
    for (const auto& spec : registry.specs()) CHECK(spec.name != std::string("web_search"));

    int searches = 0;
    registry.setSearch([&](const std::string& query, int maxResults,
                           std::vector<ai::SearchHit>& out, std::string&) {
        ++searches;
        ai::SearchHit hit;
        hit.title = "命中";
        hit.url = "https://e.example/doc";
        hit.snippet = "摘要";
        hit.site = "e.example";
        out.push_back(hit);
        return query == "ok" && maxResults == 3;
    });
    CHECK(registry.searchEnabled());
    bool searchListed = false;
    for (const auto& spec : registry.specs()) searchListed = searchListed || spec.name == "web_search";
    CHECK(searchListed);

    const ai::ToolResult searched =
        registry.execute("web_search", R"({"query":"ok","max_results":3})");
    CHECK(searched.ok);
    CHECK_EQ(searches, 1);
    CHECK(searched.json.find("https://e.example/doc") != std::string::npos);
    CHECK(searched.json.find("外部内容") != std::string::npos);  // 提示注入的护栏
    CHECK(registry.describe("web_search", R"({"query":"ok"})").kind == ai::ToolKind::Read);

    // 审批卡片摘要
    const ai::ToolRequestInfo info =
        registry.describe("run_command", R"({"command":"systemctl status nginx"})");
    CHECK(info.valid);
    CHECK(info.kind == ai::ToolKind::Write);
    CHECK(info.summary.find("systemctl status nginx") != std::string::npos);
    CHECK(!info.dangerous);

    // 每个远程工具都带可选的 host 参数；指定了会话名要出现在摘要里并传给后端。
    // name_session 是对这段对话本身的操作，没有 host。
    for (const auto& spec : specs) {
        if (spec.name == "name_session") continue;
        bool hasHost = false;
        const ai::Json* props = spec.parameters.find("properties");
        if (props) hasHost = props->find("host") != nullptr;
        CHECK(hasHost);
    }
    const ai::ToolRequestInfo other =
        registry.describe("run_command", R"({"command":"uptime","host":"us-vps"})");
    CHECK(other.valid && other.summary.find("us-vps") != std::string::npos);
    backend.lastHost.clear();
    registry.execute("run_command", R"({"command":"uptime","host":"us-vps"})");
    CHECK_EQ(backend.lastHost, std::string("us-vps"));

    const ai::ToolRequestInfo danger =
        registry.describe("run_command", R"({"command":"rm -rf /tmp"})");
    CHECK(danger.dangerous);

    const ai::ToolRequestInfo bad = registry.describe("run_command", "{oops");
    CHECK(!bad.valid);
    CHECK(!bad.problem.empty());

    // 读：黑名单直接拒绝，且不碰后端
    const ai::ToolResult denied = registry.execute("read_file", R"({"path":"~/.ssh/id_rsa"})");
    CHECK(!denied.ok);
    CHECK(denied.denied);
    CHECK(denied.json.find("安全策略") != std::string::npos);

    // 读：正常文件
    const ai::ToolResult read = registry.execute("read_file", R"({"path":"/tmp/a.txt"})");
    CHECK(read.ok);
    CHECK(read.json.find("hello") != std::string::npos);

    // 读：不存在
    const ai::ToolResult missing = registry.execute("read_file", R"({"path":"/tmp/none"})");
    CHECK(!missing.ok);
    CHECK(missing.json.find("no such file") != std::string::npos);

    // 写：落到后端
    const ai::ToolResult wrote =
        registry.execute("write_file", R"({"path":"/tmp/b.txt","content":"hi there"})");
    CHECK(wrote.ok);
    CHECK_EQ(backend.files["/tmp/b.txt"], std::string("hi there"));
    CHECK(wrote.json.find("bytes_written") != std::string::npos);

    // 列目录：超过上限截断
    const ai::ToolResult listed = registry.execute("list_dir", R"({"path":"/tmp"})");
    CHECK(listed.ok);
    CHECK(listed.truncated);
    CHECK(listed.json.find("file4") == std::string::npos);

    // 命令：输出截断 + 凭据脱敏
    backend.commandOutput = std::string(200, 'x') + " AKIAABCDEFGHIJKLMNOP";
    const ai::ToolResult ran =
        registry.execute("run_command", R"({"command":"cat /tmp/big"})");
    CHECK(ran.ok);
    CHECK(ran.truncated);
    CHECK(ran.json.size() < 400);
    CHECK(ran.json.find("AKIAABCDEFGHIJKLMNOP") == std::string::npos);
    CHECK_EQ(backend.commands.size(), static_cast<std::size_t>(2));  // uptime + cat
}

void testMcpProtocol() {
    using ai::Json;

    struct FakeHost : mcp::ToolHost {
        std::vector<mcp::ToolDef> tools() const override {
            mcp::ToolDef read;
            read.name = "list_dir";
            read.description = "list";
            read.inputSchema = Json::object();
            read.readOnly = true;
            mcp::ToolDef run;
            run.name = "run_command";
            run.description = "run";
            run.inputSchema = Json::object();
            run.readOnly = false;
            return {read, run};
        }
        std::string call(const std::string& name, const Json& arguments,
                         bool& isError) override {
            isError = false;
            if (name == "run_command" && arguments.find("fail")) isError = true;
            return std::string("{\"tool\":\"") + name + "\"}";
        }
    };

    FakeHost host;
    mcp::Protocol protocol(host, "1.2.3");

    const std::string init = protocol.handle(
        R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"t","version":"1"}}})");
    Json response;
    CHECK(Json::parse(init, response));
    CHECK(response.find("error") == nullptr);
    const Json* result = response.find("result");
    CHECK(result != nullptr);
    if (result) {
        CHECK_EQ(result->find("protocolVersion")->asString(), std::string("2025-06-18"));
        CHECK_EQ(result->find("serverInfo")->find("name")->asString(), std::string("rshell"));
        CHECK(result->find("capabilities")->find("tools") != nullptr);
    }

    // 通知不回包
    CHECK(protocol.handle(R"({"jsonrpc":"2.0","method":"notifications/initialized"})").empty());

    // tools/list：schema、只读标记都带出去
    const std::string listed =
        protocol.handle(R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})");
    CHECK(Json::parse(listed, response));
    const Json* tools = response.find("result")->find("tools");
    CHECK(tools != nullptr && tools->size() == 2);
    if (tools && tools->size() == 2) {
        CHECK_EQ(tools->items()[0].find("name")->asString(), std::string("list_dir"));
        CHECK(tools->items()[0].find("annotations")->find("readOnlyHint")->asBool());
        CHECK(!tools->items()[1].find("annotations")->find("readOnlyHint")->asBool());
    }

    // tools/call：结果放进 content[type=text]
    const std::string called = protocol.handle(
        R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"list_dir","arguments":{"path":"/tmp"}}})");
    CHECK(Json::parse(called, response));
    const Json* content = response.find("result")->find("content");
    CHECK(content != nullptr && content->size() == 1);
    if (content && content->size() == 1) {
        CHECK_EQ(content->items()[0].find("type")->asString(), std::string("text"));
        CHECK(content->items()[0].find("text")->asString().find("list_dir") !=
              std::string::npos);
    }
    CHECK(!response.find("result")->find("isError")->asBool());

    // arguments 被序列化成字符串的客户端也要兼容
    const std::string stringArgs =
        protocol.handle(R"({"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"run_command","arguments":"{\"fail\":true}"}})");
    CHECK(Json::parse(stringArgs, response));
    CHECK(response.find("result")->find("isError")->asBool());

    // 未知方法 / 无效 JSON / 非对象
    const std::string unknown =
        protocol.handle(R"({"jsonrpc":"2.0","id":5,"method":"nope"})");
    CHECK(Json::parse(unknown, response));
    CHECK_EQ(response.find("error")->find("code")->asInt(), -32601);

    const std::string broken = protocol.handle("{oops");
    CHECK(Json::parse(broken, response));
    CHECK_EQ(response.find("error")->find("code")->asInt(), -32700);

    const std::string notObject = protocol.handle("[]");
    CHECK(Json::parse(notObject, response));
    CHECK_EQ(response.find("error")->find("code")->asInt(), -32600);

    // 客户端请求了不认识的版本：回退到实现支持的版本
    CHECK(Json::parse(protocol.handle(
                          R"({"jsonrpc":"2.0","id":6,"method":"initialize","params":{"protocolVersion":"1999-01-01"}})"),
                      response));
    CHECK_EQ(response.find("result")->find("protocolVersion")->asString(),
             std::string(mcp::Protocol::kFallbackVersion));
}

void testAiAgentReadsWithoutApproval() {
    FakeToolBackend backend;
    backend.files["/tmp/a.txt"] = "hello";
    ai::ToolRegistry registry(backend);
    FakeChatBackend chat;

    chat.replies.push_back({"先看一下文件", {fakeCall("call_1", "read_file", R"({"path":"/tmp/a.txt"})")}});
    chat.replies.push_back({"文件内容是 hello", {}});

    ai::Agent agent(chat, registry);
    int approvals = 0;
    agent.setApproval([&approvals](const ai::ApprovalRequest&) {
        ++approvals;
        return ai::ApprovalDecision::Allow;
    });

    agent.addUserMessage("看看 /tmp/a.txt");
    const ai::AgentTurn turn = agent.run();

    CHECK(turn.finished);
    CHECK_EQ(turn.content, std::string("文件内容是 hello"));
    CHECK_EQ(turn.steps, 2);
    CHECK_EQ(approvals, 0);  // 读操作不审批
    CHECK_EQ(turn.tools.size(), static_cast<std::size_t>(1));
    CHECK(turn.tools[0].ok);
    CHECK(!turn.tools[0].requiredApproval);

    // 请求里带了 system 与全部工具描述
    CHECK_EQ(chat.requests.size(), static_cast<std::size_t>(2));
    CHECK_EQ(chat.lastTools.size(), static_cast<std::size_t>(5));
    CHECK(chat.requests[0][0].role == ai::Message::Role::System);
    CHECK(chat.requests[0][1].role == ai::Message::Role::User);

    // 第二轮请求里必须有 role=tool 的回复，否则 OpenAI 会 400
    bool sawToolReply = false;
    for (const ai::Message& message : chat.requests[1]) {
        if (message.role == ai::Message::Role::Tool) {
            sawToolReply = true;
            CHECK_EQ(message.toolCallId, std::string("call_1"));
            CHECK(message.content.find("hello") != std::string::npos);
        }
    }
    CHECK(sawToolReply);

    // 历史：user + assistant(tool_calls) + tool + assistant(final)
    CHECK_EQ(agent.history().size(), static_cast<std::size_t>(4));
}

void testAiAgentWriteNeedsApproval() {
    FakeToolBackend backend;
    ai::ToolRegistry registry(backend);
    FakeChatBackend chat;

    chat.replies.push_back({"我来写入", {fakeCall("call_1", "write_file",
                                              R"({"path":"/tmp/x.txt","content":"data"})")}});
    chat.replies.push_back({"用户拒绝了写入", {}});

    ai::Agent agent(chat, registry);
    int approvals = 0;
    bool sawDangerous = true;
    agent.setApproval([&](const ai::ApprovalRequest& request) {
        ++approvals;
        sawDangerous = request.dangerous;
        CHECK(request.mutating);
        CHECK_EQ(request.toolName, std::string("write_file"));
        CHECK(request.detail.find("data") != std::string::npos);
        return ai::ApprovalDecision::Deny;
    });

    agent.addUserMessage("写一个文件");
    const ai::AgentTurn turn = agent.run();

    CHECK_EQ(approvals, 1);
    CHECK(!sawDangerous);
    CHECK(turn.finished);
    CHECK_EQ(turn.tools.size(), static_cast<std::size_t>(1));
    CHECK(turn.tools[0].denied);
    CHECK(!turn.tools[0].executed);
    CHECK(backend.files.find("/tmp/x.txt") == backend.files.end());  // 拒绝后没写

    // 拒绝理由必须回灌给模型
    bool sawDenial = false;
    for (const ai::Message& message : chat.requests[1]) {
        if (message.role == ai::Message::Role::Tool &&
            message.content.find("用户拒绝") != std::string::npos)
            sawDenial = true;
    }
    CHECK(sawDenial);
}

// 自动审批：低风险写操作直接执行，高风险仍然要用户确认
void testAiAgentAutoApprove() {
    {
        FakeToolBackend backend;
        ai::ToolPolicy policy = ai::defaultToolPolicy();
        policy.autoApprove = true;
        ai::ToolRegistry registry(backend, policy);
        FakeChatBackend chat;
        chat.replies.push_back({"写配置", {fakeCall("c1", "write_file",
                                                R"({"path":"/root/app.conf","content":"x=1"})")}});
        chat.replies.push_back({"好了", {}});

        ai::Agent agent(chat, registry);
        int approvals = 0;
        agent.setApproval([&](const ai::ApprovalRequest&) {
            ++approvals;
            return ai::ApprovalDecision::Deny;
        });
        agent.addUserMessage("改一下配置");
        const ai::AgentTurn turn = agent.run();
        CHECK_EQ(approvals, 0);  // 低风险：没打扰用户
        CHECK(turn.finished);
        CHECK_EQ(turn.tools.size(), static_cast<std::size_t>(1));
        CHECK(turn.tools[0].executed && turn.tools[0].ok);
        CHECK(turn.tools[0].autoApproved);
        CHECK(backend.files.find("/root/app.conf") != backend.files.end());
    }
    {
        // 删除命令：自动审批也必须问
        FakeToolBackend backend;
        ai::ToolPolicy policy = ai::defaultToolPolicy();
        policy.autoApprove = true;
        ai::ToolRegistry registry(backend, policy);
        FakeChatBackend chat;
        chat.replies.push_back({"清理日志", {fakeCall("c1", "run_command",
                                                  R"({"command":"rm -rf /var/log/app/*.log"})")}});
        chat.replies.push_back({"已取消", {}});

        ai::Agent agent(chat, registry);
        int approvals = 0;
        agent.setApproval([&](const ai::ApprovalRequest& request) {
            ++approvals;
            CHECK_EQ(request.toolName, std::string("run_command"));
            return ai::ApprovalDecision::Deny;
        });
        agent.addUserMessage("清理日志");
        const ai::AgentTurn turn = agent.run();
        CHECK_EQ(approvals, 1);
        CHECK(turn.tools[0].denied && !turn.tools[0].executed);
        CHECK(backend.commands.empty());
    }
    {
        // 普通命令（只读类）在自动审批下直接放行
        FakeToolBackend backend;
        ai::ToolPolicy policy = ai::defaultToolPolicy();
        policy.autoApprove = true;
        ai::ToolRegistry registry(backend, policy);
        FakeChatBackend chat;
        chat.replies.push_back({"看看磁盘", {fakeCall("c1", "run_command",
                                                  R"({"command":"df -h /"})")}});
        chat.replies.push_back({"完成了", {}});
        ai::Agent agent(chat, registry);
        int approvals = 0;
        agent.setApproval([&](const ai::ApprovalRequest&) {
            ++approvals;
            return ai::ApprovalDecision::Allow;
        });
        agent.addUserMessage("看下磁盘");
        agent.run();
        CHECK_EQ(approvals, 0);
        CHECK_EQ(backend.commands.size(), static_cast<std::size_t>(1));
    }
}

void testAiHighRiskClassification() {
    FakeToolBackend backend;
    ai::ToolRegistry registry(backend);
    const auto risk = [&](const char* tool, const char* args) {
        return registry.describe(tool, args).highRisk;
    };
    // 删除 / 不可逆 / 服务 / 账号
    CHECK(risk("run_command", R"({"command":"rm -rf /tmp/x"})"));
    CHECK(risk("run_command", R"({"command":"systemctl stop nginx"})"));
    CHECK(risk("run_command", R"({"command":"apt purge nginx"})"));
    CHECK(risk("run_command", R"({"command":"docker rm -f web"})"));
    // 普通读写不算高风险
    CHECK(!risk("run_command", R"({"command":"df -h /"})"));
    CHECK(!risk("run_command", R"({"command":"cat /etc/nginx/nginx.conf"})"));
    CHECK(!risk("read_file", R"({"path":"/etc/nginx/nginx.conf"})"));
    // 敏感路径的写入算高风险
    CHECK(risk("write_file", R"({"path":"/etc/nginx/nginx.conf","content":"x"})"));
    CHECK(risk("write_file", R"({"path":"/root/.ssh/authorized_keys","content":"x"})"));
    CHECK(!risk("write_file", R"({"path":"/root/app.conf","content":"x"})"));
    // 模型自己标 risk=high 也要确认
    CHECK(risk("run_command", R"({"command":"echo hi","risk":"high"})"));
}

void testAiAgentAbortAndDefaults() {
    {
        FakeToolBackend backend;
        ai::ToolRegistry registry(backend);
        FakeChatBackend chat;
        chat.replies.push_back({"执行命令", {fakeCall("call_1", "run_command",
                                                  R"({"command":"systemctl restart nginx"})")}});
        chat.replies.push_back({"不该走到这里", {}});

        ai::Agent agent(chat, registry);
        agent.setApproval([](const ai::ApprovalRequest&) { return ai::ApprovalDecision::Abort; });
        agent.addUserMessage("重启 nginx");
        const ai::AgentTurn turn = agent.run();

        CHECK(turn.aborted);
        CHECK(!turn.finished);
        CHECK_EQ(turn.steps, 1);
        CHECK(backend.commands.empty());  // 终止后绝不执行
        CHECK_EQ(chat.requests.size(), static_cast<std::size_t>(1));
    }

    {
        // 没有审批回调时必须默认拒绝，不能擅自执行写操作
        FakeToolBackend backend;
        ai::ToolRegistry registry(backend);
        FakeChatBackend chat;
        chat.replies.push_back({"删除", {fakeCall("call_1", "run_command",
                                                R"({"command":"rm -rf /tmp/x"})")}});
        chat.replies.push_back({"好的，已取消", {}});

        ai::Agent agent(chat, registry);
        agent.addUserMessage("删掉临时目录");
        const ai::AgentTurn turn = agent.run();

        CHECK(turn.finished);
        CHECK(backend.commands.empty());
        CHECK(turn.tools[0].denied);
        CHECK(turn.tools[0].decision == ai::ApprovalDecision::Deny);
    }

    {
        // 步数上限
        FakeToolBackend backend;
        ai::ToolRegistry registry(backend);
        FakeChatBackend chat;
        for (int i = 0; i < 6; ++i) {
            chat.replies.push_back({"继续", {fakeCall("call_" + std::to_string(i), "list_dir",
                                                    R"({"path":"/tmp"})")}});
        }

        ai::AgentConfig config;
        config.maxSteps = 2;
        ai::Agent agent(chat, registry, config);
        agent.addUserMessage("一直列目录");
        const ai::AgentTurn turn = agent.run();

        CHECK(turn.stepLimit);
        CHECK(!turn.finished);
        CHECK_EQ(turn.steps, 2);
    }
    {
        FakeToolBackend backend;
        ai::ToolRegistry registry(backend);
        FakeChatBackend chat;
        for (int i = 0; i < 20; ++i)
            chat.replies.push_back({"继续", {fakeCall("unlimited_" + std::to_string(i), "list_dir",
                                                       R"({"path":"/tmp"})")}});
        chat.replies.push_back({"完成", {}});
        ai::AgentConfig config;
        config.maxSteps = 0;
        ai::Agent agent(chat, registry, config);
        agent.addUserMessage("列目录");
        const ai::AgentTurn turn = agent.run();
        CHECK(turn.finished);
        CHECK(!turn.stepLimit);
        CHECK_EQ(turn.steps, 21);
    }
}

void testAiAgentHistoryTrim() {
    FakeToolBackend backend;
    ai::ToolRegistry registry(backend);

    const std::size_t base = ai::defaultSystemPrompt().size();
    const std::string first(300, 'a');
    const std::string second(300, 'b');

    {
        // 预算只够 system + 最后一条用户消息：第一轮必须被丢掉
        FakeChatBackend chat;
        chat.replies.push_back({"第一次", {}});
        chat.replies.push_back({"第二次", {}});

        ai::AgentConfig config;
        config.historyBytes = base + 400;
        ai::Agent agent(chat, registry, config);

        agent.addUserMessage(first);
        agent.run();
        agent.addUserMessage(second);
        const ai::AgentTurn turn = agent.run();

        CHECK(turn.finished);
        CHECK_EQ(turn.content, std::string("第二次"));
        const std::vector<ai::Message>& request = chat.requests.back();
        CHECK_EQ(request.size(), static_cast<std::size_t>(2));
        CHECK(request[0].role == ai::Message::Role::System);
        CHECK_EQ(request[1].content, second);
    }

    {
        // 预算充足时不裁：system + 第一轮(user/assistant) + 当前 user
        FakeChatBackend chat;
        chat.replies.push_back({"第一次", {}});
        chat.replies.push_back({"第二次", {}});

        ai::AgentConfig config;
        config.historyBytes = base + 4000;
        ai::Agent agent(chat, registry, config);

        agent.addUserMessage(first);
        agent.run();
        agent.addUserMessage(second);
        agent.run();

        const std::vector<ai::Message>& request = chat.requests.back();
        CHECK_EQ(request.size(), static_cast<std::size_t>(4));
        CHECK(request[0].role == ai::Message::Role::System);
        CHECK_EQ(request[1].content, first);
        CHECK(request[2].role == ai::Message::Role::Assistant);
        CHECK_EQ(request[3].content, second);
    }
}

void testVersionCompare() {
    // 数值比较，不是字符串比较
    CHECK(versionNewer("v1.2.10", "1.2.9"));
    CHECK(versionNewer("v1.10.0", "1.9.9"));
    CHECK(versionNewer("1.2.6", "v1.2.5"));
    CHECK(!versionNewer("v1.2.5", "1.2.5"));
    CHECK(!versionNewer("v1.2.4", "1.2.5"));
    // 段数不同：1.2 与 1.2.0 视为相同
    CHECK(!versionNewer("1.2", "1.2.0"));
    CHECK(versionNewer("1.2.1", "1.2"));
    // 带后缀的预发布标签
    CHECK(versionNewer("v1.3.0", "1.2.5"));
    CHECK(!versionNewer("", "1.2.5"));
}
void testReconnectPolicy() {
    // 退避：1 秒 / 2 秒 / 4 秒，最多 3 次
    CHECK_EQ(ReconnectPolicy::delayMs(0), 1000);
    CHECK_EQ(ReconnectPolicy::delayMs(1), 2000);
    CHECK_EQ(ReconnectPolicy::delayMs(2), 4000);
    CHECK(ReconnectPolicy::shouldRetry(0));
    CHECK(ReconnectPolicy::shouldRetry(2));
    CHECK(!ReconnectPolicy::shouldRetry(ReconnectPolicy::maxAttempts));

    // 指纹/认证类错误不重试：重试只会触发 fail2ban，还可能连到被换掉的机器
    CHECK(!ReconnectPolicy::retryableError("未知主机密钥 1.2.3.4 ECDSA-256 SHA256:xxx"));
    CHECK(!ReconnectPolicy::retryableError("SSH 认证失败：用户名 root，服务器不接受"));
    CHECK(ReconnectPolicy::retryableError("连接失败：连接 1.2.3.4:22 失败：连接超时"));
    CHECK(ReconnectPolicy::retryableError("网络读取失败（-9）"));
    CHECK(ReconnectPolicy::retryableError(""));

    // SFTP 子系统起不来时不按退避连撞，走一条固定的慢节奏
    CHECK_EQ(ReconnectPolicy::sftpRetryDelayMs, 30000);
    CHECK(ReconnectPolicy::sftpRetryDelayMs > ReconnectPolicy::delayMs(ReconnectPolicy::maxAttempts - 1));
}

void testProxyUrl() {
    rshell::ProxyConfig proxy;
    std::string error;
    CHECK(rshell::parseProxyUrl("socks5://127.0.0.1:1080", proxy, error));
    CHECK(proxy.kind == rshell::ProxyConfig::Kind::Socks5);
    CHECK_EQ(proxy.host, std::string("127.0.0.1"));
    CHECK_EQ(proxy.port, 1080);
    CHECK(proxy.user.empty() && proxy.password.empty());

    CHECK(rshell::parseProxyUrl("socks5h://alice:secret@proxy.lan:1080", proxy, error));
    CHECK_EQ(proxy.user, std::string("alice"));
    CHECK_EQ(proxy.password, std::string("secret"));
    CHECK_EQ(proxy.host, std::string("proxy.lan"));

    CHECK(rshell::parseProxyUrl("http://bob:pw@proxy.lan:8080", proxy, error));
    CHECK(proxy.kind == rshell::ProxyConfig::Kind::HttpConnect);
    CHECK_EQ(proxy.port, 8080);

    // 裸 host:port 默认按 SOCKS5
    CHECK(rshell::parseProxyUrl("proxy.lan:1080", proxy, error));
    CHECK(proxy.kind == rshell::ProxyConfig::Kind::Socks5);

    // 空串表示不使用代理
    CHECK(rshell::parseProxyUrl("   ", proxy, error));
    CHECK(proxy.kind == rshell::ProxyConfig::Kind::None);

    // 非法输入要报错，不能静默变成直连
    CHECK(!rshell::parseProxyUrl("socks5://proxy.lan", proxy, error));
    CHECK(!error.empty());
    CHECK(!rshell::parseProxyUrl("https://proxy.lan:443", proxy, error));
    CHECK(!rshell::parseProxyUrl("proxy.lan:abc", proxy, error));
    CHECK(!rshell::parseProxyUrl("proxy.lan:70000", proxy, error));

    // 回写不含密码
    rshell::ProxyConfig out;
    CHECK(rshell::parseProxyUrl("socks5://u:p@proxy.lan:1080", out, error));
    CHECK_EQ(rshell::proxyToUrl(out), std::string("socks5://proxy.lan:1080"));
    CHECK_EQ(rshell::proxyToUrl(rshell::ProxyConfig()), std::string());
}

void testMarkdownParse() {
    using namespace rshell::md;

    // 行内：粗体 / 行内代码 / 斜体
    const std::vector<Run> runs = parseInline(L"a **b** `c` *d*");
    bool bold = false, code = false, italic = false;
    for (const Run& run : runs) {
        if (run.bold && run.text == L"b") bold = true;
        if (run.code && run.text == L"c") code = true;
        if (run.italic && run.text == L"d") italic = true;
    }
    CHECK(bold);
    CHECK(code);
    CHECK(italic);

    const std::wstring doc =
        L"# H1\n\n## H2\n\n### H3\n\n"
        L"- a\n- b\n\n"
        L"1. one\n2. two\n\n"
        L"> quote\n\n"
        L"---\n\n"
        L"```bash\necho hi\necho bye\n```\n\n"
        L"| a | b | c |\n| --- | :---: | ---: |\n| 1 | 2 | 3 |\n| 4 | 5 | 6 |\n";
    const std::vector<Block> blocks = parse(doc);

    int headings = 0, bullets = 0, ordered = 0, quotes = 0, rules = 0, codes = 0;
    const Block* table = nullptr;
    const Block* codeBlock = nullptr;
    for (const Block& block : blocks) {
        switch (block.kind) {
            case BlockKind::Heading: ++headings; break;
            case BlockKind::Bullet: ++bullets; break;
            case BlockKind::Ordered: ++ordered; break;
            case BlockKind::Quote: ++quotes; break;
            case BlockKind::Rule: ++rules; break;
            case BlockKind::Code: ++codes; codeBlock = &block; break;
            case BlockKind::Table: table = &block; break;
            default: break;
        }
    }
    CHECK_EQ(headings, 3);
    CHECK_EQ(bullets, 2);
    CHECK_EQ(ordered, 2);
    CHECK_EQ(quotes, 1);
    CHECK_EQ(rules, 1);
    CHECK_EQ(codes, 1);

    CHECK(codeBlock != nullptr);
    CHECK(codeBlock->language == L"bash");
    CHECK(codeBlock->text == L"echo hi\necho bye");

    CHECK(table != nullptr);
    CHECK(table->table.hasHeader);
    CHECK_EQ(table->table.rows.size(), static_cast<std::size_t>(3));  // 表头 + 2 行
    CHECK_EQ(table->table.rows[0].size(), static_cast<std::size_t>(3));
    CHECK(table->table.aligns.size() == static_cast<std::size_t>(3));
    CHECK(table->table.aligns[0] == Align::Left);
    CHECK(table->table.aligns[1] == Align::Center);
    CHECK(table->table.aligns[2] == Align::Right);
    CHECK(table->table.rows[0][0].runs.front().text == L"a");
    CHECK(table->table.rows[2][2].runs.front().text == L"6");

    // 表格缺列时补空单元格
    const std::vector<Block> shortRow = parse(L"| a | b |\n| --- | --- |\n| 1 |\n");
    CHECK_EQ(shortRow.size(), static_cast<std::size_t>(1));
    CHECK_EQ(shortRow[0].table.rows[1].size(), static_cast<std::size_t>(2));

    // 未闭合的代码块 / 空输入 不崩
    CHECK(!parse(L"```\nabc").empty());
    CHECK(parse(L"").empty());
    CHECK(!parse(L"| a | b |\n| 不是分隔行 |\n").empty());

    // 未闭合的行内标记当字面字符：流式中途的半截 ** 不该把后半段染成粗体
    std::wstring flat;
    bool leaked = false;
    for (const Run& run : parseInline(L"a **b c")) {
        if (run.bold) leaked = true;
        flat += run.text;
    }
    CHECK(!leaked);
    CHECK(flat == L"a **b c");

    flat.clear();
    leaked = false;
    for (const Run& run : parseInline(L"a `b")) {
        if (run.code) leaked = true;
        flat += run.text;
    }
    CHECK(!leaked);
    CHECK(flat == L"a `b");

    // 嵌套：* 里的 ** 各自成对
    bool nestedBold = false, nestedItalic = false;
    for (const Run& run : parseInline(L"*a **b** c*")) {
        if (run.bold && run.text == L"b") nestedBold = true;
        if (run.italic) nestedItalic = true;
    }
    CHECK(nestedBold);
    CHECK(nestedItalic);

    // 段落合并：模型自己折出来的软换行不该变成硬换行，也不该每行带一份块间距
    const std::vector<Block> merged = parse(L"first line\nsecond line\nthird\n\nnew para");
    CHECK_EQ(merged.size(), static_cast<std::size_t>(2));
    flat.clear();
    for (const Run& run : merged[0].runs) flat += run.text;
    CHECK(flat == L"first line second line third");
    CHECK(merged[1].runs.front().text == L"new para");

    // 列表 / 引用 / 代码块 / 标题都会把段落切断
    int paras = 0, listItems = 0, quoted = 0, fenced = 0, titled = 0;
    for (const Block& block : parse(L"para\n- a\n- b\n> q\n```\nx\n```\n# h")) {
        switch (block.kind) {
            case BlockKind::Paragraph: ++paras; break;
            case BlockKind::Bullet: ++listItems; break;
            case BlockKind::Quote: ++quoted; break;
            case BlockKind::Code: ++fenced; break;
            case BlockKind::Heading: ++titled; break;
            default: break;
        }
    }
    CHECK_EQ(paras, 1);
    CHECK_EQ(listItems, 2);
    CHECK_EQ(quoted, 1);
    CHECK_EQ(fenced, 1);
    CHECK_EQ(titled, 1);
}
void testAiSettings() {
    const fs::path dir =
        fs::temp_directory_path() / ("rshell-ai-settings-" + std::to_string(::GetCurrentProcessId()));
    const fs::path file = dir / "nested" / "ai.ini";
    std::error_code ec;
    fs::remove_all(dir, ec);

    // 文件不存在：全部用默认值，不抛异常
    const ai::AiSettings defaults = ai::loadAiSettings(file.string());
    CHECK_EQ(defaults.baseUrl, std::string("https://api.openai.com/v1"));
    CHECK(!defaults.model.empty());
    CHECK(defaults.redactSecrets);
    CHECK(!defaults.autoApprove);  // 自动审批默认关
    CHECK(defaults.saveSessions);  // 会话保存默认开
    CHECK(defaults.searchProvider.empty());  // 联网搜索默认关闭
    CHECK_EQ(defaults.maxSteps, 16);
    CHECK(defaults.limitSteps);

    // 写入会顺带建目录
    ai::AiSettings settings;
    settings.baseUrl = "https://api.deepseek.com/v1";
    settings.model = "deepseek-chat";
    settings.redactSecrets = false;
    settings.autoApprove = true;
    settings.saveSessions = false;
    settings.searchProvider = "exa";
    settings.maxSteps = 8;
    settings.limitSteps = false;
    std::string error;
    CHECK(ai::saveAiSettings(settings, &error, file.string()));
    CHECK(error.empty());
    CHECK(fs::exists(file));

    // 关键：API Key 不能出现在配置文件里
    {
        std::ifstream in(file, std::ios::binary);
        std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        CHECK(content.find("api_key") == std::string::npos);
        CHECK(content.find("sk-") == std::string::npos);
        CHECK(content.find("deepseek-chat") != std::string::npos);
    }

    const ai::AiSettings loaded = ai::loadAiSettings(file.string());
    CHECK_EQ(loaded.baseUrl, std::string("https://api.deepseek.com/v1"));
    CHECK_EQ(loaded.model, std::string("deepseek-chat"));
    CHECK(!loaded.redactSecrets);
    CHECK(loaded.autoApprove);
    CHECK(!loaded.saveSessions);
    CHECK_EQ(loaded.searchProvider, std::string("exa"));
    CHECK_EQ(loaded.maxSteps, 8);
    CHECK(!loaded.limitSteps);

    // 手工写的配置：注释、CRLF、未知键、非法数字都要能容忍
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << "# comment\r\n";
        out << "; another\r\n";
        out << "  MODEL = gpt-4o-mini  \r\n";
        out << "max_steps=abc\r\n";
        out << "unknown_key=whatever\r\n";
        out << "base_url=http://127.0.0.1:11434/v1\r\n";
    }
    const ai::AiSettings manual = ai::loadAiSettings(file.string());
    CHECK_EQ(manual.model, std::string("gpt-4o-mini"));
    CHECK_EQ(manual.baseUrl, std::string("http://127.0.0.1:11434/v1"));
    CHECK_EQ(manual.maxSteps, 16);  // 非法值回退默认
    CHECK(manual.redactSecrets);    // 缺失字段保持默认
    CHECK(manual.saveSessions);     // 老配置没有这个键：默认开
    CHECK(manual.searchProvider.empty());  // 缺 search_provider = 关闭搜索

    fs::remove_all(dir, ec);
}
#endif  // _WIN32

}  // namespace

int main() {
    initConsole();

    testStrings();
    testPasteNormalize();
    testRemotePaths();
    testGlob();
    testFormatting();
    testDecimalParsing();
    testFileIoAndSearchHelpers();
    testRemoteTarget();
    testModeParsing();
    testSshConfig();
    testRshellSettings();
    testSessionStorePasswordFlag();
    testPrivateKeyNeedsPassphrase();
    testCredentialStore();
    testCredentialVaultRouting();
    testProtectedSecret();
    testVault();
    testTerminalBasics();
    testTerminalColors();
    testTerminalWideAndScrollback();
    testTerminalFragmentedUtf8();
    testTerminalResizeKeepsContent();
    testTerminalResizeLongHistory();
    testTerminalAltScreenAndMisc();
    testTerminalTuiCompat();
    testTerminalSearch();
#ifdef _WIN32
    testWindowsCompatibility();
    testVirtualFileDrag();
    testAiJson();
    testAiSse();
    testAiStreamAccumulator();
    testAiToolPolicy();
    testAiSearch();
    testAiSessions();
    testAiToolRegistry();
    testMcpProtocol();
    testAiAgentReadsWithoutApproval();
    testAiAgentWriteNeedsApproval();
    testAiAgentAutoApprove();
    testAiHighRiskClassification();
    testAiAgentAbortAndDefaults();
    testAiAgentHistoryTrim();
    testAiSettings();
    testMarkdownParse();
    testVersionCompare();
    testReconnectPolicy();
    testProxyUrl();
#endif

    std::cout << (g_failed == 0 ? "PASS" : "FAIL") << ": " << (g_checks - g_failed) << "/"
              << g_checks << " 项检查通过\n";
    return g_failed == 0 ? 0 : 1;
}

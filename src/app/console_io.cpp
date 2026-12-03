// console_io.cpp - 见 console_io.h
#include "console_io.h"

#include <cstdio>
#include <cstring>
#include <string>

#include "util.h"

#ifdef _WIN32
#include <conio.h>
#else
#include <termios.h>
#include <unistd.h>
#endif

namespace rshell {

namespace {

void flushStdout() { std::fflush(stdout); }

// 从 stdin 读一行（去掉行尾换行）。语义对齐 std::getline：
// 末行没有换行也算读到了；什么都没读到才返回 false。
bool readStdinLine(std::string& out) {
    out.clear();
    char buf[512];
    bool got = false;
    while (std::fgets(buf, static_cast<int>(sizeof(buf)), stdin)) {
        got = true;
        const std::size_t len = std::strlen(buf);
        if (len > 0 && buf[len - 1] == '\n') {
            std::size_t n = len - 1;
            if (n > 0 && buf[n - 1] == '\r') --n;  // 文本模式一般已经翻译过，防一手
            out.append(buf, n);
            return true;
        }
        out.append(buf, len);  // 这一行比缓冲区还长，接着读剩下的
    }
    return got;
}

std::string consoleReadLine(const std::string& prompt) {
    consoleWrite(prompt);
    flushStdout();
    std::string line;
    if (!readStdinLine(line)) throw Error("输入已结束");
    return line;
}

std::string consoleReadPassword(const std::string& prompt) {
    // 没有真控制台时（管道、重定向）从 stdin 读一行，行为与原来一致
    if (!stdinIsTty()) {
        std::string line;
        if (!readStdinLine(line)) throw Error("输入已结束");
        return line;
    }
    consoleWrite(prompt);
    flushStdout();
    std::string password;
#ifdef _WIN32
    while (true) {
        int ch = _getch();
        if (ch == '\r' || ch == '\n') break;
        if (ch == 3) {  // Ctrl+C
            consoleWriteLine("");
            throw Error("已取消");
        }
        if (ch == '\b') {
            if (!password.empty()) {
                password.pop_back();
                consoleWrite("\b \b");
                flushStdout();
            }
            continue;
        }
        if (ch == 0 || ch == 0xE0) {  // 功能键的两字节序列，丢弃
            _getch();
            continue;
        }
        password.push_back(static_cast<char>(ch));
        consoleWrite("*");
        flushStdout();
    }
    consoleWriteLine("");
#else
    termios oldt{};
    bool restore = false;
    if (tcgetattr(STDIN_FILENO, &oldt) == 0) {
        termios newt = oldt;
        newt.c_lflag &= static_cast<tcflag_t>(~ECHO);
        if (tcsetattr(STDIN_FILENO, TCSANOW, &newt) == 0) restore = true;
    }
    std::string line;
    const bool ok = readStdinLine(line);
    if (restore) tcsetattr(STDIN_FILENO, TCSANOW, &oldt);
    consoleWriteLine("");
    if (!ok) throw Error("输入已结束");
    password = line;
#endif
    return password;
}

}  // namespace

void consoleWrite(std::string_view text) {
    if (!text.empty()) std::fwrite(text.data(), 1, text.size(), stdout);
}

void consoleWriteLine(std::string_view text) {
    consoleWrite(text);
    std::fputc('\n', stdout);
}

void consoleErrorLine(std::string_view text) {
    if (!text.empty()) std::fwrite(text.data(), 1, text.size(), stderr);
    std::fputc('\n', stderr);
    std::fflush(stderr);
}

void installConsolePrompts() {
    setPromptHooks(PromptHooks{&consoleReadLine, &consoleReadPassword});
}

}  // namespace rshell

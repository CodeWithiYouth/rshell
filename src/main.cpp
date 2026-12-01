// main.cpp - 进程入口：全局初始化、错误处理与退出码
#include <csignal>
#include <exception>
#include <string>

#include "cli.h"
#include "console_io.h"
#include "ssh_session.h"
#include "util.h"

int main(int argc, char** argv) {
#ifndef _WIN32
    // 对端关闭连接时不要让进程直接被 SIGPIPE 杀死
    std::signal(SIGPIPE, SIG_IGN);
#endif

    rshell::initConsole();
    // core 问用户时走控制台实现；GUI 不装，也就不会链上 iostream
    rshell::installConsolePrompts();

    try {
        // libssh2 全局初始化必须覆盖所有会话的生命周期
        rshell::Libssh2Runtime runtime;
        return rshell::runCli(argc, argv);
    } catch (const rshell::Error& ex) {
        rshell::consoleErrorLine(rshell::red(std::string("rshell: ") + ex.what()));
        return 2;
    } catch (const std::exception& ex) {
        rshell::consoleErrorLine(rshell::red(std::string("rshell: 未处理的错误：") + ex.what()));
        return 2;
    } catch (...) {
        rshell::consoleErrorLine(rshell::red("rshell: 未知错误"));
        return 2;
    }
}

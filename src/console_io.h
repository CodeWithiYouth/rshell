// console_io.h - 「往控制台读写」这件事的实现，只编进有控制台的程序
//
// core（ssh_session 等）需要问口令、确认主机指纹，但它不该假设自己跑在终端上：
// 直接调 std::cin/std::cout 的话，连上 core 的每个二进制——包括没有控制台的 GUI——
// 都得把 iostream 和它依赖的 locale 一起链进来。
// 所以 core 只认 util.h 里的 PromptHooks，实现放在这里，由 CLI 在启动时装上。
#pragma once

#include <string_view>

namespace rshell {

// 装上控制台版的 readLine / readPassword。
// 不调用它的程序不会链上任何 iostream 代码。
void installConsolePrompts();

// CLI 自己的输出也走 stdio，不走 std::cout：iostream 会连带把 cerr 的流对象、
// 缓冲区、std::locale 那一整套拖进来（实测 CLI 里 ~22 KB），而 CLI 只是把文本
// 交给 stdout / stderr。stdout 保持缓冲（列几千行也不是一条一次系统调用），
// 读输入之前刷一次——和 cout 与 cin 的 tie 关系一样。
void consoleWrite(std::string_view text);
void consoleWriteLine(std::string_view text);
void consoleErrorLine(std::string_view text);

}  // namespace rshell

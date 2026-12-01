// ai_perf.h - RSHELL_AI_PERF=1 时的流式节奏日志
//
// 界面线程（每帧画了多久、每个 SSE 增量隔了多久）和网络线程（每次 WinHttpReadData
// 拿到多少字节）写的是同一个文件，所以开关、时间戳、加锁、追加只留这一份。
// 关掉开关时 perfAppend 直接返回，生产路径上不留任何 IO。
#pragma once

#include <string>

namespace rshell::ai {

bool perfEnabled();

// 追加一行到 ~/.rshell/ai-perf.log，自动补 "mm:ss.mmm " 前缀；未开启时什么都不做。
void perfAppend(const std::string& line);

}  // namespace rshell::ai

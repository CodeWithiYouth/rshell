// ai_perf.cpp
#include "ai_perf.h"

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <mutex>

#include "util.h"

namespace rshell::ai {

bool perfEnabled() {
    static const bool enabled = std::getenv("RSHELL_AI_PERF") != nullptr;
    return enabled;
}

void perfAppend(const std::string& line) {
    if (!perfEnabled()) return;
    static std::mutex mutex;
    std::lock_guard<std::mutex> lock(mutex);
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char stamp[24]{};
    std::snprintf(stamp, sizeof(stamp), "%02d:%02d:%03d ", st.wMinute, st.wSecond, st.wMilliseconds);
    appendFileBytes(homeDirectory() + "/.rshell/ai-perf.log", std::string(stamp) + line + "\n");
}

}  // namespace rshell::ai

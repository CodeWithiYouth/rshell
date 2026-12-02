// ui_log.cpp - GUI 日志的实现（对外语义见 ui_log.h）
#include "ui_log.h"

#include "util.h"

namespace rshell {

void guiLog(const std::string& text) {
    appendFileBytes(homeDirectory() + "/.rshell/gui.log", isoNow() + "  " + text + "\n");
}

}  // namespace rshell

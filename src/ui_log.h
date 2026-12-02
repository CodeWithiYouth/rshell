// ui_log.h - GUI 的轻量日志：~/.rshell/gui.log
//
// 排查连接和传输问题用的，每行带时间戳。界面各层都直接调它（不用经宿主传回调），
// 因为它只是「把一行话写进文件」，和窗口、会话都没关系。
//
// 别往里写口令、私钥内容或远端文件正文：这个文件是明文可读的。
#pragma once

#include <string>

namespace rshell {

// 追加一行。写不进去（目录不存在、磁盘满）就静默失败：日志不该把功能带倒。
void guiLog(const std::string& text);

}  // namespace rshell

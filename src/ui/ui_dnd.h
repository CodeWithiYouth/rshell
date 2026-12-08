// ui_dnd.h - 把远端文件拖出到资源管理器 / 桌面
//
// 拖出不落临时文件：先只交文件名和大小，松手后资源管理器按块向 IStream 要数据，
// 下载发生在松手之后。OLE 协议本身在 core/dnd_virtual_file；这里负责准备拖动源、
// 取消开关，以及把资源管理器复制线程上的事件投递回界面线程。
//
// 这一层不认 App：主窗口、FsEvent 消息号、状态栏文案由宿主交进来。
#pragma once

#ifdef _WIN32

#include <windows.h>

#include <memory>
#include <string>

#include "remote_fs.h"  // RemoteEntry / RemoteFs

namespace rshell::dndui {

struct Host {
    HWND (*mainWindow)() = nullptr;
    UINT fsEventMessage = 0;  // 宿主自定义的 FsEvent 投递消息
    void (*status)(const std::wstring& text) = nullptr;
};

void configure(const Host& host);

// 拖出：只声明要拖哪个远端文件；返回 false 表示没有开始拖动
// （目录、SFTP 未就绪或远端连接已失效）。
bool beginDragOut(const RemoteEntry& entry, bool fsReady,
                  const std::shared_ptr<RemoteFs>& fs, UINT_PTR connectionId);

}  // namespace rshell::dndui

#endif  // _WIN32

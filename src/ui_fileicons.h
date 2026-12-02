// ui_fileicons.h - 按扩展名自绘的文件类型图标
//
// 远端文件在本地没有 shell 关联，SHGetFileInfo 取不到图标；而且 SFTP 列表里绝大多数是
// 普通文件，用系统图标反而分不出「这是个可执行文件还是个 txt」。所以按扩展名自己画一套：
// 统一的折角纸张底版 + 类型色 + 一个小符号，全部走 GDI+（和界面卡片同一套抗锯齿），
// 高 DPI 下也清晰。
//
// 这一层不认 App、也不问 DPI：给它一个客户区矩形和一种 FileKind 就画，尺寸全从矩形来，
// 所以 16px 的列表行和 48px 的拖动浮层用的是同一个函数。哪个文件算哪一类、画在哪个矩形里，
// 仍然归各界面自己决定。
#pragma once

#ifdef _WIN32

#include <windows.h>

#include "remote_fs.h"

namespace rshell::icons {

enum class FileKind { Folder, Link, Code, Exec, Image, Video, Audio, Archive, Doc, Pdf, Data, Other };

// 按目录/符号链接/扩展名判定类型：SFTP 列表、拖动浮层、远端元数据都走这一份
FileKind fileKindOf(const RemoteEntry& entry);

// 在 box 这个客户区矩形里画这一类图标
void paintFileIcon(HDC dc, const RECT& box, FileKind kind);

}  // namespace rshell::icons

#endif  // _WIN32

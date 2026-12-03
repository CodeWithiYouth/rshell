// ui_post.h - 把工作线程手里的数据交给窗口线程
//
// Win32 消息只有 WPARAM / LPARAM 两个整数，想传结构体只能 new 一份塞进 LPARAM，
// 所有权跟着消息一起转移：投递成功 = 接收方 delete；投递失败 = 发送方 delete
// （窗口已经毁了，消息永远不会被处理，不删就是漏）。
// 这个判断在十来个地方各写一遍，写漏一次就是一处泄漏，所以集中在这里。
#pragma once

#ifdef _WIN32

#include <memory>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace rshell::ui {

// 投递一份堆上的数据。返回 false 表示没送出去，此时 payload 已被本函数回收。
template <class T>
bool postPayload(HWND window, UINT message, WPARAM wParam, T* payload) {
    if (!payload) return false;
    if (window && PostMessageW(window, message, wParam, reinterpret_cast<LPARAM>(payload)))
        return true;
    delete payload;
    return false;
}

// 在消息处理里取回所有权：中途 return 也不会漏掉 delete
template <class T>
std::unique_ptr<T> takePayload(LPARAM lParam) {
    return std::unique_ptr<T>(reinterpret_cast<T*>(lParam));
}

}  // namespace rshell::ui

#endif

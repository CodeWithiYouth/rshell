// ui_text.h - 界面文案里的数字格式
//
// 状态栏指标、传输面板、远端元数据都要把同一个数写成同一种样子（百分比一律四舍五入到
// 整数、不带小数点），格式只该有一处实现，否则两处各写一份 swprintf 就会慢慢漂开。
// util.h 里的 formatBytes / formatProgress 是命令行和协议也在用的窄字符版本，
// 这里的是界面专用的宽字符版本，两边不合并。
#pragma once

#ifdef _WIN32

#include <cwchar>
#include <string>

namespace rshell {

// 47.62 -> L"48%"。范围由调用方保证（负数、超过 100 的数照实写）。
inline std::wstring formatPercent(double value) {
    wchar_t buf[32];
    swprintf_s(buf, L"%d%%", static_cast<int>(value + 0.5));
    return buf;
}

}  // namespace rshell

#endif  // _WIN32
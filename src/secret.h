// secret.h - 口令/密钥在内存里的处理：清零、锁页、取随机字节
//
// 一句口令从输入框走到 libssh2，中间要经过好几块缓冲（std::string、
// std::wstring、vector<uint8_t>）。以前 vault.cpp、protected_secret.cpp、
// credential_store.cpp 各写了一份清零，其中 credential_store 那份用 std::fill：
// 编译器看到「填完 0 之后没人再读」就把整段优化掉了，等于没清。
// 这里统一成不会被优化掉的写法（Windows 用 SecureZeroMemory，其它平台用 volatile 指针）。
//
// 规则：谁最后持有明文谁负责清，清完再 clear()/释放。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace rshell {

// 把一段内存填 0，且不会被编译器当死代码删掉。
// 参数是 const void* 而不是 void*：调用方常在 const 成员函数里清自己的缓冲，
// 这里做一次 const_cast 比在十几处调用点各写一次好。
void wipeBytes(const void* data, std::size_t bytes);

// 字符串：先把内容清零再释放（clear() 本身只改长度，不擦内容）
void wipeString(std::string& text);
void wipeWideString(std::wstring& text);

// 把缓冲所在的页锁进工作集：被锁的页不会写进 pagefile，也不会被换出。
// 失败（内存不足、非 Windows）返回 false，调用方照常工作，只是少一层保护。
// bytes 必须是缓冲的真实字节数：宽字符要乘 sizeof(wchar_t)。
bool lockPages(const void* data, std::size_t bytes);
void unlockPages(const void* data, std::size_t bytes);

// 系统随机数（Windows: BCryptGenRandom）。失败返回 false，out 的内容不作保证。
bool randomBytes(std::uint8_t* out, std::size_t len);

// 随机字节的十六进制文本，用于令牌、会话 ID 这类「要不可猜、但不参与加密运算」的串。
// 取不到系统随机数时退回 std::random_device，不返回空串。
std::string randomHex(std::size_t bytes);

}  // namespace rshell

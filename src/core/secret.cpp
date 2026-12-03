// secret.cpp
#include "secret.h"

#include <random>
#include <vector>

#include "util.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#endif

namespace rshell {

void wipeBytes(const void* data, std::size_t bytes) {
    if (!data || bytes == 0) return;
#ifdef _WIN32
    SecureZeroMemory(const_cast<void*>(data), bytes);
#else
    // memset 会被「后面没人读」优化掉；volatile 指针是 portable 的防优化写法
    volatile unsigned char* p = reinterpret_cast<volatile unsigned char*>(const_cast<void*>(data));
    while (bytes-- > 0) *p++ = 0;
#endif
}

void wipeString(std::string& text) {
    wipeBytes(text.data(), text.size());
    text.clear();
}

void wipeWideString(std::wstring& text) {
    wipeBytes(text.data(), text.size() * sizeof(wchar_t));
    text.clear();
}

bool lockPages(const void* data, std::size_t bytes) {
#ifdef _WIN32
    if (!data || bytes == 0) return false;
    return VirtualLock(const_cast<void*>(data), bytes) != FALSE;
#else
    (void)data;
    (void)bytes;
    return false;
#endif
}

void unlockPages(const void* data, std::size_t bytes) {
#ifdef _WIN32
    if (!data || bytes == 0) return;
    VirtualUnlock(const_cast<void*>(data), bytes);
#else
    (void)data;
    (void)bytes;
#endif
}

bool randomBytes(std::uint8_t* out, std::size_t len) {
    if (!out || len == 0) return false;
#ifdef _WIN32
    return BCryptGenRandom(nullptr, out, static_cast<ULONG>(len),
                           BCRYPT_USE_SYSTEM_PREFERRED_RNG) >= 0;
#else
    (void)out;
    (void)len;
    return false;
#endif
}

std::string randomHex(std::size_t bytes) {
    std::vector<std::uint8_t> buf(bytes);
    if (!randomBytes(buf.data(), buf.size())) {
        std::random_device device;
        for (std::uint8_t& byte : buf) byte = static_cast<std::uint8_t>(device());
    }
    return hexEncode(buf.data(), buf.size());
}

}  // namespace rshell

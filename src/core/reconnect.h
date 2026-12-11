// reconnect.h - 断线自动重连的退避策略
//
// 只放策略（要不要重试、隔多久、哪些错误不该重试），不碰界面和网络，
// 这样能被单元测试直接覆盖。
#pragma once

#include <string>

namespace rshell {

struct ReconnectPolicy {
    // 网络切换可能超过几秒；短退避后最多每 16 秒尝试一次。
    static constexpr int maxAttempts = 6;
    static constexpr int baseDelayMs = 1000;
    // SSH 那条还活着、只是 SFTP 子系统起不来：不按退避连撞，
    // 每 30 秒在同一个会话上重开一次，直到成功或用户断开。
    static constexpr int sftpRetryDelayMs = 30000;

    // attempt 从 0 开始：1 / 2 / 4 / 8 / 16 / 16 秒
    static int delayMs(int attempt) {
        if (attempt < 0) return baseDelayMs;
        if (attempt >= 4) return baseDelayMs << 4;
        return baseDelayMs << attempt;
    }

    static bool shouldRetry(int failedAttempts) { return failedAttempts < maxAttempts; }

    // 这些失败重试也没意义，而且继续撞只会更糟：直接停手交给用户。
    //   - 主机指纹/未知主机：可能是服务器被换掉，必须人确认
    //   - 认证失败：密码错/密钥不被接受，重试只会触发 fail2ban
    static bool retryableError(const std::string& error) {
        if (error.empty()) return true;
        static const char* const fatal[] = {
            "主机指纹", "未知主机", "指纹", "host key", "Host key",
            "认证失败", "authentication", "Authentication",
            "Permission denied", "权限", "私钥", "publickey",
        };
        for (const char* needle : fatal) {
            if (error.find(needle) != std::string::npos) return false;
        }
        return true;
    }
};

}  // namespace rshell

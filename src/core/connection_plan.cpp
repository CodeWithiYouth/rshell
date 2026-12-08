#include "connection_plan.h"

#include <algorithm>
#include <cstdlib>

#include "proxy.h"   // applySessionProxy
#include "secret.h"  // wipeString
#include "util.h"    // toUtf8

namespace rshell {

bool buildConnectionOptions(const Session& session, const std::wstring& password,
                            const std::wstring& keyPassphrase, ConnectionOptions& options,
                            std::string& error) {
    options.host = session.host;
    options.port = session.port > 0 ? session.port : 22;
    options.user = session.user;
    options.keyPath = session.keyPath;
    // toUtf8 会产生一份 UTF-8 明文，用完立刻抹掉（options 里那份由
    // ConnectionOptions 的析构函数负责）
    std::string utf8Password = toUtf8(password);
    options.password = utf8Password;
    wipeString(utf8Password);
    std::string utf8KeyPassphrase = toUtf8(keyPassphrase);
    options.keyPassphrase = utf8KeyPassphrase;
    wipeString(utf8KeyPassphrase);
    options.timeoutSec = 20;
    options.allowDefaultKeys = true;

    if (session.keepAliveSec > 0)
        options.keepAliveSec = std::clamp(session.keepAliveSec, 5, 3600);

    std::string proxyError;
    if (!applySessionProxy(options, session, proxyError)) {
        error = proxyError;
        return false;
    }

    if (options.user.empty()) {
        if (const char* env = std::getenv("USERNAME")) options.user = env;
    }
    return true;
}

std::string describeConnection(const ConnectionOptions& options, bool hasKeyPassphrase) {
    return "开始连接 " + options.user + "@" + options.host + ":" + std::to_string(options.port) +
           " key=" + options.keyPath +
           (options.password.empty() ? (hasKeyPassphrase ? " (使用私钥口令)" : " (无密码)")
                                     : " (使用密码)");
}

}  // namespace rshell

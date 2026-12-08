// connection_plan.h - 把会话配置和内存口令整理成一次连接要用的参数
//
// 主机/端口/用户/私钥、密码与私钥口令、超时、保活和代理都在这里落进
// ConnectionOptions；窗口、主机密钥对话框和线程启动仍是宿主的事。
#pragma once

#include <string>

#include "session_store.h"  // Session
#include "ssh_session.h"    // ConnectionOptions

namespace rshell {

// 代理无法解析时返回 false 并写 error；调用方必须中止连接，不能退回直连。
bool buildConnectionOptions(const Session& session, const std::wstring& password,
                            const std::wstring& keyPassphrase, ConnectionOptions& options,
                            std::string& error);

// 这次连接是什么：user@host:port、用哪把私钥、凭据走密码还是私钥口令。
// 日志里「开始连接 …」那一行就是它，排错时照着读。
std::string describeConnection(const ConnectionOptions& options, bool hasKeyPassphrase);

}  // namespace rshell

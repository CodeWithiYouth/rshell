// ui_secrets.h - 界面上「口令存在哪里、这次会不会存」的文案
//
// 口令只有一处持久化位置：密码保险库（vault.dat）。保险库没解锁时条目读不出来，
// 提示文字必须跟着解锁状态变，不能一律写成「已保存」——那是把用户没存的东西说成存了。
// 这一层只认保险库的解锁状态和文件在不在，不认 App：调用方把 vault 交进来。
#pragma once

#ifdef _WIN32

#include <string>

#include "credential_store.h"  // 条目名与读写删（条目本体在保险库里）
#include "session_store.h"     // Session：口令标记挂在会话上
#include "vault.h"             // Vault：解锁状态、defaultPath()

namespace rshell::secrets {

// 保险库此刻处在哪一档：DEK 已在内存里 / 有文件但还没解锁 / 连文件都还没有
enum class State { Unlocked, Locked, Absent };

State state(const Vault& vault);

// vault.dat 在不在。路径在进程生命周期内不会变，缓存一次：会话管理窗口每次重绘都会问
bool filePresent();

// 「已保存到 ___」里的 ___。锁定时读不出条目，只能靠文件在不在判断，
// 所以要顺带提醒「需要先解锁」，否则用户会以为密码丢了。
std::wstring location(const Vault& vault);

// 这一次操作实际会动到的后端：保险库没解锁时不会写任何地方。
std::wstring backend();

// 「记住」勾选框的文字，三档状态各说各的：存进去 / 连接时解锁 / 连接时新建
std::wstring rememberPasswordLabel(const Vault& vault);
std::wstring rememberKeyPassphraseLabel(const Vault& vault);

// ------------------------------------------------------------------ 会话挂的口令
//
// 一条会话最多挂三类口令，标记写在 Session 上，条目本体在保险库里。
// 会话被改名或改了连接信息时，条目要跟着动，否则保险库里全是孤儿、会话上的标记还
// 指着一条已经连不上的旧口令。
enum class Kind { Password, KeyPassphrase, ProxyPassword };

const wchar_t* label(Kind kind);  // 界面上的叫法：密码 / 私钥口令 / 代理密码

// 保险库里的条目名（同一个会话的三类口令各一条）
std::string entryTarget(const std::string& sessionName, Kind kind);

bool saved(const Session& session, Kind kind);            // Session 上「存过没有」那个标记
void setSaved(Session& session, Kind kind, bool value);   // 改的就是同一个标记

// syncAfterEdit() 的结果，四档说清到底发生了什么，调用方据此决定提示和日志
enum class Synced {
    Kept,          // 什么都没动，口令照旧
    Moved,         // 只改了名字：条目搬到了新名下
    Invalidated,   // 连接信息变了：旧口令不再适用，条目已删
    MoveFailed,    // 搬家没成功（保险库读不到写不进）：标记已复位，旧条目按 kind 决定留不留
};

// 编辑一条会话之后同步它挂的口令。判定：
//   - 连接信息变了 -> 作废。密码与私钥口令看主机/端口/用户/私钥文件，
//     代理口令看代理地址与用户名（代理清空也算变）
//   - 只改了名字 -> 把条目搬到新名下。搬不动时代理口令保留旧条目（宁可留孤儿也别丢口令），
//     密码与私钥口令则删掉旧条目，免得留下一个永远取不出来的条目
//   - 都没改 -> 照旧
Synced syncAfterEdit(const Session& old, Session& updated, Kind kind,
                     std::string* error = nullptr);

}  // namespace rshell::secrets

#endif  // _WIN32

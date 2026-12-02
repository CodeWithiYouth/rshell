// ui_secrets.h - 界面上「口令存在哪里、这次会不会存」的文案
//
// 口令只有一处持久化位置：密码保险库（vault.dat）。保险库没解锁时条目读不出来，
// 提示文字必须跟着解锁状态变，不能一律写成「已保存」——那是把用户没存的东西说成存了。
// 这一层只认保险库的解锁状态和文件在不在，不认 App：调用方把 vault 交进来。
#pragma once

#ifdef _WIN32

#include <string>

#include "vault.h"  // Vault：解锁状态、defaultPath()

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

}  // namespace rshell::secrets

#endif  // _WIN32

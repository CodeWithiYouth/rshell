// ui_secrets.cpp - 保险库状态的判定与界面文案（对外语义见 ui_secrets.h）
#include "ui_secrets.h"

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace rshell::secrets {

namespace {

// 只认「是个文件」：目录名撞上 vault.dat 不算有保险库
bool regularFile(const std::wstring& path) {
    const DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

// 三档状态只差括号里的动作，主语由调用方给：省掉一份重复的分支表
std::wstring rememberLabel(const std::wstring& subject, State state) {
    switch (state) {
        case State::Unlocked: return L"记住" + subject + L"（保存到密码保险库）";
        case State::Locked: return L"记住" + subject + L"（连接时解锁密码保险库）";
        default: return L"记住" + subject + L"（连接时创建密码保险库）";
    }
}

}  // namespace

State state(const Vault& vault) {
    if (vault.unlocked()) return State::Unlocked;
    return filePresent() ? State::Locked : State::Absent;
}

bool filePresent() {
    // 缓存一次：会话管理窗口每次重绘都要问「口令现在存在哪儿」，没必要每次重建路径
    static const std::wstring path = Vault::defaultPath();
    return regularFile(path);
}

std::wstring location(const Vault& vault) {
    switch (state(vault)) {
        case State::Unlocked: return L"密码保险库";
        case State::Locked: return L"密码保险库（已锁定，连接前需要先解锁）";
        default: return L"密码保险库（尚未创建）";
    }
}

std::wstring backend() { return L"密码保险库"; }

std::wstring rememberPasswordLabel(const Vault& vault) {
    return rememberLabel(L"密码", state(vault));
}

std::wstring rememberKeyPassphraseLabel(const Vault& vault) {
    return rememberLabel(L"私钥口令", state(vault));
}

}  // namespace rshell::secrets

#endif  // _WIN32

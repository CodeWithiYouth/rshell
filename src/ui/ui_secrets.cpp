// ui_secrets.cpp - 保险库状态的判定与界面文案（对外语义见 ui_secrets.h）
#include "ui_secrets.h"

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "secret.h"  // wipeString：搬口令时解密出来的那份明文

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

bool flag(const Session& session, Kind kind) {
    switch (kind) {
        case Kind::Password: return session.savePassword;
        case Kind::KeyPassphrase: return session.saveKeyPassphrase;
        default: return session.saveProxyPassword;
    }
}

void setFlag(Session& session, Kind kind, bool value) {
    switch (kind) {
        case Kind::Password: session.savePassword = value; break;
        case Kind::KeyPassphrase: session.saveKeyPassphrase = value; break;
        default: session.saveProxyPassword = value; break;
    }
}

// 这条口令换到新会话上还适用吗。密码和私钥口令绑连接四元组；代理口令绑代理本身。
bool stillApplies(const Session& old, const Session& updated, Kind kind) {
    if (kind == Kind::ProxyPassword)
        return !updated.proxyUrl.empty() && old.proxyUrl == updated.proxyUrl &&
               old.proxyUser == updated.proxyUser;
    return old.host == updated.host && old.port == updated.port && old.user == updated.user &&
           old.keyPath == updated.keyPath;
}

// 搬家失败时旧条目留不留：代理口令留（宁可留孤儿也别把用户的口令丢掉），
// 密码与私钥口令删（留着就是一条谁也取不出来的僵尸条目）。
bool dropsEntryOnFailedMove(Kind kind) { return kind != Kind::ProxyPassword; }

// 把一个会话名下的条目搬到另一个会话名下
bool moveEntry(const Session& from, const Session& to, Kind kind, std::string* error) {
    std::string value, why;
    const bool ok = loadCredential(entryTarget(from.name, kind), value, &why) &&
                    saveCredential(entryTarget(to.name, kind), value, &why);
    wipeString(value);  // 明文只活到写进保险库为止
    const bool deleteSource = ok || dropsEntryOnFailedMove(kind);
    if (deleteSource) deleteCredential(entryTarget(from.name, kind));
    if (!ok && error) *error = why;
    return ok;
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

const wchar_t* label(Kind kind) {
    switch (kind) {
        case Kind::Password: return L"密码";
        case Kind::KeyPassphrase: return L"私钥口令";
        default: return L"代理密码";
    }
}

std::string entryTarget(const std::string& sessionName, Kind kind) {
    switch (kind) {
        case Kind::Password: return credentialTarget(sessionName);
        case Kind::KeyPassphrase: return keyPassphraseTarget(sessionName);
        default: return proxyPasswordTarget(sessionName);
    }
}

bool saved(const Session& session, Kind kind) { return flag(session, kind); }

void setSaved(Session& session, Kind kind, bool value) { setFlag(session, kind, value); }

Synced syncAfterEdit(const Session& old, Session& updated, Kind kind, std::string* error) {
    if (!flag(old, kind)) {  // 本来就没存过：别把表单里带的标记当成存过
        setFlag(updated, kind, false);
        return Synced::Kept;
    }
    if (!stillApplies(old, updated, kind)) {
        deleteCredential(entryTarget(old.name, kind));
        setFlag(updated, kind, false);
        return Synced::Invalidated;
    }
    if (old.name != updated.name) {
        const bool moved = moveEntry(old, updated, kind, error);
        setFlag(updated, kind, moved);
        return moved ? Synced::Moved : Synced::MoveFailed;
    }
    setFlag(updated, kind, true);
    return Synced::Kept;
}

}  // namespace rshell::secrets

#endif  // _WIN32

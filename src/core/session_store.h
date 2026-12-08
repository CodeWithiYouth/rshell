// session_store.h - GUI 会话的持久化（~/.rshell/sessions.ini）
#pragma once

#include <string>
#include <vector>

namespace rshell {

struct Session {
    std::string name;    // 显示名，同时是配置段名
    std::string host;    // 主机名或 IP
    std::string user;
    std::string keyPath; // 可空：使用密码或默认密钥
    std::string note;
    int port = 22;
    // 密码本身不写进 sessions.ini：这里只是“已经保存过密码”的标记。
    // 真正的密码由 credential_store.cpp 交给密码保险库保管。
    bool savePassword = false;
    // 私钥口令同理：sessions.ini 只记标记，口令本体在密码保险库。
    bool saveKeyPassphrase = false;
    // 代理：URL 里不带密码（socks5://host:port 或 http://host:port），
    // 用户名可明文存；密码和 SSH 密码一样只放保险库
    std::string proxyUrl;
    std::string proxyUser;
    bool saveProxyPassword = false;
    // SSH 层保活间隔（秒），0 表示关闭；默认开启 30 秒
    int keepAliveSec = 30;
};

// 这条会话的标识：名\n主机\n端口\n用户。传输任务拿它认「是谁发起的」，
// 重传前要对一遍，免得把文件下到另一台机器上。
std::string sessionKey(const Session& session);

class SessionStore {
public:
    // path 为空时使用 ~/.rshell/sessions.ini（可用 RSHELL_SESSIONS 覆盖）
    static SessionStore load(const std::string& path = std::string());

    bool save() const;

    std::vector<Session>& sessions() { return sessions_; }
    const std::vector<Session>& sessions() const { return sessions_; }
    const std::string& path() const { return path_; }
    bool loaded() const { return loaded_; }

    void upsert(const Session& session);   // 按 name 覆盖或追加
    bool remove(const std::string& name);
    const Session* find(const std::string& name) const;

    // 首次使用时从 ~/.ssh/config 与 ~/.rshell/config 的 alias 生成初始列表
    void seedFromConfigIfEmpty();

private:
    std::string path_;
    std::vector<Session> sessions_;
    bool loaded_ = false;
};

}  // namespace rshell

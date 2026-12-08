// session_store.cpp
#include "session_store.h"

#include "config.h"
#include "ini.h"
#include "util.h"

namespace rshell {

namespace {

std::string defaultPath() { return settingsPath("RSHELL_SESSIONS", ".rshell/sessions.ini"); }

}  // namespace

std::string sessionKey(const Session& session) {
    return session.name + "\n" + session.host + "\n" + std::to_string(session.port) +
           "\n" + session.user;
}

SessionStore SessionStore::load(const std::string& path) {
    SessionStore store;
    store.path_ = path.empty() ? defaultPath() : path;

    const IniDoc doc = IniDoc::fromFile(store.path_);
    if (!doc.loaded()) return store;
    store.loaded_ = true;

    // 一个 [session:名字] 块 = 一条会话；第一个小节之前的 key=value 忽略
    Session current;
    int currentBlock = -1;
    bool inSession = false;
    auto flush = [&]() {
        if (!inSession) return;
        if (current.name.empty()) current.name = current.host;
        if (!current.name.empty() && !current.host.empty()) store.sessions_.push_back(current);
        current = Session();
    };

    for (const IniEntry& entry : doc.entries()) {
        if (entry.block != currentBlock) {
            flush();
            currentBlock = entry.block;
            inSession = startsWith(entry.section, "session:") || startsWith(entry.section, "session ");
            if (inSession) current.name = trim(entry.section.substr(8));
        }
        if (!inSession) continue;

        const std::string& key = entry.key;
        const std::string& value = entry.value;
        if (key == "host" || key == "hostname") {
            current.host = value;
        } else if (key == "user") {
            current.user = value;
        } else if (key == "port") {
            current.port = parseIntRange(value, 0, 1, 65535);
        } else if (key == "key" || key == "identityfile") {
            current.keyPath = expandPath(value);
        } else if (key == "note" || key == "comment") {
            current.note = value;
        } else if (key == "savepassword" || key == "save-password") {
            current.savePassword = parseBoolFlag(value, false);
        } else if (key == "keepalive" || key == "keep-alive") {
            current.keepAliveSec = parseIntRange(value, 0, 0, 86400);
        } else if (key == "proxy") {
            current.proxyUrl = value;
        } else if (key == "proxyuser" || key == "proxy-user") {
            current.proxyUser = value;
        } else if (key == "saveproxypassword" || key == "save-proxy-password") {
            current.saveProxyPassword = parseBoolFlag(value, false);
        } else if (key == "savekeypassphrase" || key == "save-key-passphrase") {
            current.saveKeyPassphrase = parseBoolFlag(value, false);
        }
    }
    flush();

    for (auto& s : store.sessions_) {
        if (s.port <= 0) s.port = 22;
        if (s.name.empty()) s.name = s.host;
    }
    return store;
}

bool SessionStore::save() const {
    IniWriter out;
    out.comment("rshell GUI 会话列表（可用 RSHELL_SESSIONS 指向其它文件）");
    for (const Session& s : sessions_) {
        out.blankLine();
        out.section("session:" + s.name);
        out.entry("host", s.host);
        out.number("port", s.port > 0 ? s.port : 22);
        if (!s.user.empty()) out.entry("user", s.user);
        if (!s.keyPath.empty()) out.entry("key", s.keyPath);
        if (!s.note.empty()) out.entry("note", s.note);
        // 只记标记：密码/私钥口令在密码保险库里，条目名 rshell/<会话名>
        if (s.savePassword) out.flag("savepassword", true);
        if (s.saveKeyPassphrase) out.flag("savekeypassphrase", true);
        // 总是写：0 表示用户明确关掉了，不能靠"缺省即开启"覆盖掉它
        out.number("keepalive", s.keepAliveSec > 0 ? s.keepAliveSec : 0);
        if (!s.proxyUrl.empty()) {
            out.entry("proxy", s.proxyUrl);
            if (!s.proxyUser.empty()) out.entry("proxyuser", s.proxyUser);
            if (s.saveProxyPassword) out.flag("saveproxypassword", true);
        }
    }
    return out.writeToFile(path_, nullptr);
}

void SessionStore::upsert(const Session& session) {
    for (Session& s : sessions_) {
        if (s.name == session.name) {
            s = session;
            return;
        }
    }
    sessions_.push_back(session);
}

bool SessionStore::remove(const std::string& name) {
    for (auto it = sessions_.begin(); it != sessions_.end(); ++it) {
        if (it->name == name) {
            sessions_.erase(it);
            return true;
        }
    }
    return false;
}

const Session* SessionStore::find(const std::string& name) const {
    for (const Session& s : sessions_) {
        if (s.name == name) return &s;
    }
    return nullptr;
}

void SessionStore::seedFromConfigIfEmpty() {
    if (!sessions_.empty()) return;

    // 1) ~/.ssh/config 中的 Host
    SshConfig sshConfig = SshConfig::load();
    for (const std::string& alias : sshConfig.hostNames()) {
        HostConfig hc;
        Session s;
        s.name = alias;
        if (sshConfig.lookup(alias, hc)) {
            s.host = hc.hostName.empty() ? alias : hc.hostName;
            s.user = hc.user;
            s.keyPath = hc.identityFile;
            s.port = hc.port > 0 ? hc.port : 22;
        } else {
            s.host = alias;
        }
        sessions_.push_back(s);
    }

    // 2) ~/.rshell/config 中的 [alias]
    RshellSettings settings = loadRshellSettings();
    for (const auto& kv : settings.aliases) {
        Session s;
        s.name = kv.first;
        s.host = kv.second.host;
        s.user = kv.second.user;
        s.keyPath = kv.second.key;
        s.port = kv.second.port > 0 ? kv.second.port : 22;
        if (s.host.empty()) continue;
        bool exists = false;
        for (const Session& existing : sessions_) {
            if (existing.name == s.name) {
                exists = true;
                break;
            }
        }
        if (!exists) sessions_.push_back(s);
    }
}

}  // namespace rshell

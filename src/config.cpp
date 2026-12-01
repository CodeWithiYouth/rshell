// config.cpp
#include "config.h"

#include <cctype>
#include <cstdlib>

#include "ini.h"
#include "util.h"

namespace rshell {

namespace {

std::vector<std::string> splitWords(const std::string& s) {
    std::vector<std::string> out;
    for (const std::string& word : splitFields(s)) out.push_back(unquoteValue(word));
    return out;
}

bool hostPatternMatches(const std::string& pattern, const std::string& alias) {
    return globMatch(toLower(pattern), toLower(alias));
}

}  // namespace

std::string rshellConfigPath() { return settingsPath(nullptr, ".rshell/config"); }

SshConfig SshConfig::load(const std::string& path) {
    SshConfig cfg;
    if (!path.empty()) {
        cfg.path_ = path;
    } else {
        cfg.path_ = settingsPath("RSHELL_SSH_CONFIG", ".ssh/config");
    }

    std::vector<std::string> rawLines;
    if (!readFileLines(cfg.path_, rawLines)) {
        log().debug("未找到 SSH 配置文件：" + cfg.path_);
        return cfg;
    }
    cfg.loaded_ = true;

    Block* current = &cfg.global_;
    for (const std::string& raw : rawLines) {
        std::string line = trim(stripInlineComment(raw));
        if (line.empty()) continue;

        const size_t sep = findFirstOf(line, " \t=");
        std::string key = toLower(sep == std::string::npos ? line : line.substr(0, sep));
        std::string value = sep == std::string::npos ? std::string() : trim(line.substr(sep + 1));

        if (key == "host") {
            cfg.blocks_.emplace_back();
            Block& block = cfg.blocks_.back();  // emplace_back 之后重新取引用
            block.patterns = splitWords(value);
            current = &block;
            continue;
        }
        if (key == "match") {
            // Match 条件块暂不支持，跳过其内容直到下一个 Host
            current = nullptr;
            continue;
        }
        if (!current) continue;

        if (key == "hostname") {
            current->values.hostName = unquoteValue(value);
        } else if (key == "user") {
            current->values.user = unquoteValue(value);
        } else if (key == "port") {
            const int port = parseIntRange(value, 0, 1, 65535);
            if (port > 0) current->values.port = port;
            else log().debug("忽略无效的 Port 配置：" + value);
        } else if (key == "identityfile") {
            current->values.identityFile = expandPath(unquoteValue(value));
        } else if (key == "include") {
            log().debug("忽略 Include 指令：" + value);
        }
    }
    return cfg;
}

bool SshConfig::lookup(const std::string& alias, HostConfig& out) const {
    HostConfig result;
    result.alias = alias;

    auto apply = [](HostConfig& dst, const HostConfig& src) {
        if (dst.hostName.empty()) dst.hostName = src.hostName;
        if (dst.user.empty()) dst.user = src.user;
        if (dst.identityFile.empty()) dst.identityFile = src.identityFile;
        if (dst.port == 0) dst.port = src.port;
    };

    bool matched = false;
    for (const Block& block : blocks_) {
        bool positive = false;
        bool negative = false;
        for (const std::string& pattern : block.patterns) {
            if (!pattern.empty() && pattern[0] == '!') {
                if (hostPatternMatches(pattern.substr(1), alias)) negative = true;
            } else if (hostPatternMatches(pattern, alias)) {
                positive = true;
            }
        }
        if (negative || !positive) continue;
        matched = true;
        apply(result, block.values);
    }

    // 全局段作为兜底：Host 段中的值优先，未设置的项才回落到全局段
    apply(result, global_.values);

    if (result.hostName.empty()) result.hostName = alias;
    out = result;
    return matched;
}

std::vector<std::string> SshConfig::hostNames() const {
    std::vector<std::string> names;
    for (const Block& block : blocks_) {
        for (const std::string& pattern : block.patterns) {
            if (pattern.empty() || pattern[0] == '!' || hasWildcard(pattern)) continue;
            bool dup = false;
            for (const std::string& existing : names) {
                if (existing == pattern) {
                    dup = true;
                    break;
                }
            }
            if (!dup) names.push_back(pattern);
        }
    }
    return names;
}

RshellSettings loadRshellSettings(const std::string& path) {
    RshellSettings settings;
    // 这份文件是 SSH 风格：key=value 后面可以跟 # 注释，值可以加引号
    const IniOptions dialect{/*inlineComments=*/true, /*unquoteValues=*/true};
    const IniDoc doc = IniDoc::fromFile(path.empty() ? rshellConfigPath() : path, dialect);

    for (const IniEntry& entry : doc.entries()) {
        const std::string& key = entry.key;
        const std::string& value = entry.value;
        if (value.empty()) continue;

        // 第一个小节之前的条目忽略：没有 [default] 就没有默认值，不猜
        if (entry.section == "default" || entry.section == "defaults") {
            if (key == "user") {
                settings.defaultUser = value;
            } else if (key == "key" || key == "identityfile") {
                settings.defaultKey = expandPath(value);
            } else if (key == "port") {
                settings.defaultPort = parseIntRange(value, settings.defaultPort, 1, 65535);
            } else if (key == "timeout") {
                settings.timeoutSec = parseIntRange(value, settings.timeoutSec, 1, 86400);
            } else if (key == "progress") {
                settings.progress = parseBoolFlag(value, false);
            } else if (key == "color") {
                settings.color = parseBoolFlag(value, false);
            } else if (key == "downloaddir") {
                settings.downloadDir = expandPath(value);
            }
            continue;
        }

        if (!startsWith(entry.section, "alias ") && !startsWith(entry.section, "alias:")) continue;
        const std::string aliasName = trim(entry.section.substr(6));
        if (aliasName.empty()) continue;
        RshellSettings::Alias& alias = settings.aliases[aliasName];
        if (key == "host" || key == "hostname") {
            alias.host = value;
        } else if (key == "user") {
            alias.user = value;
        } else if (key == "key" || key == "identityfile") {
            alias.key = expandPath(value);
        } else if (key == "port") {
            alias.port = parseIntRange(value, alias.port, 1, 65535);
        }
    }
    if (settings.timeoutSec <= 0) settings.timeoutSec = 20;
    return settings;
}

RemoteTarget parseRemoteTarget(const std::string& spec) {
    RemoteTarget target;
    std::string rest = trim(spec);
    if (rest.empty()) return target;

    size_t at = rest.find('@');
    if (at != std::string::npos && at > 0 && at + 1 < rest.size()) {
        target.user = rest.substr(0, at);
        rest = rest.substr(at + 1);
    }

    const bool looksLikePath =
        rest[0] == '/' || rest[0] == '~' || rest[0] == '.' || rest[0] == '\\';
    if (looksLikePath) {
        target.path = rest;
        target.hasPath = true;
        return target;
    }

    size_t colon = rest.find(':');
    if (colon != std::string::npos) {
        // 排除 Windows 盘符（C:\dir）以及 IPv6 字面量中的冒号
        const bool driveLetter =
            colon == 1 && std::isalpha(static_cast<unsigned char>(rest[0])) != 0;
        const bool ipv6 = rest.find("::") != std::string::npos || rest.find(']') != std::string::npos;
        if (!driveLetter && !ipv6) {
            target.host = rest.substr(0, colon);
            std::string path = rest.substr(colon + 1);
            if (!path.empty()) {
                target.path = path;
                target.hasPath = true;
            }
            return target;
        }
    }
    target.host = rest;
    return target;
}

unsigned int parseModeString(const std::string& text) {
    std::string s = trim(text);
    if (s.empty()) throw Error("权限字符串为空");
    unsigned int value = 0;
    for (char c : s) {
        if (c < '0' || c > '7')
            throw Error("无法解析权限值：" + text + "（请使用 0644 这样的八进制写法）");
        value = value * 8u + static_cast<unsigned int>(c - '0');
    }
    if (value > 07777) throw Error("权限值超出范围：" + text);
    return value;
}

}  // namespace rshell

// ini.cpp - 见 ini.h
#include "ini.h"

#include "util.h"

namespace rshell {

std::string stripInlineComment(std::string_view line) {
    bool inSingle = false;
    bool inDouble = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (c == '\'' && !inDouble) {
            inSingle = !inSingle;
        } else if (c == '"' && !inSingle) {
            inDouble = !inDouble;
        } else if (c == '#' && !inSingle && !inDouble) {
            return std::string(line.substr(0, i));
        }
    }
    return std::string(line);
}

std::string unquoteValue(std::string_view value) {
    if (value.size() >= 2 && ((value.front() == '"' && value.back() == '"') ||
                              (value.front() == '\'' && value.back() == '\''))) {
        return std::string(value.substr(1, value.size() - 2));
    }
    return std::string(value);
}

IniDoc IniDoc::fromFile(const std::string& utf8Path, const IniOptions& options) {
    IniDoc doc;
    // readFileLines 已经去掉 CRLF 里的 '\r'
    std::vector<std::string> rawLines;
    if (!readFileLines(utf8Path, rawLines)) return doc;
    doc.loaded_ = true;

    std::string section;
    int block = 0;
    for (const std::string& raw : rawLines) {
        std::string line = trim(options.inlineComments ? stripInlineComment(raw) : raw);
        if (line.empty() || line.front() == '#' || line.front() == ';') continue;

        if (line.front() == '[') {
            const std::size_t close = line.find(']');
            section = toLower(trim(line.substr(1, close == std::string::npos
                                                   ? std::string::npos
                                                   : close - 1)));
            ++block;
            continue;
        }

        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) continue;  // 没有 '=' 的行不是条目
        IniEntry entry;
        entry.section = section;
        entry.block = block;
        entry.key = toLower(trim(line.substr(0, eq)));
        std::string value = trim(line.substr(eq + 1));
        if (options.unquoteValues) value = unquoteValue(value);
        entry.value = std::move(value);
        doc.entries_.push_back(std::move(entry));
    }
    return doc;
}

const std::string* IniDoc::find(const std::string& section, const std::string& key) const {
    for (const IniEntry& entry : entries_) {
        if (entry.section == section && entry.key == key) return &entry.value;
    }
    return nullptr;
}

std::string iniSafeValue(std::string_view value) {
    std::string out;
    out.reserve(value.size());
    for (char c : value) {
        // 换行会把一条值变成两条，第二条会被当成新 key（甚至新小节）
        if (c == '\n' || c == '\r' || c == '\0') continue;
        out.push_back(c);
    }
    return trim(out);
}

std::string iniSafeSection(std::string_view name) {
    std::string out = iniSafeValue(name);
    // 方括号决定小节边界，出现在名字里会把后面的行全部划到错误的小节
    for (char& c : out) {
        if (c == '[' || c == ']') c = ' ';
    }
    return trim(out);
}

void IniWriter::comment(std::string_view text) {
    text_ += "# " + iniSafeValue(text) + "\n";
}

void IniWriter::section(std::string_view name) {
    text_ += "[" + iniSafeSection(name) + "]\n";
}

void IniWriter::entry(std::string_view key, std::string_view value) {
    text_ += iniSafeValue(key) + "=" + iniSafeValue(value) + "\n";
}

void IniWriter::flag(std::string_view key, bool value) { entry(key, value ? "1" : "0"); }

void IniWriter::number(std::string_view key, long long value) {
    entry(key, std::to_string(value));
}

void IniWriter::blankLine() { text_ += "\n"; }

bool IniWriter::writeToFile(const std::string& utf8Path, std::string* error) const {
    return writeFileAtomic(utf8ToPath(utf8Path), text_, error);
}

}  // namespace rshell

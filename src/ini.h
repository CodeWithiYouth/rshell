// ini.h - rshell 各份 ini 的同一套读法与写法
//
// sessions.ini（会话列表）、ai.ini（AI 配置）、ui.ini（界面布局）、
// ~/.rshell/config（CLI 别名）都是「[小节] + key=value」。以前四个文件各写一遍
// getline / 去 \r / 跳注释 / 找 '='，而且只有 config 那份会去引号和行内注释；
// 写的时候又都不处理值：会话备注里带一个换行，下一次解析就把备注后半截当成新条目。
//
// 这里只放「机制」（怎么读、怎么写、什么值不能写）；
// 「哪个 key 对应哪个字段」是各 store 自己的事，留在各自文件里。
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace rshell {

// 两种方言的差别只在注释和引号，其余完全一样。
struct IniOptions {
    // ~/.rshell/config 走 SSH 风格：key=value 后面可以跟 # 注释，值可以加引号。
    // rshell 自己的 ini 不这么写 —— 会话备注里的 # 是内容，当注释切掉就丢字了。
    bool inlineComments = false;
    bool unquoteValues = false;
};

struct IniEntry {
    std::string section;  // "[session:web]" -> "session:web"；第一个小节之前为空
    std::string key;      // 已 trim + 转小写
    std::string value;    // 已 trim（按方言去引号 / 去行内注释）
    // 第几个 "[小节]" 块（每遇到一行 [x] 就 +1，小节之前为 0）。
    // 同名小节出现两次时，section 分不开它们，块号能分开 —— 会话列表靠这个
    // 把两个 [session:web] 当成两条会话，而不是合并成一条。
    int block = 0;
};

// 容错读取：文件不存在不算错误（loaded() 为 false，条目为空，调用方按默认值走）；
// 看不懂的行直接跳过，不中断整个文件。
class IniDoc {
public:
    static IniDoc fromFile(const std::string& utf8Path, const IniOptions& options = {});

    bool loaded() const { return loaded_; }
    const std::vector<IniEntry>& entries() const { return entries_; }
    // 第一个 (section,key) 匹配的值；找不到返回 nullptr
    const std::string* find(const std::string& section, const std::string& key) const;

private:
    bool loaded_ = false;
    std::vector<IniEntry> entries_;
};

// SSH 风格 config 与 ini 共用的两个小工具（config.cpp 也用它，不再自己写一份）
std::string stripInlineComment(std::string_view line);
std::string unquoteValue(std::string_view value);

// ini 是单行格式：带换行的值读不回来，带方括号的小节名会把后面的行
// 全部划到错误的小节。写之前一律清掉，比发明一套转义更不容易出错。
std::string iniSafeValue(std::string_view value);
std::string iniSafeSection(std::string_view name);

// 先在内存里拼好整份内容，再一次性原子替换（util::writeFileAtomic）：
// 写一半时掉电或磁盘满，不会把原来还能用的配置毁掉。
class IniWriter {
public:
    void comment(std::string_view text);
    void section(std::string_view name);
    void entry(std::string_view key, std::string_view value);  // 值经 iniSafeValue
    void flag(std::string_view key, bool value);               // 写 1 / 0
    void number(std::string_view key, long long value);
    void blankLine();

    std::string toString() const { return text_; }
    bool writeToFile(const std::string& utf8Path, std::string* error) const;

private:
    std::string text_;
};

}  // namespace rshell

// ai_json.h - AI 功能用的极简 JSON：解析 + 序列化，不引入第三方库
//
// 只覆盖 OpenAI 请求/响应需要的子集：对象、数组、字符串、数字、布尔、null。
// 不做原地修改、不做流式解析；体积与可读性优先，错误信息带字节偏移。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rshell::ai {

class Json {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    Json() = default;

    static Json null() { return Json(); }
    static Json boolean(bool value);
    static Json number(double value);
    static Json string(std::string value);
    static Json array();
    static Json object();

    Type type() const { return type_; }
    bool isNull() const { return type_ == Type::Null; }
    bool isBool() const { return type_ == Type::Bool; }
    bool isNumber() const { return type_ == Type::Number; }
    bool isString() const { return type_ == Type::String; }
    bool isArray() const { return type_ == Type::Array; }
    bool isObject() const { return type_ == Type::Object; }

    bool asBool(bool fallback = false) const;
    double asNumber(double fallback = 0) const;
    int asInt(int fallback = 0) const;
    // 类型不符时返回空串（引用指向静态对象，可安全返回）
    const std::string& asString() const;

    const std::vector<Json>& items() const { return arr_; }
    const std::vector<std::pair<std::string, Json>>& members() const { return obj_; }

    // 对象取值：不存在返回 nullptr
    const Json* find(std::string_view key) const;

    // ------------------------------------------------------------ 按 key 取值
    //
    // 各家 provider 的字段时有时无、同名还可能不同型（reasoning_content / reasoning、
    // data / models）。手写一遍是「find + 判空 + 判类型 + 取值」四步，二十多处各写一遍，
    // 漏掉判类型那一步就会把 null 当成空串。这里统一成「类型不对就当没有这个字段」，
    // 调用方只决定「没有时怎么办」。
    // 要区分「字段不存在」和「字段是空串」时用返回指针的版本；只关心值时用带 fallback 的版本。

    // 字符串：不存在或不是字符串时返回 nullptr（指向本对象内部，随本对象一起失效）
    const std::string* optString(std::string_view key) const {
        const Json* value = find(key);
        return value && value->isString() ? &value->asString() : nullptr;
    }
    // 同上，但要的是值本身：取不到（含类型不符）就是 fallback
    std::string optStringOr(std::string_view key, std::string_view fallback = {}) const {
        const std::string* value = optString(key);
        return value ? *value : std::string(fallback);
    }

    int optInt(std::string_view key, int fallback = 0) const {
        const Json* value = find(key);
        return value && value->isNumber() ? value->asInt(fallback) : fallback;
    }
    // created/updated 这类 Unix 时间戳：用 int 存会在 2038 年后截断
    std::int64_t optInt64(std::string_view key, std::int64_t fallback = 0) const {
        const Json* value = find(key);
        return value && value->isNumber() ? static_cast<std::int64_t>(value->asNumber()) : fallback;
    }
    double optNumber(std::string_view key, double fallback = 0) const {
        const Json* value = find(key);
        return value && value->isNumber() ? value->asNumber(fallback) : fallback;
    }
    bool optBool(std::string_view key, bool fallback = false) const {
        const Json* value = find(key);
        return value && value->isBool() ? value->asBool(fallback) : fallback;
    }

    // 数组：不存在或不是数组时返回 nullptr，拿到就能直接 range-for
    const std::vector<Json>* optArray(std::string_view key) const {
        const Json* value = find(key);
        return value && value->isArray() ? &value->items() : nullptr;
    }
    // 对象：不存在或不是对象时返回 nullptr
    const Json* optObject(std::string_view key) const {
        const Json* value = find(key);
        return value && value->isObject() ? value : nullptr;
    }
    // 字符串数组：不是数组时返回空 vector；数组里的非字符串与空串跳过
    std::vector<std::string> optStringArray(std::string_view key) const {
        std::vector<std::string> out;
        const std::vector<Json>* items = optArray(key);
        if (!items) return out;
        for (const Json& item : *items)
            if (item.isString() && !item.asString().empty()) out.push_back(item.asString());
        return out;
    }
    // 对象写入：不存在则插入；已存在则覆盖
    Json& operator[](std::string key);
    // 数组追加
    Json& push(Json value);

    std::size_t size() const;
    bool empty() const;

    // indent < 0 时输出紧凑格式；>= 0 时按该缩进宽度换行（调试用）
    std::string dump(int indent = -1) const;

    // 解析失败时 out 保持不变；error 非空时写入原因（含偏移）
    static bool parse(std::string_view text, Json& out, std::string* error = nullptr);

private:
    void dumpTo(std::string& out, int indent, int depth) const;

    Type type_ = Type::Null;
    bool bool_ = false;
    double num_ = 0.0;
    std::string str_;
    std::vector<Json> arr_;
    std::vector<std::pair<std::string, Json>> obj_;
};

// 按 JSON 规则转义并写出带引号的字符串（不含首尾控制字符）
void dumpString(std::string& out, std::string_view text);

}  // namespace rshell::ai

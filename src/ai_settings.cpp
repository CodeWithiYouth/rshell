// ai_settings.cpp
#include "ai_settings.h"

#include "ini.h"
#include "util.h"
#include "vault.h"

namespace rshell::ai {

namespace {

// 各开关的默认值都写在调用处：ai.ini 里没写的项一律用默认值，不猜
constexpr int kMaxStepsLimit = 10000;

}  // namespace

const std::vector<AiProviderPreset>& aiProviderPresets() {
    // 地址与模型列表端点均按各家官方文档（2026-10 核对，均可匿名 GET /models）
    static const std::vector<AiProviderPreset> presets = {
        {"opencode-go", "OpenCode Go", "https://opencode.ai/inference/go/openai/v1",
         "https://opencode.ai/inference/go/v1/models", true},
        {"commandcode", "Command Code", "https://api.commandcode.ai/provider/v1",
         "https://api.commandcode.ai/provider/v1/models", false},
        {"cline", "Cline", "https://api.cline.bot/api/v1",
         "https://api.cline.bot/api/v1/models", false},
    };
    return presets;
}

const AiProviderPreset* findAiProvider(const std::string& id) {
    if (id.empty()) return nullptr;
    for (const AiProviderPreset& preset : aiProviderPresets())
        if (preset.id == id) return &preset;
    return nullptr;
}

std::string aiConfigPath() { return settingsPath("RSHELL_AI_CONFIG", ".rshell/ai.ini"); }

AiSettings loadAiSettings(const std::string& path) {
    AiSettings settings;
    const IniDoc doc = IniDoc::fromFile(path.empty() ? aiConfigPath() : path);

    for (const IniEntry& entry : doc.entries()) {
        const std::string& key = entry.key;
        const std::string& value = entry.value;
        if (key == "provider") {
            settings.provider = value;
        } else if (key == "base_url" || key == "baseurl") {
            if (!value.empty()) settings.baseUrl = value;
        } else if (key == "model") {
            if (!value.empty()) settings.model = value;
        } else if (key == "redact_secrets" || key == "redact") {
            settings.redactSecrets = parseBoolFlag(value, true);
        } else if (key == "auto_approve" || key == "autoapprove") {
            settings.autoApprove = parseBoolFlag(value, true);
        } else if (key == "max_steps" || key == "maxsteps") {
            settings.maxSteps = parseIntRange(value, settings.maxSteps, 1, kMaxStepsLimit);
        } else if (key == "limit_steps") {
            settings.limitSteps = parseBoolFlag(value, true);
        } else if (key == "search_provider" || key == "searchprovider") {
            if (value == "tinyfish" || value == "exa") settings.searchProvider = value;
        } else if (key == "save_sessions" || key == "savesessions") {
            // 默认开：只有明确写成 0/false/no 才关
            settings.saveSessions = parseBoolFlag(value, true);
        }
    }
    return settings;
}

bool saveAiSettings(const AiSettings& settings, std::string* error, const std::string& path) {
    IniWriter out;
    // 不写 API Key：它只存在保险库里
    out.comment("rshell AI 配置（API Key 保存在主密码保险库，不在此文件）");
    out.entry("provider", settings.provider);
    out.entry("base_url", settings.baseUrl);
    out.entry("model", settings.model);
    out.flag("redact_secrets", settings.redactSecrets);
    out.flag("auto_approve", settings.autoApprove);
    out.flag("save_sessions", settings.saveSessions);
    out.entry("search_provider", settings.searchProvider);
    out.number("max_steps", settings.maxSteps);
    out.flag("limit_steps", settings.limitSteps);
    return out.writeToFile(path.empty() ? aiConfigPath() : path, error);
}

std::string aiModelsUrl(const AiSettings& settings) {
    if (const AiProviderPreset* preset = findAiProvider(settings.provider))
        if (!preset->modelsUrl.empty()) return preset->modelsUrl;
    std::string base = settings.baseUrl;
    while (!base.empty() && base.back() == '/') base.pop_back();
    return base + "/models";
}

bool loadApiKey(Vault& vault, std::string& out) {
    if (!vault.unlocked()) return false;
    if (!vault.has(kApiKeyEntry)) return false;
    return vault.get(kApiKeyEntry, out) && !out.empty();
}

bool saveApiKey(Vault& vault, const std::string& key, std::string* error) {
    if (!vault.unlocked()) {
        if (error) *error = "保险库未解锁，无法保存 API Key";
        return false;
    }
    if (key.empty()) {
        if (error) *error = "API Key 为空";
        return false;
    }
    vault.set(kApiKeyEntry, key);
    return true;
}

// 搜索 Key 与模型 Key 同源：都只放在保险库里，不写 ini；按后端分开存，
// 这样在 TinyFish / Exa 之间来回切不用重新填。
std::string searchKeyEntry(const std::string& provider) {
    return std::string("ai.searchApiKey.") + (provider.empty() ? "none" : provider);
}

bool loadSearchKey(Vault& vault, const std::string& provider, std::string& out) {
    if (provider.empty() || !vault.unlocked()) return false;
    const std::string entry = searchKeyEntry(provider);
    if (!vault.has(entry)) return false;
    return vault.get(entry, out) && !out.empty();
}

bool saveSearchKey(Vault& vault, const std::string& provider, const std::string& key,
                   std::string* error) {
    if (provider.empty()) {
        if (error) *error = "没有选择搜索服务商";
        return false;
    }
    if (!vault.unlocked()) {
        if (error) *error = "保险库未解锁，无法保存搜索 Key";
        return false;
    }
    if (key.empty()) {
        if (error) *error = "搜索 Key 为空";
        return false;
    }
    vault.set(searchKeyEntry(provider), key);
    return true;
}

}  // namespace ai

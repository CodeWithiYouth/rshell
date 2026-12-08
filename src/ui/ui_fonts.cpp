// ui_fonts.cpp - 见 ui_fonts.h
#include "ui_fonts.h"

#ifdef _WIN32

#include <cwchar>
#include <unordered_map>
#include <utility>
#include <vector>

#include "ui_gdi.h"      // textHeight
#include "ui_metrics.h"  // dp()

namespace rshell::ui {

namespace {

// 枚举回调：只要命中一次就够
int CALLBACK foundFontProc(const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM lParam) {
    *reinterpret_cast<int*>(lParam) = 1;
    return 0;
}

FontSet g_set;
std::vector<HFONT> g_fallback;
std::vector<HFONT> g_fallbackBold;
std::vector<std::wstring> g_fallbackNames;  // 与上面两条链一一对应（emoji 特判用）
std::unordered_map<std::uint32_t, HFONT> g_glyphCache;
// 各字体的 cmap 覆盖区间（含端点），用于判定「这个字体有没有该字的字形」
std::unordered_map<HFONT, std::vector<std::pair<char32_t, char32_t>>> g_glyphRanges;

// 字体没装就返回 nullptr：CreateFontIndirect 会静默换成别的字体。
HFONT createChecked(HWND probe, int pixelSize, int weight, const wchar_t* face) {
    HDC dc = GetDC(probe);
    const bool available = faceAvailable(dc, face);
    ReleaseDC(probe, dc);
    return available ? makeFont(pixelSize, weight, face) : nullptr;
}

bool hasGlyph(HDC dc, HFONT font, char32_t ch) {
    if (!font || ch > 0xFFFF) return false;  // 补充平面字符走 emoji 特判
    auto cached = g_glyphRanges.find(font);
    if (cached == g_glyphRanges.end()) {
        std::vector<std::pair<char32_t, char32_t>> ranges;
        HGDIOBJ old = SelectObject(dc, font);
        const UINT size = GetFontUnicodeRanges(dc, nullptr);
        if (size > 0) {
            std::vector<std::uint8_t> buf(size);
            auto* set = reinterpret_cast<GLYPHSET*>(buf.data());
            if (GetFontUnicodeRanges(dc, set) > 0) {
                for (DWORD i = 0; i < set->cRanges; ++i) {
                    const char32_t lo = set->ranges[i].wcLow;
                    ranges.emplace_back(lo, lo + set->ranges[i].cGlyphs - 1);
                }
            }
        }
        SelectObject(dc, old);
        cached = g_glyphRanges.emplace(font, std::move(ranges)).first;
    }
    for (const auto& range : cached->second) {
        if (ch >= range.first && ch <= range.second) return true;
    }
    return false;
}

}  // namespace

HFONT makeFont(int pixelSize, int weight, const wchar_t* face, bool mono) {
    LOGFONTW lf{};
    lf.lfHeight = -pixelSize;
    lf.lfWeight = weight;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    lf.lfPitchAndFamily = mono ? (FIXED_PITCH | FF_MODERN) : (DEFAULT_PITCH | FF_DONTCARE);
    wcscpy_s(lf.lfFaceName, face);
    return CreateFontIndirectW(&lf);
}

HFONT cloneFont(HFONT base, double scale, int weight, bool italic) {
    if (!base) return nullptr;
    LOGFONTW lf{};
    if (!GetObjectW(base, sizeof(lf), &lf)) return nullptr;
    // lfHeight 为负时是字符高度，乘正数不会改变符号
    lf.lfHeight = static_cast<LONG>(lf.lfHeight * scale);
    if (weight >= 0) lf.lfWeight = weight;
    if (italic) lf.lfItalic = TRUE;
    return CreateFontIndirectW(&lf);
}

bool faceAvailable(HDC dc, const wchar_t* face) {
    LOGFONTW filter{};
    filter.lfCharSet = DEFAULT_CHARSET;
    wcscpy_s(filter.lfFaceName, face);
    int found = 0;
    EnumFontFamiliesExW(dc, &filter, foundFontProc, reinterpret_cast<LPARAM>(&found), 0);
    return found != 0;
}

void releaseFonts() {
    auto drop = [](HFONT& font) {
        if (font) DeleteObject(font);
        font = nullptr;
    };
    drop(g_set.mono);
    drop(g_set.monoBold);
    drop(g_set.ui);
    drop(g_set.uiBold);
    drop(g_set.title);
    drop(g_set.tiny);
    for (HFONT font : g_fallback) if (font) DeleteObject(font);
    for (HFONT font : g_fallbackBold) if (font) DeleteObject(font);
    g_fallback.clear();
    g_fallbackBold.clear();
    g_fallbackNames.clear();
    g_glyphCache.clear();
    g_glyphRanges.clear();
}

FontSet createFontSet(HWND probe, int fontSize, FontMetrics& metrics) {
    releaseFonts();

    // 终端主字体：Consolas，固定字宽（列对齐靠它）
    g_set.mono = makeFont(dp(fontSize), FW_NORMAL, L"Consolas", true);
    g_set.monoBold = makeFont(dp(fontSize), FW_BOLD, L"Consolas", true);

    // 回退字体链：符号 → emoji → 中日韩。Consolas 缺 ❯▶⏵ 之类的 dingbat，
    // 缺字形时若仍用主字体绘制，GDI 只会画 .notdef 方框（看起来像“？”）。
    static const wchar_t* kFallbacks[] = {
        L"Segoe UI Symbol", L"Segoe UI Emoji", L"Microsoft YaHei", L"MS Gothic", L"SimSun"};
    for (const wchar_t* face : kFallbacks) {
        g_fallback.push_back(createChecked(probe, dp(fontSize), FW_NORMAL, face));
        g_fallbackBold.push_back(createChecked(probe, dp(fontSize), FW_BOLD, face));
        g_fallbackNames.emplace_back(face);
    }

    // 界面字体：Segoe UI（中文自动落到系统字体链接的雅黑），
    // 另外两份用于标题与次级说明，避免所有文字一个粗细没有层次。
    g_set.ui = makeFont(dp(13), FW_NORMAL, L"Segoe UI");
    g_set.uiBold = makeFont(dp(13), FW_SEMIBOLD, L"Segoe UI");
    g_set.title = makeFont(dp(14), FW_SEMIBOLD, L"Segoe UI");
    g_set.tiny = makeFont(dp(11), FW_NORMAL, L"Segoe UI");

    HDC dc = GetDC(probe);
    HGDIOBJ old = SelectObject(dc, g_set.mono);
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    metrics.cellH = tm.tmHeight > 0 ? tm.tmHeight : fontSize + 4;
    metrics.ascent = tm.tmAscent;
    SIZE sz{};
    GetTextExtentPoint32W(dc, L"M", 1, &sz);
    metrics.cellW = sz.cx > 0 ? sz.cx : fontSize / 2;

    // 界面字体的行高：对话框里的单行输入框用它算垂直居中位置
    metrics.uiTextH = textHeight(dc, g_set.ui, dp(16));

    SelectObject(dc, old);
    ReleaseDC(probe, dc);
    return g_set;
}

HFONT fontForChar(HDC dc, char32_t ch, bool bold) {
    if (ch < 0x80) return bold ? g_set.monoBold : g_set.mono;
    const std::uint32_t key = static_cast<std::uint32_t>(ch) | (bold ? 0x80000000u : 0u);
    auto it = g_glyphCache.find(key);
    if (it != g_glyphCache.end()) return it->second;

    HFONT primary = bold ? g_set.monoBold : g_set.mono;
    const std::vector<HFONT>& chain = bold ? g_fallbackBold : g_fallback;
    HFONT chosen = nullptr;

    if (ch <= 0xFFFF) {
        if (hasGlyph(dc, primary, ch)) chosen = primary;
        for (std::size_t i = 0; !chosen && i < chain.size(); ++i) {
            if (chain[i] && hasGlyph(dc, chain[i], ch)) chosen = chain[i];
        }
    } else {
        // 补充平面（emoji）：GetGlyphIndicesW 测不到，按字体职责挑选
        for (std::size_t i = 0; i < chain.size() && i < g_fallbackNames.size() && !chosen; ++i) {
            if (chain[i] && g_fallbackNames[i].find(L"Emoji") != std::wstring::npos) {
                chosen = chain[i];
            }
        }
    }
    if (!chosen) chosen = primary;  // 都没字形时保留主字体（画出 .notdef，便于暴露缺字）

    g_glyphCache[key] = chosen;
    return chosen;
}

std::wstring faceOfFont(HDC dc, HFONT font) {
    if (!font) return L"<null>";
    HGDIOBJ old = SelectObject(dc, font);
    wchar_t name[LF_FACESIZE] = {0};
    GetTextFaceW(dc, LF_FACESIZE, name);
    SelectObject(dc, old);
    return name;
}

}  // namespace rshell::ui

#endif  // _WIN32

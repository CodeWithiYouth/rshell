// ui_fonts.cpp - 见 ui_fonts.h
#include "ui_fonts.h"

#ifdef _WIN32

#include <cwchar>

namespace rshell::ui {

namespace {

// 枚举回调：只要命中一次就够
int CALLBACK foundFontProc(const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM lParam) {
    *reinterpret_cast<int*>(lParam) = 1;
    return 0;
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

}  // namespace rshell::ui

#endif  // _WIN32

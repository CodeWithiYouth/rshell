// win32_floor.cpp - 参照底噪：一个最小 Win32 窗口进程自报各阶段的 private commit
//
// 用来回答「rshell-gui 空闲 36 MB 里，有多少是 Win32 进程本身的底噪」。
// 每个阶段都用 GetProcessMemoryInfo 自报，不需要外部采样。
//
//   rshell_win32_floor.exe [width] [height]
//   RSHELL_FLOOR_BACKEND=gdi|gdiplus|d2d  选渲染后端，量它的初始化与绘制占用
//   RSHELL_FLOOR_POPUP=1 改用无边框窗口，用来区分开销是否来自非客户区
//   RSHELL_FLOOR_MON2=1  第二个窗口放到显示器 2

#include <windows.h>
#include <psapi.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>

// gdiplus.h 依赖 objidl.h，windows.h 在 WIN32_LEAN_AND_MEAN 下不带它
#include <objidl.h>
#include <ole2.h>
#include <gdiplus.h>

#include <d2d1.h>
#include <d2d1helper.h>
#include <dwrite.h>
#include <wrl/client.h>

namespace {

struct Snapshot {
    std::size_t working = 0;
    std::size_t privateBytes = 0;
};

Snapshot snap() {
    PROCESS_MEMORY_COUNTERS_EX counters{};
    counters.cb = sizeof(counters);
    if (!GetProcessMemoryInfo(GetCurrentProcess(),
                              reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                              sizeof(counters))) return {};
    return {counters.WorkingSetSize, counters.PrivateUsage};
}

long long diff(std::size_t from, std::size_t to) {
    return static_cast<long long>(to) - static_cast<long long>(from);
}

void report(const char* label, Snapshot before, Snapshot now) {
    std::printf("%-34s | private %7.2f MB (%+8.2f) | working %7.2f MB (%+8.2f)\n", label,
                now.privateBytes / 1048576.0, diff(before.privateBytes, now.privateBytes) / 1048576.0,
                now.working / 1048576.0, diff(before.working, now.working) / 1048576.0);
}

LRESULT CALLBACK guardProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    return DefWindowProcW(window, message, wParam, lParam);
}

// 三个渲染后端，用来回答「GDI+ 是不是占用最低的 UI」。
// 每个后端跑同一份工作量，各自从干净进程起测，避免 CRT 堆复用串味。
enum class Backend { Gdi, GdiPlus, D2d };

Backend pickBackend() {
    const char* value = getenv("RSHELL_FLOOR_BACKEND");
    if (value != nullptr) {
        if (std::strcmp(value, "gdiplus") == 0) return Backend::GdiPlus;
        if (std::strcmp(value, "d2d") == 0) return Backend::D2d;
    }
    return Backend::Gdi;
}

const char* backendName(Backend backend) {
    switch (backend) {
        case Backend::GdiPlus: return "gdiplus";
        case Backend::D2d: return "d2d+dwrite";
        default: return "gdi";
    }
}

// 统一工作量：200 条 8 点折线 + 200 个填充四边形 + 200 次定长文本
constexpr int kStrokeCount = 200;
constexpr int kFillCount = 200;
constexpr int kTextCount = 200;
constexpr int kPointCount = 8;
const wchar_t* kSampleText = L"rshell 终端输出与 AI 面板的混排文本样本";

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR commandLine, int) {
    // 尺寸从命令行取，用来验证 ShowWindow 的开销是否随窗口大小变化
    int width = 1120;
    int height = 720;
    {
        std::wstring arguments = commandLine ? commandLine : L"";
        std::vector<std::wstring> parts;
        std::size_t cursor = 0;
        while (cursor < arguments.size()) {
            const std::size_t space = arguments.find(L' ', cursor);
            parts.push_back(arguments.substr(cursor, space == std::wstring::npos
                                                       ? std::wstring::npos : space - cursor));
            if (space == std::wstring::npos) break;
            cursor = space + 1;
        }
        if (parts.size() >= 2) {
            width = std::stoi(parts[0]);
            height = std::stoi(parts[1]);
        }
    }
    const std::string label = "size " + std::to_string(width) + "x" + std::to_string(height)
                             + (getenv("RSHELL_FLOOR_POPUP") != nullptr ? " popup" : " overlapped");
    // 管道下 stdout 全缓冲，崩溃会丢掉全部输出
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("== %s ==\n", label.c_str());

    const Snapshot start = snap();
    report("阶段 0：进程启动后", start, start);

    const Backend backend = pickBackend();
    std::printf("== backend %s ==\n", backendName(backend));

    // 阶段 1：后端初始化
    Gdiplus::GdiplusStartupInput gdiplusInput;
    ULONG_PTR gdiplusToken = 0;
    Microsoft::WRL::ComPtr<ID2D1Factory> d2dFactory;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwriteFactory;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> textFormat;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> renderTarget;

    if (backend == Backend::GdiPlus) {
        Gdiplus::GdiplusStartup(&gdiplusToken, &gdiplusInput, nullptr);
    } else if (backend == Backend::D2d) {
        void* factoryOut = nullptr;
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory),
                          nullptr, &factoryOut);
        d2dFactory.Attach(static_cast<ID2D1Factory*>(factoryOut));
        IUnknown* writeOut = nullptr;
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &writeOut);
        dwriteFactory.Attach(static_cast<IDWriteFactory*>(writeOut));
    }
    const Snapshot afterInit = snap();
    report("阶段 1：后端初始化", start, afterInit);

    // 阶段 2：字体与字形资源
    HFONT font = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    Gdiplus::FontFamily* family = nullptr;
    Gdiplus::Font* gdiplusFont = nullptr;
    if (backend == Backend::GdiPlus) {
        family = new Gdiplus::FontFamily(L"Segoe UI");
        gdiplusFont = new Gdiplus::Font(family, 16.0f, Gdiplus::FontStyleRegular,
                                        Gdiplus::UnitPixel);
    } else if (backend == Backend::D2d) {
        dwriteFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                        16.0f, L"en-us", textFormat.GetAddressOf());
    }
    const Snapshot afterFont = snap();
    report("阶段 2：字体与字形资源", afterInit, afterFont);

    WNDCLASSW windowClass{};
    windowClass.lpfnWndProc = guardProc;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = L"rshellWin32Floor";
    RegisterClassW(&windowClass);
    const Snapshot afterClass = snap();
    report("阶段 3a：RegisterClassW", afterFont, afterClass);

    // RSHELL_FLOOR_POPUP=1 时用无边框窗口，判断这笔开销是否来自非客户区/DWM 边框
    const DWORD style = (getenv("RSHELL_FLOOR_POPUP") != nullptr)
                            ? (WS_POPUP | WS_VISIBLE)
                            : WS_OVERLAPPEDWINDOW;
    HWND window = CreateWindowExW(0, windowClass.lpszClassName, L"floor",
                                  style, CW_USEDEFAULT, CW_USEDEFAULT,
                                  width, height, nullptr, nullptr, instance, nullptr);
    const Snapshot afterCreate = snap();
    report("阶段 3b：CreateWindowExW（未显示）", afterClass, afterCreate);

    ShowWindow(window, SW_HIDE);
    const Snapshot afterHide = snap();
    report("阶段 3c：ShowWindow(SW_HIDE)", afterCreate, afterHide);

    ShowWindow(window, SW_SHOWNORMAL);
    const Snapshot afterShow = snap();
    report("阶段 3d：ShowWindow(SW_SHOWNORMAL)", afterHide, afterShow);

    UpdateWindow(window);
    const Snapshot afterUpdate = snap();
    report("阶段 3e：UpdateWindow（首次 WM_PAINT）", afterShow, afterUpdate);

    // 第二个窗口：判断这笔开销是一次性的还是每个窗口都要付。
    // RSHELL_FLOOR_MON2=1 时把它放到第二块显示器上，看开销是否按显示器翻倍。
    const bool secondOnMonitor2 = getenv("RSHELL_FLOOR_MON2") != nullptr;
    HWND second = CreateWindowExW(0, windowClass.lpszClassName, L"floor2",
                                  WS_OVERLAPPEDWINDOW, secondOnMonitor2 ? 3900 : CW_USEDEFAULT,
                                  CW_USEDEFAULT, width, height,
                                  nullptr, nullptr, instance, nullptr);
    ShowWindow(second, SW_SHOWNORMAL);
    const Snapshot afterSecond = snap();
    report(secondOnMonitor2 ? "阶段 3f：第二个窗口（显示器 2）"
                            : "阶段 3f：第二个窗口（显示器 1）",
           afterUpdate, afterSecond);

    HDC screen = GetDC(window);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, width, height);
    HDC memory = CreateCompatibleDC(screen);
    SelectObject(memory, bitmap);
    const Snapshot afterBitmap = snap();
    const std::string bitmapLabel = "阶段 4：双缓冲位图 " + label;
    report(bitmapLabel.c_str(), afterUpdate, afterBitmap);
    DeleteObject(bitmap);
    DeleteDC(memory);

    const Snapshot beforeDraw = snap();

    // 阶段 5：同一份工作量在三个后端上各跑一遍
    if (backend == Backend::D2d) {
        const D2D1_RENDER_TARGET_PROPERTIES properties = D2D1::RenderTargetProperties();
        const D2D1_HWND_RENDER_TARGET_PROPERTIES targetProperties =
            D2D1::HwndRenderTargetProperties(
                window, D2D1::SizeU(static_cast<UINT32>(width), static_cast<UINT32>(height)));
        const HRESULT created = d2dFactory->CreateHwndRenderTarget(
            &properties, &targetProperties, renderTarget.GetAddressOf());
        std::printf("    CreateHwndRenderTarget hr=0x%08x target=%p\n",
                    static_cast<unsigned>(created), renderTarget.Get());
    }

    if (backend == Backend::Gdi) {
        const HPEN pen = CreatePen(PS_SOLID, 2, RGB(60, 120, 200));
        const HBRUSH brush = CreateSolidBrush(RGB(200, 220, 240));
        const HGDIOBJ oldPen = SelectObject(screen, pen);
        const HGDIOBJ oldBrush = SelectObject(screen, brush);
        SelectObject(screen, font);
        for (int i = 0; i < kStrokeCount; ++i) {
            MoveToEx(screen, 10, 10 + i, nullptr);
            for (int p = 1; p < kPointCount; ++p)
                LineTo(screen, 10 + p * 12, 10 + i + (p % 2) * 9);
        }
        for (int i = 0; i < kFillCount; ++i) {
            const POINT quad[4] = {{400, 10 + i}, {460, 10 + i}, {460, 40 + i}, {400, 40 + i}};
            Polygon(screen, quad, 4);
        }
        for (int i = 0; i < kTextCount; ++i)
            ExtTextOutW(screen, 10, 300 + i, ETO_CLIPPED, nullptr, kSampleText,
                        static_cast<int>(std::wcslen(kSampleText)), nullptr);
        SelectObject(screen, oldPen);
        SelectObject(screen, oldBrush);
        DeleteObject(pen);
        DeleteObject(brush);
    } else if (backend == Backend::GdiPlus) {
        Gdiplus::Graphics g(screen);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        Gdiplus::Pen pen(Gdiplus::Color(255, 60, 120, 200), 2.0f);
        pen.SetStartCap(Gdiplus::LineCapRound);
        pen.SetEndCap(Gdiplus::LineCapRound);
        const Gdiplus::SolidBrush brush(Gdiplus::Color(255, 200, 220, 240));
        std::vector<Gdiplus::PointF> points(kPointCount);
        for (int i = 0; i < kStrokeCount; ++i) {
            for (int p = 0; p < kPointCount; ++p)
                points[p] = Gdiplus::PointF(10.0f + p * 12.0f, 10.0f + i + (p % 2) * 9.0f);
            g.DrawLines(&pen, points.data(), kPointCount);
        }
        for (int i = 0; i < kFillCount; ++i) {
            const Gdiplus::PointF quad[4] = {{400.0f, 10.0f + i}, {460.0f, 10.0f + i},
                                             {460.0f, 40.0f + i}, {400.0f, 40.0f + i}};
            g.FillPolygon(&brush, quad, 4);
        }
        Gdiplus::PointF origin(10.0f, 300.0f);
        for (int i = 0; i < kTextCount; ++i) {
            origin.Y = 300.0f + i;
            g.DrawString(kSampleText, -1, gdiplusFont, origin, &brush);
        }
    } else {
        ID2D1SolidColorBrush* brush = nullptr;
        const HRESULT brushHr = renderTarget->CreateSolidColorBrush(
            D2D1::ColorF(60.0f / 255.0f, 120.0f / 255.0f, 200.0f / 255.0f), &brush);
        IDWriteTextLayout* layout = nullptr;
        const HRESULT layoutHr = dwriteFactory->CreateTextLayout(
            kSampleText, static_cast<UINT32>(std::wcslen(kSampleText)),
            textFormat.Get(), 600.0f, 24.0f, &layout);
        std::printf("    CreateSolidColorBrush hr=0x%08x  CreateTextLayout hr=0x%08x\n",
                    static_cast<unsigned>(brushHr), static_cast<unsigned>(layoutHr));
        renderTarget->BeginDraw();
        for (int i = 0; i < kStrokeCount; ++i) {
            D2D1_POINT_2F previous = {10.0f, 10.0f + i};
            for (int p = 1; p < kPointCount; ++p) {
                const D2D1_POINT_2F next = {10.0f + p * 12.0f, 10.0f + i + (p % 2) * 9.0f};
                renderTarget->DrawLine(previous, next, brush, 2.0f);
                previous = next;
            }
        }
        for (int i = 0; i < kFillCount; ++i) {
            const D2D1_RECT_F quad = {400.0f, 10.0f + i, 460.0f, 40.0f + i};
            renderTarget->FillRectangle(quad, brush);
        }
        for (int i = 0; i < kTextCount; ++i)
            renderTarget->DrawTextLayout(D2D1::Point2F(10.0f, 300.0f + i), layout, brush);
        const HRESULT endHr = renderTarget->EndDraw();
        std::printf("    EndDraw hr=0x%08x\n", static_cast<unsigned>(endHr));
        layout->Release();
        brush->Release();
    }

    const Snapshot afterDraw = snap();
    report("阶段 5：矢量 + 文本绘制", beforeDraw, afterDraw);

    ReleaseDC(window, screen);
    std::fflush(stdout);
    std::printf("    [trace] ReleaseDC 完成\n");
    Sleep(3000);
    std::printf("    [trace] Sleep 完成\n");
    const Snapshot idle = snap();
    std::printf("    [trace] snap 完成\n");
    report("阶段 6：空闲 3 s 后", afterDraw, idle);

    std::printf("    [trace] 开始释放后端资源\n");
    if (renderTarget) renderTarget->Release();
    std::printf("    [trace] renderTarget\n");
    if (textFormat) textFormat->Release();
    std::printf("    [trace] textFormat\n");
    if (dwriteFactory) dwriteFactory->Release();
    std::printf("    [trace] dwriteFactory\n");
    if (d2dFactory) d2dFactory->Release();
    std::printf("    [trace] d2dFactory\n");
    if (gdiplusFont) delete gdiplusFont;
    if (family) delete family;
    if (backend == Backend::GdiPlus) Gdiplus::GdiplusShutdown(gdiplusToken);
    DeleteObject(font);
    DestroyWindow(second);
    std::printf("    [trace] DestroyWindow(second)\n");
    DestroyWindow(window);
    std::printf("    [trace] DestroyWindow(window)\n");
    UnregisterClassW(windowClass.lpszClassName, instance);
    return 0;
}
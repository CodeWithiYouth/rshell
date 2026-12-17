// GUI 状态回归使用隐藏窗口，不发送真实键鼠输入，不读取用户的会话配置。
#include "../src/app/gui_main.cpp"
#include "../src/ai/md_render.h"
#include "../src/ai/ai_settings.h"
#include "../src/ui/ui_animation.h"
#include "../src/ui/ui_fonts.h"
#include "../src/ui/ui_remote_edit.h"
#include "../src/ui/ui_session_tabs.h"
#include <cmath>
#include <fstream>
#include <future>
#include <iostream>
#include <stdexcept>

namespace {
int checks = 0;
int conflictChoice = 0;
int conflictDialogs = 0;
int retryDialogs = 0;
void CALLBACK answerConflict(HWND, UINT, UINT_PTR, DWORD) {
    if (!g_message.dlg || g_message.spec.title != L"文件已存在") return;
    RECT client{}; GetClientRect(g_message.dlg, &client);
    const auto buttons = msgButtonRects(client, static_cast<int>(g_message.spec.buttons.size()));
    if (conflictChoice < 0 || conflictChoice >= static_cast<int>(buttons.size())) return;
    const RECT r = buttons[static_cast<std::size_t>(conflictChoice)];
    ++conflictDialogs;
    SendMessageW(g_message.dlg, WM_LBUTTONUP, 0, MAKELPARAM((r.left+r.right)/2, (r.top+r.bottom)/2));
}
void CALLBACK answerRetry(HWND, UINT, UINT_PTR, DWORD) {
    if (!g_message.dlg) return;
    int selected = -1;
    if (g_message.spec.title == L"传输详情") selected = 1;
    else if (g_message.spec.title == L"断点续传") selected = 0;
    if (selected < 0) return;
    RECT client{}; GetClientRect(g_message.dlg, &client);
    const auto buttons = msgButtonRects(client, static_cast<int>(g_message.spec.buttons.size()));
    if (selected >= static_cast<int>(buttons.size())) return;
    const RECT r = buttons[static_cast<std::size_t>(selected)];
    ++retryDialogs;
    SendMessageW(g_message.dlg, WM_LBUTTONUP, 0, MAKELPARAM((r.left+r.right)/2, (r.top+r.bottom)/2));
}
void check(bool value, const char* message) {
    ++checks;
    if (!value) throw std::runtime_error(message);
}

void tweenRegression() {
    const auto closeEnough = [](float a, float b) { return std::abs(a - b) < 0.00001f; };
    ui::Tween stable(0.25f);
    check(closeEnough(stable.value(0), 0.25f) && closeEnough(stable.value(999999), 0.25f) && !stable.active(0),
          "an idle tween keeps its initial value without scheduling frames");
    stable.to(1.0f, 1000, 100);
    check(closeEnough(stable.value(999), 0.25f) && closeEnough(stable.value(1000), 0.25f) && stable.active(999),
          "the start boundary and an earlier timestamp do not underflow or jump");
    bool increasing = true;
    float previous = stable.value(1000);
    for (std::uint64_t now = 1005; now <= 1100; now += 5) {
        const float value = stable.value(now);
        increasing = increasing && value >= previous && value >= 0.25f && value <= 1.0f;
        previous = value;
    }
    check(increasing && stable.active(1099) && !stable.active(1100) && closeEnough(stable.value(1100), 1.0f),
          "a tween advances monotonically and stops exactly at its endpoint");

    ui::Tween repeated;
    repeated.to(1.0f, 1000, 100);
    const float middle = repeated.value(1050);
    repeated.to(1.0f, 1050, 100);
    check(closeEnough(repeated.value(1050), middle) && closeEnough(repeated.value(1100), 1.0f) && !repeated.active(1100),
          "repeated hover notifications do not extend an existing transition");

    ui::Tween reversed;
    reversed.to(1.0f, 1000, 100);
    const float turning = reversed.value(1040);
    reversed.to(0.0f, 1040, 100);
    check(closeEnough(reversed.value(1040), turning) && reversed.value(1090) < turning &&
              reversed.value(1090) > 0.0f && closeEnough(reversed.value(1140), 0.0f) && !reversed.active(1140),
          "leaving halfway through hover reverses smoothly from the displayed value");
    reversed.to(1.0f, 1200, 100);
    const float beforeRetarget = reversed.value(1230);
    reversed.to(0.5f, 1230, 100);
    check(closeEnough(reversed.value(1230), beforeRetarget), "rapid target changes preserve visual continuity");
    reversed.finish();
    check(closeEnough(reversed.value(1230), 0.5f) && !reversed.active(1230),
          "finishing for hide or minimize immediately settles at the requested target");
    reversed.to(0.75f, 1300, 0);
    check(closeEnough(reversed.value(1300), 0.75f) && !reversed.active(1300),
          "disabled motion uses an immediate endpoint without a timer");
    reversed.to(1.0f, 1400, 100);
    reversed.snap(0.125f);
    check(closeEnough(reversed.value(1450), 0.125f) && closeEnough(reversed.value(999999), 0.125f) && !reversed.active(1450),
          "snap clears a pending transition and remains stable");
    ui::Tween zeroEpoch;
    zeroEpoch.to(1.0f, 0, 1);
    check(closeEnough(zeroEpoch.value(0), 0.0f) && zeroEpoch.active(0) &&
              closeEnough(zeroEpoch.value(1), 1.0f) && !zeroEpoch.active(1),
          "a transition starting at timestamp zero still completes correctly");
}

void buttonAndConnectionAnimationRegression() {
    const auto closeEnough = [](float a, float b) { return std::abs(a - b) < 0.00001f; };
    const chromeui::UiMotion savedMotion = chromeui::g_motion;
    const int savedHover = g_app.hoverButton, savedPress = g_app.pressButton;
    const int savedTitleHover = g_app.hoverTitleBtn, savedTitlePress = g_app.pressTitleBtn;
    const bool savedAiHover = g_app.hoverTitleAi, savedAiPress = g_app.pressTitleAi;
    const bool savedConnecting = g_app.connecting, savedError = g_app.statusError;
    finishUiAnimations();
    chromeui::g_motion = chromeui::UiMotion{};
    g_app.hoverButton = g_app.pressButton = g_app.hoverTitleBtn = g_app.pressTitleBtn = -1;
    g_app.hoverTitleAi = g_app.pressTitleAi = false;
    g_app.connecting = g_app.statusError = false;
    syncUiAnimationTargets(1000, false);
    check(!chromeui::g_motion.timerArmed && !uiAnimationsActive(1000), "initial UI colors do not arm an idle animation timer");
    const auto toggle = std::find_if(g_app.buttons.begin(), g_app.buttons.end(),
        [](const App::UiButton& button) { return button.id == ID_BTN_FS_TOGGLE; });
    check(toggle != g_app.buttons.end(), "the file-panel toggle is available for hover animation checks");
    const POINT at{(toggle->rc.left + toggle->rc.right) / 2, (toggle->rc.top + toggle->rc.bottom) / 2};
    check(hitButton(at) == ID_BTN_FS_TOGGLE, "the animation test uses the real toggle hit area");
    const LPARAM position = MAKELPARAM(at.x, at.y);

    SendMessageW(g_app.main, WM_MOUSEMOVE, 0, position);
    syncUiAnimationTargets(1100, true);
    check(g_app.hoverButton == ID_BTN_FS_TOGGLE && chromeui::g_motion.timerArmed &&
              closeEnough(buttonMotionAmount(ID_BTN_FS_TOGGLE, false, 1100), 0.0f),
          "hover starts a finite transition from the current button color");
    updateUiAnimations(1130);
    const float entering = buttonMotionAmount(ID_BTN_FS_TOGGLE, false, 1130);
    check(entering > 0.0f && entering < 1.0f, "hover passes through an intermediate color");
    syncUiAnimationTargets(1160, true);
    updateUiAnimations(1220);
    check(closeEnough(buttonMotionAmount(ID_BTN_FS_TOGGLE, false, 1220), 1.0f) && !chromeui::g_motion.timerArmed,
          "repeated hover state stops at the original transition endpoint");

    SendMessageW(g_app.main, WM_LBUTTONDOWN, MK_LBUTTON, position);
    syncUiAnimationTargets(1230, true);
    updateUiAnimations(1300);
    check(g_app.pressButton == ID_BTN_FS_TOGGLE && closeEnough(buttonMotionAmount(ID_BTN_FS_TOGGLE, true, 1300), 1.0f),
          "a real button press reaches the pressed color without activating its action");
    SendMessageW(g_app.main, WM_LBUTTONUP, 0, MAKELPARAM(-10, -10));
    syncUiAnimationTargets(1320, true);
    updateUiAnimations(1390);
    check(g_app.pressButton == -1 && closeEnough(buttonMotionAmount(ID_BTN_FS_TOGGLE, true, 1390), 0.0f),
          "releasing outside a button restores its pressed color");
    SendMessageW(g_app.main, WM_MOUSELEAVE, 0, 0);
    syncUiAnimationTargets(1400, true);
    updateUiAnimations(1460);
    const float leaving = buttonMotionAmount(ID_BTN_FS_TOGGLE, false, 1460);
    check(leaving > 0.0f && leaving < 1.0f, "mouse leave fades through the hover color instead of sticking");
    updateUiAnimations(1520);
    check(closeEnough(buttonMotionAmount(ID_BTN_FS_TOGGLE, false, 1520), 0.0f) &&
              !chromeui::g_motion.timerArmed && !uiAnimationsActive(1520),
          "hover leave ends completely and removes the shared animation timer");

    SendMessageW(g_app.main, WM_MOUSEMOVE, 0, position);
    syncUiAnimationTargets(1600, true);
    const float beforeReverse = buttonMotionAmount(ID_BTN_FS_TOGGLE, false, 1640);
    SendMessageW(g_app.main, WM_MOUSELEAVE, 0, 0);
    syncUiAnimationTargets(1640, true);
    check(closeEnough(buttonMotionAmount(ID_BTN_FS_TOGGLE, false, 1640), beforeReverse),
          "quick enter-and-leave retargets from the displayed color without a jump");
    updateUiAnimations(1760);

    g_app.connecting = true;
    syncUiAnimationTargets(2000, true);
    const int connectingKey = chromeui::g_motion.connectionKey;
    check(chromeui::g_motion.connectionTo == ui::warn && chromeui::g_motion.feedback.active(2000) && chromeui::g_motion.timerArmed,
          "entering the connecting state starts a brief state feedback transition");
    const auto connectionBeforeRetarget = animatedConnectionColor(2110);
    g_app.connecting = false;
    g_app.statusError = true;
    syncUiAnimationTargets(2110, true);
    check(chromeui::g_motion.connectionKey != connectingKey && chromeui::g_motion.connectionTo == ui::danger &&
              animatedConnectionColor(2110) == connectionBeforeRetarget,
          "an arriving connection error retargets continuously to the error color");
    updateUiAnimations(2710);
    check(animatedConnectionColor(2710) == ui::danger && !chromeui::g_motion.feedback.active(2710) &&
              !chromeui::g_motion.timerArmed && !uiAnimationsActive(2710),
          "connection feedback settles and never leaves a permanent frame timer");

    g_app.hoverButton = ID_BTN_FS_TOGGLE;
    syncUiAnimationTargets(3000, true);
    check(chromeui::g_motion.timerArmed, "the visibility guard test starts with a pending animation");
    SendMessageW(g_app.main, WM_TIMER, kUiAnimationTimer, 0);
    check(!chromeui::g_motion.timerArmed && !uiAnimationsActive(3000),
          "the real animation timer handler settles motion when the main window is hidden");
    g_app.hoverButton = -1;
    syncUiAnimationTargets(3100, false);
    g_app.hoverButton = ID_BTN_FS_TOGGLE;
    syncUiAnimationTargets(3200, true);
    SendMessageW(g_app.main, WM_SIZE, SIZE_MINIMIZED, 0);
    check(!chromeui::g_motion.timerArmed && !uiAnimationsActive(3200),
          "minimize settles pending button and connection transitions");
    finishUiAnimations();
    g_app.hoverButton = savedHover; g_app.pressButton = savedPress;
    g_app.hoverTitleBtn = savedTitleHover; g_app.pressTitleBtn = savedTitlePress;
    g_app.hoverTitleAi = savedAiHover; g_app.pressTitleAi = savedAiPress;
    g_app.connecting = savedConnecting; g_app.statusError = savedError;
    chromeui::g_motion = savedMotion;
    chromeui::g_motion.timerArmed = false;
}

void saveDcBmp(HDC dc, int width, int height, const char* path);

// 标题栏几何、状态镜像与动画状态机的标题栏分支
void chromeUiRegression() {
    const auto closeEnough = [](float a, float b) { return std::abs(a - b) < 0.00001f; };

    // 纯几何：右侧 4+1 块等宽贴边，AI 开关在菜单按钮左边留 4dp 缝
    const chromeui::TitleLayout layout = chromeui::titleLayout(1000, 40);
    check(layout.buttons[3].right == 1000 && layout.buttons[0].left == 1000 - 4 * dp(46),
          "title buttons fill the right edge as one row of 46dp cells");
    bool cells = true;
    for (int i = 0; i < 4; ++i) {
        const RECT& cell = layout.buttons[i];
        cells = cells && cell.top == 0 && cell.bottom == 40 &&
                cell.right - cell.left == dp(46);
    }
    check(cells, "every title button spans the full title-bar height");
    check(layout.ai.left == layout.buttons[0].left - dp(4) - dp(46) &&
              layout.ai.right == layout.buttons[0].left - dp(4) && layout.ai.bottom == 40,
          "the AI chip sits one 4dp gap left of the menu button");

    // 画一遍标题栏：命中矩形由宿主镜像回 g_app，几何与 titleLayout 同源
    const int savedTitleHover = g_app.hoverTitleBtn, savedPressTitleBtn = g_app.pressTitleBtn;
    const bool savedAiHover = g_app.hoverTitleAi, savedPressAi = g_app.pressTitleAi;
    g_app.hoverTitleBtn = g_app.pressTitleBtn = -1;
    g_app.hoverTitleAi = g_app.pressTitleAi = false;
    HDC screen = GetDC(nullptr);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = 64; info.bmiHeader.biHeight = -32;
    info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32;
    void* pixels = nullptr;
    HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    HDC scratch = bitmap ? CreateCompatibleDC(screen) : nullptr;
    check(scratch != nullptr, "create a scratch bitmap for the title-bar paint");
    HGDIOBJ old = SelectObject(scratch, bitmap);
    paintTitleBar(scratch, RECT{0, 0, 900, g_app.titleH});
    const chromeui::TitleLayout expected = chromeui::titleLayout(900, g_app.titleH);
    check(g_app.titleButtons[0].left == expected.buttons[0].left &&
              g_app.titleButtons[3].right == 900 && g_app.titleAi.left == expected.ai.left,
          "painting mirrors the layout back into the hit-test rects");
    // 再用真实客户区画一遍：把命中矩形还原成真实窗口几何，不留 900 宽的假值
    RECT realClient{};
    GetClientRect(g_app.main, &realClient);
    paintTitleBar(scratch, realClient);
    SelectObject(scratch, old); DeleteObject(bitmap); DeleteDC(scratch);
    ReleaseDC(nullptr, screen);

    // 两个状态适配器都原样抄 g_app
    const chromeui::TitleState titleState = chromeTitleState();
    check(titleState.titleH == g_app.titleH && titleState.aiOpen == g_app.aiOpen &&
              titleState.connecting == g_app.connecting &&
              titleState.shellRunning == g_app.shell->running() &&
              titleState.session == g_app.currentSession &&
              titleState.update == &g_app.update &&
              titleState.maximized == (IsZoomed(g_app.main) != FALSE),
          "the title state adapter copies window state verbatim");
    const chromeui::ButtonsState buttonsState = chromeButtonsState();
    bool mirrored = buttonsState.count > 0 && buttonsState.count == g_app.buttons.size() &&
                    buttonsState.connected == g_app.shell->running();
    bool glyphs = true;
    for (std::size_t i = 0; i < buttonsState.count; ++i) {
        const chromeui::Button& btn = buttonsState.buttons[i];
        const auto& source = g_app.buttons[i];
        mirrored = mirrored && btn.id == source.id && btn.rc.left == source.rc.left &&
                   btn.rc.right == source.rc.right && btn.primary == source.primary &&
                   btn.enabled == buttonEnabled(source.id);
        if (source.id == ID_BTN_FS_UP)
            glyphs = glyphs && btn.glyph == chromeui::Glyph::TextPlain && btn.label == L"↑";
        if (source.id == ID_BTN_FS_REFRESH)
            glyphs = glyphs && btn.glyph == chromeui::Glyph::Refresh;
    }
    check(mirrored, "button rects, priority and enabled flags come from host policy");
    check(glyphs, "icon buttons resolve to vector glyphs, the up button to plain text");

    // 标题栏按钮走的是同一台动画状态机：120ms 进、120ms 出
    g_app.hoverTitleBtn = 2;
    syncUiAnimationTargets(1000, true);
    updateUiAnimations(1120);
    check(closeEnough(chromeui::motionAmount(chromeui::kTitleMotionBase - 2, false, 1120), 1.0f),
          "a hovered title button reaches full hover after the 120ms tween");
    g_app.hoverTitleBtn = -1;
    syncUiAnimationTargets(1200, true);
    updateUiAnimations(1320);
    check(closeEnough(chromeui::motionAmount(chromeui::kTitleMotionBase - 2, false, 1320), 0.0f),
          "unhovering settles the title button back to zero");

    // 环境变量一票否决系统动画开关
    _putenv_s("RSHELL_DISABLE_ANIMATIONS", "1");
    readUiAnimationPreference();
    check(!chromeui::g_motion.enabled, "the environment override disables animations");
    _putenv_s("RSHELL_DISABLE_ANIMATIONS", "");
    readUiAnimationPreference();
    BOOL system = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &system, 0);
    check(chromeui::g_motion.enabled == (system != FALSE),
          "clearing the override hands the decision back to the system setting");

    g_app.hoverTitleBtn = savedTitleHover; g_app.pressTitleBtn = savedPressTitleBtn;
    g_app.hoverTitleAi = savedAiHover; g_app.pressTitleAi = savedPressAi;
    finishUiAnimations();
}


void mainPartialPaintRegression() {
    const int oldHover = g_app.hoverButton, oldPress = g_app.pressButton;
    g_app.hoverButton = g_app.pressButton = -1;
    finishUiAnimations();
    RECT client{};
    GetClientRect(g_app.main, &client);
    HDC screen = GetDC(nullptr);
    const bool buffered = g_mainBackBuffer.ensure(screen, client.right, client.bottom);
    ReleaseDC(nullptr, screen);
    check(buffered, "create the main paint buffer from a real display DC");
    syncUiAnimationTargets(1000, false);
    drawMain(g_mainBackBuffer.dc(), client);
    const HBITMAP reusable = g_mainBackBuffer.bitmap();
    check(reusable != nullptr, "the main window owns a reusable paint buffer");
    const auto capture = [&]() {
        const int width = g_mainBackBuffer.width(), height = g_mainBackBuffer.height();
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width; info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32;
        HDC copy = CreateCompatibleDC(g_mainBackBuffer.dc());
        void* pixels = nullptr;
        HBITMAP bitmap = CreateDIBSection(copy, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
        check(copy && bitmap && pixels, "create a pixel capture for clipped main-window repaint");
        HGDIOBJ old = SelectObject(copy, bitmap);
        BitBlt(copy, 0, 0, width, height, g_mainBackBuffer.dc(), 0, 0, SRCCOPY);
        GdiFlush();
        std::vector<std::uint32_t> result(static_cast<std::size_t>(width) * height);
        std::memcpy(result.data(), pixels, result.size() * sizeof(result[0]));
        SelectObject(copy, old); DeleteObject(bitmap); DeleteDC(copy);
        return result;
    };
    const auto toggle = std::find_if(g_app.buttons.begin(), g_app.buttons.end(),
        [](const App::UiButton& button) { return button.id == ID_BTN_FS_TOGGLE; });
    check(toggle != g_app.buttons.end(), "the partial paint regression finds the animated button");
    const auto before = capture();
    g_app.hoverButton = ID_BTN_FS_TOGGLE;
    syncUiAnimationTargets(1100, false);
    const int saved = SaveDC(g_mainBackBuffer.dc());
    const RECT dirty = buttonPaintBounds(toggle->rc);
    IntersectClipRect(g_mainBackBuffer.dc(), dirty.left, dirty.top, dirty.right, dirty.bottom);
    drawMain(g_mainBackBuffer.dc(), client);
    RestoreDC(g_mainBackBuffer.dc(), saved);
    const auto partial = capture();
    const char* preview = std::getenv("RSHELL_ANIMATION_PREVIEW");
    if (preview) saveDcBmp(g_mainBackBuffer.dc(), g_mainBackBuffer.width(), g_mainBackBuffer.height(), preview);
    drawMain(g_mainBackBuffer.dc(), client);
    const auto full = capture();
    if (preview) {
        const std::string fullPath = std::string(preview) + ".full.bmp";
        saveDcBmp(g_mainBackBuffer.dc(), g_mainBackBuffer.width(), g_mainBackBuffer.height(), fullPath.c_str());
    }
    check(partial != before, "the clipped paint actually updates the hovered button pixels");
    if (partial != full) {
        std::size_t differences = 0;
        RECT bounds{g_mainBackBuffer.width(), g_mainBackBuffer.height(), 0, 0};
        for (std::size_t i = 0; i < std::min(partial.size(), full.size()); ++i) {
            if (partial[i] == full[i]) continue;
            ++differences;
            const LONG x = static_cast<LONG>(i % g_mainBackBuffer.width());
            const LONG y = static_cast<LONG>(i / g_mainBackBuffer.width());
            bounds.left = std::min(bounds.left, x); bounds.right = std::max(bounds.right, x + 1);
            bounds.top = std::min(bounds.top, y); bounds.bottom = std::max(bounds.bottom, y + 1);
        }
        std::cerr << "main partial/full pixel differences=" << differences << " bounds=["
                  << bounds.left << ',' << bounds.top << ',' << bounds.right << ',' << bounds.bottom
                  << "] button=[" << toggle->rc.left << ',' << toggle->rc.top << ','
                  << toggle->rc.right << ',' << toggle->rc.bottom << "]\n";
    }
    check(partial == full, "clipped button repaint matches the complete main-window paint pixel for pixel");
    screen = GetDC(nullptr);
    const bool reused = g_mainBackBuffer.ensure(screen, client.right, client.bottom) &&
                        g_mainBackBuffer.bitmap() == reusable;
    ReleaseDC(nullptr, screen);
    check(reused, "animation frames reuse the same main-window bitmap");
    g_app.hoverButton = oldHover; g_app.pressButton = oldPress;
    InvalidateRect(g_app.main, nullptr, FALSE);
}
std::string output(const SessionState& state) {
    std::string text;
    for (std::size_t i = 0; i < state.termData.lineCount(); ++i)
        text += state.termData.plainLine(i) + "\n";
    return text;
}
void registerClass(const wchar_t* name, WNDPROC proc) {
    WNDCLASSW wc{}; wc.hInstance = g_app.inst; wc.lpfnWndProc = proc; wc.lpszClassName = name;
    check(RegisterClassW(&wc) != 0, "register test window class");
}
void dispatchText(UINT_PTR connection, const std::string& text) {
    SendMessageW(g_app.main, WM_SHELL_DATA, connection, reinterpret_cast<LPARAM>(new std::string(text)));
}
void dispatchFs(UINT_PTR connection, const FsEvent& event) {
    SendMessageW(g_app.main, WM_FS_EVENT, connection, reinterpret_cast<LPARAM>(new FsEvent(event)));
}

void shellOutputBufferRegression() {
    ShellOutputBuffer buffer(32);
    std::atomic<int> notices{0};
    std::atomic<bool> finished{false};
    const std::string expected = std::string(1000, 'a') + "中文🙂TAIL";
    std::thread producer([&]() {
        buffer.push(expected, [&]() { ++notices; return true; });
        finished = true;
    });
    std::string received;
    bool bounded = true;
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while ((!finished || buffer.pendingBytes()) && std::chrono::steady_clock::now() < until) {
        bounded = bounded && buffer.pendingBytes() <= 32;
        received += buffer.take(7);
        buffer.finishBatch();
        std::this_thread::yield();
    }
    buffer.close();
    producer.join();
    check(bounded && received == expected, "bounded receive buffer preserves every byte and ordering under backpressure");

    ShellOutputBuffer merged;
    int notifications = 0;
    std::string expectedMerged;
    for (int i = 0; i < 100; ++i) {
        merged.push("chunk", [&]() { ++notifications; return true; });
        expectedMerged += "chunk";
    }
    check(notifications == 1, "many received chunks share one pending notification");
    check(merged.take(500) == expectedMerged, "coalescing preserves all chunk boundaries and data");
    merged.finishBatch();
    merged.push("retry", []() { return false; });
    check(merged.take(500) == "retry", "a failed notification does not discard received data");

    ShellOutputBuffer stopped(1);
    stopped.push("x", []() { return true; });
    std::atomic<bool> entered{false};
    bool accepted = true;
    std::thread blocked([&]() {
        entered = true;
        accepted = stopped.push("y", []() { return true; });
    });
    while (!entered.load()) std::this_thread::yield();
    stopped.close();
    blocked.join();
    check(!accepted, "closing releases a receive callback waiting for buffer space");
}

void terminalReceiveRegression() {
    const UINT_PTR previousConnection = g_app.connectionId;
    newSessionTab();
    const UINT_PTR currentConnection = g_app.connectionId;
    SessionState* previous = findSessionState(previousConnection, true);
    check(previous != nullptr, "receive regression keeps the previous tab");
    ValidateRect(g_app.term, nullptr);
    previous->shellOutput->push("QUEUED_BACKGROUND\r\n", []() { return true; });
    SendMessageW(g_app.main, WM_SHELL_FLUSH, previousConnection, 0);
    check(output(*findSessionState(previousConnection, true)).find("QUEUED_BACKGROUND") != std::string::npos,
          "queued background output reaches the owning terminal");
    check(!GetUpdateRect(g_app.term, nullptr, FALSE), "background output does not invalidate the visible terminal");

    std::string stream;
    for (int i = 0; i < 4000; ++i) stream += "RECORD " + std::to_string(i) + " 中文🙂\r\n";
    stream += "FINAL_TAIL\r\n";
    g_app.shellOutput->push(stream, []() { return false; });
    SendMessageW(g_app.main, WM_SHELL_CLOSED, currentConnection,
                 reinterpret_cast<LPARAM>(new std::string("远端会话已结束（退出码 0）")));
    check(g_app.pendingShellClose != nullptr, "close waits for already received output");
    while (g_app.shellOutput->pendingBytes())
        SendMessageW(g_app.main, WM_SHELL_FLUSH, currentConnection, 0);
    MSG message{};
    while (PeekMessageW(&message, g_app.main, WM_SHELL_CLOSED, WM_SHELL_CLOSED, PM_REMOVE))
        DispatchMessageW(&message);
    const std::string text = output(g_app);
    const auto tail = text.find("FINAL_TAIL");
    const auto ended = text.find("远端会话已结束");
    check(text.find("RECORD 0 中文🙂") != std::string::npos && tail != std::string::npos && ended > tail,
          "received chunks remain complete and precede their close marker even after a notification failure");
    closeSessionTab(g_activeTab);
}

void terminalPartialPaintRegression() {
    const std::string savedSession = g_app.currentSession;
    const bool savedCursor = g_app.cursorOn;
    Terminal savedTerminal = std::move(g_app.termData);
    g_app.termData = Terminal(60, 18);
    g_app.termData.feed("first row\r\n中文🙂 wide\r\n\x1b[31mcolored\x1b[0m\r\ncursor");
    g_app.currentSession = "paint-test";
    constexpr int width = 640, height = 400;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width; info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32;
    HDC reference = CreateCompatibleDC(nullptr), partial = CreateCompatibleDC(nullptr);
    void* refPixels = nullptr; void* partialPixels = nullptr;
    HBITMAP refBitmap = CreateDIBSection(reference, &info, DIB_RGB_COLORS, &refPixels, nullptr, 0);
    HBITMAP partialBitmap = CreateDIBSection(partial, &info, DIB_RGB_COLORS, &partialPixels, nullptr, 0);
    HGDIOBJ refOld = SelectObject(reference, refBitmap), partOld = SelectObject(partial, partialBitmap);
    g_app.cursorOn = true;
    termpaint::drawGrid(partial, terminalPaintFrame(), width, height, true, true);
    g_app.cursorOn = false;
    const int top = g_app.termPadY + g_app.termData.cursorRow() * g_app.cellH;
    const RECT row{g_app.termPadX, top, width - g_app.scrollbarW, top + g_app.cellH};
    const int saved = SaveDC(partial);
    IntersectClipRect(partial, row.left, row.top, row.right, row.bottom);
    termpaint::drawGrid(partial, terminalPaintFrame(), width, height, true, true, &row);
    RestoreDC(partial, saved);
    termpaint::drawGrid(reference, terminalPaintFrame(), width, height, true, true);
    GdiFlush();
    const bool equal = refPixels && partialPixels &&
        std::memcmp(refPixels, partialPixels, width * height * 4) == 0;
    SelectObject(reference, refOld); SelectObject(partial, partOld);
    DeleteObject(refBitmap); DeleteObject(partialBitmap); DeleteDC(reference); DeleteDC(partial);
    g_app.termData = std::move(savedTerminal);
    g_app.currentSession = savedSession; g_app.cursorOn = savedCursor;
    check(equal, "partial cursor repaint matches a full repaint pixel for pixel");
}

// 选区与组字串交给绘制层时的换算：往回拖鼠标、单行、跨行三种情形都要判定一致
void terminalPaintFrameRegression() {
    const bool hadSelection = g_app.hasSelection;
    const std::size_t hadStartLine = g_app.selStartLine, hadEndLine = g_app.selEndLine;
    const int hadStartCol = g_app.selStartCol, hadEndCol = g_app.selEndCol;

    auto select = [&](std::size_t line0, int col0, std::size_t line1, int col1) {
        g_app.hasSelection = true;
        g_app.selStartLine = line0;
        g_app.selStartCol = col0;
        g_app.selEndLine = line1;
        g_app.selEndCol = col1;
        return terminalPaintFrame().selection;
    };

    const termpaint::Selection row = select(3, 5, 3, 9);
    check(row.covers(3, 5) && row.covers(3, 8) && !row.covers(3, 4) && !row.covers(3, 9) &&
              !row.covers(2, 5) && !row.covers(4, 9),
          "a single-row selection covers exactly its columns");
    const termpaint::Selection rowBack = select(3, 9, 3, 5);
    check(rowBack.covers(3, 5) && rowBack.covers(3, 8) && !rowBack.covers(3, 4) &&
              !rowBack.covers(3, 9),
          "dragging a selection backwards covers the same single row");

    const termpaint::Selection block = select(2, 7, 5, 3);
    check(block.covers(2, 7) && block.covers(2, 79) && !block.covers(2, 6) && block.covers(3, 0) &&
              block.covers(4, 79) && block.covers(5, 0) && block.covers(5, 2) &&
              !block.covers(5, 3) && !block.covers(1, 79) && !block.covers(6, 0),
          "a multi-row selection cuts only its first and last row at their columns");
    const termpaint::Selection blockBack = select(5, 3, 2, 7);
    check(blockBack.covers(2, 7) && !blockBack.covers(2, 6) && blockBack.covers(3, 0) &&
              blockBack.covers(5, 2) && !blockBack.covers(5, 3),
          "dragging a multi-row selection backwards cuts the same two rows");

    g_app.hasSelection = false;
    check(!terminalPaintFrame().selection.covers(3, 5), "no selection means no highlight");

    g_app.hasSelection = hadSelection;
    g_app.selStartLine = hadStartLine;
    g_app.selEndLine = hadEndLine;
    g_app.selStartCol = hadStartCol;
    g_app.selEndCol = hadEndCol;

    // 组字串占多少列（汉字两列）：输入法候选框摆位靠它，组字覆盖层也靠它
    check(termpaint::compositionCells(L"") == 0, "an empty composition takes no cells");
    check(termpaint::compositionCells(L"ni hao") == 6, "ascii pinyin takes one cell per letter");
    check(termpaint::compositionCells(L"你好ab") == 6, "a composed hanzi takes two cells each");
}

void aiOpenAnimationRegression() {
    // A second terminal makes accidental per-frame reflow of background tabs observable.
    const std::size_t previousTab = g_activeTab;
    newSessionTab();
    for (int i = 0; i < 64; ++i) g_app.termData.feed("animation history " + std::to_string(i) + " 中文🙂\r\n");
    struct TerminalSnapshot {
        SessionState* state;
        int cols, rows;
        std::size_t history;
        std::string text;
    };
    std::vector<TerminalSnapshot> terminals;
    const auto remember = [&](SessionState& state) {
        terminals.push_back({&state, state.termData.cols(), state.termData.rows(),
                             state.termData.scrollbackCount(), output(state)});
    };
    remember(g_app);
    for (auto& state : g_tabs) if (state) remember(*state);
    RECT terminalBounds{};
    GetWindowRect(g_app.term, &terminalBounds);
    const auto terminalsUnchanged = [&]() {
        RECT current{};
        GetWindowRect(g_app.term, &current);
        if (!EqualRect(&terminalBounds, &current)) return false;
        for (const auto& saved : terminals)
            if (saved.state->termData.cols() != saved.cols || saved.state->termData.rows() != saved.rows ||
                saved.state->termData.scrollbackCount() != saved.history || output(*saved.state) != saved.text)
                return false;
        return true;
    };

    ai::AiTabContext context;
    context.uiFont = g_app.uiFont; context.boldFont = g_app.uiFontBold;
    context.monoFont = g_app.font; context.captionFont = g_app.tinyFont;
    std::unique_ptr<ai::AiTab, decltype(&ai::AiTab::destroy)> tab(
        ai::AiTab::create(g_app.main, context), &ai::AiTab::destroy);
    check(tab != nullptr, "create a hidden-parent animation panel");
    const auto childBounds = [&]() {
        RECT bounds{};
        GetWindowRect(tab->window(), &bounds);
        MapWindowPoints(nullptr, g_app.main, reinterpret_cast<POINT*>(&bounds), 2);
        return bounds;
    };
    const auto hasClip = [&]() {
        HRGN region = CreateRectRgn(0, 0, 0, 0);
        const bool clipped = GetWindowRgn(tab->window(), region) != ERROR;
        DeleteObject(region);
        return clipped;
    };
    RECT logical{20, 30, 440, 430};
    tab->setBounds(logical);
    tab->show(true);
    const HWND focusBefore = GetFocus();
    tab->animateOpen();
    check(!tab->openAnimationActiveForTest() && !hasClip(),
          "normal opening does not start a timer for an invisible parent");
    tab->animateOpenForTest(1000);
    check(tab->openAnimationActiveForTest() && tab->openAnimationOffsetForTest() > 0 && hasClip(),
          "explicit animation starts with a bounded reveal region");
    int previousOffset = tab->openAnimationOffsetForTest();
    for (std::uint64_t now = 1000; now <= 1170; now += 17) {
        tab->advanceOpenAnimationForTest(now);
        const RECT actual = childBounds();
        const RECT intended = tab->logicalBoundsForTest();
        const int offset = tab->openAnimationOffsetForTest();
        check(EqualRect(&logical, &intended) && actual.left == logical.left + offset &&
                  actual.top == logical.top && actual.right - actual.left == logical.right - logical.left &&
                  actual.bottom - actual.top == logical.bottom - logical.top && offset <= previousOffset,
              "AI reveal moves monotonically without changing the final bounds or panel size");
        check(terminalsUnchanged(), "AI animation frames never resize or reflow foreground/background terminals");
        check(GetFocus() == focusBefore, "AI reveal frames never steal input focus");
        previousOffset = offset;
    }
    RECT actual = childBounds();
    check(!tab->openAnimationActiveForTest() && tab->openAnimationOffsetForTest() == 0 &&
              EqualRect(&actual, &logical) && !hasClip(),
          "AI reveal finishes at the exact bounds and removes its timer state and crop");
    tab->advanceOpenAnimationForTest(999999);
    actual = childBounds();
    check(EqualRect(&actual, &logical) && !tab->openAnimationActiveForTest(),
          "late animation ticks cannot restart a completed reveal");

    tab->animateOpenForTest(2000);
    tab->advanceOpenAnimationForTest(2040);
    const int beforeSameBounds = tab->openAnimationOffsetForTest();
    tab->setBounds(logical);
    tab->show(true);
    check(tab->openAnimationActiveForTest() && tab->openAnimationOffsetForTest() == beforeSameBounds,
          "repeating the same final layout does not restart or cancel the reveal");
    logical = RECT{30, 35, 490, 455};
    tab->setBounds(logical);
    actual = childBounds();
    check(!tab->openAnimationActiveForTest() && EqualRect(&actual, &logical) && !hasClip(),
          "a real layout change settles animation before resizing and leaves no crop");

    tab->animateOpenForTest(3000);
    tab->advanceOpenAnimationForTest(3030);
    tab->show(false);
    actual = childBounds();
    check(!tab->openAnimationActiveForTest() && tab->openAnimationOffsetForTest() == 0 &&
              !(GetWindowLongPtrW(tab->window(), GWL_STYLE) & WS_VISIBLE) &&
              EqualRect(&actual, &logical) && !hasClip(),
          "rapid close restores bounds and cancels the reveal before hiding");
    tab->show(true);
    tab->animateOpenForTest(3100);
    check(tab->openAnimationActiveForTest(), "a quickly reopened panel can animate afresh");
    tab->animateOpen(false);
    actual = childBounds();
    check(!tab->openAnimationActiveForTest() && EqualRect(&actual, &logical) && !hasClip(),
          "disabled motion immediately restores the complete panel");
    tab->animateOpenForTest(3200);
    tab->finishOpenAnimation();
    tab->finishOpenAnimation();
    check(!tab->openAnimationActiveForTest() && tab->openAnimationOffsetForTest() == 0 && !hasClip() &&
              GetFocus() == focusBefore && terminalsUnchanged(),
          "finishing for minimize is idempotent and preserves terminal geometry and focus");
    tab.reset();
    closeSessionTab(g_activeTab);
    if (g_activeTab != previousTab) switchSessionTab(previousTab);
    check(g_activeTab == previousTab, "animation regression restores the original active session");
}
void stateRegression() {
    check(g_tabs.size() == 1, "initial blank tab exists");
    g_app.currentSession = "alpha";
    g_app.termData.reset(); g_app.termData.feed("ALPHA\r\n");
    g_app.fsPath = "/alpha"; g_app.fsHome = "/home/alpha";
    g_app.currentPassword.assign(L"alpha-test-secret");
    g_app.pendingCredentialTarget = "alpha-target";
    g_app.pendingCredentialSession = "alpha";
    const auto firstConnection = g_app.connectionId, firstTab = g_app.tabId;
    const auto firstShell = g_app.shell;
    const auto firstFs = g_app.fs;
    showTerminalSearch(true); SetWindowTextW(g_app.searchEdit, L"ALPHA");
    newSessionTab();
    check(g_tabs.size() == 2 && g_activeTab == 1, "new tab becomes active");
    check(g_app.shell != firstShell && g_app.fs != firstFs, "backends belong to each tab");
    check(g_app.currentPassword.empty() && g_app.pendingCredentialTarget.empty(), "credentials do not move into a new tab");
    check(g_app.fsPath.empty() && output(g_app).find("ALPHA") == std::string::npos, "new tab starts with separate output and directory");
    g_app.currentSession = "beta"; g_app.termData.reset(); g_app.termData.feed("BETA\r\n");
    g_app.fsPath = "/beta";
    Session savedAlpha; savedAlpha.name="alpha"; savedAlpha.host="alpha.example.test";
    g_app.store.upsert(savedAlpha);
    sessions::g_state = sessions::State();
    HWND manager=CreateWindowW(L"TabsManagerProbe",L"",WS_POPUP,0,0,sessions::windowWidth(),sessions::windowHeight(),nullptr,nullptr,g_app.inst,nullptr);
    check(manager!=nullptr,"create hidden session manager"); sessions::g_state.dlg=manager;
    Session added; added.name="new-config"; added.host="new.example.test";
    sessions::loadForm(added);
    check(sessions::saveForm(manager) && g_app.currentSession=="beta", "saving another configuration never relabels the active connection");
    const auto& saved=g_app.store.sessions();
    for (std::size_t i=0;i<saved.size();++i) if (saved[i].name=="alpha") sessions::g_state.selected=static_cast<int>(i);
    savedAlpha.name="renamed-alpha"; sessions::loadForm(savedAlpha);
    check(sessions::saveForm(manager) && findSessionState(firstConnection,true)->currentSession=="renamed-alpha" && g_app.currentSession=="beta",
          "renaming a saved session updates only matching tabs");
    check(findSessionState(firstConnection,true)->pendingCredentialTarget==credentialTarget("renamed-alpha"), "pending credentials follow the correct renamed session");
    DestroyWindow(manager);
    const auto secondConnection = g_app.connectionId;
    RECT before{}; GetWindowRect(g_app.term, &before);
    dispatchText(firstConnection, "BACKGROUND_ALPHA\r\n\x1b]0;alpha-title\a");
    check(output(g_app).find("BACKGROUND_ALPHA") == std::string::npos, "background output is isolated");
    check(output(*findSessionState(firstConnection, true)).find("BACKGROUND_ALPHA") != std::string::npos, "background output is retained");
    check(findSessionState(firstConnection, true)->unread, "background activity is marked");
    FsEvent listing; listing.kind = FsEventKind::Listing; listing.path = "/alpha/logs";
    RemoteEntry entry; entry.name = "alpha.log"; entry.path = "/alpha/logs/alpha.log";
    listing.entries.push_back(entry); dispatchFs(firstConnection, listing);
    check(g_app.fsPath == "/beta" && g_app.fsEntries.empty(), "background SFTP listing cannot replace visible directory");
    check(findSessionState(firstConnection, true)->fsEntries.front().name == "alpha.log", "background directory listing is retained");
    auto* stats = new RemoteStats(); stats->valid = true; stats->host = "alpha-host";
    SendMessageW(g_app.main, WM_FS_STATS, firstConnection, reinterpret_cast<LPARAM>(stats));
    check(g_app.stats.host.empty() && findSessionState(firstConnection, true)->stats.host == "alpha-host", "remote metrics are isolated");
    RECT afterListing{}; GetWindowRect(g_app.term, &afterListing);
    check(EqualRect(&before, &afterListing), "background listings do not change foreground layout");
    FsEvent started; started.kind = FsEventKind::Started; started.path = "/same-name";
    started.message = "same-name"; started.total = 100; started.cancel = std::make_shared<std::atomic<bool>>(false);
    dispatchFs(firstConnection, started); dispatchFs(secondConnection, started);
    FsEvent progress; progress.kind = FsEventKind::Progress; progress.path = started.path;
    progress.bytes = 37; progress.total = 100; dispatchFs(firstConnection, progress);
    check(g_app.transfers.tasks.front().done == 0 && findSessionState(firstConnection, true)->transfers.tasks.front().done == 37,
          "same-name transfers cannot update another tab");
    RECT after{}; GetWindowRect(g_app.term, &after);
    // 可见标签的新任务会展开面板；背景事件不能再次改变该标签的布局。
    dispatchFs(firstConnection, progress); RECT unchanged{}; GetWindowRect(g_app.term, &unchanged);
    check(EqualRect(&after, &unchanged), "background transfer events do not relayout visible controls");
    auto* alpha = findSessionState(firstConnection, true);
    alpha->holdTermPaint = true; alpha->lastShellOutputTick = GetTickCount() - 300;
    alpha->cwdHookPhase = 3; alpha->cwdHookAcked = true;
    alpha->cwdHookDeadline = GetTickCount64() + 1000;
    SendMessageW(g_app.main, WM_TIMER, firstTab * 8 + kCwdHookTimer4, 0);
    check(!alpha->holdTermPaint && !g_app.holdTermPaint, "cwd timers are dispatched to their own tab");
    g_app.transfers.tasks.front().state = transfersui::State::Done;
    alpha->transfers.tasks.front().state = transfersui::State::Done;
    switchSessionTab(0);
    check(g_app.shell == firstShell && g_app.fs == firstFs, "switching restores original backend objects");
    check(g_app.fsPath == "/alpha/logs" && g_app.currentPassword.reveal() == L"alpha-test-secret", "directory and credentials survive switching");
    check(g_app.searchOpen && textOf(g_app.searchEdit) == L"ALPHA", "search query is retained per tab");
    check(!g_app.unread && output(g_app).find("BACKGROUND_ALPHA") != std::string::npos, "activating a tab reveals its unread output");
    switchSessionTab(1);
    const auto betaText = output(g_app);
    closeSessionTab(0);
    check(g_tabs.size() == 1 && g_app.connectionId == secondConnection, "closing another tab preserves selected connection");
    dispatchText(firstConnection, "STALE_CALLBACK"); dispatchFs(firstConnection, listing);
    check(output(g_app) == betaText && g_app.fsPath == "/beta", "late callbacks from a closed tab are discarded");
    const auto stale = g_app.connectionId;
    disconnectSession(); dispatchText(stale, "STALE_RECONNECT");
    check(output(g_app).find("STALE_RECONNECT") == std::string::npos, "callbacks from old connection generations are discarded");
    for (int i = 0; i < 16; ++i) { newSessionTab(); g_app.currentSession = "tab-" + std::to_string(i); }
    MoveWindow(g_app.main,0,0,900,650,FALSE);
    check(std::all_of(g_tabs.begin(),g_tabs.end(),[](const std::unique_ptr<SessionState>& state) {
        return !state || (state->termData.cols()==g_app.termData.cols() && state->termData.rows()==g_app.termData.rows());
    }), "resizing updates inactive terminal grids");
    for (int dpi : {96,144,192}) {
        setUiDpi(dpi);
        for (int width : {760,1120,1600}) {
            const int pixels = dp(width); ensureActiveTabVisible(pixels);
            const auto layout = sessionTabsLayout(pixels);
            check(g_app.firstVisibleTab <= static_cast<int>(g_activeTab) &&
                  static_cast<int>(g_activeTab) < g_app.firstVisibleTab + layout.capacity, "active tab remains visible at varied DPI");
            check(!layout.items.empty() && layout.items.back().right < layout.previous.left && layout.next.right < layout.add.left,
                  "overflow navigation never overlaps tab or add button");
        }
    }
    setUiDpi(96); createFonts();
    cycleSessionTab(1); check(g_activeTab == 0, "next tab wraps to first");
    cycleSessionTab(-1); check(g_activeTab == g_tabs.size()-1, "previous tab wraps to last");
    while (g_tabs.size() > 1) closeSessionTab(g_tabs.size()-1);
    closeSessionTab(0);
    check(g_tabs.size() == 1 && g_app.currentSession.empty() && g_app.currentPassword.empty(), "closing last tab leaves clean blank tab");
    g_app.termData.feed("LOGIN_BANNER\r\n$ ");
    g_app.cwdHookSnapshot=std::make_unique<Terminal>(g_app.termData);
    g_app.cwdHookPhase=1; g_app.holdTermPaint=true;
    g_app.termData.feed(" stty -echo\r\n"); sendInput("echo QUEUED\r");
    {
        TerminalDisplayScope display;
        check(output(g_app).find("stty -echo")==std::string::npos && output(g_app).find("LOGIN_BANNER")!=std::string::npos,
              "a frozen tab paints its own snapshot instead of another tab's previous pixels");
    }
    check(output(g_app).find("stty -echo")!=std::string::npos, "snapshot painting preserves the live protocol decoder");
    check(g_app.cwdHookPendingInput=="echo QUEUED\r", "input is held while shell integration changes echo mode");
    handleCwdHookAck("wrong-connection:1");
    check(!g_app.cwdHookAcked, "stale integration acknowledgements are ignored");
    stopCwdHook();
    check(!g_app.holdTermPaint && g_app.cwdHookPendingInput.empty() && output(g_app).find("stty -echo")==std::string::npos,
          "disconnecting integration restores original display and drops unsent input");
}

template<typename Predicate>
void waitUntil(Predicate ready, const char* label) {
    const auto deadline = GetTickCount64() + 20000;
    while (!ready() && GetTickCount64() < deadline) {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message); DispatchMessageW(&message);
        }
        Sleep(5);
    }
    check(ready(), label);
}

void renderTabsPreview() {
    const char* path=std::getenv("RSHELL_TABS_PREVIEW");
    if (!path) return;
    RECT client{}; GetClientRect(g_app.main,&client);
    const int width=client.right, height=g_app.titleH+dp(40);
    HDC screen=GetDC(nullptr), dc=CreateCompatibleDC(screen);
    BITMAPINFO info{}; info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth=width; info.bmiHeader.biHeight=-height;
    info.bmiHeader.biPlanes=1; info.bmiHeader.biBitCount=32;
    void* pixels=nullptr;
    HBITMAP bitmap=CreateDIBSection(screen,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
    if (!bitmap) { DeleteDC(dc); ReleaseDC(nullptr,screen); throw std::runtime_error("create preview bitmap"); }
    HGDIOBJ old=SelectObject(dc,bitmap);
    fillRect(dc,RECT{0,0,width,height},ui::bgApp);
    paintTitleBar(dc,RECT{0,0,width,height}); paintSessionTabs(dc); GdiFlush();
    BITMAPFILEHEADER header{}; header.bfType=0x4D42; header.bfOffBits=sizeof(header)+sizeof(BITMAPINFOHEADER);
    header.bfSize=header.bfOffBits+width*height*4;
    std::ofstream out(utf8ToPath(path),std::ios::binary);
    out.write(reinterpret_cast<const char*>(&header),sizeof(header));
    out.write(reinterpret_cast<const char*>(&info.bmiHeader),sizeof(info.bmiHeader));
    out.write(static_cast<const char*>(pixels),width*height*4);
    SelectObject(dc,old); DeleteObject(bitmap); DeleteDC(dc); ReleaseDC(nullptr,screen);
}

void networkRegression(int port, const std::string& upload, const std::string& download, const std::string& key) {
    Session alpha; alpha.name="alpha-ssh"; alpha.host="127.0.0.1"; alpha.port=port; alpha.user="tester";
    Session beta=alpha; beta.name="beta-ssh"; beta.keyPath=key;
    g_app.store.upsert(alpha); g_app.store.upsert(beta);
    connectToSession(alpha,L"testpass",L"");
    const UINT_PTR alphaConnection=g_app.connectionId;
    connectStoredSession(beta.name);
    check(g_tabs.size()==2 && g_activeTab==1, "opening another saved session preserves a connecting tab");

    const UINT_PTR betaConnection=g_app.connectionId;
    auto state = [](UINT_PTR id) { return findSessionState(id,true); };
    const bool testHooks=std::getenv("RSHELL_TEST_CWD_HOOKS")!=nullptr;
    bool queuedAlpha=false, queuedBeta=false;
    waitUntil([&] {
        auto queueDuringIntegration=[&](UINT_PTR connection,bool& queued,const char* command) {
            if (testHooks && !queued && state(connection)->cwdHookPhase) {
                SessionStateScope scope(state(connection)); sendInput(command); queued=true;
            }
        };
        queueDuringIntegration(alphaConnection,queuedAlpha,"echo QUEUED_ALPHA\r");
        queueDuringIntegration(betaConnection,queuedBeta,"echo QUEUED_BETA\r");
        return state(alphaConnection)->fsReady && state(betaConnection)->fsReady &&
            !state(alphaConnection)->connecting && !state(betaConnection)->connecting &&
            (!testHooks || (queuedAlpha && queuedBeta));
    }, "two real SSH and SFTP connections establish concurrently");
    check(state(alphaConnection)->shell->running() && state(betaConnection)->shell->running(), "both real shells stay connected");

    // 全局 AI 面板：换标签要跟着换目标主机，不能串台（以前两个标签的 host 会反过来）
    {
        const bool wasOpen = g_app.aiOpen;
        if (!wasOpen) toggleAiPanel();
        switchSessionTab(0);
        check(g_app.aiTab != nullptr && g_app.aiTab->hostLabel() == L"alpha-ssh",
              "the AI panel targets the first tab's host");
        switchSessionTab(1);
        check(g_app.aiTab->hostLabel() == L"beta-ssh",
              "the AI panel targets the second tab's host");

        // 工具可以按会话名直接操作另一个标签，不用 ssh 跳过去
        void* current = g_app.aiTab->resolveHostForTest("");
        check(current == g_app.fs.get(), "empty host means the current tab");
        SessionState* other = nullptr;
        for (auto& state : g_tabs)
            if (state && state->currentSession == "alpha-ssh") other = state.get();
        check(other != nullptr && g_app.aiTab->resolveHostForTest("alpha-ssh") == other->fs.get(),
              "a host name routes tools to that tab's connection");
        check(g_app.aiTab->resolveHostForTest("no-such-host") == nullptr,
              "an unknown host name resolves to nothing");
        if (!wasOpen) toggleAiPanel();
    }
    if (testHooks) {
        check(queuedAlpha && queuedBeta, "each tab accepts queued input during its own integration phase");
        waitUntil([&] { return !state(alphaConnection)->cwdHookPhase && !state(betaConnection)->cwdHookPhase &&
            output(*state(alphaConnection)).find("QUEUED_ALPHA")!=std::string::npos &&
            output(*state(betaConnection)).find("QUEUED_BETA")!=std::string::npos; },
                  "delayed split integration acknowledgements finish and release queued input");
        for (auto connection : {alphaConnection,betaConnection}) {
            const auto text=output(*state(connection));
            check(text.find("stty -echo")==std::string::npos && text.find("__rshell_cwd")==std::string::npos,
                  "integration commands never remain in visible output or history");
            check(text.find("rshell-test-shell")!=std::string::npos, "login banner is retained through integration");
        }
    }
    sendInput("echo BETA_ONLY\r");
    switchSessionTab(0); writeWideInput(L"echo 中文_ALPHA\r");
    state(betaConnection)->shell->write("echo BACKGROUND_BETA\r");
    waitUntil([&] { return output(*state(alphaConnection)).find("中文_ALPHA")!=std::string::npos &&
        output(*state(betaConnection)).find("BACKGROUND_BETA")!=std::string::npos; }, "foreground Chinese and background output arrive on their own sessions");
    check(output(g_app).find("BETA_ONLY")==std::string::npos && output(*state(betaConnection)).find("中文_ALPHA")==std::string::npos,
          "real terminal input and output never cross tabs");
    fsNavigate("/alpha-dir");
    { SessionStateScope scope(state(betaConnection)); fsNavigate("/beta-dir"); }
    waitUntil([&] { return state(alphaConnection)->fsPath=="/alpha-dir" && state(betaConnection)->fsPath=="/beta-dir"; }, "two real SFTP directories stay independent");
    state(betaConnection)->fs->upload(upload,"/beta-dir/upload.bin");
    auto downloadCancel=std::make_shared<std::atomic<bool>>(false);
    addDownloadTask("/alpha-dir/alpha.txt",L"alpha.txt",23,false,downloadCancel);
    state(alphaConnection)->fs->download("/alpha-dir/alpha.txt",download,downloadCancel);
    for (int i=0;i<8;++i) { switchSessionTab(static_cast<std::size_t>(i%2)); Sleep(5); }
    auto completed = [&](UINT_PTR connection,const std::string& path) {
        const auto& tasks=state(connection)->transfers.tasks;
        return std::any_of(tasks.begin(),tasks.end(),[&](const transfersui::Task& task) {
            return task.remote==path && task.state==transfersui::State::Done;
        });
    };
    waitUntil([&] { return completed(alphaConnection,"/alpha-dir/alpha.txt") && completed(betaConnection,"/beta-dir/upload.bin"); },
              "background upload and download finish while switching tabs");
    std::ifstream file(utf8ToPath(download),std::ios::binary);
    const std::string downloaded((std::istreambuf_iterator<char>(file)),std::istreambuf_iterator<char>());
    check(downloaded=="alpha-download-content\n", "download bytes come from the intended server path");
    switchSessionTab(0); renderTabsPreview(); closeSessionTab(1);
    check(g_app.connectionId==alphaConnection && g_app.shell->running(), "closing beta leaves alpha live");
    sendInput("echo ALPHA_AFTER_CLOSE\r");
    waitUntil([&] { return output(g_app).find("ALPHA_AFTER_CLOSE")!=std::string::npos; }, "remaining shell works after closing another tab");
    disconnectSession(); connectToSession(alpha,L"testpass",L"");
    const auto reconnected=g_app.connectionId;
    waitUntil([&] { return !g_app.connecting && g_app.fsReady; }, "active tab reconnects successfully");
    dispatchText(alphaConnection,"STALE_OLD_SSH");
    check(output(g_app).find("STALE_OLD_SSH")==std::string::npos && reconnected!=alphaConnection, "old real-connection callbacks cannot reach reconnected session");
    newSessionTab(); connectToSession(beta,L"testpass",L"");
    std::weak_ptr<SshShell> pending=g_app.shell;
    closeSessionTab(1);
    waitUntil([&] { return pending.expired(); }, "closing a connecting tab releases its backend without touching active shell");
    check(g_app.shell->running(), "active connection survives closing a pending connection");

    // 在隔离服务器上验证递归文件夹传输和已有前缀的双向续传。
    const fs::path fixture = utf8ToPath(download).parent_path();
    const UINT_PTR transferConnection = g_app.connectionId;
    auto folderCancel = std::make_shared<std::atomic<bool>>(false);
    g_app.fs->uploadDirectory(pathToUtf8(fixture / "folder-source"), "/folder-copy", folderCancel, false);
    waitUntil([&] { return completed(transferConnection, "/folder-copy"); },
              "nested directory upload completes");
    auto treeDownloadCancel = std::make_shared<std::atomic<bool>>(false);
    addDownloadTask("/folder-copy", L"folder-copy", 0, false, treeDownloadCancel);
    g_app.fs->downloadDirectory("/folder-copy", pathToUtf8(fixture / "folder-download"), treeDownloadCancel, false);
    waitUntil([&] {
        const auto& tasks = state(transferConnection)->transfers.tasks;
        return std::any_of(tasks.begin(), tasks.end(), [](const transfersui::Task& task) {
            return task.remote == "/folder-copy" && !task.upload &&
                   task.state == transfersui::State::Done;
        });
    },
              "nested directory download completes");
    {
        std::ofstream extra(fixture / "folder-source" / "new.txt", std::ios::binary);
        extra << "new-after-conflict";
    }
    conflictChoice = 0; conflictDialogs = 0;
    const UINT_PTR skipTimer = SetTimer(nullptr, 0, 20, answerConflict);
    auto conflictUpload = std::make_shared<std::atomic<bool>>(false);
    g_app.fs->uploadDirectory(pathToUtf8(fixture / "folder-source"), "/folder-copy", conflictUpload, false);
    waitUntil([&] {
        const auto* task = transfersui::find(g_app.transfers, "/folder-copy", true, false, conflictUpload);
        return task && task->state == transfersui::State::Done;
    }, "folder upload skips a confirmed conflict and continues");
    KillTimer(nullptr, skipTimer);
    const auto* skipped = transfersui::find(g_app.transfers, "/folder-copy", true, false, conflictUpload);
    check(conflictDialogs == 1 && skipped && skipped->filesDone == 1 && skipped->filesSkipped == 1,
          "folder progress distinguishes transferred and skipped files");
    conflictChoice = 1; conflictDialogs = 0;
    const UINT_PTR cancelTimer = SetTimer(nullptr, 0, 20, answerConflict);
    auto conflictDownload = std::make_shared<std::atomic<bool>>(false);
    addDownloadTask("/folder-copy", L"folder-copy", 0, false, conflictDownload, false,
                    pathToUtf8(fixture / "folder-download"), true);
    g_app.fs->downloadDirectory("/folder-copy", pathToUtf8(fixture / "folder-download"), conflictDownload, false);
    waitUntil([&] {
        const auto* task = transfersui::find(g_app.transfers, "/folder-copy", false, false, conflictDownload);
        return task && task->state == transfersui::State::Cancelled;
    }, "folder download cancels at a conflict");
    KillTimer(nullptr, cancelTimer);
    check(conflictDialogs == 1, "folder download asks before touching an existing file");
    auto uploadCancel = std::make_shared<std::atomic<bool>>(false);
    g_app.fs->upload(pathToUtf8(fixture / "resume-upload.bin"), "/partial-upload.bin", uploadCancel, true);
    waitUntil([&] { return completed(transferConnection, "/partial-upload.bin"); },
              "partial upload resumes");
    auto oversizedCancel = std::make_shared<std::atomic<bool>>(false);
    g_app.fs->upload(pathToUtf8(fixture / "resume-upload.bin"), "/oversized-upload.bin", oversizedCancel, true);
    waitUntil([&] {
        const auto& tasks = state(transferConnection)->transfers.tasks;
        return std::any_of(tasks.begin(), tasks.end(), [](const transfersui::Task& task) {
            return task.remote == "/oversized-upload.bin" && task.state == transfersui::State::Failed;
        });
    }, "oversized destination is rejected without truncation");
    auto cancelledFolder = std::make_shared<std::atomic<bool>>(true);
    g_app.fs->uploadDirectory(pathToUtf8(fixture / "folder-source"), "/cancelled-folder", cancelledFolder, false);
    waitUntil([&] {
        const auto& tasks = state(transferConnection)->transfers.tasks;
        return std::any_of(tasks.begin(), tasks.end(), [](const transfersui::Task& task) {
            return task.remote == "/cancelled-folder" && task.state == transfersui::State::Cancelled;
        });
    }, "cancelled folder upload stops");
    auto resumeCancel = std::make_shared<std::atomic<bool>>(false);
    addDownloadTask("/resume-download.bin", L"resume-download.bin", 24, false, resumeCancel);
    g_app.fs->download("/resume-download.bin", pathToUtf8(fixture / "partial-download.bin"), resumeCancel, true);
    waitUntil([&] { return completed(transferConnection, "/resume-download.bin"); },
              "partial download resumes");
    auto retryCancel = std::make_shared<std::atomic<bool>>(false);
    const std::string retryLocal = pathToUtf8(fixture / "retry-upload.bin");
    g_app.fs->upload(retryLocal, "/retry-upload.bin", retryCancel, true);
    waitUntil([&] {
        const auto* task = transfersui::find(g_app.transfers, "/retry-upload.bin", true, false, retryCancel);
        return task && task->state == transfersui::State::Failed;
    }, "oversized destination records a retryable failure");
    const auto* failedRetry = transfersui::find(g_app.transfers, "/retry-upload.bin", true, false, retryCancel);
    check(failedRetry && !failedRetry->error.empty() && failedRetry->localPath == retryLocal,
          "failed task retains its source and diagnostic");
    const int failedId = failedRetry->id;
    {
        std::ofstream replacement(utf8ToPath(retryLocal), std::ios::binary | std::ios::trunc);
        replacement << "prefix-data-finished";
    }
    retryDialogs = 0;
    const UINT_PTR retryTimer = SetTimer(nullptr, 0, 20, answerRetry);
    showTransferDetails(failedId);
    KillTimer(nullptr, retryTimer);
    check(retryDialogs == 2, "retry requires selecting resume and confirming its assumptions");
    waitUntil([&] {
        const auto& tasks = state(transferConnection)->transfers.tasks;
        return std::any_of(tasks.begin(), tasks.end(), [failedId](const transfersui::Task& task) {
            return task.remote == "/retry-upload.bin" && task.id != failedId &&
                   task.state == transfersui::State::Done;
        });
    }, "failed upload resumes through the task details action");
    auto cancelledBeforeStart = std::make_shared<std::atomic<bool>>(true);
    g_app.fs->upload(retryLocal, "/cancel-preserve.bin", cancelledBeforeStart);
    waitUntil([&] {
        const auto* task = transfersui::find(g_app.transfers, "/cancel-preserve.bin", true, false, cancelledBeforeStart);
        return task && task->state == transfersui::State::Cancelled;
    }, "cancelling a queued upload stops before opening its destination");
    std::vector<std::shared_ptr<std::atomic<bool>>> queuedTokens;
    for (int i = 0; i < 8; ++i) {
        auto token = std::make_shared<std::atomic<bool>>(false);
        queuedTokens.push_back(token);
        g_app.fs->upload(retryLocal, "/queued-" + std::to_string(i) + ".bin", token);
    }
    waitUntil([&] {
        for (int i = 0; i < 8; ++i)
            if (!transfersui::find(g_app.transfers, "/queued-" + std::to_string(i) + ".bin", true, false,
                                  queuedTokens[static_cast<std::size_t>(i)])) return false;
        return true;
    }, "all queued uploads are visible before they complete");
    waitUntil([&] {
        for (int i = 0; i < 8; ++i) {
            const auto* task = transfersui::find(g_app.transfers, "/queued-" + std::to_string(i) + ".bin", true, false,
                                                queuedTokens[static_cast<std::size_t>(i)]);
            if (!task || task->state != transfersui::State::Done) return false;
        }
        return true;
    }, "queued uploads finish without losing task identity");

    if (const char* outageFile = std::getenv("RSHELL_TEST_OUTAGE_FILE")) {
        const auto outage = utf8ToPath(outageFile);
        const UINT_PTR before = g_app.connectionId;
        const UINT_PTR fileConnection = g_app.fsConnectionId;
        const auto recoveringFs = g_app.fs;
        const std::string remoteDownload = "/reconnect-download.bin";
        const std::string localDownload = pathToUtf8(fixture / "recovered-download.bin");
        auto downloadToken = std::make_shared<std::atomic<bool>>(false);
        recoveringFs->download(remoteDownload, localDownload, downloadToken);
        waitUntil([&] {
            const auto* task = transfersui::find(g_app.transfers, remoteDownload, false, true, downloadToken);
            return task && task->done > 0 && task->done < task->total;
        }, "download starts before the network drops");

        auto issued = std::async(std::launch::async, [recoveringFs]() {
            return recoveringFs->execSync("RSHELL_TEST_RECONNECT_COMMAND", 15000, 1024);
        });
        waitUntil([&] { return fs::exists(fixture / "remote" / "command-count.txt"); },
                  "remote command ran before the connection was lost");
        { std::ofstream marker(outage); check(static_cast<bool>(marker), "drop SSH and SFTP sockets"); }
        waitUntil([&] { return g_app.reconnectPending && g_app.fsRecoveryPending; },
                  "SSH and SFTP independently detect the network outage");
        check(fsAcceptsOperations(), "file actions can still be queued while reconnecting");
        waitUntil([&] { return issued.wait_for(std::chrono::seconds(0)) == std::future_status::ready; },
                  "the interrupted command releases its waiter");
        check(issued.get().error.find("可能已执行") != std::string::npos,
              "an interrupted command reports uncertainty without replay");
        const bool wasOpen = g_app.aiOpen;
        if (!wasOpen) toggleAiPanel();
        check(g_app.aiTab->resolveHostForTest("") == recoveringFs.get(),
              "AI resolves the same backend while SFTP is down");
        if (!wasOpen) toggleAiPanel();

        auto queuedRead = std::async(std::launch::async, [recoveringFs]() {
            ai::SshToolBackend backend(*recoveringFs);
            return backend.runCommand("echo queued-ai", 1, {});
        });
        std::atomic<bool> stopWrite{false};
        auto cancelledWrite = std::async(std::launch::async, [recoveringFs, &stopWrite]() {
            std::string error;
            return recoveringFs->writeFileSync("/cancelled-ai-write.txt", "unexpected write", error,
                                               [&stopWrite]() { return stopWrite.load(); });
        });
        auto uploadToken = std::make_shared<std::atomic<bool>>(false);
        recoveringFs->upload(retryLocal, "/retry-after-reconnect.bin", uploadToken, true);
        waitUntil([&] {
            const auto* task = transfersui::find(g_app.transfers, "/retry-after-reconnect.bin", true, true, uploadToken);
            return task && task->waiting;
        }, "SFTP upload remains queued during outage");
        waitUntil([&] { return g_app.reconnectAttempt >= 2; }, "SSH retries after a refused reconnect");
        check(queuedRead.wait_for(std::chrono::seconds(0)) == std::future_status::timeout,
              "AI does not fail on the first reconnect attempt");
        stopWrite = true;
        check(cancelledWrite.wait_for(std::chrono::seconds(1)) == std::future_status::ready &&
                  !cancelledWrite.get(), "a queued AI write can be cancelled during outage");
        fsNavigate("/alpha-dir");
        newSessionTab();
        fs::remove(outage);
        waitUntil([&] {
            const auto* recovering = findSessionState(fileConnection, true, true);
            return recovering && recovering->fs == recoveringFs && recovering->shell->running() &&
                   recovering->connectionId != before && !recovering->reconnectPending &&
                   !recovering->fsRecoveryPending && recovering->fsReady &&
                   !recovering->fsLoading && recovering->fsPath == "/alpha-dir";
        }, "background SSH/SFTP reconnect preserves the backend and queued navigation");
        closeSessionTab(1);
        check(output(g_app).find("连接已自动恢复") != std::string::npos, "terminal reports recovery");
        waitUntil([&] {
            const auto* uploadTask = transfersui::find(g_app.transfers, "/retry-after-reconnect.bin", true, false, uploadToken);
            const auto* downloadTask = transfersui::find(g_app.transfers, remoteDownload, false, false, downloadToken);
            return uploadTask && uploadTask->state == transfersui::State::Done &&
                   downloadTask && downloadTask->state == transfersui::State::Done;
        }, "queued upload and interrupted download complete after recovery");
        check(queuedRead.wait_for(std::chrono::seconds(0)) == std::future_status::ready &&
                  queuedRead.get().output.find("queued-ai") != std::string::npos,
              "AI command queued during outage runs after recovery");

        const auto shellBeforeRetry = g_app.shell;
        const UINT_PTR shellConnection = g_app.connectionId;
        g_app.fs->stop();
        FsEvent sftpFailure; sftpFailure.kind = FsEventKind::Ready;
        sftpFailure.message = "SFTP subsystem unavailable";
        dispatchFs(g_app.connectionId, sftpFailure);
        check(g_app.fsFailed && !g_app.fsReady && g_app.shell->running(),
              "SFTP subsystem failure is separate from the running terminal");
        check(statusui::connectionText(statusBarState()).find(L"终端已连 · 文件失败") != std::wstring::npos &&
              statusui::detailsText(statusBarState()).find(L"SFTP subsystem unavailable") != std::wstring::npos,
              "connection status and details expose the file-channel failure");
        RECT mainClient{}; GetClientRect(g_app.main, &mainClient);
        const statusui::Layout failedStatus = statusGeometry(mainClient);
        check(!IsRectEmpty(&failedStatus.reconnect), "file-channel retry is available on the status bar");
        const RECT retry = filelistui::retryButton(fileListUiState(), g_app.list);
        check(!IsRectEmpty(&retry), "file-channel failure offers a retry button");
        SendMessageW(g_app.list, WM_LBUTTONUP, 0,
                     MAKELPARAM((retry.left + retry.right) / 2, (retry.top + retry.bottom) / 2));
        check(g_app.fsRecoveryPending && !g_app.fsFailed, "file retry enters a reconnecting state");
        waitUntil([&] { return g_app.fsReady && !g_app.fsRecoveryPending; },
                  "manual retry restores the file channel");
        check(g_app.shell == shellBeforeRetry && g_app.connectionId == shellConnection && g_app.shell->running(),
              "retrying the file channel preserves the terminal connection");
        check(statusui::connectionText(statusBarState()).find(L"终端已连 · 文件已连") != std::wstring::npos,
              "connection status shows both channels restored");
        const bool aiWasOpen = g_app.aiOpen;
        if (!aiWasOpen) toggleAiPanel();
        check(g_app.aiTab && g_app.aiTab->resolveHostForTest("") == g_app.fs.get(),
              "AI tools resolve the recovered file connection");
        ai::SshToolBackend aiBackend(*g_app.fs);
        const auto aiResult = aiBackend.runCommand("echo recovered-ai", 8, {});
        check(aiResult.exitCode == 0 && aiResult.output.find("recovered-ai") != std::string::npos,
              "AI command execution works on the recovered connection");
        if (!aiWasOpen) toggleAiPanel();

        // exec 通道连续调用必须稳定（曾经「第一条成功、第二条就超时」）
        for (int i = 0; i < 5; ++i) {
            const std::string command = "echo exec-" + std::to_string(i);
            const RemoteFs::ExecOutcome outcome = g_app.fs->execSync(command, 8000, 4096);
            check(outcome.ok && outcome.output.find("exec-" + std::to_string(i)) != std::string::npos,
                  "repeated exec on the same session keeps working");
        }
        // stderr 也要读掉，否则远端写满管道就卡住（&& 在 cmd 和 sh 下都能用）
        {
            const RemoteFs::ExecOutcome outcome =
                g_app.fs->execSync("echo merged-out && echo merged-err 1>&2 && exit 3", 8000, 4096);
            check(outcome.ok && outcome.output.find("merged-out") != std::string::npos &&
                      outcome.output.find("merged-err") != std::string::npos,
                  "stderr is drained into the output");
            check(outcome.exitCode == 3,
                  ("exit status is reported for exec, got " +
                   std::to_string(outcome.exitCode) + " output=[" + outcome.output + "]").c_str());
        }
    }
}

void sessionButtonBorderRegression() {
    HDC screen = GetDC(g_app.main);
    HDC dc = CreateCompatibleDC(screen);
    const int previousDpi = uiDpi();
    for (int dpi : {96, 144, 192}) {
        setUiDpi(dpi);
        const int width = dp(112), height = dp(32);
        HBITMAP bitmap = CreateCompatibleBitmap(screen, width, height);
        HGDIOBJ old = SelectObject(dc, bitmap);
        const RECT rect{0, 0, width, height};
        fillRect(dc, rect, dlg::bgCard);
        dlg::paintButton(dc, rect, L"", false, false, false, false, true);
        const COLORREF fill = toColorRef(dlg::bgBtn);
        const COLORREF right = GetPixel(dc, width - 1, height / 2);
        const COLORREF bottom = GetPixel(dc, width / 2, height - 1);
        check(right != fill && bottom != fill && right != toColorRef(dlg::bgCard) &&
              bottom != toColorRef(dlg::bgCard),
              "button right and bottom borders remain inside their drawing area");
        SelectObject(dc, old);
        DeleteObject(bitmap);
    }
    setUiDpi(previousDpi);
    DeleteDC(dc);
    ReleaseDC(g_app.main, screen);
}

void sessionMgrLayoutRegression() {
    const sessions::Layout l = sessions::makeLayout();
    const int width = sessions::windowWidth();
    const int height = sessions::windowHeight();

    auto inside = [&](const RECT& r, const char* what) {
        check(r.left >= 0 && r.top >= 0 && r.right <= width && r.bottom <= height, what);
        check(r.right > r.left && r.bottom > r.top, what);
    };
    inside(l.name, "name field inside dialog");
    inside(l.proxyUrl, "proxy url field inside dialog");
    inside(l.proxyUser, "proxy user field inside dialog");
    inside(l.proxyPass, "proxy password field inside dialog");
    inside(l.keepAliveBox, "keepalive checkbox inside dialog");
    inside(l.keepAliveSec, "keepalive interval inside dialog");
    inside(l.hint, "hint block inside dialog");
    inside(l.pwdState, "password state inside dialog");
    inside(l.pwdClear, "clear password button inside dialog");
    inside(l.save, "save button inside dialog");
    inside(l.remove, "delete button inside dialog");
    inside(l.btnNew, "new button inside dialog");
    inside(l.btnClose, "close button inside dialog");
    inside(l.btnConnect, "connect button inside dialog");

    // 纵向顺序：代理两行在备注之后，状态/按钮在代理之后
    check(l.proxyUrl.top >= l.note.bottom, "proxy row sits below note");
    check(l.proxyUser.top >= l.proxyUrl.bottom, "proxy credentials below proxy url");
    check(l.proxyPass.top == l.proxyUser.top, "proxy user and password share a row");
    check(l.proxyUser.right < l.proxyPass.left, "proxy user and password do not overlap");
    check(l.keepAliveSec.top >= l.proxyPass.bottom, "keepalive row below proxy fields");
    check(l.hint.top >= l.keepAliveSec.bottom, "hint sits below keepalive row");
    check(l.pwdState.top >= l.hint.bottom, "password state below hint");
    check(l.save.top >= l.pwdState.bottom, "action buttons below password state");
    check(l.btnNew.top >= l.save.bottom, "bottom buttons below actions");
    check(l.proxyPassLabelX > l.proxyUser.right && l.proxyPassLabelX < l.proxyPass.left,
          "proxy password label sits between the two fields");
}

void panelScrollRegression() {
    ai::ChatPanel panel;
    ai::PanelFonts fonts;
    fonts.ui = g_app.uiFont;
    fonts.bold = g_app.uiFontBold;
    fonts.mono = g_app.font;
    fonts.caption = g_app.tinyFont;
    panel.setFonts(fonts);
    panel.setBounds(RECT{0, 0, 420, 300});

    // 造出明显超过一屏的内容
    for (int i = 0; i < 40; ++i) panel.addUser(L"第 " + std::to_wstring(i) + L" 条消息");

    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, 420, 300);
    HGDIOBJ old = SelectObject(mem, bmp);

    panel.paint(mem);
    check(panel.stickToBottom() && panel.scrollOffset() == 0, "chat starts pinned to the bottom");

    // 滚轮向上 = 看更早内容
    panel.onMouseWheel(WHEEL_DELTA);
    panel.paint(mem);
    check(panel.scrollOffset() > 0, "wheel up scrolls towards older messages");
    check(!panel.stickToBottom(), "scrolling up releases bottom lock");

    // 滚轮向下回到底部后重新锁定
    panel.onMouseWheel(-WHEEL_DELTA);
    panel.paint(mem);
    check(panel.scrollOffset() == 0, "wheel down returns to the bottom");
    check(panel.stickToBottom(), "reaching the bottom re-locks");

    // 滚上去之后新增内容不应该把视图拽回底部
    panel.onMouseWheel(WHEEL_DELTA);
    panel.paint(mem);
    const int parked = panel.scrollOffset();
    panel.addTool(L"读取 /etc/hosts", L"127.0.0.1 localhost", true, L"0.1 KB");
    panel.paint(mem);
    check(panel.scrollOffset() >= parked, "new content does not yank a scrolled-up view");

    // 贴底状态下新增内容要跟随
    panel.onMouseWheel(-10000 * WHEEL_DELTA);
    panel.paint(mem);
    panel.addTool(L"读取 /etc/os-release", L"NAME=Linux", true, L"0.2 KB");
    panel.paint(mem);
    check(panel.scrollOffset() == 0, "new content follows when pinned");

    // 思考过程默认展开
    panel.appendReasoning(L"先看磁盘，再看日志");
    const auto& items = panel.items();
    check(!items.empty() && items.back().kind == ai::ItemKind::Reasoning, "reasoning item created");
    check(items.back().expanded, "reasoning is expanded by default");

    // 输入法组字串：拼音必须看得见，光标要停在组字串内部而不是末尾
    panel.focusInput();
    panel.setInput(L"");
    panel.paint(mem);
    const int emptyCaret = panel.caretRect().left;
    panel.setPreedit(L"nihao", 5);
    check(panel.preedit() == L"nihao", "preedit string is stored");
    panel.paint(mem);
    const int composedCaret = panel.caretRect().left;
    check(composedCaret > emptyCaret, "pinyin pushes the caret right so the composition is visible");
    panel.setPreedit(L"nihao", 2);
    panel.paint(mem);
    check(panel.caretRect().left < composedCaret, "composition caret follows the pinyin cursor");
    panel.setPreedit(L"nihao", 99);  // 越界的组字光标要夹回来
    panel.paint(mem);
    check(panel.caretRect().left == composedCaret, "out-of-range composition caret is clamped");
    panel.clearPreedit();
    check(panel.preedit().empty(), "committing the composition clears the preedit");
    panel.paint(mem);
    check(panel.caretRect().left == emptyCaret, "caret returns to the input after committing");

    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
}

void panelReasoningGroupingRegression() {
    ai::ChatPanel panel;
    panel.appendReasoning(L"first ");
    panel.appendReasoning(L"thought");
    check(panel.items().size() == 1 && panel.items()[0].body == L"first thought",
          "consecutive reasoning deltas stay in a single contiguous group");
    const auto answer = panel.beginAssistant();
    panel.appendAssistant(answer, L"answer");
    panel.appendReasoning(L"second thought");
    check(panel.items().size() == 3 && panel.items()[0].body == L"first thought" &&
              panel.items()[1].kind == ai::ItemKind::Assistant && panel.items()[2].body == L"second thought",
          "reasoning after text creates a new item instead of modifying an older group");
    panel.addTool(L"tool", L"result", true, L"");
    panel.appendReasoning(L"after tool");
    check(panel.items().size() == 5 && panel.items()[3].kind == ai::ItemKind::Tool &&
              panel.items()[4].body == L"after tool" && panel.items()[2].body == L"second thought",
          "a tool boundary keeps subsequent reasoning after the tool card");
    panel.addUser(L"next round");
    panel.appendReasoning(L"new round thought");
    check(panel.items().size() == 7 && panel.items()[5].kind == ai::ItemKind::User &&
              panel.items()[6].body == L"new round thought" && panel.items()[4].body == L"after tool",
          "a new user turn never appends reasoning into the previous turn");
}

void panelReadingAnchorRegression() {
    ai::ChatPanel panel;
    ai::PanelFonts fonts;
    fonts.ui = g_app.uiFont; fonts.bold = g_app.uiFontBold;
    fonts.mono = g_app.font; fonts.caption = g_app.tinyFont;
    panel.setFonts(fonts);
    panel.setBounds(RECT{0, 0, 520, 600});
    for (int i = 0; i < 24; ++i) {
        panel.addUser(L"Question " + std::to_wstring(i) +
                      L" keeps enough wrapping text to exercise an anchor when the panel becomes narrower.");
        const auto answer = panel.beginAssistant();
        panel.appendAssistant(answer, L"Answer " + std::to_wstring(i) +
                              L"\n\nA completed answer with 中文 content before the live tail.");
    }
    const auto tail = panel.beginAssistant();
    panel.appendAssistant(tail, L"The live answer begins here.\n");
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, 520, 700);
    HGDIOBJ old = SelectObject(dc, bitmap);
    panel.paint(dc);
    panel.onMouseWheel(10000 * WHEEL_DELTA);
    panel.paint(dc);
    panel.onMouseWheel(-10 * WHEEL_DELTA);
    panel.paint(dc);
    const RECT view = panel.viewRect();
    std::size_t anchor = 0;
    for (; anchor < panel.items().size(); ++anchor)
        if (panel.itemRectForTest(anchor).bottom > view.top) break;
    check(anchor > 0 && anchor < tail && !panel.stickToBottom(),
          "reading anchor starts in existing history away from the live tail");
    const int anchoredTop = panel.itemRectForTest(anchor).top;
    check(panel.itemRectForTest(tail).top > view.bottom, "the streaming tail is outside the reader's viewport");
    const auto unchanged = [&]() {
        return panel.itemRectForTest(anchor).top == anchoredTop && !panel.stickToBottom();
    };
    std::wstring growth;
    for (int i = 0; i < 120; ++i) growth += L"Additional streamed line " + std::to_wstring(i) + L".\n";
    panel.appendAssistant(tail, growth);
    const RECT composer = panel.composerRect();
    panel.paint(dc, &composer);  // The first layout after hidden/offscreen output may be a caret repaint.
    check(unchanged(), "a late composer repaint cannot move the historical reading position after tail growth");
    panel.paint(dc);
    panel.paint(dc);
    check(unchanged(), "subsequent full repaints never apply the growth compensation twice");
    panel.addTool(L"Read remote file", L"New tool details below the current reading position", true, L"");
    panel.paint(dc);
    check(unchanged(), "a new tool card keeps the historical message at the same screen position");
    panel.addNotice(L"A background task completed.");
    panel.paint(dc);
    check(unchanged(), "a new notice preserves the reading anchor");
    panel.addUser(L"A new user message can arrive while the reader remains in older history.");
    panel.paint(dc);
    check(unchanged(), "adding a new message does not force a scrolled-up reader to the bottom");

    panel.setBounds(RECT{0, 0, 340, 600});
    panel.paint(dc);
    check(unchanged(), "narrowing the panel preserves the same message and local reading offset");
    panel.setBounds(RECT{0, 0, 520, 700});
    panel.paint(dc);
    check(unchanged(), "width and height changes preserve the reading message instead of its distance from the bottom");
    panel.onMouseWheel(-WHEEL_DELTA);
    panel.paint(dc);
    check(panel.itemRectForTest(anchor).top != anchoredTop,
          "reading anchors never prevent an explicit user scroll");
    panel.onMouseWheel(-10000 * WHEEL_DELTA);
    panel.paint(dc);
    check(panel.stickToBottom() && panel.scrollOffset() == 0, "scrolling back to the bottom resumes normal following");
    const auto next = panel.beginAssistant();
    panel.appendAssistant(next, growth);
    panel.paint(dc);
    check(panel.stickToBottom() && panel.scrollOffset() == 0, "a pinned reader continues following streamed output");

    panel.onMouseWheel(WHEEL_DELTA);
    panel.paint(dc);
    panel.addApproval(L"Confirm remote command", L"echo test", false);
    panel.paint(dc);
    check(panel.stickToBottom() && panel.scrollOffset() == 0,
          "a pending approval intentionally remains visible even when the reader had scrolled up");
    panel.onMouseWheel(WHEEL_DELTA);
    panel.paint(dc);
    panel.clear();
    panel.paint(dc);
    check(panel.items().empty() && panel.scrollOffset() == 0 && panel.stickToBottom(),
          "clearing history removes stale anchors and resets normal bottom following");
    panel.addUser(L"short");
    panel.paint(dc);
    check(!panel.contentOverflows() && panel.scrollOffset() == 0, "short content starts without a stale historical offset");
    const auto overflow = panel.beginAssistant();
    panel.appendAssistant(overflow, growth);
    panel.paint(dc);
    check(panel.contentOverflows() && panel.scrollOffset() == 0 && panel.stickToBottom(),
          "the first transition from short content to overflow keeps the normal pinned behavior");
    SelectObject(dc, old); DeleteObject(bitmap); DeleteDC(dc); ReleaseDC(nullptr, screen);
}

void aiTabRegression() {    auto visible = [](HWND window) {
        return window != nullptr &&
               (GetWindowLongPtrW(window, GWL_STYLE) & WS_VISIBLE) != 0;
    };

    toggleAiPanel();
    ai::AiTab* docked = g_app.aiTab;
    check(docked != nullptr, "AI dock panel is created");
    check(g_app.aiOpen, "Ctrl+J opens the docked panel");
    check(visible(docked->window()), "docked panel is visible");

    RECT dockRect{}; GetWindowRect(docked->window(), &dockRect);
    const int dockWidth = dockRect.right - dockRect.left;
    // 窗口只有 900px 宽时，给终端留出最小宽度后 AI 面板会落到下限 280
    check(dockWidth >= 270 && dockWidth < 600,
          ("docked panel keeps a bounded width, got " + std::to_string(dockWidth)).c_str());

    setAiPanelFull(true);
    check(g_app.aiFull, "full screen flag is set");
    RECT fullRect{}; GetWindowRect(docked->window(), &fullRect);
    check(fullRect.right - fullRect.left > dockWidth, "full screen is wider than docked");

    // 全屏下直接关面板：必须连带退出全屏，否则窗口布局会把会话控件永久隐藏
    toggleAiPanel();
    check(!g_app.aiOpen && !g_app.aiFull,
          "closing while full screen also clears the full screen flag");
    check(visible(g_app.term) && visible(g_app.list),
          "terminal and file list come back after closing the full screen panel");
    toggleAiPanel();
    check(g_app.aiOpen && !g_app.aiFull, "the panel reopens docked, not full screen");
    RECT reopened{}; GetWindowRect(docked->window(), &reopened);
    check(reopened.right - reopened.left <= dockWidth + dp(8),
          "the reopened panel keeps the docked width");

    setAiPanelFull(true);
    setAiPanelFull(false);
    check(!g_app.aiFull, "back to docked mode");

    // 面板是全局的一份：新开标签不会新建面板，也不会把它藏起来
    newSessionTab();
    check(g_app.aiTab == docked, "a new session keeps the same global AI panel");
    check(visible(docked->window()), "the panel stays visible on the new tab");
    check(g_app.aiTab->hostLabel() != L"", "the panel has a host label for the new tab");

    for (std::size_t i = 0; i < g_tabs.size(); ++i) {
        if (g_tabs[i] && g_tabs[i]->tabId == g_app.tabId) continue;
        switchSessionTab(i);
        break;
    }
    check(g_app.aiTab == docked && visible(docked->window()),
          "switching tabs keeps the single panel");

    toggleAiPanel();
    check(!g_app.aiOpen && !visible(docked->window()), "Ctrl+J hides the docked panel");
    toggleAiPanel();
    check(g_app.aiOpen && visible(docked->window()), "Ctrl+J reopens it");

    // 关掉一个标签也不会把面板一起销毁
    const std::size_t closedTab = g_activeTab;
    closeSessionTab(closedTab);
    check(g_app.aiTab == docked, "closing a session keeps the global AI panel");
    if (g_app.aiOpen) toggleAiPanel();  // 留下干净状态给后面的用例
}

void aiStreamQueueRegression() {
    ai::AiTabContext context;
    context.uiFont = g_app.uiFont; context.boldFont = g_app.uiFontBold;
    context.monoFont = g_app.font; context.captionFont = g_app.tinyFont;
    using Tab = std::unique_ptr<ai::AiTab, decltype(&ai::AiTab::destroy)>;
    const auto create = [&]() {
        Tab tab(ai::AiTab::create(g_app.main, context), &ai::AiTab::destroy);
        check(tab != nullptr, "create a panel for deterministic stream-queue checks");
        tab->setBounds(RECT{0, 0, 460, 640});
        return tab;
    };
    const auto pump = [](ai::AiTab& tab) {
        MSG message{};
        while (PeekMessageW(&message, tab.window(), 0, 0, PM_REMOVE))
            DispatchMessageW(&message);
    };
    const auto assistantText = [](const ai::AiTab& tab) {
        std::wstring text;
        for (const auto& item : tab.transcript())
            if (item.kind == ai::ItemKind::Assistant) text += item.body;
        return text;
    };

    {
        auto tab = create();
        check(!tab->visualTimersActiveForTest(), "a never-shown panel starts without visual timers");
        tab->enqueueStreamForTest(L"prefix");
        check(tab->pendingStreamForTest() == 6 && tab->flushPostedForTest(),
              "the first stream prefix owns one pending flush notification");
        tab->flushStreamForTest([&]() { tab->enqueueStreamForTest(L"suffix"); });
        check(assistantText(*tab) == L"prefix" && tab->pendingStreamForTest() == 6 && tab->flushPostedForTest(),
              "a delta arriving immediately after detach retains its own pending wake-up");
        tab->flushStreamForTest();
        pump(*tab);
        check(assistantText(*tab) == L"prefixsuffix" && tab->pendingStreamForTest() == 0 &&
                  !tab->flushPostedForTest() && !tab->visualTimersActiveForTest(),
              "coalesced notifications deliver every character once and leave no hidden frame timer");
    }
    {
        auto tab = create();
        tab->enqueueStreamForTest(L"before tool");
        tab->enqueueToolForTest(L"tool boundary", L"tool result");
        tab->enqueueStreamForTest(L"before approval");
        tab->enqueueApprovalForTest(L"approval boundary", L"review this operation");
        tab->enqueueStreamForTest(L"after approval");
        pump(*tab);
        const auto& items = tab->transcript();
        check(items.size() == 5 && items[0].kind == ai::ItemKind::Assistant && items[0].body == L"before tool" &&
                  items[1].kind == ai::ItemKind::Tool && items[1].body == L"tool result" &&
                  items[2].kind == ai::ItemKind::Assistant && items[2].body == L"before approval" &&
                  items[3].kind == ai::ItemKind::Approval && items[4].kind == ai::ItemKind::Assistant &&
                  items[4].body == L"after approval",
              "one queued batch preserves text/tool/text/approval/text order before any UI dispatch");
        check(tab->pendingStreamForTest() == 0 && !tab->flushPostedForTest(),
              "structural events never strand a later text delta behind an obsolete notification");
    }
    {
        auto tab = create();
        tab->enqueueStreamForTest(L"reason one", true);
        tab->enqueueStreamForTest(L"answer one");
        tab->enqueueStreamForTest(L"reason two", true);
        tab->enqueueToolForTest(L"tool", L"result");
        tab->enqueueStreamForTest(L"answer two");
        pump(*tab);
        const auto& items = tab->transcript();
        check(items.size() == 5 && items[0].kind == ai::ItemKind::Reasoning && items[0].body == L"reason one" &&
                  items[1].kind == ai::ItemKind::Assistant && items[1].body == L"answer one" &&
                  items[2].kind == ai::ItemKind::Reasoning && items[2].body == L"reason two" &&
                  items[3].kind == ai::ItemKind::Tool && items[4].body == L"answer two",
              "alternating reasoning and answer segments retain their visible semantic boundaries");
    }
    {
        auto tab = create();
        tab->enqueueStreamForTest(L"stale prefix");
        tab->enqueueToolForTest(L"stale tool");
        tab->flushStreamForTest([&]() {
            tab->resetStreamForTest();
            tab->enqueueStreamForTest(L"fresh turn");
        });
        tab->flushStreamForTest();
        pump(*tab);
        check(tab->transcript().size() == 1 && assistantText(*tab) == L"fresh turn",
              "resetting a conversation rejects the already-detached old text and structural prefix");
    }
    {
        auto tab = create();
        tab->show(true);
        check(tab->visualTimersActiveForTest(), "a shown standalone panel can model active visual work");
        const std::wstring first(4096, L'a'), second(1024, L'b'), minimized(1024, L'c');
        tab->enqueueStreamForTest(first);
        tab->flushStreamForTest();
        tab->show(false);
        check(assistantText(*tab) == first && !tab->visualTimersActiveForTest(),
              "hiding flushes reveal buffers once and stops repaint/reveal/caret timers");
        tab->enqueueStreamForTest(second);
        tab->flushStreamForTest();
        pump(*tab);
        check(assistantText(*tab) == first + second && !tab->visualTimersActiveForTest(),
              "hidden streaming appends complete batches without scheduling animation frames");
        tab->setHostVisible(false);
        tab->show(true);
        tab->enqueueStreamForTest(minimized);
        tab->flushStreamForTest();
        pump(*tab);
        check(assistantText(*tab) == first + second + minimized && !tab->visualTimersActiveForTest(),
              "a minimized host keeps the conversation current with no visual timers");
        tab->setHostVisible(true);
        check(assistantText(*tab) == first + second + minimized && tab->visualTimersActiveForTest(),
              "restoring the host synchronizes complete content and resumes visual work");
        tab->show(false);
        pump(*tab);
        check(!tab->visualTimersActiveForTest() && tab->pendingStreamForTest() == 0,
              "closing again leaves no stale text or permanent visual timer");
    }
}

// 停靠 AI 面板会把终端压窄：必须折行（不是截断），收起后要能并回原样
void terminalDockReflowRegression() {
    std::string original;
    for (int i = 0; i < 120; ++i) original.push_back(static_cast<char>('a' + i % 26));
    g_app.termData.reset();
    g_app.termData.feed(original);
    const int colsWide = g_app.termData.cols();
    check(colsWide > 0, "terminal reports a column count");

    toggleAiPanel();
    check(g_app.aiOpen, "AI panel is docked for the reflow check");
    const int colsDocked = g_app.termData.cols();
    check(colsDocked > 0 && colsDocked < colsWide, "docking the AI panel narrows the terminal");
    check(g_app.termData.cols() == colsDocked, "terminal keeps the docked width while the panel is open");

    toggleAiPanel();
    check(!g_app.aiOpen, "panel closed again");
    check(g_app.termData.cols() == colsWide, "terminal width returns after closing the panel");

    std::string joined;
    for (std::size_t i = 0; i < g_app.termData.lineCount(); ++i)
        joined += g_app.termData.plainLine(i);
    check(joined.compare(0, original.size(), original) == 0,
          "terminal text survives narrowing and widening");
}

// 远端会话历史：打开面板自动接上最近一次，点「历史」按钮能切换到旧对话
class ProbeSessionBackend : public ai::ToolBackend {
public:
    std::map<std::string, std::string> files;
    std::atomic<int> bodyReads{0};
    std::atomic<int> metadataReads{0};
    std::atomic<bool> holdBodyReads{false};
    std::atomic<bool> bodyReadWaiting{false};
    std::atomic<bool> holdListings{false};
    std::atomic<bool> listingWaiting{false};

    std::string homeDir() override { return "/home/probe"; }
    bool makeDir(const std::string&, std::string&) override { return true; }
    CommandResult runCommand(const std::string&, int, const std::string&) override {
        return CommandResult{};
    }
    bool readFile(const std::string& path, std::size_t, std::string& out, bool& truncated,
                  std::string& error, const std::string&) override {
        if (endsWith(path, ".meta.json")) ++metadataReads;
        else {
            ++bodyReads;
            if (holdBodyReads.load()) {
                bodyReadWaiting = true;
                // 有限等待，探针断言失败时也不会把清理线程永久卡住。
                for (int i = 0; i < 3000 && holdBodyReads.load(); ++i) Sleep(1);
                bodyReadWaiting = false;
            }
        }
        const auto it = files.find(path);
        if (it == files.end()) {
            error = "missing " + path;
            return false;
        }
        out = it->second;
        truncated = false;
        return true;
    }
    bool writeFile(const std::string& path, const std::string& content, std::string&,
                   const std::string&) override {
        files[path] = content;
        return true;
    }
    bool listDir(const std::string& path, std::vector<ai::DirEntryView>& out, std::string&,
                 const std::string&) override {
        if (holdListings.load()) {
            listingWaiting = true;
            for (int i = 0; i < 3000 && holdListings.load(); ++i) Sleep(1);
            listingWaiting = false;
        }
        const std::string prefix = path + "/";
        for (const auto& entry : files) {
            if (entry.first.compare(0, prefix.size(), prefix) != 0) continue;
            const std::string name = entry.first.substr(prefix.size());
            if (name.find('/') != std::string::npos) continue;
            ai::DirEntryView view;
            view.name = name;
            view.size = entry.second.size();
            out.push_back(view);
        }
        return true;
    }
};

void aiSessionHistoryRegression() {
    ProbeSessionBackend store;
    const std::string dir = "/home/probe/.rshell/sessions";

    ai::SessionRecord older;
    older.title = "旧对话";
    older.tags = {"nginx"};
    older.created = older.updated = 1700000000;
    older.messages.push_back({true, "旧的问题"});
    older.messages.push_back({false, "旧回答"});

    ai::SessionRecord newer;
    newer.title = "新对话";
    newer.tags = {"磁盘"};
    newer.created = newer.updated = 1700003600;
    newer.messages.push_back({true, "新的问题"});
    newer.messages.push_back({false, "新回答"});

    std::string saveError;
    check(ai::writeSessionFile(store, dir, ai::sessionFileName(older, older.created), older, saveError),
          "older history and its summary are stored");
    check(ai::writeSessionFile(store, dir, ai::sessionFileName(newer, newer.created), newer, saveError),
          "newer history and its summary are stored");

    ai::AiTabContext context;
    context.uiFont = g_app.uiFont;
    context.boldFont = g_app.uiFontBold;
    context.monoFont = g_app.font;
    context.captionFont = g_app.tinyFont;
    context.hosts = [&store]() {
        ai::AiHostInfo host;
        host.id = 7;
        host.label = L"probe-host";
        host.store = std::shared_ptr<ai::ToolBackend>(&store, [](ai::ToolBackend*) {});
        return std::vector<ai::AiHostInfo>{host};
    };
    context.activeHostId = []() { return static_cast<std::uintptr_t>(7); };
    std::vector<std::wstring> labels;
    int picks = 0;
    context.pickFromList = [&](POINT, const std::vector<std::wstring>& list) {
        labels = list;
        ++picks;
        check(store.bodyReads.load() == 1, "opening the picker does not fetch conversation bodies");
        return 1;  // 选第二行（较旧的那段）
    };

    ai::AiTab* tab = ai::AiTab::create(g_app.main, context);
    check(tab != nullptr, "history panel is created");
    tab->setBounds(RECT{0, 0, 460, 640});
    tab->show(true);

    // 打开面板自动接上最近的「新对话」
    waitUntil([&]() { return tab->transcript().size() >= 2; },
              "the newest conversation is restored automatically");
    check(tab->transcript().front().kind == ai::ItemKind::User, "restored log starts with the user turn");
    check(tab->transcript().front().body == L"新的问题", "the newest conversation is the one restored");
    check(store.bodyReads.load() == 1, "auto-restore only reads the latest body");
    store.holdBodyReads = true;

    // 「历史」按钮：连上主机才有，点一下弹列表。
    // 探针窗口是隐藏的，RedrawWindow 不会派发 WM_PAINT，所以直接发一次让面板算出按钮位置。
    SendMessageW(tab->window(), WM_PAINT, 0, 0);
    const RECT button = tab->historyButton();
    check(!IsRectEmpty(&button), "the history button appears once a host is connected");
    const LPARAM at = MAKELPARAM((button.left + button.right) / 2, (button.top + button.bottom) / 2);
    SendMessageW(tab->window(), WM_LBUTTONDOWN, MK_LBUTTON, at);
    SendMessageW(tab->window(), WM_LBUTTONUP, 0, at);
    waitUntil([&]() { return picks == 1; }, "clicking history asks the host for a picker");
    check(labels.size() == 2, "the picker lists both stored conversations");
    check(labels[0].find(L"新对话") != std::wstring::npos, "newest conversation is listed first");
    check(labels[0].find(L"2 条") != std::wstring::npos, "list shows the message count");
    check(labels[0].find(L"#磁盘") != std::wstring::npos, "list shows the tags");
    check(store.metadataReads.load() == 2, "the list reads only the two small metadata files");
    waitUntil([&]() { return store.bodyReadWaiting.load(); }, "selected body is read in the background");
    check(tab->transcript().front().body == L"新的问题", "the current log remains while the chosen body loads");
    check(tab->statusForTest() == L"载入历史对话…", "the loading state stays responsive");
    store.holdBodyReads = false;

    // 选第二行 → 换成旧对话
    waitUntil([&]() { return tab->transcript().front().body == L"旧的问题"; },
              "picking an older conversation replaces the log");
    check(tab->transcript().size() == 2, "the replaced log holds the stored turns only");
    check(store.bodyReads.load() == 2, "selection fetches exactly one additional body");

    // Close while metadata is still loading. A joined fake loader gives an
    // exact barrier before dispatching its late SessionList event.
    // applySession cleared the hit list; hidden windows do not repaint it automatically.
    HDC screen = GetDC(nullptr), historyDc = CreateCompatibleDC(screen);
    HBITMAP historyBitmap = CreateCompatibleBitmap(screen, 460, 640);
    HGDIOBJ historyOld = SelectObject(historyDc, historyBitmap);
    tab->paintForTest(historyDc);
    SelectObject(historyDc, historyOld); DeleteObject(historyBitmap); DeleteDC(historyDc); ReleaseDC(nullptr, screen);
    const RECT refreshedButton = tab->historyButton();
    check(!IsRectEmpty(&refreshedButton), "restored history renders its current history-button hit area");
    const LPARAM nextHistory = MAKELPARAM((refreshedButton.left + refreshedButton.right) / 2,
                                          (refreshedButton.top + refreshedButton.bottom) / 2);
    store.holdListings = true;
    SendMessageW(tab->window(), WM_LBUTTONDOWN, MK_LBUTTON, nextHistory);
    SendMessageW(tab->window(), WM_LBUTTONUP, 0, nextHistory);
    waitUntil([&]() { return store.listingWaiting.load(); }, "history lookup is held before its result is delivered");
    tab->show(false);
    store.holdListings = false;
    tab->waitSessionReadForTest();
    tab->flushStreamForTest();
    MSG pending{};
    while (PeekMessageW(&pending, tab->window(), 0, 0, PM_REMOVE)) DispatchMessageW(&pending);
    check(picks == 1 && !tab->visualTimersActiveForTest(),
          "a history lookup finishing after close cannot open a hidden popup or restart frame timers");
    tab->show(true);
    tab->flushStreamForTest();
    while (PeekMessageW(&pending, tab->window(), 0, 0, PM_REMOVE)) DispatchMessageW(&pending);
    check(picks == 1 && tab->transcript().size() == 2 && tab->transcript().front().body == L"旧的问题",
          "reopening cannot resurrect the old history menu or replace the current conversation");

    ai::AiTab::destroy(tab);
}

// 保险库已锁时点「解锁」，用户在密码框上点「取消」不能跳进 AI 设置表单
void aiUnlockCancelRegression() {
    ai::AiTabContext context;
    context.vault = &g_app.vault;
    context.uiFont = g_app.uiFont;
    context.boldFont = g_app.uiFontBold;
    context.monoFont = g_app.font;
    context.captionFont = g_app.tinyFont;
    context.vaultPresent = []() { return true; };

    int prompts = 0;
    context.ensureVaultUnlocked = [&prompts]() { ++prompts; return false; };  // 用户点了取消
    ai::AiTab* cancelled = ai::AiTab::create(g_app.main, context);
    check(cancelled != nullptr, "standalone AI tab is created");
    cancelled->setBounds(RECT{0, 0, 420, 600});
    cancelled->startSettings(true);
    check(prompts == 1, "the unlock prompt is shown once");
    check(!cancelled->settingsOpen(), "cancelling the unlock prompt keeps the settings form closed");

    // 没有 vault.dat 时不该弹解锁框，直接进设置页填 Key
    int promptsWithoutVault = 0;
    ai::AiTabContext noVault = context;
    noVault.vaultPresent = []() { return false; };
    noVault.ensureVaultUnlocked = [&promptsWithoutVault]() { ++promptsWithoutVault; return false; };
    ai::AiTab* direct = ai::AiTab::create(g_app.main, noVault);
    check(direct != nullptr, "second standalone AI tab is created");
    direct->setBounds(RECT{0, 0, 420, 600});
    direct->startSettings(true);
    check(promptsWithoutVault == 0, "no unlock prompt when the vault file does not exist");
    check(direct->settingsOpen(), "without a vault the settings form opens directly");

    // 窄面板和高 DPI 下，下拉框要可用，滚轮和子输入框都能带表单滚到保存按钮。
    ai::AiTabContext compact = noVault;
    compact.settingsDpiOverrideForTest = 144;
    ai::AiTab* compactTab = ai::AiTab::create(g_app.main, compact);
    check(compactTab != nullptr, "small high-DPI settings panel is created");
    compactTab->setBounds(RECT{0, 0, 300, 240});
    compactTab->startSettings(false);
    check(compactTab->settingsMaxScrollForTest() > 0, "small high-DPI settings can scroll");
    HWND provider = compactTab->settingsProviderComboForTest();
    HWND search = compactTab->settingsSearchComboForTest();
    check(provider && search && SendMessageW(provider, CB_GETCOUNT, 0, 0) == 4 &&
          SendMessageW(search, CB_GETCOUNT, 0, 0) == 3, "provider and search choices use dropdowns");
    SendMessageW(provider, CB_SETCURSEL, 1, 0);
    SendMessageW(compactTab->window(), WM_COMMAND, MAKEWPARAM(0, CBN_SELCHANGE), reinterpret_cast<LPARAM>(provider));
    wchar_t baseUrl[512]{};
    GetWindowTextW(compactTab->settingsEditForTest(), baseUrl, 512);
    check(wcsstr(baseUrl, L"opencode.ai") != nullptr, "selecting a provider fills its API address");
    SendMessageW(search, CB_SETCURSEL, 2, 0);
    SendMessageW(compactTab->window(), WM_COMMAND, MAKEWPARAM(0, CBN_SELCHANGE), reinterpret_cast<LPARAM>(search));
    HWND edit = compactTab->settingsEditForTest();
    check(edit != nullptr, "settings edit exists");
    RECT editRect{};
    GetWindowRect(edit, &editRect);
    HDC editDc = GetDC(edit);
    HFONT editFont = reinterpret_cast<HFONT>(SendMessageW(edit, WM_GETFONT, 0, 0));
    HGDIOBJ oldFont = editFont ? SelectObject(editDc, editFont) : nullptr;
    TEXTMETRICW editMetrics{};
    GetTextMetricsW(editDc, &editMetrics);
    if (oldFont) SelectObject(editDc, oldFont);
    ReleaseDC(edit, editDc);
    check(editRect.bottom - editRect.top >= editMetrics.tmHeight &&
          editRect.bottom - editRect.top <= editMetrics.tmHeight + 2 * GetSystemMetrics(SM_CYEDGE) + 3,
          "high-DPI single-line input fits the font without excess vertical space");
    for (int i = 0; i < 30; ++i)
        SendMessageW(edit, WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<WORD>(-WHEEL_DELTA)), 0);
    const RECT save = compactTab->settingsSaveRectForTest();
    check(compactTab->settingsScrollForTest() == compactTab->settingsMaxScrollForTest() &&
          save.top >= 0 && save.bottom <= 240 && save.right <= 300,
          "wheel over an edit reaches the visible save button");
    const char* oldConfig = std::getenv("RSHELL_AI_CONFIG");
    const std::string previousConfig = oldConfig ? oldConfig : "";
    const auto tempConfig = std::filesystem::temp_directory_path() /
        ("rshell-layout-save-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()) + ".ini");
    _putenv_s("RSHELL_AI_CONFIG", pathToUtf8(tempConfig).c_str());
    SendMessageW(compactTab->window(), WM_LBUTTONUP, 0,
                 MAKELPARAM((save.left + save.right) / 2, (save.top + save.bottom) / 2));
    check(!compactTab->settingsOpen(), "save remains clickable after scrolling");
    const auto saved = ai::loadAiSettings(pathToUtf8(tempConfig));
    check(saved.provider == "opencode-go" && saved.searchProvider == "exa",
          "dropdown selections persist when settings are saved");
    _putenv_s("RSHELL_AI_CONFIG", previousConfig.c_str());
    std::error_code cleanupError;
    std::filesystem::remove(tempConfig, cleanupError);

    ai::AiTab::destroy(cancelled);
    ai::AiTab::destroy(direct);
    ai::AiTab::destroy(compactTab);
}

// 状态栏详情浮窗：悬停时出现，鼠标在状态栏内继续移动不应把它抖没
void statusHintRegression() {
    RECT client{};
    GetClientRect(g_app.main, &client);
    const int statusY = client.bottom - dp(8);
    const int bodyY = client.bottom / 2;
    const auto hover = [&](int x, int y) {
        SendMessageW(g_app.main, WM_MOUSEMOVE, 0, MAKELPARAM(x, y));
        SendMessageW(g_app.main, WM_MOUSEHOVER, 0, MAKELPARAM(x, y));
    };
    const auto hintShown = []() {
        return statusui::hint() != nullptr && IsWindowVisible(statusui::hint()) != FALSE;
    };

    hover(client.right / 2, statusY);
    check(statusui::hint() != nullptr, "hovering the status bar creates the details popup");
    check(hintShown(), "the details popup is visible after the hover delay");

    // 手指轻微移动（还在状态栏里）不能让它一闪而过
    SendMessageW(g_app.main, WM_MOUSEMOVE, 0, MAKELPARAM(client.right / 2 + 6, statusY - 2));
    check(hintShown(), "moving inside the status bar keeps the popup visible");

    // 移出状态栏才收起
    SendMessageW(g_app.main, WM_MOUSEMOVE, 0, MAKELPARAM(client.right / 2, bodyY));
    check(!hintShown(), "leaving the status bar hides the popup");
}

// 状态栏模块：文案、几何和详情窗都吃 State，跟真实连接无关 —— 构造状态逐块验证
void statusBarRegression() {
    statusui::State state;
    state.height = dp(30);
    state.fonts.ui = g_app.uiFont;
    state.termCols = 120;
    state.termRows = 30;
    state.termScrollback = 7;
    state.fontSize = 14;

    // 左侧连接文案：每种连接状态各说各的
    check(statusui::connectionText(state) == L"终端已断开", "disconnected status reads plainly");
    state.connecting = true;
    check(statusui::connectionText(state) == L"终端连接中", "connecting status reads plainly");
    state.connecting = false;
    state.shellRunning = true;
    check(statusui::connectionText(state) == L"终端已连 · 文件连接中",
          "connected terminal without a file channel says so");
    state.fsReady = true;
    check(statusui::connectionText(state).find(L"终端已连 · 文件已连") != std::wstring::npos,
          "both channels up reads as connected");
    state.session = "work-host";
    check(statusui::connectionText(state).find(L" · work-host") != std::wstring::npos,
          "session name trails the connection text");
    state.fsReady = false;
    state.fsRecoveryPending = true;
    check(statusui::connectionText(state).find(L"文件重试中") != std::wstring::npos,
          "file retry is called out separately");
    state.fsRecoveryPending = false;
    state.fsFailed = true;
    state.fsError = "subsystem unavailable";
    check(statusui::connectionText(state).find(L"文件失败") != std::wstring::npos,
          "file failure is called out");

    // 指标文案：负载 / CPU / 内存 / 磁盘 / 延迟各就各位；无效指标不出文字
    RemoteStats stats;
    stats.valid = true;
    stats.host = "10.0.0.1";
    stats.os = "Linux";
    stats.cores = 4;
    stats.load1 = 0.5;
    stats.load5 = 1.5;
    stats.load15 = 2.5;
    stats.cpuPercent = 12.5;
    stats.memTotalKb = 2 * 1048576;
    stats.memAvailKb = 1048576;
    stats.diskTotalKb = 4194304;
    stats.diskUsedKb = 1048576;
    stats.latencyMs = 7;
    state.stats = &stats;
    const std::wstring line = statusui::statsLine(stats);
    check(line.find(L"负载 0.50") != std::wstring::npos && line.find(L"CPU 13%") != std::wstring::npos &&
              line.find(L"内存 1.0G/2.0G") != std::wstring::npos &&
              line.find(L"磁盘 25%") != std::wstring::npos && line.find(L"7 ms") != std::wstring::npos,
          "stats line carries every sampled part");
    stats.valid = false;
    check(statusui::statsLine(stats).empty(), "invalid stats produce no text");
    stats.valid = true;

    // 紧凑指标：宽度不够时先丢磁盘、再从尾部丢
    RECT client{};
    GetClientRect(g_app.main, &client);
    HDC dc = GetDC(g_app.main);
    const std::wstring wide = statusui::compactStatsText(dc, state, client.right);
    const std::wstring narrow = statusui::compactStatsText(dc, state, dp(24));
    ReleaseDC(g_app.main, dc);
    check(wide.find(L"磁盘 25%") != std::wstring::npos && wide.find(L"采样 7ms") != std::wstring::npos,
          "wide status bar keeps every compact part");
    check(narrow.size() < wide.size() && narrow.find(L"磁盘") == std::wstring::npos,
          "narrow status bar drops the least useful parts first");

    // 详情全文：文件通道错误、提示、采样说明与保险库三档
    state.noticeActive = true;
    state.notice = L"已保存口令";
    const std::wstring details = statusui::detailsText(state);
    check(details.find(L"文件通道：subsystem unavailable") != std::wstring::npos &&
              details.find(L"已保存口令") != std::wstring::npos &&
              details.find(L"10.0.0.1 · Linux · 4 核") != std::wstring::npos &&
              details.find(L"不等同于纯网络 RTT") != std::wstring::npos,
          "details carry the file-channel error, notice and sampling note");
    state.vaultFile = true;
    check(statusui::detailsText(state).find(L"保险库已锁定") != std::wstring::npos,
          "locked vault is reported as locked");
    state.vaultFile = false;
    check(statusui::detailsText(state).find(L"保险库未创建") != std::wstring::npos,
          "missing vault file is reported as absent");
    state.vaultUnlocked = true;
    check(statusui::detailsText(state).find(L"保险库已解锁：密钥仍在内存中") != std::wstring::npos,
          "unlocked vault says the key stays in memory");
    state.vaultUnlocked = false;
    transfersui::Panel panel;
    transfersui::Task failedTask;
    failedTask.id = 7;
    failedTask.state = transfersui::State::Failed;
    panel.tasks.push_back(failedTask);
    state.transfers = &panel;
    check(statusui::detailsText(state).find(L"存在失败传输") != std::wstring::npos,
          "failed transfers are mentioned in the details");

    // 几何：块从左到右排好、互不重叠；重连按钮按状态出现消失
    state.transfers = nullptr;
    state.sessionSelected = true;
    state.shellRunning = false;
    state.fsFailed = false;
    const RECT roomy{0, 0, dp(900), dp(500)};
    const statusui::Layout plain = statusui::statusGeometry(state, roomy);
    check(!IsRectEmpty(&plain.reconnect) && IsRectEmpty(&plain.vault),
          "disconnected with a session selected offers reconnect and no vault block");
    state.vaultUnlocked = true;
    const statusui::Layout unlocked = statusui::statusGeometry(state, roomy);
    check(!IsRectEmpty(&unlocked.vault) && unlocked.vault.right <= unlocked.transfer.left &&
              unlocked.reconnect.right <= unlocked.vault.left,
          "vault block sits between the transfer chip and the reconnect button");
    state.vaultUnlocked = false;
    state.connecting = true;
    const statusui::Layout connectingLayout = statusui::statusGeometry(state, roomy);
    check(IsRectEmpty(&connectingLayout.reconnect),
          "connecting suppresses the reconnect button");
    state.connecting = false;
    state.shellRunning = true;
    state.fsFailed = true;
    const statusui::Layout fileFailedLayout = statusui::statusGeometry(state, roomy);
    check(!IsRectEmpty(&fileFailedLayout.reconnect),
          "failed file channel offers retry on the status bar");
    state.fsRecoveryPending = true;
    const statusui::Layout retryingLayout = statusui::statusGeometry(state, roomy);
    check(IsRectEmpty(&retryingLayout.reconnect),
          "automatic retry in flight suppresses the retry button");
    state.fsRecoveryPending = false;

    // 错误提示才有收起按钮；中间内容列永远不越过传输胶囊
    state.shellRunning = false;
    state.fsFailed = false;
    state.sessionSelected = false;
    state.noticeError = true;
    state.notice = L"保存失败";
    const RECT narrowRoom{0, 0, dp(760), dp(460)};
    const statusui::Layout squeezed = statusui::statusGeometry(state, narrowRoom);
    check(!IsRectEmpty(&squeezed.dismiss) && squeezed.content.right <= squeezed.transfer.left &&
              squeezed.connection.right <= squeezed.content.left,
          "error notice gets a dismiss button and columns never cross");
    state.noticeError = false;
    const statusui::Layout quietLayout = statusui::statusGeometry(state, narrowRoom);
    check(IsRectEmpty(&quietLayout.dismiss),
          "non-error notice gets no dismiss button");

    // 列表下标 -> 任务号：越界一律返回 0
    transfersui::Panel tasks;
    transfersui::Task numbered;
    numbered.id = 42;
    tasks.tasks.push_back(numbered);
    check(statusui::transferIdAt(tasks, 0) == 42 && statusui::transferIdAt(tasks, -1) == 0 &&
              statusui::transferIdAt(tasks, 5) == 0 &&
              statusui::transferIdAt(transfersui::Panel{}, 0) == 0,
          "transfer ids resolve in range and nowhere out of it");

    // 胶囊命中区跟着几何走；详情窗只在点位于状态栏里时出现
    RECT real{};
    GetClientRect(g_app.main, &real);
    const statusui::Layout live = statusui::statusGeometry(state, real);
    const POINT chipCenter{(live.transfer.left + live.transfer.right) / 2,
                           (live.transfer.top + live.transfer.bottom) / 2};
    check(statusui::hitTransfers(tasks, state, g_app.main, chipCenter).chip,
          "the chip hit area follows the status geometry");
    check(!statusui::hitTransfers(tasks, state, g_app.main, POINT{dp(4), dp(4)}).chip,
          "a point far from the chip is not a chip hit");
    statusui::hideStatusHint();
    statusui::showStatusHint(g_app.inst, g_app.main,
                             POINT{real.right / 2, real.bottom - dp(2)}, statusBarState());
    check(IsWindowVisible(statusui::hint()) != FALSE, "hint above the status bar is shown");
    statusui::hideStatusHint();
    check(IsWindowVisible(statusui::hint()) == FALSE, "hideStatusHint collapses it again");
    statusui::showStatusHint(g_app.inst, g_app.main, POINT{real.right / 2, real.top + dp(2)},
                             statusBarState());
    check(IsWindowVisible(statusui::hint()) == FALSE, "a point outside the status bar shows nothing");
}

// 断线自动重连：排程 / 取消 / 凭据保留
void autoReconnectRegression() {
    Session target;
    target.name = "auto-reconnect-probe";
    target.host = "127.0.0.1";
    target.port = 1;  // 不会真的连上，测试在定时器触发前就取消
    g_app.store.upsert(target);
    g_app.currentSession = target.name;
    g_app.currentPassword.assign(L"probe-secret");

    check(armAutoReconnect(), "auto reconnect arms after a network drop");
    check(g_app.reconnectPending, "reconnect is pending");
    check(g_app.reconnectAttempt == 1, "the first retry is already scheduled");
    check(g_app.reconnectTimerSet, "the retry timer is running");
    check(g_app.currentPassword.reveal() == L"probe-secret",
          "credentials are kept for the retry window");

    cancelAutoReconnect(true);
    check(!g_app.reconnectPending && !g_app.reconnectTimerSet, "cancel stops the retry");
    check(g_app.currentPassword.reveal().empty(), "cancel wipes the retained password");
}

// 高延迟下列目录：从发出请求到结果回来之间，面板要处于「正在加载」
void fsLoadingRegression() {
    const UINT_PTR connection = g_app.connectionId;
    g_app.fsReady = true;
    g_app.store.upsert(Session{});
    fsNavigate("/");
    const auto oldRequest = g_app.fsRequestId;
    fsNavigate("/tmp");
    check(g_app.fsLoading, "a directory switch marks the panel as loading");
    check(g_app.fsEntries.empty(), "the old listing is cleared while loading");
    FsEvent stale;
    stale.kind = FsEventKind::Listing; stale.path = "/"; stale.requestId = oldRequest;
    dispatchFs(connection, stale);
    check(g_app.fsLoading && g_app.fsPath == "/tmp", "late listings do not replace the latest navigation or stop its loading state");
    stale.kind = FsEventKind::Error; stale.message = "old failure";
    dispatchFs(connection, stale);
    check(g_app.fsLoading && g_app.fsError.empty(), "late navigation errors do not affect the current directory");

    FsEvent listing;
    listing.kind = FsEventKind::Listing;
    listing.path = "/tmp";
    listing.requestId = g_app.fsRequestId;
    dispatchFs(connection, listing);
    check(!g_app.fsLoading, "the listing result clears the loading state");

    // 刷新（列表还在）也要标出来
    g_app.fsEntries.push_back(RemoteEntry{});
    fsRefresh();
    check(g_app.fsLoading, "a refresh is marked as loading too");
    FsEvent refreshed = listing;
    refreshed.requestId = g_app.fsRequestId;
    refreshed.entries = {RemoteEntry{}};
    dispatchFs(connection, refreshed);
    check(!g_app.fsLoading, "a refresh result clears the loading state");

    // 列目录失败也要退出加载态，别一直转圈
    g_app.fsLoading = true;
    FsEvent failure;
    failure.kind = FsEventKind::Error;
    failure.path = "/tmp";
    failure.message = "permission denied";
    failure.requestId = g_app.fsRequestId;
    g_app.fsQuietPath = "/tmp";
    dispatchFs(connection, failure);
    check(!g_app.fsLoading, "a failed listing clears the loading state");
    g_app.fsError.clear();
    g_app.fsEntries.clear();
    g_app.fsQuietPath.clear();
}

// ui_filelist 的几何与命中：行高、滚动边界、点中了哪一行、重试按钮什么时候在
void fileListGeometryRegression() {
    std::vector<RemoteEntry> savedEntries = g_app.fsEntries;
    const int savedSel = g_app.fsSel;
    const int savedHover = g_app.fsHover;
    const int savedScroll = g_app.fsScroll;
    g_app.fsEntries.assign(40, RemoteEntry{});
    g_app.fsSel = 0;
    g_app.fsHover = -1;
    g_app.fsScroll = 0;

    RECT client{};
    GetClientRect(g_app.list, &client);
    const int rowH = filelistui::itemHeight();
    const int pad = filelistui::padding();
    check(rowH == dp(32) && pad == dp(4), "file list rows keep their 32px height and 4px padding");
    const int content = pad * 2 + 40 * rowH;
    check(fileListMaxScroll() == std::max(0, content - static_cast<int>(client.bottom)),
          "the scroll limit follows the rows actually in the list");

    // 命中：一行的首末像素都算这一行，最后一行之下没有行
    check(filelistui::indexAt(fileListUiView(), g_app.list, client.right / 2, pad) == 0,
          "the top of the first row selects it");
    check(filelistui::indexAt(fileListUiView(), g_app.list, client.right / 2, pad + rowH - 1) == 0,
          "the last pixel of a row still belongs to it");
    check(filelistui::indexAt(fileListUiView(), g_app.list, client.right / 2, pad + rowH) == 1,
          "the next pixel starts the following row");
    g_app.fsScroll = fileListMaxScroll();
    const int lastTop = pad + 39 * rowH - g_app.fsScroll;
    check(lastTop >= 0 && lastTop + rowH <= client.bottom,
          "fully scrolled, the last row sits inside the viewport");
    check(filelistui::indexAt(fileListUiView(), g_app.list, client.right / 2, lastTop + rowH / 2) == 39,
          "when fully scrolled the last row is still hit-testable");
    check(filelistui::indexAt(fileListUiView(), g_app.list, -1, pad) == -1 &&
          filelistui::indexAt(fileListUiView(), g_app.list, client.right, pad) == -1,
          "points outside the client area hit nothing");

    // ensureVisible：把目标行带进视口；越界下标不改变滚动位置
    g_app.fsScroll = filelistui::ensureVisible(fileListUiView(), 39, g_app.list);
    check(g_app.fsScroll == fileListMaxScroll(), "ensuring the last row visible scrolls to the end");
    g_app.fsScroll = filelistui::ensureVisible(fileListUiView(), 0, g_app.list);
    check(g_app.fsScroll == pad &&
          filelistui::indexAt(fileListUiView(), g_app.list, client.right / 2, 0) == 0,
          "ensuring the first row visible brings it to the top of the viewport");
    check(filelistui::ensureVisible(fileListUiView(), 999, g_app.list) == g_app.fsScroll,
          "an out-of-range index leaves the scroll position alone");

    // 重试按钮只在「文件通道失败、终端还活着、没在重试」时出现
    filelistui::State state = fileListUiState();
    state.failed = true;
    state.recoveryPending = false;
    state.shellRunning = true;
    const RECT retry = filelistui::retryButton(state, g_app.list);
    check(!IsRectEmpty(&retry) && retry.left < retry.right && retry.top < retry.bottom,
          "a failed file channel with a live terminal offers a retry button");
    state.recoveryPending = true;
    RECT hidden = filelistui::retryButton(state, g_app.list);
    check(IsRectEmpty(&hidden), "while recovery is pending the retry button disappears");
    state.recoveryPending = false;
    state.failed = false;
    hidden = filelistui::retryButton(state, g_app.list);
    check(IsRectEmpty(&hidden), "a healthy file channel has nothing to retry");
    state.failed = true;
    state.shellRunning = false;
    hidden = filelistui::retryButton(state, g_app.list);
    check(IsRectEmpty(&hidden), "with no live terminal there is nothing to retry into");

    // 交给绘制层的状态确实抄自当前会话的字段
    const bool readyWas = g_app.fsReady;
    const bool failedWas = g_app.fsFailed;
    const bool recoveryWas = g_app.fsRecoveryPending;
    g_app.fsReady = true;
    g_app.fsFailed = false;
    g_app.fsRecoveryPending = false;
    const filelistui::State wired = fileListUiState();
    check(wired.accepting == fsAcceptsOperations() && wired.view.entries == &g_app.fsEntries &&
          wired.view.selected == g_app.fsSel && wired.view.scroll == g_app.fsScroll &&
          wired.error == g_app.fsError,
          "the paint state mirrors the session's list fields");
    g_app.fsReady = readyWas;
    g_app.fsFailed = failedWas;
    g_app.fsRecoveryPending = recoveryWas;

    g_app.fsEntries = std::move(savedEntries);
    g_app.fsSel = savedSel;
    g_app.fsHover = savedHover;
    g_app.fsScroll = savedScroll;
}

// 分栏分隔条：能拖、拖完记住宽度；SFTP 面板有刷新按钮
void splitterRegression() {
    RECT client{};
    GetClientRect(g_app.main, &client);
    const int beforeSidebar = g_app.sidebarW;
    const int midY = (g_app.fsSplitter.top + g_app.fsSplitter.bottom) / 2;
    const int splitX = (g_app.fsSplitter.left + g_app.fsSplitter.right) / 2;
    check(splitX > 0, "the file splitter has a hit zone");
    check(splitterAt(POINT{splitX, midY}) == 1, "the file splitter is hit-tested");

    SendMessageW(g_app.main, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(splitX, midY));
    check(g_app.splitDrag == 1, "pressing the splitter starts a drag");
    SendMessageW(g_app.main, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(splitX + dp(60), midY));
    check(g_app.sidebarWanted > 0, "dragging sets an explicit sidebar width");
    SendMessageW(g_app.main, WM_LBUTTONUP, 0, MAKELPARAM(splitX + dp(60), midY));
    check(g_app.splitDrag == 0, "releasing ends the drag");
    check(g_app.sidebarW > beforeSidebar, "the sidebar actually got wider");
    check(std::abs(g_app.sidebarW - (beforeSidebar + dp(60))) <= dp(4),
          "the sidebar follows the drag distance");

    // 恢复自动宽度，别影响后面的布局断言
    g_app.sidebarWanted = 0;
    layoutMain(g_app.main);

    // 刷新按钮在侧栏标题行里，且只有连上才可用
    bool found = false;
    for (const auto& button : g_app.buttons) {
        if (button.id != ID_BTN_FS_REFRESH) continue;
        found = true;
        check(button.rc.left >= 0 && button.rc.right <= client.right, "refresh button inside the window");
        check(button.rc.top >= 0 && button.rc.bottom < g_app.contentTop + dp(34),
              "refresh button sits in the sidebar header");
    }
    check(found, "the file panel has a refresh button");
    const bool fsReadyBefore = g_app.fsReady;
    g_app.fsReady = false;
    check(!buttonEnabled(ID_BTN_FS_REFRESH), "refresh is disabled while disconnected");
    g_app.fsReady = true;
    check(buttonEnabled(ID_BTN_FS_REFRESH), "refresh is enabled once connected");
    g_app.fsReady = fsReadyBefore;
}

// 远端文件面板：折叠成窄栏 / 展开
void fsCollapseRegression() {
    const auto visible = [](HWND window) {
        return window != nullptr && (GetWindowLongPtrW(window, GWL_STYLE) & WS_VISIBLE) != 0;
    };
    g_app.fsCollapsed = false;
    layoutMain(g_app.main);
    const int expandedW = g_app.sidebarW;
    check(expandedW > dp(200), "the file panel starts expanded");
    check(g_app.fsPathRect.right > g_app.fsPathRect.left, "path bar visible when expanded");
    check(g_app.fsSplitter.right > g_app.fsSplitter.left, "file splitter active when expanded");

    SendMessageW(g_app.main, WM_COMMAND, MAKEWPARAM(ID_BTN_FS_TOGGLE, BN_CLICKED), 0);
    check(g_app.fsCollapsed, "toggle collapses the file panel");
    check(g_app.sidebarW < dp(60), "collapsed panel becomes a narrow rail");
    check(g_app.fsPathRect.right == g_app.fsPathRect.left, "path bar hidden when collapsed");
    check(!visible(g_app.list), "file list hidden when collapsed");
    check(g_app.fsSplitter.right == g_app.fsSplitter.left, "no splitter while collapsed");

    SendMessageW(g_app.main, WM_COMMAND, MAKEWPARAM(ID_BTN_FS_TOGGLE, BN_CLICKED), 0);
    check(!g_app.fsCollapsed, "toggling again expands the panel");
    check(g_app.sidebarW == expandedW, "expanded width comes back");
    check(g_app.fsPathRect.right > g_app.fsPathRect.left, "path bar is back");
    check(visible(g_app.list), "file list is back");
}

// 粘贴/复制/全选之后焦点必须回到终端：从菜单触发时弹窗拿走了焦点，
// 不还回去用户就得先点一下终端才能按回车。
void pasteFocusRegression() {
    // 测试会动剪贴板，先把原来的文本存下来，完事再放回去
    std::wstring previous;
    const bool hadText = clipboardText(previous);

    if (!copyTextToClipboard(L"rshell-focus-probe")) {
        // 剪贴板被别的程序（剪贴板管理器）占着时不要判失败：换台机器就能跑
        std::cout << "SKIP clipboard is busy, focus regression skipped\n";
        return;
    }
    SetFocus(g_app.main);
    doPaste();
    check(GetFocus() == g_app.term, "pasting hands focus back to the terminal");

    SetFocus(g_app.main);
    doSelectAll();
    check(GetFocus() == g_app.term, "select-all hands focus back to the terminal");
    check(g_app.hasSelection, "select-all still selects the screen");

    SetFocus(g_app.main);
    doCopy();
    check(GetFocus() == g_app.term, "copy hands focus back to the terminal");

    if (hadText && !previous.empty()) copyTextToClipboard(previous);
}

// ☰ 主菜单改成二级菜单后：顶层只有分组，命令一个都不能丢
// 终端输入编码与命中几何：鼠标三种编码、特殊键表、滚动条落点
void termInputRegression() {
    // 鼠标上报：SGR / URXVT / X10 三种编码
    terminput::Metrics m{};
    m.cellW = 10; m.cellH = 20; m.cols = 80; m.rows = 24;
    m.sgr = true;
    check(terminput::mouseSequence(m, 0, true, 25, 45, true, false, false) == "\x1b[<4;3;3M",
          "SGR mouse reports cb 4 (left+shift) at cell 3,3");
    check(terminput::mouseSequence(m, 0, false, 25, 45, false, false, false) == "\x1b[<0;3;3m",
          "SGR release uses the lowercase form");
    m.sgr = false; m.urxvt = true;
    check(terminput::mouseSequence(m, 3, true, 0, 0, false, false, true) == "\x1b[51;1;1M",
          "URXVT offsets the button code by 32");
    m.urxvt = false;
    std::string expect = "\x1b[M";
    expect.push_back(char(32 + 9));   // 中键 + alt
    expect.push_back(char(32 + 2));
    expect.push_back(char(32 + 2));
    check(terminput::mouseSequence(m, 1, true, 15, 25, false, true, false) == expect,
          "X10 packs press, column and row as 32+ bytes");
    m.cols = 300; m.rows = 300;
    const std::string saturated = terminput::mouseSequence(m, 0, true, 100000, 100000, false, false, false);
    check(saturated.size() == 6 && static_cast<unsigned char>(saturated[4]) == 255 &&
              static_cast<unsigned char>(saturated[5]) == 255,
          "X10 coordinates saturate at the 223 limit");

    // 特殊键：方向键双模式、功能键、编辑键与修饰组合
    check(terminput::specialKeySequence(VK_UP, 1, false) == "\x1b[A" &&
              terminput::specialKeySequence(VK_UP, 1, true) == "\x1bOA",
          "arrows switch between CSI and SS3 with the application cursor mode");
    check(terminput::specialKeySequence(VK_UP, 5, true) == "\x1b[1;5A",
          "modified arrows use the CSI 1;mod form even in application mode");
    check(terminput::specialKeySequence(VK_F5, 1, false) == "\x1b[15~" &&
              terminput::specialKeySequence(VK_F5, 2, false) == "\x1b[15;2~",
          "F5+ use tilde sequences and the modifier form");
    check(terminput::specialKeySequence(VK_TAB, 2, false) == "\x1b[Z" &&
              terminput::specialKeySequence(VK_TAB, 1, false) == "\t",
          "Shift+Tab is the TUI reverse-switch, plain Tab a literal tab");
    check(terminput::specialKeySequence(VK_RETURN, 3, false) == "\x1b\r" &&
              terminput::specialKeySequence(VK_RETURN, 1, false) == "\r",
          "Alt+Return prefixes ESC so the shell sees alt-enter");
    check(terminput::specialKeySequence(VK_ESCAPE, 1, false) == "\x1b",
          "plain Escape always goes to the remote");
    const std::string nul = terminput::specialKeySequence(VK_SPACE, 5, false);
    check(nul.size() == 1 && nul[0] == '\0', "Ctrl+Space sends NUL, the control-char form");
    check(terminput::specialKeySequence(VK_SPACE, 1, false).empty() &&
              terminput::specialKeySequence(VK_BACK, 1, false).empty(),
          "plain Space and Backspace are left to WM_CHAR");
    check(terminput::specialKeySequence(VK_PRIOR, 3, false) == "\x1b[5;3~" &&
              terminput::specialKeySequence(VK_PRIOR, 1, false).empty(),
          "modified PageUp goes to the remote, plain PageUp scrolls history");
    check(terminput::modifierCode(false, false, false) == 1 &&
              terminput::modifierCode(true, true, true) == 8,
          "modifier codes follow the xterm bit layout");

    // 命中几何：行号从回滚顶端数，列号夹在网格里，滚动条落点线性映射
    terminput::Metrics v{};
    v.cellW = 10; v.cellH = 20; v.cols = 80; v.rows = 24;
    v.padX = 5; v.padY = 10; v.scrollback = 100; v.scrollOffset = 50;
    check(terminput::lineIndexFromY(v, 10) == 50 && terminput::lineIndexFromY(v, 30) == 51 &&
              terminput::lineIndexFromY(v, 0) == 50,
          "line index counts from the top of the scrollback, not the viewport");
    check(terminput::colFromX(v, 25) == 2 && terminput::colFromX(v, 100000) == 79 &&
              terminput::colFromX(v, 0) == 0,
          "column hits divide by cell width and clamp into the grid");
    v.scrollback = 0;
    check(terminput::scrollbarTargetOffset(v, 600, 300) == 0,
          "with no scrollback the thumb target is the bottom");
    v.scrollback = 100;
    const int trackTop = dp(10);
    const int trackH = std::max(dp(20), 600 - trackTop * 2);
    const int rawThumb = trackH * 24 / (24 + 100);
    const int thumbH = std::min(trackH, std::max(dp(26), rawThumb));
    const int travel = std::max(1, trackH - thumbH);
    check(terminput::scrollbarTargetOffset(v, 600, trackTop + thumbH / 2) == 0 &&
              terminput::scrollbarTargetOffset(v, 600, trackTop + thumbH / 2 + travel) == 100 &&
              terminput::scrollbarTargetOffset(v, 600, 0) == 0,
          "the two ends of the thumb travel map to the scrollback bounds");
    const int mid = terminput::scrollbarTargetOffset(v, 600, trackTop + thumbH / 2 + travel / 2);
    check(mid >= 0 && mid <= 100, "the middle of the track stays inside the scrollback range");

    terminput::SelectionRange selection = terminput::beginSelection(v, 25, 10);
    check(selection.startLine == 50 && selection.startCol == 2 && !selection.active,
          "a press starts a zero-length selection at the hit cell");
    terminput::extendSelection(selection, v, 100000, 30);
    check(selection.endLine == 51 && selection.endCol == 79 && selection.active,
          "dragging extends the selection to the clamped hit cell");
    const terminput::SelectionRange line = terminput::selectLine(v, 30, 80);
    check(line.startLine == 51 && line.endLine == 51 && line.startCol == 0 &&
              line.endCol == 80 && line.active,
          "double-click selects the whole line");
}

// 终端字符输入编码：Alt+字符、WM_CHAR 门控、代理对累加、拖动移动按钮码
void termCharRegression() {
    check(terminput::altCharSequence(0x08) == "\x1b\x7f",
          "Alt+Backspace sends ESC followed by DEL");
    check(terminput::altCharSequence(L'a') == "\x1b" "a",
          "Alt+printable sends the ESC prefix plus the UTF-8 character");
    check(terminput::altCharSequence(0x7F).empty() && terminput::altCharSequence(0x09).empty(),
          "Ctrl+Backspace and Tab are not Alt characters");

    check(terminput::charGate(L'0', true, false),
          "Ctrl plus a visible character is swallowed");
    check(!terminput::charGate(L'@', true, true),
          "AltGr (Ctrl+Alt) passes through");
    check(!terminput::charGate(0x7F, true, false),
          "Ctrl+Backspace is left for the host to send ^H");
    check(terminput::charGate(0x09, false, false) && terminput::charGate(0x0D, false, false) &&
              terminput::charGate(0x1B, false, false),
          "Tab, Enter and ESC are already handled in WM_KEYDOWN");
    check(terminput::charGate(0x20, true, false) && !terminput::charGate(0x20, false, false),
          "Ctrl+Space is swallowed, plain space is not");
    check(!terminput::charGate(L'a', false, false), "plain characters pass through");

    terminput::SurrogatePair pair;
    check(pair.feed(0xD83C).empty(), "a lone high surrogate waits for its low half");
    const std::wstring emoji = pair.feed(0xDF00);
    check(emoji.size() == 2 && emoji[0] == 0xD83C && emoji[1] == 0xDF00,
          "the low surrogate completes the pair");
    check(pair.feed(L'x') == std::wstring(L"x"),
          "after the pair, single characters pass through");

    check(terminput::motionButtonCode(true, true, MK_LBUTTON) == 32,
          "dragging the left button reports 32");
    check(terminput::motionButtonCode(true, true, MK_MBUTTON) == 33 &&
              terminput::motionButtonCode(true, true, MK_RBUTTON) == 34,
          "middle and right drags report 33 and 34");
    check(terminput::motionButtonCode(true, true, 0) == 35,
          "Any mode reports bare motion as 35");
    check(terminput::motionButtonCode(true, false, 0) == -1,
          "Button mode without a button held sends nothing");
    check(terminput::motionButtonCode(false, false, MK_LBUTTON) == -1,
          "no reporting mode sends nothing");
}

// 标签条导航与命中映射：循环回绕、加号/前后箭头命中与滚动夹取、活动任务计数、窗口标题文案
void tabNavRegression() {
    check(tabsui::cycleIndex(0, 1, 3) == 1 && tabsui::cycleIndex(2, 1, 3) == 0,
          "cycling forward wraps from the last tab to the first");
    check(tabsui::cycleIndex(0, -1, 3) == 2 && tabsui::cycleIndex(1, -1, 3) == 0,
          "cycling backward wraps from the first tab to the last");
    check(tabsui::cycleIndex(0, 1, 1) == 0 && tabsui::cycleIndex(0, 5, 3) == 2,
          "a single tab stays put and extra wraps reduce modulo count");

    tabsui::Layout layout;
    layout.add = RECT{900, 0, 936, 36};
    layout.previous = RECT{700, 0, 736, 36};
    layout.next = RECT{740, 0, 776, 36};
    layout.capacity = 4;
    const auto add = tabsui::navHit(POINT{918, 18}, layout, 12, 5);
    check(add.kind == tabsui::Nav::Add && add.firstVisible == 5,
          "a click on the add button keeps the scroll origin");
    const auto prev = tabsui::navHit(POINT{718, 18}, layout, 12, 5);
    check(prev.kind == tabsui::Nav::Previous && prev.firstVisible == 4,
          "the previous arrow steps the scroll origin back one");
    check(tabsui::navHit(POINT{718, 18}, layout, 12, 0).firstVisible == 0,
          "the previous arrow stops at the first page");
    const auto next = tabsui::navHit(POINT{758, 18}, layout, 12, 5);
    check(next.kind == tabsui::Nav::Next && next.firstVisible == 6,
          "the next arrow steps the scroll origin forward one");
    check(tabsui::navHit(POINT{758, 18}, layout, 12, 8).firstVisible == 8,
          "the next arrow stops at the last full page");
    check(tabsui::navHit(POINT{10, 18}, layout, 12, 5).kind == tabsui::Nav::None,
          "a click outside the arrows hits nothing");

    transfersui::Panel panel;
    check(transfersui::activeCount(panel) == 0, "an empty panel has no active tasks");
    transfersui::Task task;
    task.state = transfersui::State::Active;
    panel.tasks.push_back(task);
    task.state = transfersui::State::Done;
    panel.tasks.push_back(task);
    check(transfersui::activeCount(panel) == 1, "only running tasks count as active");

    check(chromeui::windowTitle("", {}) == L"rshell", "no session keeps the bare product name");
    check(chromeui::windowTitle("work", {}) == L"rshell - work", "a session appends its name");
    check(chromeui::windowTitle("work", "root@work") == L"rshell - work - root@work",
          "a terminal title appends after the session name");
}

// 文件通道收尾与选中找回：可重传判定、详情文案、断线收尾、按名找回选中、会话标识
void fileChannelRegression() {
    transfersui::Task task;
    task.localPath = "/home/me/notes.txt";
    task.sessionKey = "work\n10.0.0.1\n22\nme";
    task.state = transfersui::State::Failed;
    check(transfersui::retryable(task), "a failed transfer with a local path can be retried");
    task.state = transfersui::State::Cancelled;
    check(transfersui::retryable(task), "a cancelled transfer can be resumed");
    task.state = transfersui::State::Active;
    check(!transfersui::retryable(task), "a running transfer is not retryable");
    task.state = transfersui::State::Failed;
    task.drag = true;
    check(!transfersui::retryable(task), "a drag-out copy has no local path to retry from");
    task.drag = false;
    task.sessionKey.clear();
    check(!transfersui::retryable(task), "without the originating session it cannot be retried");

    transfersui::Task detail;
    detail.upload = true;
    detail.name = L"notes.txt";
    detail.remote = "/home/me/notes.txt";
    detail.sessionKey = "work\n10.0.0.1\n22\nme";
    detail.localPath = "C:/Users/me/notes.txt";
    detail.error = "磁盘满";
    const std::wstring text = transfersui::detailText(detail);
    check(text.find(L"上传：notes.txt") == 0 &&
              text.find(L"\n远端：/home/me/notes.txt") != std::wstring::npos,
          "the detail card leads with the direction, the file and the remote path");
    check(text.find(L"\n会话：work") != std::wstring::npos &&
              text.find(L"\n本地：C:/Users/me/notes.txt") != std::wstring::npos &&
              text.find(L"\n\n磁盘满") != std::wstring::npos,
          "the session line keeps only the session name and the error closes the card");
    check(transfersui::detailText(transfersui::Task{}) == L"下载：\n远端：",
          "an empty task still gets the download header");

    transfersui::Panel panel;
    check(transfersui::markActive(panel, transfersui::State::Failed, "断了", false).empty(),
          "an empty panel has nothing to close out");
    transfersui::Task running;
    running.state = transfersui::State::Active;
    panel.tasks.push_back(running);
    transfersui::Task finished;
    finished.state = transfersui::State::Done;
    panel.tasks.push_back(finished);
    const auto closed = transfersui::markActive(panel, transfersui::State::Failed, "断了", false);
    check(closed.size() == 1 && closed[0] == &panel.tasks[0] &&
              panel.tasks[0].state == transfersui::State::Failed &&
              panel.tasks[0].error == "断了" && panel.tasks[1].state == transfersui::State::Done,
          "closing out only touches the tasks that are still running");
    transfersui::Task cancelled;
    cancelled.state = transfersui::State::Active;
    cancelled.cancel = std::make_shared<std::atomic<bool>>(true);
    panel.tasks.push_back(cancelled);
    const auto closedAgain =
        transfersui::markActive(panel, transfersui::State::Failed, "断了", true);
    check(closedAgain.size() == 1 && closedAgain[0] == &panel.tasks[2] &&
              panel.tasks[2].state == transfersui::State::Cancelled,
          "a task whose cancel flag is already set closes as cancelled");

    std::vector<RemoteEntry> entries(2);
    entries[0].name = "a.txt";
    entries[1].name = "b.txt";
    check(filelistui::findByName(entries, "b.txt") == 1, "the selection follows the same name");
    check(filelistui::findByName(entries, "c.txt") == -1 && filelistui::findByName(entries, "") == -1,
          "a name that is gone, or an empty one, selects nothing");

    Session session;
    session.name = "work";
    session.host = "10.0.0.1";
    session.port = 2222;
    session.user = "me";
    check(sessionKey(session) == "work\n10.0.0.1\n2222\nme",
          "the session key is name, host, port and user on separate lines");
}

// 连接日志文案与文件通道视图清零
void connectionLogRegression() {
    ConnectionOptions options;
    options.user = "me";
    options.host = "10.0.0.1";
    options.port = 2222;
    options.keyPath = "/home/me/.ssh/id_ed25519";
    options.password = "secret";
    check(describeConnection(options, false) ==
              "开始连接 me@10.0.0.1:2222 key=/home/me/.ssh/id_ed25519 (使用密码)",
          "a password connection says which credential it uses");
    options.password.clear();
    check(describeConnection(options, true) ==
              "开始连接 me@10.0.0.1:2222 key=/home/me/.ssh/id_ed25519 (使用私钥口令)",
          "with no password but a key passphrase the log names that one");
    check(describeConnection(options, false) ==
              "开始连接 me@10.0.0.1:2222 key=/home/me/.ssh/id_ed25519 (无密码)",
          "no credentials at all is reported as such");

    g_app.fsEntries.push_back(RemoteEntry{});
    g_app.fsSel = 0;
    g_app.fsHover = 0;
    g_app.fsScroll = 3;
    g_app.fsPendingUploads = 2;
    g_app.stats.valid = true;
    resetFileChannelView();
    check(g_app.fsEntries.empty() && g_app.fsSel == -1 && g_app.fsHover == -1 &&
              g_app.fsScroll == 0 && g_app.fsPendingUploads == 0 && !g_app.stats.valid,
          "resetting the file channel clears the listing, selection, scroll and counters");
}

// 窗口缩放命中：四角优先于两边、单边、客户区中间、最大化时四边都够不着
void chromeHitRegression() {
    const RECT client{0, 0, 1000, 700};
    const int border = 6;
    check(chromeui::resizeHit(POINT{3, 3}, client, border, false) == HTTOPLEFT,
          "the top-left corner wins over both of its edges");
    check(chromeui::resizeHit(POINT{997, 3}, client, border, false) == HTTOPRIGHT,
          "the top-right corner is its own hit");
    check(chromeui::resizeHit(POINT{3, 697}, client, border, false) == HTBOTTOMLEFT,
          "the bottom-left corner is its own hit");
    check(chromeui::resizeHit(POINT{997, 697}, client, border, false) == HTBOTTOMRIGHT,
          "the bottom-right corner is its own hit");
    check(chromeui::resizeHit(POINT{2, 350}, client, border, false) == HTLEFT,
          "the left edge on its own reports HTLEFT");
    check(chromeui::resizeHit(POINT{998, 350}, client, border, false) == HTRIGHT,
          "the right edge on its own reports HTRIGHT");
    check(chromeui::resizeHit(POINT{500, 1}, client, border, false) == HTTOP,
          "the top edge on its own reports HTTOP");
    check(chromeui::resizeHit(POINT{500, 699}, client, border, false) == HTBOTTOM,
          "the bottom edge on its own reports HTBOTTOM");
    check(chromeui::resizeHit(POINT{500, 350}, client, border, false) == 0,
          "the middle of the client area is not a resize edge");
    check(chromeui::resizeHit(POINT{3, 3}, client, border, true) == 0,
          "a maximized window has no resize edges at all");
}

// 顶部会话标签条：容量与溢出导航的几何、命中下标、滚动夹紧
void sessionTabsRegression() {
    tabsui::State state;
    state.width = 1000;
    state.titleH = 40;
    state.count = 1;
    auto layout = tabsui::layout(state);
    check(layout.items.size() == 1 && layout.capacity >= 1,
          "a single tab leaves no overflow arrows");
    check(IsRectEmpty(&layout.previous) && IsRectEmpty(&layout.next),
          "with one tab there is nothing to scroll");
    check(!IsRectEmpty(&layout.add) && layout.add.right <= state.width - dp(14),
          "the add button sits inside the right padding");

    state.count = 12;
    layout = tabsui::layout(state);
    check(layout.capacity >= 1 && layout.items.size() == static_cast<std::size_t>(layout.capacity),
          "only as many tabs as fit are laid out");
    check(!IsRectEmpty(&layout.previous) && !IsRectEmpty(&layout.next),
          "overflow adds previous/next navigation");
    check(layout.previous.right <= layout.next.left && layout.next.right <= layout.add.left,
          "overflow arrows and add button never overlap");
    check(!layout.items.empty() && layout.items.back().right < layout.previous.left,
          "the last visible tab stops before the overflow arrows");
    for (std::size_t i = 1; i < layout.items.size(); ++i)
        check(layout.items[i - 1].right <= layout.items[i].left, "tabs do not overlap");

    const RECT& first = layout.items.front();
    const int midY = (first.top + first.bottom) / 2;
    bool close = true;
    check(tabsui::hit(layout, 5, POINT{first.left + dp(2), midY}, &close) == 5 && !close,
          "the first visible slot maps to firstVisible");
    check(tabsui::hit(layout, 5, POINT{first.right - dp(2), midY}, &close) == 5 && close,
          "the right edge of a tab is its close corner");
    check(tabsui::hit(layout, 5, POINT{0, 0}) == -1, "points outside the strip hit no tab");

    check(tabsui::ensureVisible(0, 0, 12, 4) == 0,
          "an already visible tab keeps the scroll origin");
    check(tabsui::ensureVisible(0, 6, 12, 4) == 3,
          "scrolling down puts the active tab at the right edge");
    check(tabsui::ensureVisible(8, 2, 12, 4) == 2,
          "scrolling up puts the active tab at the left edge");
    check(tabsui::ensureVisible(9, 11, 12, 4) == 8,
          "the scroll origin stops at the last full page");

    const RECT strip = tabsui::stripRect(1000, 40);
    check(strip.left == dp(14) && strip.right == 1000 - dp(14) &&
              strip.top == 40 && strip.bottom == 40 + dp(36),
          "the host hit gate covers the full tab row");
}

// 字体层：整套字体创建、字形挑字与缓存、诊断字面名
void fontSetRegression() {
    ui::FontMetrics metrics;
    const ui::FontSet set = ui::createFontSet(g_app.main, 16, metrics);
    check(set.mono && set.monoBold && set.ui && set.uiBold && set.title && set.tiny,
          "creating a font set returns every terminal and UI face");
    check(metrics.cellW > 0 && metrics.cellH > 0 && metrics.ascent > 0 && metrics.uiTextH > 0,
          "font metrics are measured from the terminal font");
    HDC dc = GetDC(g_app.main);
    check(ui::fontForChar(dc, L'A', false) == set.mono &&
              ui::fontForChar(dc, L'A', true) == set.monoBold,
          "ASCII uses the primary terminal font in both weights");
    const HFONT cjk = ui::fontForChar(dc, 0x4E2D, false);
    check(cjk != nullptr && ui::fontForChar(dc, 0x4E2D, false) == cjk,
          "a non-ASCII code point resolves once and stays cached");
    check(!ui::faceOfFont(dc, set.mono).empty(), "the effective face name is queryable");
    ReleaseDC(g_app.main, dc);
    createFonts();  // 恢复 App 用的那一套，后面的绘制测试继续用
    check(g_app.font != nullptr && g_app.uiFont != nullptr, "the app font set is rebuilt");
}

// 代理配置套用：解析成功才落到 ConnectionOptions，失败必须中止连接
void proxyApplyRegression() {
    Session session;
    session.proxyUrl = "socks5://127.0.0.1:1080";
    session.proxyUser = "pu";
    ConnectionOptions options;
    std::string error;
    check(applySessionProxy(options, session, error) && options.proxy.enabled() &&
              options.proxy.kind == ProxyConfig::Kind::Socks5 &&
              options.proxy.host == "127.0.0.1" && options.proxy.port == 1080 &&
              options.proxy.user == "pu" && options.proxy.password.empty(),
          "a session proxy URL is applied to the connection options");

    session.proxyUrl = "http://user:pass@proxy.local:3128";
    options = ConnectionOptions();
    check(applySessionProxy(options, session, error) &&
              options.proxy.kind == ProxyConfig::Kind::HttpConnect &&
              options.proxy.host == "proxy.local" && options.proxy.port == 3128,
          "HTTP CONNECT proxies are distinguished from SOCKS5");

    session.proxyUrl = "not a url";
    check(!applySessionProxy(options, session, error) && !error.empty(),
          "an invalid proxy URL aborts instead of falling back to direct");

    const Session direct;
    options = ConnectionOptions();
    check(applySessionProxy(options, direct, error) && !options.proxy.enabled(),
          "a session without a proxy leaves the connection direct");
}

// 拖出：目录和未就绪的文件通道不能启动 OLE 拖动
void dndRegression() {
    RemoteEntry folder;
    folder.mode = LIBSSH2_SFTP_S_IFDIR;
    check(!dndui::beginDragOut(folder, true, nullptr, 1), "directories are not dragged out");
    RemoteEntry file;
    file.mode = LIBSSH2_SFTP_S_IFREG;
    check(!dndui::beginDragOut(file, false, nullptr, 1),
          "drag-out waits for a ready SFTP channel");
}

// 连接选项拼装：端口与保活夹取、用户名回退、代理解析、口令转 UTF-8
void connectionPlanRegression() {
    Session s;
    s.name = "t"; s.host = "h"; s.user = "u";
    ConnectionOptions o;
    std::string err;
    check(buildConnectionOptions(s, L"", L"", o, err) && err.empty(),
          "a bare session builds options without error");
    check(o.host == "h" && o.user == "u" && o.port == 22 && o.timeoutSec == 20 &&
              o.allowDefaultKeys,
          "host and user pass through, terminal defaults are set");
    s.port = 0;
    ConnectionOptions o2;
    check(buildConnectionOptions(s, L"", L"", o2, err) && o2.port == 22,
          "port 0 falls back to 22");
    s.port = 2222;
    ConnectionOptions o3;
    check(buildConnectionOptions(s, L"", L"", o3, err) && o3.port == 2222,
          "an explicit port is kept");
    s.keepAliveSec = 3;
    ConnectionOptions o4;
    check(buildConnectionOptions(s, L"", L"", o4, err) && o4.keepAliveSec == 5,
          "keepalive below the floor is clamped up to 5");
    s.keepAliveSec = 99999;
    ConnectionOptions o5;
    check(buildConnectionOptions(s, L"", L"", o5, err) && o5.keepAliveSec == 3600,
          "keepalive above the ceiling is clamped down to 3600");
    s.keepAliveSec = 0;
    ConnectionOptions o6;
    check(buildConnectionOptions(s, L"", L"", o6, err) && o6.keepAliveSec == 0,
          "keepalive 0 stays off");
    s.keepAliveSec = 30;
    s.user = "";
    const char* saved = std::getenv("USERNAME");
    const std::string savedUser = saved ? saved : "";
    _putenv_s("USERNAME", "probe-user");
    ConnectionOptions o7;
    const bool okUser = buildConnectionOptions(s, L"", L"", o7, err);
    _putenv_s("USERNAME", savedUser.c_str());
    check(okUser && o7.user == "probe-user",
          "an empty user falls back to the USERNAME environment");
    s.proxyUrl = "::bad::";
    ConnectionOptions o8;
    check(!buildConnectionOptions(s, L"", L"", o8, err) && !err.empty(),
          "an unparseable proxy fails the build with an error");
    s.proxyUrl = "socks5://10.0.0.7:1080";
    ConnectionOptions o9;
    check(buildConnectionOptions(s, L"", L"", o9, err) &&
              o9.proxy.kind == ProxyConfig::Kind::Socks5 &&
              o9.proxy.host == "10.0.0.7" && o9.proxy.port == 1080,
          "a socks5 proxy url lands in the connection options");
    ConnectionOptions o10;
    check(buildConnectionOptions(s, L"口令", L"密语", o10, err) &&
              o10.password == "\xe5\x8f\xa3\xe4\xbb\xa4" &&
              o10.keyPassphrase == "\xe5\xaf\x86\xe8\xaf\xad",
          "passwords are stored as UTF-8");
}

// 主机密钥确认：请求体默认值与 ask() 的两道守卫（弹框路径要模态循环，不在这测）
void hostKeyRegression() {
    hostkeyui::Request req;
    check(req.connectionId == 0 && !req.accepted && req.host.empty(),
          "a host key request starts empty and unaccepted");
    hostkeyui::Host host;
    host.closing = []() { return true; };
    hostkeyui::configure(host);
    check(!hostkeyui::ask("h", "ssh-ed25519", "AA:BB", 7),
          "ask() refuses while the application is closing");
    hostkeyui::Host host2;
    host2.closing = []() { return false; };
    host2.mainWindow = []() { return (HWND)nullptr; };
    hostkeyui::configure(host2);
    check(!hostkeyui::ask("h", "ssh-ed25519", "AA:BB", 7),
          "ask() refuses when there is no main window");
    hostkeyui::configure(hostkeyui::Host{});  // 还原成未配置状态
}

// 主窗口布局规划：各面板分多少地方、侧栏按钮清单、重连按钮与终端辅助条
void layoutRegression() {
    struct RestoreDpi {
        const int saved = rshell::uiDpiSlot();
        ~RestoreDpi() { rshell::uiDpiSlot() = saved; }
    } restoreDpi;
    rshell::setUiDpi(96);  // dp(x) == x：期望值全部用精确整数

    layoutui::State s;
    s.client = RECT{0, 0, 1200, 800};
    s.uiTextH = 16;
    s.hasPathEdit = true;
    s.hasSearchEdit = true;
    s.hasTerm = true;
    s.hasSession = true;
    s.shellRunning = true;
    s.aiTabAlive = true;
    s.idFsToggle = 901;
    s.idFsAction = 902;
    s.idFsUp = 903;
    s.idFsRefresh = 904;
    s.idReconnect = 905;

    const layoutui::Plan base = layoutui::planLayout(s);
    check(!base.tooSmall && base.titleH == 48 && base.statusH == 34,
          "the title and status bars keep their fixed heights");
    check(base.sidebarW == 300, "an un-dragged sidebar takes a quarter of the window");
    check(base.contentTop == 48 + 36 + 14 && base.contentBottom == 800 - 34 - 14,
          "the content area sits between the tab row and the status bar");
    check(base.tabsRect.left == 14 && base.tabsRect.top == 48 &&
              base.tabsRect.right == 1186 && base.tabsRect.bottom == 84,
          "the tab strip spans the window below the title bar");

    s.fsCollapsed = true;
    const layoutui::Plan collapsed = layoutui::planLayout(s);
    check(collapsed.sidebarW == 34 && collapsed.buttons.size() == 2 &&
              collapsed.buttons[0].id == 901 && collapsed.buttons[1].id == 902,
          "a collapsed sidebar keeps only the toggle and the action icon");
    check(collapsed.buttons[1].rc.left == 14 + (34 - 26) / 2 &&
              collapsed.buttons[1].rc.right - collapsed.buttons[1].rc.left == 26,
          "the collapsed action icon is a centered 26px square");
    check(IsRectEmpty(&collapsed.fsPathRect) && IsRectEmpty(&collapsed.fsSplitter),
          "a collapsed sidebar has no path bar and no splitter");
    s.fsCollapsed = false;

    s.sidebarWanted = 1000;
    s.client = RECT{0, 0, 1000, 800};
    check(layoutui::planLayout(s).sidebarW == 500,
          "a remembered sidebar width is capped by half the window");
    s.sidebarWanted = 50;
    s.client = RECT{0, 0, 200, 800};
    check(layoutui::planLayout(s).sidebarW == 200,
          "a remembered sidebar width is floored at 200");
    s.sidebarWanted = 0;
    s.client = RECT{0, 0, 1200, 800};

    s.aiOpen = true;
    s.aiDockWanted = 400;
    const layoutui::Plan dock = layoutui::planLayout(s);
    check(!dock.aiFullScreen && dock.aiWidth == 392,
          "a docked AI panel is capped so the terminal keeps its room");
    check(dock.aiRect.left == 1186 - 392 && dock.aiRect.right == 1186 &&
              dock.aiRect.top == 98 && dock.aiRect.bottom == 752,
          "the docked AI panel hugs the right padding inside the content area");
    check(dock.aiSplitter.left == dock.aiRect.left - 12 &&
              dock.aiSplitter.right == dock.aiRect.left + 2,
          "the AI splitter straddles the gap left of the docked panel");

    s.aiFull = true;
    const layoutui::Plan full = layoutui::planLayout(s);
    check(full.aiFullScreen && full.aiWidth == 0 && full.aiRect.left == 14 &&
              full.aiRect.top == 98 && full.aiRect.right == 1186 &&
              full.aiRect.bottom == 800,
          "a fullscreen AI panel takes the content area down to the window edge");
    s.aiOpen = false;  // aiFull 残留：面板已关，全屏旗标不该再生效
    check(!layoutui::planLayout(s).aiFullScreen,
          "a stale fullscreen flag cannot hide the panels when the AI panel is closed");
    s.aiFull = false;
    s.aiOpen = false;
    s.aiDockWanted = 0;

    s.client = RECT{0, 0, 1200, 150};
    check(layoutui::planLayout(s).tooSmall,
          "a client area shorter than the content minimum abandons the layout");
    s.client = RECT{0, 0, 1200, 800};

    check(base.buttons.size() == 4 && base.buttons[0].id == 902 &&
              base.buttons[1].id == 903 && base.buttons[2].id == 904 &&
              base.buttons[3].id == 901,
          "an expanded sidebar lists action, up, refresh and toggle in order");
    check(base.buttons[0].rc.top == 752 - 36 && base.buttons[0].rc.bottom == 752 &&
              base.buttons[0].primary && !base.buttons[0].secondary,
          "the main action button spans the sidebar bottom");
    check(base.buttons[1].rc.left == 314 - 30 && base.buttons[1].rc.right == 314 &&
              base.buttons[1].rc.top == 98 + 36,
          "the up button sits at the right of the group header");
    check(base.buttons[2].rc.right == 314 - 54 &&
              base.buttons[3].rc.right == 314 - 54 - 22 - 4,
          "refresh and toggle line up leftward from the tab strip edge");

    s.shellRunning = false;
    const layoutui::Plan reconnect = layoutui::planLayout(s);
    check(reconnect.buttons.size() == 5 && reconnect.buttons[4].id == 905 &&
              reconnect.buttons[4].rc.left == 1186 - 108 &&
              reconnect.buttons[4].rc.right == 1186 &&
              reconnect.buttons[4].rc.top == 98,
          "a stopped session offers the reconnect button at the terminal's top right");
    check(reconnect.termHeaderH == 38,
          "the reconnect button reserves the terminal helper strip");
    s.shellRunning = true;
    check(base.termHeaderH == 0, "a running shell needs no helper strip");

    s.searchOpen = true;
    const layoutui::Plan searching = layoutui::planLayout(s);
    check(searching.buttons.size() == 4 && searching.termHeaderH == 38,
          "the search box also reserves the helper strip, without a reconnect button");
    s.searchOpen = false;

    const int termX = 14 * 2 + base.sidebarW;
    check(base.termRect.left == termX && base.termRect.right == 1186 &&
              base.termRect.top == 98 && base.termRect.bottom == 752,
          "the terminal fills from the sidebar gap to the right padding");
    check(base.searchBox.left == termX + 4 && base.searchClose.right == 1186 &&
              base.searchPrev.right <= base.searchNext.left &&
              base.searchNext.right <= base.searchClose.left,
          "the search row runs from the terminal's left edge to its right edge");
    check(base.fsSplitter.left == 14 + 300 && base.fsSplitter.right == termX &&
              base.fsSplitter.bottom == 752,
          "the sidebar splitter covers the gap beside the file panel");
    check(base.listRect.left == 14 && base.listRect.right == 314 &&
              base.listRect.top == 98 + 76 && base.listRect.bottom == 752 - 36 - 8,
          "the file list fills the sidebar between the header and the action button");
    check(base.pathEditRect.left == 14 + 7 &&
              base.pathEditRect.bottom - base.pathEditRect.top == 18,
          "the path edit is vertically centred in the path bar");
    check(base.searchEditRect.bottom - base.searchEditRect.top == 16 &&
              base.searchEditRect.right - base.searchEditRect.left == 670,
          "the search edit fills the search box up to its minimum width");
}

void mainMenuRegression() {
    const auto items = buildMainMenu();
    check(items.size() == 8, "main menu keeps six groups, one separator and exit");
    const wchar_t* groups[] = {L"会话", L"标签", L"编辑", L"视图", L"工具", L"帮助"};
    for (int i = 0; i < 6; ++i) {
        const auto& group = items[static_cast<std::size_t>(i)];
        check(group.text == groups[i], "groups keep their order");
        check(group.id == 0 && !group.separator, "a group row only opens its submenu");
        check(!group.children.empty(), "every group has a submenu");
        check(!group.children.front().separator, "a submenu never starts with a separator");
        check(!group.children.back().separator, "a submenu never ends with a separator");
    }
    check(items[6].separator, "exit is separated from the groups");
    check(!items[7].separator && items[7].id == IDM_EXIT && items[7].children.empty(),
          "exit stays a plain top-level item");

    // 叶子项总数 = 原来的 24 个命令 + 新增的 4 个 MCP 开关，而且没有重复 id
    int leaves = 0;
    std::vector<int> ids;
    for (const auto& item : items) {
        if (item.separator) continue;
        if (item.children.empty()) {
            ++leaves;
            ids.push_back(item.id);
        }
        for (const auto& child : item.children) {
            if (child.separator) continue;
            ++leaves;
            ids.push_back(child.id);
        }
    }
    check(leaves == 28, "every command of the old flat menu is still reachable");
    check(std::find(ids.begin(), ids.end(), 0) == ids.end(), "no reachable row is a placeholder id");
    std::sort(ids.begin(), ids.end());
    check(std::adjacent_find(ids.begin(), ids.end()) == ids.end(), "no command appears twice");

    // 顶层高度：233dp 左右，不能再撑满整屏（老菜单 708dp）
    const int height = popup::contentHeight(items);
    HDC dc = GetDC(g_app.main);
    const int width = popup::menuWidth(dc, items);
    ReleaseDC(g_app.main, dc);
    check(height <= dp(250), "the top-level menu no longer fills the window");
    check(height >= dp(180), "the top-level menu still shows all six groups");
    check(width >= dp(200), "the menu keeps a clickable minimum width");

    // 分组里的动态文案跟着状态走
    const auto& session = items[0].children;
    check(session[0].id == IDM_OPEN && session[0].shortcut == L"Ctrl+O",
          "session management keeps its shortcut");
    check(!g_app.shell->running(), "the probe is not connected");
    check(session[2].id == IDM_CONNECT && session[2].text == L"连接…",
          "connect/disconnect label follows the connection state");
    const auto& tools = items[4].children;
    check(tools.size() == 8 && tools[0].id == IDM_CHECK_UPDATE, "tools keeps the update commands");
    check(tools[0].text == L"立即检查更新…", "the manual check is labelled as immediate");
    check(tools[1].text == (g_app.updateCheckOnStart ? L"启动时检查更新 · 已开启"
                                                     : L"启动时检查更新 · 已关闭"),
          "the startup check toggle shows its state");
    check(tools[2].id == IDM_FS_EDITOR &&
              tools[2].text == (edit::state().editorPath.empty() ? L"选择文本编辑器…"
                                                         : L"更换文本编辑器…"),
          "the editor setting follows whether an editor was chosen");
    check(tools[3].separator, "MCP commands are separated from the update commands");
    check(tools[4].id == IDM_MCP && tools[5].id == IDM_MCP_COPY &&
              tools[6].id == IDM_MCP_WRITE && tools[7].id == IDM_MCP_COMMAND,
          "MCP controls live at the end of the tools submenu");
    check(tools[4].text == (g_app.mcp.enabled ? L"MCP 服务 · 已开启" : L"MCP 服务 · 已关闭"),
          "the MCP toggle shows its state");
}

// 二级菜单的悬停修正：父项左右内边距仍然算“还在这一项上”，
// 鼠标划向子菜单时不会因为经过内边距被判定为空白而把子菜单关掉。
void submenuHoverRegression() {
    HWND window = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 220, 120,
                                  g_app.main, nullptr, g_app.inst, nullptr);
    check(window != nullptr, "create submenu hover probe window");

    const popup::State saved = popup::g_popup;
    popup::g_popup = popup::State();
    popup::g_popup.hwnd = window;

    popup::Item group;
    group.text = L"工具";
    group.children.push_back(popup::Item{});
    popup::g_popup.items.push_back(group);
    popup::g_popup.openIndex = 0;

    RECT client{};
    GetClientRect(window, &client);
    const RECT row = popup::itemRect(popup::g_popup.items, client, 0);
    const int midY = (row.top + row.bottom) / 2;
    check(popup::hitParentItem(popup::g_popup.items, window, POINT{dp(2), midY}) == 0,
          "left padding counts as the open row");
    check(popup::hitParentItem(popup::g_popup.items, window,
                               POINT{client.right - dp(2), midY}) == 0,
          "right padding counts as the open row");
    check(popup::hitParentItem(popup::g_popup.items, window,
                               POINT{dp(2), row.bottom + dp(2)}) == -1,
          "outside the open row is not hover");

    popup::g_popup = saved;
    DestroyWindow(window);
}

// 远端文件编辑：右键入口、本地副本命名、文本判定和回传状态机
void fileEditRegression() {
    const bool savedReady = g_app.fsReady;
    const std::vector<RemoteEntry> savedEntries = g_app.fsEntries;
    const int savedSel = g_app.fsSel;
    const std::wstring savedEditor = edit::state().editorPath;
    const std::vector<edit::File> savedEdits = edit::state().files;
    const std::wstring savedStatus = g_app.statusText;
    const bool savedStatusError = g_app.statusError;
    const ULONGLONG savedStatusUntil = g_app.statusUntil;

    g_app.fsReady = true;
    RemoteEntry file;
    file.name = "main.c";
    file.path = "/srv/app/main.c";
    file.mode = LIBSSH2_SFTP_S_IFREG;
    file.size = 120;
    RemoteEntry folder;
    folder.name = "build";
    folder.path = "/srv/app/build";
    folder.mode = LIBSSH2_SFTP_S_IFDIR;
    g_app.fsEntries = {file, folder};
    g_app.fsSel = 0;
    edit::state().editorPath.clear();

    auto findItem = [](const std::vector<popup::Item>& items, int id) -> const popup::Item* {
        for (const auto& item : items) {
            if (item.id == id) return &item;
            for (const auto& child : item.children)
                if (child.id == id) return &child;
        }
        return nullptr;
    };
    auto items = buildFileContextMenu();
    const popup::Item* edit = findItem(items, IDM_FS_EDIT);
    check(edit && edit->text == L"编辑" && edit->enabled, "a selected file can be edited");
    check(findItem(items, IDM_FS_EDITOR) != nullptr, "the editor picker is always reachable");
    check(findItem(items, IDM_FS_EDIT_SYSTEM) == nullptr,
          "the system-default entry only appears after an editor is configured");

    // 上传和续传分成两个二级菜单，顶层不再各占一行
    const popup::Item* uploadGroup = nullptr;
    const popup::Item* resumeGroup = nullptr;
    for (const auto& item : items) {
        if (item.text == L"上传" && !item.children.empty()) uploadGroup = &item;
        if (item.text == L"续传" && !item.children.empty()) resumeGroup = &item;
        check(item.id != IDM_FS_UPLOAD && item.id != IDM_FS_UPLOAD_DIR &&
                  item.id != IDM_FS_UPLOAD_RESUME && item.id != IDM_FS_UPLOAD_DIR_RESUME &&
                  item.id != IDM_FS_DOWNLOAD_RESUME,
              "upload and resume commands only live in their submenus");
    }
    check(uploadGroup != nullptr && resumeGroup != nullptr, "upload and resume submenus exist");
    check(uploadGroup->children.size() == 2, "the upload submenu only holds normal uploads");
    check(uploadGroup->children[0].id == IDM_FS_UPLOAD &&
              uploadGroup->children[0].text == L"上传文件…" && uploadGroup->children[0].enabled,
          "upload file is the first upload command");
    check(uploadGroup->children[1].id == IDM_FS_UPLOAD_DIR &&
              uploadGroup->children[1].text == L"上传文件夹…" && uploadGroup->children[1].enabled,
          "upload folder follows upload file");
    check(resumeGroup->children.size() == 3, "the resume submenu holds upload, folder and download");
    const int resumeIds[3] = {IDM_FS_UPLOAD_RESUME, IDM_FS_DOWNLOAD_RESUME, IDM_FS_UPLOAD_DIR_RESUME};
    const wchar_t* resumeTexts[3] = {L"续传文件…", L"续传下载…", L"续传文件夹上传…"};
    for (int i = 0; i < 3; ++i) {
        check(resumeGroup->children[i].id == resumeIds[i] &&
                  resumeGroup->children[i].text == resumeTexts[i] &&
                  resumeGroup->children[i].enabled,
              "resume submenu keeps upload and download in order");
    }

    // 新建文件 / 新建文件夹共用一个二级菜单，顶层不再各占一行
    const popup::Item* createGroup = nullptr;
    bool topLevelNewFile = false;
    for (const auto& item : items) {
        if (item.text == L"新建" && !item.children.empty()) createGroup = &item;
        if (item.id == IDM_FS_NEW_FILE) topLevelNewFile = true;
        check(item.id != IDM_FS_MKDIR, "the old folder command is no longer top-level");
    }
    check(!topLevelNewFile, "new file only lives in the create submenu");
    check(createGroup != nullptr, "the create submenu exists");
    check(createGroup->children.size() == 2, "the create submenu has both commands");
    check(createGroup->children[0].id == IDM_FS_NEW_FILE &&
              createGroup->children[0].text == L"新建文件…" &&
              createGroup->children[0].enabled,
          "new file is the first create command");
    check(createGroup->children[1].id == IDM_FS_MKDIR &&
              createGroup->children[1].text == L"新建文件夹…" &&
              createGroup->children[1].enabled,
          "new folder follows new file in the same submenu");

    g_app.fsReady = false;
    items = buildFileContextMenu();
    const popup::Item* disabledNewFile = findItem(items, IDM_FS_NEW_FILE);
    check(disabledNewFile != nullptr && !disabledNewFile->enabled,
          "new file waits for the SFTP channel");
    const popup::Item* disabledUploadResume = findItem(items, IDM_FS_UPLOAD_RESUME);
    check(disabledUploadResume != nullptr && !disabledUploadResume->enabled,
          "resume upload waits for the SFTP channel");
    const popup::Item* disabledDownloadResume = findItem(items, IDM_FS_DOWNLOAD_RESUME);
    check(disabledDownloadResume != nullptr && !disabledDownloadResume->enabled,
          "resume download waits for the SFTP channel");
    g_app.fsReady = true;
    items = buildFileContextMenu();

    edit::state().editorPath = L"C:\\Tools\\Notepad++.exe";
    items = buildFileContextMenu();
    check(findItem(items, IDM_FS_EDIT_SYSTEM) != nullptr,
          "a configured editor still leaves a system-default escape hatch");
    check(findItem(items, IDM_FS_EDITOR)->text == L"更换文本编辑器…",
          "the menu offers to change the configured editor");

    g_app.fsSel = 1;
    items = buildFileContextMenu();
    check(!findItem(items, IDM_FS_EDIT)->enabled, "directories cannot be edited as text");

    // 本地副本：不同目录的同名文件分开放，Windows 非法字符会被替换
    check(edit::localName("/srv/a/con.txt") == L"_con.txt", "reserved device names are escaped");
    check(edit::localName("/srv/a/we:ird?.txt") == L"we_ird_.txt",
          "Windows-illegal characters are replaced");
    check(edit::localPathFor("/srv/a/notes.txt") != edit::localPathFor("/srv/b/notes.txt"),
          "same-named files from different directories do not overwrite each other");
    check(edit::localPathFor("/srv/a/notes.txt") == edit::localPathFor("/srv/a/notes.txt"),
          "the local copy path is stable for the same remote file");

    // 文本判定：NUL 字节当二进制；普通文本可编辑
    const fs::path root = std::filesystem::temp_directory_path() /
        ("rshell-edit-" + std::to_string(GetCurrentProcessId()) + "-" +
         std::to_string(GetTickCount64()));
    std::error_code ec;
    fs::create_directories(root, ec);
    const fs::path textFile = root / "text.txt";
    const fs::path binaryFile = root / "binary.bin";
    {
        std::ofstream out(textFile, std::ios::binary);
        out << "hello\nworld\n";
    }
    {
        std::ofstream out(binaryFile, std::ios::binary);
        const char data[] = {'a', 'b', '\0', 'c', 'd'};
        out.write(data, sizeof(data));
    }
    check(edit::looksLikeTextFile(textFile), "plain text is accepted for editing");
    check(!edit::looksLikeTextFile(binaryFile), "binary content is rejected before opening an editor");

    // 回传状态机：成功更新基线；失败保留 dirty 并安排重试
    std::uint64_t size = 0;
    FILETIME write{};
    check(edit::readLocalFileState(textFile.wstring(), size, write), "read the local edit copy state");
    edit::state().files.clear();
    edit::File entry;
    entry.connectionId = g_app.connectionId;
    entry.remote = "/srv/app/main.c";
    entry.local = textFile.wstring();
    entry.name = L"main.c";
    entry.uploading = true;
    entry.uploadSize = size;
    entry.uploadWrite = write;
    entry.syncedSize = size;
    entry.syncedWrite = write;
    edit::state().files.push_back(entry);
    check(edit::finishUpload(entry.remote, true), "an active edit upload is completed");
    check(!edit::state().files.back().uploading && !edit::state().files.back().dirty,
          "a successful upload becomes the new baseline");
    edit::state().files.back().uploading = true;
    check(edit::finishUpload(entry.remote, false), "a failed upload is still owned by the edit session");
    check(edit::state().files.back().dirty &&
              edit::state().files.back().retryAt > GetTickCount64(),
          "a failed upload keeps the local change and schedules a retry");

    edit::state().files.clear();
    fs::remove_all(root, ec);
    edit::state().files = savedEdits;
    edit::state().editorPath = savedEditor;
    g_app.fsEntries = savedEntries;
    g_app.fsSel = savedSel;
    g_app.fsReady = savedReady;
    g_app.statusText = savedStatus;
    g_app.statusError = savedStatusError;
    g_app.statusUntil = savedStatusUntil;
}


// 开关本身和它写到状态栏的提示：文案必须明确是“更新检查”，并且停留够久
// 文件类型图标全靠这张扩展名表上色：加一个后缀、把一个类别挪到另一个类别，
// 界面不会报错，只会悄悄画错颜色。这里把表的边界钉住。
void fileIconKindRegression() {
    auto kindOf = [](const char* name, unsigned int mode) {
        RemoteEntry entry;
        entry.name = name;
        entry.path = std::string("/srv/") + name;
        entry.mode = mode;
        return icons::fileKindOf(entry);
    };
    using icons::FileKind;
    const unsigned int reg = LIBSSH2_SFTP_S_IFREG;
    const auto kind = [&](const char* name) { return kindOf(name, reg); };

    RemoteEntry folder;
    folder.name = "build";
    folder.path = "/srv/build";
    folder.mode = LIBSSH2_SFTP_S_IFDIR;
    check(icons::fileKindOf(folder) == FileKind::Folder, "目录是文件夹图标");
    RemoteEntry link;
    link.name = "app.so";
    link.path = "/srv/app.so";
    link.mode = LIBSSH2_SFTP_S_IFLNK;
    check(icons::fileKindOf(link) == FileKind::Link,
          "符号链接先看类型，别按 .so 画成可执行文件");

    check(kind("main.cpp") == FileKind::Code, "C++ 源码");
    check(kind("Main.CPP") == FileKind::Code, "扩展名判定不分大小写");
    check(kind("a.b.py") == FileKind::Code, "多点文件名取最后一段");
    check(kind("config.yml") == FileKind::Code,
          "配置和构建脚本算代码，不算文档（yml/toml/ini/CMakefile 同源）");
    check(kind("tool.exe") == FileKind::Exec, "可执行文件");
    check(kind("photo.JPG") == FileKind::Image, "图片");
    check(kind("movie.MKV") == FileKind::Video, "视频");
    check(kind("track.FLAC") == FileKind::Audio, "音频");
    check(kind("backup.tar.gz") == FileKind::Archive, "压缩包取最后一段后缀");
    check(kind("paper.pdf") == FileKind::Pdf, "PDF 单独一类：别和文档撞色");
    check(kind("notes.md") == FileKind::Doc, "文档");
    check(kind("data.parquet") == FileKind::Data, "数据文件");
    check(kind("noext") == FileKind::Other, "没有扩展名");
    check(kind(".gitignore") == FileKind::Other,
          "点开头的文件没有扩展名：.gitignore 不算 gitignore 类型");
    check(kind("archive.") == FileKind::Other, "结尾一个点也没有扩展名");
    check(kind("unknown.zzz") == FileKind::Other, "表外的后缀走通用图标");
}

// 枚举对不上时，先看清子窗口都叫什么：类名是 ASCII，直接抄成一行窄字符
static BOOL CALLBACK appendChildClass(HWND child, LPARAM lp) {
    auto* out = reinterpret_cast<std::string*>(lp);
    wchar_t cls[64]{};
    GetClassNameW(child, cls, 64);
    for (int i = 0; cls[i] && i < 63; ++i) out->push_back(static_cast<char>(cls[i]));
    out->push_back('#');
    out->append(std::to_string(GetWindowLongPtrW(child, GWLP_ID)));
    out->push_back(' ');
    return TRUE;
}

static std::string childClassAudit(HWND window) {
    std::string out;
    EnumChildWindows(window, appendChildClass, reinterpret_cast<LPARAM>(&out));
    return out;
}

void promptDialogRegression() {
    struct Seen {
        bool found = false;
        int buttons = 0;      // 取消/连接 两个，加「记住」勾选框就是三个
        int height = 0;
        bool checkboxShown = false;
        std::string audit;
    };

    auto drive = [&](const prompt::SecretPrompt& spec, const wchar_t* typed, bool* remember) {
        Seen seen;
        std::wstring value;
        std::thread inspector([&seen, &spec, typed] {
            HWND dialog = nullptr;
            for (int attempt = 0; attempt < 250 && !dialog; ++attempt) {
                dialog = FindWindowW(nullptr, spec.title.c_str());
                if (!dialog) Sleep(20);
            }
            if (!dialog) return;
            seen.found = true;
            Sleep(120);  // 让 UI 线程把 WM_CREATE 里的控件全建完，再来数
            RECT rect{};
            GetWindowRect(dialog, &rect);
            seen.height = rect.bottom - rect.top;
            // 控件是在 WM_CREATE 里一个个建出来的：窗口本身已经能被 FindWindow 找到时，
            // WM_CREATE 可能还没跑完，这时枚举子窗口会一个都看不到（0 个也是“连着两次一样”）。
            // BUTTON 只会被建出来、不会被拆掉，所以要读到连着两次同样的非 0 数才算建完。
            for (int prev = -1, round = 0; round < 25; ++round) {
                int buttons = 0;
                bool checkbox = false;
                for (HWND b = FindWindowExW(dialog, nullptr, L"BUTTON", nullptr); b;
                     b = FindWindowExW(dialog, b, L"BUTTON", nullptr)) {
                    ++buttons;
                    wchar_t text[128]{};
                    GetWindowTextW(b, text, 128);
                    if (text[0] && !lstrcmpW(text, spec.rememberLabel.c_str())) checkbox = true;
                }
                seen.buttons = buttons;
                seen.checkboxShown = checkbox;
                if (buttons > 0 && buttons == prev) break;
                prev = buttons;
                Sleep(20);
            }
            seen.audit = childClassAudit(dialog);
            HWND edit = FindWindowExW(dialog, nullptr, L"EDIT", nullptr);
            if (edit) SetWindowTextW(edit, typed);
            PostMessageW(dialog, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0);
        });
        const bool ok = prompt::promptSecret(spec, value, remember);
        inspector.join();
        // 等销毁收尾跑完，别让下一个框撞上这一个
        for (int i = 0; i < 50 && FindWindowW(nullptr, spec.title.c_str()); ++i) Sleep(10);
        return std::make_tuple(ok, value, seen);
    };

    // 1) 不给「记住」文案：没有勾选框，窗口矮一档，值取回来
    prompt::SecretPrompt plain;
    plain.title = L"探针口令框-无勾选";
    plain.label = L"密码";
    plain.subtitle = L"密码只用于本次连接，不会写入配置文件";
    auto [ok1, value1, seen1] = drive(plain, L"p@ssw0rd-a", nullptr);
    check(seen1.found, "找到了口令框窗口");
    check(ok1, "确定之后 promptSecret 返回 true");
    check(value1 == L"p@ssw0rd-a", "输入的内容交回调用方");
    check(seen1.buttons == 2,
          ("没给「记住」文案就只有取消和连接两个按钮（看到 " + std::to_string(seen1.buttons) +
           " 个 / 子窗口: " + seen1.audit + "）")
              .c_str());
    check(!seen1.checkboxShown, "没有勾选框");

    // 2) 给了「记住」文案并且预先勾上：勾选框出现，窗口高一档，勾选状态带回来
    bool remember = true;
    prompt::SecretPrompt withRemember;
    withRemember.title = L"探针口令框-有勾选";
    withRemember.label = L"私钥口令";
    withRemember.rememberLabel = L"记住私钥口令（保存到密码保险库）";
    withRemember.subtitle = L"勾选后存到 密码保险库，下次自动使用";
    withRemember.rememberChecked = true;
    auto [ok2, value2, seen2] = drive(withRemember, L"passphrase-b", &remember);
    check(ok2, "带勾选框时也能正常确定");
    check(value2 == L"passphrase-b", "口令内容交回调用方");
    check(seen2.buttons == 3,
          ("给了「记住」文案就多出勾选框一个控件（看到 " + std::to_string(seen2.buttons) + " 个）")
              .c_str());
    check(seen2.checkboxShown, "勾选框用的就是调用方给的文案");
    // 窗口高度按绝对值比会被 DWM 的 invisible border 干扰，比差值就干净了
    check(seen2.height - seen1.height == dp(214) - dp(190),
          ("勾选框那一档就是窗口高度差（差 " + std::to_string(seen2.height - seen1.height) + "px）")
              .c_str());
    check(remember, "勾选状态带回到调用方");

    // 3) 取消：返回 false，调用方那份值保持原样
    {
        prompt::SecretPrompt cancel;
        cancel.title = L"探针口令框-取消";
        cancel.label = L"密码";
        std::wstring keep = L"原有的值";
        std::thread inspector([&cancel] {
            for (int attempt = 0; attempt < 250; ++attempt) {
                if (HWND dialog = FindWindowW(nullptr, cancel.title.c_str())) {
                    PostMessageW(dialog, WM_CLOSE, 0, 0);
                    return;
                }
                Sleep(20);
            }
        });
        const bool ok3 = prompt::promptSecret(cancel, keep, nullptr);
        inspector.join();
        check(!ok3, "关闭口令框返回 false");
        check(keep == L"原有的值", "取消时不动调用方那份值");
    }

    // 4) 副标题是界面层的策略文案：三种情况各说各的事
    check(secretSubtitle(L"密码", false, false) == L"密码只用于本次连接，不会写入配置文件",
          "不勾选时说清楚不会写配置文件");
    check(secretSubtitle(L"密码", true, false) == L"勾选后存到 密码保险库，下次自动使用",
          "勾选时说清楚存到哪里");
    check(secretSubtitle(L"私钥口令", true, true) == L"上次保存的私钥口令已失效，请重新输入",
          "上次保存的失效时优先说这件事");
}

// ui_secrets 的「编辑一条会话之后，它挂的口令怎么办」判定。用真保险库（临时文件）：
// 「搬家失败时旧条目留不留」这种事只有在真后端上才看得出来。
void secretSyncRegression() {
    using Kind = secrets::Kind;
    const auto path = std::filesystem::temp_directory_path() /
                      ("rshell-secret-" + std::to_string(GetCurrentProcessId()) + ".vault");
    DeleteFileW(path.c_str());

    Vault vault;
    std::string error;
    check(Vault::create(path.native(), L"探针主密码", vault, 1000, &error),
          "给回归测试建一个临时保险库");
    setCredentialVault(&vault);

    auto seed = [&](const std::string& name, Kind kind, const char* value) {
        check(saveCredential(secrets::entryTarget(name, kind), value, &error),
              ("把 " + name + " 的口令写进临时保险库").c_str());
    };
    auto base = [](const char* name) {
        Session session;
        session.name = name;
        session.host = "127.0.0.1";
        session.port = 22;
        session.user = "u";
        session.keyPath = "C:/keys/id_ed25519";
        session.proxyUrl = "socks5://127.0.0.1:1080";
        session.proxyUser = "pu";
        session.savePassword = session.saveKeyPassphrase = session.saveProxyPassword = true;
        return session;
    };

    // 1) 只改了名字：条目搬到新名下，旧条目清掉，标记留在会话上
    Session renamedOld = base("只改名");
    Session renamedNew = renamedOld;
    renamedNew.name = "只改名-新";
    seed("只改名", Kind::Password, "hunter1");
    check(secrets::syncAfterEdit(renamedOld, renamedNew, Kind::Password) == secrets::Synced::Moved,
          "只改名 -> 条目搬家");
    check(secrets::saved(renamedNew, Kind::Password), "搬家之后标记还在会话上");
    std::string read;
    check(loadCredential(secrets::entryTarget(renamedNew.name, Kind::Password), read) &&
              read == "hunter1",
          "新名字读得到原来那份密码");
    check(!hasCredential(secrets::entryTarget(renamedOld.name, Kind::Password)),
          "旧名字的条目清掉了");

    // 2) 换了主机：旧密码不再适用，删条目 + 复位标记
    Session hostOld = base("换主机");
    Session hostNew = hostOld;
    hostNew.host = "10.0.0.1";
    seed("换主机", Kind::Password, "hunter2");
    check(secrets::syncAfterEdit(hostOld, hostNew, Kind::Password) == secrets::Synced::Invalidated,
          "换主机 -> 旧密码作废");
    check(!secrets::saved(hostNew, Kind::Password), "作废之后标记复位");
    check(!hasCredential(secrets::entryTarget(hostOld.name, Kind::Password)), "作废时旧条目删掉了");

    // 3) 代理口令看的是代理本身：改主机不影响它，改代理地址才作废
    Session proxyOld = base("改代理");
    Session proxyHostChanged = proxyOld;
    proxyHostChanged.host = "10.0.0.1";
    Session proxyUrlChanged = proxyOld;
    proxyUrlChanged.proxyUrl = "socks5://127.0.0.1:8080";
    seed("改代理", Kind::ProxyPassword, "proxy1");
    check(secrets::syncAfterEdit(proxyOld, proxyHostChanged, Kind::ProxyPassword) == secrets::Synced::Kept,
          "只改主机不作废代理口令");
    check(secrets::saved(proxyHostChanged, Kind::ProxyPassword), "代理口令标记还在");
    check(secrets::syncAfterEdit(proxyOld, proxyUrlChanged, Kind::ProxyPassword) ==
              secrets::Synced::Invalidated,
          "换了代理地址 -> 旧代理口令作废");
    check(!hasCredential(secrets::entryTarget(proxyOld.name, Kind::ProxyPassword)),
          "作废时代理口令条目也删掉");

    // 4) 什么都没改：照旧，条目一个都不动
    Session keptOld = base("没改动");
    Session keptNew = keptOld;
    seed("没改动", Kind::Password, "hunter3");
    check(secrets::syncAfterEdit(keptOld, keptNew, Kind::Password) == secrets::Synced::Kept,
          "没改动 -> 照旧");
    check(hasCredential(secrets::entryTarget(keptNew.name, Kind::Password)), "照旧 = 条目还在");

    // 5) 本来没存过：不把表单里带着的标记当成存过，也不新增条目
    Session noneOld = base("没存过");
    noneOld.savePassword = false;
    Session noneNew = noneOld;
    noneNew.savePassword = true;  // 表单里带着的标记
    check(secrets::syncAfterEdit(noneOld, noneNew, Kind::Password) == secrets::Synced::Kept,
          "本来没存过 -> 不算搬家也不算作废");
    check(!secrets::saved(noneNew, Kind::Password), "没存过就别把表单里的标记认成存过");
    check(!hasCredential(secrets::entryTarget(noneNew.name, Kind::Password)), "没存过就不该有条目");

    // 6) 搬到一半保险库锁了：标记复位，但旧条目一个都没丢、新名下也没写
    Session lockedOld = base("锁着搬家");
    Session lockedNew = lockedOld;
    lockedNew.name = "锁着搬家-新";
    seed("锁着搬家", Kind::Password, "hunter4");
    vault.lock();
    check(secrets::syncAfterEdit(lockedOld, lockedNew, Kind::Password) == secrets::Synced::MoveFailed,
          "保险库锁着 -> 搬家失败");
    check(!secrets::saved(lockedNew, Kind::Password), "搬家失败后标记复位");
    vault = Vault();  // 锁着的这份不再用，重新打开一份验证条目还在
    Vault reopened;
    check(Vault::open(path.native(), L"探针主密码", reopened, &error), "重新打开临时保险库");
    setCredentialVault(&reopened);
    check(hasCredential(secrets::entryTarget(lockedOld.name, Kind::Password)),
          "失败的那次搬家没把旧条目删掉");
    check(!hasCredential(secrets::entryTarget(lockedNew.name, Kind::Password)),
          "失败的那次搬家也没往新名字里写");

    reopened.lock();
    setCredentialVault(&g_app.vault);  // 后端接回应用自己那份（探针里它是锁着的）
    DeleteFileW(path.c_str());
}

// 保险库那一层（ui_vault.h）的两条接线。
//
// 1) 菜单文字现在由 vaultui::menuLabel() 给出，它只看宿主交进来的那份保险库。宿主没交或
//    交错地方时它会退化成兜底文案 —— 这里认出真文案，等于验了 configure(vaultHost())。
// 2) TPM 解锁的结果现在由工作线程直接发回保险库对话框自己，不再经主窗口代收。这个前提
//    属于 ui_dialog.h 的模态循环：用一个自己的窗口把它单独验出来，省得它只在有真 TPM 的
//    机器上才暴露走不通。
namespace {

struct WorkerPost {
    bool arrived = false;
    std::uint64_t seq = 0;
};
WorkerPost g_workerPost;
constexpr UINT kWorkerPostMsg = WM_APP + 30;

LRESULT CALLBACK workerPostProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case kWorkerPostMsg:
            g_workerPost.arrived = true;
            g_workerPost.seq = static_cast<std::uint64_t>(wp);
            DestroyWindow(hwnd);  // 和保险库解锁成功时一样：自己关窗，结束模态循环
            return 0;
        case WM_TIMER:
            // 消息万一没能送进来也要让回归测试失败，而不是把探针挂在这里
            KillTimer(hwnd, 1);
            DestroyWindow(hwnd);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

void vaultUiRegression() {
    const std::wstring label = vaultui::menuLabel();
    check(label == L"解锁密码保险库…" || label == L"新建密码保险库…",
          "菜单那一条跟着锁着的保险库走（宿主确实交到了 vaultui）");

    registerClass(L"VaultModalPostProbe", workerPostProc);
    HWND dialog = CreateWindowExW(0, L"VaultModalPostProbe", L"", WS_POPUP, 0, 0, 160, 90, nullptr,
                                  nullptr, g_app.inst, nullptr);
    check(dialog != nullptr, "create a hidden window for the modal-loop check");
    SetTimer(dialog, 1, 2000, nullptr);
    std::thread([dialog]() {
        Sleep(60);  // 先让模态循环跑起来，再投消息
        PostMessageW(dialog, kWorkerPostMsg, 7, 0);
    }).detach();
    dlg::runModalLoop(dialog);
    check(g_workerPost.arrived, "工作线程的消息能送到对话框自己的窗口过程");
    check(g_workerPost.seq == 7, "完成消息带着它自己的那次尝试编号");
}

// 保险库对话框的口令校验都在窗口过程里（ui_vault.cpp），不跑模态循环也能验。
// 挑的都是走不到 Vault::create() 的输入：主密码太短、两次不一致、确认框空着 ——
// 所以这几条不会往 ~/.rshell/vault.dat 写任何东西。
void vaultDialogRegression() {
    registerClass(L"VaultDialogProbe", vaultui::windowProc);
    auto openCreate = []() {
        vaultui::g_state = vaultui::State();
        vaultui::g_state.mode = vaultui::Mode::Create;
        vaultui::g_state.tpmAvailable = false;  // 本机有没有 TPM 不该影响这几条校验
        return CreateWindowW(L"VaultDialogProbe", L"", WS_POPUP, 0, 0, vaultui::dialogWidth(),
                             vaultui::dialogHeight(vaultui::Mode::Create), nullptr, nullptr,
                             g_app.inst, nullptr);
    };
    {
        HWND dialog = openCreate();
        check(dialog != nullptr, "create a hidden vault dialog for the password rules");
        check(vaultui::g_state.password && vaultui::g_state.confirm,
              "新建模式有「主密码」和「再次输入」两个框");
        SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(IDOK, 0), 0);  // 两个框都空着
        check(IsWindow(dialog), "空主密码不关窗口");
        check(vaultui::g_state.note == L"主密码不能为空", "空主密码只在框里给出原因");
        check(!vaultui::g_state.ok, "空主密码没被算成解锁成功");
        DestroyWindow(dialog);
    }
    {
        HWND dialog = openCreate();
        SetWindowTextW(vaultui::g_state.password, L"abcdefghij");
        SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(IDOK, 0), 0);  // 确认框还空着
        check(IsWindow(dialog) && vaultui::g_state.note.empty(), "确认框空着时不提交也不报错");
        check(GetFocus() == vaultui::g_state.confirm, "第一次回车只把焦点挪到确认框");
        check(GetWindowTextLengthW(vaultui::g_state.password) > 0, "主密码留在框里");
        DestroyWindow(dialog);
    }
    {
        HWND dialog = openCreate();
        SetWindowTextW(vaultui::g_state.password, L"abcdefghij");
        SetWindowTextW(vaultui::g_state.confirm, L"abcdefghik");
        SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(IDOK, 0), 0);
        check(IsWindow(dialog), "两次不一致不关窗口");
        check(vaultui::g_state.note == L"两次输入的主密码不一致", "不一致的原因写在框里");
        check(GetWindowTextLengthW(vaultui::g_state.confirm) == 0, "只有填错的确认框被清空");
        check(GetWindowTextLengthW(vaultui::g_state.password) > 0, "用户输入的主密码没被清掉");
        DestroyWindow(dialog);
    }
    {
        HWND dialog = openCreate();
        SetWindowTextW(vaultui::g_state.password, L"abc123");
        SetWindowTextW(vaultui::g_state.confirm, L"abc123");
        SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(IDOK, 0), 0);
        check(IsWindow(dialog), "太短的主密码不关窗口");
        check(vaultui::g_state.note == L"主密码至少 8 个字符（建议 12 个以上）",
              "长度下限在框里说明");
        check(!vaultui::g_state.busy, "校验没过时不会去建保险库");
        DestroyWindow(dialog);
    }
    vaultui::g_state = vaultui::State();
}

void updateToggleRegression() {
    const bool before = g_app.updateCheckOnStart;
    SendMessageW(g_app.main, WM_COMMAND, MAKEWPARAM(IDM_TOGGLE_UPDATE_CHECK, 0), 0);
    check(g_app.updateCheckOnStart != before, "the startup check toggle flips the setting");
    check(g_app.statusText == (g_app.updateCheckOnStart ? L"启动更新检查：开"
                                                        : L"启动更新检查：关"),
          "the toggle reports a clear update-check message");
    check(statusNoticeActive(GetTickCount64()), "the toggle message is active");
    check(g_app.statusUntil > GetTickCount64() + 6000, "the toggle message stays long enough");
    {
        // 最小窗口宽度下，这条提示也必须放得下，不能被状态栏两侧的固定块挤没
        const RECT narrow{0, 0, dp(760), dp(460)};
        const auto layout = statusGeometry(narrow);
        HDC dc = GetDC(g_app.main);
        const int textW = textWidth(dc, g_app.statusText, g_app.uiFont);
        ReleaseDC(g_app.main, dc);
        check(layout.content.right - layout.content.left >= textW,
              "the toggle message fits the status bar at the minimum window width");
    }
    {
        // 光有状态文本还不够：真正画一遍状态栏，确认中间区域确实有文字像素
        RECT client{};
        GetClientRect(g_app.main, &client);
        const int h = g_app.statusH;
        check(h > 0, "the status bar has a height");
        HDC screen = GetDC(nullptr);
        HDC mem = CreateCompatibleDC(screen);
        HBITMAP bmp = CreateCompatibleBitmap(screen, client.right, h);
        HGDIOBJ old = SelectObject(mem, bmp);
        statusui::paintStatusBar(mem, RECT{0, 0, client.right, h}, statusBarState());
        const RECT content = statusGeometry(RECT{0, 0, client.right, h}).content;
        int bright = 0;
        for (int y = content.top; y < content.bottom; y += 2) {
            for (int x = content.left; x < content.right; x += 2) {
                const COLORREF c = GetPixel(mem, x, y);
                if (GetRValue(c) + GetGValue(c) + GetBValue(c) > 300) ++bright;
            }
        }
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
        ReleaseDC(nullptr, screen);
        check(bright > 0, "the toggle message is painted in the status bar");
    }
    SendMessageW(g_app.main, WM_COMMAND, MAKEWPARAM(IDM_TOGGLE_UPDATE_CHECK, 0), 0);
    check(g_app.updateCheckOnStart == before, "toggling twice restores the setting");
    setStatus(L"");
}

// 绘制耗时基线：RSHELL_AI_PAINT_BENCH=1 时跑一次，只打印数字，不做断言。
// 用来对比「整窗重绘」和「只重绘最后一个气泡」的成本，不参与 CI 判定。
void aiPanelPaintBench() {
    const char* enabled = std::getenv("RSHELL_AI_PAINT_BENCH");
    if (!enabled) return;

    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, 460, 760);
    HGDIOBJ old = SelectObject(dc, bmp);

    const std::wstring longBody =
        L"这一行是普通的说明文字，用来模拟真实回答里的长段落，包含中文与 English words 混排。\n\n"
        L"- 列表项一：**加粗** 与 `code`\n"
        L"- 列表项二：看看断行是否正确\n\n"
        L"```bash\nsystemctl status nginx --no-pager\nnginx -t\n```\n";
    const std::wstring shortBody =
        L"先看一下端口有没有在听：`ss -lntp | grep 8080`，如果没有输出说明上游没起来。\n";

    auto run = [&](const char* label, int items, const std::wstring& body, int repeats) {
        ai::ChatPanel panel;
        ai::PanelFonts fonts;
        fonts.ui = g_app.uiFont;
        fonts.bold = g_app.uiFontBold;
        fonts.mono = g_app.font;
        fonts.caption = g_app.tinyFont;
        panel.setFonts(fonts);
        panel.setBounds(RECT{0, 0, 460, 760});
        for (int i = 0; i < items; ++i) {
            panel.addUser(L"第 " + std::to_wstring(i + 1) + L" 个问题：帮我看看服务状态");
            const std::size_t index = panel.beginAssistant();
            for (int k = 0; k < repeats; ++k) panel.appendAssistant(index, body);
            panel.finishAssistant(index, true);
        }

        auto measure = [&](int rounds, bool partial) -> double {
            const ULONGLONG started = GetTickCount64();
            for (int i = 0; i < rounds; ++i) {
                if (partial) {
                    const RECT area = panel.lastItemRect();
                    panel.paint(dc, &area);
                } else {
                    panel.paint(dc);
                }
            }
            return static_cast<double>(GetTickCount64() - started) / rounds;
        };

        panel.paint(dc);  // 预热：把字体/布局缓存建好
        const double full = measure(20, false);
        const double part = measure(20, true);
        std::cout << "BENCH " << label << " items=" << items * 2 << " full=" << full
                  << "ms partial=" << part << "ms\n";
    };

    run("long ", 60, longBody, 4);
    run("short", 12, shortBody, 1);

    // 思考过程（默认展开）：以前每帧整段 DrawText 重排，思考一多窗口就拖不动。
    // 这里测两种情况：静态多条目全量重绘、流式追加逐帧重绘。
    {
        auto makePanel = [&](ai::ChatPanel& panel) {
            ai::PanelFonts fonts;
            fonts.ui = g_app.uiFont;
            fonts.bold = g_app.uiFontBold;
            fonts.mono = g_app.font;
            fonts.caption = g_app.tinyFont;
            panel.setFonts(fonts);
            panel.setBounds(RECT{0, 0, 460, 760});
        };

        ai::ChatPanel panel;
        makePanel(panel);
        for (int i = 0; i < 20; ++i) {
            panel.addUser(L"思考 " + std::to_wstring(i + 1));
            for (int k = 0; k < 6; ++k) panel.appendReasoning(longBody);
            panel.addTool(L"读取", L"", true, L"");  // 工具会结束当前思考段，下一段重新开始
            const std::size_t index = panel.beginAssistant();
            panel.appendAssistant(index, shortBody);
            panel.finishAssistant(index, true);
        }
        auto nowMs = []() {
            LARGE_INTEGER c{}, f{};
            QueryPerformanceCounter(&c);
            QueryPerformanceFrequency(&f);
            return static_cast<double>(c.QuadPart) * 1000.0 / static_cast<double>(f.QuadPart);
        };
        panel.paint(dc);
        constexpr int kRounds = 50;
        double t0 = nowMs();
        for (int i = 0; i < kRounds; ++i) panel.paint(dc);
        const double reasoningFull = (nowMs() - t0) / kRounds;
        t0 = nowMs();
        for (int i = 0; i < kRounds; ++i) {
            const RECT area = panel.lastItemRect();
            panel.paint(dc, &area);
        }
        const double reasoningPart = (nowMs() - t0) / kRounds;
        std::cout << "BENCH reason-static items=100 full=" << reasoningFull
                  << "ms partial=" << reasoningPart << "ms\n";

        // 流式：一条思考边追加边画，共 2000 次小追加（每次只重绘最后一块）
        ai::ChatPanel stream;
        makePanel(stream);
        stream.addUser(L"流式思考");
        constexpr int kChunks = 2000;
        const double s0 = nowMs();
        for (int i = 0; i < kChunks; ++i) {
            stream.appendReasoning(longBody.substr((i % 8) * 10, 10));
            const RECT area = stream.lastItemRect();
            stream.paint(dc, IsRectEmpty(&area) ? nullptr : &area);
        }
        const double reasoningStream = (nowMs() - s0) / kChunks;
        std::cout << "BENCH reason-stream chunks=" << kChunks << " avg=" << reasoningStream
                  << "ms\n";
    }

    // 排版器本身：build 与 draw 分开计时（160KB 的极端文本）
    {
        md::Style style;
        style.normal = g_app.uiFont;
        style.bold = g_app.uiFontBold;
        style.italic = g_app.uiFont;
        style.mono = g_app.font;
        for (auto& font : style.heading) font = g_app.uiFontBold;
        style.bodyHeight = 20;

        std::wstring big;
        for (int i = 0; i < 40; ++i) big += longBody;
        md::LayoutCache cache;
        ULONGLONG t0 = GetTickCount64();
        const int h = cache.build(dc, 420, big, style);
        const ULONGLONG buildMs = GetTickCount64() - t0;
        t0 = GetTickCount64();
        for (int i = 0; i < 5; ++i) cache.draw(dc, 0, 0);
        const double drawMs = static_cast<double>(GetTickCount64() - t0) / 5;
        std::cout << "BENCH md build=" << buildMs << "ms draw=" << drawMs
                  << "ms height=" << h << " bytes=" << (big.size() / 1024) << "KB\n";
    }

    // 单条回答随长度增长时的单帧成本（流式时最关键的一条曲线）
    {
        ai::ChatPanel panel;
        ai::PanelFonts fonts;
        fonts.ui = g_app.uiFont;
        fonts.bold = g_app.uiFontBold;
        fonts.mono = g_app.font;
        fonts.caption = g_app.tinyFont;
        panel.setFonts(fonts);
        panel.setBounds(RECT{0, 0, 460, 760});
        panel.addUser(L"流式回答");
        const std::size_t index = panel.beginAssistant();
        std::size_t bodyBytes = 0;
        for (int step = 0; step < 5; ++step) {
            while (bodyBytes < (1u << (10 + step))) {
                panel.appendAssistant(index, longBody);
                bodyBytes += longBody.size();
            }
            const ULONGLONG started = GetTickCount64();
            for (int i = 0; i < 5; ++i) panel.paint(dc);
            const double ms = static_cast<double>(GetTickCount64() - started) / 5;
            std::cout << "BENCH single body=" << (bodyBytes / 1024) << "KB paint=" << ms << "ms\n";
        }
        panel.finishAssistant(index, true);
    }

    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
}

// Markdown 排版缓存：增量喂入与一次性排版的最终结果必须一致
void markdownCacheRegression() {
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, 420, 600);
    HGDIOBJ old = SelectObject(dc, bmp);

    md::Style style;
    style.normal = g_app.uiFont;
    style.bold = g_app.uiFontBold;
    style.italic = g_app.uiFont;
    style.mono = g_app.font;
    for (auto& font : style.heading) font = g_app.uiFontBold;
    style.bodyHeight = 20;

    std::wstring text =
        L"先看一下服务状态，端口是否在听。\n\n"
        L"- 第一项：**加粗** 与 `code`\n"
        L"- 第二项：普通文字\n\n"
        L"```bash\nsystemctl status nginx\nss -lntp | grep 8080\n```\n\n"
        L"最后一段收尾，用来验证多次追加后的高度和一次排完一致。\n";

    md::LayoutCache whole;
    const int expected = whole.build(dc, 380, text, style);
    check(expected > 0, "markdown layout reports a height");

    // 同一份内容再 build 一次：不应重新折行
    check(whole.build(dc, 380, text, style) == expected, "rebuild with the same text keeps the height");
    check(whole.lastRebuiltBlocks() == 0, "unchanged text rebuilds no blocks");

    // 模拟流式：每次追加几个字符，块级缓存应当只重排变化的块
    md::LayoutCache incremental;
    int maxRebuilt = 0;
    for (std::size_t cut = 1; cut <= text.size(); cut += 7) {
        const std::wstring prefix = text.substr(0, cut);
        incremental.build(dc, 380, prefix, style);
        maxRebuilt = std::max(maxRebuilt, static_cast<int>(incremental.lastRebuiltBlocks()));
    }
    incremental.build(dc, 380, text, style);
    check(incremental.height() == expected, "incremental layout matches a single pass");
    check(maxRebuilt <= 4, "streaming rebuilds only the changed tail blocks");

    // 换宽度必须重排
    const int narrow = incremental.build(dc, 300, text, style);
    check(narrow >= expected, "narrower width never shrinks the text");
    check(incremental.lastRebuiltBlocks() > 0, "a width change rebuilds every block");
    check(incremental.height() == narrow, "height follows the width change");

    // 折行落在词边界：换行的行尾应当是空格，而不是被切开的半个单词
    const std::wstring english =
        L"The quick brown fox jumps over the lazy dog while the layout engine "
        L"measures every glyph so that long identifiers stay readable.";
    md::LayoutCache wrapped;
    wrapped.build(dc, 220, english, style);
    const auto& lines = wrapped.visualLines();
    check(lines.size() > 2, "an English paragraph wraps into several lines");
    bool brokeInsideAWord = false;
    for (std::size_t n = 0; n + 1 < lines.size(); ++n) {
        if (lines[n].text.empty() || lines[n].text.back() != L' ') brokeInsideAWord = true;
    }
    check(!brokeInsideAWord, "wrapping breaks between words, not inside one");

    // 中文没有空格可断：仍要按字宽填满每一行，不能退化成一行一个字
    md::LayoutCache cjk;
    cjk.build(dc, 200, L"这一段中文没有任何可以用来断行的空格，排版器必须按字宽连续填满每一行。", style);
    check(cjk.visualLines().size() >= 2, "CJK text still wraps");
    check(cjk.visualLines().front().text.size() >= 4, "CJK lines stay full");

    // 超长单词（长 URL）只能硬切，但不能切出空行或死循环
    md::LayoutCache url;
    url.build(dc, 120, L"https://example.com/" + std::wstring(140, L'a'), style);
    check(url.visualLines().size() >= 2, "a long token still hard-breaks");

    // 混排字体行：粗体 + 行内代码在同一行 → segments 按段记录字体和 x，
    // 选区高亮与命中测试按段测量，否则宽度和位置都会错位
    md::LayoutCache mixed;
    mixed.build(dc, 380, L"先看 **docker** 和 `logs` 再压缩日志。", style);
    bool foundMixed = false;
    for (const auto& line : mixed.visualLines()) {
        if (line.text.find(L"docker") == std::wstring::npos) continue;
        foundMixed = true;
        check(line.segments.size() >= 3, "a mixed line records one segment per run");
        std::size_t covered = 0;
        bool tiled = true;
        bool hasBold = false;
        bool hasMono = false;
        for (const auto& seg : line.segments) {
            if (seg.start != covered) tiled = false;
            covered = seg.end;
            if (seg.font == style.bold) hasBold = true;
            if (seg.font == style.mono) hasMono = true;
        }
        check(tiled && covered == line.text.size(), "segments tile the whole line");
        check(hasBold && hasMono, "bold and code segments keep their own fonts");
        check(line.segments.front().x == line.x, "the first segment starts at the line origin");
    }
    check(foundMixed, "the mixed line is present");

    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
}

// 导出当前内存 DC（32bpp），用于人工核对选区高亮等视觉效果
void saveDcBmp(HDC dc, int width, int height, const char* path) {
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    std::vector<unsigned char> pixels(static_cast<std::size_t>(width) * height * 4);
    HBITMAP bitmap = static_cast<HBITMAP>(GetCurrentObject(dc, OBJ_BITMAP));
    if (!bitmap) return;
    if (!GetDIBits(dc, bitmap, 0, static_cast<UINT>(height), pixels.data(), &info,
                   DIB_RGB_COLORS))
        return;
    BITMAPFILEHEADER header{};
    header.bfType = 0x4D42;
    header.bfOffBits = sizeof(header) + sizeof(BITMAPINFOHEADER);
    header.bfSize = header.bfOffBits + static_cast<DWORD>(pixels.size());
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(&header), sizeof(header));
    out.write(reinterpret_cast<const char*>(&info.bmiHeader), sizeof(info.bmiHeader));
    out.write(reinterpret_cast<const char*>(pixels.data()),
              static_cast<std::streamsize>(pixels.size()));
}

// 文本选择与复制：拖选消息文本后 Ctrl+C 要能拿到内容；
// markdown 代码块右上角有“复制”按钮，点一下复制整块。
void textSelectionRegression() {
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, 460, 620);
    HGDIOBJ old = SelectObject(dc, bmp);

    ai::ChatPanel panel;
    ai::PanelFonts fonts;
    fonts.ui = g_app.uiFont;
    fonts.bold = g_app.uiFontBold;
    fonts.mono = g_app.font;
    fonts.caption = g_app.tinyFont;
    panel.setFonts(fonts);
    panel.setBounds(RECT{0, 0, 460, 620});

    panel.addUser(L"请检查一下磁盘占用");
    const std::size_t index = panel.beginAssistant();
    panel.appendAssistant(index,
                          L"先看 `/var/lib/docker`，再压缩日志。\n\n"
                          L"```bash\nsystemctl status nginx\nss -lntp | grep 8080\n```\n");
    panel.finishAssistant(index, true);
    panel.paint(dc);

    check(panel.selectLineRange(0, 0, 0, 999), "selecting a line builds a selection");
    check(panel.selectableLineCount() >= 4, "message text is exposed as selectable lines");
    check(panel.selectedText() == L"请检查一下磁盘占用",
          "the selected text matches the message body");

    check(panel.selectLineRange(0, 0, 1, 5), "selection can span lines");
    check(panel.selectedText().rfind(L"请检查", 0) == 0, "selection starts at the anchor");

    // 真实拖动路径：按下 → 移动 → 抬起
    const RECT line0 = panel.selectLineRect(0);
    const RECT line1 = panel.selectLineRect(1);
    check(!IsRectEmpty(&line0) && !IsRectEmpty(&line1), "selectable lines expose screen rects");
    const POINT dragFrom{line0.left + 6, line0.top + 4};
    const POINT dragTo{line1.left + 40, line1.top + 4};
    panel.onMouseDown(dragFrom);
    panel.onMouseMove(dragTo);
    panel.onMouseUp(dragTo);
    check(panel.hasSelection() && !panel.selectedText().empty(),
          "dragging across messages selects text");

    // 混排字体行（普通 + 行内代码）：行宽必须等于按段测量的宽度和，
    // 否则高亮和命中测试会与真实字形错位
    {
        SIZE s1{}, s2{}, s3{};
        const HGDIOBJ f = SelectObject(dc, fonts.ui);
        GetTextExtentPoint32W(dc, L"先看 ", 3, &s1);
        SelectObject(dc, fonts.mono);
        GetTextExtentPoint32W(dc, L"/var/lib/docker", 15, &s2);
        SelectObject(dc, fonts.ui);
        GetTextExtentPoint32W(dc, L"，再压缩日志。", 7, &s3);
        SelectObject(dc, f);
        const int expected = s1.cx + s2.cx + s3.cx;
        bool found = false;
        for (std::size_t i = 1; i < panel.selectableLineCount(); ++i) {
            const RECT line = panel.selectLineRect(i);
            int diff = (line.right - line.left) - expected;
            if (diff < 0) diff = -diff;
            if (diff <= 2) {
                found = true;
                panel.selectLineRange(i, 0, i, 999);
                check(panel.selectedText() == L"先看 /var/lib/docker，再压缩日志。",
                      "the mixed line selects its visible text");
                break;
            }
        }
        if (!found) {
            std::wcout << L"expected=" << expected << L" lines=" << panel.selectableLineCount()
                       << L"\n";
            for (std::size_t i = 1; i < panel.selectableLineCount(); ++i) {
                const RECT line = panel.selectLineRect(i);
                std::wcout << L"  line " << i << L" width=" << (line.right - line.left) << L"\n";
            }
        }
        check(found, "the mixed-font line width matches per-segment measurement");
    }

    std::wstring previous;
    const bool hadText = clipboardText(previous);
    if (copyTextToClipboard(L"rshell-selection-probe")) {
        panel.selectLineRange(0, 0, 0, 999);
        Sleep(30);  // 让上一次剪贴板操作彻底释放
        panel.onKeyDown('C', false, true);
        std::wstring copied;
        if (clipboardText(copied)) {
            if (copied == L"请检查一下磁盘占用") {
                check(true, "Ctrl+C copies the selected text");
            } else {
                std::cout << "clipboard has " << copied.size() << " chars instead of the selection\n";
                check(false, "Ctrl+C copies the selected text");
            }
        } else {
            std::cout << "SKIP clipboard read failed, Ctrl+C check skipped\n";
        }
        if (hadText && !previous.empty()) copyTextToClipboard(previous);
    } else {
        std::cout << "SKIP clipboard is busy, selection copy skipped\n";
    }

    const RECT copyBtn = panel.codeBlockCopyRect(index, 0);
    check(!IsRectEmpty(&copyBtn), "the code block has a copy button");
    if (!IsRectEmpty(&copyBtn)) {
        const POINT center{(copyBtn.left + copyBtn.right) / 2,
                           (copyBtn.top + copyBtn.bottom) / 2};
        panel.onMouseDown(center);
        panel.onMouseUp(center);
        std::wstring copied;
        if (clipboardText(copied)) {
            check(copied.find(L"systemctl status nginx") != std::wstring::npos &&
                      copied.find(L"ss -lntp | grep 8080") != std::wstring::npos,
                  "the code block button copies the whole block");
        } else {
            std::cout << "SKIP clipboard read failed, code block check skipped\n";
        }
    }

    if (const char* shot = std::getenv("RSHELL_SELECT_PREVIEW")) {
        panel.selectLineRange(0, 0, 1, 10);
        panel.paint(dc);
        saveDcBmp(dc, 460, 620, shot);
    }

    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
}

// 思考过程：长文本在流式追加时只切最后一行，内容没变时重绘完全不重新排版。
// 以前这里是每帧 DrawText 整段重排，思考一长窗口就拖不动（100 条长思考单帧 45ms，
// 流式每帧平均 1.2s），所以用切行计数把"增量"行为锁住。
void reasoningWrapRegression() {
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, 440, 620);
    HGDIOBJ old = SelectObject(dc, bmp);

    ai::ChatPanel panel;
    ai::PanelFonts fonts;
    fonts.ui = g_app.uiFont;
    fonts.bold = g_app.uiFontBold;
    fonts.mono = g_app.font;
    fonts.caption = g_app.tinyFont;
    panel.setFonts(fonts);
    panel.setBounds(RECT{0, 0, 440, 620});

    const std::wstring paragraph =
        L"先确认端口在听，再看进程是不是还活着。\n"
        L"如果 ss 没有输出，说明服务根本没起来，先看 systemctl status。\n\n";

    std::wstring body;
    for (int i = 0; i < 40; ++i) body += paragraph;

    const std::size_t beforeFirst = panel.reasoningLinesCut();
    panel.appendReasoning(body);
    panel.paint(dc);
    check(panel.reasoningLinesCut() > beforeFirst, "a long reasoning block gets wrapped");

    // 文本没变时重绘：不应再切任何行
    const std::size_t beforeRepaint = panel.reasoningLinesCut();
    for (int i = 0; i < 5; ++i) panel.paint(dc);
    check(panel.reasoningLinesCut() == beforeRepaint,
          "repainting unchanged reasoning cuts no lines");

    // 流式追加一小段：只重切最后一行（加上新增的那行），前面几十行必须复用
    const std::size_t beforeAppend = panel.reasoningLinesCut();
    panel.appendReasoning(L"再补一句结论。\n");
    panel.paint(dc);
    const std::size_t appended = panel.reasoningLinesCut() - beforeAppend;
    check(appended <= 2,
          ("appending a small chunk only cuts the tail, got " + std::to_string(appended)).c_str());

    // 高度在重复重绘之间保持稳定
    const int height = panel.contentHeight();
    panel.paint(dc);
    check(panel.contentHeight() == height, "reasoning height stays stable across repaints");

    // 增量切行得到的高度，必须和"同样内容一次性排版"完全一致
    ai::ChatPanel once;
    once.setFonts(fonts);
    once.setBounds(RECT{0, 0, 440, 620});
    once.appendReasoning(body + L"再补一句结论。\n");
    once.paint(dc);
    check(once.contentHeight() == height,
          "incremental reasoning wrapping matches a single pass");

    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
}

void aiTaskStateRegression() {
    const char* mode = std::getenv("RSHELL_AI_STATE_TEST");
    if (!mode) return;
    const bool approval = std::string(mode) == "approval";
    ProbeSessionBackend store;
    ai::AiTabContext context;
    context.uiFont = g_app.uiFont; context.boldFont = g_app.uiFontBold;
    context.monoFont = g_app.font; context.captionFont = g_app.tinyFont;
    context.hosts = [&store]() {
        ai::AiHostInfo host; host.id = 7; host.label = L"state-probe"; host.backend = &store;
        return std::vector<ai::AiHostInfo>{host};
    };
    context.activeHostId = []() { return static_cast<std::uintptr_t>(7); };
    context.apiKeyOverride = "test-key";
    ai::AiTab* tab = ai::AiTab::create(g_app.main, context);
    check(tab != nullptr, "AI state test panel is created");
    tab->setBounds(RECT{0, 0, 520, 760});
    tab->show(true);
    tab->sendMessage(L"检查状态");
    check(tab->statusForTest() == L"生成中…", "new AI task reports generating");
    if (approval) {
        waitUntil([&] { return tab->statusForTest() == L"等待确认"; }, "AI shows waiting for approval");
        tab->cancelTurn();
        waitUntil([&] { return tab->statusForTest() == L"已停止"; }, "stopping during approval reports stopped");
    } else {
        waitUntil([&] { return tab->statusForTest() == L"已达到步数上限"; }, "AI reports the step limit");
        const auto& items = tab->transcript();
        check(std::any_of(items.begin(), items.end(), [](const ai::ChatItem& item) {
            return item.body.find(L"调整单次任务最大步数") != std::wstring::npos;
        }), "step-limit notice explains how to continue");
    }
    std::cout << "STATE " << mode << " passed\n";
    ai::AiTab::destroy(tab);
}

// 流式摊开：假服务器每 350ms 推一批 25 字（共 12 批）。界面要把每批摊到接下来几帧，
// 肉眼是连续长字而不是一批蹦一次；也不能像旧的 1/12 那样追不上积压、最后整段倒出来。
// 由 tests/ai_stream_e2e.py 设置环境变量后触发，平时跳过。
void aiStreamSmoothingRegression() {
    if (!std::getenv("RSHELL_AI_STREAM_TEST")) return;

    ProbeSessionBackend store;
    ai::AiTabContext context;
    context.uiFont = g_app.uiFont;
    context.boldFont = g_app.uiFontBold;
    context.monoFont = g_app.font;
    context.captionFont = g_app.tinyFont;
    context.hosts = [&store]() {
        ai::AiHostInfo host;
        host.id = 7;
        host.label = L"stream-probe";
        host.backend = &store;  // 假模型不调用工具，不会被当成 RemoteFs 用
        return std::vector<ai::AiHostInfo>{host};
    };
    context.activeHostId = []() { return static_cast<std::uintptr_t>(7); };
    context.apiKeyOverride = "test-key";

    ai::AiTab* tab = ai::AiTab::create(g_app.main, context);
    check(tab != nullptr, "stream panel is created");
    tab->setBounds(RECT{0, 0, 520, 760});
    tab->show(true);
    tab->sendMessage(L"验证平滑输出");

    std::size_t last = 0;
    std::size_t biggestStep = 0;
    std::size_t lastStep = 0;
    int steps = 0;
    ULONGLONG lastChange = GetTickCount64();
    ULONGLONG firstChange = 0;
    const ULONGLONG deadline = GetTickCount64() + 30000;
    while (GetTickCount64() < deadline) {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        Sleep(5);

        const ai::ChatItem* assistant = nullptr;
        for (const auto& item : tab->transcript())
            if (item.kind == ai::ItemKind::Assistant) assistant = &item;
        const std::size_t size = assistant ? assistant->body.size() : 0;
        const bool streaming = assistant ? assistant->streaming : true;
        if (size != last) {
            biggestStep = std::max(biggestStep, size - last);
            lastStep = size - last;
            if (!firstChange) firstChange = GetTickCount64();
            last = size;
            ++steps;
            lastChange = GetTickCount64();
        }
        if (!streaming && last > 0 && GetTickCount64() - lastChange > 600) break;
    }

    const char* expectedEnv = std::getenv("RSHELL_AI_EXPECT");
    const std::size_t expected =
        expectedEnv ? static_cast<std::size_t>(std::strtoull(expectedEnv, nullptr, 10)) : 0;
    const ULONGLONG revealSpan = lastChange - firstChange;
    std::cout << "STREAM steps=" << steps << " chars=" << last << " expected=" << expected
              << " biggest=" << biggestStep << " lastStep=" << lastStep << " span=" << revealSpan
              << "ms\n";
    for (const auto& item : tab->transcript()) {
        std::string body(item.body.begin(), item.body.end());
        if (body.size() > 120) body.resize(120);
        std::cout << "  item kind=" << static_cast<int>(item.kind) << " body=" << body << "\n";
    }
    check(expected > 0 && last == expected, "every streamed character reaches the panel");
    // 服务器只发了 12 批：步数远多于 12 才说明每批被摊到多帧（打字机），
    // 一步最多 16 字才说明不是一批蹦一次。
    check(steps >= 40 && steps <= 200, "each network batch is spread across several frames");
    check(biggestStep <= 16, "no single reveal dumps a whole batch");
    check(lastStep <= 16, "the tail drains frame by frame instead of dumping at the end");
    check(revealSpan >= 2000, "text keeps arriving across the whole response, not all at once");
    ai::AiTab::destroy(tab);
}

// 超长思考过程：假服务器每 50ms 推 500 字 reasoning_content。
// 以前面板每帧把它整段重排，拖动窗口会卡死（单帧 1 秒以上）；
// 现在应该稳定在一帧几十毫秒内，而且文字完整。
void reasoningStreamRegression() {
    if (!std::getenv("RSHELL_AI_REASON_TEST")) return;

    ProbeSessionBackend store;
    ai::AiTabContext context;
    context.uiFont = g_app.uiFont;
    context.boldFont = g_app.uiFontBold;
    context.monoFont = g_app.font;
    context.captionFont = g_app.tinyFont;
    context.hosts = [&store]() {
        ai::AiHostInfo host;
        host.id = 7;
        host.label = L"reason-probe";
        host.backend = &store;
        return std::vector<ai::AiHostInfo>{host};
    };
    context.activeHostId = []() { return static_cast<std::uintptr_t>(7); };
    context.apiKeyOverride = "test-key";

    ai::AiTab* tab = ai::AiTab::create(g_app.main, context);
    check(tab != nullptr, "reasoning panel is created");
    tab->setBounds(RECT{0, 0, 520, 760});
    tab->show(true);
    tab->sendMessage(L"先想一下再回答");

    // 隐藏的测试窗口收不到 WM_PAINT，直接画到内存 DC，走的是同一个 paint()
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, 520, 760);
    HGDIOBJ oldBmp = SelectObject(dc, bmp);

    std::size_t last = 0;
    int steps = 0;
    double worstPaint = 0;
    double paintTotal = 0;
    int paintCount = 0;
    ULONGLONG lastChange = GetTickCount64();
    const ULONGLONG deadline = GetTickCount64() + 60000;
    while (GetTickCount64() < deadline) {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        Sleep(5);

        std::size_t size = 0;
        bool streaming = true;
        for (const auto& item : tab->transcript()) {
            if (item.kind == ai::ItemKind::Reasoning) {
                size = item.body.size();
                streaming = item.streaming;
            }
        }
        if (size != last) {
            last = size;
            ++steps;
            // 追加之后这一帧的真实耗时（全量重绘，最坏情况）
            const double painted = tab->paintForTest(dc);
            worstPaint = std::max(worstPaint, painted);
            paintTotal += painted;
            ++paintCount;
            lastChange = GetTickCount64();
        }
        if (!streaming && last > 0 && GetTickCount64() - lastChange > 800) break;
    }

    const char* expectedEnv = std::getenv("RSHELL_AI_EXPECT_REASONING");
    const std::size_t expected =
        expectedEnv ? static_cast<std::size_t>(std::strtoull(expectedEnv, nullptr, 10)) : 0;
    const double average = paintCount > 0 ? paintTotal / paintCount : 0.0;
    std::cout << "REASON steps=" << steps << " chars=" << last << " expected=" << expected
              << " paints=" << paintCount << " avgPaint=" << average << "ms worstPaint="
              << worstPaint << "ms\n";
    check(expected > 0 && last == expected, "every streamed reasoning character reaches the panel");
    check(steps >= 10, "reasoning arrives in many chunks, not one final blob");
    // 旧实现是每帧整段 DrawText，20000 字时单帧 1 秒以上；这里给一个宽松上界
    check(paintCount > 0 && worstPaint < 150,
          ("reasoning paint stays under 150ms, got " +
           std::to_string(static_cast<int>(worstPaint))).c_str());
    check(average < 45, ("reasoning paint averages under 45ms, got " +
                         std::to_string(static_cast<int>(average))).c_str());

    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    ai::AiTab::destroy(tab);
}

// 四档 AI 场景在同一个进程里连着跑完：每档写一份自己的 ini（model 决定假服务器
// 推什么），再设上那一档的标记环境变量，交给原来那三个回归。以前是四趟进程各跑
// 一遍全量套件，窗口跟着弹四回。由 tests/gui_tabs_e2e.py 用 RSHELL_AI_TEST_PORT
// 触发，平时跳过。
void aiAllPhases() {
    const char* port = std::getenv("RSHELL_AI_TEST_PORT");
    if (!port) return;
    const std::string base = "http://127.0.0.1:" + std::string(port) + "/v1";
    const fs::path directory = std::filesystem::temp_directory_path();
    for (const char* mode : {"text", "reasoning", "limit", "approval"}) {
        const std::string name(mode);
        const std::string ini = pathToUtf8(directory / ("rshell-ai-" + name + ".ini"));
        std::ofstream out(utf8ToPath(ini), std::ios::binary);
        out << "provider=\nbase_url=" << base << "\nmodel=fake-" << name << "\n"
            << "redact_secrets=1\nauto_approve=0\nsave_sessions=0\n";
        if (name == "limit") out << "max_steps=1\nlimit_steps=1\n";
        out.close();
        _putenv_s("RSHELL_AI_CONFIG", ini.c_str());
        if (name == "text") {
            _putenv_s("RSHELL_AI_STREAM_TEST", "1");
            aiStreamSmoothingRegression();
        } else if (name == "reasoning") {
            _putenv_s("RSHELL_AI_REASON_TEST", "1");
            reasoningStreamRegression();
        } else {
            _putenv_s("RSHELL_AI_STATE_TEST", mode);
            aiTaskStateRegression();
        }
    }
}

// 头部「全屏 / 暂停」按钮：点一下要切换，面板变宽后按钮跟着走、还能点回来。
// （用户报过“全屏按钮失效”，实际是长思考时一帧几百毫秒，点击排不上队。）
void aiPanelFullButtonRegression() {
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, 1200, 700);
    HGDIOBJ old = SelectObject(dc, bmp);

    ai::ChatPanel panel;
    ai::PanelFonts fonts;
    fonts.ui = g_app.uiFont;
    fonts.bold = g_app.uiFontBold;
    fonts.mono = g_app.font;
    fonts.caption = g_app.tinyFont;
    panel.setFonts(fonts);
    panel.setBounds(RECT{0, 0, 440, 620});

    int toggles = 0;
    ai::PanelActions actions;
    actions.onToggleFullScreen = [&]() {
        ++toggles;
        panel.setFullScreen(!panel.fullScreen());
    };
    panel.setCallbacks(actions);

    // 按钮排在关闭按钮左边：14(内边距) + 32(关闭) + 6 + 48*2 + 6*2，中心距右边 184
    auto clickFull = [&](int width) {
        const POINT pt{width - 184, 17};
        panel.onMouseDown(pt);
        panel.onMouseUp(pt);
    };

    panel.paint(dc);
    clickFull(440);
    check(toggles == 1 && panel.fullScreen(), "the header fullscreen button switches to full");
    check(panel.fullScreen(), "panel reports full screen after the click");

    // 全屏后面板变宽，按钮跟着移动；再点一次要能回来
    panel.setBounds(RECT{0, 0, 1200, 700});
    panel.paint(dc);
    clickFull(1200);
    check(toggles == 2 && !panel.fullScreen(), "the same button brings the panel back to docked");

    // 点空白处不应该触发
    panel.onMouseDown(POINT{200, 300});
    panel.onMouseUp(POINT{200, 300});
    check(toggles == 2, "clicking the message area does not toggle full screen");

    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
}

// 局部重绘：只画最后一个气泡的区域时，其余条目要跳过但不能出错
void aiPanelPartialPaintRegression() {
    ai::ChatPanel panel;
    ai::PanelFonts fonts;
    fonts.ui = g_app.uiFont;
    fonts.bold = g_app.uiFontBold;
    fonts.mono = g_app.font;
    fonts.caption = g_app.tinyFont;
    panel.setFonts(fonts);
    panel.setBounds(RECT{0, 0, 420, 600});
    panel.addUser(L"先问一句");
    for (int i = 0; i < 40; ++i) panel.addNotice(L"提示 " + std::to_wstring(i));
    panel.addUser(L"最后一条");

    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, 420, 600);
    HGDIOBJ old = SelectObject(dc, bmp);

    panel.paint(dc);
    const int fullHeight = panel.contentHeight();
    check(panel.contentOverflows(), "many messages overflow the view");

    const RECT view = panel.viewRect();
    check(view.top >= 60 && view.bottom <= 600 - 60, "view rect sits between header and composer");
    const RECT last = panel.lastItemRect();
    check(!IsRectEmpty(&last), "last item rect is available for partial repaint");
    check(last.top >= view.top && last.bottom <= view.bottom, "last item rect stays inside the view");

    // 只画最后一条的区域：不能崩、不能改变测量结果
    panel.paint(dc, &last);
    check(panel.contentHeight() == fullHeight, "partial repaint keeps the measured height");

    // 再全量画一次，确保局部重绘后回到完整状态
    panel.paint(dc);
    check(panel.contentHeight() == fullHeight, "full repaint keeps the measured height");

    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
}

void transferListRegression() {
    auto saved = std::move(g_app.transfers.tasks);
    const bool wasOpen = g_app.transfers.open;
    const int oldScroll = g_app.transfers.scroll;
    g_app.transfers.tasks.clear();
    g_app.transfers.open = true;
    g_app.transfers.scroll = 0;
    for (int i = 0; i < 8; ++i) {
        transfersui::Task task;
        task.id = 800 + i; task.remote = "/same"; task.name = L"item";
        task.cancel = std::make_shared<std::atomic<bool>>(false);
        g_app.transfers.tasks.push_back(task);
    }
    auto layout = transfersui::panelLayout(g_app.transfers, g_app.main);
    check(layout.rows.size() == 5 && layout.rows.front().taskIndex == 0,
          "transfer list initially shows five tasks");
    check(transfersui::panelHeight(g_app.transfers) == layout.band.bottom - layout.band.top,
          "the panel reserves exactly the height its own rows need");
    POINT screen{(layout.band.left + layout.band.right) / 2, (layout.band.top + layout.band.bottom) / 2};
    ClientToScreen(g_app.main, &screen);
    check(transfersui::scrollPanel(g_app.transfers, g_app.main, screen, -WHEEL_DELTA),
          "wheel over the transfer panel is handled");
    layout = transfersui::panelLayout(g_app.transfers, g_app.main);
    check(g_app.transfers.scroll == 2 && layout.rows.front().taskIndex == 2,
          "wheel reveals later tasks and preserves their actual indices");
    const RECT button = layout.rows.front().cancel;
    const transfersui::Hit hit = hitTransfers(g_app.main, POINT{(button.left + button.right) / 2,
                                                               (button.top + button.bottom) / 2});
    check(hit.cancelIndex == 2, "scrolled cancel action targets the right task");
    FsEvent progress; progress.kind = FsEventKind::Progress; progress.path = "/same";
    progress.cancel = g_app.transfers.tasks[0].cancel; progress.bytes = 42; progress.total = 100;
    handleFsEvent(progress);
    check(g_app.transfers.tasks[0].done == 42 && g_app.transfers.tasks[7].done == 0,
          "same-path progress is routed by transfer token");

    // 胶囊把八项折成一行：方向、项数、总进度；单项的百分比不在胶囊上
    const std::wstring running = transfersui::chipText(g_app.transfers);
    check(transfersui::activeCount(g_app.transfers) == 8 && transfersui::failedCount(g_app.transfers) == 0 &&
          running.find(L"↓ 8 项") != std::wstring::npos && running.find(L"42%") != std::wstring::npos,
          "chip summarises running transfers as one percentage");
    g_app.transfers.tasks[3].state = transfersui::State::Failed;
    g_app.transfers.tasks[3].error = "boom";
    check(transfersui::failedCount(g_app.transfers) == 1 &&
          transfersui::chipText(g_app.transfers).find(L"! 1") != std::wstring::npos &&
          transfersui::hasFinished(g_app.transfers),
          "chip warns about failed transfers instead of showing progress");

    // 取消只认还在跑的那一项
    const auto failedFlag = g_app.transfers.tasks[3].cancel;
    check(!transfersui::cancelTask(g_app.transfers, 800 + 99), "cancelling an unknown task changes nothing");
    check(!transfersui::cancelTask(g_app.transfers, 803) && !failedFlag->load(),
          "a failed task cannot be cancelled again");
    check(transfersui::cancelTask(g_app.transfers, 801) && g_app.transfers.tasks[1].cancel->load(),
          "cancelling a running task raises its flag");

    // 清除已结束：还有在跑的就把面板留着，全清了连面板一起收起
    transfersui::clearFinished(g_app.transfers);
    check(g_app.transfers.tasks.size() == 7 && g_app.transfers.tasks.front().id == 800 &&
          g_app.transfers.scroll == 2 && g_app.transfers.open,
          "clear finished keeps the running tasks and their scroll position");
    for (auto& task : g_app.transfers.tasks) task.state = transfersui::State::Done;
    transfersui::clearFinished(g_app.transfers);
    check(g_app.transfers.tasks.empty() && !g_app.transfers.open &&
          transfersui::panelHeight(g_app.transfers) == 0,
          "an empty panel closes itself and stops reserving height");
    check(transfersui::chipText(g_app.transfers).find(L"空闲") != std::wstring::npos,
          "the chip says idle once every task is gone");

    g_app.transfers.tasks = std::move(saved);
    g_app.transfers.open = wasOpen;
    g_app.transfers.scroll = oldScroll;
}

// 检查更新：发现新版本时，标题栏出现可点击的提示胶囊
void updateCheckRegression() {
    check(!g_app.update.tag.empty(), "the title bar exposes the current version");
    check(!g_app.update.newer, "the current version is not marked as an update");
    check(aboutText().find(toWide(appVersion())) != std::wstring::npos,
          "the About dialog shows the current version");

    ReleaseInfo newer;
    newer.ok = true;
    newer.tag = "v99.9.9";
    newer.url = "https://example.invalid/rshell";
    newer.newer = true;
    g_app.update.checkManual = false;
    updateui::handleResult(g_app.update, g_app.main, newer);
    check(g_app.update.tag == "v99.9.9", "a newer release is remembered");
    check(g_app.update.url == "https://example.invalid/rshell", "its page url is remembered");
    check(g_app.update.newer, "a newer release is highlighted");
    const MessageSpec prompt = updateui::promptSpec(newer);
    check(prompt.buttons.size() == 3 && prompt.buttons[0] == L"是" &&
          prompt.buttons[1] == L"GitHub" && prompt.buttons[2] == L"否" && prompt.defaultIndex == 2,
          "update confirmation offers yes, GitHub and no with no as the default");
    const std::string digest(64, 'a');
    const std::string assetUrl = "https://github.com/CodeWithiYouth/rshell/releases/download/v9.0.0/rshell-gui.exe";
    const std::string releaseJson = "{\"tag_name\":\"v9.0.0\",\"body\":\"" + digest +
        "  rshell-gui.exe\\n\",\"assets\":[{\"name\":\"rshell-gui.exe\",\"size\":2048,"
        "\"browser_download_url\":\"" + assetUrl + "\"}]}";
    const ReleaseInfo parsed = parseReleaseInfo(releaseJson, "1.0.0");
    check(parsed.ok && parsed.newer && parsed.downloadUrl == assetUrl && parsed.sha256 == digest && parsed.assetSize == 2048,
          "release metadata selects the official GUI asset and its checksum");
    ReleaseInfo untrusted = parsed;
    untrusted.downloadUrl = "https://example.invalid/rshell-gui.exe";
    check(!downloadRelease(untrusted, L"C:\\unused\\rshell-gui.exe").ok,
          "an unofficial update URL is rejected before downloading");
    const ReleaseInfo badTag = parseReleaseInfo("{\"tag_name\":\"../bad\"}", "1.0.0");
    check(!badTag.ok, "unsafe release tags are rejected");
    if (std::getenv("RSHELL_TEST_LIVE_UPDATE")) {
        const ReleaseInfo official = fetchLatestRelease("0.0.0", 15000);
        check(official.ok && official.newer && !official.sha256.empty(),
              "official release metadata includes a verifiable GUI asset");
        wchar_t directory[MAX_PATH]{};
        check(GetTempPathW(MAX_PATH, directory) > 0, "find update test directory");
        const UpdateDownload downloaded = downloadRelease(official, std::wstring(directory) + L"rshell-test-target.exe");
        check(downloaded.ok && !downloaded.stagedPath.empty(), "official release downloads and passes validation");
        check(DeleteFileW(downloaded.stagedPath.c_str()) != FALSE, "remove the test-only staged download");
        ReleaseInfo corrupt = official;
        corrupt.sha256 = std::string(64, official.sha256[0] == '0' ? '1' : '0');
        const UpdateDownload rejected = downloadRelease(corrupt, std::wstring(directory) + L"rshell-test-target.exe");
        check(!rejected.ok && rejected.stagedPath.empty(), "checksum mismatch rejects the download before staging");
    }
    {
        // 提示胶囊是在 paintTitleBar 里算出来的，探针窗口不显示，得自己画一次
        RECT client{};
        GetClientRect(g_app.main, &client);
        HDC screen = GetDC(nullptr);
        HDC dc = CreateCompatibleDC(screen);
        paintTitleBar(dc, RECT{0, 0, client.right, g_app.titleH});
        DeleteDC(dc);
        ReleaseDC(nullptr, screen);
    }
    check(!IsRectEmpty(&g_app.update.chip), "the title bar shows an update chip");
    check(g_app.update.chip.left > 0 && g_app.update.chip.right < g_app.titleAi.left,
          "the update chip sits left of the AI button");
    {
        // 标题栏默认走 HTCAPTION；版本胶囊必须命中客户区，否则点击会被当成拖动窗口
        POINT center{(g_app.update.chip.left + g_app.update.chip.right) / 2,
                     (g_app.update.chip.top + g_app.update.chip.bottom) / 2};
        ClientToScreen(g_app.main, &center);
        const LRESULT hit = SendMessageW(g_app.main, WM_NCHITTEST, 0,
                                         MAKELPARAM(center.x, center.y));
        check(hit == HTCLIENT, "the version chip is hit-tested as client area");
    }

    // 同版本也保留版本胶囊，只是不再标成“有新版”，仍然能点进发布页
    g_app.update.tag.clear();
    g_app.update.url.clear();
    ReleaseInfo same;
    same.ok = true;
    same.tag = std::string("v") + appVersion();
    updateui::handleResult(g_app.update, g_app.main, same);
    check(g_app.update.tag == same.tag && !g_app.update.newer,
          "the same version still exposes a release link");
    check(g_app.update.url == "https://github.com/CodeWithiYouth/rshell/releases",
          "the same version falls back to the releases page");
    {
        RECT client{};
        GetClientRect(g_app.main, &client);
        HDC screen = GetDC(nullptr);
        HDC dc = CreateCompatibleDC(screen);
        paintTitleBar(dc, RECT{0, 0, client.right, g_app.titleH});
        DeleteDC(dc);
        ReleaseDC(nullptr, screen);
    }
    check(!IsRectEmpty(&g_app.update.chip), "the current version chip stays visible");

    // 请求失败只在日志里记一笔，保留上一次的版本胶囊
    ReleaseInfo failed;
    failed.error = "network down";
    updateui::handleResult(g_app.update, g_app.main, failed);
    check(g_app.update.tag == same.tag, "a failed check keeps the last known version");
}

void titleAiButtonRegression() {
    RECT client{}; GetClientRect(g_app.main, &client);
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    paintTitleBar(dc, RECT{0, 0, client.right, g_app.titleH});
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);

    const RECT& ai = g_app.titleAi;
    check(ai.right > ai.left, "title bar has an AI button");
    check(ai.right <= g_app.titleButtons[0].left, "AI button sits left of the menu button");
    check(ai.left > 0 && ai.right < client.right, "AI button stays inside the title bar");
    check(ai.bottom - ai.top == g_app.titleH, "AI button fills the title bar height");
    check(g_app.titleButtons[0].left - ai.right <= dp(8), "AI button keeps a tight gap to the menu");

    const POINT center{(ai.left + ai.right) / 2, (ai.top + ai.bottom) / 2};
    const bool before = g_app.aiOpen;
    SendMessageW(g_app.main, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(center.x, center.y));
    SendMessageW(g_app.main, WM_LBUTTONUP, 0, MAKELPARAM(center.x, center.y));
    check(g_app.aiOpen != before, "clicking the AI button toggles the panel");
    SendMessageW(g_app.main, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(center.x, center.y));
    SendMessageW(g_app.main, WM_LBUTTONUP, 0, MAKELPARAM(center.x, center.y));
    check(g_app.aiOpen == before, "clicking the AI button again restores the state");
    check(hitAiButton(center), "AI button hit test matches its rectangle");
    check(!hitAiButton(POINT{g_app.titleButtons[0].left + dp(4), center.y}),
          "AI hit test does not swallow the menu button");
}

void windowPlacementRegression() {
    // 解析层：位置是物理像素，尺寸是 96dpi 逻辑像素，格式不对必须拒绝
    placement::Saved parsed;
    check(placement::parseGeometry("10,20,800,600", parsed), "parse window geometry from ui.ini");
    check(parsed.valid && parsed.pos.x == 10 && parsed.pos.y == 20 && parsed.size.cx == 800 &&
              parsed.size.cy == 600, "window geometry fields are read correctly");
    check(!placement::parseGeometry("1,2,3", parsed), "incomplete window geometry is rejected");
    check(!placement::parseGeometry("1,2,0,600", parsed), "empty window size is rejected");
    check(!placement::parseGeometry("1,2,800x600,3", parsed), "malformed window geometry is rejected");

    // 保存的位置已经不在任何屏幕内时，不能把窗口丢到看不见的地方
    placement::Saved offscreen;
    check(placement::parseGeometry("-200000,-200000,800,600", offscreen),
          "parse off-screen window geometry");
    RECT rect{};
    check(!placement::resolve(offscreen, rect),
          "off-screen placement falls back to the default geometry");

    // 保存/读取往返：直接动真实窗口，放在最后一项，避免影响其它布局断言
    const auto path = std::filesystem::temp_directory_path() /
        ("rshell-ui-" + std::to_string(GetCurrentProcessId()) + "-" +
         std::to_string(GetTickCount64()) + ".ini");
    _putenv_s("RSHELL_UI_CONFIG", pathToUtf8(path).c_str());
    _putenv_s("RSHELL_NO_UI_SAVE", "");  // 只让这一项测试真正写临时布局文件
    RECT before{};
    GetWindowRect(g_app.main, &before);
    const int beforeDpi = uiDpi();
    setUiDpi(96);  // 让保存的尺寸按 96dpi 折算，断言不受 CI 缩放比例影响
    MoveWindow(g_app.main, 40, 30, 800, 520, FALSE);
    g_app.windowPlacement = placement::Saved{};
    saveUiLayout();
    g_app.windowPlacement = placement::Saved{};
    placement::load(uiIniPath(), g_app.windowPlacement, uiSaveDisabled());
    check(g_app.windowPlacement.valid, "closing saves the window geometry");
    check(g_app.windowPlacement.pos.x == 40 && g_app.windowPlacement.pos.y == 30,
          "saved window position matches the live window");
    check(std::abs(static_cast<int>(g_app.windowPlacement.size.cx) - 800) <= 1 &&
              std::abs(static_cast<int>(g_app.windowPlacement.size.cy) - 520) <= 1,
          "saved window size matches the live window");

    RECT restored{};
    check(placement::resolve(g_app.windowPlacement, restored),
          "saved placement resolves on screen");
    check(restored.right > restored.left && restored.bottom > restored.top,
          "restored window geometry has a positive size");
    setUiDpi(beforeDpi);

    MoveWindow(g_app.main, before.left, before.top, before.right - before.left,
               before.bottom - before.top, FALSE);
    _putenv_s("RSHELL_NO_UI_SAVE", "1");
    std::error_code error;
    std::filesystem::remove(path, error);
}
// 悬浮审批卡：不抢焦点、不禁用主窗口，点击按钮能把结果回传给等待的 HTTP 线程。
void mcpApprovalCardRegression() {
    const bool mainWasVisible = IsWindowVisible(g_app.main);
    auto findCard = []() -> HWND {
        HWND result = nullptr;
        EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid != GetCurrentProcessId()) return TRUE;
            wchar_t name[64]{};
            if (GetClassNameW(hwnd, name, 64) == 0) return TRUE;
            if (wcscmp(name, L"RshellMcpApprovalCard") != 0) return TRUE;
            *reinterpret_cast<HWND*>(lp) = hwnd;
            return FALSE;
        }, reinterpret_cast<LPARAM>(&result));
        return result;
    };

    auto runOnce = [&](bool allow, const char* what) {
        ai::ToolRequestInfo info;
        info.name = "run_command";
        info.summary = "执行命令：set -e";
        info.detail = "set -e\nsed -i 's/info/warn/' /etc/systemd/system/easytier-relay.service\nrm -rf /tmp/x";
        info.dangerous = false;

        bool approved = !allow;
        std::atomic<bool> finished{false};
        std::thread waiter([&] {
            approved = mcpui::requestApproval(info, "8.148.6.178", "降低服务日志级别");
            finished.store(true);
        });

        MSG msg;
        HWND card = nullptr;
        const ULONGLONG deadline = GetTickCount64() + 3000;
        while (!card && GetTickCount64() < deadline) {
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            card = findCard();
            if (!card) Sleep(10);
        }
        check(card != nullptr, what);
        if (card) {
            check(IsWindowVisible(card), "MCP approval card is visible");
            check(IsWindowVisible(g_app.main),
                  "MCP approval restores the main window when it was hidden");
            check(IsWindowEnabled(g_app.main),
                  "MCP approval card does not disable the main window");
            check((GetWindowLongPtrW(card, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0,
                  "MCP approval card floats above the main window");
            RECT rc{};
            GetClientRect(card, &rc);
            const mcpui::Buttons buttons = mcpui::buttons(rc);
            const RECT& target = allow ? buttons.allow : buttons.deny;
            PostMessageW(card, WM_LBUTTONUP, 0,
                         MAKELPARAM((target.left + target.right) / 2,
                                    (target.top + target.bottom) / 2));
        }

        const ULONGLONG closeDeadline = GetTickCount64() + 3000;
        while (!finished.load() && GetTickCount64() < closeDeadline) {
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            Sleep(10);
        }
        if (waiter.joinable()) waiter.join();
        check(finished.load(), "MCP approval click unblocks the waiting caller");
        check(approved == allow, allow ? "allow click is reported back"
                                       : "deny click is reported back");
        check(findCard() == nullptr, "MCP approval card closes after the click");
        check(IsWindowEnabled(g_app.main), "main window stays enabled after approval");
    };

    runOnce(false, "MCP approval card is created for deny");
    runOnce(true, "MCP approval card is created for allow");
    if (!mainWasVisible) ShowWindow(g_app.main, SW_HIDE);
}

// MCP 服务开关（ui_mcp_settings）：起停、首次生成令牌后要落盘、改权限要重开监听。
// 这里用探针自己的宿主（状态存字符串、落盘只数次数），所以不会真写 ~/.rshell/ui.ini。
int g_mcpSavedCalls = 0;
std::wstring g_mcpStatus;
void mcpSavedProbe() { ++g_mcpSavedCalls; }
void mcpStatusProbe(const std::wstring& text, bool) { g_mcpStatus = text; }

void mcpServerSettingsRegression() {
    mcpui::ServerHost host;
    host.mainWindow = []() { return g_app.main; };
    host.status = mcpStatusProbe;
    host.saved = mcpSavedProbe;
    host.resolveHost = resolveMcpHost;  // 只有界面线程能读会话标签数组
    mcpui::configureServer(host);

    mcpui::Server server;
    server.port = 18765;  // 避开默认的 8765：真正的 rshell 可能正占着
    server.enabled = true;

    mcpui::applyServer(server);  // 启动阶段：只写状态栏，不弹提示
    check(server.instance && server.instance->running(), "enabling MCP starts the listener");
    check(server.instance && server.instance->port() == server.port,
          "MCP listens on the configured port");
    check(!server.token.empty(), "the first start generates an access token");
    check(g_mcpSavedCalls == 1, "a new token is saved immediately");
    check(g_mcpStatus.find(L"\u5df2\u5f00\u542f") != std::wstring::npos,
          "startup writes the status bar only");

    mcpui::applyServer(server);  // 已经开着：什么都不做
    check(server.instance && server.instance->running(), "the listener survives a repeat call");
    check(g_mcpSavedCalls == 1, "a running service is not restarted");

    mcpui::togglePermission(server, server.allowWrite);
    check(server.allowWrite, "the write permission toggles");
    check(server.instance && server.instance->running(),
          "a permission change restarts the listener so it takes effect");
    check(g_mcpSavedCalls == 2, "a permission change is saved");
    check(g_mcpStatus.find(L"\u6743\u9650\u5df2\u66f4\u65b0") != std::wstring::npos,
          "a permission change reports the new state");

    mcpui::toggleServer(server);
    check(!server.enabled, "the menu toggle turns the service off");
    check(!server.instance || !server.instance->running(), "turning it off stops the listener");
    check(g_mcpSavedCalls == 3, "turning the service off is saved");
    check(g_mcpStatus.find(L"\u5df2\u5173\u95ed") != std::wstring::npos,
          "turning it off says so in the status bar");

    server.enabled = true;  // 相当于 ui.ini 里 mcp=1 且 mcptoken 已有值
    const std::string storedToken = server.token;
    mcpui::applyServer(server);
    check(server.instance && server.instance->running(),
          "a stored token starts the service again without a new one");
    check(server.token == storedToken, "a stored token is not rotated");
    check(g_mcpSavedCalls == 3, "a stored token does not trigger another save");

    mcpui::shutdown(server);
    check(!server.instance || !server.instance->running(), "shutdown stops the listener");

    mcpui::configureServer(mcpSettingsHost());  // 后面的测试用真正的宿主
}

// 后台触发的模态框：owner 是隐藏/最小化窗口时，对话框也必须落在可见工作区，
// 关闭后 owner 必须恢复可用。dialog 在测试线程上跑（和真实调用一致），
// 由旁路线程观察并关掉它。
void dialogPlacementRegression() {
    struct Result {
        bool found = false;
        bool inside = false;
        bool workAreaKnown = false;
        bool ownerDisabled = false;
    } result;

    std::thread inspector([&result] {
        HWND dialog = nullptr;
        for (int attempt = 0; attempt < 250; ++attempt) {
            dialog = nullptr;
            EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
                DWORD pid = 0;
                GetWindowThreadProcessId(hwnd, &pid);
                if (pid != GetCurrentProcessId()) return TRUE;
                wchar_t name[64]{};
                if (GetClassNameW(hwnd, name, 64) == 0) return TRUE;
                if (wcscmp(name, L"RshellMessageDialog") != 0) return TRUE;
                *reinterpret_cast<HWND*>(lp) = hwnd;
                return FALSE;
            }, reinterpret_cast<LPARAM>(&dialog));
            if (dialog && IsWindowVisible(dialog)) break;
            Sleep(20);
        }
        if (!dialog) return;

        result.found = true;
        RECT rect{};
        GetWindowRect(dialog, &rect);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        const HMONITOR monitor = MonitorFromWindow(dialog, MONITOR_DEFAULTTONEAREST);
        if (monitor && GetMonitorInfoW(monitor, &info)) {
            const RECT& work = info.rcWork;
            result.workAreaKnown = true;
            result.inside = rect.left >= work.left && rect.top >= work.top &&
                            rect.right <= work.right && rect.bottom <= work.bottom;
        }
        // ShowWindow 到 EnableWindow(owner) 之间有一小段同线程代码，
        // 旁路线程可能正好卡在这个窗口期，稍等它稳定下来再记录。
        for (int i = 0; i < 50 && IsWindowEnabled(g_app.main); ++i) Sleep(10);
        result.ownerDisabled = !IsWindowEnabled(g_app.main);
        PostMessageW(dialog, WM_CLOSE, 0, 0);
    });

    MessageSpec spec;
    spec.kind = 0;
    spec.title = L"dialog probe";
    spec.text = L"probe";
    showMessage(spec);
    if (inspector.joinable()) inspector.join();

    check(result.found, "message dialog is created for placement test");
    check(result.workAreaKnown, "dialog has a monitor");
    check(result.inside, "dialog stays inside the monitor work area");
    check(result.ownerDisabled, "owner is disabled while the dialog is open");
    check(IsWindowEnabled(g_app.main), "owner is re-enabled after the dialog closes");
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--history-commands") {
        g_app.connectionId=31337;
        std::ofstream out(utf8ToPath(argv[2]),std::ios::binary);
        out << cwdHookInput(cwdHookPhase1Command(),1) << '\n'
            << cwdHookInput(buildCwdHookScript(2)+"; "+cwdHookAckCommand(2),2) << '\n'
            << cwdHookInput(buildCwdHookRestoreEcho()+"; "+cwdHookAckCommand(3),3) << '\n'
            << cwdHookInput("stty echo",4) << '\n';
        return out ? 0 : 1;
    }
    HWND window = nullptr;
    const auto settings=std::filesystem::temp_directory_path() / ("rshell-tabs-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64())+".ini");
    const auto aiSettings=std::filesystem::temp_directory_path() / ("rshell-ai-"+std::to_string(GetCurrentProcessId())+".ini");
    const char* inheritedAiConfig = std::getenv("RSHELL_AI_CONFIG");
    const std::string runnerAiConfig = inheritedAiConfig ? inheritedAiConfig : "";
    _putenv_s("RSHELL_AI_CONFIG", pathToUtf8(aiSettings).c_str());
    try {
        _putenv_s("RSHELL_NO_UI_SAVE", "1");  // 探针不改用户真实布局
        g_app.inst = GetModuleHandleW(nullptr); setUiDpi(96);
        auto runtime = std::make_shared<Libssh2Runtime>(); g_app.runtime = runtime;
        g_app.store=SessionStore::load(pathToUtf8(settings));
        startGdiplus();
        registerClass(kMainClass, mainProc); registerClass(kListClass, fileListProc); registerClass(kTermClass, terminalProc);
        registerClass(L"TabsManagerProbe",sessions::windowProc);
        window = CreateWindowExW(0,kMainClass,L"tab-regression",WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,
            0,0,1120,720,nullptr,nullptr,g_app.inst,nullptr);
        check(window != nullptr,"create hidden GUI window");
        // 会话管理窗口的宿主（解锁保险库、状态栏、标签页改名、当前会话、连接）：
        // 探针直接驱动窗口本体时要先交这份，和 openSessionManager() 交的是同一份。
        sessions::configure(sessionManagerHost());
        // 保险库那一层同理（菜单文字、锁定/解锁命令都要宿主）：探针不调 wWinMain，
        // 所以这里交的和 wWinMain 交的是同一份。
        vaultui::configure(vaultHost());
        // 检查更新那一层同理：状态栏、重排、「是不是正在退出」都要宿主
        updateui::configure(updateHost());
        // MCP 审批卡同理：主窗口句柄和「是不是正在退出」都得交进去，
        // 没交的话 requestApproval() 连该把卡片投给谁都找不到。
        mcpui::configure(mcpApprovalHost());
        mcpui::configureServer(mcpSettingsHost());
        // 传输面板同理：状态栏高度、会话标识、重排和状态栏文案
        transfersui::configure(transfersHost());
        edit::configure(editHost());
        dndui::configure(dndHost());
        tweenRegression();
        stateRegression();
        shellOutputBufferRegression();
        terminalReceiveRegression();
        terminalPartialPaintRegression();
        terminalPaintFrameRegression();
        panelScrollRegression();
        panelReasoningGroupingRegression();
        panelReadingAnchorRegression();
        sessionMgrLayoutRegression();
        sessionButtonBorderRegression();
        aiTabRegression();
        aiStreamQueueRegression();
        aiSessionHistoryRegression();
        aiUnlockCancelRegression();
        statusHintRegression();
        statusBarRegression();
        autoReconnectRegression();
        fsLoadingRegression();
        fileListGeometryRegression();
        splitterRegression();
        fsCollapseRegression();
        pasteFocusRegression();
        termInputRegression();
        termCharRegression();
        connectionPlanRegression();
        hostKeyRegression();
        layoutRegression();
        connectionLogRegression();
        chromeHitRegression();
        sessionTabsRegression();
        tabNavRegression();
        fileChannelRegression();
        fontSetRegression();
        proxyApplyRegression();
        dndRegression();
        aiPanelPaintBench();
        {
            struct RestoreAiConfig {
                std::string isolated;
                ~RestoreAiConfig() { _putenv_s("RSHELL_AI_CONFIG", isolated.c_str()); }
            } restore{pathToUtf8(aiSettings)};
            if (!runnerAiConfig.empty()) _putenv_s("RSHELL_AI_CONFIG", runnerAiConfig.c_str());
            aiTaskStateRegression();
            aiStreamSmoothingRegression();
            reasoningStreamRegression();
        }
        aiAllPhases();
        aiPanelFullButtonRegression();
        markdownCacheRegression();
        reasoningWrapRegression();
        textSelectionRegression();
        aiPanelPartialPaintRegression();
        mainMenuRegression();
        submenuHoverRegression();
        fileIconKindRegression();
        promptDialogRegression();
        secretSyncRegression();
        vaultUiRegression();
        vaultDialogRegression();
        updateToggleRegression();
        fileEditRegression();
        transferListRegression();
        updateCheckRegression();
        titleAiButtonRegression();
        terminalDockReflowRegression();
        windowPlacementRegression();
        dialogPlacementRegression();
        mcpApprovalCardRegression();
        mcpServerSettingsRegression();
        buttonAndConnectionAnimationRegression();
        chromeUiRegression();
        aiOpenAnimationRegression();
        mainPartialPaintRegression();
        if (argc == 5) networkRegression(std::stoi(argv[1]),argv[2],argv[3],argv[4]);
        DestroyWindow(window); window = nullptr;
        stopGdiplus(); g_app.runtime.reset();
        std::error_code error; std::filesystem::remove(settings,error);
        std::filesystem::remove(aiSettings, error);
        _putenv_s("RSHELL_AI_CONFIG", runnerAiConfig.c_str());
        std::cout << "PASS: " << checks << " multi-tab state, event routing, cleanup and DPI checks\n";
        return 0;
    } catch (const std::exception& ex) {
        if (window) DestroyWindow(window);
        std::error_code error; std::filesystem::remove(settings,error);
        std::filesystem::remove(aiSettings, error);
        _putenv_s("RSHELL_AI_CONFIG", runnerAiConfig.c_str());
        std::cerr << "FAIL after " << checks << " checks: " << ex.what() << '\n';
        return 1;
    }
}

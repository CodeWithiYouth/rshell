// ui_dialog.h - 自绘对话框的控件层
//
// 这里只有「机制」：无边框圆角卡片、标题区与关闭按钮、暗色输入框、owner-draw 按钮、
// 自绘勾选框、输入框圆角外框、模态循环（置顶抢前台、禁用 owner、关闭后恢复原状）。
// 弹什么对话框、按钮按下去干什么，仍归各个界面自己（消息框、会话管理、保险库、MCP 审批…）。
//
// 原先这套东西住在 gui_main.cpp 的匿名命名空间里，想复用就得回头抓 g_app：
// 字体、DPI、宿主窗口句柄都在那儿。现在这一层只读自己 configureXxx() 到的 Style，
// 不认 App；自绘弹出菜单（ui_menu.h）用的也是同一份 Style 和这里的窗口类注册。
#pragma once

#ifdef _WIN32

#include <windows.h>

#include <cstdint>
#include <functional>
#include <string>

#include "ui_theme.h"

namespace rshell::dlg {

// 卡片 / 输入框 / 次级按钮底色。注意 bgCard 取的是面板色，和 ui::bgCard 不是一个值。
constexpr std::uint32_t bgCard = ui::bgPanel;
constexpr std::uint32_t bgInput = 0x0E1723;
constexpr std::uint32_t bgBtn = ui::bgCard;

// 界面字体一套五个。对话框要显示等宽内容（主机指纹、错误详情、命令片段），
// 所以等宽那份也在这一份里，各界面别自己传字体。
struct Fonts {
    HFONT ui = nullptr;      // 正文
    HFONT uiBold = nullptr;  // 强调、图标符号
    HFONT title = nullptr;   // 对话框标题
    HFONT tiny = nullptr;    // 副标题、菜单快捷键
    HFONT mono = nullptr;    // 等宽
};

// 这一层需要的宿主资源。分两组给是因为生命周期不同：进程实例和图标启动时拿到就不再变，
// 字体随 DPI 重建，每次重建都要把这一份更新掉。
struct Style {
    HINSTANCE instance = nullptr;
    HICON appIcon = nullptr;       // 带程序图标注册窗口类时用
    HICON appIconSmall = nullptr;
    HWND mainWindow = nullptr;     // 找不到可用 owner 时的定位锚点
    Fonts fonts;
    int uiTextH = 0;  // 界面字体行高：单行输入框靠它垂直居中
};

// 窗口类在字体建好之前就得注册，所以实例与图标单独交一次（wWinMain 里拿到就交）
void configureHost(HINSTANCE instance, HICON appIcon, HICON appIconSmall);
// 每次字体重建之后跟着更新（字号跟 DPI 走）
void configureFonts(HWND mainWindow, const Fonts& fonts, int uiTextH);
const Style& style();

// 自绘窗口类的注册只差 style / 光标 / 背景 / 是否带程序图标
bool registerWindowClass(WNDPROC proc, const wchar_t* name, UINT style = 0,
                         LPCWSTR cursor = IDC_ARROW, HBRUSH background = nullptr,
                         bool appIcon = false);

HBRUSH editBrush();  // 输入框底色画刷（WM_CTLCOLOR* 要返回一个存活刷子）
HBRUSH cardBrush();

void styleEdit(HWND edit);            // 换深色背景、去掉系统边框、回车/ESC 交回父窗口
void styleButton(HWND button, bool primary);

void paintButton(HDC dc, const RECT& rc, const std::wstring& label, bool primary, bool hover,
                 bool pressed, bool focused, bool enabled);
void paintInputFrame(HDC dc, const RECT& rc, bool focused);
void applyRoundRegion(HWND hwnd, int width, int height);

// 卡片标题 + 副标题 + 右上角 ×
void paintFrame(HDC dc, const RECT& rc, const std::wstring& title, const std::wstring& subtitle,
                bool closeHover);
int closeButtonSize();
int closeButtonLeft(const RECT& rc);
int closeButtonTop();
bool isOnCloseButton(HWND hwnd, POINT pt);
bool closeHover(HWND hwnd);  // 自绘卡片自己画标题区时问这里
void trackCloseHover(HWND hwnd, int x, int y);

// 统一的对话框绘制入口：双缓冲 + 圆角卡片 + 标题，extra 画自己的内容
void paintDialog(HWND hwnd, const std::wstring& title, const std::wstring& subtitle,
                 const std::function<void(HDC)>& extra = nullptr);
// 无边框 + 阴影 + 暗色 DWM 边 + 圆角，居中于 owner / 当前显示器，并夹进工作区
HWND createDialogWindow(const wchar_t* className, const std::wstring& title, int width, int height);
LRESULT hitTestDialog(HWND hwnd, LPARAM lp);  // 顶部当标题栏可拖，关闭按钮留在客户区
bool handleDialogColor(UINT msg, HDC dc, HWND control, LRESULT& result);
void handleDrawItem(HWND hwnd, const DRAWITEMSTRUCT& dis);
void runModalLoop(HWND dlg);

// 对话框里用的通用控件
std::wstring textOf(HWND control);  // 读文本；密码框也走这里，读完就地清零副本
void useUiFont(HWND control);
HWND addEdit(HWND parent, int id, const std::wstring& text, int x, int y, int w, int h,
             DWORD extraStyle = 0);
HWND addButton(HWND parent, int id, const wchar_t* text, int x, int y, int w, int h,
               bool primary = false);
HWND addCheckbox(HWND parent, int id, const std::wstring& text, int x, int y, int w, int h);
void paintCheckbox(HDC dc, const RECT& rc, const std::wstring& label, bool checked, bool pressed);
void rememberEditFrame(HWND edit, const RECT& frame);
const RECT* editFrame(HWND edit);
bool focusEditAt(HWND parent, POINT pt);  // 点在外框留白里也要能聚焦到输入框
void paintEditFrame(HDC dc, HWND parent, HWND edit);

}  // namespace rshell::dlg

#endif  // _WIN32

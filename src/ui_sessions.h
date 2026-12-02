// ui_sessions.h - 会话管理窗口：左边是现有会话，右边是同一份表单
//
// 这一层管这个窗口本身：列表与表单控件、布局、滚动与命中测试、绘制、快捷键，
// 以及「保存 / 删除 / 清除口令」在会话清单上的那一套（校验、重名检查、落盘、
// 口令条目跟着改名或作废）。
//
// 窗口之外的事一律由宿主回答（Host）：保险库锁着时怎么请用户解锁、状态栏怎么提示、
// 主窗口的按钮和标签页怎么跟着变、「当前会话」归谁、以及「连过去」到底做什么。
// 这一层不认 App：它只认交进来的 Host 和 ui_dialog.h 那份字体与宿主资源。
#pragma once

#ifdef _WIN32

#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "session_store.h"  // Session / SessionStore
#include "vault.h"          // Vault：只为文案（口令存到哪里）

namespace rshell::sessions {

// 窗口自己的状态。放在 sessions 里而不是匿名命名空间：布局与保存的回归测试要直接构造它。
struct State {
    HWND dlg = nullptr;
    HWND name = nullptr;
    HWND host = nullptr;
    HWND port = nullptr;
    HWND user = nullptr;
    HWND key = nullptr;
    HWND note = nullptr;
    HWND proxyUrl = nullptr;
    HWND proxyUser = nullptr;
    HWND proxyPass = nullptr;
    HWND keepAliveSec = nullptr;
    bool keepAliveOn = false;
    HWND pwdClear = nullptr;
    int selected = -1;  // -1 = 正在新建会话
    int hover = -1;
    int scroll = 0;
    bool connectAfterClose = false;
    std::string connectName;
};

// 左栏列表与右栏表单的位置都从同一份布局算出来，绘制和建控件不会错位
struct Layout {
    RECT name;
    RECT host;
    RECT port;
    RECT user;
    RECT key;
    RECT note;
    RECT proxyUrl;
    RECT proxyUser;
    RECT proxyPass;
    RECT keepAliveBox;
    RECT keepAliveSec;
    RECT hint;
    int keepAliveLabelX = 0;
    int keepAliveUnitX = 0;
    RECT browse;
    RECT pwdState;
    RECT pwdClear;
    RECT labelSave;
    RECT save;
    RECT remove;
    RECT btnNew;
    RECT btnClose;
    RECT btnConnect;
    int left = 0;
    int labelW = 0;
    int userLabelX = 0;
    int proxyPassLabelX = 0;
    int listBottom = 0;
};

// 宿主交进来的东西：会话清单、保险库（只为文案）、当前会话，和窗口之外的那几件事。
//
// 那几件事是普通函数指针而不是 std::function：宿主就是 gui_main，交进来的全是不捕获
// 任何东西的函数。std::function 会为每个 lambda 生成一份模板实例和一张虚表，六个回调
// 白占几 KB，而这里没有任何「带状态的回调」要装。
struct Host {
    SessionStore* store = nullptr;          // 列表、find、upsert、remove、save 都在它上面
    const Vault* vault = nullptr;           // 「已保存到 ___」「旧口令已从 ___ 删除」这些文案要它
    const std::string* currentSession = nullptr;  // 正连着哪条会话（列表里给它画个绿点）

    // 要动已保存的口令而保险库锁着时，先请用户解锁；用户取消就返回 false
    bool (*unlockVault)() = nullptr;
    // 状态栏提示归宿主（这个窗口不画主窗口）
    void (*status)(const std::wstring& text) = nullptr;
    // 清单变了：主窗口的按钮和标题要跟着变
    void (*changed)() = nullptr;
    // 会话改名：标签页里的那份名字跟着改
    void (*renamed)(const std::string& from, const std::string& to) = nullptr;
    // 保存完之后「当前会话要不要跟着走」由宿主判断（它才知道连接忙不忙）
    void (*saved)(const Session& savedSession) = nullptr;
    // 窗口关掉之后真去连：连哪条、用哪个标签页、口令从哪儿取，都是宿主的账
    void (*connect)(const std::string& name) = nullptr;
};

// 交一次宿主（openManager 之前）
void configure(const Host& host);

// 窗口过程：openManager() 自己注册窗口类用它，回归测试也拿它建隐藏窗口
LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

extern State g_state;

int windowWidth();
int windowHeight();
Layout makeLayout();

// 把一条会话填进表单；传空 Session 就是空表单
void loadForm(const Session& session);
// 校验 + 落盘 + 口令条目跟着走。校验不过返回 false（焦点已挪到出问题那一栏）
bool saveForm(HWND dialog);

// 打开窗口并跑模态循环；关掉后如果用户点了「连接」，调 host.connect
void openManager(bool startBlank = false);

}  // namespace rshell::sessions

#endif  // _WIN32

// ui_vault.h - 密码保险库在界面上的那一套：「新建 / 解锁」对话框 + 菜单里的那一条命令
//
// 建库和解锁都在同一个对话框里完成：
//   - 口令校验就地做：错了只在框里给出原因并选中原来的输入，不关窗口；
//   - 口令只活到 Vault::create()/open() 返回：控件销毁前清空，Vault 自己
//     用 DPAPI 密文 + VirtualLock 保管 DEK；
//   - 解锁模式在「文件里有 TPM slot 且本机 TPM 可用」时默认先自动试 TPM：
//     TPM 在后台线程里解锁，期间点「取消」就改用主密码；失败也直接落回主密码输入；
//     输入框旁边保留一个「用 TPM 解锁」按钮，失败后可以重试；
//   - 新建时可以顺带启用 TPM：enableTpm 要在 TPM 里生成 RSA 密钥（首次约 3 秒），
//     所以先把界面刷成「正在…」，否则用户会以为点了没反应。
//
// 这一层不认 App。保险库本体、会话清单（清理孤儿条目用）、状态栏怎么写、主窗口要不要重画，
// 全由宿主交进来（Host）。TPM 的后台尝试和它的完成消息在这一层内部闭环：
// 工作线程的结果只交给对话框自己，主窗口不再代收这类消息。
#pragma once

#ifdef _WIN32

#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "session_store.h"  // SessionStore：清理没有归属的口令条目时要认会话清单
#include "vault.h"          // Vault：解锁成功就写回宿主交进来的那一份

namespace rshell::vaultui {

enum class Mode { Create, Unlock };

// 对话框自己的状态。放在外面而不是匿名命名空间里：口令校验的回归测试要直接构造它
// （填好 mode、假装本机没有 TPM），也要读框里那行提示。
struct State {
    Mode mode = Mode::Unlock;
    HWND dlg = nullptr;
    HWND password = nullptr;
    HWND confirm = nullptr;    // 仅新建
    HWND tpm = nullptr;        // 仅新建：启用 TPM 的勾选框（本机没 TPM 就不建）
    HWND tpmButton = nullptr;  // 仅解锁：用 TPM 解锁
    bool tpmAvailable = false;
    bool hasTpmSlot = false;
    bool tpmChecked = false;
    bool busy = false;
    bool ok = false;
    bool viaTpm = false;
    bool tpmEnableFailed = false;  // 新建成功但 TPM 没启用：关掉窗口后再提示
    std::string tpmEnableError;
    std::wstring note;  // 框内一行提示（进度 / 错误）
    bool noteIsError = false;
};

extern State g_state;

// 窗口过程：prompt() 自己注册窗口类用它，口令校验的回归测试也拿它建隐藏窗口。
// 直接拿它建窗口时别走「提交成功」那条路：解锁结果要写进宿主交进来的那份 Vault，
// 没交宿主（或者拿真保险库试）都不是回归测试想要的东西。
LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

// 对话框尺寸（已按 DPI 换算）：建窗口、绘制和回归测试共用这一份
int dialogWidth();
// 新建要多一个确认框和勾选框，窗口比解锁高
int dialogHeight(Mode mode);

struct Result {
    bool ok = false;
    bool created = false;  // 这次建了库
    bool viaTpm = false;   // 这次是 TPM 解锁，没有读主密码
};

// 宿主交进来的东西：保险库本体、会话清单，和「状态栏怎么写、主窗口要重画」这两件事。
//
// 用普通函数指针而不是 std::function：宿主就是 gui_main，交进来的全是不捕获任何东西的
// 函数，std::function 只会为每个 lambda 多生成一份模板实例和一张虚表。
struct Host {
    Vault* vault = nullptr;  // 新建 / 解锁成功时写回这里
    // 会话清单：解锁后清理「会话已删 / 已取消记住密码」留下的孤儿条目
    SessionStore* store = nullptr;
    // 状态栏提示归宿主（这一层不画主窗口）
    void (*status)(const std::wstring& text) = nullptr;
    // 保险库状态变了：状态栏上的解锁标记、菜单文字都要跟着变
    void (*redrawn)() = nullptr;
};

// 交一次宿主（主窗口建好之后；Host 里指到的都是活到进程结束的东西）
void configure(const Host& host);

// 弹「新建 / 解锁」对话框；成功时 *host.vault 已解锁
Result prompt(Mode mode);
// 已解锁 -> true；有 vault.dat -> 弹解锁框；没有文件 -> false
bool unlock();
// 菜单项的文字：已解锁 -> 「锁定密码保险库」，否则按文件在不在选「解锁 / 新建」
std::wstring menuLabel();
// 菜单里那一条：已解锁就锁定（DEK 从内存里抹掉），否则新建或解锁
void command();

}  // namespace rshell::vaultui

#endif  // _WIN32

// ui_vault.cpp - 密码保险库对话框与菜单入口的实现（对外语义见 ui_vault.h）
#include "ui_vault.h"

#ifdef _WIN32

#include <windows.h>

#include <windowsx.h>  // GET_X_LPARAM / GET_Y_LPARAM

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>

#include "credential_store.h"  // setCredentialVault
#include "secret.h"            // wipeWideString
#include "ui_dialog.h"
#include "ui_gdi.h"
#include "ui_log.h"
#include "ui_message.h"
#include "ui_metrics.h"
#include "ui_secrets.h"
#include "ui_theme.h"
#include "util.h"

namespace rshell::vaultui {

namespace {

// 窗口之外的事都在这一份里（见 ui_vault.h 的 Host），由 configure() 交进来。
Host g_host;

// 字体和宿主资源由 dlg::configureHost() / configureFonts() 交下来（见 ui_dialog.h）。
// 这一层只认这几个取之即用的东西，不认 App。
HFONT uiFont() { return dlg::style().fonts.ui; }
HFONT tinyFont() { return dlg::style().fonts.tiny; }

// TPM 解锁是同步的 BCrypt/NCrypt 调用（实测 0.4~0.8 秒），放到工作线程里跑，
// 这样对话框还能响应「改用主密码」。取消后结果直接丢弃（Vault 析构时清密钥）。
struct Attempt {
    std::atomic<bool> cancelled{false};
    std::atomic<bool> ready{false};  // 结果字段写入完成后置位（release/acquire）
    bool ok = false;
    std::string error;
    Vault vault;
};

// 这份 shared_ptr 只有 UI 线程读写：工作线程只碰自己持有的那份 Attempt 的字段。
std::shared_ptr<Attempt> g_attempt;
// 每次尝试一个编号，完成消息带着它回来。对不上号的就是已经取消、或者被后来的尝试
// 顶掉的旧结果，直接扔掉——不用把 Attempt 本身塞进消息里传一圈。
std::uint64_t g_attemptSeq = 0;

constexpr UINT kTpmStart = WM_APP + 20;  // 对话框内部：WM_CREATE 之后开始尝试
constexpr UINT kTpmDone = WM_APP + 21;   // 工作线程 → 对话框：结果已经写进 g_attempt

constexpr int ID_TPM = 301;
constexpr int ID_TPM_UNLOCK = 302;

void setNote(HWND hwnd, const std::wstring& text, bool isError) {
    g_state.note = text;
    g_state.noteIsError = isError;
    if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
}

// 慢操作（PBKDF2 0.1 秒 / TPM 0.4~3 秒）期间禁用控件，并立刻把「正在…」画出来
void setBusy(HWND hwnd, bool busy, const std::wstring& note) {
    g_state.busy = busy;
    for (HWND control : {g_state.password, g_state.confirm, g_state.tpm, g_state.tpmButton}) {
        if (control && IsWindow(control)) EnableWindow(control, busy ? FALSE : TRUE);
    }
    if (hwnd) {
        g_state.note = note;
        g_state.noteIsError = false;
        // 后面是同步的耗时调用：不强制重绘的话，提示要等操作结束才出现
        InvalidateRect(hwnd, nullptr, TRUE);
        if (busy) UpdateWindow(hwnd);
    }
}

// 取消正在跑的 TPM 尝试：结果之后才回来也没关系，工作线程会看到 cancelled
// 并把 Vault 直接丢弃（析构时清 DEK / 条目）。
void cancelPendingTpm() {
    if (!g_attempt) return;
    g_attempt->cancelled.store(true);
    g_attempt.reset();
}

// 默认入口：有 TPM slot 且本机 TPM 可用时自动尝试。放到工作线程里跑，
// 对话框在这 0.4~0.8 秒内仍能响应「取消（改用主密码）」。
void startTpm(HWND hwnd) {
    if (g_state.busy || g_attempt) return;
    if (!g_state.hasTpmSlot || !g_state.tpmAvailable) return;

    auto attempt = std::make_shared<Attempt>();
    g_attempt = attempt;
    const std::uint64_t seq = ++g_attemptSeq;
    setBusy(hwnd, true, L"正在用 TPM 解锁…（点「取消」改用主密码）");

    const std::wstring path = Vault::defaultPath();
    std::thread([attempt, path, seq, hwnd]() {
        Vault opened;
        std::string error;
        const bool ok = Vault::openWithTpm(path, opened, &error);
        attempt->ok = ok;
        attempt->error = error;
        attempt->vault = std::move(opened);
        attempt->ready.store(true, std::memory_order_release);
        // 消息只带编号，不带堆上的对象：对话框已经关掉时 PostMessage 会失败，
        // 那样这份 Attempt 随工作线程结束就释放了，不会留下一份没人接管的保险库。
        PostMessageW(hwnd, kTpmDone, static_cast<WPARAM>(seq), 0);
    }).detach();
}

// TPM 试过但用户不想等（或失败了）之后回到主密码输入。
void switchToPassword(HWND hwnd) {
    cancelPendingTpm();
    setBusy(hwnd, false, L"");
    setNote(hwnd, L"请输入主密码解锁", false);
    if (g_state.password) {
        SetFocus(g_state.password);
        SendMessageW(g_state.password, EM_SETSEL, 0, -1);
    }
}

// 关窗之前先把控件里的明文清掉（EDIT 内部缓冲由系统管理，清不彻底，
// 但至少不再能被 WM_GETTEXT / UI Automation 取到）
void closeDialog(HWND hwnd) {
    cancelPendingTpm();
    if (g_state.password) SetWindowTextW(g_state.password, L"");
    if (g_state.confirm) SetWindowTextW(g_state.confirm, L"");
    DestroyWindow(hwnd);
}

void submit(HWND hwnd) {
    if (g_state.busy) return;
    const bool creating = g_state.mode == Mode::Create;

    std::wstring password = dlg::textOf(g_state.password);
    if (password.empty()) {
        setNote(hwnd, L"主密码不能为空", true);
        SetFocus(g_state.password);
        return;
    }

    if (creating) {
        std::wstring confirm = dlg::textOf(g_state.confirm);
        // 第一次回车：主密码填了、确认框还空着，就把焦点挪过去（不算提交）
        if (confirm.empty()) {
            wipeWideString(password);
            SetFocus(g_state.confirm);
            return;
        }
        if (confirm != password) {
            wipeWideString(confirm);
            wipeWideString(password);
            SetWindowTextW(g_state.confirm, L"");
            setNote(hwnd, L"两次输入的主密码不一致", true);
            SetFocus(g_state.confirm);
            return;
        }
        wipeWideString(confirm);
        // 界面上的下限；Vault::create 本身只拒绝空口令
        if (password.size() < 8) {
            wipeWideString(password);
            setNote(hwnd, L"主密码至少 8 个字符（建议 12 个以上）", true);
            SetFocus(g_state.password);
            SendMessageW(g_state.password, EM_SETSEL, 0, -1);
            return;
        }
    }

    setBusy(hwnd, true, creating ? L"正在创建保险库…" : L"正在用主密码解锁…");
    const std::wstring path = Vault::defaultPath();
    std::string error;
    Vault opened;
    const bool success =
        creating ? Vault::create(path, password, opened, kVaultDefaultIterations, &error)
                 : Vault::open(path, password, opened, &error);
    wipeWideString(password);  // 已交给 Vault，本地这份明文不再需要

    if (!success) {
        setBusy(hwnd, false, L"");
        setNote(hwnd, toWide(error.empty() ? "无法打开保险库" : error), true);
        SetFocus(g_state.password);
        SendMessageW(g_state.password, EM_SETSEL, 0, -1);
        return;
    }

    // 勾了「同时启用 TPM」：失败不影响保险库本身，记下来关窗后提示
    if (creating && g_state.tpmChecked) {
        setBusy(hwnd, true, L"正在让 TPM 生成密钥（首次约 3 秒）…");
        std::string tpmError;
        if (!opened.enableTpm(&tpmError)) {
            g_state.tpmEnableFailed = true;
            g_state.tpmEnableError = tpmError;
        }
    }

    *g_host.vault = std::move(opened);
    g_state.ok = true;
    closeDialog(hwnd);
}

// 工作线程的 TPM 结果：成功就地解锁并关窗，失败留在同一个对话框里改输主密码。
void tpmFinished(WPARAM wp) {
    const std::shared_ptr<Attempt> attempt = g_attempt;
    // 对不上号：这份结果属于已经被取消、或者被后来的尝试顶掉的旧尝试
    if (!attempt || static_cast<std::uint64_t>(wp) != g_attemptSeq) return;
    // 用户已经点了「改用主密码」：这次结果直接丢掉（Vault 析构会清密钥）
    if (attempt->cancelled.load(std::memory_order_acquire)) {
        g_attempt.reset();
        return;
    }
    // 与工作线程的 ready.store(release) 配对：之后读 ok/error/vault 才安全
    (void)attempt->ready.load(std::memory_order_acquire);

    if (attempt->ok) {
        *g_host.vault = std::move(attempt->vault);
        g_state.ok = true;
        g_state.viaTpm = true;
        g_state.busy = false;
        if (g_state.dlg) closeDialog(g_state.dlg);
    } else if (g_state.dlg) {
        // TPM 不可用/密钥失效：留在同一个对话框里，直接输入主密码
        setBusy(g_state.dlg, false, L"");
        std::wstring note = toWide(attempt->error.empty() ? "TPM 解锁失败" : attempt->error);
        note += L"；请输入主密码";
        setNote(g_state.dlg, note, true);
        if (g_state.password) {
            SetFocus(g_state.password);
            SendMessageW(g_state.password, EM_SETSEL, 0, -1);
        }
    }
    if (g_attempt == attempt) g_attempt.reset();
}

}  // namespace

// 对话框自己的状态（对外见 ui_vault.h：口令校验的回归测试要直接构造它、读框里那行提示）
State g_state;

// WM_CREATE 里的控件位置按这两份摆，建窗口和回归测试量的是同一尺寸
int dialogWidth() { return dp(460); }
int dialogHeight(Mode mode) { return mode == Mode::Create ? dp(302) : dp(252); }

LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    LRESULT colorResult = 0;
    if (dlg::handleDialogColor(msg, reinterpret_cast<HDC>(wp), reinterpret_cast<HWND>(lp),
                               colorResult))
        return colorResult;

    const bool creating = g_state.mode == Mode::Create;
    switch (msg) {
        case WM_CREATE: {
            if (creating) {
                g_state.password =
                    dlg::addEdit(hwnd, 201, L"", dp(96), dp(76), dp(340), dp(30), ES_PASSWORD);
                g_state.confirm =
                    dlg::addEdit(hwnd, 202, L"", dp(96), dp(120), dp(340), dp(30), ES_PASSWORD);
                if (g_state.tpmAvailable) {
                    g_state.tpm = dlg::addCheckbox(
                        hwnd, ID_TPM, L"同时启用 TPM 解锁（本机 TPM 保护，免输主密码）", dp(24),
                        dp(158), dp(412), dp(26));
                }
                dlg::addButton(hwnd, IDCANCEL, L"取消", dp(276), dp(252), dp(76), dp(32));
                dlg::addButton(hwnd, IDOK, L"创建", dp(360), dp(252), dp(76), dp(32), true);
            } else {
                g_state.password =
                    dlg::addEdit(hwnd, 201, L"", dp(96), dp(84), dp(340), dp(30), ES_PASSWORD);
                dlg::addButton(hwnd, IDCANCEL, L"取消", dp(276), dp(192), dp(76), dp(32));
                dlg::addButton(hwnd, IDOK, L"解锁", dp(360), dp(192), dp(76), dp(32), true);
                if (g_state.hasTpmSlot && g_state.tpmAvailable) {
                    g_state.tpmButton = dlg::addButton(hwnd, ID_TPM_UNLOCK, L"用 TPM 解锁", dp(24),
                                                        dp(192), dp(132), dp(32));
                    // 默认先试 TPM；对话框画出来之后立刻开始，不阻塞创建流程
                    PostMessageW(hwnd, kTpmStart, 0, 0);
                }
            }
            SetFocus(g_state.password);
            return 0;
        }
        case WM_PAINT: {
            const std::wstring subtitle =
                creating ? L"这条主密码是唯一入口，忘记后无法找回"
                         : L"口令只用于本次解锁；随时可以在主菜单里锁定";
            dlg::paintDialog(hwnd, L"密码保险库", subtitle, [&](HDC dc) {
                const int labelTop = creating ? dp(76) : dp(84);
                ui::drawText(dc, L"主密码", RECT{dp(24), labelTop, dp(92), labelTop + dp(30)},
                             ui::textDim, uiFont(), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                dlg::paintEditFrame(dc, hwnd, g_state.password);
                if (creating) {
                    ui::drawText(dc, L"再次输入", RECT{dp(24), dp(120), dp(92), dp(150)},
                                 ui::textDim, uiFont(), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                    dlg::paintEditFrame(dc, hwnd, g_state.confirm);
                    if (!g_state.tpmAvailable) {
                        ui::drawText(dc, L"本机没有可用的 TPM，只能用主密码解锁",
                                     RECT{dp(24), dp(158), dp(436), dp(184)}, ui::textFaint,
                                     tinyFont(),
                                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                    }
                }
                if (!g_state.note.empty()) {
                    const int noteTop = creating ? dp(190) : dp(124);
                    ui::drawText(dc, g_state.note, RECT{dp(24), noteTop, dp(436), noteTop + dp(58)},
                                 g_state.noteIsError ? ui::danger : ui::textDim, tinyFont(),
                                 DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
                }
            });
            return 0;
        }
        case kTpmStart:
            startTpm(hwnd);
            return 0;
        case kTpmDone:
            tpmFinished(wp);
            return 0;
        case WM_DRAWITEM: {
            const DRAWITEMSTRUCT& dis = *reinterpret_cast<DRAWITEMSTRUCT*>(lp);
            if (g_state.tpm && dis.hwndItem == g_state.tpm) {
                dlg::paintCheckbox(dis.hDC, dis.rcItem,
                                   L"同时启用 TPM 解锁（本机 TPM 保护，免输主密码）",
                                   g_state.tpmChecked, (dis.itemState & ODS_SELECTED) != 0);
                return TRUE;
            }
            dlg::handleDrawItem(hwnd, dis);
            return TRUE;
        }
        case WM_MOUSEMOVE:
            dlg::trackCloseHover(hwnd, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;
        case WM_LBUTTONDOWN:
            // 点在圆角外框的留白里也要能聚焦输入框
            dlg::focusEditAt(hwnd, POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
            return 0;
        case WM_COMMAND: {
            const int id = LOWORD(wp);
            if (id == ID_TPM) {
                g_state.tpmChecked = !g_state.tpmChecked;
                InvalidateRect(g_state.tpm, nullptr, FALSE);
                return 0;
            }
            if (id == ID_TPM_UNLOCK) {
                startTpm(hwnd);
                return 0;
            }
            if (id == IDOK) {
                submit(hwnd);
                return 0;
            }
            if (id == IDCANCEL) {
                // TPM 正在后台尝试时，「取消」不是关闭窗口，而是改用主密码
                if (g_attempt) {
                    switchToPassword(hwnd);
                } else {
                    closeDialog(hwnd);
                }
                return 0;
            }
            return 0;
        }
        case WM_NCHITTEST: return dlg::hitTestDialog(hwnd, lp);
        case WM_CLOSE:
            // 正在算 PBKDF2 / 等 TPM 时不让关：这时口令已经交出去，关掉也没意义
            if (!g_state.busy) closeDialog(hwnd);
            return 0;
        case WM_DESTROY:
            g_state.dlg = nullptr;
            g_state.password = nullptr;
            g_state.confirm = nullptr;
            g_state.tpm = nullptr;
            g_state.tpmButton = nullptr;
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

namespace {

// 清理保险库里没有归属的条目：锁定期间删掉的会话、或取消了「记住密码」的会话，
// 其条目只能等解锁后才有机会删（锁定时拿不到条目表）。返回删除条数。
int pruneOrphans() {
    int removed = 0;
    const std::string prefix = "rshell/";
    const std::string keySuffix = "/key-passphrase";
    for (const std::string& entry : g_host.vault->names()) {
        if (entry.rfind(prefix, 0) != 0) continue;
        std::string name = entry.substr(prefix.size());
        const bool keyEntry =
            name.size() > keySuffix.size() &&
            name.compare(name.size() - keySuffix.size(), keySuffix.size(), keySuffix) == 0;
        if (keyEntry) name.resize(name.size() - keySuffix.size());
        const Session* owner = g_host.store->find(name);
        if (owner && (keyEntry ? owner->saveKeyPassphrase : owner->savePassword)) continue;
        g_host.vault->remove(entry);
        ++removed;
    }
    if (removed == 0) return 0;
    std::string error;
    if (!g_host.vault->save(&error)) {
        guiLog("清理密码保险库里的孤儿条目失败：" + error);
        return 0;
    }
    guiLog("已清理 " + std::to_string(removed) + " 条密码保险库孤儿条目");
    return removed;
}

}  // namespace

// 宿主在主窗口建好之后交一次：Host 里指到的都是活到进程结束的东西，不用每次调用都重交
void configure(const Host& host) { g_host = host; }

Result prompt(Mode mode) {
    if (!g_host.vault) return Result{};  // 没交宿主就别动：解锁结果没地方写

    static bool registered = false;
    if (!registered) {
        dlg::registerWindowClass(windowProc, L"RshellVaultDialog", CS_DROPSHADOW);
        registered = true;
    }

    const std::wstring path = Vault::defaultPath();
    cancelPendingTpm();  // 上一次尝试如果还没结束，结果作废
    g_state = State();
    g_state.mode = mode;
    // 两个探测都只读文件头 / 查一次 provider，几十微秒，不会拖慢弹窗
    g_state.tpmAvailable = Vault::tpmAvailable();
    g_state.hasTpmSlot = mode == Mode::Unlock && Vault::tpmSlotPresent(path);
    if (g_state.hasTpmSlot && !g_state.tpmAvailable) {
        // 换了机器 / TPM 被清掉：直接说明为什么没走默认的 TPM 路径
        g_state.note = L"本机 TPM 不可用，请输入主密码";
    }

    const std::wstring title = mode == Mode::Create ? L"新建密码保险库" : L"解锁密码保险库";
    // 局部变量别叫 dlg：那会和 rshell::dlg 撞名（初始化式里的 dlg:: 就找不到命名空间了）
    HWND dialog = dlg::createDialogWindow(L"RshellVaultDialog", title, dialogWidth(),
                                          dialogHeight(mode));
    if (!dialog) return Result{};
    g_state.dlg = dialog;
    dlg::runModalLoop(dialog);

    Result result;
    result.ok = g_state.ok;
    result.created = g_state.ok && mode == Mode::Create;
    result.viaTpm = g_state.viaTpm;

    // 保险库已经建好，只是 TPM 那一步失败：单独提示，别让用户以为整个创建失败
    if (result.ok && g_state.tpmEnableFailed) {
        msg::messageWarn(L"TPM 解锁没有启用",
                         L"保险库已经创建，可以正常用主密码解锁；但这次没能启用 TPM 解锁：\n\n" +
                             toWide(g_state.tpmEnableError) +
                             L"\n\nTPM 只是免输主密码的快捷方式，主密码始终可用。");
    }
    g_state = State();
    return result;
}

bool unlock() {
    if (!g_host.vault) return false;
    if (g_host.vault->unlocked()) return true;
    if (!secrets::filePresent()) return false;
    const Result result = prompt(Mode::Unlock);
    if (!result.ok) return false;
    setCredentialVault(g_host.vault);
    pruneOrphans();
    guiLog(result.viaTpm ? "密码保险库已用 TPM 解锁" : "密码保险库已解锁");
    if (g_host.redrawn) g_host.redrawn();
    return true;
}

std::wstring menuLabel() {
    if (!g_host.vault) return L"密码保险库";
    if (g_host.vault->unlocked()) return L"锁定密码保险库";
    return secrets::filePresent() ? L"解锁密码保险库…" : L"新建密码保险库…";
}

void command() {
    if (!g_host.vault || !g_host.status) return;
    if (g_host.vault->unlocked()) {
        // 先断开后端再抹 DEK，避免这中间有代码又走一遍保险库
        setCredentialVault(nullptr);
        g_host.vault->lock();
        guiLog("密码保险库已锁定");
        g_host.status(L"密码保险库已锁定，解锁后才能使用已保存的密码");
        if (g_host.redrawn) g_host.redrawn();  // 状态栏的解锁标记要撤掉
        return;
    }

    const Mode mode = secrets::filePresent() ? Mode::Unlock : Mode::Create;
    const Result result = prompt(mode);
    if (!result.ok) return;

    // 从这里开始，保存/读取口令都由保险库承担
    setCredentialVault(g_host.vault);
    const int pruned = pruneOrphans();

    const std::wstring count = std::to_wstring(g_host.vault->names().size());
    const std::wstring cleanup =
        pruned > 0 ? L"，已清理 " + std::to_wstring(pruned) + L" 条孤儿条目" : L"";
    if (result.created) {
        guiLog("已创建密码保险库");
        g_host.status(L"已创建密码保险库（" + count + L" 条）" +
                      (g_host.vault->hasTpmSlot() ? L"，可用 TPM 解锁" : L""));
    } else {
        guiLog(result.viaTpm ? "密码保险库已用 TPM 解锁" : "密码保险库已解锁");
        g_host.status(L"密码保险库已解锁（" + count + L" 条）" +
                      (result.viaTpm ? L" · TPM" : L"") + cleanup);
    }
    if (g_host.redrawn) g_host.redrawn();
}

}  // namespace rshell::vaultui

#endif  // _WIN32

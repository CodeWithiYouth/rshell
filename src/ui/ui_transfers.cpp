#include "ui_transfers.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "ui_fileicons.h"  // 行首那枚类型图标：借文件列表那套的 16px 版本
#include "ui_gdi.h"        // fillRoundRect / drawText / ellipsize
#include "ui_metrics.h"    // dp()
#include "ui_text.h"       // formatPercent
#include "ui_theme.h"
#include "util.h"          // toWide / toUtf8 / formatBytes

namespace rshell::transfersui {
namespace {

Host g_host;

// 列表最多显示几项，其余折成一行说明；标题行和任务行的高度在这里定一次，
// 高度计算、命中测试和绘制三处共用，不会再各写一份 30 / 34 然后慢慢对不上。
constexpr int kVisibleRows = 5;
constexpr int kHeaderHeight = 30;
constexpr int kRowHeight = 34;

int statusHeight() { return g_host.statusHeight ? g_host.statusHeight() : 0; }

void relayout() { if (g_host.relayout) g_host.relayout(); }
void repaint() { if (g_host.repaint) g_host.repaint(); }

int visibleRows(const Panel& panel) {
    return std::min<int>(static_cast<int>(panel.tasks.size()), kVisibleRows);
}

// 面板贴在状态栏上沿：bottom = 客户区底边 - 状态栏高度
Layout layoutFrom(const Panel& panel, const RECT& client) {
    Layout layout;
    if (!panel.open) return layout;
    const int height = panelHeight(panel);
    if (height <= 0) return layout;

    const int bottom = client.bottom - statusHeight();
    layout.visible = true;
    layout.band = RECT{dp(10), bottom - height, client.right - dp(10), bottom};

    const int headerH = dp(kHeaderHeight);
    const int btnH = dp(20);
    const int closeSize = dp(18);
    layout.closeButton = RECT{layout.band.right - dp(10) - closeSize,
                              layout.band.top + (headerH - closeSize) / 2,
                              layout.band.right - dp(10),
                              layout.band.top + (headerH - closeSize) / 2 + closeSize};
    if (hasFinished(panel)) {
        const int clearW = dp(78);
        layout.clearButton = RECT{layout.closeButton.left - dp(8) - clearW,
                                  layout.band.top + (headerH - btnH) / 2,
                                  layout.closeButton.left - dp(8),
                                  layout.band.top + (headerH - btnH) / 2 + btnH};
    }

    const int rowH = dp(kRowHeight);
    for (int i = 0; i < visibleRows(panel); ++i) {
        Row row;
        const int top = layout.band.top + headerH + i * rowH;
        row.row = RECT{layout.band.left + dp(6), top, layout.band.right - dp(6), top + rowH};
        const int index = panel.scroll + i;
        row.taskIndex = index;
        const Task& task = panel.tasks[static_cast<std::size_t>(index)];
        if (active(task) || task.state == State::Failed ||
            (task.state == State::Cancelled && !task.localPath.empty())) {
            row.cancelEnabled = true;
            row.detailsEnabled = !active(task);
            row.cancel = RECT{row.row.right - dp(8) - dp(52), top + (rowH - dp(20)) / 2,
                              row.row.right - dp(8), top + (rowH - dp(20)) / 2 + dp(20)};
        }
        layout.rows.push_back(row);
    }
    return layout;
}

}  // namespace

void configure(const Host& host) { g_host = host; }

// ---------------------------------------------------------------- 任务表

bool active(const Task& task) { return task.state == State::Active; }

std::size_t activeCount(const Panel& panel) {
    std::size_t count = 0;
    for (const auto& task : panel.tasks) {
        if (active(task)) ++count;
    }
    return count;
}

std::size_t failedCount(const Panel& panel) {
    return static_cast<std::size_t>(
        std::count_if(panel.tasks.begin(), panel.tasks.end(),
                      [](const Task& task) { return task.state == State::Failed; }));
}

bool hasFinished(const Panel& panel) { return activeCount(panel) < panel.tasks.size(); }

bool retryable(const Task& task) {
    return !task.localPath.empty() && !task.sessionKey.empty() && !task.drag &&
           (task.state == State::Failed || task.state == State::Cancelled);
}

Task* find(Panel& panel, const std::string& remote, bool upload, bool activeOnly,
           const std::shared_ptr<std::atomic<bool>>& cancel) {
    for (auto it = panel.tasks.rbegin(); it != panel.tasks.rend(); ++it) {
        if (it->remote != remote || it->upload != upload) continue;
        if (cancel && it->cancel != cancel) continue;
        if (activeOnly && !active(*it)) continue;
        return &*it;
    }
    return nullptr;
}

Task* findById(Panel& panel, int id, bool activeOnly) {
    for (auto& task : panel.tasks) {
        if (task.id != id) continue;
        if (activeOnly && !active(task)) continue;
        return &task;
    }
    return nullptr;
}

int maxScroll(const Panel& panel) {
    return std::max(0, static_cast<int>(panel.tasks.size()) - kVisibleRows);
}

int panelHeight(const Panel& panel) {
    if (!panel.open) return 0;
    if (panel.tasks.empty()) return dp(76);
    const int moreH = panel.tasks.size() > static_cast<std::size_t>(kVisibleRows) ? dp(20) : 0;
    return dp(kHeaderHeight) + visibleRows(panel) * dp(kRowHeight) + moreH + dp(8);
}

int add(Panel& panel, const std::string& remote, const std::wstring& name, std::uint64_t total,
        bool drag, std::shared_ptr<std::atomic<bool>> cancel, bool upload,
        const std::string& localPath, bool directory) {
    Task task;
    task.id = ++panel.seq;
    task.remote = remote;
    task.name = name;
    task.total = total;
    task.drag = drag;
    task.upload = upload;
    task.localPath = localPath;
    task.directory = directory;
    task.waiting = !localPath.empty();
    task.cancel = std::move(cancel);
    if (g_host.sessionKey) task.sessionKey = g_host.sessionKey();
    panel.tasks.push_back(std::move(task));
    // 有新任务就把列表展开，让用户马上看到进度和取消按钮
    panel.open = true;
    relayout();
    return panel.tasks.back().id;
}

bool cancelTask(Panel& panel, int id) {
    Task* task = findById(panel, id, true);
    if (!task) return false;
    if (task->cancel) task->cancel->store(true);
    if (g_host.status) {
        const std::wstring action = task->upload ? L"正在取消上传 " : L"正在取消下载 ";
        g_host.status(action + task->name + L" …", false);
    }
    repaint();  // 行高没变，只要把按钮的按下态画掉
    return true;
}

void clearFinished(Panel& panel) {
    panel.tasks.erase(std::remove_if(panel.tasks.begin(), panel.tasks.end(),
                                     [](const Task& task) { return !active(task); }),
                      panel.tasks.end());
    if (panel.tasks.empty()) panel.open = false;
    panel.scroll = std::clamp(panel.scroll, 0, maxScroll(panel));
    relayout();
}

std::vector<Task*> markActive(Panel& panel, State failed, const std::string& error,
                              bool respectCancel) {
    std::vector<Task*> touched;
    for (auto& task : panel.tasks) {
        if (!active(task)) continue;
        task.state = respectCancel && task.cancel && task.cancel->load() ? State::Cancelled : failed;
        task.error = error;
        touched.push_back(&task);
    }
    return touched;
}

// ---------------------------------------------------------------- 几何 / 命中

Layout panelLayout(const Panel& panel, HWND hwnd) {
    RECT client{};
    if (!hwnd) return Layout{};
    GetClientRect(hwnd, &client);
    return layoutFrom(panel, client);
}

Hit hit(const Panel& panel, HWND hwnd, const POINT& pt) {
    Hit result;
    const Layout layout = panelLayout(panel, hwnd);
    if (!layout.visible) return result;
    if (PtInRect(&layout.band, pt)) result.inPanel = true;
    if (PtInRect(&layout.closeButton, pt)) {
        result.close = true;
        return result;
    }
    if (layout.clearButton.right > layout.clearButton.left && PtInRect(&layout.clearButton, pt)) {
        result.clear = true;
        return result;
    }
    for (const Row& row : layout.rows) {
        if (!row.cancelEnabled || !PtInRect(&row.cancel, pt)) continue;
        if (row.detailsEnabled) result.detailsIndex = row.taskIndex;
        else result.cancelIndex = row.taskIndex;
        break;
    }
    return result;
}

bool scrollPanel(Panel& panel, HWND hwnd, const POINT& screen, int delta) {
    if (!hwnd || !panel.open) return false;
    RECT client{};
    GetClientRect(hwnd, &client);
    POINT pt = screen;
    ScreenToClient(hwnd, &pt);
    const Layout layout = layoutFrom(panel, client);
    if (!PtInRect(&layout.band, pt)) return false;
    const int notches = delta / WHEEL_DELTA;
    if (notches) panel.scroll = std::clamp(panel.scroll - notches * 2, 0, maxScroll(panel));
    InvalidateRect(hwnd, nullptr, FALSE);
    return true;
}

// ---------------------------------------------------------------- 文案 / 绘制

std::wstring detailText(const Task& task) {
    std::wstring text = (task.upload ? L"上传：" : L"下载：") + task.name +
                        L"\n远端：" + toWide(task.remote);
    if (!task.sessionKey.empty())
        text += L"\n会话：" + toWide(task.sessionKey.substr(0, task.sessionKey.find('\n')));
    if (!task.localPath.empty()) text += L"\n本地：" + toWide(task.localPath);
    if (!task.error.empty()) text += L"\n\n" + toWide(task.error);
    return text;
}

std::wstring chipText(const Panel& panel) {
    std::size_t activeTasks = 0;
    std::uint64_t done = 0;
    std::uint64_t total = 0;
    bool anyUp = false;
    bool anyDown = false;
    for (const auto& task : panel.tasks) {
        if (!active(task)) continue;
        ++activeTasks;
        done += task.done;
        total += task.total;
        if (task.upload) {
            anyUp = true;
        } else {
            anyDown = true;
        }
    }
    std::wstring text;
    const std::size_t failed = failedCount(panel);
    if (activeTasks > 0) {
        // 方向一眼可见：只有上传/只有下载用单箭头，两者混合用 ⇅
        text = (anyUp && anyDown) ? L"⇅ " : (anyUp ? L"↑ " : L"↓ ");
        text += std::to_wstring(activeTasks) + L" 项";
        if (failed > 0) {
            text += L" · ! " + std::to_wstring(failed);
        } else if (total > 0) {
            text += L" · " + formatPercent(static_cast<double>(done) * 100.0 /
                                           static_cast<double>(total));
        } else {
            text += L" · 传输中";
        }
    } else if (failed > 0) {
        text = L"⇅ " + std::to_wstring(failed) + L" 项失败";
    } else if (panel.tasks.empty()) {
        text = L"⇅ 传输 · 空闲";
    } else if (std::any_of(panel.tasks.begin(), panel.tasks.end(),
                           [](const Task& task) { return task.state == State::Cancelled; })) {
        text = L"⇅ 无进行中任务";
    } else {
        text = L"⇅ 已完成";
    }
    text += panel.open ? L"  ▲" : L"  ▼";
    return text;
}

void drawChip(HDC dc, const Panel& panel, const RECT& rc, bool hover, const Fonts& fonts) {
    ui::fillRoundRect(dc, rc, dp(5), hover ? ui::bgHover : ui::bgCard);
    const std::size_t failed = failedCount(panel);
    const std::size_t activeTasks = activeCount(panel);
    ui::drawText(dc, chipText(panel), rc,
             failed ? ui::danger : (activeTasks ? ui::accent : ui::textDim),
             fonts.ui, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

void drawPanel(HDC dc, const Panel& panel, HWND hwnd, const Fonts& fonts) {
    RECT client{};
    if (!hwnd) return;
    GetClientRect(hwnd, &client);
    const Layout layout = layoutFrom(panel, client);
    if (!layout.visible) return;
    ui::fillRoundRect(dc, layout.band, dp(8), ui::bgCard, ui::border);

    const int headerH = dp(kHeaderHeight);
    RECT titleRc{layout.band.left + dp(12), layout.band.top, layout.band.left + dp(84),
                 layout.band.top + headerH};
    ui::drawText(dc, L"传输", titleRc, ui::text, fonts.uiBold,
                 DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    const std::size_t activeTasks = activeCount(panel);
    std::wstring summary = std::to_wstring(panel.tasks.size()) + L" 项";
    if (activeTasks > 0) summary += L" · " + std::to_wstring(activeTasks) + L" 进行中";
    const int buttonsLeft = layout.clearButton.right > layout.clearButton.left
                                ? static_cast<int>(layout.clearButton.left)
                                : static_cast<int>(layout.closeButton.left);
    RECT summaryRc{titleRc.right, layout.band.top, buttonsLeft - dp(10), layout.band.top + headerH};
    if (summaryRc.right > summaryRc.left) {
        ui::drawText(dc, summary, summaryRc, ui::textFaint, fonts.tiny,
                 DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    if (layout.clearButton.right > layout.clearButton.left) {
        ui::drawText(dc, L"清除已结束", layout.clearButton, ui::textDim, fonts.tiny,
                 DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    ui::drawText(dc, L"✕", layout.closeButton, ui::textDim, fonts.ui,
             DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    if (panel.tasks.empty()) {
        ui::drawText(dc, L"暂无传输任务", RECT{layout.band.left + dp(12), layout.band.top + headerH,
                 layout.band.right - dp(12), layout.band.bottom - dp(6)},
                 ui::textDim, fonts.ui, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    for (const Row& row : layout.rows) {
        const Task& task = panel.tasks[static_cast<std::size_t>(row.taskIndex)];
        const int rowH = row.row.bottom - row.row.top;
        const bool hover = row.taskIndex == panel.hoverCancel;
        if (row.cancelEnabled && hover) ui::fillRoundRect(dc, row.row, dp(6), ui::bgHover);

        // 类型图标：借用文件列表那套的 16px 版本
        const int icon = dp(16);
        RemoteEntry meta;
        meta.name = toUtf8(task.name);
        meta.mode = 0100644u;  // 只用来判扩展名，固定按普通文件处理
        icons::paintFileIcon(dc,
                      RECT{row.row.left + dp(8), row.row.top + (rowH - icon) / 2,
                           row.row.left + dp(8) + icon, row.row.top + (rowH - icon) / 2 + icon},
                      icons::fileKindOf(meta));

        const int right = row.cancelEnabled ? static_cast<int>(row.cancel.left) - dp(10)
                                            : static_cast<int>(row.row.right) - dp(8);
        const int statusLeft = right - dp(150);
        int barRight = statusLeft - dp(12);
        int barLeft = std::max(static_cast<int>(row.row.left) + dp(160), barRight - dp(220));
        if (barLeft > barRight) barLeft = barRight;
        RECT nameRc{row.row.left + dp(30), row.row.top,
                    std::max(barLeft - dp(10), static_cast<int>(row.row.left) + dp(50)),
                    row.row.bottom};
        // 名称前带方向箭头：上传和下载混在一个列表里也能一眼分清
        std::wstring label = (task.upload ? L"↑ " : L"↓ ") + task.name;
        if (task.directory && !task.currentFile.empty()) label += L" · " + toWide(task.currentFile);
        ui::drawText(dc, ui::ellipsize(dc, label, fonts.ui, nameRc.right - nameRc.left), nameRc,
                 ui::text, fonts.ui, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        double ratio = 0.0;
        if (task.total > 0) {
            ratio = static_cast<double>(task.done) / static_cast<double>(task.total);
            ratio = std::clamp(ratio, 0.0, 1.0);
        }
        const int barH = dp(6);
        const int barTop = row.row.top + (rowH - barH) / 2;
        if (barRight - barLeft > dp(24)) {
            ui::fillRoundRect(dc, RECT{barLeft, barTop, barRight, barTop + barH}, barH / 2,
                          ui::bgHover);
            if (ratio > 0.0) {
                const int fillRight =
                    barLeft + std::max(dp(2), static_cast<int>((barRight - barLeft) * ratio));
                std::uint32_t barColor = ui::accent;
                if (task.state == State::Done) barColor = ui::success;
                if (task.state == State::Failed || task.state == State::Cancelled) {
                    barColor = ui::danger;
                }
                ui::fillRoundRect(dc, RECT{barLeft, barTop, fillRight, barTop + barH}, barH / 2,
                              barColor);
            }
        }

        // 右侧一行状态：百分比 + 已传/总量，或结束状态
        std::wstring status;
        std::uint32_t statusColor = ui::textDim;
        switch (task.state) {
            case State::Active:
                if (task.waiting) {
                    status = L"排队中…";
                } else if (task.directory) {
                    status = L"已完成 " + std::to_wstring(task.filesDone) + L" 项";
                    if (task.filesSkipped) {
                        status += L" · 跳过 " + std::to_wstring(task.filesSkipped);
                    }
                } else if (task.total > 0) {
                    status = formatPercent(ratio * 100.0) + L" · " +
                             toWide(formatBytes(task.done)) + L" / " +
                             toWide(formatBytes(task.total));
                } else {
                    status = task.upload ? L"上传中…" : L"下载中…";
                }
                break;
            case State::Done:
                status = task.directory ? L"完成 " + std::to_wstring(task.filesDone) + L" 项"
                                        : L"已完成";
                if (task.directory && task.filesSkipped) {
                    status += L" · 跳过 " + std::to_wstring(task.filesSkipped);
                }
                statusColor = ui::success;
                break;
            case State::Cancelled:
                status = L"已取消";
                statusColor = ui::textFaint;
                break;
            case State::Failed:
                status = L"失败";
                statusColor = ui::danger;
                break;
        }
        ui::drawText(dc, status, RECT{statusLeft, row.row.top, right, row.row.bottom}, statusColor,
                     fonts.tiny, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        if (row.cancelEnabled) {
            ui::fillRoundRect(dc, row.cancel, dp(5), hover ? ui::bgActive : ui::bgPanel,
                              hover ? ui::border : ui::borderSoft);
            ui::drawText(dc, row.detailsEnabled ? L"详情" : L"取消", row.cancel,
                         hover ? ui::text : ui::textDim, fonts.tiny,
                         DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
    }

    // 项数超过显示上限时说明一句，免得用户以为任务丢了
    const std::size_t hidden = panel.tasks.size() - layout.rows.size();
    if (hidden > 0) {
        RECT moreRc{layout.band.left + dp(30),
                    layout.band.top + headerH + visibleRows(panel) * dp(kRowHeight),
                    layout.band.right - dp(12), layout.band.bottom - dp(4)};
        ui::drawText(dc, L"显示 " + std::to_wstring(panel.scroll + 1) + L"–" +
                     std::to_wstring(panel.scroll + static_cast<int>(layout.rows.size())) +
                     L" / " + std::to_wstring(panel.tasks.size()) + L" 项 · 滚轮查看更多",
                 moreRc, ui::textFaint, fonts.tiny,
                 DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
}

}  // namespace rshell::transfersui
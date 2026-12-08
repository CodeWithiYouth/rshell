// ui_transfers.h - 传输面板：状态栏右侧那颗传输入口胶囊，点开后的逐项列表
//
// 一次上传 / 下载（右键「下载到本地」、拖到资源管理器、上传队列、续传、目录传输）都在这里
// 登记成一个 Task。任务表只保存「远端路径 -> 进度 / 结果」，真正的字节搬运在文件线程里
//（src/core/remote_fs.cpp）；这一层负责把这些任务画成胶囊和列表、算出每一行的几何、
// 认得出点了哪一颗按钮、以及列表怎么展开收起和滚动。
//
// 这一层不认 App：状态栏高度、当前会话标识、重排窗口和状态栏文案都由宿主交进来。
// 「传完之后要做什么」是策略，留在 gui_main.cpp —— 完成 / 失败时要不要启动编辑器、
// 要不要刷新目录、重传前要不要再问一次覆盖确认、断线时怎么收尾，都在宿主那边。
#pragma once

#ifdef _WIN32

#include <windows.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace rshell::transfersui {

enum class State { Active, Done, Failed, Cancelled };

// 一个正在跑 / 跑完的传输任务。
struct Task {
    int id = 0;
    std::string remote;         // 远端路径：进度事件靠它对应到任务
    std::wstring name;          // 文件名
    std::uint64_t done = 0;     // 已传字节
    std::uint64_t total = 0;    // 总字节（目录传输时为 0，看 filesDone）
    State state = State::Active;
    bool drag = false;          // 拖到资源管理器：落到哪个目录由系统决定
    bool upload = false;        // true = 上传（本地 -> 远端），false = 下载
    std::string localPath;
    std::string sessionKey;     // 发起任务的会话（名\n主机\n端口\n用户）：重传前要对一遍
    bool directory = false;
    bool waiting = false;       // 还在排队，一个字节都没开始
    std::string currentFile;    // 目录传输里当前这一项
    std::string error;
    std::uint64_t filesDone = 0;
    std::uint64_t filesSkipped = 0;
    std::shared_ptr<std::atomic<bool>> cancel;  // 取消开关，传输线程轮询
};

// 整个面板的状态。存在 SessionState 里，跟标签页一起切换 —— 每个标签有自己的传输列表。
struct Panel {
    std::vector<Task> tasks;
    int scroll = 0;          // 列表顶端是第几项
    int seq = 0;             // 任务号发号器
    bool open = false;       // 列表是否展开
    int hoverCancel = -1;    // 悬停中的「取消 / 详情」按钮所在的列表下标
    bool hoverChip = false;  // 悬停中的胶囊
};

// 画这个面板要用的三份字体。DPI 变了会重建，所以逐次交，不在这一层缓存。
struct Fonts {
    HFONT ui = nullptr;
    HFONT uiBold = nullptr;
    HFONT tiny = nullptr;
};

struct Host {
    int (*statusHeight)() = nullptr;  // 状态栏高度：面板贴在它的上沿
    std::string (*sessionKey)() = nullptr;  // 新任务盖上「当前会话」的标识
    void (*relayout)() = nullptr;  // 面板高度变了，内容区要让位
    void (*repaint)() = nullptr;   // 高度没变，只是内容要重画
    void (*status)(const std::wstring& text, bool error) = nullptr;
};

// 交一次宿主（主窗口建好之后）
void configure(const Host& host);

// ---------------------------------------------------------------- 任务表

bool active(const Task& task);
std::size_t activeCount(const Panel& panel);
std::size_t failedCount(const Panel& panel);
bool hasFinished(const Panel& panel);

// 这一项还能不能重传 / 续传：要有本地路径、记得是哪个会话发起的、不是拖放
// 来的（拖放落点由资源管理器决定），并且已经停在失败或已取消上。
bool retryable(const Task& task);

// 从后往前找：同名文件重复传输时，进度事件应该落在最新那一项上；上传和下载可能同时指向
// 同一个远端路径，方向也必须对得上。activeOnly=false 时已结束的任务也算。
Task* find(Panel& panel, const std::string& remote, bool upload, bool activeOnly = true,
           const std::shared_ptr<std::atomic<bool>>& cancel = {});
Task* findById(Panel& panel, int id, bool activeOnly = false);

// 登记一个任务并返回它的 id。有新任务就把列表展开，让用户马上看到进度和取消按钮。
int add(Panel& panel, const std::string& remote, const std::wstring& name, std::uint64_t total,
        bool drag, std::shared_ptr<std::atomic<bool>> cancel, bool upload,
        const std::string& localPath, bool directory);

// 点某一行的「取消」：置取消位并提示。返回有没有找到还在跑的那一项。
bool cancelTask(Panel& panel, int id);
// 「清除已结束」：把非进行中的任务全删掉，删空了就收起面板
void clearFinished(Panel& panel);

// 连接断了：还在跑的传输不可能再动，全部收成终态，免得列表里挂着永远不会动的项。
// respectCancel = 取消开关已经扳过的记成 Cancelled，其余记成 failed。
// 返回被收掉的项（指针在 tasks 里稳定），宿主按 upload 决定要不要收尾本地编辑。
std::vector<Task*> markActive(Panel& panel, State failed, const std::string& error,
                              bool respectCancel);
int maxScroll(const Panel& panel);  // 列表最多能滚到第几项

// ---------------------------------------------------------------- 几何 / 命中

int panelHeight(const Panel& panel);  // 展开时面板占多高（0 = 内容区不用让位）

struct Row {
    RECT row{};
    RECT cancel{};  // 行尾那颗按钮：进行中是「取消」，已结束是「详情」
    bool cancelEnabled = false;
    bool detailsEnabled = false;
    int taskIndex = -1;  // 对应 tasks 里的下标
};

struct Layout {
    bool visible = false;
    RECT band{};         // 整块面板
    RECT clearButton{};  // 「清除已结束」；右边不比左边大 = 不画
    RECT closeButton{};  // ✕ 收起
    std::vector<Row> rows{};
};

Layout panelLayout(const Panel& panel, HWND hwnd);

struct Hit {
    bool chip = false;  // 状态栏胶囊：位置由宿主的 statusGeometry 算，这一层不认，由宿主自己判
    bool close = false;
    bool clear = false;
    bool inPanel = false;  // 点在面板里但不是按钮：点击别穿到下面
    int cancelIndex = -1;
    int detailsIndex = -1;
};

Hit hit(const Panel& panel, HWND hwnd, const POINT& pt);

// 滚轮：screen 是屏幕坐标。返回 true = 这次滚动被面板吃掉了
bool scrollPanel(Panel& panel, HWND hwnd, const POINT& screen, int delta);

// ---------------------------------------------------------------- 文案 / 绘制

std::wstring chipText(const Panel& panel);

// 「传输详情」卡片的正文：方向 + 文件名 + 远端路径，再按手头有的信息追加
// 会话（只取标识里的会话名）、本地路径和错误。
std::wstring detailText(const Task& task);
void drawChip(HDC dc, const Panel& panel, const RECT& rc, bool hover, const Fonts& fonts);
void drawPanel(HDC dc, const Panel& panel, HWND hwnd, const Fonts& fonts);

}  // namespace rshell::transfersui

#endif  // _WIN32
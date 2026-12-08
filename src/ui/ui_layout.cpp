#include "ui_layout.h"

#include <algorithm>

#include "ui_metrics.h"        // dp()：所有尺寸都按 DPI 缩放
#include "ui_session_tabs.h"   // tabsui::stripRect：标签条整块

namespace rshell::layoutui {
namespace {

// 编辑框在命中矩形里垂直居中：高度按文字高度封顶，上下各留 4px 呼吸位
RECT centeredEdit(const RECT& box, int textH, int minW) {
    const int editH = std::min<int>(box.bottom - box.top - dp(4), textH);
    const int top = box.top + (box.bottom - box.top - editH) / 2;
    const int left = box.left + dp(7);
    const int width = std::max<int>(minW, static_cast<int>(box.right - box.left) - dp(14));
    return RECT{left, top, left + width, top + editH};
}

}  // namespace

Plan planLayout(const State& s) {
    Plan plan;
    const RECT& rc = s.client;
    const int pad = dp(14);
    const int titleH = dp(48);
    const int statusH = dp(34);
    const int btnH = dp(36);
    plan.titleH = titleH;
    plan.statusH = statusH;

    // 文件面板宽度：拖过分隔条就按记住的值，否则按窗口四分之一（230~340）
    const int sidebarMax = std::max<int>(dp(240), std::min<int>(rc.right / 2, dp(560)));
    const int sidebarW =
        s.fsCollapsed
            ? dp(34)  // 折叠成一条窄栏，只留展开按钮
            : (s.sidebarWanted > 0
                   ? std::clamp(s.sidebarWanted, dp(200), sidebarMax)
                   : std::clamp<int>(rc.right / 4, dp(230), dp(340)));
    plan.sidebarW = sidebarW;

    plan.tabsRect = tabsui::stripRect(rc.right, titleH);
    const int contentTop = titleH + dp(36) + pad;
    const int contentBottom = rc.bottom - statusH - s.transfersPanelH - pad;
    if (contentBottom - contentTop < dp(110)) {
        plan.tooSmall = true;
        return plan;
    }
    plan.contentTop = contentTop;
    plan.contentBottom = contentBottom;

    // AI 面板：全局只有一份，停靠在内容区右侧，或全屏占据内容区。
    // 全屏只在「面板确实开着」时生效——aiFull 万一残留（面板已关），
    // 也不能让终端和文件面板被永久隐藏。
    const bool aiFullScreen = s.aiOpen && s.aiFull && s.aiTabAlive;
    // 宽度：拖过分隔条就按记住的值；否则给终端留够位置（至少 ~60 列）
    const int aiWanted = s.aiDockWanted > 0
                             ? s.aiDockWanted
                             : std::clamp<int>(rc.right / 3, dp(360), dp(560));
    const int aiMax = std::max<int>(dp(280), rc.right - pad * 2 - sidebarW - dp(480));
    const int aiWidth = (s.aiOpen && !aiFullScreen)
                            ? std::clamp<int>(aiWanted, dp(280), std::max<int>(dp(280), aiMax))
                            : 0;
    plan.aiWidth = aiWidth;
    plan.aiFullScreen = aiFullScreen;
    if (s.aiOpen) {
        plan.aiRect = aiFullScreen
                          ? RECT{pad, contentTop, rc.right - pad, rc.bottom}
                          : RECT{rc.right - pad - aiWidth, contentTop, rc.right - pad,
                                 contentBottom};
    }

    // 侧栏：分组标题 + 文件列表 + 底部一个动作按钮（打开会话 / 断开）
    const int headerH = dp(76);
    const int listTop = contentTop + headerH;
    const int buttonY = contentBottom - btnH;
    const int listH = std::max(dp(48), buttonY - dp(8) - listTop);
    plan.listRect = RECT{pad, listTop, pad + sidebarW, listTop + listH};

    // 路径条：标题行左侧（右边留给「上级目录」小按钮），点一下能输入路径
    plan.fsPathRect = s.fsCollapsed
                          ? RECT{}
                          : RECT{pad, contentTop + dp(36), pad + sidebarW - dp(36),
                                 contentTop + dp(66)};
    if (s.hasPathEdit)
        plan.pathEditRect = centeredEdit(plan.fsPathRect, s.uiTextH + dp(2), 0);

    // 按钮：折叠 = 展开按钮 + 居中的文件夹图标；
    // 展开 = 主行动按钮 + 上级目录 + 刷新 + 折叠（标题行右侧，紧挨标签条）
    if (s.fsCollapsed) {
        const int iconSize = dp(26);
        const int iconLeft = pad + (sidebarW - iconSize) / 2;
        plan.buttons.push_back(ButtonSpec{s.idFsToggle,
                                          RECT{pad, contentTop, pad + sidebarW,
                                               contentTop + dp(30)},
                                          false, true});
        plan.buttons.push_back(ButtonSpec{s.idFsAction,
                                          RECT{iconLeft, contentTop + dp(66),
                                               iconLeft + iconSize, contentTop + dp(66) + iconSize},
                                          true, false});
    } else {
        // 主按钮：未连接时打开会话列表，连上后是断开（id 不变，文字按连接状态在绘制时决定）
        plan.buttons.push_back(ButtonSpec{s.idFsAction,
                                          RECT{pad, buttonY, pad + sidebarW, buttonY + btnH},
                                          true, false});
        // 分组标题右侧的「上级目录」小按钮
        const int upSize = dp(30);
        plan.buttons.push_back(ButtonSpec{s.idFsUp,
                                          RECT{pad + sidebarW - upSize, contentTop + dp(36),
                                               pad + sidebarW, contentTop + dp(66)},
                                          false, true});
        // 标题行：折叠按钮 + 刷新按钮（紧挨着 SFTP 标签左边）
        const int refreshSize = dp(22);
        const int refreshRight = pad + sidebarW - dp(54);
        plan.buttons.push_back(ButtonSpec{s.idFsRefresh,
                                          RECT{refreshRight - refreshSize, contentTop + dp(2),
                                               refreshRight, contentTop + dp(2) + refreshSize},
                                          false, true});
        plan.buttons.push_back(ButtonSpec{s.idFsToggle,
                                          RECT{refreshRight - refreshSize * 2 - dp(4),
                                               contentTop + dp(2), refreshRight - refreshSize - dp(4),
                                               contentTop + dp(2) + refreshSize},
                                          false, true});
    }

    // 终端：停靠模式下右侧让给 AI 面板
    const int termX = pad * 2 + sidebarW;
    const int termRight = (s.aiOpen && !aiFullScreen) ? plan.aiRect.left - dp(10) : rc.right - pad;
    // 两条分隔条的命中区：文件面板右侧的空隙、终端与 AI 面板之间的空隙
    plan.fsSplitter = s.fsCollapsed
                          ? RECT{}
                          : RECT{pad + sidebarW, contentTop, termX, contentBottom};
    plan.aiSplitter = (s.aiOpen && !aiFullScreen)
                          ? RECT{termRight - dp(2), contentTop, plan.aiRect.left + dp(2),
                                 contentBottom}
                          : RECT{};
    const int termW = std::max(dp(120), termRight - termX);

    plan.searchBox = RECT{termX + dp(4), contentTop, termRight - dp(170), contentTop + dp(28)};
    plan.searchPrev = RECT{termRight - dp(88), contentTop, termRight - dp(60), contentTop + dp(28)};
    plan.searchNext = RECT{termRight - dp(58), contentTop, termRight - dp(30), contentTop + dp(28)};
    plan.searchClose = RECT{termRight - dp(28), contentTop, termRight, contentTop + dp(28)};
    if (s.hasSearchEdit)
        plan.searchEditRect = centeredEdit(plan.searchBox, s.uiTextH, dp(20));

    // 重连按钮：选中了会话、没在跑、没在连、搜索框没开时才给
    const bool showReconnect =
        s.hasTerm && !s.searchOpen && !s.shellRunning && !s.connecting && s.hasSession;
    if (showReconnect)
        plan.buttons.push_back(ButtonSpec{s.idReconnect,
                                          RECT{termRight - dp(108), contentTop, termRight,
                                               contentTop + dp(28)},
                                          false, true});

    // 终端上方的旧标题栏已删（标签栏已有会话名）；
    // 只有搜索框或重连按钮需要时才留出这条辅助条
    const bool needTermHeader = s.searchOpen || (!s.shellRunning && !s.connecting && s.hasSession);
    plan.termHeaderH = needTermHeader ? dp(38) : 0;
    const int termTop = contentTop + plan.termHeaderH;
    plan.termRect = RECT{termX, termTop, termX + termW,
                         termTop + std::max(dp(80), contentBottom - termTop)};
    return plan;
}

}  // namespace rshell::layoutui
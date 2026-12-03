// ui_message.h - 自绘消息框
//
// 系统 MessageBox 是浅色的，和暗色界面割裂；这里用纯自绘窗口实现同样的语义：
// 图标 + 正文 + 可选等宽详情 + 1~2 个按钮，Enter/Esc/方向键都能用。
//
// 卡片、关闭按钮、按钮绘制、模态循环都来自 ui_dialog.h 那一层。这一层只管「一条消息怎么摆」：
// 正文折行算高度、详情框按需出现、按钮从右边排。弹什么内容、点中了干什么仍归调用方
// （主机密钥确认、删除会话、断点续传、放弃未保存的修改……）。
#pragma once

#ifdef _WIN32

#include <windows.h>

#include <string>
#include <vector>

namespace rshell::msg {

struct MessageSpec {
    int kind = 0;  // 0=信息 1=警告 2=错误 3=询问
    std::wstring title;
    std::wstring text;
    std::wstring detail;  // 等宽小字，用于指纹、错误详情
    std::vector<std::wstring> buttons{L"确定"};
    int defaultIndex = 0;
};

struct MessageState {
    HWND dlg = nullptr;
    MessageSpec spec;
    int result = -1;
    int hover = -1;
    int focus = 0;
    int textHeight = 0;    // 正文实际占用的高度
    int detailHeight = 0;  // 详情框实际高度（0 = 没有详情）
};

// 同一时刻只可能有一个消息框。公开这份状态是因为按钮布局回归测试要直接读它。
extern MessageState g_message;

// 按钮矩形（右对齐排列）：绘制、点击命中测试和布局回归测试共用这一份算法
std::vector<RECT> msgButtonRects(const RECT& rc, int count);

// 计算合适的窗口尺寸后弹出自绘消息框，返回按钮下标（关闭/ESC 返回 -1）
int showMessage(const MessageSpec& spec);

// 常用形态：一个按钮的信息/警告/错误，以及两个按钮的询问
void messageInfo(const std::wstring& title, const std::wstring& text);
void messageWarn(const std::wstring& title, const std::wstring& text);
void messageError(const std::wstring& title, const std::wstring& text,
                  const std::wstring& detail = std::wstring());
bool messageConfirm(const std::wstring& title, const std::wstring& text,
                    const std::wstring& okLabel = L"确定",
                    const std::wstring& cancelLabel = L"取消");

}  // namespace rshell::msg

#endif  // _WIN32

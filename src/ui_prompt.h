// ui_prompt.h - 问一个值的对话框：单行输入 / 口令
//
// 卡片、按钮、勾选框、模态循环都是 ui_dialog.h 那一层的东西，这里只管「问一个值」：
// 单行输入问一个名字（新建文件/目录、重命名），口令框问一个密码或私钥口令（可带勾选框）。
//
// 口令框不认保险库也不认后端：副标题和勾选框文字都由调用方写好了交进来——
// 存到哪儿、不勾选会怎样、上次保存的口令是不是已失效，这些都是界面的事。
// 明文只活到调用方把它取走为止，对话框自己那份副本用完立刻清零。
#pragma once

#include <string>

namespace rshell::prompt {

struct SecretPrompt {
    std::wstring title;
    std::wstring label;           // 字段名：「密码」/「私钥口令」
    std::wstring subtitle;        // 副标题：勾选后存到哪里、不勾选会怎样
    std::wstring rememberLabel;   // 非空 = 显示「记住」勾选框，文字就是它
    bool rememberChecked = false;
};

// 问一个口令。返回 true 时 value 里是输入的内容；remember 非空时带回勾选状态。
bool promptSecret(const SecretPrompt& spec, std::wstring& value, bool* remember);

// 问一个单行文本。返回 false 时 value 保持原样。
bool promptTextDialog(const std::wstring& title, const std::wstring& label, std::wstring& value);

}  // namespace rshell::prompt

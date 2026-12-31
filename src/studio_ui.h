// studio_ui.h —— Studio 主界面公开入口
#pragma once

#include <windows.h>
#include <string>

namespace studio {

// 启动主界面窗口（普通 Win32 置顶无关的桌面窗口，不参与悬浮层/提权链路）。
// start_page: "library" / "editor" / "settings"（空串按 library）
// start_chart: 可选的谱面 id 或标题，用于调试直达某个谱面的编辑页。
// no_elevate_overlay: 开始跟弹时以普通权限启动跟弹层（不弹 UAC，验证对齐画面用）。
// start_import: 可选的 .xbgd / .mid / .midi / .json 路径，启动即走一遍「导入谱面」（测试用）。
// 返回进程退出码。
int run_ui(HINSTANCE inst, const std::wstring& start_page = L"",
           const std::wstring& start_chart = L"",
           bool no_elevate_overlay = false,
           const std::wstring& start_import = L"");

} // namespace studio

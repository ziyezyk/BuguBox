// target_finder.h —— 目标窗口发现 / 抓屏 / 键帽几何实测（Win32，共享模块）
//
// 从 app_main.cpp 抽取的可复用部分，供“设置 → 目标窗口与对齐”页与跟弹层共用：
//   1) 窗口枚举（供设置页列表、供“点一下目标窗口”拾取）
//   2) 目标匹配（按 settings.ini [target.*] 的 exe 精确 → title 包含 → cls 精确）
//   3) 抓客户区一帧像素 + 找那一排 7 个奶白圆 → 几何（cx0/cy/spacing/key_r）
//
// 所有函数只依赖 Win32 + score.h，不依赖 GDI+ 与界面层。检测算法是纯函数
// （像素 → 几何），设置页抓屏实测与跟弹层自动对齐走同一份代码，避免两边漂移。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "score.h"
#include "studio_model.h"   // studio::TargetEntry

namespace tf {

// 配置未命中且自动识别失败时的统一失败原因（设置页实测与跟弹层自动对齐共用同一文案）。
inline constexpr const char* kNoGameWindowWhy =
    "没找到游戏窗口（配置未命中且无 UnityWndClass 窗口）";

// 一个可见顶层窗口的快照（供设置页列表 / 拾取 / 匹配）。
struct WindowInfo {
    void*       hwnd = nullptr;   // HWND（不 include windows.h，用 void* 承载）
    std::wstring title;
    std::wstring cls;             // 窗口类名，如 UnityWndClass
    std::wstring exe;             // 进程 exe 文件名，如 target.exe
    int   x = 0, y = 0, w = 0, h = 0;   // 客户区屏幕矩形
    int64_t area = 0;             // 客户区面积（用于排序 / 面积门槛；int64 防大客户区溢出）
    bool  foreground = false;
};

// 枚举可见顶层窗口：排除最小化 / 不可见 / 面积过小 / 传入的 exclude 窗口（自家）。
// 按面积降序。取 exe 需要 OpenProcess，失败时 exe 留空（仍可按 title/cls 匹配）。
std::vector<WindowInfo> enum_windows(void* exclude_hwnd = nullptr);

// 把“当前前台窗口”转成一条 studio::TargetEntry（供“点一下目标窗口”拾取）。
// 最小化 / 不可见 / 面积过小时返回 false。exclude_hwnd 是自家窗口，会被排除。
bool foreground_to_entry(studio::TargetEntry* out, std::wstring* why = nullptr,
                         void* exclude_hwnd = nullptr);

// 目标几何：客户区屏幕矩形 + 实测键帽参数。
struct TargetGeom {
    void* hwnd = nullptr;
    int   x = 0, y = 0, w = 0, h = 0;
    float cx0 = 0.0f, cy = 0.0f, spacing = 0.0f, key_r = 0.0f;
    bool  ok = false;
};

// 按目标列表挑一个窗口（不改几何，只填 hwnd/x/y/w/h）：
//   对每个 target：exe 精确（忽略大小写）→ title 包含 → cls 精确；
//   多目标都命中时取面积最大、前台加权最高者。
// targets 为空返回 false（调用方再决定是否用自动识别兜底）。
bool find_target(const std::vector<studio::TargetEntry>& targets, TargetGeom* out,
                 void* exclude_hwnd = nullptr, std::wstring* why = nullptr);

// 自动识别兜底：枚举 UnityWndClass 可见窗口，取面积最大者（= 原 app_main 行为）。
bool find_auto(TargetGeom* out, void* exclude_hwnd = nullptr);

// 抓客户区像素（BGRA，大小 w*h；客户区与显示器工作区相交之外的部分填 0）。
// 不用 CAPTUREBLT，避免把分层窗口抓进来。
bool grab_client(const TargetGeom& gg, std::vector<uint32_t>* out);

// 从像素里找那一排 7 个奶白圆，填 cx0/cy/spacing/key_r 并置 ok=true。
// 检测失败时 why 带中文原因（定位到“结算/菜单/被遮挡”等）。
bool detect_keys(const std::vector<uint32_t>& px, TargetGeom& gg, std::string* why = nullptr);

// 组合：找窗口（先配置后自动）→ 把游戏提到前台 → 抓一帧 → 认键帽。
// “排除自己”由调用方在进入本函数前设置（主界面最小化自己；跟弹层用
// SetWindowDisplayAffinity），这里只负责提示把目标提到前台。
bool measure(TargetGeom* gg, std::string* why,
             const std::vector<studio::TargetEntry>& targets,
             bool* by_config = nullptr, void* exclude_hwnd = nullptr);

} // namespace tf

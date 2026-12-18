// settings_store.h —— settings.ini 读写（程序目录）
//
// 只存"会生效"的设置：演奏偏好（[play] / [timing] / [editor]）、键位（[keys]）
// 与识别失败时的手动对齐档案（[align]）。
// 自动弹奏开关落盘（[play] auto_play），但与 [autoplay] 留痕分开：开关为 true
// 且留痕无效时仍由 consent_valid 挡住注入。主题、界面缩放等占位开关不落盘。
// 读：文件不存在 / 单行坏掉都只跳过该行，保留默认值，不整文件失败。
// 写：先写 settings.ini.tmp，再 MoveFileExW 原子替换。
#pragma once

#include <string>

#include "studio_model.h"

namespace studio {

std::wstring default_settings_path();   // <exe 目录>\settings.ini

// 读到已有键才覆盖传入值（s / kb / ma 兼作"默认值 + 输出"）；返回 false 表示打不开文件。
// [align] 只有 manual=true 且四项数值 / 客户区尺寸全部合法才覆盖 ma。
bool load_settings_ini(const std::wstring& path, SettingsState& s, KeyBindings& kb,
                       ManualAlign& ma);

// 返回 false 表示写失败（原文件保持不变，尽量不留下 .tmp）。
bool save_settings_ini(const std::wstring& path, const SettingsState& s, const KeyBindings& kb,
                       const ManualAlign& ma);

} // namespace studio

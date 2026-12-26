// common_util.h —— 跨文件共用的小工具（路径、前缀、命令行选项）
#pragma once
#include <windows.h>

#include <cwchar>
#include <string>

namespace xg {

// 前缀判断（宽字符）。
inline bool starts_with(const std::wstring& s, const wchar_t* prefix) {
    const size_t n = std::wcslen(prefix);
    return s.size() >= n && s.compare(0, n, prefix) == 0;
}

// 当前可执行文件所在目录；取不到时回退到当前目录 "."。
inline std::wstring module_dir() {
    wchar_t buf[MAX_PATH * 2] = {};
    const DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH * 2);
    if (n == 0) return L".";
    std::wstring p(buf, n);
    const size_t pos = p.find_last_of(L"\\/");
    return pos == std::wstring::npos ? std::wstring(L".") : p.substr(0, pos);
}

// `--name=value` 取前缀之后的值（前缀长度自动计算，避免手写魔法偏移）。
inline bool opt_value(const std::wstring& a, const wchar_t* prefix, std::wstring* out) {
    const size_t n = std::wcslen(prefix);
    if (a.size() < n || a.compare(0, n, prefix) != 0) return false;
    if (out) *out = a.substr(n);
    return true;
}

} // namespace xg

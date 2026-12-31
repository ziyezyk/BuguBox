// common_util.h —— 跨文件共用的小工具（路径、前缀、命令行选项、严格数值解析）
#pragma once
#include <windows.h>

#include <climits>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <cwctype>
#include <limits>
#include <string>

namespace xg {

// 前缀判断（宽字符）。
inline bool starts_with(const std::wstring& s, const wchar_t* prefix) {
    const size_t n = std::wcslen(prefix);
    return s.size() >= n && s.compare(0, n, prefix) == 0;
}

// 当前可执行文件完整路径；取不到时返回空串。缓冲区不够时逐步扩大（处理长路径）。
inline std::wstring module_path() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, &buf[0], static_cast<DWORD>(buf.size()));
        if (n == 0) return std::wstring();
        if (n < buf.size()) {
            buf.resize(n);
            return buf;
        }
        if (buf.size() >= 32768) return std::wstring();   // 防御：异常循环
        buf.resize(buf.size() * 2);
    }
}

// 当前可执行文件所在目录；取不到时回退到当前目录 "."。
inline std::wstring module_dir() {
    const std::wstring p = module_path();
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

// 路径拆分（宽字符，兼容 `\` 与 `/`）：文件名（去目录）/ 主干（去目录与最后扩展名）/ 父目录。
// 主干保留以 '.' 开头的隐藏文件名整体（仅当点不在首位时截断）。
inline std::wstring path_file_name(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

inline std::wstring path_stem(const std::wstring& path) {
    std::wstring name = path_file_name(path);
    const size_t dot = name.find_last_of(L'.');
    if (dot != std::wstring::npos && dot > 0) name.resize(dot);
    return name;
}

inline std::wstring path_parent(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash);
}

// 严格十进制整数解析（编辑页输入框 / 设置文件共用）：整串须为十进制整数（可带首尾空白与
// +/- 号），非法或溢出返回 false，由调用方保留默认值；不接受尾随字符、十六进制与空串。
inline bool parse_i64_strict(const std::wstring& s, int64_t* out) {
    size_t a = 0, b = s.size();
    while (a < b && (std::iswspace(s[a]) || s[a] == L'\uFEFF')) ++a;
    while (b > a && std::iswspace(s[b - 1])) --b;
    if (a >= b) return false;
    bool neg = false;
    if (s[a] == L'+' || s[a] == L'-') {
        neg = (s[a] == L'-');
        ++a;
    }
    if (a >= b) return false;
    // 负方向多允许 1 位（INT64_MIN 的绝对值）
    uint64_t acc = 0;
    const uint64_t limit = neg ? (uint64_t)std::numeric_limits<int64_t>::max() + 1ull
                               : (uint64_t)std::numeric_limits<int64_t>::max();
    for (size_t i = a; i < b; ++i) {
        if (s[i] < L'0' || s[i] > L'9') return false;
        const unsigned d = (unsigned)(s[i] - L'0');
        if (acc > (limit - d) / 10ull) return false;
        acc = acc * 10ull + d;
    }
    if (out) {
        if (neg)
            *out = (acc == (uint64_t)std::numeric_limits<int64_t>::max() + 1ull)
                       ? std::numeric_limits<int64_t>::min()
                       : -(int64_t)acc;
        else
            *out = (int64_t)acc;
    }
    return true;
}

inline bool parse_int_strict(const std::wstring& s, int* out) {
    int64_t v = 0;
    if (!parse_i64_strict(s, &v) || v < INT32_MIN || v > INT32_MAX) return false;
    if (out) *out = (int)v;
    return true;
}

// 严格有限浮点解析（设置文件 / 命令行共用同一真源）：整串须为十进制浮点数
// （可带首尾空白 / 符号 / 小数 / 指数），不接受尾随字符、十六进制浮点（0x1p2）、
// inf / nan；非法返回 false，由调用方保留默认值。
inline bool parse_double_strict(const std::wstring& s, double* out) {
    size_t a = 0, b = s.size();
    while (a < b && (std::iswspace(s[a]) || s[a] == L'\uFEFF')) ++a;
    while (b > a && std::iswspace(s[b - 1])) --b;
    if (a >= b) return false;
    for (size_t i = a; i < b; ++i) {
        const wchar_t ch = s[i];
        if (!((ch >= L'0' && ch <= L'9') || ch == L'+' || ch == L'-' || ch == L'.' ||
              ch == L'e' || ch == L'E'))
            return false;
    }
    const std::wstring v = s.substr(a, b - a);
    wchar_t* end = nullptr;
    const double val = std::wcstod(v.c_str(), &end);
    if (!end || end == v.c_str() || *end != L'\0' || !std::isfinite(val)) return false;
    *out = val;
    return true;
}

// 当前主显示器刷新率（Hz）；读取失败返回 0。
// 主界面设置页提示与跟弹层合成器时钟同步共用，避免两处各写一份读取逻辑。
inline int display_refresh_hz() {
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1)
        return static_cast<int>(dm.dmDisplayFrequency);
    return 0;
}

} // namespace xg

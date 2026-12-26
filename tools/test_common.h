// test_common.h —— 自检程序共用的断言与汇总输出
// 用法：在 tools/test_*.cpp 顶部 #include "test_common.h" 并 using namespace testutil;
#pragma once
#include <cstdio>
#include <string>

namespace testutil {

inline int g_fail = 0;

// 仅测试名用：把宽字符测试名（中文 / ASCII）转成 UTF-8 便于 printf 输出。
inline std::string utf8_of(const std::wstring& s) {
    std::string out;
    for (wchar_t wc : s) {
        const unsigned cp = (unsigned)wc;
        if (cp < 0x80) {
            out.push_back((char)cp);
        } else if (cp < 0x800) {
            out.push_back((char)(0xC0 | (cp >> 6)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else {
            out.push_back((char)(0xE0 | (cp >> 12)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

inline void check(bool ok, const char* what, const std::string& detail = std::string()) {
    if (ok) {
        std::printf("  PASS  %s\n", what);
    } else {
        std::printf("  FAIL  %s  %s\n", what, detail.c_str());
        ++g_fail;
    }
}

inline void check(bool ok, const std::wstring& what, const std::string& detail = std::string()) {
    check(ok, utf8_of(what).c_str(), detail);
}

inline void check(bool ok, const std::string& what, const std::string& detail = std::string()) {
    check(ok, what.c_str(), detail);
}

// 打印统一汇总行并返回进程退出码（0=全部通过）。
inline int finish() {
    std::printf("\n%s (%d failures)\n", g_fail == 0 ? "ALL PASS" : "FAILED", g_fail);
    return g_fail == 0 ? 0 : 1;
}

} // namespace testutil

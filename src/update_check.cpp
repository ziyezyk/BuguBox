// update_check.cpp —— 启动时检查 GitHub Releases 是否有新版本
//
// 设计要点：
// - 纯逻辑（版本解析 / 版本比较 / 发布 JSON 提取）与 WinHTTP 传输分离，
//   自检只覆盖纯逻辑，不访问网络；
// - WinHTTP 通过 LoadLibraryW 动态加载，构建无需增加链接库；
// - 所有错误路径都返回 UpdateCheckResult，调用方按「未发现更新」静默处理。
#include "update_check.h"
#include "common_json.h"

#include <windows.h>
#include <winhttp.h>

#include <climits>
#include <cstddef>
#include <string>

namespace studio {
namespace {

constexpr wchar_t kApiHost[] = L"api.github.com";
constexpr wchar_t kApiPath[] = L"/repos/ziyezyk/BuguBox/releases/latest";
constexpr size_t kMaxResponseBytes = 256 * 1024;

// ---------------------------------------------------------------- UTF-8

bool widen_utf8(const std::string& s, std::wstring* out) {
    out->clear();
    if (s.empty()) return true;
    if (s.size() > static_cast<size_t>(INT_MAX)) return false;
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(),
                                      static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return false;
    out->assign(static_cast<size_t>(n), L'\0');
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(),
                               static_cast<int>(s.size()), &(*out)[0], n) == n;
}

// ---------------------------------------------------------------- 发布 JSON

struct JsonReader {
    const std::string& s;
    size_t p = 0;
    explicit JsonReader(const std::string& str) : s(str) {}
    void ws() { jsonx::skip_ws(s, p); }
};

// 语法原语（空白 / 字面量 / 任意值跳过）统一在 common_json.h 维护，与 JSON 谱面导入共用；
// 这里只做薄包装以保持调用点简洁。
bool match_literal(JsonReader& r, const char* lit, size_t n) {
    return jsonx::match_literal(r.s, r.p, lit, n);
}

bool skip_value(JsonReader& r, int depth) {
    return jsonx::skip_value(r.s, r.p, depth);
}

// ---------------------------------------------------------------- WinHTTP

typedef HINTERNET(WINAPI* FnWinHttpOpen)(LPCWSTR, DWORD, LPCWSTR, LPCWSTR, DWORD);
typedef HINTERNET(WINAPI* FnWinHttpConnect)(HINTERNET, LPCWSTR, INTERNET_PORT, DWORD);
typedef HINTERNET(WINAPI* FnWinHttpOpenRequest)(HINTERNET, LPCWSTR, LPCWSTR, LPCWSTR,
                                                LPCWSTR, LPCWSTR*, DWORD);
typedef BOOL(WINAPI* FnWinHttpSendRequest)(HINTERNET, LPCWSTR, DWORD, LPVOID, DWORD, DWORD,
                                           DWORD_PTR);
typedef BOOL(WINAPI* FnWinHttpReceiveResponse)(HINTERNET, LPVOID);
typedef BOOL(WINAPI* FnWinHttpQueryHeaders)(HINTERNET, DWORD, LPCWSTR, LPVOID, LPDWORD,
                                            LPDWORD);
typedef BOOL(WINAPI* FnWinHttpReadData)(HINTERNET, LPVOID, DWORD, LPDWORD);
typedef BOOL(WINAPI* FnWinHttpCloseHandle)(HINTERNET);
typedef BOOL(WINAPI* FnWinHttpSetTimeouts)(HINTERNET, int, int, int, int);

struct WinHttpApi {
    HMODULE mod = nullptr;
    FnWinHttpOpen open = nullptr;
    FnWinHttpConnect connect = nullptr;
    FnWinHttpOpenRequest open_request = nullptr;
    FnWinHttpSendRequest send = nullptr;
    FnWinHttpReceiveResponse receive = nullptr;
    FnWinHttpQueryHeaders query_headers = nullptr;
    FnWinHttpReadData read = nullptr;
    FnWinHttpCloseHandle close = nullptr;
    FnWinHttpSetTimeouts set_timeouts = nullptr;

    bool load() {
        mod = LoadLibraryW(L"winhttp.dll");
        if (!mod) return false;
        // 函数表：符号名 → 成员槽位，循环解析，避免逐个手写 GetProcAddress + 强转
        struct Sym {
            const char* name;
            void** slot;
        };
        const Sym syms[] = {
            {"WinHttpOpen", reinterpret_cast<void**>(&open)},
            {"WinHttpConnect", reinterpret_cast<void**>(&connect)},
            {"WinHttpOpenRequest", reinterpret_cast<void**>(&open_request)},
            {"WinHttpSendRequest", reinterpret_cast<void**>(&send)},
            {"WinHttpReceiveResponse", reinterpret_cast<void**>(&receive)},
            {"WinHttpQueryHeaders", reinterpret_cast<void**>(&query_headers)},
            {"WinHttpReadData", reinterpret_cast<void**>(&read)},
            {"WinHttpCloseHandle", reinterpret_cast<void**>(&close)},
            {"WinHttpSetTimeouts", reinterpret_cast<void**>(&set_timeouts)},
        };
        bool ok = true;
        for (const Sym& s : syms) {
            *s.slot = reinterpret_cast<void*>(GetProcAddress(mod, s.name));
            if (!*s.slot) ok = false;
        }
        return ok;
    }

    ~WinHttpApi() {
        if (mod) FreeLibrary(mod);
    }
};

struct WinHttpHandle {
    HINTERNET h = nullptr;
    FnWinHttpCloseHandle close = nullptr;
    WinHttpHandle() = default;
    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;
    ~WinHttpHandle() {
        if (h && close) close(h);
    }
};

} // namespace

bool parse_version_tag(const std::wstring& tag, int* major, int* minor, int* patch) {
    size_t i = 0;
    if (i < tag.size() && (tag[i] == L'v' || tag[i] == L'V')) ++i;
    int parts[3] = {0, 0, 0};
    for (int k = 0; k < 3; ++k) {
        const size_t start = i;
        int v = 0;
        while (i < tag.size() && tag[i] >= L'0' && tag[i] <= L'9') {
            const int d = static_cast<int>(tag[i] - L'0');
            if (v > (100000000 - d) / 10) return false;   // 防止超长数字溢出
            v = v * 10 + d;
            ++i;
        }
        if (i == start) return false;
        parts[k] = v;
        if (k < 2) {
            if (i >= tag.size() || tag[i] != L'.') return false;
            ++i;
        }
    }
    if (i != tag.size()) return false;
    if (major) *major = parts[0];
    if (minor) *minor = parts[1];
    if (patch) *patch = parts[2];
    return true;
}

bool is_newer_version(const std::wstring& current, const std::wstring& latest) {
    int ca = 0, cb = 0, cc = 0;
    int la = 0, lb = 0, lc = 0;
    if (!parse_version_tag(current, &ca, &cb, &cc)) return false;
    if (!parse_version_tag(latest, &la, &lb, &lc)) return false;
    if (la != ca) return la > ca;
    if (lb != cb) return lb > cb;
    return lc > cc;
}

UpdateCheckResult evaluate_latest_release_json(const std::string& json,
                                               const std::wstring& current_version) {
    UpdateCheckResult result;
    JsonReader rd(json);
    rd.ws();
    if (rd.p >= json.size() || json[rd.p] != '{') {
        result.error = L"发布信息不是 JSON 对象";
        return result;
    }
    ++rd.p;

    std::string tag;
    bool have_tag = false;
    bool draft = false;
    bool prerelease = false;

    rd.ws();
    if (rd.p < json.size() && json[rd.p] == '}') {
        ++rd.p;
    } else {
        for (;;) {
            rd.ws();
            std::string key;
            if (!jsonx::parse_string(json, rd.p, key)) {
                result.error = L"发布信息 JSON 键格式错误";
                return result;
            }
            rd.ws();
            if (rd.p >= json.size() || json[rd.p] != ':') {
                result.error = L"发布信息 JSON 缺少冒号";
                return result;
            }
            ++rd.p;
            rd.ws();
            if (key == "tag_name") {
                if (rd.p < json.size() && json[rd.p] == '"') {
                    if (!jsonx::parse_string(json, rd.p, tag)) {
                        result.error = L"tag_name 不是合法字符串";
                        return result;
                    }
                    have_tag = true;
                } else if (!skip_value(rd, 1)) {
                    result.error = L"tag_name 字段格式错误";
                    return result;
                }
            } else if (key == "draft" || key == "prerelease") {
                bool val = false;
                bool parsed = false;
                if (match_literal(rd, "true", 4)) {
                    val = true;
                    parsed = true;
                } else if (match_literal(rd, "false", 5)) {
                    parsed = true;
                }
                if (parsed) {
                    if (key == "draft") draft = val;
                    else prerelease = val;
                } else if (!skip_value(rd, 1)) {
                    result.error = L"draft / prerelease 字段格式错误";
                    return result;
                }
            } else if (!skip_value(rd, 1)) {
                result.error = L"发布信息 JSON 字段格式错误";
                return result;
            }
            rd.ws();
            if (rd.p >= json.size()) {
                result.error = L"发布信息 JSON 意外结束";
                return result;
            }
            if (json[rd.p] == ',') {
                ++rd.p;
                continue;
            }
            if (json[rd.p] == '}') {
                ++rd.p;
                break;
            }
            result.error = L"发布信息 JSON 结构错误";
            return result;
        }
    }
    rd.ws();
    if (rd.p != json.size()) {
        result.error = L"发布信息 JSON 末尾有多余内容";
        return result;
    }
    // /releases/latest 正常不含草稿与预发布；防御性忽略，不提示更新。
    if (draft || prerelease) {
        result.ok = true;
        result.has_update = false;
        return result;
    }
    if (!have_tag || tag.empty()) {
        result.error = L"发布信息缺少 tag_name";
        return result;
    }
    std::wstring wide_tag;
    if (!widen_utf8(tag, &wide_tag)) {
        result.error = L"版本标签不是合法 UTF-8";
        return result;
    }
    int a = 0, b = 0, c = 0;
    if (!parse_version_tag(wide_tag, &a, &b, &c)) {
        result.error = L"无法解析版本标签：" + wide_tag;
        return result;
    }
    result.ok = true;
    result.latest_tag = wide_tag;
    result.has_update = is_newer_version(current_version, wide_tag);
    return result;
}

UpdateCheckResult check_latest_release(const std::wstring& current_version) {
    UpdateCheckResult result;
    WinHttpApi api;
    if (!api.load()) {
        result.error = L"无法加载 winhttp.dll";
        return result;
    }

    WinHttpHandle session;
    WinHttpHandle conn;
    WinHttpHandle req;
    session.close = api.close;
    conn.close = api.close;
    req.close = api.close;

    const std::wstring ua = L"BuguBox/" + current_version;
    // Win8.1+ 用 AUTOMATIC_PROXY 跟随系统代理；失败则回退默认代理配置。
    session.h = api.open(ua.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    if (!session.h)
        session.h = api.open(ua.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
    if (!session.h) {
        result.error = L"WinHTTP 会话创建失败";
        return result;
    }
    // 解析 / 连接 / 发送 / 接收 各阶段限时，避免后台线程长时间挂起。
    api.set_timeouts(session.h, 3000, 4000, 4000, 6000);

    conn.h = api.connect(session.h, kApiHost, INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!conn.h) {
        result.error = L"无法连接 " + std::wstring(kApiHost);
        return result;
    }
    req.h = api.open_request(conn.h, L"GET", kApiPath, nullptr, WINHTTP_NO_REFERER,
                             WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!req.h) {
        result.error = L"创建更新请求失败";
        return result;
    }

    const wchar_t kHeaders[] =
        L"Accept: application/vnd.github+json\r\n"
        L"X-GitHub-Api-Version: 2022-11-28\r\n";
    if (!api.send(req.h, kHeaders, static_cast<DWORD>(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
        result.error = L"发送更新请求失败（错误码 " +
                       std::to_wstring(static_cast<unsigned long>(GetLastError())) + L"）";
        return result;
    }
    if (!api.receive(req.h, nullptr)) {
        result.error = L"读取更新响应失败（错误码 " +
                       std::to_wstring(static_cast<unsigned long>(GetLastError())) + L"）";
        return result;
    }

    DWORD status = 0;
    DWORD status_size = sizeof(status);
    if (!api.query_headers(req.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                           WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size,
                           WINHTTP_NO_HEADER_INDEX)) {
        result.error = L"无法读取 HTTP 状态码";
        return result;
    }
    if (status != 200) {
        result.error = L"GitHub 接口返回 HTTP " + std::to_wstring(status);
        return result;
    }

    std::string body;
    for (;;) {
        char buf[4096];
        DWORD got = 0;
        if (!api.read(req.h, buf, sizeof(buf), &got)) {
            result.error = L"读取更新响应体失败（错误码 " +
                           std::to_wstring(static_cast<unsigned long>(GetLastError())) + L"）";
            return result;
        }
        if (got == 0) break;
        if (body.size() + got > kMaxResponseBytes) {
            result.error = L"更新响应体过大";
            return result;
        }
        body.append(buf, got);
    }
    return evaluate_latest_release_json(body, current_version);
}

} // namespace studio

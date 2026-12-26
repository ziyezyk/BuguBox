// update_check.cpp —— 启动时检查 GitHub Releases 是否有新版本
//
// 设计要点：
// - 纯逻辑（版本解析 / 版本比较 / 发布 JSON 提取）与 WinHTTP 传输分离，
//   自检只覆盖纯逻辑，不访问网络；
// - WinHTTP 通过 LoadLibraryW 动态加载，构建无需增加链接库；
// - 所有错误路径都返回 UpdateCheckResult，调用方按「未发现更新」静默处理。
#include "update_check.h"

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
constexpr int kMaxJsonDepth = 64;

// ---------------------------------------------------------------- UTF-8

void append_utf8_cp(std::string& out, unsigned cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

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

int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// p 指向开头的 '"'；成功时 p 移到结尾 '"' 之后，out 为解码后的 UTF-8。
bool parse_json_string(const std::string& s, size_t& p, std::string& out) {
    out.clear();
    if (p >= s.size() || s[p] != '"') return false;
    ++p;
    while (p < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[p++]);
        if (c == '"') return true;
        if (c < 0x20) return false;   // JSON 字符串不允许裸控制字符
        if (c != '\\') {
            out.push_back(static_cast<char>(c));
            continue;
        }
        if (p >= s.size()) return false;
        const char esc = s[p++];
        switch (esc) {
        case '"':  out.push_back('"');  break;
        case '\\': out.push_back('\\'); break;
        case '/':  out.push_back('/');  break;
        case 'b':  out.push_back('\b'); break;
        case 'f':  out.push_back('\f'); break;
        case 'n':  out.push_back('\n'); break;
        case 'r':  out.push_back('\r'); break;
        case 't':  out.push_back('\t'); break;
        case 'u': {
            if (p + 4 > s.size()) return false;
            unsigned cp = 0;
            for (int i = 0; i < 4; ++i) {
                const int d = hex_digit(s[p + i]);
                if (d < 0) return false;
                cp = (cp << 4) | static_cast<unsigned>(d);
            }
            p += 4;
            if (cp >= 0xD800 && cp <= 0xDBFF) {
                if (p + 6 > s.size() || s[p] != '\\' || s[p + 1] != 'u') return false;
                unsigned lo = 0;
                for (int i = 0; i < 4; ++i) {
                    const int d = hex_digit(s[p + 2 + i]);
                    if (d < 0) return false;
                    lo = (lo << 4) | static_cast<unsigned>(d);
                }
                if (lo < 0xDC00 || lo > 0xDFFF) return false;
                p += 6;
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                return false;
            }
            append_utf8_cp(out, cp);
            break;
        }
        default:
            return false;
        }
    }
    return false;
}

struct JsonReader {
    const std::string& s;
    size_t p = 0;
    explicit JsonReader(const std::string& str) : s(str) {}
    void ws() {
        while (p < s.size() &&
               (s[p] == ' ' || s[p] == '\t' || s[p] == '\r' || s[p] == '\n'))
            ++p;
    }
};

// 匹配 JSON 字面量 true / false / null，并校验词边界（后接字母 / 数字 / _ 视为非法 token）
bool match_literal(JsonReader& r, const char* lit, size_t n) {
    const std::string& s = r.s;
    if (s.compare(r.p, n, lit) != 0) return false;
    const size_t end = r.p + n;
    if (end < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[end]);
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_')
            return false;
    }
    r.p = end;
    return true;
}

bool skip_number(JsonReader& r) {
    const std::string& s = r.s;
    size_t p = r.p;
    auto digit = [&](size_t i) { return i < s.size() && s[i] >= '0' && s[i] <= '9'; };
    if (p < s.size() && s[p] == '-') ++p;
    if (!digit(p)) return false;
    if (s[p] == '0') {
        ++p;
    } else {
        while (digit(p)) ++p;
    }
    if (p < s.size() && s[p] == '.') {
        ++p;
        if (!digit(p)) return false;
        while (digit(p)) ++p;
    }
    if (p < s.size() && (s[p] == 'e' || s[p] == 'E')) {
        ++p;
        if (p < s.size() && (s[p] == '+' || s[p] == '-')) ++p;
        if (!digit(p)) return false;
        while (digit(p)) ++p;
    }
    r.p = p;
    return true;
}

bool skip_value(JsonReader& r, int depth) {
    if (depth > kMaxJsonDepth) return false;
    r.ws();
    const std::string& s = r.s;
    if (r.p >= s.size()) return false;
    const char ch = s[r.p];
    if (ch == '"') {
        std::string tmp;
        return parse_json_string(s, r.p, tmp);
    }
    if (ch == '{') {
        ++r.p;
        r.ws();
        if (r.p < s.size() && s[r.p] == '}') {
            ++r.p;
            return true;
        }
        for (;;) {
            r.ws();
            std::string key;
            if (!parse_json_string(s, r.p, key)) return false;
            r.ws();
            if (r.p >= s.size() || s[r.p] != ':') return false;
            ++r.p;
            if (!skip_value(r, depth + 1)) return false;
            r.ws();
            if (r.p >= s.size()) return false;
            if (s[r.p] == ',') {
                ++r.p;
                continue;
            }
            if (s[r.p] == '}') {
                ++r.p;
                return true;
            }
            return false;
        }
    }
    if (ch == '[') {
        ++r.p;
        r.ws();
        if (r.p < s.size() && s[r.p] == ']') {
            ++r.p;
            return true;
        }
        for (;;) {
            if (!skip_value(r, depth + 1)) return false;
            r.ws();
            if (r.p >= s.size()) return false;
            if (s[r.p] == ',') {
                ++r.p;
                continue;
            }
            if (s[r.p] == ']') {
                ++r.p;
                return true;
            }
            return false;
        }
    }
    if (match_literal(r, "true", 4)) return true;
    if (match_literal(r, "false", 5)) return true;
    if (match_literal(r, "null", 4)) return true;
    if (ch == '-' || (ch >= '0' && ch <= '9')) return skip_number(r);
    return false;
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
        open = reinterpret_cast<FnWinHttpOpen>(
            reinterpret_cast<void*>(GetProcAddress(mod, "WinHttpOpen")));
        connect = reinterpret_cast<FnWinHttpConnect>(
            reinterpret_cast<void*>(GetProcAddress(mod, "WinHttpConnect")));
        open_request = reinterpret_cast<FnWinHttpOpenRequest>(
            reinterpret_cast<void*>(GetProcAddress(mod, "WinHttpOpenRequest")));
        send = reinterpret_cast<FnWinHttpSendRequest>(
            reinterpret_cast<void*>(GetProcAddress(mod, "WinHttpSendRequest")));
        receive = reinterpret_cast<FnWinHttpReceiveResponse>(
            reinterpret_cast<void*>(GetProcAddress(mod, "WinHttpReceiveResponse")));
        query_headers = reinterpret_cast<FnWinHttpQueryHeaders>(
            reinterpret_cast<void*>(GetProcAddress(mod, "WinHttpQueryHeaders")));
        read = reinterpret_cast<FnWinHttpReadData>(
            reinterpret_cast<void*>(GetProcAddress(mod, "WinHttpReadData")));
        close = reinterpret_cast<FnWinHttpCloseHandle>(
            reinterpret_cast<void*>(GetProcAddress(mod, "WinHttpCloseHandle")));
        set_timeouts = reinterpret_cast<FnWinHttpSetTimeouts>(
            reinterpret_cast<void*>(GetProcAddress(mod, "WinHttpSetTimeouts")));
        return open && connect && open_request && send && receive && query_headers && read &&
               close && set_timeouts;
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
            if (!parse_json_string(json, rd.p, key)) {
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
                    if (!parse_json_string(json, rd.p, tag)) {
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

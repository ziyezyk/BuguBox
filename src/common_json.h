// common_json.h —— 小型 JSON / UTF-8 解析工具（外部 JSON 谱面导入与更新检查共用）
//
// 只提供两份调用方所需的公共原语：UTF-8 码点编码、十六进制数字、JSON 字符串解码、
// JSON 数字扫描、空白跳过 / 字面量匹配 / 任意值跳过。各自的对象 / 数组遍历与错误定位
// 仍留在调用方（JSON 语法规则在此单一维护，避免导入与更新检查两份实现漂移）。
#pragma once

#include <cstddef>
#include <string>

namespace jsonx {

inline int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

inline void append_utf8(std::string& out, unsigned cp) {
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

// JSON 字符串解码失败原因（调用方据此生成各自的错误文案 / 定位）。
enum class StrError {
    None,
    MissingQuote,        // 开头不是 '"'
    Unterminated,        // 字符串未闭合
    ControlChar,         // 含未转义的 0x00–0x1F 控制字符
    IncompleteEscape,    // 反斜杠后内容不足
    BadEscape,           // 未知转义字符
    ShortUnicode,        // \u 后不足 4 位
    BadHex,              // \u 四位数不是合法十六进制
    SurrogateIncomplete, // 高代理项后缺少 \uXXXX
    SurrogateBad,        // 低代理项不在 DC00–DFFF / 孤立低代理项
};

// p 指向开头的 '"'；成功时 p 移到结尾 '"' 之后，out 为解码后的 UTF-8。
// 失败时 out 为已解码的前半段、p 停在出错处附近（供调用方按位置定位）。
inline StrError parse_string_ex(const std::string& s, size_t& p, std::string& out) {
    out.clear();
    if (p >= s.size() || s[p] != '"') return StrError::MissingQuote;
    ++p;
    while (p < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[p++]);
        if (c == '"') return StrError::None;
        if (c < 0x20) return StrError::ControlChar;   // JSON 字符串不允许裸控制字符
        if (c != '\\') {
            out.push_back(static_cast<char>(c));
            continue;
        }
        if (p >= s.size()) return StrError::IncompleteEscape;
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
            if (p + 4 > s.size()) return StrError::ShortUnicode;
            unsigned cp = 0;
            for (int i = 0; i < 4; ++i) {
                const int d = hex_digit(s[p + static_cast<size_t>(i)]);
                if (d < 0) return StrError::BadHex;
                cp = (cp << 4) | static_cast<unsigned>(d);
            }
            p += 4;
            if (cp >= 0xD800 && cp <= 0xDBFF) {
                if (p + 6 > s.size() || s[p] != '\\' || s[p + 1] != 'u')
                    return StrError::SurrogateIncomplete;
                unsigned lo = 0;
                for (int i = 0; i < 4; ++i) {
                    const int d = hex_digit(s[p + 2 + static_cast<size_t>(i)]);
                    if (d < 0) return StrError::BadHex;
                    lo = (lo << 4) | static_cast<unsigned>(d);
                }
                if (lo < 0xDC00 || lo > 0xDFFF) return StrError::SurrogateBad;
                p += 6;
                cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
            } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                return StrError::SurrogateBad;
            }
            append_utf8(out, cp);
            break;
        }
        default:
            return StrError::BadEscape;
        }
    }
    return StrError::Unterminated;
}

// 只关心能否解码（不区分失败原因）时的简写。
inline bool parse_string(const std::string& s, size_t& p, std::string& out) {
    return parse_string_ex(s, p, out) == StrError::None;
}

// 从 p 起按 JSON 数字语法扫描（-?int frac? exp?）；成功时 p 移到数字末尾。
// 失败时不修改 p。
inline bool skip_number(const std::string& s, size_t& p) {
    size_t q = p;
    auto digit = [&](size_t i) { return i < s.size() && s[i] >= '0' && s[i] <= '9'; };
    if (q < s.size() && s[q] == '-') ++q;
    if (!digit(q)) return false;
    if (s[q] == '0') {
        ++q;
    } else {
        while (digit(q)) ++q;
    }
    if (q < s.size() && s[q] == '.') {
        ++q;
        if (!digit(q)) return false;
        while (digit(q)) ++q;
    }
    if (q < s.size() && (s[q] == 'e' || s[q] == 'E')) {
        ++q;
        if (q < s.size() && (s[q] == '+' || s[q] == '-')) ++q;
        if (!digit(q)) return false;
        while (digit(q)) ++q;
    }
    p = q;
    return true;
}

// 跳过 JSON 空白（空格 / \t / \r / \n）。
inline void skip_ws(const std::string& s, size_t& p) {
    while (p < s.size() && (s[p] == ' ' || s[p] == '\t' || s[p] == '\r' || s[p] == '\n'))
        ++p;
}

// 匹配 JSON 字面量 true / false / null，并校验词边界（后接字母 / 数字 / _ 视为非法 token）。
// 成功时 p 移到字面量末尾；失败时不修改 p。
inline bool match_literal(const std::string& s, size_t& p, const char* lit, size_t n) {
    if (s.compare(p, n, lit) != 0) return false;
    const size_t end = p + n;
    if (end < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[end]);
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_')
            return false;
    }
    p = end;
    return true;
}

// 任意 JSON 值跳过（对象 / 数组 / 字符串 / 数字 / true / false / null）。
// 成功时 p 移到值末尾；depth 用于递归上限，默认从 0 起。
inline bool skip_value(const std::string& s, size_t& p, int depth = 0) {
    constexpr int kMaxValueDepth = 64;
    if (depth > kMaxValueDepth) return false;
    skip_ws(s, p);
    if (p >= s.size()) return false;
    const char ch = s[p];
    if (ch == '"') {
        std::string tmp;
        return parse_string(s, p, tmp);
    }
    if (ch == '{') {
        ++p;
        skip_ws(s, p);
        if (p < s.size() && s[p] == '}') {
            ++p;
            return true;
        }
        for (;;) {
            skip_ws(s, p);
            std::string key;
            if (!parse_string(s, p, key)) return false;
            skip_ws(s, p);
            if (p >= s.size() || s[p] != ':') return false;
            ++p;
            if (!skip_value(s, p, depth + 1)) return false;
            skip_ws(s, p);
            if (p >= s.size()) return false;
            if (s[p] == ',') {
                ++p;
                continue;
            }
            if (s[p] == '}') {
                ++p;
                return true;
            }
            return false;
        }
    }
    if (ch == '[') {
        ++p;
        skip_ws(s, p);
        if (p < s.size() && s[p] == ']') {
            ++p;
            return true;
        }
        for (;;) {
            if (!skip_value(s, p, depth + 1)) return false;
            skip_ws(s, p);
            if (p >= s.size()) return false;
            if (s[p] == ',') {
                ++p;
                continue;
            }
            if (s[p] == ']') {
                ++p;
                return true;
            }
            return false;
        }
    }
    if (match_literal(s, p, "true", 4)) return true;
    if (match_literal(s, p, "false", 5)) return true;
    if (match_literal(s, p, "null", 4)) return true;
    if (ch == '-' || (ch >= '0' && ch <= '9')) return skip_number(s, p);
    return false;
}

} // namespace jsonx

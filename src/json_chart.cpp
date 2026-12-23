// json_chart.cpp —— 外部 JSON 谱面（sheet 字符格）解析与谱面构建
//
// 设计要点：
// - 自写最小 JSON 解析器（对象 / 数组 / 字符串转义含 \uXXXX 与代理对 / 数字 /
//   布尔 / null），未知字段也会完整解析后忽略；
// - 错误统一带「第 N 小节第 M 个记号」定位；整份拒绝，不静默丢弃异常记号；
// - sheet 语义对齐 bugu-tunes 的 parseSheet：空白分隔的每个记号占一拍；
//   记号是单个符号，或用 [X…] 把一拍平分给括号内的 L 个符号（每格 1/L 拍，L 不限 2）；
//   按键 A S D F J K L（不分大小写）与数字 1–7 落轨 0–6，0 休止，- 延长前一个音；
// - 输出事件写法谱面（整毫秒），BPM 保留原值、step = 8（八分格，便于编辑页量化）。
#include "json_chart.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace xg {
namespace {

constexpr int kMaxJsonDepth = 64;
constexpr size_t kTitleMaxChars = 64;
constexpr int kMaxSheetTokens = 200000;      // 与 JSON 导出的 200000 拍上限对称
constexpr size_t kMaxSheetCells = 2000000;   // 括号展开后的符号格上限

// ---------------------------------------------------------------- 最小 JSON 解析

struct JVal {
    enum class Type { Null, Bool, Num, Str, Arr, Obj };
    Type type = Type::Null;
    bool b = false;
    double num = 0.0;
    std::string str;
    std::vector<JVal> arr;
    std::vector<std::pair<std::string, JVal>> obj;
};

int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

void append_utf8(std::string& out, unsigned cp) {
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

class JParser {
public:
    explicit JParser(const std::string& s) : s_(s) {}

    bool parse(JVal& out, std::string& err) {
        skip_ws();
        if (!parse_value(out, 0)) {
            err = err_;
            return false;
        }
        skip_ws();
        if (p_ != s_.size()) {
            set_err("JSON 末尾有多余内容");
            err = err_;
            return false;
        }
        return true;
    }

private:
    const std::string& s_;
    size_t p_ = 0;
    std::string err_;

    bool fail(const std::string& what) {
        set_err(what);
        return false;
    }

    void set_err(const std::string& what) {
        size_t line = 1;
        size_t col = 1;
        for (size_t i = 0; i < p_ && i < s_.size(); ++i) {
            if (s_[i] == '\n') {
                ++line;
                col = 1;
            } else {
                ++col;
            }
        }
        err_ = "JSON 解析失败（第 " + std::to_string(line) + " 行第 " + std::to_string(col) +
               " 列）：" + what;
    }

    void skip_ws() {
        while (p_ < s_.size()) {
            const char c = s_[p_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++p_;
            else break;
        }
    }

    bool parse_value(JVal& v, int depth) {
        if (depth > kMaxJsonDepth) return fail("嵌套层数过深");
        skip_ws();
        if (p_ >= s_.size()) return fail("内容意外结束");
        const char c = s_[p_];
        if (c == '{') return parse_object(v, depth);
        if (c == '[') return parse_array(v, depth);
        if (c == '"') {
            v.type = JVal::Type::Str;
            return parse_string(v.str);
        }
        if (c == 't') {
            if (s_.compare(p_, 4, "true") != 0) return fail("无法识别的值");
            p_ += 4;
            v.type = JVal::Type::Bool;
            v.b = true;
            return true;
        }
        if (c == 'f') {
            if (s_.compare(p_, 5, "false") != 0) return fail("无法识别的值");
            p_ += 5;
            v.type = JVal::Type::Bool;
            v.b = false;
            return true;
        }
        if (c == 'n') {
            if (s_.compare(p_, 4, "null") != 0) return fail("无法识别的值");
            p_ += 4;
            v.type = JVal::Type::Null;
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) return parse_number(v);
        return fail("无法识别的值");
    }

    bool parse_string(std::string& out) {
        if (p_ >= s_.size() || s_[p_] != '"') return fail("缺少字符串引号");
        ++p_;
        out.clear();
        while (p_ < s_.size()) {
            const unsigned char c = static_cast<unsigned char>(s_[p_++]);
            if (c == '"') return true;
            if (c != '\\') {
                if (c < 0x20) return fail("字符串含未转义的控制字符");
                out.push_back(static_cast<char>(c));
                continue;
            }
            if (p_ >= s_.size()) return fail("字符串转义不完整");
            const char esc = s_[p_++];
            switch (esc) {
                case '"':  out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/':  out.push_back('/'); break;
                case 'b':  out.push_back('\b'); break;
                case 'f':  out.push_back('\f'); break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;
                case 't':  out.push_back('\t'); break;
                case 'u': {
                    unsigned cp = 0;
                    if (!parse_hex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (p_ + 1 >= s_.size() || s_[p_] != '\\' || s_[p_ + 1] != 'u')
                            return fail("\\u 代理项不完整");
                        p_ += 2;
                        unsigned lo = 0;
                        if (!parse_hex4(lo)) return false;
                        if (lo < 0xDC00 || lo > 0xDFFF) return fail("\\u 代理项无效");
                        cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        return fail("\\u 代理项无效");
                    }
                    append_utf8(out, cp);
                    break;
                }
                default:
                    return fail("字符串转义无效");
            }
        }
        return fail("字符串未闭合");
    }

    bool parse_hex4(unsigned& cp) {
        if (p_ + 4 > s_.size()) return fail("\\u 转义不完整");
        unsigned v = 0;
        for (int i = 0; i < 4; ++i) {
            const int d = hex_digit(s_[p_ + static_cast<size_t>(i)]);
            if (d < 0) return fail("\\u 转义无效");
            v = (v << 4) | static_cast<unsigned>(d);
        }
        p_ += 4;
        cp = v;
        return true;
    }

    bool parse_number(JVal& v) {
        const size_t start = p_;
        if (p_ < s_.size() && s_[p_] == '-') ++p_;
        if (p_ >= s_.size()) return fail("数字格式错误");
        if (s_[p_] == '0') {
            ++p_;
        } else if (s_[p_] >= '1' && s_[p_] <= '9') {
            while (p_ < s_.size() && s_[p_] >= '0' && s_[p_] <= '9') ++p_;
        } else {
            return fail("数字格式错误");
        }
        if (p_ < s_.size() && s_[p_] == '.') {
            ++p_;
            if (p_ >= s_.size() || s_[p_] < '0' || s_[p_] > '9') return fail("数字格式错误");
            while (p_ < s_.size() && s_[p_] >= '0' && s_[p_] <= '9') ++p_;
        }
        if (p_ < s_.size() && (s_[p_] == 'e' || s_[p_] == 'E')) {
            ++p_;
            if (p_ < s_.size() && (s_[p_] == '+' || s_[p_] == '-')) ++p_;
            if (p_ >= s_.size() || s_[p_] < '0' || s_[p_] > '9') return fail("数字格式错误");
            while (p_ < s_.size() && s_[p_] >= '0' && s_[p_] <= '9') ++p_;
        }
        const std::string tok = s_.substr(start, p_ - start);
        v.type = JVal::Type::Num;
        v.num = std::strtod(tok.c_str(), nullptr);
        if (!std::isfinite(v.num)) return fail("数字超出可表示范围");
        return true;
    }

    bool parse_array(JVal& v, int depth) {
        v.type = JVal::Type::Arr;
        ++p_;   // '['
        skip_ws();
        if (p_ < s_.size() && s_[p_] == ']') {
            ++p_;
            return true;
        }
        for (;;) {
            JVal item;
            if (!parse_value(item, depth + 1)) return false;
            v.arr.push_back(std::move(item));
            skip_ws();
            if (p_ >= s_.size()) return fail("数组未闭合");
            if (s_[p_] == ',') {
                ++p_;
                continue;
            }
            if (s_[p_] == ']') {
                ++p_;
                return true;
            }
            return fail("数组元素之间缺少逗号");
        }
    }

    bool parse_object(JVal& v, int depth) {
        v.type = JVal::Type::Obj;
        ++p_;   // '{'
        skip_ws();
        if (p_ < s_.size() && s_[p_] == '}') {
            ++p_;
            return true;
        }
        for (;;) {
            skip_ws();
            if (p_ >= s_.size()) return fail("对象未闭合");
            if (s_[p_] != '"') return fail("对象的键必须是字符串");
            std::string key;
            if (!parse_string(key)) return false;
            skip_ws();
            if (p_ >= s_.size() || s_[p_] != ':') return fail("缺少冒号");
            ++p_;
            JVal val;
            if (!parse_value(val, depth + 1)) return false;
            v.obj.emplace_back(std::move(key), std::move(val));
            skip_ws();
            if (p_ >= s_.size()) return fail("对象未闭合");
            if (s_[p_] == ',') {
                ++p_;
                continue;
            }
            if (s_[p_] == '}') {
                ++p_;
                return true;
            }
            return fail("对象成员之间缺少逗号");
        }
    }
};

const JVal* obj_get(const JVal& o, const char* key) {
    for (const auto& kv : o.obj)
        if (kv.first == key) return &kv.second;
    return nullptr;
}

// ---------------------------------------------------------------- 文本辅助

std::string one_line(const std::string& s) {
    std::string r;
    r.reserve(s.size());
    for (char c : s) {
        if (c == '\r' || c == '\n' || c == '\t') r.push_back(' ');
        else r.push_back(c);
    }
    return u8_trim(r);
}

std::string limit_chars(const std::string& s, size_t max_chars) {
    size_t i = 0;
    size_t cnt = 0;
    while (i < s.size() && cnt < max_chars) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        size_t len = 1;
        if ((c & 0xE0) == 0xC0) len = 2;
        else if ((c & 0xF0) == 0xE0) len = 3;
        else if ((c & 0xF8) == 0xF0) len = 4;
        if (i + len > s.size()) len = s.size() - i;
        i += len;
        ++cnt;
    }
    return i >= s.size() ? s : s.substr(0, i);
}

std::string fmt_num(double v) {
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%.3f", v);
    std::string s(buf);
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    return s;
}

void add_comment(std::vector<std::string>& pre, const std::string& label, const std::string& value) {
    size_t pos = 0;
    while (pos <= value.size()) {
        const size_t nl = value.find('\n', pos);
        const size_t end = nl == std::string::npos ? value.size() : nl;
        const std::string line = one_line(value.substr(pos, end - pos));
        if (!line.empty()) pre.push_back("# " + label + "：" + line);
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
}

int key_lane(char c) {
    switch (c) {
        case 'A': return 0;
        case 'S': return 1;
        case 'D': return 2;
        case 'F': return 3;
        case 'J': return 4;
        case 'K': return 5;
        case 'L': return 6;
        default:  return -1;
    }
}

// 单个符号规范化为：按键 A S D F J K L（大写）、休止 0、延音 -
// 另接受数字简谱 1–7 与小写字母；无法识别返回原字符（后续校验报错）
char norm_symbol(char c) {
    if (c >= '1' && c <= '7') return "ASDFJKL"[c - '1'];
    if (c >= 'a' && c <= 'z') return static_cast<char>(c - 'a' + 'A');
    return c;
}

bool is_symbol_ok(char c) {
    return c == '0' || c == '-' || key_lane(c) >= 0;
}

bool is_ws(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

std::string shown_token(const std::string& tok) {
    if (tok.size() <= 24) return tok;
    return tok.substr(0, 24) + "…";
}

} // namespace

JsonChartImport json_chart_import_bytes(const std::string& bytes,
                                        const std::string& fallback_title,
                                        const std::string& source_name,
                                        const std::string& imported_iso) {
    JsonChartImport out;
    auto fail = [&](const char* code, const std::string& msg) {
        out.ok = false;
        out.code = code;
        out.msg = msg;
        out.chart = Chart();
        out.info.clear();
        out.measures = out.tokens = out.total_notes = 0;
        out.first_us = out.lead_us = 0;
        return out;
    };

    std::string text = bytes;
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF)
        text.erase(0, 3);

    JVal root;
    std::string jerr;
    JParser jp(text);
    if (!jp.parse(root, jerr)) return fail("E_JSON", jerr);
    if (root.type != JVal::Type::Obj) return fail("E_JSON", "JSON 顶层需为对象（{…}）");

    const JVal* sheet_v = obj_get(root, "sheet");
    if (!sheet_v) return fail("E_NO_SHEET", "JSON 缺少 sheet 字段");
    if (sheet_v->type != JVal::Type::Str) return fail("E_NO_SHEET", "sheet 字段需为字符串");
    const std::string& sheet = sheet_v->str;

    double bpm = 120.0;
    if (const JVal* bpm_v = obj_get(root, "bpm")) {
        if (bpm_v->type != JVal::Type::Num || !(bpm_v->num > 0.0))
            return fail("E_BPM", "bpm 需为正数");
        bpm = bpm_v->num;
        if (bpm < 20.0 || bpm > 400.0)
            return fail("E_BPM", "bpm 需在 20–400 之间（当前 " + fmt_num(bpm) + "）");
    }
    bpm = std::round(bpm * 1000.0) / 1000.0;

    // ---- sheet → 变长格序列（每格记录符号与占几拍）----
    // 规范：以 | 分小节、空白分记号；每个记号占一拍；记号是单个符号，或 [X…]
    // 把一拍平分给括号内 L 个符号，每格 1/L 拍（L 不限 2，可为 3、4…）。
    struct Cell {
        char        sym;    // 规范化后的按键 / 0 / -
        long double beats;  // 该格占几拍
    };
    std::vector<Cell> cells;
    cells.reserve(std::min<size_t>(sheet.size(), kMaxSheetCells));
    int measures = 0;
    int tokens = 0;

    size_t chunk_start = 0;
    const size_t n = sheet.size();
    while (chunk_start <= n) {
        size_t chunk_end = sheet.find('|', chunk_start);
        if (chunk_end == std::string::npos) chunk_end = n;
        size_t b = chunk_start;
        size_t e = chunk_end;
        while (b < e && is_ws(sheet[b])) ++b;
        while (e > b && is_ws(sheet[e - 1])) --e;
        chunk_start = chunk_end + 1;
        if (b == e) {
            if (chunk_end == n) break;
            continue;
        }
        ++measures;
        const int measure = measures;

        int tok_in_measure = 0;
        size_t t = b;
        while (t < e) {
            while (t < e && is_ws(sheet[t])) ++t;
            if (t >= e) break;
            size_t te = t;
            while (te < e && !is_ws(sheet[te])) ++te;
            const std::string tok = sheet.substr(t, te - t);
            t = te;
            ++tok_in_measure;
            if (++tokens > kMaxSheetTokens)
                return fail("E_GRID", "sheet 拍数过多（超过 " + std::to_string(kMaxSheetTokens) +
                                          " 拍），无法导入");
            const std::string loc = "第 " + std::to_string(measure) + " 小节第 " +
                                    std::to_string(tok_in_measure) + " 个记号「" +
                                    shown_token(tok) + "」";

            // 拆出括号内的符号串；单字符记号本身就是一拍的全部内容
            std::string group;
            if (tok[0] == '[') {
                if (tok.size() < 3 || tok.back() != ']' || tok.find(']') != tok.size() - 1)
                    return fail("E_TOKEN",
                                loc + "格式错误（一拍应为单个符号，或用 [X…] 把一拍平分给括号内的符号）");
                group = tok.substr(1, tok.size() - 2);
            } else if (tok.size() == 1) {
                group = tok;
            } else {
                return fail("E_TOKEN",
                            loc + "格式错误（一拍应为单个符号，或用 [X…] 把一拍平分给括号内的符号）");
            }

            if (group.size() > kMaxSheetCells - cells.size())
                return fail("E_GRID", loc + "展开后符号格过多（超过 " +
                                            std::to_string(kMaxSheetCells) + " 格），无法导入");

            const long double step = 1.0L / static_cast<long double>(group.size());
            for (const char raw : group) {
                const char x = norm_symbol(raw);
                if (!is_symbol_ok(x)) {
                    std::string sym(1, raw == '|' ? ' ' : raw);
                    return fail("E_TOKEN",
                                loc + "含无法识别的符号「" + sym +
                                    "」（只支持按键 A S D F J K L、数字 1–7、休止 0 与延音 -）");
                }
                cells.push_back(Cell{x, step});
            }
        }
        if (chunk_end == n) break;
    }

    // ---- 格序列 → 音符（- 延长前一个音；0 之后或开头的 - 只是休止）----
    struct RawNote {
        long double start = 0.0L;  // 起始拍
        long double dur = 0.0L;    // 持续拍数
        int         lane = 0;
    };
    std::vector<RawNote> raw;
    {
        long double pos = 0.0L;
        for (size_t k = 0; k < cells.size(); ++k) {
            const int lane = key_lane(cells[k].sym);
            if (lane >= 0) {
                long double dur = cells[k].beats;
                for (size_t q = k + 1; q < cells.size() && cells[q].sym == '-'; ++q)
                    dur += cells[q].beats;
                raw.push_back(RawNote{pos, dur, lane});
            }
            pos += cells[k].beats;
        }
    }
    if (raw.empty()) return fail("E_EMPTY", "sheet 里没有音符");

    // ---- 时刻：一拍 = 60000 / bpm 毫秒；首音归零，首音前留白写入 lead ----
    const long double us_per_beat = 60000000.0L / static_cast<long double>(bpm);
    const long double first_beat = raw.front().start;
    // 时间轴上限与 .xbgd 解析器一致（10 小时）：超限谱面写盘后无法被自身回读，
    // 且 long double 直接转 int64 在超出范围时是未定义行为。先以 long double 校验再取整。
    const long double max_us = static_cast<long double>(kMaxTimelineUs);
    const long double first_us_ld = first_beat * us_per_beat;
    if (!std::isfinite(first_us_ld) || first_us_ld < 0.0L || first_us_ld > max_us)
        return fail("E_TIME", "谱面时间轴超过 10 小时上限，无法导入");
    const int64_t first_us = static_cast<int64_t>(std::llround(first_us_ld));
    const int64_t first_us_rounded = ((first_us + 500) / 1000) * 1000;
    const int64_t lead_us = first_us_rounded > 800000 ? first_us_rounded - 800000 : 0;

    std::vector<Note> notes;
    notes.reserve(raw.size());
    for (const RawNote& rn : raw) {
        const long double at_ld = (rn.start - first_beat) * us_per_beat;
        const long double hold_ld = rn.dur * us_per_beat;
        if (!std::isfinite(at_ld) || !std::isfinite(hold_ld) || at_ld < 0.0L || at_ld > max_us ||
            hold_ld > max_us)
            return fail("E_TIME", "谱面时间轴超过 10 小时上限，无法导入");
        Note nt;
        nt.lane = rn.lane;
        nt.at = static_cast<int64_t>(std::llround(at_ld));
        nt.hold = static_cast<int64_t>(std::llround(hold_ld));
        if (nt.hold < 1000) nt.hold = 1000;
        notes.push_back(nt);
    }
    notes_round_ms(notes);

    // ---- 谱面与元信息 ----
    Chart c;
    std::string title;
    if (const JVal* v = obj_get(root, "title"); v && v->type == JVal::Type::Str)
        title = one_line(v->str);
    if (title.empty()) title = one_line(fallback_title);
    if (title.empty()) title = "未命名";
    c.title = limit_chars(title, kTitleMaxChars);
    c.bpm = bpm;
    c.step = 8;
    c.lead_us = lead_us;
    c.event_mode = true;
    c.notes = std::move(notes);

    c.preamble.push_back("# 由 JSON 谱面导入（布谷音盒）：" + one_line(source_name));
    if (const JVal* v = obj_get(root, "subtitle"); v && v->type == JVal::Type::Str)
        add_comment(c.preamble, "副标题", v->str);
    if (const JVal* v = obj_get(root, "author"); v && v->type == JVal::Type::Str)
        add_comment(c.preamble, "作者", v->str);
    if (const JVal* v = obj_get(root, "instrument"); v && v->type == JVal::Type::Str) {
        add_comment(c.preamble, "乐器", v->str);
        // 乐器同时落成谱面音色（播放 / 预览采样）；未知值只按注释保留展示
        const std::string inst = u8_lower(u8_trim(v->str));
        if (inst == "guitar") c.instrument = Instrument::Guitar;
        else if (inst == "recorder") c.instrument = Instrument::Recorder;
    }
    if (const JVal* v = obj_get(root, "tags"); v && v->type == JVal::Type::Arr) {
        std::string tags;
        for (const JVal& t : v->arr) {
            if (t.type != JVal::Type::Str) continue;
            const std::string s = one_line(t.str);
            if (s.empty()) continue;
            if (!tags.empty()) tags += " / ";
            tags += s;
        }
        if (!tags.empty()) add_comment(c.preamble, "标签", tags);
    }
    if (const JVal* v = obj_get(root, "difficulty"); v) {
        if (v->type == JVal::Type::Num) add_comment(c.preamble, "难度", fmt_num(v->num));
        else if (v->type == JVal::Type::Str) add_comment(c.preamble, "难度", v->str);
    }
    if (const JVal* v = obj_get(root, "notes"); v && v->type == JVal::Type::Str)
        add_comment(c.preamble, "说明", v->str);

    out.total_notes = static_cast<int>(c.notes.size());
    char info_buf[160];
    std::snprintf(info_buf, sizeof(info_buf), "measures%d tokens%d bpm%s notes%d", measures, tokens,
                  fmt_num(bpm).c_str(), out.total_notes);
    out.info = info_buf;
    c.meta_extra.push_back("source: " + one_line(source_name));
    c.meta_extra.push_back("imported: " + one_line(imported_iso));
    c.meta_extra.push_back("json: " + out.info);

    out.chart = std::move(c);
    out.measures = measures;
    out.tokens = tokens;
    out.first_us = first_us;
    out.lead_us = lead_us;
    out.ok = true;
    out.code.clear();
    out.msg.clear();
    return out;
}

} // namespace xg

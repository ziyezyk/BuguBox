// score.cpp —— .xbgd 解析与序列化
#include "score.h"

#include <windows.h>

#include <algorithm>
#include <cassert>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <sstream>

namespace xg {

static const char* kLaneKeys[kLaneCount] = {"A", "S", "D", "F", "J", "K", "L"};
static const char* kLaneSolfege[kLaneCount] = {"do", "re", "mi", "fa", "so", "la", "ti"};

const char* lane_key(int lane) {
    return (lane >= 0 && lane < kLaneCount) ? kLaneKeys[lane] : "?";
}
const char* lane_solfege(int lane) {
    return (lane >= 0 && lane < kLaneCount) ? kLaneSolfege[lane] : "?";
}

double Chart::grid_us() const {
    if (bpm <= 0.0 || step <= 0) return 250000.0;
    return 240000000.0 / (bpm * static_cast<double>(step));
}

void Chart::sort_notes() {
    std::stable_sort(notes.begin(), notes.end(),
                     [](const Note& a, const Note& b) { return a.at < b.at; });
}

int64_t Chart::end_us() const {
    int64_t e = 0;
    for (const Note& n : notes) {
        const int64_t t = n.at + n.hold;
        if (t > e) e = t;
    }
    return e;
}

int64_t Chart::gap_us(size_t i) const {
    if (i + 1 >= notes.size()) return -1;
    const int64_t g = notes[i + 1].at - (notes[i].at + notes[i].hold);
    return g;
}

static int64_t round_ms_us(int64_t us) {
    if (us <= 0) return 0;
    return ((us + 500) / 1000) * 1000;
}

// 整毫秒归一化（全曲单声部口径）。
//
// 当前所有玩法的工具链都按单声部处理：同一时刻只有一个音在响，没有跨轨同时持续的和弦；
// 单声部化由导入 / 导出 / 编谱保存各自完成（拒绝同刻和弦、把连奏重叠截到后音起点），
// 这里只负责把 at / hold 四舍五入到整毫秒，并保证取整不会在相邻两音之间制造重叠：
//   - 原本就重叠的相邻对（包括跨轨同刻和弦、长音跨过后音）直接跳过、保持原样，
//     本函数不是把和弦转单声部的工具；
//   - 原本不重叠（含首尾相接）的相邻对若因取整被前音盖到后音起点，优先裁短前音。
// 全局相邻（不区分 lane）处理与单声部先后串行语义一致；未来若支持跨轨和弦按键玩法，
// 应把「防重叠裁剪」按策略分离（单声部全局 / 和弦按 lane 内），不要直接沿用这里的全局裁剪。
void notes_round_ms(std::vector<Note>& notes) {
    const size_t n = notes.size();
    if (n == 0) return;
    std::vector<int64_t> orig_at(n), orig_hold(n);
    for (size_t i = 0; i < n; ++i) {
        orig_at[i] = notes[i].at;
        orig_hold[i] = notes[i].hold;
        notes[i].at = round_ms_us(notes[i].at);
        notes[i].hold = round_ms_us(notes[i].hold);
        if (notes[i].hold < 1000) notes[i].hold = 1000;   // 最短 1ms，取整后不为 0
    }
    // 原本不重叠（含首尾相接）的相邻音：若取整后前音盖到后音起点，优先把前音裁短到
    // 后音起点，保住后音起点；只有前音已不足 1ms 无法裁短时才顺延后音起点。
    // 单趟从左到右处理即可：裁短只会缩短前音，不会制造新的重叠；也避免一长串首尾相接
    // 的音符（如 160 BPM 的八分音符）被 1ms 级联顺延而整段漂移。
    for (size_t i = 0; i + 1 < n; ++i) {
        if (orig_at[i] + orig_hold[i] > orig_at[i + 1]) continue;   // 原本就重叠：保持原样
        const int64_t limit = notes[i + 1].at - notes[i].at;
        if (notes[i].hold > limit) {
            if (limit >= 1000) notes[i].hold = limit;
            else notes[i + 1].at = notes[i].at + notes[i].hold;
        }
    }
}

// ---------------------------------------------------------------- 文本工具

std::string u8_trim(const std::string& s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) --e;
    return s.substr(b, e - b);
}

std::string u8_lower(const std::string& s) {
    std::string r = s;
    for (char& ch : r) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return r;
}

namespace {
inline wchar_t fold_w(wchar_t ch) {
    const wint_t lo = std::towlower(static_cast<wint_t>(ch));
    return lo == WEOF ? ch : static_cast<wchar_t>(lo);
}
} // namespace

std::wstring w_lower(std::wstring s) {
    for (wchar_t& ch : s) ch = fold_w(ch);
    return s;
}

bool w_iequals(const std::wstring& a, const std::wstring& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (fold_w(a[i]) != fold_w(b[i])) return false;
    return true;
}

bool w_iequals(const std::wstring& a, const wchar_t* b) {
    if (!b) return false;
    size_t i = 0;
    for (; i < a.size() && b[i] != L'\0'; ++i)
        if (fold_w(a[i]) != fold_w(b[i])) return false;
    return i == a.size() && b[i] == L'\0';
}

bool w_icontains(const std::wstring& hay, const std::wstring& needle) {
    if (needle.empty() || needle.size() > hay.size()) return false;
    for (size_t i = 0; i + needle.size() <= hay.size(); ++i) {
        size_t j = 0;
        while (j < needle.size() && fold_w(hay[i + j]) == fold_w(needle[j])) ++j;
        if (j == needle.size()) return true;
    }
    return false;
}

bool w_iends_with(const std::wstring& s, const wchar_t* suffix) {
    if (!suffix) return false;
    const size_t n = std::wcslen(suffix);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; ++i)
        if (fold_w(s[s.size() - n + i]) != fold_w(suffix[i])) return false;
    return true;
}

std::string to_u8(const std::wstring& w) {
    if (w.empty()) return std::string();
    if (w.size() > static_cast<size_t>(INT_MAX)) return std::string();   // 防御：长度超出 Win32 API 的 int 计数
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()),
                                      nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), n,
                        nullptr, nullptr);
    return out;
}

std::wstring from_u8(const std::string& s) {
    if (s.empty()) return std::wstring();
    if (s.size() > static_cast<size_t>(INT_MAX)) return std::wstring();   // 防御：长度超出 Win32 API 的 int 计数
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

bool file_read_all(const std::wstring& path, std::string& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h, &sz)) {
        CloseHandle(h);
        return false;
    }
    // 谱面/文本文件上限 64MiB：既防超大/损坏文件撑爆内存，也避开 ReadFile 单次 DWORD 计数上限
    constexpr int64_t kMaxTextFileBytes = 64LL * 1024 * 1024;
    if (sz.QuadPart < 0 || sz.QuadPart > kMaxTextFileBytes) {
        CloseHandle(h);
        return false;
    }
    const size_t total = static_cast<size_t>(sz.QuadPart);
    out.assign(total, '\0');
    size_t done = 0;
    while (done < total) {
        const DWORD want = static_cast<DWORD>(std::min<size_t>(total - done, 1u << 20));
        DWORD got = 0;
        if (!ReadFile(h, out.data() + done, want, &got, nullptr)) {
            CloseHandle(h);
            return false;
        }
        if (got == 0) break;
        done += got;
    }
    out.resize(done);
    CloseHandle(h);
    // 去掉 UTF-8 BOM
    if (out.size() >= 3 && static_cast<unsigned char>(out[0]) == 0xEF &&
        static_cast<unsigned char>(out[1]) == 0xBB && static_cast<unsigned char>(out[2]) == 0xBF) {
        out.erase(0, 3);
    }
    return true;
}

bool file_write_all(const std::wstring& path, const std::string& text) {
    if (text.size() > 0xFFFFFFFFu) return false;
    // 同目录 .tmp + 原子替换：写到一半崩溃 / 断电 / 磁盘写满时保留原文件，
    // 不会留下半截 .xbgd（与 settings.ini 的写入策略保持一致）。
    const std::wstring tmp = path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    bool ok = true;
    if (!text.empty()) {
        ok = WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &wrote, nullptr) != 0 &&
             wrote == text.size();
    }
    if (ok) ok = FlushFileBuffers(h) != 0;
    CloseHandle(h);
    if (!ok) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

bool ensure_directory(const std::wstring& path) {
    if (path.empty()) return false;
    DWORD attr = GetFileAttributesW(path.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES) return (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if (CreateDirectoryW(path.c_str(), nullptr)) return true;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        attr = GetFileAttributesW(path.c_str());
        return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
    }
    return false;
}

bool file_remove(const std::wstring& path) {
    return DeleteFileW(path.c_str()) != 0;
}

bool file_exists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

// ---------------------------------------------------------------- 解析

namespace {

bool parse_number(const std::string& s, double& v) {
    if (s.empty()) return false;
    char* end = nullptr;
    const double d = std::strtod(s.c_str(), &end);
    if (end == s.c_str()) return false;
    while (*end == ' ' || *end == '\t') ++end;
    if (*end != '\0') return false;
    if (!std::isfinite(d)) return false;   // 拒绝 nan / inf：避免比较失效与转整型 UB
    v = d;
    return true;
}

// 时间轴上限 10 小时（毫秒）：事件时刻、按下时长、lead 与网格谱总长共用。
// 既挡住 llround 溢出未定义行为，也限制异常巨型谱面。
constexpr double kMaxTimeMs = static_cast<double>(kMaxTimelineMs);
constexpr double kMaxTimeUs = static_cast<double>(kMaxTimelineUs);

// 严格整数 token：拒绝小数、nan/inf 以及远超谱面所需范围的值（先挡在强转之前）
bool parse_integer(const std::string& tok, int64_t& out) {
    double v = 0.0;
    if (!parse_number(tok, v)) return false;
    if (std::floor(v) != v) return false;
    if (v < -1.0e12 || v > 1.0e12) return false;
    out = static_cast<int64_t>(v);
    return true;
}

bool split_tokens(const std::string& s, std::vector<std::string>& out) {
    out.clear();
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
        if (i >= s.size()) break;
        const size_t st = i;
        while (i < s.size() && s[i] != ' ' && s[i] != '\t') ++i;
        out.push_back(s.substr(st, i - st));
    }
    return !out.empty();
}

// 去掉行尾的毫秒单位，允许 "2000ms" / "2000"
std::string strip_ms(std::string s) {
    s = u8_trim(s);
    if (s.size() >= 2) {
        const std::string tail = u8_lower(s.substr(s.size() - 2));
        if (tail == "ms") s = u8_trim(s.substr(0, s.size() - 2));
    }
    return s;
}

// "@1234.5 5 100" 或折叠谱 "@1234.5 5 100 4 0" → 事件行
// 折叠谱：第 4 段为可选显示轨 view（1..fold_keys），第 5 段为可选 merge_group（0..N）。
// 布谷接盘谱（play: brick）与布谷御环谱（fold_style: defense）：第 4 段为 x头（0..1000），
// 布谷御环的 x 为圆周角度（0=12 点、顺时针、500=6 点）；第 5 段为可选 x尾（缺省 = x头）。
// 老谱只有三段：view / merge_group / x 保持默认（-1），行为与折叠前完全一致。
bool parse_event_line(const std::string& body, Note& n, bool brick, std::string& why) {
    std::vector<std::string> tok;
    split_tokens(body, tok);
    if (tok.size() < 3) {
        why = "事件行需要三个数值：@时刻(ms) 音级 按下(ms)";
        return false;
    }
    if (tok.size() > 5) {
        why = brick ? "事件行字段过多（最多 5 项：@时刻 音级 按下 x头 [x尾]）"
                    : "事件行字段过多（最多 5 项：@时刻 音级 按下 [显示轨] [合并组]）";
        return false;
    }
    double at_ms = 0.0;
    double hold_ms = 0.0;
    if (!parse_number(tok[0], at_ms) || !parse_number(tok[2], hold_ms)) {
        why = "时刻与按下时长需要有限数值";
        return false;
    }
    if (at_ms < 0.0 || hold_ms < 0.0) {
        why = "时刻与按下时长不能为负";
        return false;
    }
    if (at_ms > kMaxTimeMs || hold_ms > kMaxTimeMs) {
        why = "时刻或按下时长超过 10 小时上限";
        return false;
    }
    int64_t lane = 0;
    if (!parse_integer(tok[1], lane) || lane < 1 || lane > kLaneCount) {
        why = "音级必须为 1..7 的整数";
        return false;
    }
    n.lane = static_cast<int>(lane) - 1;
    n.at = static_cast<int64_t>(std::llround(at_ms * 1000.0));
    n.hold = static_cast<int64_t>(std::llround(hold_ms * 1000.0));
    if (!note_time_in_range(n.at, n.hold)) {
        why = "音符结束时刻（时刻 + 按下时长）超过 10 小时上限";
        return false;
    }
    n.view = -1;
    n.merge_group = -1;
    n.x_head = -1;
    n.x_tail = -1;
    if (brick) {
        if (tok.size() < 4) {
            why = "布谷接盘 / 布谷御环谱的事件行需要 x头：@时刻(ms) 音级 按下(ms) x头(0-1000) [x尾(0-1000)]";
            return false;
        }
        int64_t xh = 0;
        if (!parse_integer(tok[3], xh) || xh < 0 || xh > 1000) {
            why = "x头必须为 0..1000 的整数";
            return false;
        }
        n.x_head = static_cast<int>(xh);
        n.x_tail = n.x_head;
        if (tok.size() >= 5) {
            int64_t xt = 0;
            if (!parse_integer(tok[4], xt) || xt < 0 || xt > 1000) {
                why = "x尾必须为 0..1000 的整数";
                return false;
            }
            n.x_tail = static_cast<int>(xt);
        }
        return true;
    }
    if (tok.size() >= 4) {
        int64_t view = 0;
        if (!parse_integer(tok[3], view) || view < 1 || view > kLaneCount) {
            why = "显示轨必须为 1..7 的整数";
            return false;
        }
        n.view = static_cast<int>(view) - 1;
    }
    // 合并组允许 -1（写文件时的"无合并"占位）或 0..N；其余负数按无合并处理。
    // 上界（必须小于音符总数）在 chart_parse 末尾统一校验，避免巨型 group 撑爆折叠表。
    if (tok.size() >= 5) {
        int64_t group = -1;
        if (!parse_integer(tok[4], group)) {
            why = "合并组必须为整数";
            return false;
        }
        if (group < -2147483648LL || group > 2147483647LL) {
            why = "合并组编号越界";
            return false;
        }
        if (group >= 0) n.merge_group = static_cast<int>(group);
    }
    return true;
}


// 头部字段处理：每个字段独立校验并写入 out；失败时由调用方统一填行号，
// 表驱动分发表见 kHeaderFields。
struct HeaderCtx {
    Chart& out;
    const std::string& val;
    double& grid;
    bool& instrument_seen;
    bool& difficulty_seen;
    bool known = true;   // false 表示按未识别头原样收入 meta_extra
    bool ok = true;
    std::string err;

    HeaderCtx(Chart& o, const std::string& v, double& g, bool& is, bool& ds)
        : out(o), val(v), grid(g), instrument_seen(is), difficulty_seen(ds) {}
};

using HeaderHandler = void (*)(HeaderCtx&);

void hdr_title(HeaderCtx& c) {
    c.out.title = c.val.empty() ? "未命名" : c.val;
}

void hdr_bpm(HeaderCtx& c) {
    double v = 0.0;
    if (!parse_number(c.val, v) || v < 20.0 || v > 400.0) {
        c.ok = false;
        c.err = "bpm 需在 20..400 之间";
        return;
    }
    c.out.bpm = v;
    c.grid = c.out.grid_us();
}

void hdr_step(HeaderCtx& c) {
    int64_t v = 0;
    if (!parse_integer(c.val, v) || (v != 4 && v != 8 && v != 16 && v != 32)) {
        c.ok = false;
        c.err = "step 只能是 4 / 8 / 16 / 32";
        return;
    }
    c.out.step = static_cast<int>(v);
    c.grid = c.out.grid_us();
}

void hdr_lead(HeaderCtx& c) {
    double v = 0.0;
    if (!parse_number(strip_ms(c.val), v) || v < 0.0 || v > kMaxTimeMs) {
        c.ok = false;
        c.err = "lead 需要一个 0..36000000 的毫秒数";
        return;
    }
    c.out.lead_us = static_cast<int64_t>(std::llround(v * 1000.0));
}

void hdr_instrument(HeaderCtx& c) {
    const std::string m = u8_lower(u8_trim(c.val));
    if (m == "recorder") c.out.instrument = Instrument::Recorder;
    else if (m == "guitar") c.out.instrument = Instrument::Guitar;
    else {
        c.ok = false;
        c.err = "instrument 只能是 recorder 或 guitar";
        return;
    }
    c.instrument_seen = true;
}

void hdr_difficulty(HeaderCtx& c) {
    int64_t v = 0;
    if (!parse_integer(c.val, v) || v < 0 || v > 5) {
        c.ok = false;
        c.err = "difficulty 需为 0..5 的整数";
        return;
    }
    c.out.difficulty = static_cast<int>(v);
    c.difficulty_seen = true;
}

void hdr_offset(HeaderCtx& c) {
    double v = 0.0;
    if (!parse_number(strip_ms(c.val), v)) {
        c.ok = false;
        c.err = "offset 需要一个毫秒数";
        return;
    }
    (void)v; // offset 暂只保留在 meta 里，不参与渲染
    c.known = false;
}

void hdr_mode(HeaderCtx& c) {
    const std::string m = u8_lower(c.val);
    if (m == "event" || m == "events") c.out.event_mode = true;
}

void hdr_fold(HeaderCtx& c) {
    int64_t v = 0;
    if (!parse_integer(c.val, v) || v < 1 || v > kLaneCount) {
        c.ok = false;
        c.err = "fold 键数需为 1..7 的整数";
        return;
    }
    c.out.fold_keys = static_cast<int>(v);
}

void hdr_fold_style(HeaderCtx& c) {
    const std::string m = u8_lower(u8_trim(c.val));
    if (m == "horizontal") {
        c.out.fold_horizontal = true;
        c.out.fold_stage = false;
        c.out.fold_defense = false;
    } else if (m == "stage") {
        c.out.fold_stage = true;
        c.out.fold_horizontal = false;
        c.out.fold_defense = false;
    } else if (m == "defense") {
        c.out.fold_defense = true;
        c.out.fold_horizontal = false;
        c.out.fold_stage = false;
    } else if (m == "vertical" || m == "default") {
        c.out.fold_horizontal = false;
        c.out.fold_stage = false;
        c.out.fold_defense = false;
    } else {
        c.ok = false;
        c.err = "fold_style 只能是 horizontal、vertical、stage 或 defense";
    }
}

void hdr_play(HeaderCtx& c) {
    const std::string m = u8_lower(u8_trim(c.val));
    if (m == "brick") c.out.play_brick = true;
    else {
        c.ok = false;
        c.err = "play 只能是 brick（布谷接盘玩法）";
    }
}

void hdr_tempo(HeaderCtx& c) {
    // tempo: multi 表示导入的多段变速谱（bpm 仅记录首段）；
    // single / fixed 显式写单段；其余值按未识别头原样保留（兼容旧自定义头）
    const std::string m = u8_lower(c.val);
    if (m == "multi") c.out.multi_tempo = true;
    else if (m == "single" || m == "fixed") c.out.multi_tempo = false;
    else c.known = false;
}

struct HeaderEntry {
    const char* key;
    HeaderHandler fn;
};

const HeaderEntry kHeaderFields[] = {
    {"title", hdr_title},
    {"bpm", hdr_bpm},
    {"step", hdr_step},
    {"lead", hdr_lead},
    {"instrument", hdr_instrument},
    {"difficulty", hdr_difficulty},
    {"offset", hdr_offset},
    {"mode", hdr_mode},
    {"fold", hdr_fold},
    {"fold_style", hdr_fold_style},
    {"play", hdr_play},
    {"tempo", hdr_tempo},
};

} // namespace

ParseResult chart_parse(const std::string& text, Chart& out) {
    ParseResult r;
    out = Chart();
    double grid = out.grid_us();

    size_t pos = 0;
    int lineno = 0;
    bool seen_content = false;
    int64_t grid_index = 0;
    bool instrument_header_seen = false;   // 头部 instrument: 是否已显式给出
    bool difficulty_header_seen = false;   // 头部 difficulty: 是否已显式给出
    std::vector<int> note_lines;   // 每个音符所在行号，用于末尾合并组校验定位

    while (pos <= text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) nl = text.size();
        std::string raw = text.substr(pos, nl - pos);
        pos = nl + 1;
        ++lineno;

        const std::string line = u8_trim(raw);
        if (line.empty()) {
            if (pos > text.size()) break;
            continue;
        }

        // 注释：首个非注释行之前的全部收进 preamble
        if (line[0] == '#') {
            if (!seen_content) out.preamble.push_back(line);
            if (pos > text.size()) break;
            continue;
        }

        // 事件行
        if (line[0] == '@') {
            Note n;
            std::string why;
            if (!parse_event_line(u8_trim(line.substr(1)), n, out.play_brick || out.fold_defense, why)) {
                r.ok = false;
                r.msg = why;
                r.line = lineno;
                return r;
            }
            out.notes.push_back(n);
            note_lines.push_back(lineno);
            out.event_mode = true;
            seen_content = true;
            if (pos > text.size()) break;
            continue;
        }

        // 头部 key: value
        const size_t colon = line.find(':');
        const bool looks_header = colon != std::string::npos && colon > 0 && colon < 24;
        if (looks_header) {
            size_t k = 0;
            while (k < colon && (std::isalnum(static_cast<unsigned char>(line[k])) || line[k] == '_')) ++k;
            if (k == colon) {
                const std::string key = u8_lower(u8_trim(line.substr(0, colon)));
                const std::string val = u8_trim(line.substr(colon + 1));
                bool known = false;
                for (const HeaderEntry& e : kHeaderFields) {
                    if (key != e.key) continue;
                    HeaderCtx hc{out, val, grid, instrument_header_seen, difficulty_header_seen};
                    e.fn(hc);
                    known = hc.known;
                    if (!hc.ok) {
                        r.ok = false;
                        r.msg = hc.err;
                        r.line = lineno;
                        return r;
                    }
                    break;
                }
                if (!known) out.meta_extra.push_back(line);
                seen_content = true;
                if (pos > text.size()) break;
                continue;
            }
        }

        // 网格行
        size_t i = 0;
        const size_t n = line.size();
        while (i < n) {
            while (i < n && (line[i] == ' ' || line[i] == '\t' || line[i] == '|' || line[i] == ',')) ++i;
            if (i >= n) break;
            const size_t start = i;
            while (i < n && line[i] != ' ' && line[i] != '\t' && line[i] != '|' && line[i] != ',') ++i;
            const std::string tok = line.substr(start, i - start);

            if (tok == "0") {
                ++grid_index;
                continue;
            }
            if (tok.size() < 1 || tok[0] < '1' || tok[0] > '7') {
                r.ok = false;
                r.msg = "无法识别的记号「" + tok + "」（音符为 1..7，空拍为 0）";
                r.line = lineno;
                return r;
            }
            const int lane = tok[0] - '1';
            int slots = 1;
            if (tok.size() > 1) {
                if (tok[1] != '~') {
                    r.ok = false;
                    r.msg = "无法识别的修饰「" + tok + "」（只支持 ~ 表示按住）";
                    r.line = lineno;
                    return r;
                }
                int64_t slots64 = 2;
                if (tok.size() > 2 &&
                    (!parse_integer(tok.substr(2), slots64) || slots64 < 2 || slots64 > 16)) {
                    r.ok = false;
                    r.msg = "按住格数需在 2..16 之间";
                    r.line = lineno;
                    return r;
                }
                slots = static_cast<int>(slots64);
            }
            const double at_us = static_cast<double>(grid_index) * grid;
            const double hold_us = (slots == 1) ? static_cast<double>(kTapHoldUs)
                                                : static_cast<double>(slots) * grid;
            if (!std::isfinite(at_us) || !std::isfinite(hold_us) ||
                at_us > kMaxTimeUs || hold_us > kMaxTimeUs) {
                r.ok = false;
                r.msg = "谱面时刻超过 10 小时上限";
                r.line = lineno;
                return r;
            }
            Note nt;
            nt.lane = lane;
            nt.at = static_cast<int64_t>(std::llround(at_us));
            nt.hold = static_cast<int64_t>(std::llround(hold_us));
            if (!note_time_in_range(nt.at, nt.hold)) {
                r.ok = false;
                r.msg = "谱面结束时刻（时刻 + 按下时长）超过 10 小时上限";
                r.line = lineno;
                return r;
            }
            out.notes.push_back(nt);
            note_lines.push_back(lineno);
            grid_index += slots;
        }
        seen_content = true;
        if (pos > text.size()) break;
    }

    // 兼容旧 JSON 导入谱：只在注释里写过「# 乐器：guitar」、没有头部 instrument 时，
    // 按吉他音色播放（新保存的谱面会显式写入 instrument 头）。
    if (!instrument_header_seen) {
        static const char kTag[] = "# 乐器：";
        const size_t tag_len = sizeof(kTag) - 1;
        for (const std::string& pl : out.preamble) {
            const std::string t = u8_trim(pl);
            if (t.compare(0, tag_len, kTag) == 0 &&
                u8_lower(u8_trim(t.substr(tag_len))) == "guitar") {
                out.instrument = Instrument::Guitar;
                break;
            }
        }
    }

    // 兼容旧 JSON 导入谱：只在注释里写过「# 难度：N」、没有头部 difficulty 时，
    // 按注释取难度（0..5；新保存的谱面会显式写入 difficulty 头）。
    if (!difficulty_header_seen) {
        static const char kTag[] = "# 难度：";
        const size_t tag_len = sizeof(kTag) - 1;
        for (const std::string& pl : out.preamble) {
            const std::string t = u8_trim(pl);
            if (t.compare(0, tag_len, kTag) != 0) continue;
            const std::string v = u8_trim(t.substr(tag_len));
            if (v.empty()) continue;
            char* endp = nullptr;
            const long d = std::strtol(v.c_str(), &endp, 10);
            if (endp && *endp == '\0' && d >= 0 && d <= 5) {
                out.difficulty = static_cast<int>(d);
                break;
            }
        }
    }

    // 合并组编号合法范围：0 <= merge_group < 音符总数（防止折叠表按 id 巨量分配）
    for (size_t i = 0; i < out.notes.size(); ++i) {
        const int g = out.notes[i].merge_group;
        if (g >= 0 && static_cast<size_t>(g) >= out.notes.size()) {
            r.ok = false;
            r.msg = "合并组编号 " + std::to_string(g) + " 超出音符数（必须小于 " +
                    std::to_string(out.notes.size()) + "）";
            r.line = i < note_lines.size() ? note_lines[i] : 0;
            return r;
        }
    }

    // 布谷接盘（play: brick）：与多键折叠互斥；每个音符都必须带合法横向坐标 x 头/尾
    if (out.play_brick) {
        if (out.fold_defense) {
            r.ok = false;
            r.msg = "play: brick 不能与 fold_style: defense 同时出现（布谷接盘与布谷御环互斥）";
            r.line = 0;
            return r;
        }
        if (out.fold_keys >= 1 && out.fold_keys < kLaneCount) {
            r.ok = false;
            r.msg = "play: brick 不能与 fold: 1..6 同时出现（布谷接盘与折叠谱互斥）";
            r.line = 0;
            return r;
        }
        if (out.fold_horizontal) {
            r.ok = false;
            r.msg = "play: brick 不能与 fold_style: horizontal 同时出现";
            r.line = 0;
            return r;
        }
        if (out.fold_stage) {
            r.ok = false;
            r.msg = "play: brick 不能与 fold_style: stage 同时出现";
            r.line = 0;
            return r;
        }
        for (size_t i = 0; i < out.notes.size(); ++i) {
            if (!note_has_x(out.notes[i])) {
                r.ok = false;
                r.msg = "布谷接盘谱的每个音符都需要 x头/x尾（0..1000 整数）";
                r.line = i < note_lines.size() ? note_lines[i] : 0;
                return r;
            }
        }
    }

    // 布谷御环（fold_style: defense）：只能与 fold: 4 搭配；每个音符必须带合法 x（圆周角度 0..1000），
    // 与布谷接盘 / 布谷传说 / 布谷快跑互斥；单声部不重叠（沿用布谷传说口径，长音沿弧推进期间不叠加）。
    if (out.fold_defense) {
        if (out.fold_keys != 4) {
            r.ok = false;
            r.msg = "fold_style: defense 只能与 fold: 4 搭配（布谷御环）";
            r.line = 0;
            return r;
        }
        if (out.fold_horizontal) {
            r.ok = false;
            r.msg = "fold_style: defense 不能与 fold_style: horizontal 同时出现";
            r.line = 0;
            return r;
        }
        if (out.fold_stage) {
            r.ok = false;
            r.msg = "fold_style: defense 不能与 fold_style: stage 同时出现";
            r.line = 0;
            return r;
        }
        for (size_t i = 0; i < out.notes.size(); ++i) {
            Note& n = out.notes[i];
            if (!note_has_x(n)) {
                r.ok = false;
                r.msg = "布谷御环谱的每个音符都需要 x头/x尾（0..1000 整数，圆周角度）";
                r.line = i < note_lines.size() ? note_lines[i] : 0;
                return r;
            }
            // 布谷御环无显示轨 / 合并长按概念：统一归一，避免残留字段遮蔽后续转换或跟弹
            n.view = -1;
            n.merge_group = -1;
        }
        std::vector<Note> sorted = out.notes;
        std::stable_sort(sorted.begin(), sorted.end(),
                         [](const Note& a, const Note& b) { return a.at < b.at; });
        for (size_t i = 0; i + 1 < sorted.size(); ++i) {
            if (sorted[i + 1].at < sorted[i].at + sorted[i].hold) {
                r.ok = false;
                r.msg = "布谷御环谱只支持单声部不重叠：第 " + std::to_string(i + 1) +
                        " 个音符与下一个重叠或同时开始";
                r.line = 0;
                return r;
            }
        }
    }

    // 布谷快跑仅适用于 fold: 2；其它键数无横向布局含义，视为错误而非静默忽略
    if (out.fold_horizontal && out.fold_keys != 2) {
        r.ok = false;
        r.msg = "fold_style: horizontal 只能与 fold: 2 搭配（布谷快跑）";
        r.line = 0;
        return r;
    }

    // 布谷传说仅适用于 fold: 3；每个音必须写明来向 view（1=左 / 2=上 / 3=右），
    // 不支持合并长按，且必须是单声部不重叠谱面。
    if (out.fold_stage) {
        if (out.fold_keys != 3) {
            r.ok = false;
            r.msg = "fold_style: stage 只能与 fold: 3 搭配（布谷传说）";
            r.line = 0;
            return r;
        }
        for (size_t i = 0; i < out.notes.size(); ++i) {
            const Note& n = out.notes[i];
            if (n.view < 0) {
                r.ok = false;
                r.msg = "布谷传说谱的每个音符都必须写明来向（事件行第 4 段：1=左 2=上 3=右）";
                r.line = i < note_lines.size() ? note_lines[i] : 0;
                return r;
            }
            if (n.view >= 3) {
                r.ok = false;
                r.msg = "布谷传说谱的来向必须在 1..3 之间（第一/二/三轨：左 / 上 / 右）";
                r.line = i < note_lines.size() ? note_lines[i] : 0;
                return r;
            }
            if (n.merge_group >= 0) {
                r.ok = false;
                r.msg = "布谷传说谱不支持合并长按（事件行第 5 段需为 -1）";
                r.line = i < note_lines.size() ? note_lines[i] : 0;
                return r;
            }
        }
        std::vector<Note> sorted = out.notes;
        std::stable_sort(sorted.begin(), sorted.end(),
                         [](const Note& a, const Note& b) { return a.at < b.at; });
        for (size_t i = 0; i + 1 < sorted.size(); ++i) {
            if (sorted[i + 1].at < sorted[i].at + sorted[i].hold) {
                r.ok = false;
                r.msg = "布谷传说谱只支持单声部不重叠：第 " + std::to_string(i + 1) +
                        " 个音符与下一个重叠或同时开始";
                r.line = 0;
                return r;
            }
        }
    }

    // 折叠谱显示轨合法范围：view（缺省按 lane 回退）必须落在 0..fold_keys-1。
    // 跟弹层只监听 fold_keys 个物理键，越界显示轨永远无法命中且绘制会跑出轨道。
    // 布谷御环不使用折叠显示轨（view 已归一为 -1），跳过此检查。
    if (!out.fold_defense && out.fold_keys >= 1 && out.fold_keys < kLaneCount) {
        for (size_t i = 0; i < out.notes.size(); ++i) {
            const int disp = note_view(out.notes[i]);
            if (disp < 0 || disp >= out.fold_keys) {
                r.ok = false;
                r.msg = "折叠谱（fold: " + std::to_string(out.fold_keys) +
                        "）的显示轨必须在 1.." + std::to_string(out.fold_keys) +
                        " 之间（事件行第 4 段；未写时按音级回退）";
                r.line = i < note_lines.size() ? note_lines[i] : 0;
                return r;
            }
        }
    } else if (!out.play_brick && out.fold_keys == kLaneCount) {
        // 普通 7 键谱（含显式 fold: 7）不支持显示轨与合并长按：事件行第 4/5 段即使出现也忽略，
        // 统一把 view / merge_group 归一为 -1（显示轨回退 lane，音符保持独立）。
        // 这样旧版写出的残留 view 或普通谱合并组不会遮蔽改键位 / 影响跟弹。
        for (Note& n : out.notes) {
            n.view = -1;
            n.merge_group = -1;
        }
    }

    if (out.notes.empty()) {
        r.ok = false;
        r.msg = "谱面里没有任何音符";
        r.line = 0;
        return r;
    }
    // 时间轴上界：事件行 / 网格行已逐行校验单项，这里再按音符统一兜底一次（排序前，行号准确）
    if (const size_t ov = chart_time_overflow_index(out); ov < out.notes.size()) {
        r.ok = false;
        r.msg = "第 " + std::to_string(ov + 1) +
                " 个音符的结束时刻（时刻 + 按下时长）超过 10 小时上限";
        r.line = ov < note_lines.size() ? note_lines[ov] : 0;
        return r;
    }
    out.sort_notes();
    notes_round_ms(out.notes);   // 载入/导入的谱面时值统一到整毫秒
    // 取整可能把 at / hold 各向上取 0.5ms，使恰好贴边的结束时刻越过上限：按最终值复检一次
    if (chart_time_overflow_index(out) < out.notes.size()) {
        r.ok = false;
        r.msg = "音符结束时刻（时刻 + 按下时长）超过 10 小时上限";
        r.line = 0;
        return r;
    }
    return r;
}

size_t chart_time_overflow_index(const Chart& c) {
    for (size_t i = 0; i < c.notes.size(); ++i)
        if (!note_time_in_range(c.notes[i])) return i;
    return c.notes.size();
}

// ---------------------------------------------------------------- 序列化

namespace {

std::string fmt_double(double v, int max_dec) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.*f", max_dec, v);
    std::string s(buf);
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    return s;
}

std::string ms_str(int64_t us) {
    const double ms = static_cast<double>(us) / 1000.0;
    return fmt_double(ms, 3);
}

std::string write_header(const Chart& c) {
    std::string s;
    for (const std::string& l : c.preamble) {
        s += l;
        s += '\n';
    }
    if (!c.preamble.empty()) s += '\n';
    s += "title: " + c.title + "\n";
    s += "bpm: " + fmt_double(c.bpm, 3) + "\n";
    s += "step: " + std::to_string(c.step) + "\n";
    s += "lead: " + ms_str(c.lead_us) + "ms\n";
    if (c.instrument == Instrument::Guitar) s += "instrument: guitar\n";   // 缺省竖笛不写
    if (c.difficulty >= 0 && c.difficulty <= 5)
        s += "difficulty: " + std::to_string(c.difficulty) + "\n";   // 显式 0 也写，覆盖旧注释
    if (c.play_brick) s += "play: brick\n";
    if (c.fold_keys >= 1 && c.fold_keys < kLaneCount)
        s += "fold: " + std::to_string(c.fold_keys) + "\n";
    if (c.fold_keys == 2 && c.fold_horizontal) s += "fold_style: horizontal\n";
    if (c.fold_keys == 3 && c.fold_stage) s += "fold_style: stage\n";
    if (c.fold_keys == 4 && c.fold_defense) s += "fold_style: defense\n";
    if (c.multi_tempo) s += "tempo: multi\n";
    for (const std::string& l : c.meta_extra) {
        s += l;
        s += '\n';
    }
    return s;
}

std::string write_event(const Chart& c) {
    std::string s = write_header(c);
    s += "mode: event\n\n";
    const bool folded = c.fold_keys >= 1 && c.fold_keys < kLaneCount;
    for (const Note& n : c.notes) {
        s += "@";
        s += ms_str(n.at);
        s += " ";
        s += std::to_string(n.lane + 1);
        s += " ";
        s += ms_str(n.hold);
        if (c.play_brick || c.fold_defense) {
            // 布谷接盘 / 布谷御环：写 x头；x尾与 x头相同（短音 / 竖直长条 / 同角度长音）时省略
            s += " ";
            s += std::to_string(n.x_head);
            if (n.x_tail != n.x_head) {
                s += " ";
                s += std::to_string(n.x_tail);
            }
        } else if (folded) {
            // 仅折叠谱写 view(1..N) 与 merge_group(-1 表示未合并)；普通 7 键谱只写前三段
            s += " ";
            s += std::to_string((n.view >= 0 ? n.view : n.lane) + 1);
            s += " ";
            s += std::to_string(n.merge_group >= 0 ? n.merge_group : -1);
        }
        s += '\n';
    }
    return s;
}

// 网格写法的容差与格数上限，与解析器规则保持一致（`~` 表示按住 2..16 格，单音固定 200ms）。
// 容差要求严格小于 1ms：谱面时值已取整到整毫秒，1ms 正好是相邻毫秒的分界，
// 允许“等于 1ms”会把单音/长音的时长与格数在写回时静默改掉。
constexpr int64_t kGridFitTolUs = 1000;
constexpr int     kGridMaxSlots = 16;

struct GridFit {
    int64_t idx = 0;       // 起始格号 round(at / grid)
    int     slots = 0;     // 占用格数：单音 1；按住 2..16
    bool    tap = false;   // 单音（hold ≈ kTapHoldUs）
    int64_t err_at = 0;    // at 与最近网格的偏差（us）
    int64_t err_hold = 0;  // hold 与所写时值的偏差（us）
    bool    ok = false;    // 能落在容差内用网格写法表达
};

// chart_fits_grid 与 write_grid 共用同一分类，保证“判定能落网格 ⇔ 写回不改时长/格数”。
GridFit fit_note_to_grid(const Note& n, double grid) {
    GridFit f;
    if (grid < 1.0) return f;
    if (n.lane < 0 || n.lane >= kLaneCount || n.at < 0 || n.hold <= 0) return f;
    const double t = static_cast<double>(n.at) / grid;
    const double ti = std::floor(t + 0.5);
    f.idx = static_cast<int64_t>(ti);
    f.err_at = static_cast<int64_t>(std::llround(std::fabs(t - ti) * grid));
    const int64_t tap_err = n.hold >= kTapHoldUs ? n.hold - kTapHoldUs : kTapHoldUs - n.hold;
    if (tap_err < kGridFitTolUs) {
        f.tap = true;
        f.slots = 1;
        f.err_hold = tap_err;
    } else {
        const double h = static_cast<double>(n.hold) / grid;
        const double hi = std::floor(h + 0.5);
        // 按住至少占 2 格：占 1 格的长音与超过 16 格的超长音，网格写法都表达不了
        if (hi < 2.0 || hi > static_cast<double>(kGridMaxSlots)) return f;
        f.slots = static_cast<int>(hi);
        f.err_hold = static_cast<int64_t>(std::llround(std::fabs(h - hi) * grid));
    }
    f.ok = f.err_at < kGridFitTolUs && f.err_hold < kGridFitTolUs;
    return f;
}

std::string write_grid(const Chart& c) {
    std::string s = write_header(c);
    s += '\n';

    const double grid = c.grid_us();
    int64_t idx = 0;          // 当前网格位置
    int line_grids = 0;       // 本行已写多少格
    std::string line;

    auto flush = [&]() {
        while (!line.empty() && line.back() == ' ') line.pop_back();
        if (!line.empty()) {
            s += line;
            s += '\n';
            line.clear();
            line_grids = 0;
        }
    };
    // 按"格"计行宽而不是按 token：长音跨越行尾时不会把节奏挤乱
    auto put = [&](const std::string& tok, int grids) {
        line += tok;
        line += ' ';
        line_grids += grids;
    };

    for (const Note& n : c.notes) {
        const GridFit f = fit_note_to_grid(n, grid);
        const int64_t target = f.idx;
        while (idx < target) {
            if (line_grids >= 8) flush();
            put("0", 1);
            ++idx;
        }
        if (line_grids >= 8) flush();
        const std::string head(1, static_cast<char>('1' + n.lane));
        if (f.ok && f.tap) {
            put(head, 1);
            ++idx;
        } else if (f.ok) {
            // 两格写 "5~"，多格写 "5~k"——和手写习惯一致
            put(f.slots == 2 ? head + "~" : head + "~" + std::to_string(f.slots), f.slots);
            idx += f.slots;
        } else {
            // 不可达：chart_serialize() 只在 chart_fits_grid() 通过时才走网格写法，
            // 此时每个音符都满足 fit_note_to_grid().ok（不提供近似网格拟合）。
            assert(false && "write_grid: chart_fits_grid() invariant violated");
        }
    }
    flush();
    return s;
}

} // namespace

bool chart_fits_grid(const Chart& c, int64_t* worst_err_us) {
    const double grid = c.grid_us();
    int64_t worst = 0;
    bool ok = grid >= 1.0;
    for (size_t i = 0; ok && i < c.notes.size(); ++i) {
        const Note& n = c.notes[i];
        // notes 需按 at 升序：网格写法按顺序占格，才能保证写回后顺序与时刻一致
        if (i > 0 && n.at < c.notes[i - 1].at) {
            ok = false;
            break;
        }
        const GridFit f = fit_note_to_grid(n, grid);
        if (!f.ok) {
            ok = false;
            break;
        }
        if (f.err_at > worst) worst = f.err_at;
        if (!f.tap && f.err_hold > worst) worst = f.err_hold;
        // 不允许重叠（同刻 / 跨音在网格写法里无法表达为并行占格）
        if (i + 1 < c.notes.size() && c.gap_us(i) < 0) {
            ok = false;
            break;
        }
    }
    if (worst_err_us) *worst_err_us = worst;
    return ok;
}

int64_t chart_quantize_to_grid(Chart& chart, int step, int64_t tol_us) {
    if (chart.notes.empty()) return -1;
    if (chart.multi_tempo) return -1;   // 多段变速谱只有一个首段 BPM，不能按单一网格吸附
    if (step != 4 && step != 8 && step != 16 && step != 32) return -1;
    Chart tmp = chart;   // 先改副本：量化失败（超容差或量化后重叠）时原谱保持不变
    tmp.step = step;
    const double grid = tmp.grid_us();
    if (grid < 500.0) return -1;

    int64_t worst = 0;
    for (Note& n : tmp.notes) {
        const double idx = static_cast<double>(n.at) / grid;
        const double snapped = std::floor(idx + 0.5);
        const int64_t err = static_cast<int64_t>(std::llround(std::fabs(idx - snapped) * grid));
        if (err > tol_us) return -1;             // 有音离网格太远，拒绝量化
        if (err > worst) worst = err;
        n.at = static_cast<int64_t>(std::llround(snapped * grid));
        // 时长：单音保留默认值，长音吸附到整格
        if (n.hold > kLongHoldUs) {
            double hs = static_cast<double>(n.hold) / grid;
            hs = std::floor(hs + 0.5);
            if (hs < 1.0) hs = 1.0;
            n.hold = static_cast<int64_t>(std::llround(hs * grid));
        }
    }
    tmp.sort_notes();
    // 量化后不允许出现重叠：两音吸入同一格 / 长音吸附后盖住下一音都视为失败
    for (size_t i = 0; i + 1 < tmp.notes.size(); ++i) {
        if (tmp.notes[i].at + tmp.notes[i].hold > tmp.notes[i + 1].at) return -1;
    }
    notes_round_ms(tmp.notes);   // 网格非整毫秒（如 1/8 @135BPM）时取整到整毫秒
    // 取整可能顺延起始 / 裁短时长而离开网格：按最终结果决定写盘格式（与 chart_serialize
    // 共用 chart_fits_grid），并把取整后的真实残差计入返回的最大偏差。
    int64_t fit_err = 0;
    const bool fits = chart_fits_grid(tmp, &fit_err);
    tmp.event_mode = !fits;
    chart = tmp;
    return std::max(worst, fit_err);
}

bool chart_uses_event_format(const Chart& c) {
    // 折叠谱（或带 view / 合并组的谱；仅折叠谱拥有这两个字段）必须走事件格式，网格格式表达不了。
    if (c.play_brick || c.fold_defense || c.event_mode || (c.fold_keys >= 1 && c.fold_keys < kLaneCount)) return true;
    return !chart_fits_grid(c, nullptr);
}

std::string chart_serialize(const Chart& c) {
    return chart_uses_event_format(c) ? write_event(c) : write_grid(c);
}

} // namespace xg

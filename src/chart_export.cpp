// chart_export.cpp —— .xbgd 逆向导出 MIDI（SMF Format 0）与 bugu-tunes 兼容 JSON
//
// 设计要点：
// - 不依赖第三方库；MIDI 自写 SMF 编码，JSON 自写转义与排版；
// - MIDI：C4 白键（A..L → 60 62 64 65 67 69 71，与预览音频 / 导入映射同一音域），
//   480 ticks/拍，同轨同音重叠截到下一音前；
// - JSON：bpm 必须为整数（bugu-tunes 只接受整数）；逐拍选择最小格数 L（1/2/3/4/6/8/12/16/24/32）
//   使所有音符起止点吸附误差 ≤ 12ms，超出容差取误差最小的 L 并记录；
// - JSON 为单声部：同时开始或量化后同格 → 整份拒绝并定位到音符；越过下一音的长音截到下一音前；
// - 网格谱（!event_mode）的 200ms 固定单音按占 1 格还原为音乐时值，事件谱保留真实时值。
#include "chart_export.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <utility>

namespace xg {
namespace {

constexpr int kMidiDiv = 480;
constexpr int kMidiVel = 96;
constexpr int kMidiRecorderProgram = 74;   // GM Recorder（与 bugu-tunes 一致）
// C4 白键：A S D F J K L → C4 D4 E4 F4 G4 A4 B4
constexpr int kMidiPitch[7] = {60, 62, 64, 65, 67, 69, 71};
constexpr char kLaneKeys[7] = {'A', 'S', 'D', 'F', 'J', 'K', 'L'};

// JSON 节拍网格候选（按从小到大尝试）与吸附容差
constexpr int kCand[] = {1, 2, 3, 4, 6, 8, 12, 16, 24, 32};
constexpr double kTolMs = 12.0;

std::string trim_ascii(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && static_cast<unsigned char>(s[a]) <= 0x20) ++a;
    while (b > a && static_cast<unsigned char>(s[b - 1]) <= 0x20) --b;
    return s.substr(a, b - a);
}

std::string single_line(const std::string& s) {
    std::string r;
    r.reserve(s.size());
    for (char ch : s) {
        if (ch == '\r' || ch == '\n' || ch == '\t') r.push_back(' ');
        else r.push_back(ch);
    }
    return trim_ascii(r);
}

std::string fmt_ms(int64_t us) {
    char buf[32];
    const double ms = static_cast<double>(us) / 1000.0;
    if (std::fabs(ms - std::round(ms)) < 0.05) std::snprintf(buf, sizeof(buf), "%.0f", ms);
    else std::snprintf(buf, sizeof(buf), "%.1f", ms);
    return buf;
}

std::string fmt_double(double v) {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%.3f", v);
    std::string s(buf);
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

std::string note_desc(int index1, const Note& n) {
    return "第 " + std::to_string(index1) + " 个音符（" + std::string(1, kLaneKeys[n.lane]) +
           " 键 · " + fmt_ms(n.at) + " ms）";
}

void put_be16(std::string& s, unsigned v) {
    s.push_back(static_cast<char>((v >> 8) & 0xFF));
    s.push_back(static_cast<char>(v & 0xFF));
}

void put_be32(std::string& s, uint32_t v) {
    s.push_back(static_cast<char>((v >> 24) & 0xFF));
    s.push_back(static_cast<char>((v >> 16) & 0xFF));
    s.push_back(static_cast<char>((v >> 8) & 0xFF));
    s.push_back(static_cast<char>(v & 0xFF));
}

void put_vlq(std::string& s, uint64_t v) {
    unsigned char buf[10];
    int n = 0;
    buf[n++] = static_cast<unsigned char>(v & 0x7F);
    v >>= 7;
    while (v) {
        buf[n++] = static_cast<unsigned char>((v & 0x7F) | 0x80);
        v >>= 7;
    }
    for (int i = n - 1; i >= 0; --i) s.push_back(static_cast<char>(buf[i]));
}

// ---------------------------------------------------------------- JSON 字符串转义

std::string json_quote(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 8);
    o.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"':  o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\b': o += "\\b"; break;
            case '\f': o += "\\f"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    o += buf;
                } else {
                    o.push_back(static_cast<char>(c));
                }
        }
    }
    o.push_back('"');
    return o;
}

} // namespace

// ================================================================ MIDI 导出

ChartExportResult chart_export_midi_bytes(const Chart& c, const ExportMeta& meta, std::string& out) {
    out.clear();
    ChartExportResult r;
    auto fail = [&](const char* code, const std::string& msg) {
        r.ok = false;
        r.code = code;
        r.msg = msg;
        r.bytes = 0;
        out.clear();
        return r;
    };

    r.notes = static_cast<int>(c.notes.size());
    if (c.notes.empty()) return fail("E_EMPTY", "谱面里没有音符，无法导出 MIDI");
    const double bpm = c.bpm;
    if (!std::isfinite(bpm) || bpm < 20.0 || bpm > 400.0)
        return fail("E_BPM", "BPM 超出 20–400，无法导出 MIDI");
    for (size_t i = 0; i < c.notes.size(); ++i) {
        const int lane = c.notes[i].lane;
        if (lane < 0 || lane >= kLaneCount)
            return fail("E_LANE", "第 " + std::to_string(i + 1) + " 个音符的音级不在 1..7 范围内");
        if (!note_time_in_range(c.notes[i]))
            return fail("E_TIME", "第 " + std::to_string(i + 1) +
                                      " 个音符的时刻或时值超出有效范围（不能为负，且结束时刻不超过 10 小时上限）");
    }

    std::vector<Note> notes = c.notes;
    std::stable_sort(notes.begin(), notes.end(), [](const Note& a, const Note& b) {
        return a.at < b.at;
    });
    r.notes = static_cast<int>(notes.size());

    const long double ticks_per_us =
        static_cast<long double>(bpm) * static_cast<long double>(kMidiDiv) / 60000000.0L;
    auto tick_of = [&](int64_t us) -> int64_t {
        long double t = static_cast<long double>(us) * ticks_per_us;
        if (t < 0) t = 0;
        return static_cast<int64_t>(std::llround(t));
    };

    std::vector<int64_t> starts(notes.size(), 0), ends(notes.size(), 0);
    int64_t last_idx[7] = {-1, -1, -1, -1, -1, -1, -1};
    for (size_t i = 0; i < notes.size(); ++i) {
        const int lane = notes[i].lane;
        const int64_t st = tick_of(notes[i].at);
        int64_t en = tick_of(notes[i].at + std::max<int64_t>(notes[i].hold, 0));
        if (en <= st) en = st + 1;
        if (last_idx[lane] >= 0) {
            const int prev = static_cast<int>(last_idx[lane]);
            if (st <= starts[static_cast<size_t>(prev)]) {
                // 同轨同时开始：MIDI 同音高无法区分，且谱面里同一键也不应同时出现两次
                return fail("E_CHORD", "同一轨道出现同时开始的音符：" +
                                           note_desc(prev + 1, notes[static_cast<size_t>(prev)]) +
                                           " 与 " + note_desc(static_cast<int>(i) + 1, notes[i]) +
                                           "；请先错开或合并后再导出 MIDI");
            }
            if (ends[static_cast<size_t>(prev)] > st) {
                // 同音高重叠：后音到来时截断前音，避免被 MIDI 导入合并成长音
                ends[static_cast<size_t>(prev)] = std::max(starts[static_cast<size_t>(prev)] + 1, st);
            }
        }
        starts[i] = st;
        ends[i] = en;
        last_idx[lane] = static_cast<int64_t>(i);
    }

    struct Ev {
        int64_t tick = 0;
        int     order = 0;   // 0 = note off，1 = note on（同 tick 先关后开，避免同音连奏被吞）
        int     pitch = 0;
        bool    on = false;
    };
    std::vector<Ev> evs;
    evs.reserve(notes.size() * 2);
    for (size_t i = 0; i < notes.size(); ++i) {
        const int pitch = kMidiPitch[notes[i].lane];
        evs.push_back(Ev{ends[i], 0, pitch, false});
        evs.push_back(Ev{starts[i], 1, pitch, true});
    }
    std::sort(evs.begin(), evs.end(), [](const Ev& a, const Ev& b) {
        if (a.tick != b.tick) return a.tick < b.tick;
        return a.order < b.order;
    });

    // FF 03 轨名
    std::string title = single_line(meta.title.empty() ? c.title : meta.title);
    // 4GB 上限先按事件数估算：每事件最坏 4 字节 VLQ 冗余 + 3 字节消息；
    // 提前拒绝，避免构造巨型 trk 后才失败（保留尾部精确校验）。
    const unsigned long long worst =
        16ull + static_cast<unsigned long long>(title.size()) + 4ull +
        static_cast<unsigned long long>(evs.size()) * 7ull + 4ull;
    if (worst > 0xFFFFFFFFull)
        return fail("E_RANGE", "MIDI 轨道数据超过 4GB 上限，无法导出");
    std::string trk;
    trk.reserve(static_cast<size_t>(worst));
    if (!title.empty()) {
        trk.push_back('\0');
        trk.push_back(static_cast<char>(0xFF));
        trk.push_back(0x03);
        put_vlq(trk, title.size());
        trk += title;
    }

    // FF 51 速度（微秒/拍）
    long long tempo = static_cast<long long>(std::llround(60000000.0 / bpm));
    if (tempo < 1) tempo = 1;
    if (tempo > 0xFFFFFF) tempo = 0xFFFFFF;
    trk.push_back('\0');
    trk.push_back(static_cast<char>(0xFF));
    trk.push_back(0x51);
    trk.push_back(0x03);
    trk.push_back(static_cast<char>((tempo >> 16) & 0xFF));
    trk.push_back(static_cast<char>((tempo >> 8) & 0xFF));
    trk.push_back(static_cast<char>(tempo & 0xFF));

    // C0 74：GM Recorder 音色（通道 0）
    trk.push_back('\0');
    trk.push_back(static_cast<char>(0xC0));
    trk.push_back(static_cast<char>(kMidiRecorderProgram));

    int64_t prev_tick = 0;
    for (const Ev& e : evs) {
        const int64_t delta = e.tick - prev_tick;
        put_vlq(trk, static_cast<uint64_t>(std::max<int64_t>(0, delta)));
        prev_tick = e.tick;
        if (e.on) {
            trk.push_back(static_cast<char>(0x90));
            trk.push_back(static_cast<char>(e.pitch));
            trk.push_back(static_cast<char>(kMidiVel));
        } else {
            trk.push_back(static_cast<char>(0x80));
            trk.push_back(static_cast<char>(e.pitch));
            trk.push_back(0x00);
        }
    }
    // FF 2F 00
    trk.push_back('\0');
    trk.push_back(static_cast<char>(0xFF));
    trk.push_back(0x2F);
    trk.push_back(0x00);

    if (trk.size() > 0xFFFFFFFFull)
        return fail("E_RANGE", "MIDI 轨道数据超过 4GB 上限，无法导出");
    out.reserve(14 + 8 + trk.size());
    out += "MThd";
    put_be32(out, 6);
    put_be16(out, 0);          // Format 0：单轨
    put_be16(out, 1);          // 1 个 MTrk
    put_be16(out, kMidiDiv);   // 480 ticks / 拍
    out += "MTrk";
    put_be32(out, static_cast<uint32_t>(trk.size()));
    out += trk;

    r.ok = true;
    r.multi_tempo_downgraded = c.multi_tempo;
    r.bpm = static_cast<int>(std::llround(bpm));
    r.bytes = out.size();
    return r;
}

// ================================================================ JSON 导出

ChartExportResult chart_export_json_bytes(const Chart& c, const ExportMeta& meta, std::string& out) {
    out.clear();
    ChartExportResult r;
    auto fail = [&](const char* code, const std::string& msg) {
        r.ok = false;
        r.code = code;
        r.msg = msg;
        r.bytes = 0;
        out.clear();
        return r;
    };

    r.notes = static_cast<int>(c.notes.size());
    if (c.notes.empty()) return fail("E_EMPTY", "谱面里没有音符，无法导出 JSON");
    if (c.multi_tempo)
        return fail("E_TEMPO",
                    "多段变速谱（tempo: multi）的 BPM 只记录首段，按单一 BPM 量化成 JSON 会错位，"
                    "无法导出 JSON；请改用 MIDI 导出（会按首段 BPM 输出单速），或先把全曲速度统一");
    const double bpm_d = c.bpm;
    if (!std::isfinite(bpm_d) || bpm_d < 20.0 || bpm_d > 400.0)
        return fail("E_BPM", "BPM 超出 20–400，无法导出 JSON");
    const int bpm = static_cast<int>(std::llround(bpm_d));
    if (std::fabs(bpm_d - static_cast<double>(bpm)) > 0.0005) {
        return fail("E_BPM",
                    "JSON 谱面的 bpm 只能是整数（bugu-tunes 规定），当前谱面为 " +
                        fmt_double(bpm_d) + "；请先在编辑页把 BPM 改为整数，或改用 MIDI 导出");
    }
    r.bpm = bpm;

    std::vector<Note> notes = c.notes;
    for (size_t i = 0; i < notes.size(); ++i) {
        if (notes[i].lane < 0 || notes[i].lane >= kLaneCount)
            return fail("E_LANE", "第 " + std::to_string(i + 1) + " 个音符的音级不在 1..7 范围内");
        if (!note_time_in_range(notes[i]))
            return fail("E_TIME", "第 " + std::to_string(i + 1) +
                                      " 个音符的时刻或时值超出有效范围（不能为负，且结束时刻不超过 10 小时上限）");
    }
    std::stable_sort(notes.begin(), notes.end(), [](const Note& a, const Note& b) {
        return a.at < b.at;
    });
    const int n = static_cast<int>(notes.size());

    const long double beat_us = 60000000.0L / static_cast<long double>(bpm);
    const double beat_ms = 60000.0 / static_cast<double>(bpm);
    const long double grid_us =
        240000000.0L / (static_cast<long double>(bpm) * static_cast<long double>(c.step > 0 ? c.step : 8));

    // ---- 起始 / 结束（拍），处理单声部截断与同时开始 ----
    std::vector<long double> starts(static_cast<size_t>(n)), ends(static_cast<size_t>(n));
    constexpr int64_t kChordEpsUs = 1;   // 同毫秒开始 = 同时按下（谱面时值为整毫秒）
    for (int i = 0; i < n; ++i) {
        const Note& nt = notes[static_cast<size_t>(i)];
        int64_t hold = nt.hold;
        // 网格谱的单音是固定 200ms 的按键时长，占 1 格；还原成音乐时值（一格）
        if (!c.event_mode && std::llabs(hold - kTapHoldUs) <= 1000) {
            hold = static_cast<int64_t>(std::llround(grid_us));
        }
        if (i + 1 < n) {
            const int64_t gap = notes[static_cast<size_t>(i + 1)].at - nt.at;
            if (gap <= kChordEpsUs) {
                return fail("E_CHORD",
                            "JSON 谱面是单声部格式（按键依次发声），无法表示同时按下的音符：" +
                                note_desc(i + 1, nt) + " 与 " +
                                note_desc(i + 2, notes[static_cast<size_t>(i + 1)]) +
                                " 同一时刻开始。请改用 MIDI 导出，或在编辑页把它们错开后重试");
            }
            if (nt.at + hold > notes[static_cast<size_t>(i + 1)].at) {
                const int64_t cut = nt.at + hold - notes[static_cast<size_t>(i + 1)].at;
                if (cut > 2000) ++r.truncated_holds;
                hold = gap;
            }
        }
        if (hold < 1000) hold = 1000;   // 最短 1ms，避免零长度音
        starts[static_cast<size_t>(i)] = static_cast<long double>(nt.at) / beat_us;
        ends[static_cast<size_t>(i)] = static_cast<long double>(nt.at + hold) / beat_us;
    }

    // ---- 总拍数（向上取整到拍；末尾多余空拍后面会裁掉）----
    long double max_end = 0.0L;
    for (long double e : ends)
        if (e > max_end) max_end = e;
    long double ceil_end = std::ceil(max_end - 1e-9L);
    if (ceil_end < 1.0L) ceil_end = 1.0L;
    // ceil_end == 200000 时 total_beats 会是 200001，必然在裁尾前的拍数上限失败，
    // 这里提前拒绝，避免先分配一批结构再失败。
    if (ceil_end >= 200000.0L)
        return fail("E_GRID", "谱面拍数过多（超过 200000 拍），无法导出 JSON");
    // 多留 1 拍缓冲：末音起点若吸附到曲末拍线，仍能在缓冲拍落下；
    // 否则会得到 qs == S、qe == S+1，填格循环一次不执行而静默丢掉末音。
    int total_beats = static_cast<int>(ceil_end) + 1;

    // ---- 每拍边界约束（拍内小数位置）----
    std::vector<std::vector<double>> fracs(static_cast<size_t>(total_beats));
    auto add_boundary = [&](long double p) {
        if (p <= 0.0L || p >= static_cast<long double>(total_beats)) return;
        long double b = std::floor(p);
        long double f = p - b;
        if (f < 1e-9L || 1.0L - f < 1e-9L) return;   // 恰好落在拍线：不约束格数
        fracs[static_cast<size_t>(b)].push_back(static_cast<double>(f));
    };
    for (int i = 0; i < n; ++i) {
        add_boundary(starts[static_cast<size_t>(i)]);
        add_boundary(ends[static_cast<size_t>(i)]);
    }

    // ---- 逐拍选最小 L，使所有边界吸附误差 ≤ kTolMs ----
    std::vector<int> L(static_cast<size_t>(total_beats), 1);
    for (int b = 0; b < total_beats; ++b) {
        const std::vector<double>& fs = fracs[static_cast<size_t>(b)];
        if (fs.empty()) {
            L[static_cast<size_t>(b)] = 1;
            continue;
        }
        int chosen = 1;
        double chosen_err = 0.0;
        bool found = false;
        double fb_err = std::numeric_limits<double>::max();
        int fb_l = 1;
        for (int cand : kCand) {
            double max_err_beat = 0.0;
            for (double f : fs) {
                const long long k = std::llround(f * cand);
                const double e = std::fabs(f - static_cast<double>(k) / static_cast<double>(cand));
                if (e > max_err_beat) max_err_beat = e;
            }
            const double err_ms = max_err_beat * beat_ms;
            if (err_ms < fb_err - 1e-12) {
                fb_err = err_ms;
                fb_l = cand;
            }
            if (err_ms <= kTolMs) {
                chosen = cand;
                chosen_err = err_ms;
                found = true;
                break;
            }
        }
        if (!found) {
            chosen = fb_l;
            chosen_err = fb_err;
            ++r.fallback_beats;
        }
        L[static_cast<size_t>(b)] = chosen;
        if (chosen_err > r.max_shift_ms) r.max_shift_ms = chosen_err;
    }

    std::vector<int> prefix(static_cast<size_t>(total_beats) + 1, 0);
    for (int b = 0; b < total_beats; ++b)
        prefix[static_cast<size_t>(b) + 1] = prefix[static_cast<size_t>(b)] + L[static_cast<size_t>(b)];
    const int S = prefix[static_cast<size_t>(total_beats)];

    auto q_of = [&](long double p) -> int {
        if (p <= 0.0L) return 0;
        if (p >= static_cast<long double>(total_beats)) return S;
        const int b = static_cast<int>(std::floor(p));
        const long double f = p - static_cast<long double>(b);
        const int lb = L[static_cast<size_t>(b)];
        const long long k = std::llround(f * lb);
        if (k <= 0) return prefix[static_cast<size_t>(b)];
        if (k >= lb) return prefix[static_cast<size_t>(b) + 1];
        return prefix[static_cast<size_t>(b)] + static_cast<int>(k);
    };

    std::vector<int> qs(static_cast<size_t>(n)), qe(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        qs[static_cast<size_t>(i)] = q_of(starts[static_cast<size_t>(i)]);
        qe[static_cast<size_t>(i)] = q_of(ends[static_cast<size_t>(i)]);
    }

    // ---- 单声部约束：起点严格递增；长音不超过下一音；每个音至少 1 格 ----
    for (int i = 0; i < n; ++i) {
        if (i > 0 && qs[static_cast<size_t>(i)] <= qs[static_cast<size_t>(i - 1)]) {
            return fail("E_GRID",
                        "音符间距过小，按节拍网格量化后会落在同一格，无法写成单声部 JSON：" +
                            note_desc(i, notes[static_cast<size_t>(i - 1)]) + " 与 " +
                            note_desc(i + 1, notes[static_cast<size_t>(i)]) +
                            "。请改用 MIDI 导出，或调整这些音符的时值");
        }
        if (i + 1 < n) {
            const int next_start = qs[static_cast<size_t>(i + 1)];
            if (qe[static_cast<size_t>(i)] > next_start) qe[static_cast<size_t>(i)] = next_start;
            if (qe[static_cast<size_t>(i)] <= qs[static_cast<size_t>(i)]) {
                if (qs[static_cast<size_t>(i)] + 1 > next_start) {
                    return fail("E_GRID",
                                "音符间距过小，按节拍网格量化后无法保留两个音：" +
                                    note_desc(i + 1, notes[static_cast<size_t>(i)]) + " 与 " +
                                    note_desc(i + 2, notes[static_cast<size_t>(i + 1)]) +
                                    "。请改用 MIDI 导出，或调整这些音符的时值");
                }
                qe[static_cast<size_t>(i)] = qs[static_cast<size_t>(i)] + 1;
            }
        } else {
            if (qe[static_cast<size_t>(i)] > S) qe[static_cast<size_t>(i)] = S;
            if (qe[static_cast<size_t>(i)] <= qs[static_cast<size_t>(i)])
                qe[static_cast<size_t>(i)] = qs[static_cast<size_t>(i)] + 1;
        }
    }

    // ---- 兜底校验：每个音都必须落在 [0, S) 的格内 ----
    for (int i = 0; i < n; ++i) {
        const int a = qs[static_cast<size_t>(i)];
        const int b = qe[static_cast<size_t>(i)];
        if (a < 0 || a >= S || b <= a || b > S) {
            return fail("E_GRID",
                        "音符离曲末过近，按节拍网格量化后无法落入网格：" +
                            note_desc(i + 1, notes[static_cast<size_t>(i)]) +
                            "。请改用 MIDI 导出，或调整末音的时值");
        }
    }

    // ---- 填格：按键 / 延音 -  / 休止 0 ----
    std::vector<char> sym(static_cast<size_t>(S), '0');
    for (int i = 0; i < n; ++i) {
        const int a = qs[static_cast<size_t>(i)];
        const int b = qe[static_cast<size_t>(i)];
        for (int q = a; q < b && q < S; ++q) {
            sym[static_cast<size_t>(q)] = (q == a) ? kLaneKeys[notes[static_cast<size_t>(i)].lane] : '-';
        }
    }
    // 写完再核对一次：每个音的起点格都必须是它自己的按键字符，杜绝静默丢音
    for (int i = 0; i < n; ++i) {
        const int a = qs[static_cast<size_t>(i)];
        if (sym[static_cast<size_t>(a)] != kLaneKeys[notes[static_cast<size_t>(i)].lane]) {
            return fail("E_GRID",
                        "按节拍网格量化后音符无法完整写入（" +
                            note_desc(i + 1, notes[static_cast<size_t>(i)]) +
                            "）。请改用 MIDI 导出，或调整音符时值");
        }
    }

    // ---- 每拍生成记号 ----
    std::vector<std::string> toks;
    toks.reserve(static_cast<size_t>(total_beats));
    for (int b = 0; b < total_beats; ++b) {
        const int a = prefix[static_cast<size_t>(b)];
        const int e = prefix[static_cast<size_t>(b) + 1];
        const int lb = L[static_cast<size_t>(b)];
        std::string t;
        if (lb == 1) {
            t.push_back(sym[static_cast<size_t>(a)]);
        } else {
            const char* p = sym.data() + a;
            const size_t len = static_cast<size_t>(e - a);
            bool all_rest = true, all_hold = true;
            for (size_t k = 0; k < len; ++k) {
                if (p[k] != '0') all_rest = false;
                if (p[k] != '-') all_hold = false;
            }
            if (all_rest) {
                t = "0";
            } else if (all_hold) {
                t = "-";
            } else {
                bool single_hold = p[0] != '0' && p[0] != '-';
                for (size_t k = 1; k < len && single_hold; ++k)
                    if (p[k] != '-') single_hold = false;
                if (single_hold) {
                    t = std::string(1, p[0]);
                } else {
                    t.push_back('[');
                    t.append(p, len);
                    t.push_back(']');
                }
            }
        }
        toks.push_back(t);
    }
    // 裁掉末尾的空拍，再补齐到整小节（4 拍）；裁尾后检查有效拍数上限
    while (toks.size() > 1 && toks.back() == "0") toks.pop_back();
    if (toks.size() > 200000)
        return fail("E_GRID", "谱面拍数过多（超过 200000 拍），无法导出 JSON");
    while (toks.size() % 4 != 0) toks.push_back("0");
    const int bars = static_cast<int>(toks.size() / 4);
    r.beats = static_cast<int>(toks.size());
    r.bars = bars;

    // ---- sheet 文本：4 拍一小节，每行 4 小节 ----
    std::string sheet;
    for (int bar = 0; bar < bars; ++bar) {
        if (bar > 0 && bar % 4 == 0) sheet += "\n";
        for (int k = 0; k < 4; ++k) {
            if (k > 0) sheet += " ";
            sheet += toks[static_cast<size_t>(bar) * 4 + static_cast<size_t>(k)];
        }
        if ((bar + 1) % 4 == 0 || bar + 1 == bars) sheet += " |";
        else sheet += " | ";
    }

    // ---- 字段 ----
    std::string title = single_line(meta.title.empty() ? c.title : meta.title);
    if (title.empty()) title = "未命名";
    std::vector<std::pair<std::string, std::string>> fields;
    fields.emplace_back("title", json_quote(title));
    fields.emplace_back("bpm", std::to_string(bpm));
    fields.emplace_back("sheet", json_quote(sheet));

    const std::string inst = u8_lower(trim_ascii(meta.instrument));
    if (inst == "recorder" || inst == "guitar") fields.emplace_back("instrument", json_quote(inst));

    auto add_text = [&](const char* key, const std::string& raw) {
        const std::string v = trim_ascii(raw);
        if (!v.empty()) fields.emplace_back(key, json_quote(v));
    };
    add_text("subtitle", meta.subtitle);
    add_text("author", meta.author);
    add_text("notes", meta.notes);

    std::vector<std::string> tags;
    for (const std::string& raw : meta.tags) {
        const std::string t = trim_ascii(raw);
        if (t.empty()) continue;
        if (std::find(tags.begin(), tags.end(), t) != tags.end()) continue;
        tags.push_back(t);
    }
    if (!tags.empty()) {
        std::string arr = "[";
        for (size_t i = 0; i < tags.size(); ++i) {
            if (i > 0) arr += ", ";
            arr += json_quote(tags[i]);
        }
        arr += "]";
        fields.emplace_back("tags", arr);
    }
    if (meta.difficulty >= 1 && meta.difficulty <= 5)
        fields.emplace_back("difficulty", std::to_string(meta.difficulty));

    std::string text = "{\n";
    for (size_t i = 0; i < fields.size(); ++i) {
        text += "  " + json_quote(fields[i].first) + ": " + fields[i].second;
        if (i + 1 < fields.size()) text += ",";
        text += "\n";
    }
    text += "}\n";
    out = std::move(text);

    r.ok = true;
    r.bytes = out.size();
    return r;
}

} // namespace xg

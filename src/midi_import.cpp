// midi_import.cpp —— 自写 SMF 解析、C4 / C5 白键校验与错误清单
//
// 设计要点：
// - 自写 ~500 行，无第三方库；只认 MThd + MTrk，跳过未知块；
// - tick → 微秒按 tempo map 分段积分（多段变速不能拿单一 BPM 一把算）；
// - 同音高重叠：同一（通道, 音高）先到者保留开始时刻，把后到者并入其长音；
// - 只接受单个音域（C4 或 C5）的 7 个白键：两个音域混用整份拒绝（E_MIXED），
//   音符数多者为主音域、另一副音域的音符列入错误清单；
//   黑键 / 越界 / 挂音 / 未闭合 → 硬失败并列出全部违规音。
#include "midi_import.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

namespace xg {

namespace {

// 超过 30s 视为疑似未闭合的挂音
constexpr int64_t kHangMaxUs = 30000000;
// tick 累加上限：防止多事件累加溢出 int64（1e12 tick 远大于任何真实曲目，超限即拒绝）
constexpr int64_t kMaxMidiTicks = 1000000000000LL;
// 开场预备：第一个音前保留的 lead 上限（取 first_ms - 800）
constexpr int64_t kLeadMarginUs = 800000;

uint16_t be16(const std::string& d, size_t p) {
    return (uint16_t)(((uint16_t)(unsigned char)d[p] << 8) | (uint16_t)(unsigned char)d[p + 1]);
}

uint32_t be32(const std::string& d, size_t p) {
    return ((uint32_t)(unsigned char)d[p] << 24) | ((uint32_t)(unsigned char)d[p + 1] << 16) |
           ((uint32_t)(unsigned char)d[p + 2] << 8) | (uint32_t)(unsigned char)d[p + 3];
}

bool read_vlq(const std::string& d, size_t& p, size_t end, uint32_t& out) {
    out = 0;
    for (int i = 0; i < 4; ++i) {
        if (p >= end) return false;
        const unsigned char c = (unsigned char)d[p++];
        out = (out << 7) | (uint32_t)(c & 0x7F);
        if (!(c & 0x80)) return true;
    }
    return false;
}

// MIDI 音高 → 轨道（0..6）；C4 / C5 两个八度内按相对音级映射，其余返回 -1
int lane_for_pitch(int pitch) {
    if (pitch < 60 || pitch > 83) return -1;
    switch (pitch % 12) {
        case 0:  return 0;   // C → A / do
        case 2:  return 1;   // D → S / re
        case 4:  return 2;   // E → D / mi
        case 5:  return 3;   // F → F / fa
        case 7:  return 4;   // G → J / so
        case 9:  return 5;   // A → K / la
        case 11: return 6;   // B → L / ti
        default: return -1;  // 1/3/6/8/10 = 黑键
    }
}

bool is_black_pitch(int pitch) {
    return pitch == 61 || pitch == 63 || pitch == 66 || pitch == 68 || pitch == 70 ||
           pitch == 73 || pitch == 75 || pitch == 78 || pitch == 80 || pitch == 82;
}

// 该白键音高属于哪个八度：4 = C4–B4，5 = C5–B5，0 = 非白键
int white_octave(int pitch) {
    if (lane_for_pitch(pitch) < 0) return 0;
    return pitch >= 72 ? 5 : 4;
}

std::string seconds_text(int64_t us) {
    const double s = (double)us / 1000000.0;
    char buf[32];
    if (std::fabs(s - std::round(s)) < 0.05) std::snprintf(buf, sizeof(buf), "%.0f", s);
    else std::snprintf(buf, sizeof(buf), "%.1f", s);
    return buf;
}

std::string tempo_text(double bpm) {
    char buf[32];
    if (std::fabs(bpm - std::round(bpm)) < 0.05) std::snprintf(buf, sizeof(buf), "%.0f", bpm);
    else std::snprintf(buf, sizeof(buf), "%.1f", bpm);
    return buf;
}

std::string first_issue_message(const MidiIssue& is) {
    const std::string name = midi_note_name(is.pitch);
    const std::string idx = std::to_string(is.index);
    switch (is.kind) {
        case MidiIssueKind::Mixed: {
            const int oct = white_octave(is.pitch);
            const int main_oct = oct == 5 ? 4 : 5;
            return "第 " + idx + " 个音符属于副音域 C" + std::to_string(oct) + "（与主音域 C" +
                   std::to_string(main_oct) + " 冲突），请统一到同一音域";
        }
        case MidiIssueKind::Black:
            return "第 " + idx + " 个音符是黑键（" + name + "），本程序只支持白键";
        case MidiIssueKind::Range:
            return "第 " + idx + " 个音符超出支持音域（当前 " + name +
                   "），请改用 C4–B4 或 C5–B5 范围内的白键 MIDI（两者只能选其一）";
        case MidiIssueKind::Hang:
            return "第 " + idx + " 个音符持续 " + seconds_text(is.hold_us) + "s，疑似未闭合的挂音";
        case MidiIssueKind::Unclosed:
            return "第 " + idx + " 个音符未闭合（缺少松键），疑似未闭合的挂音";
        case MidiIssueKind::Chord:
            return "第 " + idx + " 个音符（" + name +
                   "）与其他音符同时开始（和弦）；本程序只支持单声部谱面，请把同时按下的音错开或只保留一个后再导入";
    }
    return std::string();
}

struct RawNoteEv {
    int64_t tick = 0;
    int     order = 0;      // 全文件事件顺序（同 tick 时按原文件顺序）
    int     ch = 0;
    int     pitch = 0;
    bool    on = false;
};

struct TempoEv {
    int64_t  tick = 0;
    int      order = 0;
    uint32_t us = 500000;
};

} // namespace

std::string midi_note_name(int pitch) {
    static const char* kNames[12] = {"C", "C#", "D", "D#", "E", "F",
                                     "F#", "G", "G#", "A", "A#", "B"};
    if (pitch < 0) pitch = 0;
    const int oct = pitch / 12 - 1;
    return std::string(kNames[pitch % 12]) + std::to_string(oct);
}

std::string midi_time_text(int64_t us) {
    if (us < 0) us = 0;
    const int64_t ms = us / 1000;
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%02lld:%02lld.%03lld", (long long)(ms / 60000),
                  (long long)((ms / 1000) % 60), (long long)(ms % 1000));
    return buf;
}

std::string midi_issue_reason(const MidiIssue& is) {
    switch (is.kind) {
        case MidiIssueKind::Mixed: {
            const int oct = white_octave(is.pitch);
            const int main_oct = oct == 5 ? 4 : 5;
            return "属于副音域 C" + std::to_string(oct) + "（与主音域 C" + std::to_string(main_oct) +
                   " 冲突），请统一到同一音域";
        }
        case MidiIssueKind::Black:
            return "黑键（" + midi_note_name(is.pitch) + "），只支持白键";
        case MidiIssueKind::Range:
            return "超出支持音域（当前 " + midi_note_name(is.pitch) + "）";
        case MidiIssueKind::Hang:
            return "持续 " + seconds_text(is.hold_us) + "s，疑似未闭合的挂音";
        case MidiIssueKind::Unclosed:
            return "未闭合（缺少松键），疑似挂音";
        case MidiIssueKind::Chord:
            return "与其他音符同时开始（和弦），本程序只支持单声部谱面";
    }
    return std::string();
}

std::string midi_issue_line(const MidiIssue& is) {
    char ms[32];
    std::snprintf(ms, sizeof(ms), "%.0f", (double)is.at_us / 1000.0);
    return "第 " + std::to_string(is.index) + " 个音符 · " + midi_time_text(is.at_us) + "（" +
           ms + " ms）· " + midi_note_name(is.pitch) + "（MIDI " + std::to_string(is.pitch) +
           "）· " + midi_issue_reason(is);
}

std::string midi_error_report(const MidiImport& mi, const std::string& source_name) {
    if (mi.ok) return std::string();
    std::string out = "导入失败：" + mi.msg + "\n";
    out += "文件：" + source_name;
    if (!mi.issues.empty()) {
        out += "\n违规音符（共 " + std::to_string(mi.issues.size()) + " 个，按出现顺序）：";
        for (const MidiIssue& is : mi.issues) {
            out += "\n";
            out += midi_issue_line(is);
        }
    }
    return out;
}

MidiImport midi_import_bytes(const std::string& bytes) {
    MidiImport out;
    const size_t n = bytes.size();
    auto fail = [&](const char* code, const std::string& msg) {
        out.ok = false;
        out.code = code;
        out.msg = msg;
        out.notes.clear();
        return out;
    };

    if (n < 14 || bytes.compare(0, 4, "MThd") != 0)
        return fail("E_NOHEAD", "不是有效的 MIDI 文件（缺少 MThd 头）");
    const uint32_t hlen = be32(bytes, 4);
    if (hlen < 6 || 8 + (size_t)hlen > n)
        return fail("E_NOHEAD", "不是有效的 MIDI 文件（MThd 头长度异常）");
    out.format = (int)be16(bytes, 8);
    const int ntrks = (int)be16(bytes, 10);
    const int division = (int)be16(bytes, 12);
    if (out.format == 2)
        return fail("E_NOHEAD", "不是有效的 MIDI 文件（Format 2 不支持）");
    if (out.format != 0 && out.format != 1)
        return fail("E_NOHEAD", "不是有效的 MIDI 文件（格式 " + std::to_string(out.format) +
                                    " 不支持）");
    if (ntrks < 1) return fail("E_NOHEAD", "不是有效的 MIDI 文件（没有音轨）");
    if (division & 0x8000)
        return fail("E_NOHEAD", "不是有效的 MIDI 文件（不支持 SMPTE 时基）");
    if (division == 0) return fail("E_NOHEAD", "不是有效的 MIDI 文件（时基无效）");

    std::vector<RawNoteEv> raw;
    std::vector<TempoEv> tempos;
    int order = 0;
    int tracks_read = 0;
    int64_t last_tick_any = 0;
    size_t pos = 8 + (size_t)hlen;

    while (tracks_read < ntrks && pos + 8 <= n) {
        const uint32_t clen = be32(bytes, pos + 4);
        if (pos + 8 + (size_t)clen > n)
            return fail("E_NOHEAD", "不是有效的 MIDI 文件（轨道数据被截断）");
        const bool is_trk = bytes.compare(pos, 4, "MTrk") == 0;
        if (!is_trk) {                      // 跳过未知块（如 RIFF 残留），不计入音轨数
            pos += 8 + (size_t)clen;
            continue;
        }
        const size_t i0 = pos + 8;
        const size_t iend = i0 + clen;
        pos = iend;
        ++tracks_read;
        size_t i = i0;
        int64_t tick = 0;
        unsigned char running = 0;

        while (i < iend) {
            uint32_t delta = 0;
            if (!read_vlq(bytes, i, iend, delta))
                return fail("E_NOHEAD", "不是有效的 MIDI 文件（事件增量时间损坏）");
            if ((int64_t)delta > kMaxMidiTicks - tick)
                return fail("E_TIME", "MIDI 时间轴超过 10 小时上限，无法导入");
            tick += (int64_t)delta;
            if (tick > last_tick_any) last_tick_any = tick;
            if (i >= iend)
                return fail("E_NOHEAD", "不是有效的 MIDI 文件（事件数据被截断）");
            const unsigned char st = (unsigned char)bytes[i];

            if (st == 0xFF) {               // 元事件
                if (i + 1 >= iend)
                    return fail("E_NOHEAD", "不是有效的 MIDI 文件（元事件被截断）");
                const unsigned char type = (unsigned char)bytes[i + 1];
                size_t p = i + 2;
                uint32_t mlen = 0;
                if (!read_vlq(bytes, p, iend, mlen) || p + (size_t)mlen > iend)
                    return fail("E_NOHEAD", "不是有效的 MIDI 文件（元事件长度异常）");
                if (type == 0x2F) break;    // End of Track
                if (type == 0x51 && mlen >= 3) {
                    const uint32_t us = ((uint32_t)(unsigned char)bytes[p] << 16) |
                                        ((uint32_t)(unsigned char)bytes[p + 1] << 8) |
                                        (uint32_t)(unsigned char)bytes[p + 2];
                    if (us > 0) tempos.push_back(TempoEv{tick, order, us});
                } else if (type == 0x03 && out.title_hint.empty() && mlen > 0) {
                    out.title_hint = bytes.substr(p, mlen);
                }
                ++order;
                running = 0;                // 元事件取消 running status
                i = p + (size_t)mlen;
                continue;
            }
            if (st == 0xF0 || st == 0xF7) { // 系统独占
                size_t p = i + 1;
                uint32_t slen = 0;
                if (!read_vlq(bytes, p, iend, slen) || p + (size_t)slen > iend)
                    return fail("E_NOHEAD", "不是有效的 MIDI 文件（SysEx 长度异常）");
                i = p + (size_t)slen;
                running = 0;
                ++order;
                continue;
            }
            if (st >= 0xF0 && st <= 0xF6) { // 系统公共消息：F1(1字节) / F2(2) / F3(1) / F4–F6(0)
                // 不能落入下面的通道消息分支：否则会按 2 字节数据错位解析，吞掉后续事件。
                const int ndata = (st == 0xF2) ? 2 : ((st == 0xF1 || st == 0xF3) ? 1 : 0);
                if (i + 1 + (size_t)ndata > iend)
                    return fail("E_NOHEAD", "不是有效的 MIDI 文件（系统消息被截断）");
                for (int k = 0; k < ndata; ++k) {
                    if ((unsigned char)bytes[i + 1 + (size_t)k] & 0x80)
                        return fail("E_NOHEAD", "不是有效的 MIDI 文件（系统消息数据损坏）");
                }
                i += 1 + (size_t)ndata;
                running = 0;            // SMF 规范：系统公共消息取消 running status
                ++order;
                continue;
            }
            if (st >= 0xF8) {               // 实时消息：单字节，不影响 running status
                ++i;
                continue;
            }

            unsigned char status = 0;
            if (st & 0x80) {
                status = st;
                running = st;
                ++i;
            } else {
                if (!running)
                    return fail("E_NOHEAD", "不是有效的 MIDI 文件（缺少状态字节）");
                status = running;
            }
            const unsigned char hi = (unsigned char)(status & 0xF0);
            const int ch = status & 0x0F;
            const int ndata = (hi == 0xC0 || hi == 0xD0) ? 1 : 2;
            if (i + (size_t)ndata > iend)
                return fail("E_NOHEAD", "不是有效的 MIDI 文件（事件数据被截断）");
            const int d0 = (int)(unsigned char)bytes[i];
            const int d1 = (ndata == 2) ? (int)(unsigned char)bytes[i + 1] : 0;
            if ((d0 & 0x80) || (ndata == 2 && (d1 & 0x80)))
                return fail("E_NOHEAD", "不是有效的 MIDI 文件（事件数据损坏）");
            i += (size_t)ndata;
            ++order;

            if (ch == 9) continue;          // 通道 10（打击乐）不入谱
            if (hi == 0x90 && d1 > 0) {
                raw.push_back(RawNoteEv{tick, order, ch, d0, true});
            } else if (hi == 0x80 || (hi == 0x90 && d1 == 0)) {
                raw.push_back(RawNoteEv{tick, order, ch, d0, false});
            }
        }
    }
    if (tracks_read == 0)
        return fail("E_NOHEAD", "不是有效的 MIDI 文件（没有可读的 MTrk 音轨）");
    if (tracks_read < ntrks)
        return fail("E_NOHEAD", "不是有效的 MIDI 文件（音轨数量与文件头不符）");
    out.tracks = tracks_read;

    // ---- tempo map：按 tick 分段积分 ----
    std::sort(tempos.begin(), tempos.end(), [](const TempoEv& a, const TempoEv& b) {
        if (a.tick != b.tick) return a.tick < b.tick;
        return a.order < b.order;
    });
    struct Seg {
        int64_t  tick = 0;
        uint32_t tempo = 500000;
        long double cum = 0.0L;   // 到该段起点的 Σ（tick × tempo），单位：tick·µs
    };
    std::vector<Seg> segs;
    segs.push_back(Seg{0, 500000, 0.0L});
    for (const TempoEv& te : tempos) {
        Seg& last = segs.back();
        if (te.tick == last.tick) {     // 同一 tick 的后续速度覆盖
            last.tempo = te.us;
            continue;
        }
        Seg s;
        s.tick = te.tick;
        s.tempo = te.us;
        s.cum = last.cum + (long double)(te.tick - last.tick) * (long double)last.tempo;
        segs.push_back(s);
    }
    // 与 tick 0 起算的分段积分保持一致：tick 0 若先有默认 120 BPM 段，bpm 也应显示 120，
    // 直到首个 tempo 事件所在的 tick 才变速（而不是直接用首个 tempo 事件的值）。
    const uint32_t tempo_first = segs.front().tempo;
    out.tempo_changes = (int)tempos.size();
    out.variable_tempo = false;
    for (const Seg& sg : segs) {
        if (sg.tempo != tempo_first) {
            out.variable_tempo = true;
            break;
        }
    }
    out.bpm = std::round(60000000.0 / (double)tempo_first * 1000.0) / 1000.0;

    const int64_t div = (int64_t)division;
    const long double max_us = static_cast<long double>(kMaxTimelineUs);
    bool time_overflow = false;
    auto tick_to_us = [&](int64_t tick) -> int64_t {
        size_t lo = 0;
        size_t hi = segs.size();
        while (lo + 1 < hi) {
            const size_t mid = (lo + hi) / 2;
            if (segs[mid].tick <= tick) lo = mid;
            else hi = mid;
        }
        const Seg& s = segs[lo];
        const long double num =
            s.cum + (long double)(tick - s.tick) * (long double)s.tempo;
        const long double us = num / (long double)div;
        // 与 .xbgd 解析器共用 10 小时上限：先以 long double 判范围再转 int64，
        // 避免超范围时 llround 溢出未定义行为，也保证导入结果能被自身回读。
        if (!std::isfinite(us) || us < 0.0L || us > max_us) {
            time_overflow = true;
            return 0;
        }
        return (int64_t)std::llround(us);
    };

    {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "format%d tracks%d tempo%s", out.format, out.tracks,
                      tempo_text(out.bpm).c_str());
        out.midi_info = buf;
        if (out.tempo_changes > 1)
            out.midi_info += " tempos" + std::to_string(out.tempo_changes);
    }

    // ---- 事件排序：同 tick 先松后按，再按原文件顺序 ----
    std::sort(raw.begin(), raw.end(), [](const RawNoteEv& a, const RawNoteEv& b) {
        if (a.tick != b.tick) return a.tick < b.tick;
        if (a.on != b.on) return !a.on;
        if (a.order != b.order) return a.order < b.order;
        return a.pitch < b.pitch;
    });

    // ---- 配对：同（通道, 音高）重叠时保留先到者的开始，并入后到者的松键 ----
    struct Active {
        int64_t on_tick = 0;
        int     count = 0;
    };
    struct RawPair {
        int64_t on_tick = 0;
        int64_t off_tick = 0;
        int     pitch = 0;
        int     ch = 0;
        bool    unclosed = false;
    };
    std::map<int, Active> active;
    std::vector<RawPair> pairs;
    for (const RawNoteEv& e : raw) {
        const int key = (e.ch << 7) | e.pitch;
        if (e.on) {
            auto it = active.find(key);
            if (it == active.end()) active[key] = Active{e.tick, 1};
            else ++it->second.count;
        } else {
            auto it = active.find(key);
            if (it == active.end()) continue;          // 没有对应按下的松键：忽略
            if (it->second.count > 1) {
                --it->second.count;
                continue;                              // 重叠的第二个按下：并入先到者的长音
            }
            pairs.push_back(RawPair{it->second.on_tick, e.tick, e.pitch, e.ch, false});
            active.erase(it);
        }
    }
    for (const auto& kv : active) {                    // 到文件末尾仍没松键
        pairs.push_back(RawPair{kv.second.on_tick, last_tick_any, kv.first & 127, kv.first >> 7,
                                true});
    }

    // ---- 换算微秒并排序编号 ----
    struct Cand {
        int64_t on_us = 0;
        int64_t off_us = 0;
        int     pitch = 0;
        bool    unclosed = false;
    };
    std::vector<Cand> cands;
    cands.reserve(pairs.size());
    for (const RawPair& rp : pairs) {
        Cand c;
        c.on_us = tick_to_us(rp.on_tick);
        c.off_us = tick_to_us(rp.off_tick);
        if (c.off_us < c.on_us) c.off_us = c.on_us;
        c.pitch = rp.pitch;
        c.unclosed = rp.unclosed;
        cands.push_back(c);
    }
    if (time_overflow)
        return fail("E_TIME", "MIDI 时间轴超过 10 小时上限，无法导入");
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
        if (a.on_us != b.on_us) return a.on_us < b.on_us;
        if (a.pitch != b.pitch) return a.pitch < b.pitch;
        return a.off_us < b.off_us;
    });

    out.total_notes = (int)cands.size();
    if (cands.empty()) return fail("E_EMPTY", "文件里没有音符");

    out.pitch_min = 127;
    out.pitch_max = 0;
    for (const Cand& c : cands) {
        if (c.pitch < out.pitch_min) out.pitch_min = c.pitch;
        if (c.pitch > out.pitch_max) out.pitch_max = c.pitch;
    }

    // ---- 音域一致性：一份 MIDI 只能选用 C4 或 C5 其中一个八度的白键 ----
    // 两个八度的白键同时出现时整份拒绝：14 个音映射到同一组 7 条轨道会冲突。
    // 音符数多的音域作为主音域，另一副音域的白键音符列入违规清单；
    // 数量相同时取最早出现的白键所属音域为主音域（规则确定、可复现）。
    int main_octave = 0;
    {
        int c4_notes = 0;
        int c5_notes = 0;
        int first_oct = 0;
        for (const Cand& c : cands) {
            const int oct = white_octave(c.pitch);
            if (oct == 4) ++c4_notes;
            else if (oct == 5) ++c5_notes;
            if (oct != 0 && first_oct == 0) first_oct = oct;
        }
        if (c4_notes > 0 && c5_notes > 0) {
            if (c4_notes > c5_notes) main_octave = 4;
            else if (c5_notes > c4_notes) main_octave = 5;
            else main_octave = first_oct;
        }
    }

    // ---- 校验：任一违规即硬失败，清单按音符序号升序 ----
    struct KeptNote {
        Note note;
        int  pitch = 0;
    };
    std::vector<KeptNote> good;
    good.reserve(cands.size());
    for (size_t i = 0; i < cands.size(); ++i) {
        const Cand& c = cands[i];
        const int lane = lane_for_pitch(c.pitch);
        const int64_t hold = c.off_us - c.on_us;
        MidiIssue issue;
        issue.index = (int)i + 1;
        issue.at_us = c.on_us;
        issue.hold_us = hold;
        issue.pitch = c.pitch;
        if (lane < 0) {
            issue.kind = is_black_pitch(c.pitch) ? MidiIssueKind::Black : MidiIssueKind::Range;
            out.issues.push_back(issue);
            continue;
        }
        if (main_octave != 0 && white_octave(c.pitch) != main_octave) {
            issue.kind = MidiIssueKind::Mixed;
            out.issues.push_back(issue);
            continue;
        }
        if (c.unclosed) {
            issue.kind = MidiIssueKind::Unclosed;
            out.issues.push_back(issue);
            continue;
        }
        if (hold > kHangMaxUs) {
            issue.kind = MidiIssueKind::Hang;
            out.issues.push_back(issue);
            continue;
        }
        KeptNote kn;
        kn.note.lane = lane;
        kn.note.at = c.on_us;
        kn.note.hold = hold;
        kn.pitch = c.pitch;
        good.push_back(kn);
    }
    if (!out.issues.empty()) {
        // 混用八度只是其中一类违规：若还有更具体的黑键 / 越界 / 挂音，优先报告具体问题，
        // 避免用户按提示改完八度后再次因另一类违规失败；只有全是 Mixed 时才返回 E_MIXED 固定提示。
        const MidiIssue* specific = nullptr;
        for (const MidiIssue& is : out.issues) {
            if (is.kind != MidiIssueKind::Mixed) {
                specific = &is;
                break;
            }
        }
        if (!specific && main_octave != 0)
            return fail("E_MIXED",
                        "此 MIDI 文件同时包含 C4 与 C5 两个八度的音符，请只保留一个八度后重新导入");
        const MidiIssue& f = specific ? *specific : out.issues.front();
        const char* code = "E_RANGE";
        if (f.kind == MidiIssueKind::Black) code = "E_BLACK";
        else if (f.kind == MidiIssueKind::Hang || f.kind == MidiIssueKind::Unclosed) code = "E_HANG";
        else if (f.kind == MidiIssueKind::Mixed) code = "E_MIXED";
        return fail(code, first_issue_message(f));
    }

    // ---- 同轨重叠合并（跨通道同音高）：并入先到者的长音 ----
    std::sort(good.begin(), good.end(), [](const KeptNote& a, const KeptNote& b) {
        if (a.note.at != b.note.at) return a.note.at < b.note.at;
        if (a.note.lane != b.note.lane) return a.note.lane < b.note.lane;
        return a.note.hold < b.note.hold;
    });
    std::vector<KeptNote> merged;
    merged.reserve(good.size());
    int last_in_lane[kLaneCount];
    for (int l = 0; l < kLaneCount; ++l) last_in_lane[l] = -1;
    for (const KeptNote& kn : good) {
        const Note& nt = kn.note;
        const int li = last_in_lane[nt.lane];
        if (li >= 0) {
            Note& prev = merged[(size_t)li].note;
            if (nt.at < prev.at + prev.hold) {
                const int64_t end = std::max(prev.at + prev.hold, nt.at + nt.hold);
                prev.hold = end - prev.at;
                continue;
            }
        }
        last_in_lane[nt.lane] = (int)merged.size();
        merged.push_back(kn);
    }

    // ---- 归零到最早音，算 lead；时值统一四舍五入到整毫秒（1ms 以下不可感知）----
    const int64_t first_us = merged.front().note.at;
    const int64_t first_us_rounded = ((first_us + 500) / 1000) * 1000;
    out.first_us = first_us_rounded;
    out.lead_us = first_us_rounded > kLeadMarginUs ? first_us_rounded - kLeadMarginUs : 0;
    out.notes.clear();
    out.notes.reserve(merged.size());
    for (const KeptNote& kn : merged) {
        Note m = kn.note;
        m.at -= first_us_rounded;
        out.notes.push_back(m);
    }
    // ---- 自动消除相邻重叠（连奏）----
    // 单线事件谱面要求前一个音在后一个音开始前松开；MIDI 常见前音松键晚于后音按下，
    // 这里保留后音起始时刻，把前音时值截到后音起点（间隔 0），不产生级联位移。
    // 同刻起音（limit == 0）留给后面的和弦检查拒绝，避免产生 0 时值音符。
    for (size_t i = 0; i + 1 < out.notes.size(); ++i) {
        const int64_t limit = out.notes[i + 1].at - out.notes[i].at;
        if (limit > 0 && out.notes[i].hold > limit) {
            out.notes[i].hold = limit;
            ++out.overlaps_trimmed;
        }
    }
    notes_round_ms(out.notes);
    // 时间轴上界：结束时刻（at + hold）同样不能超过 10 小时（取整后复检）
    for (const Note& nt : out.notes) {
        if (!note_time_in_range(nt))
            return fail("E_TIME", "谱面时间轴超过 10 小时上限（音符结束时刻 = 时刻 + 按下时长）");
    }

    // ---- 跨轨同刻（和弦）检查：编谱器只支持单声部，同刻多音整份拒绝并列出同刻音符 ----
    {
        bool has_chord = false;
        size_t i = 0;
        while (i < out.notes.size()) {
            size_t j = i + 1;
            while (j < out.notes.size() && out.notes[j].at == out.notes[i].at) ++j;
            if (j - i > 1) {
                has_chord = true;
                for (size_t k = i; k < j; ++k) {
                    MidiIssue issue;
                    issue.index = (int)k + 1;
                    issue.at_us = out.notes[k].at + first_us_rounded;
                    issue.hold_us = out.notes[k].hold;
                    issue.pitch = merged[k].pitch;
                    issue.kind = MidiIssueKind::Chord;
                    out.issues.push_back(issue);
                }
            }
            i = j;
        }
        if (has_chord) return fail("E_CHORD", first_issue_message(out.issues.front()));
    }

    int64_t last_end = 0;
    for (const Note& m : out.notes) {
        const int64_t e = m.at + m.hold;
        if (e > last_end) last_end = e;
    }
    out.total_us = last_end;
    out.ok = true;
    out.code.clear();
    out.msg.clear();
    return out;
}

Chart midi_import_chart(const MidiImport& mi, const std::string& title,
                        const std::string& source_name, const std::string& imported_iso) {
    Chart c;
    c.title = title.empty() ? "未命名" : title;
    c.bpm = mi.bpm > 0.0 ? mi.bpm : 120.0;
    c.step = 8;
    c.lead_us = mi.lead_us;
    c.event_mode = true;
    c.multi_tempo = mi.variable_tempo;
    c.notes = mi.notes;
    c.meta_extra.push_back("source: " + source_name);
    c.meta_extra.push_back("imported: " + imported_iso);
    c.meta_extra.push_back("midi: " + mi.midi_info);
    c.meta_extra.push_back("quantize: none");
    return c;
}

} // namespace xg

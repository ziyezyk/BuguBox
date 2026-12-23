// test_midi.cpp —— MIDI 导入（smf 解析 / C4、C5 单音域白键校验 / 错误清单 / 谱面构建）自检
//
// 构建：build-test.bat；正例用自制公有领域样本 tests/fixtures/twinkle.mid（由 tools/gen_midi_fixture.py 生成），
// 反例在代码里手工构造（E_MIXED / E_RANGE / E_BLACK / E_HANG / E_EMPTY / E_CHORD / Format 2 / 截断 / 变速 / 重叠）。
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

#include "midi_import.h"
#include "score.h"

using namespace xg;

static int g_fail = 0;

static void check(bool ok, const char* what, const std::string& detail = std::string()) {
    if (ok) {
        std::printf("  PASS  %s\n", what);
    } else {
        std::printf("  FAIL  %s  %s\n", what, detail.c_str());
        ++g_fail;
    }
}

// ---------------------------------------------------------------- 构造 SMF 的工具

struct Track {
    std::string b;
    uint32_t last = 0;

    static void vlq_to(std::string& out, uint32_t v) {
        unsigned char buf[5];
        int n = 0;
        buf[n++] = (unsigned char)(v & 0x7F);
        while ((v >>= 7) != 0) buf[n++] = (unsigned char)((v & 0x7F) | 0x80);
        while (n > 0) out.push_back((char)buf[--n]);
    }
    void dt(uint32_t tick) {
        const uint32_t d = tick >= last ? tick - last : 0;
        vlq_to(b, d);
        if (tick > last) last = tick;
    }
    void raw(std::initializer_list<int> bytes) {
        for (int x : bytes) b.push_back((char)(x & 0xFF));
    }
    // 用于 running status：只写 delta + 数据字节
    void data(uint32_t tick, std::initializer_list<int> bytes) {
        dt(tick);
        raw(bytes);
    }
    void meta(uint32_t tick, int type, std::initializer_list<int> data_bytes = {}) {
        dt(tick);
        b.push_back((char)0xFF);
        b.push_back((char)type);
        vlq_to(b, (uint32_t)data_bytes.size());
        raw(data_bytes);
    }
    void tempo(uint32_t tick, uint32_t us) {
        meta(tick, 0x51, {(int)((us >> 16) & 0xFF), (int)((us >> 8) & 0xFF), (int)(us & 0xFF)});
    }
    void on(uint32_t tick, int ch, int pitch, int vel = 100) {
        dt(tick);
        raw({0x90 | ch, pitch, vel});
    }
    void off(uint32_t tick, int ch, int pitch) {
        dt(tick);
        raw({0x80 | ch, pitch, 64});
    }
    void pc(uint32_t tick, int ch, int prog) {
        dt(tick);
        raw({0xC0 | ch, prog});
    }
    void end(uint32_t tick) { meta(tick, 0x2F); }
};

static void put16(std::string& s, int v) {
    s.push_back((char)((v >> 8) & 0xFF));
    s.push_back((char)(v & 0xFF));
}
static void put32(std::string& s, uint32_t v) {
    s.push_back((char)((v >> 24) & 0xFF));
    s.push_back((char)((v >> 16) & 0xFF));
    s.push_back((char)((v >> 8) & 0xFF));
    s.push_back((char)(v & 0xFF));
}

static std::string smf(int format, int division, const std::vector<Track>& tracks,
                       int declared = -1) {
    std::string out = "MThd";
    put32(out, 6);
    put16(out, format);
    put16(out, declared < 0 ? (int)tracks.size() : declared);
    put16(out, division);
    for (const Track& t : tracks) {
        out += "MTrk";
        put32(out, (uint32_t)t.b.size());
        out += t.b;
    }
    return out;
}

// 单个速度、单轨、按事件顺序写好的简单反例
static std::string one_tempo_track(Track& tr, int format = 0) {
    std::vector<Track> ts;
    ts.push_back(tr);
    return smf(format, 480, ts);
}

static bool has(const std::string& s, const char* sub) {
    return s.find(sub) != std::string::npos;
}

int main() {
    std::printf("== MIDI 导入自检 ==\n");

    // ---------------------------------------------------------------- 1. 真实样本
    std::printf("[1] self-made sample (twinkle twinkle, public-domain melody)\n");
    std::string bytes;
    {
        const bool rd = file_read_all(from_u8("tests/fixtures/twinkle.mid"), bytes);
        check(rd, "fixture readable", std::to_string(bytes.size()));
        if (!rd) {
            std::printf("\nFAILED (%d failures)\n", g_fail + 1);
            return 1;
        }
        const MidiImport mi = midi_import_bytes(bytes);
        check(mi.ok, "imports ok", mi.code + " " + mi.msg);
        check(mi.code.empty() && mi.msg.empty(), "no error code/msg");
        check(mi.issues.empty(), "no issues");
        check(mi.format == 0 && mi.tracks == 1, "format0 tracks1",
              std::to_string(mi.format) + "/" + std::to_string(mi.tracks));
        check(mi.tempo_changes == 1, "one tempo event", std::to_string(mi.tempo_changes));
        check(!mi.variable_tempo, "single tempo not flagged variable");
        check(std::fabs(mi.bpm - 120.0) < 0.01, "bpm 120", std::to_string(mi.bpm));
        check(mi.total_notes == 42 && mi.notes.size() == 42, "42 notes",
              std::to_string(mi.total_notes) + "/" + std::to_string(mi.notes.size()));
        check(mi.pitch_min == 60 && mi.pitch_max == 69, "pitch span 60..69");
        check(mi.first_us == 2000000, "first note at 2000ms (rounded to whole ms)", std::to_string(mi.first_us));
        check(mi.lead_us == 1200000, "lead = first - 800ms (whole ms)", std::to_string(mi.lead_us));
        check(mi.midi_info == "format0 tracks1 tempo120", "midi info", mi.midi_info);

        bool lanes_ok = true, times_ok = true, holds_ok = true;
        int64_t last_end = 0;
        for (size_t i = 0; i < mi.notes.size(); ++i) {
            const Note& n = mi.notes[i];
            if (n.lane < 0 || n.lane > 6) lanes_ok = false;
            if (n.at < 0) times_ok = false;
            if (i > 0 && n.at < mi.notes[i - 1].at) times_ok = false;
            if (n.hold <= 0) holds_ok = false;
            if (n.at + n.hold > last_end) last_end = n.at + n.hold;
        }
        check(lanes_ok, "all lanes 0..6");
        check(times_ok, "notes sorted, at >= 0");
        check(holds_ok, "all holds > 0");
        check(mi.notes[0].lane == 0 && mi.notes[0].at == 0 &&
                  mi.notes[0].hold == 500000,
              "first note lane0 @0 hold 500ms (rounded)",
              std::to_string(mi.notes[0].at) + "/" + std::to_string(mi.notes[0].hold));
        check(mi.total_us == last_end && last_end == 24000000, "total span 24000000us",
              std::to_string(mi.total_us) + "/" + std::to_string(last_end));

        // 谱面构建与文件往返
        const Chart c = midi_import_chart(mi, "小星星", "twinkle.mid", "2026-12-16T17:30");
        check(c.title == "小星星" && c.event_mode, "chart title & event_mode");
        check(std::fabs(c.bpm - 120.0) < 0.01 && c.step == 8, "chart bpm 120 step 8");
        check(c.lead_us == 1200000, "chart lead_us");
        check(c.instrument == Instrument::Recorder, "MIDI import defaults to recorder (flute)");
        check(c.notes.size() == 42, "chart 42 notes");
        check(c.meta_extra.size() == 4, "4 meta lines", std::to_string(c.meta_extra.size()));
        const std::string text = chart_serialize(c);
        check(has(text, "mode: event"), "serialized as event mode");
        check(has(text, "source: twinkle.mid"), "header source: emitted");
        check(has(text, "imported: 2026-12-16T17:30"), "header imported: emitted");
        check(has(text, "midi: format0 tracks1 tempo120"), "header midi: emitted");
        check(has(text, "quantize: none"), "header quantize: none emitted");
        check(!has(text, "instrument:"), "MIDI chart omits instrument header (recorder default)");
        check(has(text, "@0 1 500\n@500 1 500\n@1000 5 500"), "first event lines @0/@500/@1000");

        Chart back;
        const ParseResult pr = chart_parse(text, back);
        check(pr.ok, "serialized chart re-parsed", pr.msg);
        bool same = back.notes.size() == c.notes.size();
        if (same) {
            for (size_t i = 0; i < c.notes.size(); ++i) {
                if (back.notes[i].lane != c.notes[i].lane || back.notes[i].at != c.notes[i].at ||
                    back.notes[i].hold != c.notes[i].hold) {
                    same = false;
                    break;
                }
            }
        }
        check(same, "round-trip notes identical (lane/at/hold, us)");
        check(back.title == c.title && back.step == 8 && back.meta_extra == c.meta_extra,
              "round-trip header/meta preserved");
        check(std::fabs(back.bpm - c.bpm) < 0.001 && back.lead_us == c.lead_us,
              "round-trip bpm/lead preserved");
        check(std::string(lane_key(0)) == "A" && std::string(lane_key(6)) == "L", "lane key map");
    }

    // ---------------------------------------------------------------- 2. 多段变速
    std::printf("[2] multi-tempo map integration\n");
    {
        Track tr;
        tr.tempo(0, 500000);      // 120 BPM
        tr.on(0, 0, 60);
        tr.off(480, 0, 60);       // 0..480 @500000 → 0..500000us
        tr.tempo(480, 250000);    // 240 BPM
        tr.on(480, 0, 62);
        tr.off(960, 0, 62);       // 480..960 @250000 → 500000..750000us
        tr.on(960, 0, 64);
        tr.off(1440, 0, 64);      // 960..1440 @250000 → 750000..1000000us
        tr.end(1440);
        const MidiImport mi = midi_import_bytes(one_tempo_track(tr));
        check(mi.ok, "multi-tempo imports ok", mi.code + " " + mi.msg);
        check(mi.tempo_changes == 2 && std::fabs(mi.bpm - 120.0) < 0.01,
              "initial bpm 120, 2 tempo events");
        check(mi.midi_info == "format0 tracks1 tempo120 tempos2", "midi info with tempos2",
              mi.midi_info);
        check(mi.notes.size() == 3, "3 notes");
        if (mi.notes.size() == 3) {
            check(mi.notes[0].lane == 0 && mi.notes[0].at == 0 && mi.notes[0].hold == 500000,
                  "note1 0..500000 (120bpm)",
                  std::to_string(mi.notes[0].at) + "/" + std::to_string(mi.notes[0].hold));
            check(mi.notes[1].lane == 1 && mi.notes[1].at == 500000 && mi.notes[1].hold == 250000,
                  "note2 500000..750000 (240bpm)",
                  std::to_string(mi.notes[1].at) + "/" + std::to_string(mi.notes[1].hold));
            check(mi.notes[2].lane == 2 && mi.notes[2].at == 750000 && mi.notes[2].hold == 250000,
                  "note3 750000..1000000 (240bpm)",
                  std::to_string(mi.notes[2].at) + "/" + std::to_string(mi.notes[2].hold));
        }
        check(mi.lead_us == 0 && mi.first_us == 0, "lead 0 when first note at 0");
        check(mi.variable_tempo, "multi-tempo flagged variable_tempo");
        const Chart mc = midi_import_chart(mi, "变速测试", "multi.mid", "2026-12-17T18:00");
        check(mc.multi_tempo, "chart carries multi_tempo flag");
        const std::string mtext = chart_serialize(mc);
        check(has(mtext, "tempo: multi"), "serialize writes tempo: multi header");
        Chart mback;
        const ParseResult mpr = chart_parse(mtext, mback);
        check(mpr.ok && mback.multi_tempo, "round-trip preserves multi_tempo flag");
        if (mpr.ok) check(std::fabs(mback.bpm - 120.0) < 0.01, "multi-tempo round-trip keeps bpm");
    }

    // ---------------------------------------------------------------- 3. 黑键硬失败 + 清单
    std::printf("[3] E_BLACK (black keys rejected with located list)\n");
    {
        Track tr;
        tr.tempo(0, 500000);
        tr.on(0, 0, 60);
        tr.off(240, 0, 60);       // 0..250ms
        tr.on(480, 0, 61);        // 500ms C#4
        tr.off(720, 0, 61);
        tr.on(960, 0, 63);        // 1000ms D#4
        tr.off(1200, 0, 63);
        tr.on(1440, 0, 71);       // 1500ms B4 (white)
        tr.off(1680, 0, 71);
        tr.end(1680);
        const MidiImport mi = midi_import_bytes(one_tempo_track(tr));
        check(!mi.ok, "rejected");
        check(mi.code == "E_BLACK", "code E_BLACK", mi.code);
        check(mi.issues.size() == 2, "2 issues", std::to_string(mi.issues.size()));
        check(mi.notes.empty(), "no notes emitted on failure");
        check(mi.msg == "第 2 个音符是黑键（C#4），本程序只支持白键", "first message", mi.msg);
        if (mi.issues.size() == 2) {
            check(mi.issues[0].index == 2 && mi.issues[0].pitch == 61 &&
                      mi.issues[0].at_us == 500000 &&
                      mi.issues[0].kind == MidiIssueKind::Black,
                  "issue1: #2 C#4 @500000us",
                  std::to_string(mi.issues[0].index) + "/" + std::to_string(mi.issues[0].at_us));
            check(mi.issues[1].index == 3 && mi.issues[1].pitch == 63 &&
                      mi.issues[1].at_us == 1000000,
                  "issue2: #3 D#4 @1000000us");
            const std::string l1 = midi_issue_line(mi.issues[0]);
            check(l1 == "第 2 个音符 · 00:00.500（500 ms）· C#4（MIDI 61）· 黑键（C#4），只支持白键",
                  "issue line locates index + time + name", l1);
        }
        const std::string rep = midi_error_report(mi, "bad-black.mid");
        check(has(rep, "导入失败：第 2 个音符是黑键（C#4），本程序只支持白键"),
              "report head");
        check(has(rep, "文件：bad-black.mid"), "report source");
        check(has(rep, "违规音符（共 2 个"), "report count");
        check(has(rep, "第 3 个音符 · 00:01.000（1000 ms）· D#4（MIDI 63）"), "report lists issue 2");
    }

    // ---------------------------------------------------------------- 4. 越界硬失败 + 清单
    std::printf("[4] E_RANGE (out-of-support-range rejected with located list)\n");
    {
        Track tr;
        tr.tempo(0, 500000);
        tr.on(0, 0, 60);
        tr.off(240, 0, 60);       // 0ms
        tr.on(480, 0, 59);        // 500ms B3
        tr.off(720, 0, 59);
        tr.on(960, 0, 84);        // 1000ms C6
        tr.off(1200, 0, 84);
        tr.on(1440, 0, 48);       // 1500ms C3
        tr.off(1680, 0, 48);
        tr.on(1920, 0, 71);       // 2000ms B4 white
        tr.off(2160, 0, 71);
        tr.end(2160);
        const MidiImport mi = midi_import_bytes(one_tempo_track(tr));
        check(!mi.ok, "rejected");
        check(mi.code == "E_RANGE", "code E_RANGE", mi.code);
        check(mi.issues.size() == 3, "3 issues", std::to_string(mi.issues.size()));
        check(mi.msg == "第 2 个音符超出支持音域（当前 B3），请改用 C4–B4 或 C5–B5 范围内的白键 MIDI（两者只能选其一）",
              "first message", mi.msg);
        if (mi.issues.size() == 3) {
            check(mi.issues[0].index == 2 && mi.issues[0].pitch == 59 &&
                      mi.issues[0].at_us == 500000 && mi.issues[0].kind == MidiIssueKind::Range,
                  "issue #2 B3 @500000us");
            check(mi.issues[1].index == 3 && mi.issues[1].pitch == 84 &&
                      mi.issues[1].at_us == 1000000,
                  "issue #3 C6 @1000000us");
            check(mi.issues[2].index == 4 && mi.issues[2].pitch == 48 &&
                      mi.issues[2].at_us == 1500000,
                  "issue #4 C3 @1500000us");
        }
        const std::string rep = midi_error_report(mi, "bad-range.mid");
        check(has(rep, "第 4 个音符 · 00:01.500（1500 ms）· C3（MIDI 48）· 超出支持音域（当前 C3）"),
              "report lists issue #4 with time");
    }

    // ---------------------------------------------------------------- 5. 空文件 / 只有打击乐
    std::printf("[5] E_EMPTY\n");
    {
        Track tr;
        tr.tempo(0, 500000);
        tr.end(480);
        const MidiImport mi = midi_import_bytes(one_tempo_track(tr));
        check(!mi.ok && mi.code == "E_EMPTY" && mi.msg == "文件里没有音符", "no notes -> E_EMPTY",
              mi.code + " " + mi.msg);

        Track td;
        td.tempo(0, 500000);
        td.on(0, 9, 60);
        td.off(240, 9, 60);
        td.on(480, 9, 61);        // 打击乐通道上的黑键：整通道排除，不算黑键
        td.off(720, 9, 61);
        td.end(720);
        const MidiImport md = midi_import_bytes(one_tempo_track(td));
        check(!md.ok && md.code == "E_EMPTY", "drum-only channel 9 excluded -> E_EMPTY",
              md.code + " " + md.msg);
    }

    // ---------------------------------------------------------------- 6. 非法头 / 截断 / Format 2
    std::printf("[6] E_NOHEAD (bad header / Format 2 / SMPTE / truncated)\n");
    {
        MidiImport mi = midi_import_bytes("not a midi file at all, definitely garbage......");
        check(!mi.ok && mi.code == "E_NOHEAD" && mi.msg == "不是有效的 MIDI 文件（缺少 MThd 头）",
              "garbage -> E_NOHEAD", mi.code + " " + mi.msg);

        std::string f2 = "MThd";
        put32(f2, 6);
        put16(f2, 2);
        put16(f2, 0);
        put16(f2, 480);
        mi = midi_import_bytes(f2);
        check(!mi.ok && mi.code == "E_NOHEAD" && has(mi.msg, "Format 2 不支持"),
              "Format 2 rejected", mi.code + " " + mi.msg);

        std::string smpte = "MThd";
        put32(smpte, 6);
        put16(smpte, 0);
        put16(smpte, 1);
        put16(smpte, 0xE728);
        mi = midi_import_bytes(smpte);
        check(!mi.ok && mi.code == "E_NOHEAD" && has(mi.msg, "SMPTE"),
              "SMPTE division rejected", mi.code + " " + mi.msg);

        std::string cut = bytes.substr(0, bytes.size() - 6);
        mi = midi_import_bytes(cut);
        check(!mi.ok && mi.code == "E_NOHEAD", "truncated track rejected", mi.code + " " + mi.msg);

        std::string notrk = "MThd";
        put32(notrk, 6);
        put16(notrk, 0);
        put16(notrk, 1);
        put16(notrk, 480);
        mi = midi_import_bytes(notrk);
        check(!mi.ok && mi.code == "E_NOHEAD" && has(mi.msg, "没有可读的 MTrk 音轨"),
              "missing track rejected", mi.code + " " + mi.msg);

        Track tr;
        tr.tempo(0, 500000);
        tr.on(0, 0, 60);
        tr.off(240, 0, 60);
        tr.end(240);
        std::vector<Track> one;
        one.push_back(tr);
        mi = midi_import_bytes(smf(1, 480, one, 2));   // 声称 2 轨，实际 1 轨
        check(!mi.ok && mi.code == "E_NOHEAD" && has(mi.msg, "音轨数量与文件头不符"),
              "declared track count mismatch rejected", mi.code + " " + mi.msg);
    }

    // ---------------------------------------------------------------- 7. 挂音 / 未闭合
    std::printf("[7] E_HANG (dur > 30s / unclosed note)\n");
    {
        Track tr;
        tr.tempo(0, 500000);
        tr.on(0, 0, 60);
        tr.off(29760, 0, 60);     // 29760 ticks @500000/480 = 31.0s
        tr.end(29760);
        const MidiImport mi = midi_import_bytes(one_tempo_track(tr));
        check(!mi.ok && mi.code == "E_HANG", "31s note -> E_HANG", mi.code + " " + mi.msg);
        check(mi.msg == "第 1 个音符持续 31s，疑似未闭合的挂音", "hang message", mi.msg);
        check(mi.issues.size() == 1 && mi.issues[0].kind == MidiIssueKind::Hang &&
                  mi.issues[0].hold_us == 31000000,
              "hang issue hold 31000000us");

        Track tu;
        tu.tempo(0, 500000);
        tu.on(0, 0, 62);
        tu.end(960);              // 没有 note-off
        const MidiImport mu = midi_import_bytes(one_tempo_track(tu));
        check(!mu.ok && mu.code == "E_HANG", "unclosed note -> E_HANG", mu.code + " " + mu.msg);
        check(mu.msg == "第 1 个音符未闭合（缺少松键），疑似未闭合的挂音", "unclosed message",
              mu.msg);
        check(mu.issues.size() == 1 && mu.issues[0].kind == MidiIssueKind::Unclosed,
              "unclosed issue kind");
    }

    // ---------------------------------------------------------------- 8. 同音高重叠合并
    std::printf("[8] overlapping same pitch merge\n");
    {
        Track tr;
        tr.tempo(0, 500000);
        tr.on(0, 0, 60);
        tr.on(240, 0, 60);        // 同通道同音高重复按下
        tr.off(480, 0, 60);
        tr.off(960, 0, 60);
        tr.end(960);
        const MidiImport mi = midi_import_bytes(one_tempo_track(tr));
        check(mi.ok && mi.notes.size() == 1, "merged into 1 note",
              mi.code + " " + std::to_string(mi.notes.size()));
        if (mi.notes.size() == 1)
            check(mi.notes[0].lane == 0 && mi.notes[0].at == 0 && mi.notes[0].hold == 1000000,
                  "merged 0..1000ms", std::to_string(mi.notes[0].hold));

        // 跨通道同音高重叠：出谱时也并入先到者的长音
        Track tc;
        tc.tempo(0, 500000);
        tc.on(0, 0, 60);
        tc.on(240, 1, 60);
        tc.off(480, 1, 60);
        tc.off(960, 0, 60);
        tc.end(960);
        const MidiImport mc = midi_import_bytes(one_tempo_track(tc));
        check(mc.ok && mc.notes.size() == 1, "cross-channel overlap merged into 1 note",
              mc.code + " " + std::to_string(mc.notes.size()));
        if (mc.notes.size() == 1)
            check(mc.notes[0].hold == 1000000, "cross-channel merged hold 1000000",
                  std::to_string(mc.notes[0].hold));
    }

    // ---------------------------------------------------------------- 8b. 相邻连奏重叠自动消除
    std::printf("[8b] adjacent legato overlap auto-trim\n");
    {
        Track tr;
        tr.tempo(0, 500000);
        tr.on(0, 0, 60);           // C4 0..1000ms
        tr.on(240, 1, 62);         // D4 250..750ms（与前音重叠）
        tr.off(720, 1, 62);
        tr.on(720, 0, 64);         // E4 750..1000ms（与 D4 首尾相接，不重叠）
        tr.off(960, 0, 60);
        tr.off(960, 0, 64);
        tr.end(960);
        const MidiImport mi = midi_import_bytes(one_tempo_track(tr));
        check(mi.ok, "legato overlap imports ok", mi.code + " " + mi.msg);
        check(mi.notes.size() == 3, "legato 3 notes", std::to_string(mi.notes.size()));
        check(mi.overlaps_trimmed == 1, "legato trimmed count 1",
              std::to_string(mi.overlaps_trimmed));
        if (mi.notes.size() == 3) {
            check(mi.notes[0].at == 0 && mi.notes[0].hold == 250000,
                  "legato prev hold trimmed to next onset",
                  std::to_string(mi.notes[0].at) + "/" + std::to_string(mi.notes[0].hold));
            check(mi.notes[1].at == 250000 && mi.notes[1].hold == 500000,
                  "legato middle note untouched (touching next onset)",
                  std::to_string(mi.notes[1].at) + "/" + std::to_string(mi.notes[1].hold));
            check(mi.notes[2].at == 750000 && mi.notes[2].hold == 250000,
                  "legato last note untouched",
                  std::to_string(mi.notes[2].at) + "/" + std::to_string(mi.notes[2].hold));
            bool no_overlap = true;
            for (size_t i = 0; i + 1 < mi.notes.size(); ++i)
                if (mi.notes[i].at + mi.notes[i].hold > mi.notes[i + 1].at) no_overlap = false;
            check(no_overlap, "legato import yields no negative gaps");
        }
        const Chart c = midi_import_chart(mi, "legato", "legato.mid", "2026-12-23T20:00");
        bool chart_no_overlap = true;
        for (size_t i = 0; i + 1 < c.notes.size(); ++i)
            if (c.gap_us(i) < 0) chart_no_overlap = false;
        check(chart_no_overlap, "imported chart has no overlap gap");
    }

    // ---------------------------------------------------------------- 9. running status / vel0 / 其它通道消息
    std::printf("[9] running status, note-on vel 0, program change\n");
    {
        Track tr;
        tr.tempo(0, 500000);
        tr.pc(0, 0, 0);           // 程序切换（1 数据字节）
        tr.on(0, 0, 60, 100);     // 状态 0x90，之后 running
        tr.data(240, {62, 100});  // running status：D4 on @240
        tr.data(480, {60, 0});    // running status：C4 vel 0 = note-off @480
        tr.off(720, 0, 62);       // 显式 0x80 松开 D4
        tr.end(720);
        const MidiImport mi = midi_import_bytes(one_tempo_track(tr));
        check(mi.ok, "running status parsed ok", mi.code + " " + mi.msg);
        check(mi.notes.size() == 2, "2 notes", std::to_string(mi.notes.size()));
        if (mi.notes.size() == 2) {
            check(mi.notes[0].lane == 0 && mi.notes[0].at == 0 && mi.notes[0].hold == 250000,
                  "C4 0..250ms via vel0 off (legato trimmed before D4)",
                  std::to_string(mi.notes[0].at) + "/" + std::to_string(mi.notes[0].hold));
            check(mi.notes[1].lane == 1 && mi.notes[1].at == 250000 &&
                      mi.notes[1].hold == 500000,
                  "D4 250..750ms via running status",
                  std::to_string(mi.notes[1].at) + "/" + std::to_string(mi.notes[1].hold));
        }
        // 排除通道 10：即使通道上有黑键也不应报错
        Track td = tr;
        td.on(720, 9, 61);
        td.off(960, 9, 61);
        td.end(960);
        const MidiImport md = midi_import_bytes(one_tempo_track(td));
        check(md.ok && md.notes.size() == 2, "drum channel ignored (black key on ch9 not fatal)",
              md.code + " " + md.msg);
    }

    // ---------------------------------------------------------------- 10. 命名 / 工具
    std::printf("[10] note names & time text & report helpers\n");
    {
        check(midi_note_name(60) == "C4", "60 = C4");
        check(midi_note_name(61) == "C#4", "61 = C#4");
        check(midi_note_name(59) == "B3", "59 = B3");
        check(midi_note_name(71) == "B4", "71 = B4");
        check(midi_note_name(0) == "C-1", "0 = C-1");
        check(midi_time_text(0) == "00:00.000", "time 0");
        check(midi_time_text(3500000) == "00:03.500", "time 3.5s");
        check(midi_time_text(93777684) == "01:33.777", "time 93.777s", midi_time_text(93777684));
        MidiImport okmi;
        okmi.ok = true;
        check(midi_error_report(okmi, "x.mid").empty(), "ok import has empty report");
    }

    // ---------------------------------------------------------------- 11. 系统公共消息 F1–F6
    std::printf("[11] system common messages F1-F6 (0/1/2 data bytes, cancels running status)\n");
    {
        Track tr;
        tr.tempo(0, 500000);
        tr.dt(0);
        tr.raw({0xF1, 0x20});          // MTC quarter frame：1 数据字节
        tr.on(0, 0, 60);               // C4 @0
        tr.dt(120);
        tr.raw({0xF2, 0x10, 0x20});    // Song Position Pointer：2 数据字节
        tr.off(480, 0, 60);            // 0..500ms
        tr.dt(480);
        tr.raw({0xF3, 0x05});          // Song Select：1 数据字节
        tr.on(480, 0, 62);             // D4 @500ms
        tr.dt(600);
        tr.raw({0xF6});                // Tune Request：0 数据字节
        tr.off(960, 0, 62);            // 500..1000ms
        tr.dt(960);
        tr.raw({0xF4, 0xF5});          // 未定义 F4/F5：0 数据字节
        tr.end(960);
        const MidiImport mi = midi_import_bytes(one_tempo_track(tr));
        check(mi.ok, "F1..F6 sequence parsed ok", mi.code + " " + mi.msg);
        check(mi.notes.size() == 2, "2 notes around system messages",
              std::to_string(mi.notes.size()));
        if (mi.notes.size() == 2) {
            check(mi.notes[0].lane == 0 && mi.notes[0].at == 0 && mi.notes[0].hold == 500000,
                  "C4 0..500ms untouched by F1/F2",
                  std::to_string(mi.notes[0].at) + "/" + std::to_string(mi.notes[0].hold));
            check(mi.notes[1].lane == 1 && mi.notes[1].at == 500000 &&
                      mi.notes[1].hold == 500000,
                  "D4 500..1000ms untouched by F3/F4/F5/F6",
                  std::to_string(mi.notes[1].at) + "/" + std::to_string(mi.notes[1].hold));
        }

        // F2 只跟了 1 个数据字节就结束：应报截断而不是错位解析
        Track tt;
        tt.tempo(0, 500000);
        tt.on(0, 0, 60);
        tt.off(240, 0, 60);
        tt.dt(240);
        tt.raw({0xF2, 0x10});
        const MidiImport mt = midi_import_bytes(one_tempo_track(tt));
        check(!mt.ok && mt.code == "E_NOHEAD" && has(mt.msg, "系统消息被截断"),
              "truncated F2 rejected", mt.code + " " + mt.msg);

        // 系统消息的数据字节带最高位：数据损坏
        Track tb;
        tb.tempo(0, 500000);
        tb.on(0, 0, 60);
        tb.off(240, 0, 60);
        tb.dt(240);
        tb.raw({0xF1, 0x85});
        tb.end(240);
        const MidiImport mb = midi_import_bytes(one_tempo_track(tb));
        check(!mb.ok && mb.code == "E_NOHEAD" && has(mb.msg, "系统消息数据损坏"),
              "F1 with high-bit data rejected", mb.code + " " + mb.msg);

        // 系统公共消息应取消 running status：紧随其后的纯数据事件应报缺少状态字节
        Track trs;
        trs.tempo(0, 500000);
        trs.on(0, 0, 60);
        trs.dt(0);
        trs.raw({0xF4});
        trs.data(300, {62, 100});      // 无状态字节，running 已被 F4 取消
        trs.off(480, 0, 60);
        trs.end(480);
        const MidiImport mrs = midi_import_bytes(one_tempo_track(trs));
        check(!mrs.ok && mrs.code == "E_NOHEAD" && has(mrs.msg, "缺少状态字节"),
              "system common clears running status", mrs.code + " " + mrs.msg);
    }

    // ---------------------------------------------------------------- 12. C5 音域与混用拒绝
    std::printf("[12] C5 octave supported; mixed C4+C5 rejected with E_MIXED\n");
    {
        // C5 音域纯白键：映射到与 C4 相同的 0..6 轨道
        Track tr;
        tr.tempo(0, 500000);
        static const int c5_white[7] = {72, 74, 76, 77, 79, 81, 83};
        for (int i = 0; i < 7; ++i) {
            tr.on((uint32_t)(i * 480), 0, c5_white[i]);
            tr.off((uint32_t)(i * 480 + 240), 0, c5_white[i]);
        }
        tr.end(7 * 480);
        const MidiImport mi = midi_import_bytes(one_tempo_track(tr));
        check(mi.ok, "pure C5 white-key MIDI imports ok", mi.code + " " + mi.msg);
        check(mi.pitch_min == 72 && mi.pitch_max == 83, "pitch span 72..83");
        check(mi.notes.size() == 7, "7 notes", std::to_string(mi.notes.size()));
        bool lane_ok = mi.notes.size() == 7;
        for (int i = 0; i < 7 && lane_ok; ++i) {
            if (mi.notes[(size_t)i].lane != i) lane_ok = false;
            if (mi.notes[(size_t)i].at != (int64_t)i * 500000) lane_ok = false;
            if (mi.notes[(size_t)i].hold != 250000) lane_ok = false;
        }
        check(lane_ok, "C5..B5 map to lanes 0..6 with same timing as C4");

        // C4 + C5 白键各 1 个（数量相同）：最早出现的 C4 为主音域，副音域 C5 列入清单
        Track tm;
        tm.tempo(0, 500000);
        tm.on(0, 0, 60);       // C4
        tm.off(240, 0, 60);
        tm.on(480, 0, 72);     // C5
        tm.off(720, 0, 72);
        tm.end(720);
        const MidiImport mm = midi_import_bytes(one_tempo_track(tm));
        check(!mm.ok, "mixed C4+C5 rejected");
        check(mm.code == "E_MIXED", "code E_MIXED", mm.code);
        check(mm.msg == "此 MIDI 文件同时包含 C4 与 C5 两个八度的音符，请只保留一个八度后重新导入",
              "mixed message", mm.msg);
        check(mm.notes.empty(), "no notes emitted for mixed file");
        check(mm.issues.size() == 1, "tie -> earliest octave is main, secondary listed",
              std::to_string(mm.issues.size()));
        if (mm.issues.size() == 1) {
            check(mm.issues[0].kind == MidiIssueKind::Mixed && mm.issues[0].pitch == 72 &&
                      mm.issues[0].index == 2,
                  "issue is the secondary C5 note #2");
            const std::string ml = midi_issue_line(mm.issues[0]);
            check(ml == "第 2 个音符 · 00:00.500（500 ms）· C5（MIDI 72）· "
                        "属于副音域 C5（与主音域 C4 冲突），请统一到同一音域",
                  "mixed issue line names secondary/main octave", ml);
        }
        const std::string mrep = midi_error_report(mm, "mixed.mid");
        check(has(mrep, "导入失败：此 MIDI 文件同时包含 C4 与 C5 两个八度的音符，请只保留一个八度后重新导入"),
              "mixed report head");
        check(has(mrep, "违规音符（共 1 个，按出现顺序）：") &&
                  has(mrep, "C5（MIDI 72）· 属于副音域 C5（与主音域 C4 冲突）"),
              "mixed report lists secondary octave notes");

        // 音符数多者为主音域：2 个 C4 + 1 个 C5 → 主 C4，清单只列 C5
        Track tone;
        tone.tempo(0, 500000);
        tone.on(0, 0, 60);
        tone.off(240, 0, 60);
        tone.on(480, 0, 62);
        tone.off(720, 0, 62);
        tone.on(960, 0, 72);
        tone.off(1200, 0, 72);
        tone.end(1200);
        const MidiImport mo = midi_import_bytes(one_tempo_track(tone));
        check(!mo.ok && mo.code == "E_MIXED", "2x C4 + 1x C5 -> E_MIXED", mo.code + " " + mo.msg);
        check(mo.issues.size() == 1 && mo.issues[0].pitch == 72 &&
                  mo.issues[0].kind == MidiIssueKind::Mixed,
              "majority C4 is main; only C5 listed");

        // 反例：1 个 C4 + 2 个 C5 → 主 C5，清单列副音域 C4
        Track t5;
        t5.tempo(0, 500000);
        t5.on(0, 0, 72);
        t5.off(240, 0, 72);
        t5.on(480, 0, 60);     // 副音域 C4
        t5.off(720, 0, 60);
        t5.on(960, 0, 74);
        t5.off(1200, 0, 74);
        t5.end(1200);
        const MidiImport m5 = midi_import_bytes(one_tempo_track(t5));
        check(!m5.ok && m5.code == "E_MIXED", "1x C4 + 2x C5 -> E_MIXED", m5.code + " " + m5.msg);
        check(m5.issues.size() == 1 && m5.issues[0].index == 2 && m5.issues[0].pitch == 60 &&
                  m5.issues[0].kind == MidiIssueKind::Mixed,
              "majority C5 is main; only C4 listed", std::to_string(m5.issues.size()));
        if (m5.issues.size() == 1)
            check(midi_issue_reason(m5.issues[0]) ==
                      "属于副音域 C4（与主音域 C5 冲突），请统一到同一音域",
                  "reverse octave reason", midi_issue_reason(m5.issues[0]));

        // 混用 + 副音域黑键：黑键与副音域白键都进清单，但优先报告更具体的黑键（E_BLACK）
        Track tmb;
        tmb.tempo(0, 500000);
        tmb.on(0, 0, 60);      // C4
        tmb.off(240, 0, 60);
        tmb.on(480, 0, 62);    // C4
        tmb.off(720, 0, 62);
        tmb.on(960, 0, 76);    // E5 副音域白键
        tmb.off(1200, 0, 76);
        tmb.on(1440, 0, 78);   // F#5 黑键
        tmb.off(1680, 0, 78);
        tmb.end(1680);
        const MidiImport mmb = midi_import_bytes(one_tempo_track(tmb));
        check(!mmb.ok && mmb.code == "E_BLACK" && mmb.issues.size() == 2 &&
                  mmb.issues[0].kind == MidiIssueKind::Mixed &&
                  mmb.issues[1].kind == MidiIssueKind::Black,
              "mixed + secondary black key -> specific E_BLACK wins, both issues listed",
              mmb.code + " " + std::to_string(mmb.issues.size()));
        check(mmb.msg == "第 4 个音符是黑键（F#5），本程序只支持白键",
              "specific black message outranks E_MIXED", mmb.msg);

        // C5 八度黑键：E_BLACK，音名显示 C#5
        Track tb;
        tb.tempo(0, 500000);
        tb.on(0, 0, 72);
        tb.off(240, 0, 72);
        tb.on(480, 0, 73);     // C#5
        tb.off(720, 0, 73);
        tb.on(960, 0, 82);     // A#5
        tb.off(1200, 0, 82);
        tb.end(1200);
        const MidiImport mb = midi_import_bytes(one_tempo_track(tb));
        check(!mb.ok && mb.code == "E_BLACK", "C5 black key -> E_BLACK", mb.code + " " + mb.msg);
        check(mb.issues.size() == 2 && mb.msg == "第 2 个音符是黑键（C#5），本程序只支持白键",
              "C5 black message", mb.msg);
        if (mb.issues.size() == 2)
            check(midi_issue_line(mb.issues[1]) ==
                      "第 3 个音符 · 00:01.000（1000 ms）· A#5（MIDI 82）· 黑键（A#5），只支持白键",
                  "C5 black issue line", midi_issue_line(mb.issues[1]));

        // C5 音域下的越界（C6）仍是 E_RANGE
        Track trg;
        trg.tempo(0, 500000);
        trg.on(0, 0, 72);
        trg.off(240, 0, 72);
        trg.on(480, 0, 84);    // C6
        trg.off(720, 0, 84);
        trg.end(720);
        const MidiImport mr = midi_import_bytes(one_tempo_track(trg));
        check(!mr.ok && mr.code == "E_RANGE", "C6 out of range", mr.code + " " + mr.msg);
        check(mr.msg == "第 2 个音符超出支持音域（当前 C6），请改用 C4–B4 或 C5–B5 范围内的白键 MIDI（两者只能选其一）",
              "C5-range E_RANGE message", mr.msg);
    }

    // ---------------------------------------------------------------- 13. 跨轨同刻（和弦）拒绝
    std::printf("[13] cross-track same-time chord rejected with E_CHORD\n");
    {
        // 轨道 0：C4 @0；轨道 1：E4 @0（格式 1，两轨）
        Track t0;
        t0.tempo(0, 500000);
        t0.on(0, 0, 60);
        t0.off(480, 0, 60);
        t0.end(480);
        Track t1;
        t1.on(0, 0, 64);
        t1.off(480, 0, 64);
        t1.end(480);
        std::vector<Track> ts2;
        ts2.push_back(t0);
        ts2.push_back(t1);
        const MidiImport mc = midi_import_bytes(smf(1, 480, ts2));
        check(!mc.ok && mc.code == "E_CHORD", "chord -> E_CHORD", mc.code + " " + mc.msg);
        check(mc.notes.empty(), "no notes emitted for chord file");
        check(mc.issues.size() == 2, "both simultaneous notes listed",
              std::to_string(mc.issues.size()));
        if (mc.issues.size() == 2) {
            check(mc.issues[0].kind == MidiIssueKind::Chord && mc.issues[0].index == 1 &&
                      mc.issues[0].pitch == 60 && mc.issues[0].at_us == 0 &&
                      mc.issues[0].hold_us == 500000,
                  "chord issue #1 C4 @0");
            check(mc.issues[1].kind == MidiIssueKind::Chord && mc.issues[1].index == 2 &&
                      mc.issues[1].pitch == 64 && mc.issues[1].at_us == 0 &&
                      mc.issues[1].hold_us == 500000,
                  "chord issue #2 E4 @0");
            check(midi_issue_reason(mc.issues[0]) ==
                      "与其他音符同时开始（和弦），本程序只支持单声部谱面",
                  "chord issue reason", midi_issue_reason(mc.issues[0]));
        }
        check(mc.msg == "第 1 个音符（C4）与其他音符同时开始（和弦）；本程序只支持单声部谱面，"
                        "请把同时按下的音错开或只保留一个后再导入",
              "chord message names note + single-voice rule", mc.msg);
        const std::string mrep = midi_error_report(mc, "chord.mid");
        check(has(mrep, "导入失败：第 1 个音符（C4）与其他音符同时开始（和弦）") &&
                  has(mrep, "违规音符（共 2 个，按出现顺序）：") &&
                  has(mrep, "第 2 个音符 · 00:00.000（0 ms）· E4（MIDI 64）· 与其他音符同时开始（和弦）"),
              "chord report lists both notes");

        // 不同轨道同音高同刻：重叠合并为 1 个音，不误报和弦
        Track t2;
        t2.on(0, 0, 60);
        t2.off(480, 0, 60);
        t2.end(480);
        Track t3;
        t3.on(0, 1, 60);
        t3.off(240, 1, 60);
        t3.end(240);
        std::vector<Track> same;
        same.push_back(t2);
        same.push_back(t3);
        const MidiImport ms = midi_import_bytes(smf(1, 480, same));
        check(ms.ok && ms.notes.size() == 1 && ms.notes[0].at == 0 && ms.notes[0].hold == 500000,
              "same pitch across tracks merges, not a chord",
              ms.code + " " + std::to_string(ms.notes.size()));

        // 同刻不同音高位于同一轨道不同通道：同样按和弦拒绝
        Track t4;
        t4.tempo(0, 500000);
        t4.on(0, 0, 60);
        t4.on(0, 1, 67);
        t4.off(480, 0, 60);
        t4.off(480, 1, 67);
        t4.end(480);
        const MidiImport m4 = midi_import_bytes(one_tempo_track(t4));
        check(!m4.ok && m4.code == "E_CHORD" && m4.issues.size() == 2 &&
                  m4.issues[0].pitch == 60 && m4.issues[1].pitch == 67,
              "same-track two-channel chord rejected",
              m4.code + " " + std::to_string(m4.issues.size()));
    }

    // ---------------------------------------------------------------- 9. 时间轴上限（与 .xbgd 一致：10 小时）
    std::printf("[9] timeline limit (E_TIME, shared with .xbgd 10h cap)\n");
    {
        // 极慢速度 0xFFFFFF µs/拍（480 division）：1200000 tick ≈ 41943 秒 > 10 小时
        Track tl;
        tl.tempo(0, 0xFFFFFF);
        tl.on(0, 0, 60);
        tl.off(1200000, 0, 60);
        tl.end(1200000);
        const MidiImport ml = midi_import_bytes(one_tempo_track(tl));
        check(!ml.ok && ml.code == "E_TIME" && has(ml.msg, "10 小时"),
              "over 10h MIDI timeline -> E_TIME", ml.code + " " + ml.msg);

        // 上限内（3000 tick 在 480 division、120BPM 下只有 3.125 秒）仍正常导入
        Track to;
        to.on(0, 0, 60);
        to.off(3000, 0, 60);
        to.end(3000);
        const MidiImport mo = midi_import_bytes(one_tempo_track(to));
        check(mo.ok && mo.notes.size() == 1 && mo.notes[0].hold == 3125000,
              "normal timeline still imports", mo.code + " " + std::to_string(mo.notes.size()));
    }

    std::printf("\n%s (%d failures)\n", g_fail == 0 ? "ALL PASS" : "FAILED", g_fail);
    return g_fail == 0 ? 0 : 1;
}

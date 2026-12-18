// test_midi.cpp —— MIDI 导入（smf 解析 / C4 白键校验 / 错误清单 / 谱面构建）自检
//
// 构建：build-test.bat；正例用自制公有领域样本 tests/fixtures/twinkle.mid（由 tools/gen_midi_fixture.py 生成），
// 反例在代码里手工构造（E_RANGE / E_BLACK / E_HANG / E_EMPTY / Format 2 / 截断 / 变速 / 重叠）。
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
        check(c.notes.size() == 42, "chart 42 notes");
        check(c.meta_extra.size() == 4, "4 meta lines", std::to_string(c.meta_extra.size()));
        const std::string text = chart_serialize(c);
        check(has(text, "mode: event"), "serialized as event mode");
        check(has(text, "source: twinkle.mid"), "header source: emitted");
        check(has(text, "imported: 2026-12-16T17:30"), "header imported: emitted");
        check(has(text, "midi: format0 tracks1 tempo120"), "header midi: emitted");
        check(has(text, "quantize: none"), "header quantize: none emitted");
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
    std::printf("[4] E_RANGE (out-of-C4-range rejected with located list)\n");
    {
        Track tr;
        tr.tempo(0, 500000);
        tr.on(0, 0, 60);
        tr.off(240, 0, 60);       // 0ms
        tr.on(480, 0, 59);        // 500ms B3
        tr.off(720, 0, 59);
        tr.on(960, 0, 72);        // 1000ms C5
        tr.off(1200, 0, 72);
        tr.on(1440, 0, 48);       // 1500ms C3
        tr.off(1680, 0, 48);
        tr.on(1920, 0, 71);       // 2000ms B4 white
        tr.off(2160, 0, 71);
        tr.end(2160);
        const MidiImport mi = midi_import_bytes(one_tempo_track(tr));
        check(!mi.ok, "rejected");
        check(mi.code == "E_RANGE", "code E_RANGE", mi.code);
        check(mi.issues.size() == 3, "3 issues", std::to_string(mi.issues.size()));
        check(mi.msg == "第 2 个音符超出 C4 音域（当前 B3），请改用 C4–B4 范围内的白键 MIDI",
              "first message", mi.msg);
        if (mi.issues.size() == 3) {
            check(mi.issues[0].index == 2 && mi.issues[0].pitch == 59 &&
                      mi.issues[0].at_us == 500000 && mi.issues[0].kind == MidiIssueKind::Range,
                  "issue #2 B3 @500000us");
            check(mi.issues[1].index == 3 && mi.issues[1].pitch == 72 &&
                      mi.issues[1].at_us == 1000000,
                  "issue #3 C5 @1000000us");
            check(mi.issues[2].index == 4 && mi.issues[2].pitch == 48 &&
                      mi.issues[2].at_us == 1500000,
                  "issue #4 C3 @1500000us");
        }
        const std::string rep = midi_error_report(mi, "bad-range.mid");
        check(has(rep, "第 4 个音符 · 00:01.500（1500 ms）· C3（MIDI 48）· 超出 C4 音域（当前 C3）"),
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
            check(mi.notes[0].lane == 0 && mi.notes[0].at == 0 && mi.notes[0].hold == 500000,
                  "C4 0..500ms via vel0 off",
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

    std::printf("\n%s (%d failures)\n", g_fail == 0 ? "ALL PASS" : "FAILED", g_fail);
    return g_fail == 0 ? 0 : 1;
}

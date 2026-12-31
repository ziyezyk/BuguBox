// test_chart_export.cpp —— .xbgd 逆向导出 MIDI / JSON 自检
//
// 构建：build-test.bat；全部样本在代码里构造，不依赖真实曲目文件。
#include <cmath>
#include <cstdio>
#include <string>

#include "chart_export.h"
#include "json_chart.h"
#include "midi_import.h"
#include "score.h"
#include "test_common.h"

using namespace testutil;

using namespace xg;

static bool has(const std::string& s, const std::string& sub) {
    return s.find(sub) != std::string::npos;
}

static size_t count_sub(const std::string& s, const std::string& sub) {
    size_t n = 0, p = 0;
    while ((p = s.find(sub, p)) != std::string::npos) {
        ++n;
        p += sub.size();
    }
    return n;
}

static Chart parse_ok(const std::string& text) {
    Chart c;
    const ParseResult pr = chart_parse(text, c);
    if (!pr.ok) std::printf("  (parse failed line %d: %s)\n", pr.line, pr.msg.c_str());
    return c;
}

int main() {
    // ---------------------------------------------------------------- 1. MIDI：网格谱导出并可再导入
    std::printf("[1] MIDI export: grid chart -> SMF format 0 -> re-import\n");
    {
        const Chart c = parse_ok(
            "title: 测试曲\n"
            "bpm: 120\n"
            "step: 4\n"
            "lead: 2000ms\n"
            "1 2 3 1 | 1 2 3 1\n");
        ExportMeta meta;
        meta.title = "测试曲";
        std::string bytes;
        const ChartExportResult r = chart_export_midi_bytes(c, meta, bytes);
        check(r.ok && r.code.empty(), "export ok", r.code + " " + r.msg);
        check(r.notes == 8 && r.bytes == bytes.size(), "8 notes / size",
              std::to_string(r.notes) + "/" + std::to_string(bytes.size()));
        check(bytes.size() > 22 && bytes.compare(0, 4, "MThd") == 0 &&
                  bytes.compare(14, 4, "MTrk") == 0,
              "MThd + MTrk header");
        // Format 0 / 1 track / 480 division
        check((unsigned char)bytes[8] == 0 && (unsigned char)bytes[9] == 0 &&
                  (unsigned char)bytes[10] == 0 && (unsigned char)bytes[11] == 1 &&
                  (unsigned char)bytes[12] == 1 && (unsigned char)bytes[13] == 0xE0,
              "format 0, 1 track, division 480");
        // C4 白键：A 键（60）出现 4 次，全部 8 个 note-on 的状态字节都是 0x90，不出现 C5 音高
        check(count_sub(bytes, std::string("\x90\x3c", 2)) == 4, "4 A-key note-on at C4 (60)",
              std::to_string(count_sub(bytes, std::string("\x90\x3c", 2))));
        check(count_sub(bytes, std::string("\x90", 1)) == 8, "8 note-on events total",
              std::to_string(count_sub(bytes, std::string("\x90", 1))));
        check(count_sub(bytes, std::string("\x90\x48", 2)) == 0 &&
                  count_sub(bytes, std::string("\x48\x60", 2)) == 0,
              "no C5 note-on");
        // 插入速度事件前应含 FF 51 03 07 A1 20（120 BPM = 500000us）
        check(has(bytes, std::string("\xff\x51\x03\x07\xa1\x20", 6)), "tempo meta 500000us");
        check(has(bytes, std::string("\xff\x03", 2) + std::string(1, (char)9) + "测试曲"),
              "track name meta title");

        const MidiImport mi = midi_import_bytes(bytes);
        check(mi.ok, "re-import via midi_import_bytes ok", mi.code + " " + mi.msg);
        check(!mi.variable_tempo && std::fabs(mi.bpm - 120.0) < 0.01, "bpm 120 single tempo",
              std::to_string(mi.bpm));
        check(mi.notes.size() == 8, "re-import 8 notes", std::to_string(mi.notes.size()));
        const int want_lane[8] = {0, 1, 2, 0, 0, 1, 2, 0};
        bool lanes_ok = mi.notes.size() == 8;
        for (size_t i = 0; i < mi.notes.size() && lanes_ok; ++i) {
            const int64_t want_at = (int64_t)i * 500000;
            if (mi.notes[i].lane != want_lane[i] || std::llabs(mi.notes[i].at - want_at) > 1000 ||
                std::llabs(mi.notes[i].hold - kTapHoldUs) > 1000)
                lanes_ok = false;
        }
        check(lanes_ok, "lanes / 500ms grid / tap hold preserved (within 1ms)");

        const Chart mc = midi_import_chart(mi, "测试曲", "t.mid", "2026-12-21T15:00");
        check(mc.notes.size() == 8 && mc.notes[0].lane == 0 && mc.notes[0].at == 0 &&
                  mc.notes[1].at == 500000,
              "midi_import_chart roundtrip");
    }

    // ---------------------------------------------------------------- 2. MIDI：重叠截断、和弦、空谱、非整数 BPM
    std::printf("[2] MIDI export: overlap clipping, chords, errors, fractional bpm\n");
    {
        // 同轨重叠：前音截到后音起点，导出后可再导入
        Chart c;
        c.title = "overlap";
        c.bpm = 120.0;
        c.notes = {
            Note{0, 0, 500000, -1, -1},
            Note{0, 300000, 200000, -1, -1},   // 同轨（同音高）重叠：前音应截到 300ms
        };
        std::string bytes;
        const ChartExportResult r = chart_export_midi_bytes(c, ExportMeta{}, bytes);
        check(r.ok, "overlapping same-lane chart exports ok", r.code + " " + r.msg);
        const MidiImport mi = midi_import_bytes(bytes);
        check(mi.ok && mi.notes.size() == 2, "re-import 2 notes", mi.code + " " + mi.msg);
        if (mi.notes.size() == 2) {
            check(mi.notes[0].lane == 0 && mi.notes[0].at == 0 &&
                      std::llabs(mi.notes[0].hold - 300000) < 1000,
                  "same-lane overlap clipped to 300ms", std::to_string(mi.notes[0].hold));
            check(mi.notes[1].lane == 0 && std::llabs(mi.notes[1].at - 300000) < 1000 &&
                      std::llabs(mi.notes[1].hold - 200000) < 1000,
                  "next same-lane note kept at 300ms",
                  std::to_string(mi.notes[1].lane) + "@" + std::to_string(mi.notes[1].at) + "/" +
                      std::to_string(mi.notes[1].hold));
        }

        // 和弦（跨轨同刻）：MIDI 可导出，但导入端按单声部策略拒绝（E_CHORD）
        Chart ch;
        ch.title = "chord";
        ch.bpm = 120.0;
        ch.notes = {
            Note{0, 0, 500000, -1, -1},
            Note{2, 0, 200000, -1, -1},
            Note{0, 300000, 200000, -1, -1},
        };
        std::string bch;
        const ChartExportResult rc = chart_export_midi_bytes(ch, ExportMeta{}, bch);
        check(rc.ok, "polyphonic chart exports ok", rc.code + " " + rc.msg);
        const MidiImport mch = midi_import_bytes(bch);
        check(!mch.ok && mch.code == "E_CHORD" && mch.issues.size() == 2 &&
                  mch.issues[0].kind == MidiIssueKind::Chord &&
                  mch.issues[1].kind == MidiIssueKind::Chord && mch.notes.empty(),
              "exported chord rejected on import as E_CHORD (single-voice policy)",
              mch.code + " " + mch.msg + " issues=" + std::to_string(mch.issues.size()));

        // 同一轨道同时开始 → 拒绝
        Chart dup;
        dup.bpm = 120.0;
        dup.notes = {Note{1, 0, 100000, -1, -1}, Note{1, 0, 100000, -1, -1}};
        std::string b2;
        const ChartExportResult rd = chart_export_midi_bytes(dup, ExportMeta{}, b2);
        check(!rd.ok && rd.code == "E_CHORD" && has(rd.msg, "同时开始"), "duplicate same-lane start rejected",
              rd.code + " " + rd.msg);
        Chart empty;
        empty.notes.clear();
        const ChartExportResult re = chart_export_midi_bytes(empty, ExportMeta{}, b2);
        check(!re.ok && re.code == "E_EMPTY", "empty chart rejected", re.code);

        // 时刻 / 时值越界：负时值、结束时刻超过 10 小时、hold 溢出都必须拒绝（不产生有符号溢出）
        Chart bad_hold;
        bad_hold.bpm = 120.0;
        bad_hold.notes = {Note{0, 0, -1, -1, -1}};
        const ChartExportResult rh = chart_export_midi_bytes(bad_hold, ExportMeta{}, b2);
        check(!rh.ok && rh.code == "E_TIME", "negative hold rejected for MIDI", rh.code + " " + rh.msg);
        Chart over_time;
        over_time.bpm = 120.0;
        over_time.notes = {
            Note{0, int64_t(9) * 3600 * 1000000, int64_t(2) * 3600 * 1000000, -1, -1}};
        const ChartExportResult ro = chart_export_midi_bytes(over_time, ExportMeta{}, b2);
        check(!ro.ok && ro.code == "E_TIME", "at+hold over 10h rejected for MIDI",
              ro.code + " " + ro.msg);
        Chart huge_hold;
        huge_hold.bpm = 120.0;
        huge_hold.notes = {Note{0, 0, int64_t(0x7FFFFFFFFFFFFFFFLL), -1, -1}};
        const ChartExportResult rmax = chart_export_midi_bytes(huge_hold, ExportMeta{}, b2);
        check(!rmax.ok && rmax.code == "E_TIME", "hold overflow rejected for MIDI",
              rmax.code + " " + rmax.msg);

        Chart frac;
        frac.title = "frac";
        frac.bpm = 123.5;
        frac.notes = {Note{0, 0, 250000, -1, -1}, Note{4, 500000, 250000, -1, -1}};
        const ChartExportResult rf = chart_export_midi_bytes(frac, ExportMeta{}, b2);
        const MidiImport mf = midi_import_bytes(b2);
        check(rf.ok && mf.ok && std::fabs(mf.bpm - 123.5) < 0.01 && mf.notes.size() == 2,
              "fractional bpm 123.5 survives MIDI roundtrip",
              rf.code + " " + std::to_string(mf.bpm));
    }

    // ---------------------------------------------------------------- 3. JSON：网格谱（单音占一格 + 长按）
    std::printf("[3] JSON export: grid chart taps become one-grid durations, ties kept\n");
    {
        const Chart c = parse_ok(
            "title: 两只老虎片段\n"
            "bpm: 108\n"
            "step: 4\n"
            "1 2 3 1 | 3 4 5~\n");
        ExportMeta meta;
        meta.title = "两只老虎片段";
        meta.subtitle = "儿歌出处";
        meta.author = "tester";
        meta.instrument = "recorder";
        meta.notes = "说明一行";
        meta.tags = {"儿歌", "入门"};
        meta.difficulty = 2;
        std::string js;
        const ChartExportResult r = chart_export_json_bytes(c, meta, js);
        check(r.ok && r.code.empty(), "export ok", r.code + " " + r.msg);
        check(r.bpm == 108 && r.bars == 2 && r.beats == 8, "bpm 108, 2 bars, 8 beats",
              std::to_string(r.bpm) + "/" + std::to_string(r.bars) + "/" + std::to_string(r.beats));
        check(r.max_shift_ms < 1.0 && r.fallback_beats == 0 && r.truncated_holds == 0,
              "grid chart snaps with <1ms shift",
              std::to_string(r.max_shift_ms) + "/" + std::to_string(r.fallback_beats));
        check(has(js, "\"sheet\": \"A S D A | D F J - |\""), "sheet tokens", js);
        check(has(js, "\"bpm\": 108") && has(js, "\"title\": \"两只老虎片段\"") &&
                  has(js, "\"instrument\": \"recorder\"") && has(js, "\"subtitle\": \"儿歌出处\"") &&
                  has(js, "\"author\": \"tester\"") && has(js, "\"notes\": \"说明一行\"") &&
                  has(js, "\"tags\": [\"儿歌\", \"入门\"]") && has(js, "\"difficulty\": 2"),
              "metadata fields emitted", js);

        // 再导入：起点与轨道一致，末音保持 2 拍 ≈ 1111ms
        const JsonChartImport ji = json_chart_import_bytes(js, "fallback", "x.json", "t");
        check(ji.ok, "exported JSON re-imports ok", ji.code + " " + ji.msg);
        bool starts_ok = ji.ok && ji.chart.notes.size() == 7;
        for (size_t i = 0; starts_ok && i < 6; ++i) {
            const int64_t want_at = (int64_t)std::llround((double)i * 60000000.0 / 108.0);
            if (ji.chart.notes[i].lane != c.notes[i].lane ||
                std::llabs(ji.chart.notes[i].at - want_at) > 1000)
                starts_ok = false;
        }
        check(starts_ok, "7 notes, lanes and starts preserved (within 1ms)");
        if (ji.ok && ji.chart.notes.size() == 7) {
            const int64_t want_hold = (int64_t)std::llround(2.0 * 60000000.0 / 108.0);
            check(std::llabs(ji.chart.notes[6].hold - want_hold) <= 1000,
                  "last tied note holds 2 beats (~1111ms)",
                  std::to_string(ji.chart.notes[6].hold) + " vs " + std::to_string(want_hold));
        }
        check(has(ji.chart.preamble.empty() ? std::string() : ([&] {
                      std::string all;
                      for (auto& l : ji.chart.preamble) all += l + "\n";
                      return all;
                  })(), "# 乐器：recorder"),
              "metadata survives re-import via comments");
    }

    // ---------------------------------------------------------------- 4. JSON：事件谱往返（连音 / 附点 / 十六分 / 休止）
    std::printf("[4] JSON export: event chart roundtrip ([AS] [A-J] [SSAA] ties / rests)\n");
    {
        const std::string src =
            "{\"title\":\"往返\",\"bpm\":120,"
            "\"sheet\":\"0 0 | [AS] [K0] J - | [A-J] [SSAA] S - | 0 [K0] [AS] 0\"}";
        const JsonChartImport ji0 = json_chart_import_bytes(src, "f", "a.json", "t");
        check(ji0.ok, "source JSON imports", ji0.code + " " + ji0.msg);
        std::string js;
        const ChartExportResult r = chart_export_json_bytes(ji0.chart, ExportMeta{}, js);
        check(r.ok, "event chart exports ok", r.code + " " + r.msg);
        check(r.fallback_beats == 0 && r.max_shift_ms <= 10.0, "no fallback, within tolerance",
              std::to_string(r.fallback_beats) + "/" + std::to_string(r.max_shift_ms));
        check(has(js, "\"sheet\": \"[AS] [K0] J - | [A-J] [SSAA] S - | 0 [K0] [AS] 0 |\""),
              "sheet roundtrip compact tokens", js);
        const JsonChartImport ji1 = json_chart_import_bytes(js, "f", "b.json", "t");
        check(ji1.ok && ji1.chart.notes.size() == ji0.chart.notes.size(), "re-import same note count",
              ji1.code + " " + ji1.msg + " " + std::to_string(ji1.chart.notes.size()) + "/" +
                  std::to_string(ji0.chart.notes.size()));
        bool same = ji1.ok && ji1.chart.notes.size() == ji0.chart.notes.size();
        for (size_t i = 0; same && i < ji0.chart.notes.size(); ++i) {
            const Note& a = ji0.chart.notes[i];
            const Note& b = ji1.chart.notes[i];
            if (a.lane != b.lane || std::llabs(a.at - b.at) > 2000 ||
                std::llabs(a.hold - b.hold) > 2000)
                same = false;
        }
        check(same, "every note lane / start / hold matches within 2ms");
    }

    // ---------------------------------------------------------------- 5. JSON：错误路径与单声部截短
    std::printf("[5] JSON export: errors (bpm / chord / grid collision) and single-voice trim\n");
    {
        Chart frac;
        frac.title = "frac";
        frac.bpm = 143.5;
        frac.notes = {Note{0, 0, 200000, -1, -1}};
        std::string js;
        ChartExportResult r = chart_export_json_bytes(frac, ExportMeta{}, js);
        check(!r.ok && r.code == "E_BPM" && has(r.msg, "整数") && has(r.msg, "143.5"),
              "fractional bpm rejected for JSON", r.code + " " + r.msg);

        Chart chord;
        chord.bpm = 120.0;
        chord.event_mode = true;
        chord.notes = {Note{0, 0, 300000, -1, -1}, Note{2, 0, 300000, -1, -1}};
        r = chart_export_json_bytes(chord, ExportMeta{}, js);
        check(!r.ok && r.code == "E_CHORD" && has(r.msg, "单声部") && has(r.msg, "第 1 个音符") &&
                  has(r.msg, "第 2 个音符"),
              "simultaneous chord rejected with note indices", r.code + " " + r.msg);

        Chart near;
        near.bpm = 120.0;
        near.event_mode = true;
        near.notes = {Note{0, 0, 100000, -1, -1}, Note{1, 5000, 100000, -1, -1}};
        r = chart_export_json_bytes(near, ExportMeta{}, js);
        check(!r.ok && r.code == "E_GRID", "too-close notes rejected after grid snap",
              r.code + " " + r.msg);

        Chart over;
        over.bpm = 120.0;
        over.event_mode = true;
        over.notes = {Note{0, 0, 1000000, -1, -1}, Note{1, 500000, 500000, -1, -1}};
        r = chart_export_json_bytes(over, ExportMeta{}, js);
        check(r.ok && r.truncated_holds == 1 && has(js, "\"sheet\": \"A S 0 0 |\""),
              "long hold crossing next onset trimmed to legato + counted",
              r.code + " " + r.msg + " " + js);

        Chart empty;
        r = chart_export_json_bytes(empty, ExportMeta{}, js);
        check(!r.ok && r.code == "E_EMPTY", "empty chart rejected for JSON", r.code);

        Chart json_bad;
        json_bad.bpm = 120.0;
        json_bad.event_mode = true;
        json_bad.notes = {Note{0, 0, -5, -1, -1}};
        r = chart_export_json_bytes(json_bad, ExportMeta{}, js);
        check(!r.ok && r.code == "E_TIME", "negative hold rejected for JSON", r.code + " " + r.msg);
        Chart json_over;
        json_over.bpm = 120.0;
        json_over.event_mode = true;
        json_over.notes = {
            Note{0, int64_t(9) * 3600 * 1000000, int64_t(2) * 3600 * 1000000, -1, -1}};
        r = chart_export_json_bytes(json_over, ExportMeta{}, js);
        check(!r.ok && r.code == "E_TIME", "at+hold over 10h rejected for JSON",
              r.code + " " + r.msg);
    }

    // ---------------------------------------------------------------- 6. JSON：超容差回退标注
    std::printf("[6] JSON export: out-of-tolerance beat reports fallback and max shift\n");
    {
        Chart c;
        c.title = "offgrid";
        c.bpm = 20.0;
        c.event_mode = true;
        c.notes = {Note{0, 0, 70000, -1, -1}, Note{3, 3000000, 300000, -1, -1}};
        std::string js;
        const ChartExportResult r = chart_export_json_bytes(c, ExportMeta{}, js);
        check(r.ok && r.fallback_beats >= 1 && r.max_shift_ms > 10.0,
              "fallback beat counted, max shift reported",
              std::to_string(r.fallback_beats) + " / " + std::to_string(r.max_shift_ms));
    }

    // ---------------------------------------------------------------- 7. 边界：末音贴曲末不丢音 / 多段变速导出
    std::printf("[7] JSON export: last-note tail boundary (H-3) and multi-tempo handling\n");
    {
        // 160 BPM：1 拍 = 375ms。末音起点 1117.5ms = 第 2 拍 + 0.9827 拍，
        // 旧实现 q_of() 会把起点吸附到总格数 S，导致末音静默丢失；现在多留 1 拍缓冲后应保留。
        Chart c;
        c.title = "tail";
        c.bpm = 160.0;
        c.event_mode = true;
        c.notes = {Note{0, 1117500, 1000, -1, -1}};
        std::string js;
        const ChartExportResult r = chart_export_json_bytes(c, ExportMeta{}, js);
        check(r.ok && r.notes == 1 && has(js, "\"sheet\": \"0 0 0 A |\""),
              "last note near beat line kept in output sheet (not dropped)",
              r.code + " " + r.msg + " " + js);
        const JsonChartImport ji = json_chart_import_bytes(js, "f", "tail.json", "t");
        check(ji.ok && ji.chart.notes.size() == 1 && ji.chart.notes[0].lane == 0,
              "re-imported tail chart contains the last note",
              ji.code + " " + std::to_string(ji.chart.notes.size()));

        // 多段变速：JSON 直接拒绝（E_TEMPO），MIDI 允许导出但置降级标记
        Chart mt;
        mt.title = "multi";
        mt.bpm = 120.0;
        mt.multi_tempo = true;
        mt.notes = {Note{0, 0, 250000, -1, -1}, Note{1, 500000, 250000, -1, -1}};
        std::string out;
        ChartExportResult rm = chart_export_json_bytes(mt, ExportMeta{}, out);
        check(!rm.ok && rm.code == "E_TEMPO" && has(rm.msg, "多段变速") && out.empty(),
              "multi-tempo chart rejected for JSON with E_TEMPO",
              rm.code + " " + rm.msg);
        rm = chart_export_midi_bytes(mt, ExportMeta{}, out);
        check(rm.ok && rm.multi_tempo_downgraded && !out.empty(),
              "multi-tempo chart exports MIDI with downgrade flag",
              rm.code + " " + rm.msg);

        // 普通单速谱不带降级标记
        Chart single;
        single.bpm = 120.0;
        single.notes = {Note{0, 0, 250000, -1, -1}};
        rm = chart_export_midi_bytes(single, ExportMeta{}, out);
        check(rm.ok && !rm.multi_tempo_downgraded, "single-tempo chart not flagged downgraded");
        // 多段变速谱的 JSON 与普通谱导出成功时都不应遗留上次输出
        out = "stale";
        rm = chart_export_json_bytes(mt, ExportMeta{}, out);
        check(!rm.ok && out.empty(), "failed export clears output buffer");
    }

    return finish();
}

// test_score.cpp —— 谱面解析 / 序列化 / 量化吸附 的自检
// 构建：见 build-test.bat；输出 PASS/FAIL 与具体数值
#include <cstdio>
#include <cmath>
#include <string>
#include <vector>

#include "score.h"
#include "test_common.h"

using namespace testutil;

using namespace xg;

static bool read_file(const char* path, std::string& out) {
    return file_read_all(from_u8(path), out);
}

static std::string nums(const std::vector<int64_t>& xs) {
    std::string out;
    for (size_t i = 0; i < xs.size(); ++i) {
        if (i) out += ",";
        out += std::to_string(xs[i]);
    }
    return out;
}

// 取正文（去掉注释行与空行），用于文本级往返比对
static std::string body_of(const std::string& text) {
    std::string out;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) nl = text.size();
        const std::string line = u8_trim(text.substr(pos, nl - pos));
        pos = nl + 1;
        if (line.empty() || line[0] == '#') continue;
        out += line;
        out += '\n';
    }
    return out;
}

static bool same_notes(const std::vector<Note>& a, const std::vector<Note>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i].lane != b[i].lane || a[i].at != b[i].at || a[i].hold != b[i].hold) return false;
    }
    return true;
}

int main() {
    std::printf("== xbgd 编谱器自检 ==\n");

    // ---------- 1. 解析随包测试谱 ----------
    std::printf("[1] charts/xiaoxingxing.xbgd (grid)\n");
    std::string grid_text;
    if (!read_file("charts/小星星.xbgd", grid_text)) {
        std::printf("  FAIL  cannot read chart file\n");
        return 1;
    }
    Chart grid_chart;
    ParseResult pr = chart_parse(grid_text, grid_chart);
    check(pr.ok, "parse ok", pr.msg);
    if (!pr.ok) return 1;
    check(grid_chart.notes.size() == 57, "57 notes",
          std::to_string(grid_chart.notes.size()));
    check(std::fabs(grid_chart.bpm - 104.0) < 0.01, "bpm 104", std::to_string(grid_chart.bpm));
    check(grid_chart.step == 4, "step 4", std::to_string(grid_chart.step));
    check(grid_chart.notes[0].lane == 0, "first lane = do(A)", std::to_string(grid_chart.notes[0].lane));
    check(grid_chart.notes[0].at == 0, "first at 0", std::to_string(grid_chart.notes[0].at));
    check(std::llabs(grid_chart.notes[0].hold - kTapHoldUs) < 2000, "first is tap 200ms",
          std::to_string(grid_chart.notes[0].hold));
    {
        // 第 7 个音是 5~（do re mi 那段的 so，二分音符 = 2 格）
        const int64_t grid = static_cast<int64_t>(std::llround(grid_chart.grid_us()));
        const int64_t h = grid_chart.notes[6].hold;
        check(std::llabs(h - 2 * grid) < 2000, "7th note holds 2 grids",
              std::to_string(h) + " vs " + std::to_string(2 * grid));
        // 最后一个音 1~4 = 4 格
        const int64_t hl = grid_chart.notes.back().hold;
        check(std::llabs(hl - 4 * grid) < 2000, "last note holds 4 grids",
              std::to_string(hl) + " vs " + std::to_string(4 * grid));
    }
    check(chart_fits_grid(grid_chart, nullptr), "fits grid", "");

    // ---------- 2. 网格往返 ----------
    std::printf("[2] grid round-trip\n");
    {
        const std::string again = chart_serialize(grid_chart);
        Chart back;
        ParseResult r2 = chart_parse(again, back);
        check(r2.ok, "reparse ok", r2.msg);
        check(same_notes(grid_chart.notes, back.notes), "notes identical", "");
        check(again.find("mode: event") == std::string::npos, "still grid format", "");
        // 文本级往返：正文必须逐字一致（换行位置、~ 写法都不许走样）
        check(body_of(again) == body_of(grid_text), "text identical (layout preserved)", "");
    }

    // ---------- 3. 事件格式往返 ----------
    std::printf("[3] event round-trip\n");
    {
        Chart ev = grid_chart;
        ev.event_mode = true;
        const std::string txt = chart_serialize(ev);
        check(txt.find("mode: event") != std::string::npos, "writes mode: event", "");
        check(txt.find("@") != std::string::npos, "writes @ lines", "");
        Chart back;
        ParseResult r3 = chart_parse(txt, back);
        check(r3.ok, "reparse ok", r3.msg);
        check(same_notes(ev.notes, back.notes), "notes identical", "");
    }

    // ---------- 4. 量化吸附（事件谱 → 网格） ----------
    std::printf("[4] quantize to grid\n");
    {
        Chart q;
        q.bpm = 120; q.step = 4;   // grid = 500ms
        Note a; a.lane = 0; a.at = 0; a.hold = kTapHoldUs;
        Note b; b.lane = 1; b.at = 500000; b.hold = kTapHoldUs;
        q.notes = {a, b};
        const int64_t err = chart_quantize_to_grid(q, 4, 40000);
        check(err == 0, "on-grid chart quantizes with 0 worst err", std::to_string(err));
        check(!q.event_mode, "quantized chart clears event_mode", "");

        // 偏差在容差内：被吸附并报告最大偏差
        Chart q2;
        q2.bpm = 120; q2.step = 8;
        Note c; c.lane = 0; c.at = 20000; c.hold = kTapHoldUs;   // 距 0 格 20ms
        q2.notes = {c};
        const int64_t err2 = chart_quantize_to_grid(q2, 8, 40000);
        check(err2 == 20000, "snaps within tolerance and reports worst err", std::to_string(err2));
        check(q2.notes[0].at == 0, "at snapped to grid", std::to_string(q2.notes[0].at));

        // 超出容差：拒绝且不改动原谱
        Chart q3 = q2;
        q3.notes[0].at = 60000;   // 距 0 格 60ms > 40ms
        const int64_t err3 = chart_quantize_to_grid(q3, 8, 40000);
        check(err3 < 0, "rejects off-grid beyond tolerance", std::to_string(err3));
        check(q3.notes[0].at == 60000 && !q3.event_mode,
              "rejected quantize leaves chart untouched", "");
    }
    {
        // 量化后重叠（两音吸入同一格）必须拒绝，且不改动原谱
        Chart ov;
        ov.bpm = 120; ov.step = 4;   // grid = 500ms
        Note a; a.lane = 0; a.at = 10000; a.hold = kTapHoldUs;
        Note b; b.lane = 1; b.at = 15000; b.hold = kTapHoldUs;
        ov.notes = {a, b};
        const int64_t err = chart_quantize_to_grid(ov, 4, 40000);
        check(err < 0, "rejects quantized overlap", std::to_string(err));
        check(ov.notes.size() == 2 && ov.notes[0].at == 10000 && ov.notes[1].at == 15000,
              "rejected quantize leaves chart untouched (overlap)", "");

        // 非法 step 拒绝
        Chart bad;
        bad.notes = {a};
        check(chart_quantize_to_grid(bad, 7, 40000) < 0, "invalid step rejected", "");

        // 网格非整毫秒时，量化结果仍统一取整到整毫秒
        Chart q5;
        q5.bpm = 135; q5.step = 8;
        Note m; m.lane = 0; m.at = 0; m.hold = kTapHoldUs;
        q5.notes = {m};
        const int64_t err5 = chart_quantize_to_grid(q5, 8, 40000);
        check(err5 >= 0 && q5.notes[0].at % 1000 == 0 && q5.notes[0].hold % 1000 == 0,
              "quantized times rounded to whole ms",
              std::to_string(err5) + " / " + std::to_string(q5.notes[0].at) + " / " +
                  std::to_string(q5.notes[0].hold));
    }

    // ---------- 5b. 整毫秒取整 ----------
    std::printf("[5b] whole-ms rounding\n");
    {
        Note a; a.lane = 0; a.at = 100400; a.hold = 50500;   // -> 100000 / 51000
        Note b; b.lane = 1; b.at = 200400; b.hold = 280400;  // -> 200000 / 280000
        std::vector<Note> ns{a, b};
        notes_round_ms(ns);
        check(ns[0].at == 100000 && ns[0].hold == 51000 && ns[1].at == 200000 &&
                  ns[1].hold == 280000,
              "rounds at/hold to whole ms", nums({ns[0].at, ns[0].hold, ns[1].at, ns[1].hold}));

        // 原本跨轨重叠保持原样（不被串行化）
        Note c; c.lane = 0; c.at = 0; c.hold = 500000;
        Note d; d.lane = 1; d.at = 250000; d.hold = 500000;
        std::vector<Note> ov{c, d};
        notes_round_ms(ov);
        check(ov[0].at == 0 && ov[1].at == 250000, "pre-existing overlap preserved", "");

        // 取整不制造重叠（原 1501..3002 / 3002..4002）：优先裁短前音、保住后音起点
        Note e; e.lane = 0; e.at = 1501; e.hold = 1501;
        Note f; f.lane = 1; f.at = 3002; f.hold = 1000;
        std::vector<Note> risky{e, f};
        notes_round_ms(risky);
        check(risky[0].at == 2000 && risky[0].hold == 1000 && risky[1].at == 3000 &&
                  risky[1].at >= risky[0].at + risky[0].hold,
              "rounding never introduces overlap (trim previous hold)",
              nums({risky[0].at, risky[0].hold, risky[1].at, risky[1].hold}));

        // 一长串首尾相接的 187.5ms 音（160 BPM 八分音符）不再被 1ms 级联顺延
        std::vector<Note> chain;
        for (int i = 0; i < 8; ++i) chain.push_back(Note{i % 7, (int64_t)std::llround(i * 187500.0), 187500, -1, -1});
        notes_round_ms(chain);
        check(chain[0].at == 0 && chain[1].at == 188000 && chain[2].at == 375000 &&
                  chain[3].at == 563000 && chain[7].at == 1313000 && chain[7].at <= 1313000,
              "gapless chain keeps onset grid (no cumulative drift)",
              nums({chain[1].at, chain[2].at, chain[3].at, chain[7].at}));

        // 7k 事件谱的跨轨同刻多音（和弦）保留原样：取整不把它串行化（单声部约束由
        // 导入 / 编辑 / 导出端负责；未来支持和弦玩法依赖解析层这一容忍，见审查报告 M1）
        Chart ch;
        ParseResult rc = chart_parse(
            "title: c\nmode: event\n\n@100.4 1 200.4\n@100.4 2 300.6\n@300.6 3 100.2\n", ch);
        const bool chord_ok = rc.ok && ch.notes.size() == 3 && ch.notes[0].lane == 0 &&
                              ch.notes[1].lane == 1 && ch.notes[2].lane == 2 &&
                              ch.notes[0].at == 100000 && ch.notes[1].at == 100000 &&
                              ch.notes[2].at == 301000 && ch.notes[0].hold == 200000 &&
                              ch.notes[1].hold == 301000 && ch.notes[2].hold == 100000;
        std::string chord_info = rc.msg;
        if (ch.notes.size() == 3)
            chord_info += " " + nums({ch.notes[0].at, ch.notes[1].at, ch.notes[2].at,
                                      ch.notes[0].hold, ch.notes[1].hold, ch.notes[2].hold});
        check(chord_ok, "7k event chord preserved through ms rounding", chord_info);

        // 读取带小数事件行的谱面也统一取整到整毫秒
        Chart c2;
        ParseResult rp = chart_parse("title: t\nmode: event\n@100.4 1 200.6\n", c2);
        check(rp.ok && c2.notes.size() == 1 && c2.notes[0].at == 100000 &&
                  c2.notes[0].hold == 201000,
              "chart_parse rounds decimal event times to whole ms",
              rp.msg + " " + nums({c2.notes.empty() ? -1 : c2.notes[0].at,
                                   c2.notes.empty() ? -1 : c2.notes[0].hold}));
    }

    // ---------- 6. 错误路径 ----------
    std::printf("[6] error paths\n");
    {
        Chart c;
        ParseResult r = chart_parse("title: x\ntitle: y\n8 8 8\n", c);
        check(!r.ok, "bad token rejected", r.msg);
        ParseResult r2b = chart_parse("bpm: 0\n1 2 3\n", c);
        check(!r2b.ok, "bpm 0 rejected", r2b.msg);
        ParseResult r3b = chart_parse("step: 7\n1 2 3\n", c);
        check(!r3b.ok, "step 7 rejected", r3b.msg);
        ParseResult r4b = chart_parse("# empty\n", c);
        check(!r4b.ok, "empty chart rejected", r4b.msg);
        ParseResult r5 = chart_parse("@100 8 200\n", c);
        check(!r5.ok, "lane 8 rejected", r5.msg);
        ParseResult r6 = chart_parse("@100 1 200 2 0 extra\n", c);
        check(!r6.ok, "extra event token rejected", r6.msg);
        ParseResult r6b = chart_parse("mode: event\n@100 1~2abc 200\n", c);
        check(!r6b.ok, "tail garbage in hold slots rejected", r6b.msg);
        ParseResult r6c = chart_parse("fold: 4\nmode: event\n@100 1 200 1 -2147483649\n", c);
        check(!r6c.ok, "merge_group below INT_MIN rejected", r6c.msg);
        ParseResult r7 = chart_parse("@100 1 200 9 0\n", c);
        check(!r7.ok, "out-of-range view rejected", r7.msg);
        Chart fv;
        ParseResult r8 = chart_parse("fold: 4\nmode: event\n@100 1 200 3 0\n", fv);
        check(r8.ok && fv.notes.size() == 1 && fv.notes[0].view == 2 && fv.notes[0].merge_group == 0,
              "valid folded event line parses (view/merge_group)", r8.msg);
        {
            Chart fbad;
            ParseResult r9 = chart_parse("fold: 4\nmode: event\n@100 1 200 5\n", fbad);
            check(!r9.ok && r9.line == 3, "folded view >= fold_keys rejected with line", r9.msg);
            ParseResult r10 = chart_parse("fold: 4\nmode: event\n@100 5 200\n", fbad);
            check(!r10.ok && r10.line == 3, "folded default view (lane 5) >= fold_keys rejected",
                  r10.msg);
            Chart fok;
            ParseResult r11 = chart_parse("fold: 4\nmode: event\n@100 3 200\n@500 4 200 4\n", fok);
            check(r11.ok && fok.notes.size() == 2 && fok.notes[0].view == -1 &&
                      fok.notes[1].view == 3,
                  "folded default view and max view accepted", r11.msg);
            Chart f7;
            ParseResult r12 = chart_parse("fold: 7\nmode: event\n@100 7 200 7\n", f7);
            check(r12.ok && f7.notes.size() == 1 && f7.notes[0].lane == 6 &&
                      f7.notes[0].view == -1,
                  "fold 7 (plain 7k) ignores view, normalizes to lane", r12.msg);
            // 普通 7 键谱不支持显示轨与合并长按：旧文件里残留的第 4/5 段（view / merge_group）
            // 解析时一律忽略并归一为缺省，避免遮蔽改键位或让普通谱出现合并长条。
            Chart nm;
            ParseResult r13 = chart_parse(
                "fold: 7\nmode: event\n@100 3 200 1 0\n@400 3 200 1 0\n", nm);
            check(r13.ok && nm.notes.size() == 2 && nm.notes[0].lane == 2 &&
                      nm.notes[0].view == -1 && nm.notes[0].merge_group == -1 &&
                      nm.notes[1].lane == 2 && nm.notes[1].view == -1 &&
                      nm.notes[1].merge_group == -1,
                  "plain 7k event: stale view/merge_group ignored and normalized to -1",
                  r13.msg);
            const std::string nser = chart_serialize(nm);
            check(nser.find("@100 3 200\n") != std::string::npos &&
                      nser.find("@400 3 200\n") != std::string::npos,
                  "plain 7k event: writer emits only 3 fields per note", nser);
            Chart nrt;
            ParseResult r14 = chart_parse(nser, nrt);
            check(r14.ok && nrt.notes.size() == 2 && nrt.notes[0].view == -1 &&
                      nrt.notes[0].lane == 2 && nrt.notes[0].merge_group == -1,
                  "plain 7k event: serialize round-trip stays plain", r14.msg);
        }
        {
            // 布谷快跑：fold: 2 + fold_style: horizontal
            Chart h2;
            ParseResult rh = chart_parse(
                "fold: 2\nfold_style: horizontal\nmode: event\n@100 1 200 1\n", h2);
            check(rh.ok && h2.fold_keys == 2 && h2.fold_horizontal,
                  "fold_style horizontal accepted with fold: 2", rh.msg);
            Chart hv;
            ParseResult rv = chart_parse(
                "fold: 2\nfold_style: vertical\nmode: event\n@100 1 200 1\n", hv);
            check(rv.ok && hv.fold_keys == 2 && !hv.fold_horizontal,
                  "fold_style vertical keeps vertical layout", rv.msg);
            Chart hd;
            ParseResult rd = chart_parse(
                "fold: 2\nfold_style: default\nmode: event\n@100 1 200 1\n", hd);
            check(rd.ok && !hd.fold_horizontal, "fold_style default keeps vertical layout",
                  rd.msg);
            Chart hx;
            ParseResult rx = chart_parse(
                "fold: 4\nfold_style: horizontal\nmode: event\n@100 1 200 1\n", hx);
            check(!rx.ok, "fold_style horizontal rejected unless fold: 2", rx.msg);
            Chart hy;
            ParseResult ry = chart_parse(
                "fold: 2\nfold_style: sideways\nmode: event\n@100 1 200 1\n", hy);
            check(!ry.ok, "unknown fold_style rejected", ry.msg);
            const std::string ser = chart_serialize(h2);
            check(ser.find("fold_style: horizontal") != std::string::npos,
                  "horizontal 2k serialized with fold_style header");
            Chart hrt;
            ParseResult rr = chart_parse(ser, hrt);
            check(rr.ok && hrt.fold_keys == 2 && hrt.fold_horizontal,
                  "horizontal 2k round-trips through serialize/parse", rr.msg);
            Chart v2;
            ParseResult rv2 = chart_parse("fold: 2\nmode: event\n@100 1 200 1\n", v2);
            check(rv2.ok && chart_serialize(v2).find("fold_style") == std::string::npos,
                  "vertical folded chart omits fold_style header");
        }

        // NaN / Inf / 超大数值 / 小数整数字段：一律拒绝，不发生溢出或未定义行为
        check(!chart_parse("bpm: nan\n1 2 3\n", c).ok, "bpm nan rejected");
        check(!chart_parse("bpm: inf\n1 2 3\n", c).ok, "bpm inf rejected");
        check(!chart_parse("step: 4.5\n1 2 3\n", c).ok, "fractional step rejected");
        check(!chart_parse("fold: 4.5\n1 2 3\n", c).ok, "fractional fold rejected");
        check(!chart_parse("lead: 1e300\n1 2 3\n", c).ok, "huge lead rejected");
        check(!chart_parse("lead: inf\n1 2 3\n", c).ok, "inf lead rejected");
        check(!chart_parse("@1e18 1 200\n", c).ok, "huge at rejected");
        check(!chart_parse("@100 1 1e18\n", c).ok, "huge hold rejected");
        check(!chart_parse("@100 1 200 nan\n", c).ok, "nan view rejected");
        check(!chart_parse("@100 1 200 1 nan\n", c).ok, "nan merge group rejected");
        check(!chart_parse("@100 3.7 200\n", c).ok, "fractional lane rejected");
        check(!chart_parse("@0 1 200 1 999999\n", c).ok, "merge group >= note count rejected");
        {
            Chart gok;
            ParseResult rg = chart_parse("@0 1 200 1 1\n@500 2 200 1 1\n", gok);
            check(rg.ok && gok.notes.size() == 2 && gok.notes[0].merge_group == -1 &&
                      gok.notes[1].merge_group == -1,
                  "plain 7k ignores merge group < note count", rg.msg);
        }
        {
            Chart badg;
            ParseResult rbadg = chart_parse("title: x\n@0 1 200 1 5\n", badg);
            check(!rbadg.ok && rbadg.line == 2, "oversized merge group reports line", rbadg.msg);
        }
    }

    // ---------- 5c. 网格写法边界：不能无声改时长 / 格数 / 时刻 ----------
    std::printf("[5c] grid format boundary guards\n");
    {
        // hold = 280ms + 1ms（旧 <=1000us 容差边界）：不能再当单音写回而丢 1ms
        Chart b;
        b.bpm = 120; b.step = 8;   // grid = 250ms
        Note n; n.lane = 0; n.at = 0; n.hold = kTapHoldUs + 1000;
        b.notes = {n};
        check(!chart_fits_grid(b, nullptr), "tap tolerance boundary rejected (281ms hold)");
        const std::string txt = chart_serialize(b);
        check(txt.find("mode: event") != std::string::npos,
              "281ms hold falls back to event format", txt);
        Chart back;
        ParseResult pr2 = chart_parse(txt, back);
        check(pr2.ok && same_notes(b.notes, back.notes), "281ms hold round-trips without loss",
              pr2.msg);
    }
    {
        // 长音正好 1 格（grid=500ms）：网格写法只支持 2..16 格按住，不能写回成 2 格
        Chart b;
        b.bpm = 120; b.step = 4;   // grid = 500ms
        Note n; n.lane = 0; n.at = 0; n.hold = 500000;
        b.notes = {n};
        check(!chart_fits_grid(b, nullptr), "one-grid long hold rejected by grid format");
        const std::string txt = chart_serialize(b);
        check(txt.find("mode: event") != std::string::npos, "one-grid long hold uses event format",
              txt);
        Chart back;
        ParseResult pr2 = chart_parse(txt, back);
        check(pr2.ok && same_notes(b.notes, back.notes), "one-grid long hold round-trips", pr2.msg);
    }
    {
        // 按住 16 格仍可落网格，17 格超出解析器上限必须回退事件格式（不能写出 1~17）
        Chart ok;
        ok.bpm = 120; ok.step = 8;   // grid = 250ms
        Note a; a.lane = 0; a.at = 0; a.hold = 16 * 250000;
        ok.notes = {a};
        check(chart_fits_grid(ok, nullptr), "16-grid hold still fits grid format");

        Chart b;
        b.bpm = 120; b.step = 8;
        Note n; n.lane = 0; n.at = 0; n.hold = 17 * 250000;
        b.notes = {n};
        check(!chart_fits_grid(b, nullptr), "hold over 16 grids rejected by grid format");
        const std::string txt = chart_serialize(b);
        Chart back;
        ParseResult pr2 = chart_parse(txt, back);
        check(txt.find("mode: event") != std::string::npos && pr2.ok &&
                  same_notes(b.notes, back.notes),
              "17-grid hold falls back to event and reparses", pr2.msg);
    }
    {
        // at 恰好偏离 1ms（旧 <= 容差边界）也必须走事件格式，避免写回时时刻/网格序漂移
        Chart b;
        b.bpm = 120; b.step = 8;   // grid = 250ms
        Note n; n.lane = 0; n.at = 1000; n.hold = kTapHoldUs;
        b.notes = {n};
        check(!chart_fits_grid(b, nullptr), "1ms off-grid at rejected at inclusive boundary");
        Chart back;
        const std::string txt = chart_serialize(b);
        ParseResult pr2 = chart_parse(txt, back);
        check(pr2.ok && same_notes(b.notes, back.notes), "1ms off-grid at round-trips", pr2.msg);
    }
    {
        // 非整毫秒网格（135bpm 1/8）：量化后的 event_mode 必须与最终是否仍落格一致
        Chart q;
        q.bpm = 135; q.step = 8;
        Note a; a.lane = 0; a.at = 0; a.hold = kTapHoldUs;
        q.notes = {a};
        const int64_t err = chart_quantize_to_grid(q, 8, 40000);
        check(err >= 0 && q.event_mode == !chart_fits_grid(q, nullptr),
              "quantize event_mode matches final grid fit", std::to_string(err));

        // 量化后取整把音符顺延 / 裁短而离格时，内存态同样应回退事件格式
        Chart q2;
        q2.bpm = 135; q2.step = 8;
        Note x; x.lane = 0; x.at = 0; x.hold = 280000;
        Note y; y.lane = 1; y.at = 447000; y.hold = 280000;   // 贴近第 2 格（444.4ms）且与前音不重叠
        q2.notes = {x, y};
        const int64_t err2 = chart_quantize_to_grid(q2, 8, 40000);
        check(err2 >= 0 && q2.event_mode == !chart_fits_grid(q2, nullptr),
              "quantize event_mode matches fit after ms rounding", std::to_string(err2));
    }

    // ---------- 7. 运行时前置时间规范 ----------
    std::printf("[7] runtime lead clamp\n");
    {
        Chart c;
        c.lead_us = 0;
        check(effective_lead_us(c) == 2000000, "0 -> 2000ms",
              std::to_string(effective_lead_us(c)));
        c.lead_us = 1500000;
        check(effective_lead_us(c) == 2000000, "1500ms -> 2000ms",
              std::to_string(effective_lead_us(c)));
        c.lead_us = 2500000;
        check(effective_lead_us(c) == 2500000, "2500ms unchanged",
              std::to_string(effective_lead_us(c)));
        c.lead_us = 3000000;
        check(effective_lead_us(c) == 3000000, "3000ms unchanged",
              std::to_string(effective_lead_us(c)));
        c.lead_us = 5000000;
        check(effective_lead_us(c) == 3000000, "5000ms -> 3000ms",
              std::to_string(effective_lead_us(c)));
        check(effective_lead_us(-100) == 2000000, "negative -> 2000ms",
              std::to_string(effective_lead_us(-100)));
    }


    // ---------- 8. 音色（instrument） ----------
    std::printf("[8] instrument header (音色)\n");
    {
        Chart d;
        check(d.instrument == Instrument::Recorder, "default instrument = recorder");
        d.title = "音色";
        d.bpm = 120;
        d.step = 8;
        Note n;
        n.lane = 0;
        n.at = 0;
        n.hold = kTapHoldUs;
        d.notes = {n};
        check(chart_serialize(d).find("instrument:") == std::string::npos,
              "recorder omitted from header (default)");

        d.instrument = Instrument::Guitar;
        const std::string gt = chart_serialize(d);
        check(gt.find("instrument: guitar") != std::string::npos,
              "guitar writes instrument: guitar");
        Chart back;
        ParseResult gr = chart_parse(gt, back);
        check(gr.ok && back.instrument == Instrument::Guitar, "guitar round-trips", gr.msg);

        Chart rec;
        ParseResult rr = chart_parse(
            "title: t\nbpm: 120\nstep: 8\nlead: 2000ms\ninstrument: recorder\n\n1\n", rec);
        check(rr.ok && rec.instrument == Instrument::Recorder,
              "explicit instrument: recorder parses", rr.msg);

        Chart bad;
        ParseResult br = chart_parse(
            "title: t\nbpm: 120\nstep: 8\nlead: 2000ms\ninstrument: piano\n\n1\n", bad);
        check(!br.ok && br.msg.find("recorder") != std::string::npos,
              "unknown instrument rejected", br.msg);

        // 旧 JSON 导入注释兼容：无 instrument 头但注释写 guitar → 吉他
        Chart legacy;
        ParseResult lr = chart_parse(
            "# 由 JSON 谱面导入\n# 乐器：guitar\ntitle: t\nbpm: 120\nstep: 8\nlead: 2000ms\n\n1\n",
            legacy);
        check(lr.ok && legacy.instrument == Instrument::Guitar,
              "legacy # 乐器：guitar comment -> guitar", lr.msg);
        // 显式 instrument 头优先于旧注释
        Chart prefer;
        ParseResult pr8 = chart_parse(
            "# 乐器：guitar\ntitle: t\nbpm: 120\nstep: 8\nlead: 2000ms\ninstrument: recorder\n\n1\n",
            prefer);
        check(pr8.ok && prefer.instrument == Instrument::Recorder,
              "instrument header overrides legacy comment", pr8.msg);
    }

    // 布谷接盘（play: brick）：事件行 4–5 段、互斥与合法性校验、保存往返
    {
        const std::string brick =
            "title: 无轨测试\nbpm: 120\nstep: 8\nplay: brick\nmode: event\n\n"
            "@0 1 200 0\n@500 1 200 137 137\n@1000 5 800 700 500\n";
        Chart b;
        ParseResult r = chart_parse(brick, b);
        check(r.ok && b.play_brick && b.notes.size() == 3, "brick: parse ok", r.msg);
        check(b.notes[0].x_head == 0 && b.notes[0].x_tail == 0 && b.notes[0].view == -1 &&
                  b.notes[0].merge_group == -1,
              "brick: omitted x_tail equals x_head");
        check(b.notes[1].x_head == 137 && b.notes[1].x_tail == 137, "brick: explicit x头/x尾");
        check(b.notes[2].hold == 800000 && b.notes[2].x_head == 700 && b.notes[2].x_tail == 500,
              "brick: long note head/tail x");
        check(chart_uses_event_format(b), "brick: forces event format");
        const std::string ser = chart_serialize(b);
        check(ser.find("play: brick") != std::string::npos &&
                  ser.find("mode: event") != std::string::npos,
              "brick: serialize writes play/mode headers");
        check(ser.find("@0 1 200 0\n") != std::string::npos &&
                  ser.find("@1000 5 800 700 500\n") != std::string::npos,
              "brick: serialize writes 4/5-segment lines", ser);
        Chart back;
        ParseResult pr2 = chart_parse(ser, back);
        check(pr2.ok && back.play_brick && back.notes.size() == 3 && back.notes[2].x_head == 700 &&
                  back.notes[2].x_tail == 500,
              "brick: round-trip", pr2.msg);

        Chart bad;
        ParseResult e1 = chart_parse(
            "title: t\nbpm: 120\nstep: 8\nplay: brick\nmode: event\n\n@0 1 200 1500\n", bad);
        check(!e1.ok && e1.line == 7, "brick: x>1000 rejected with line", e1.msg);
        Chart bad2;
        ParseResult e2 = chart_parse(
            "title: t\nbpm: 120\nstep: 8\nplay: brick\nmode: event\n\n@0 1 200\n", bad2);
        check(!e2.ok, "brick: missing x rejected", e2.msg);
        Chart bad3;
        ParseResult e3 = chart_parse(
            "title: t\nbpm: 120\nstep: 8\nplay: brick\nfold: 2\nmode: event\n\n@0 1 200 100\n", bad3);
        check(!e3.ok, "brick: fold conflict rejected", e3.msg);
        Chart bad4;
        ParseResult e4 = chart_parse(
            "title: t\nbpm: 120\nstep: 8\nplay: piano\nmode: event\n\n@0 1 200 100\n", bad4);
        check(!e4.ok, "brick: unknown play value rejected", e4.msg);
    }

    // 布谷传说（fold: 3 + fold_style: stage）：必须写明来向、不合并、不重叠；保存往返
    {
        const std::string stage =
            "title: 舞台测试\nbpm: 120\nstep: 8\nfold: 3\nfold_style: stage\nmode: event\n\n"
            "@0 1 200 1 -1\n@300 3 200 2 -1\n@600 7 800 3 -1\n";
        Chart s;
        ParseResult r = chart_parse(stage, s);
        check(r.ok && s.fold_keys == 3 && s.fold_stage && !s.fold_horizontal && !s.play_brick,
              "stage: parse ok", r.msg);
        check(s.notes.size() == 3 && s.notes[0].view == 0 && s.notes[1].view == 1 &&
                  s.notes[2].view == 2,
              "stage: views read back (1/2/3 -> left/up/right)");
        check(s.notes[0].lane == 0 && s.notes[1].lane == 2 && s.notes[2].lane == 6,
              "stage: original lanes kept");
        check(s.notes[2].hold == 800000 && s.notes[2].merge_group == -1,
              "stage: long hold + no merge group");
        check(chart_uses_event_format(s), "stage: forces event format");
        const std::string ser = chart_serialize(s);
        check(ser.find("fold: 3") != std::string::npos &&
                  ser.find("fold_style: stage") != std::string::npos &&
                  ser.find("mode: event") != std::string::npos,
              "stage: serialize writes fold/fold_style/mode headers", ser);
        check(ser.find("@0 1 200 1 -1\n") != std::string::npos &&
                  ser.find("@600 7 800 3 -1\n") != std::string::npos,
              "stage: serialize writes view + merge group columns", ser);
        Chart back;
        ParseResult stage_pr = chart_parse(ser, back);
        check(stage_pr.ok && back.fold_stage && back.fold_keys == 3 && back.notes.size() == 3 &&
                  back.notes[2].view == 2 && back.notes[2].hold == 800000,
              "stage: round-trip", stage_pr.msg);

        Chart bad;
        ParseResult e1 = chart_parse(
            "title: t\nbpm: 120\nstep: 8\nfold: 4\nfold_style: stage\nmode: event\n\n@0 1 200 1 -1\n",
            bad);
        check(!e1.ok && e1.msg.find("fold: 3") != std::string::npos,
              "stage: fold_style stage requires fold: 3", e1.msg);
        Chart bad2;
        ParseResult e2 = chart_parse(
            "title: t\nbpm: 120\nstep: 8\nfold: 3\nfold_style: stage\nmode: event\n\n@0 1 200\n",
            bad2);
        check(!e2.ok && e2.msg.find("来向") != std::string::npos,
              "stage: missing view rejected", e2.msg);
        Chart bad3;
        ParseResult e3 = chart_parse(
            "title: t\nbpm: 120\nstep: 8\nfold: 3\nfold_style: stage\nmode: event\n\n@0 1 200 4 -1\n",
            bad3);
        check(!e3.ok && e3.msg.find("1..3") != std::string::npos,
              "stage: view out of 1..3 rejected", e3.msg);
        Chart bad4;
        ParseResult e4 = chart_parse(
            "title: t\nbpm: 120\nstep: 8\nfold: 3\nfold_style: stage\nmode: event\n\n"
            "@0 1 200 1 0\n@300 2 200 1 0\n",
            bad4);
        check(!e4.ok && e4.msg.find("合并长按") != std::string::npos,
              "stage: merge group rejected", e4.msg);
        Chart bad5;
        ParseResult e5 = chart_parse(
            "title: t\nbpm: 120\nstep: 8\nfold: 3\nfold_style: stage\nmode: event\n\n"
            "@0 1 500 1 -1\n@300 2 200 2 -1\n",
            bad5);
        check(!e5.ok && e5.msg.find("不重叠") != std::string::npos,
              "stage: overlapping notes rejected", e5.msg);
        Chart bad6;
        ParseResult e6 = chart_parse(
            "title: t\nbpm: 120\nstep: 8\nfold: 3\nfold_style: stage\nmode: event\n\n"
            "@0 1 200 1 -1\n@0 2 200 2 -1\n",
            bad6);
        check(!e6.ok && e6.msg.find("不重叠") != std::string::npos,
              "stage: simultaneous notes rejected", e6.msg);
        Chart bad7;
        ParseResult e7 = chart_parse(
            "title: t\nbpm: 120\nstep: 8\nfold: 3\nfold_style: stage\nplay: brick\nmode: event\n\n"
            "@0 1 200 1 -1\n",
            bad7);
        check(!e7.ok, "stage: play: brick conflict rejected", e7.msg);
        Chart bad8;
        ParseResult e8 = chart_parse(
            "title: t\nbpm: 120\nstep: 8\nfold: 3\nfold_style: wat\nmode: event\n\n@0 1 200 1 -1\n",
            bad8);
        check(!e8.ok && e8.msg.find("stage") != std::string::npos,
              "stage: unknown fold_style rejected", e8.msg);
    }

    // 布谷御环（fold: 4 + fold_style: defense）：x 为圆周角度、必须写明、单声部不重叠；保存往返
    {
        const std::string defense =
            "title: 防御测试\nbpm: 120\nstep: 8\nfold: 4\nfold_style: defense\nmode: event\n\n"
            "@0 1 200 0\n@500 3 200 250 250\n@1000 5 800 750 250\n";
        Chart d;
        ParseResult r = chart_parse(defense, d);
        check(r.ok && d.fold_keys == 4 && d.fold_defense && !d.fold_stage && !d.fold_horizontal &&
                  !d.play_brick,
              "defense: parse ok", r.msg);
        check(d.notes.size() == 3 && d.notes[0].x_head == 0 && d.notes[0].x_tail == 0 &&
                  d.notes[1].x_head == 250 && d.notes[1].x_tail == 250 &&
                  d.notes[2].x_head == 750 && d.notes[2].x_tail == 250,
              "defense: circular x read back");
        check(d.notes[2].hold == 800000 && d.notes[2].view == -1 && d.notes[2].merge_group == -1,
              "defense: long hold kept, view/merge normalized");
        check(chart_uses_event_format(d), "defense: forces event format");
        const std::string ser = chart_serialize(d);
        check(ser.find("fold: 4") != std::string::npos &&
                  ser.find("fold_style: defense") != std::string::npos &&
                  ser.find("mode: event") != std::string::npos,
              "defense: serialize writes fold/fold_style/mode headers", ser);
        check(ser.find("@0 1 200 0\n") != std::string::npos &&
                  ser.find("@1000 5 800 750 250\n") != std::string::npos,
              "defense: serialize writes 4/5-segment lines", ser);
        Chart back;
        ParseResult pr2 = chart_parse(ser, back);
        check(pr2.ok && back.fold_defense && back.fold_keys == 4 && back.notes.size() == 3 &&
                  back.notes[2].x_head == 750 && back.notes[2].x_tail == 250,
              "defense: round-trip", pr2.msg);

        Chart bad;
        ParseResult e1 = chart_parse(
            "title: t\nbpm: 120\nstep: 8\nfold: 3\nfold_style: defense\nmode: event\n\n"
            "@0 1 200 100\n",
            bad);
        check(!e1.ok && e1.msg.find("fold: 4") != std::string::npos,
              "defense: fold_style defense requires fold: 4", e1.msg);
        Chart bad2;
        ParseResult e2 = chart_parse(
            "title: t\nbpm: 120\nstep: 8\nfold: 4\nfold_style: defense\nmode: event\n\n"
            "@0 1 200\n",
            bad2);
        check(!e2.ok && e2.msg.find("x头") != std::string::npos,
              "defense: missing x rejected", e2.msg);
        Chart bad3;
        ParseResult e3 = chart_parse(
            "title: t\nbpm: 120\nstep: 8\nfold: 4\nfold_style: defense\n\n1 2\n", bad3);
        check(!e3.ok && e3.msg.find("布谷御环谱的每个音符都需要") != std::string::npos,
              "defense: grid notes without x rejected", e3.msg);
        Chart bad4;
        ParseResult e4 = chart_parse(
            "title: t\nbpm: 120\nstep: 8\nfold: 4\nfold_style: defense\nplay: brick\n"
            "mode: event\n\n@0 1 200 100\n",
            bad4);
        check(!e4.ok && e4.msg.find("互斥") != std::string::npos,
              "defense: play: brick conflict rejected", e4.msg);
        Chart bad5;
        ParseResult e5 = chart_parse(
            "title: t\nbpm: 120\nstep: 8\nfold: 4\nfold_style: defense\nmode: event\n\n"
            "@0 1 500 100\n@300 2 200 400\n",
            bad5);
        check(!e5.ok && e5.msg.find("不重叠") != std::string::npos,
              "defense: overlapping notes rejected", e5.msg);
        Chart bad6;
        ParseResult e6 = chart_parse(
            "title: t\nbpm: 120\nstep: 8\nfold: 4\nfold_style: defense\nmode: event\n\n"
            "@0 1 200 100\n@0 2 200 400\n",
            bad6);
        check(!e6.ok && e6.msg.find("不重叠") != std::string::npos,
              "defense: simultaneous notes rejected", e6.msg);
        Chart bad7;
        ParseResult e7 = chart_parse(
            "title: t\nbpm: 120\nstep: 8\nfold: 4\nfold_style: defense\nmode: event\n\n"
            "@0 1 200 1200\n",
            bad7);
        check(!e7.ok && e7.msg.find("x头") != std::string::npos,
              "defense: x out of 0..1000 rejected", e7.msg);
    }

    // ---------- 10. 时间轴上界：at + hold 也不得超过 10 小时 ----------
    std::printf("[10] timeline cap includes at + hold (event / grid / rounding edge)\n");
    {
        // 事件行：时刻与时长各自未超限，但结束时刻超过 10 小时 → 拒绝
        Chart ev;
        ParseResult r1 = chart_parse(
            "title: t\nlead: 0ms\nmode: event\n\n@35999900 1 200\n", ev);
        check(!r1.ok && r1.msg.find("结束时刻") != std::string::npos,
              "event: at+hold over 10h rejected", r1.msg);

        // 恰好等于 10 小时仍可解析
        Chart evOk;
        ParseResult r2 = chart_parse(
            "title: t\nlead: 0ms\nmode: event\n\n@35999700 1 300\n", evOk);
        check(r2.ok && evOk.notes.size() == 1 && evOk.notes[0].at + evOk.notes[0].hold ==
                                                        kMaxTimelineUs,
              "event: at+hold == 10h accepted", r2.msg);

        // 取整前贴边、整毫秒取整后越过上限：复检必须拒绝
        Chart evEdge;
        ParseResult r3 = chart_parse(
            "title: t\nlead: 0ms\nmode: event\n\n@35999999.6 1 0.4\n", evEdge);
        check(!r3.ok && r3.msg.find("结束时刻") != std::string::npos,
              "event: rounding over the cap rejected", r3.msg);

        // 网格行：bpm20 / step4 → 每格 3 秒；第 11999 格起按住 2 格 = 结束 36003s > 10 小时
        std::string gBad = "title: t\nbpm: 20\nstep: 4\n\n";
        for (int k = 0; k < 11999; ++k) gBad += "0 ";
        gBad += "1~2\n";
        Chart gb;
        ParseResult r4 = chart_parse(gBad, gb);
        check(!r4.ok && r4.msg.find("结束时刻") != std::string::npos,
              "grid: at+hold over 10h rejected", r4.msg);

        // 第 11998 格起按住 2 格 → 结束 12000 格 = 恰好 10 小时，可解析
        std::string gOk = "title: t\nbpm: 20\nstep: 4\n\n";
        for (int k = 0; k < 11998; ++k) gOk += "0 ";
        gOk += "1~2\n";
        Chart go;
        ParseResult r5 = chart_parse(gOk, go);
        check(r5.ok && go.notes.size() == 1 && go.notes[0].at == 35994000000LL &&
                  go.notes[0].hold == 6000000,
              "grid: at+hold == 10h accepted", r5.msg);

        // chart_time_overflow_index 直接定位越界音符
        Chart chk;
        chk.notes.resize(2);
        chk.notes[0] = Note{0, 0, 200000, -1, -1};
        chk.notes[1] = Note{1, kMaxTimelineUs - 100000, 200000, -1, -1};
        check(chart_time_overflow_index(chk) == 1, "overflow index finds second note");
        chk.notes[1].hold = 100000;
        check(chart_time_overflow_index(chk) == chk.notes.size(),
              "overflow index returns size when all valid");
    }

    return finish();
}

// test_json_chart.cpp —— 外部 JSON 谱面导入（JSON 解析 / sheet 八分格语义 / 错误定位 / 谱面往返）自检
//
// 构建：build-test.bat；全部样本在代码里手工构造（公有领域短句，不依赖真实曲目文件）。
#include <cmath>
#include <cstdio>
#include <string>

#include "json_chart.h"
#include "score.h"
#include "test_common.h"

using namespace testutil;

using namespace xg;

static bool has(const std::string& s, const std::string& sub) {
    return s.find(sub) != std::string::npos;
}

static void check_note(const JsonChartImport& ji, size_t i, int lane, int64_t at, int64_t hold,
                       const char* what) {
    const bool ok = ji.ok && i < ji.chart.notes.size() && ji.chart.notes[i].lane == lane &&
                    ji.chart.notes[i].at == at && ji.chart.notes[i].hold == hold;
    const std::string detail =
        i < ji.chart.notes.size()
            ? std::to_string(ji.chart.notes[i].lane) + "/" + std::to_string(ji.chart.notes[i].at) +
                  "/" + std::to_string(ji.chart.notes[i].hold)
            : std::string("missing");
    check(ok, what, detail);
}

int main() {
    // ---------------------------------------------------------------- 1. 基本样本
    std::printf("[1] basic sample (rests / plain key / bracket eighths / ties / metadata)\n");
    {
        const std::string j1 =
            "{\n"
            "  \"title\": \"小星星片段\",\n"
            "  \"bpm\": 120,\n"
            "  \"sheet\": \"0 0 | [AS] [K0] J - | [S-] 0 L | [LL] [K-]\",\n"
            "  \"subtitle\": \"测试副标题\",\n"
            "  \"instrument\": \"recorder\",\n"
            "  \"author\": \"tester\",\n"
            "  \"notes\": \"第一行\\n第二行\",\n"
            "  \"tags\": [\"游戏\", \"测试\"],\n"
            "  \"difficulty\": 3,\n"
            "  \"extra\": {\"nested\": [1, true, null, {\"x\": -2.5e1}]}\n"
            "}\n";
        const JsonChartImport ji =
            json_chart_import_bytes(j1, "fallback", "sample.json", "2026-12-21T14:00");
        check(ji.ok, "imports ok", ji.code + " " + ji.msg);
        check(ji.code.empty() && ji.msg.empty(), "no error code/msg");
        check(ji.total_notes == 9 && ji.chart.notes.size() == 9, "9 notes",
              std::to_string(ji.total_notes) + "/" + std::to_string(ji.chart.notes.size()));
        check(ji.measures == 4 && ji.tokens == 11, "4 measures / 11 tokens",
              std::to_string(ji.measures) + "/" + std::to_string(ji.tokens));
        check(ji.info == "measures4 tokens11 bpm120 notes9", "info string", ji.info);
        check(ji.chart.title == "小星星片段", "title from JSON", ji.chart.title);
        check(std::fabs(ji.chart.bpm - 120.0) < 0.001 && ji.chart.step == 8 && ji.chart.event_mode,
              "chart bpm 120 step 8 event_mode");
        check(ji.first_us == 1000000, "first note at cell 4 = 1000ms", std::to_string(ji.first_us));
        check(ji.lead_us == 200000 && ji.chart.lead_us == 200000,
              "lead = first - 800ms = 200ms",
              std::to_string(ji.lead_us) + "/" + std::to_string(ji.chart.lead_us));

        check_note(ji, 0, 0, 0, 250000, "note1 [AS].A -> lane0 @0 hold 250ms");
        check_note(ji, 1, 1, 250000, 250000, "note2 [AS].S -> lane1 @250ms hold 250ms");
        check_note(ji, 2, 5, 500000, 250000, "note3 [K0].K -> lane5 @500ms hold 250ms");
        check_note(ji, 3, 4, 1000000, 1000000, "note4 J - - -> lane4 @1000ms hold 1000ms");
        check_note(ji, 4, 1, 2000000, 500000, "note5 [S-] -> lane1 @2000ms hold 500ms");
        check_note(ji, 5, 6, 3000000, 500000, "note6 L -> lane6 @3000ms hold 500ms");
        check_note(ji, 6, 6, 3500000, 250000, "note7 [LL].L1 -> lane6 @3500ms hold 250ms");
        check_note(ji, 7, 6, 3750000, 250000, "note8 [LL].L2 -> lane6 @3750ms hold 250ms");
        check_note(ji, 8, 5, 4000000, 500000, "note9 [K-] -> lane5 @4000ms hold 500ms");

        check(ji.chart.preamble.size() == 8, "8 preamble comment lines",
              std::to_string(ji.chart.preamble.size()));
        check(has(ji.chart.preamble.size() > 0 ? ji.chart.preamble[0] : std::string(),
                  "由 JSON 谱面导入（布谷音盒）：sample.json"),
              "preamble source line");
        const std::string pre = [&]() {
            std::string s;
            for (const std::string& l : ji.chart.preamble) s += l + "\n";
            return s;
        }();
        check(has(pre, "# 副标题：测试副标题") && has(pre, "# 作者：tester") &&
                  has(pre, "# 乐器：recorder") && has(pre, "# 标签：游戏 / 测试") &&
                  has(pre, "# 难度：3") && has(pre, "# 说明：第一行") &&
                  has(pre, "# 说明：第二行"),
              "metadata comments preserved");
        check(ji.chart.meta_extra.size() == 3 &&
                  ji.chart.meta_extra[0] == "source: sample.json" &&
                  ji.chart.meta_extra[1] == "imported: 2026-12-21T14:00" &&
                  ji.chart.meta_extra[2] == "json: measures4 tokens11 bpm120 notes9",
              "meta_extra source/imported/json");

        const std::string text = chart_serialize(ji.chart);
        check(has(text, "mode: event"), "serialized as event mode");
        check(has(text, "source: sample.json") && has(text, "imported: 2026-12-21T14:00") &&
                  has(text, "json: measures4 tokens11 bpm120 notes9"),
              "header meta emitted");
        check(has(text, "@0 1 250\n@250 2 250\n@500 6 250\n@1000 5 1000"), "event lines match",
              text.substr(0, 300));

        Chart back;
        const ParseResult pr = chart_parse(text, back);
        check(pr.ok, "serialized chart re-parsed", pr.msg + " line " + std::to_string(pr.line));
        bool same = back.notes.size() == ji.chart.notes.size();
        if (same) {
            for (size_t k = 0; k < back.notes.size(); ++k) {
                if (back.notes[k].lane != ji.chart.notes[k].lane ||
                    back.notes[k].at != ji.chart.notes[k].at ||
                    back.notes[k].hold != ji.chart.notes[k].hold) {
                    same = false;
                    break;
                }
            }
        }
        check(same, "round-trip notes identical (lane/at/hold, us)");
        check(back.title == ji.chart.title && back.step == 8 && back.event_mode &&
                  back.preamble == ji.chart.preamble && back.meta_extra == ji.chart.meta_extra,
              "round-trip header/preamble/meta preserved");
        check(std::fabs(back.bpm - 120.0) < 0.001 && back.lead_us == ji.chart.lead_us,
              "round-trip bpm/lead preserved");
    }

    // ---------------------------------------------------------------- 2. BOM / 转义 / 小写 / 代理对
    std::printf("[2] BOM / unicode escapes / lowercase keys / surrogate pair / stray tie\n");
    {
        const std::string j2 =
            "\xEF\xBB\xBF{\"title\":\"\\u4e2d\\u6587\\u6807\\u9898\",\"bpm\":144,"
            "\"sheet\":\"- a [sk]\\n| l -\",\"misc\":false}";
        const JsonChartImport ji = json_chart_import_bytes(j2, "fb", "u.json", "2026-12-21T14:00");
        check(ji.ok, "BOM + escapes import ok", ji.code + " " + ji.msg);
        check(ji.chart.title == "中文标题", "\\uXXXX title decoded", ji.chart.title);
        check(ji.total_notes == 4, "4 notes", std::to_string(ji.total_notes));
        check(ji.tokens == 5 && ji.measures == 2, "5 tokens / 2 measures",
              std::to_string(ji.tokens) + "/" + std::to_string(ji.measures));
        // 开头孤立的 - 视为休止：首音在 cell2 = 416666.67us，归零后后续按八分格递进
        check(ji.first_us == 416667 || ji.first_us == 416666, "first note at cell 2 (~416.67ms)",
              std::to_string(ji.first_us));
        check_note(ji, 0, 0, 0, 417000, "note1 a -> lane0 @0 hold 417ms (2 cells)");
        check_note(ji, 1, 1, 417000, 208000, "note2 [sk].s -> lane1 @417ms hold 208ms");
        check_note(ji, 2, 5, 625000, 208000, "note3 [sk].k -> lane5 @625ms hold 208ms");
        check_note(ji, 3, 6, 833000, 833000, "note4 l - - -> lane6 @833ms hold 833ms");
        check(std::fabs(ji.chart.bpm - 144.0) < 0.001, "bpm 144 kept");

        const std::string j3 =
            "{\"title\":\"\\ud83c\\udfb5\",\"bpm\":120,\"sheet\":\"A\"}";
        const JsonChartImport j3i = json_chart_import_bytes(j3, "fb", "e.json", "2026-12-21T14:00");
        check(j3i.ok && j3i.chart.title == "\xF0\x9F\x8E\xB5", "surrogate pair decoded to UTF-8",
              j3i.chart.title);
    }

    // ---------------------------------------------------------------- 2b. instrument 自动识别
    std::printf("[2b] instrument field -> chart instrument (guitar / recorder / unknown)\n");
    {
        const JsonChartImport g = json_chart_import_bytes(
            "{\"title\":\"吉他曲\",\"bpm\":120,\"sheet\":\"A S D\",\"instrument\":\"guitar\"}",
            "fb", "g.json", "t");
        check(g.ok && g.chart.instrument == Instrument::Guitar,
              "instrument: guitar -> Instrument::Guitar", g.code + " " + g.msg);
        const std::string gt = chart_serialize(g.chart);
        check(gt.find("instrument: guitar") != std::string::npos,
              "serialized JSON-import chart writes instrument: guitar");
        Chart gb;
        const ParseResult gp = chart_parse(gt, gb);
        check(gp.ok && gb.instrument == Instrument::Guitar, "re-parsed chart keeps guitar", gp.msg);

        const JsonChartImport gu = json_chart_import_bytes(
            "{\"bpm\":120,\"sheet\":\"A\",\"instrument\":\" Guitar \"}", "fb", "g2.json", "t");
        check(gu.ok && gu.chart.instrument == Instrument::Guitar,
              "instrument value trimmed & case-insensitive", gu.code + " " + gu.msg);

        const JsonChartImport rr = json_chart_import_bytes(
            "{\"bpm\":120,\"sheet\":\"A\",\"instrument\":\"recorder\"}", "fb", "r.json", "t");
        check(rr.ok && rr.chart.instrument == Instrument::Recorder,
              "instrument: recorder -> Instrument::Recorder", rr.code + " " + rr.msg);
        check(chart_serialize(rr.chart).find("instrument:") == std::string::npos,
              "recorder chart omits instrument header (default)");

        const JsonChartImport un = json_chart_import_bytes(
            "{\"bpm\":120,\"sheet\":\"A\",\"instrument\":\"piano\"}", "fb", "p.json", "t");
        check(un.ok && un.chart.instrument == Instrument::Recorder,
              "unknown instrument falls back to recorder", un.code + " " + un.msg);
        check(un.chart.preamble.size() > 1 &&
                  has(un.chart.preamble[1], "# 乐器：piano") &&
                  chart_serialize(un.chart).find("instrument:") == std::string::npos,
              "unknown instrument kept as comment only (no header)",
              un.chart.preamble.size() > 1 ? un.chart.preamble[1] : "missing");
    }

    // ---------------------------------------------------------------- 3. 首音前留白 -> lead；标题回退 / 截断
    std::printf("[3] leading rests -> lead; title fallback / truncation\n");
    {
        std::string sheet;
        for (int k = 0; k < 44; ++k) sheet += "0 ";
        sheet += "A";
        const std::string j = "{\"bpm\":144,\"sheet\":\"" + sheet + "\"}";
        const JsonChartImport ji = json_chart_import_bytes(j, "回退曲名", "lead.json", "2026-12-21T14:00");
        check(ji.ok, "43 leading rests import ok", ji.code + " " + ji.msg);
        check(ji.chart.title == "回退曲名", "missing title falls back", ji.chart.title);
        check(ji.chart.notes.size() == 1, "1 note");
        check(ji.first_us == 18333333, "first note at 44 beats @144 = 18333333us",
              std::to_string(ji.first_us));
        check(ji.lead_us == 17533000 && ji.chart.lead_us == 17533000,
              "lead = 18333000 - 800000", std::to_string(ji.lead_us));
        check_note(ji, 0, 0, 0, 417000, "plain A @144 -> hold 417ms (2 eighth cells)");

        const std::string j2 = "{\"title\":\"\",\"bpm\":120,\"sheet\":\"A\"}";
        const JsonChartImport j2i = json_chart_import_bytes(j2, "回退2", "e.json", "t");
        check(j2i.ok && j2i.chart.title == "回退2", "empty title falls back", j2i.chart.title);

        std::string longt(80, 'x');
        const std::string j3 = "{\"title\":\"" + longt + "\",\"bpm\":120,\"sheet\":\"A\"}";
        const JsonChartImport j3i = json_chart_import_bytes(j3, "fb", "l.json", "t");
        check(j3i.ok && j3i.chart.title.size() == 64, "title truncated to 64 chars",
              std::to_string(j3i.chart.title.size()));

        const std::string j4 = "{\"title\":\"a\\nb\\tc\",\"bpm\":120,\"sheet\":\"A\"}";
        const JsonChartImport j4i = json_chart_import_bytes(j4, "fb", "t.json", "t");
        check(j4i.ok && j4i.chart.title == "a b c", "title newlines flattened", j4i.chart.title);
    }

    // ---------------------------------------------------------------- 4. 错误：JSON 语法 / 字段
    std::printf("[4] JSON syntax & field errors\n");
    {
        JsonChartImport r = json_chart_import_bytes("MThd not json", "fb", "a.json", "t");
        check(!r.ok && r.code == "E_JSON" && has(r.msg, "JSON 解析失败") && r.chart.notes.empty(),
              "non-JSON -> E_JSON", r.code + " " + r.msg);

        r = json_chart_import_bytes("{\"sheet\":\"A\"", "fb", "a.json", "t");
        check(!r.ok && r.code == "E_JSON", "truncated JSON -> E_JSON", r.code + " " + r.msg);

        r = json_chart_import_bytes("{\"sheet\":\"A\"} trailing", "fb", "a.json", "t");
        check(!r.ok && r.code == "E_JSON" && has(r.msg, "多余内容"), "trailing garbage -> E_JSON",
              r.msg);

        r = json_chart_import_bytes("[\"A\"]", "fb", "a.json", "t");
        check(!r.ok && r.code == "E_JSON" && has(r.msg, "顶层"), "array root -> E_JSON", r.msg);

        r = json_chart_import_bytes("{\"bpm\":120}", "fb", "a.json", "t");
        check(!r.ok && r.code == "E_NO_SHEET", "missing sheet -> E_NO_SHEET", r.code + " " + r.msg);

        r = json_chart_import_bytes("{\"sheet\":42}", "fb", "a.json", "t");
        check(!r.ok && r.code == "E_NO_SHEET", "non-string sheet -> E_NO_SHEET", r.code);

        r = json_chart_import_bytes("{\"title\":\"\\q\",\"sheet\":\"A\"}", "fb", "a.json", "t");
        check(!r.ok && r.code == "E_JSON" && has(r.msg, "转义无效"), "bad escape -> E_JSON", r.msg);

        r = json_chart_import_bytes("{\"title\":\"x\ny\",\"sheet\":\"A\"}", "fb", "a.json", "t");
        check(!r.ok && r.code == "E_JSON" && has(r.msg, "控制字符"), "raw newline in string -> E_JSON",
              r.msg);

        // bpm 校验
        const char* bad_bpm[] = {
            "{\"bpm\":0,\"sheet\":\"A\"}",
            "{\"bpm\":-5,\"sheet\":\"A\"}",
            "{\"bpm\":\"144\",\"sheet\":\"A\"}",
            "{\"bpm\":19.9,\"sheet\":\"A\"}",
            "{\"bpm\":500,\"sheet\":\"A\"}",
        };
        for (const char* s : bad_bpm) {
            const JsonChartImport b = json_chart_import_bytes(s, "fb", "a.json", "t");
            check(!b.ok && b.code == "E_BPM", "bad bpm rejected",
                  std::string(s) + " -> " + b.code + " " + b.msg);
        }
        r = json_chart_import_bytes("{\"bpm\":500,\"sheet\":\"A\"}", "fb", "a.json", "t");
        check(has(r.msg, "20–400") && has(r.msg, "当前 500"), "bpm range message", r.msg);

        // 数值溢出 / 非有限值：解析阶段整份拒绝，避免把 inf/nan 写进元信息
        r = json_chart_import_bytes("{\"bpm\":120,\"sheet\":\"A\",\"difficulty\":1e999}", "fb",
                                    "a.json", "t");
        check(!r.ok && r.code == "E_JSON" && has(r.msg, "数字超出可表示范围"),
              "overflowing difficulty -> E_JSON", r.code + " " + r.msg);
        r = json_chart_import_bytes("{\"bpm\":1e999,\"sheet\":\"A\"}", "fb", "a.json", "t");
        check(!r.ok && r.code == "E_JSON" && has(r.msg, "数字超出可表示范围"),
              "overflowing bpm -> E_JSON", r.code + " " + r.msg);
        r = json_chart_import_bytes("{\"bpm\":120,\"sheet\":\"A\",\"difficulty\":-1e400}", "fb",
                                    "a.json", "t");
        check(!r.ok && r.code == "E_JSON", "overflowing negative number -> E_JSON",
              r.code + " " + r.msg);
    }

    // ---------------------------------------------------------------- 5. 错误：sheet 记号定位
    std::printf("[5] sheet token errors with measure/column location\n");
    {
        JsonChartImport r = json_chart_import_bytes("{\"bpm\":120,\"sheet\":\"0 0 | [KX] 0\"}", "fb",
                                                    "a.json", "t");
        check(!r.ok && r.code == "E_TOKEN", "unknown symbol -> E_TOKEN", r.code + " " + r.msg);
        check(has(r.msg, "第 2 小节第 1 个记号「[KX]」"), "location measure 2 token 1", r.msg);
        check(r.chart.notes.empty(), "failed import leaves chart empty");

        r = json_chart_import_bytes("{\"sheet\":\"0 | kk\"}", "fb", "a.json", "t");
        check(!r.ok && r.code == "E_TOKEN" && has(r.msg, "第 2 小节第 1 个记号「kk」") &&
                  has(r.msg, "格式错误"),
              "plain multi-char token -> format error", r.msg);

        r = json_chart_import_bytes("{\"sheet\":\"Q\"}", "fb", "a.json", "t");
        check(!r.ok && r.code == "E_TOKEN" && has(r.msg, "第 1 小节第 1 个记号「Q」"),
              "plain bad symbol location", r.msg);

        r = json_chart_import_bytes("{\"sheet\":\"[K\"}", "fb", "a.json", "t");
        check(!r.ok && r.code == "E_TOKEN" && has(r.msg, "格式错误"), "unclosed bracket -> format error",
              r.msg);

        r = json_chart_import_bytes("{\"sheet\":\"[K0O]\"}", "fb", "a.json", "t");
        check(!r.ok && r.code == "E_TOKEN" && has(r.msg, "无法识别的符号「O」") &&
                  has(r.msg, "第 1 小节第 1 个记号「[K0O]」") &&
                  has(r.msg, "只支持按键 A S D F J K L"),
              "3-char bracket with bad symbol -> unknown symbol located", r.msg);

        r = json_chart_import_bytes("{\"sheet\":\"[]\"}", "fb", "a.json", "t");
        check(!r.ok && r.code == "E_TOKEN" && has(r.msg, "格式错误"), "empty bracket -> format error",
              r.msg);

        r = json_chart_import_bytes("{\"sheet\":\"[A][S]\"}", "fb", "a.json", "t");
        check(!r.ok && r.code == "E_TOKEN" && has(r.msg, "格式错误"),
              "two brackets in one token -> format error", r.msg);

        r = json_chart_import_bytes("{\"sheet\":\"A | [S0] [D0] X\"}", "fb", "a.json", "t");
        check(!r.ok && r.code == "E_TOKEN" && has(r.msg, "第 2 小节第 3 个记号「X」"),
              "error after measures/tokens counted", r.msg);

        // 合法大小写混写：[a S] 不允许带空格，但 [aS] 小写可识别
        r = json_chart_import_bytes("{\"sheet\":\"[aS]\"}", "fb", "a.json", "t");
        check(r.ok && r.total_notes == 2 && r.chart.notes[0].lane == 0 && r.chart.notes[1].lane == 1,
              "lowercase inside bracket accepted", r.code + " " + r.msg);
    }

    // ---------------------------------------------------------------- 6. 空谱面
    std::printf("[6] empty sheet\n");
    {
        JsonChartImport r = json_chart_import_bytes("{\"sheet\":\"\"}", "fb", "a.json", "t");
        check(!r.ok && r.code == "E_EMPTY", "empty sheet string -> E_EMPTY", r.code + " " + r.msg);
        r = json_chart_import_bytes("{\"sheet\":\"0 0 | - -\"}", "fb", "a.json", "t");
        check(!r.ok && r.code == "E_EMPTY", "rests/ties only -> E_EMPTY", r.code + " " + r.msg);
    }

    // ---------------------------------------------------------------- 7. 变长括号 / 数字简谱 / 附点 / 跨小节延音
    std::printf("[7] variable-length brackets (3/4 cells), digits, dotted tie, cross-bar tie\n");
    {
        // bpm 120：1 拍 = 500000us；[SSAA] 每格 1/4 拍 = 125000us；[A-J] 每格 1/3 拍
        const std::string j =
            "{\"bpm\":120,\"sheet\":\"[0D] [SA] | [SSAA] [DJDJ] D [A-J] | 1 -\"}";
        const JsonChartImport ji = json_chart_import_bytes(j, "fb", "v.json", "t");
        check(ji.ok, "variable brackets import ok", ji.code + " " + ji.msg);
        check(ji.total_notes == 15 && ji.tokens == 8 && ji.measures == 3,
              "15 notes / 8 tokens / 3 measures",
              std::to_string(ji.total_notes) + "/" + std::to_string(ji.tokens) + "/" +
                  std::to_string(ji.measures));
        check(ji.first_us == 250000, "first note [0D].D at half beat = 250000us",
              std::to_string(ji.first_us));
        check(ji.lead_us == 0 && ji.chart.lead_us == 0, "lead 0 since first < 800ms");

        check_note(ji, 0, 2, 0, 250000, "n1 [0D].D -> lane2 @0 hold 250ms");
        check_note(ji, 1, 1, 250000, 250000, "n2 [SA].S -> lane1 @250ms hold 250ms");
        check_note(ji, 2, 0, 500000, 250000, "n3 [SA].A -> lane0 @500ms hold 250ms");
        // [SSAA]：4 格，每格 125ms
        check_note(ji, 3, 1, 750000, 125000, "n4 [SSAA].S1 -> lane1 @750ms hold 125ms");
        check_note(ji, 4, 1, 875000, 125000, "n5 [SSAA].S2 -> lane1 @875ms hold 125ms");
        check_note(ji, 5, 0, 1000000, 125000, "n6 [SSAA].A1 -> lane0 @1000ms hold 125ms");
        check_note(ji, 6, 0, 1125000, 125000, "n7 [SSAA].A2 -> lane0 @1125ms hold 125ms");
        // [DJDJ]：4 格
        check_note(ji, 7, 2, 1250000, 125000, "n8 [DJDJ].D1 -> lane2 @1250ms hold 125ms");
        check_note(ji, 8, 4, 1375000, 125000, "n9 [DJDJ].J1 -> lane4 @1375ms hold 125ms");
        check_note(ji, 9, 2, 1500000, 125000, "n10 [DJDJ].D2 -> lane2 @1500ms hold 125ms");
        check_note(ji, 10, 4, 1625000, 125000, "n11 [DJDJ].J2 -> lane4 @1625ms hold 125ms");
        // 单记号 D 按住整拍
        check_note(ji, 11, 2, 1750000, 500000, "n12 D -> lane2 @1750ms hold 500ms");
        // [A-J]：A 占前两格（2/3 拍），J 占后一格（1/3 拍）
        check_note(ji, 12, 0, 2250000, 333000, "n13 [A-J].A -> lane0 @2250ms hold 333ms (rounded to ms)");
        check_note(ji, 13, 4, 2583000, 167000, "n14 [A-J].J -> lane4 @2583ms hold 167ms (rounded to ms)");
        // 数字 1 -> A，后接 - 跨小节延长为 2 拍
        check_note(ji, 14, 0, 2750000, 1000000, "n15 digit 1 - -> lane0 @2750ms hold 1000ms");

        // 数字 1–7 与小写字母映射
        const JsonChartImport d = json_chart_import_bytes(
            "{\"bpm\":120,\"sheet\":\"1 2 3 4 5 6 7 [a-s]\"}", "fb", "d.json", "t");
        check(d.ok, "digits 1-7 import ok", d.code + " " + d.msg);
        bool lanes_ok = d.ok && d.chart.notes.size() == 9;
        for (size_t k = 0; lanes_ok && k < 7; ++k) lanes_ok = d.chart.notes[k].lane == (int)k;
        if (lanes_ok) {
            lanes_ok = d.chart.notes[7].lane == 0 && d.chart.notes[8].lane == 1;
        }
        check(lanes_ok, "digits 1..7 -> lanes 0..6, lowercase a/s -> lanes 0/1");

        // 0 之后的 - 不延长前一个音（休止被延长，不产生新音）
        const JsonChartImport z =
            json_chart_import_bytes("{\"bpm\":120,\"sheet\":\"A 0 - -\"}", "fb", "z.json", "t");
        check(z.ok && z.total_notes == 1 && z.chart.notes[0].hold == 500000,
              "tie after rest does not extend previous note", z.ok ? std::to_string(z.chart.notes[0].hold) : z.code);

        // 单独被括号包住的一个符号等价于普通一拍
        const JsonChartImport b1 =
            json_chart_import_bytes("{\"bpm\":120,\"sheet\":\"[A] [S]\"}", "fb", "b.json", "t");
        check(b1.ok && b1.total_notes == 2 && b1.chart.notes[0].hold == 500000 &&
                  b1.chart.notes[1].at == 500000,
              "single-symbol bracket equals one beat", b1.code + " " + b1.msg);
    }

    // ---------------------------------------------------------------- 8. 规模上限（与导出的 200000 拍对称）
    std::printf("[8] sheet size limits (E_GRID)\n");
    {
        // 超过 200000 拍：第 200001 个记号触发 E_GRID
        std::string many;
        many.reserve(200001 * 2);
        for (int k = 0; k < 200001; ++k) many += "0 ";
        const std::string j = "{\"bpm\":120,\"sheet\":\"" + many + "\"}";
        const JsonChartImport r = json_chart_import_bytes(j, "fb", "big.json", "t");
        check(!r.ok && r.code == "E_GRID" && has(r.msg, "拍数过多"), "too many tokens -> E_GRID",
              r.code + " " + r.msg);

        // 单个括号展开后超过 2000000 格：E_GRID
        const std::string big_group = "[" + std::string(2000001, 'A') + "]";
        const std::string j2 = "{\"bpm\":120,\"sheet\":\"" + big_group + "\"}";
        const JsonChartImport r2 = json_chart_import_bytes(j2, "fb", "big2.json", "t");
        check(!r2.ok && r2.code == "E_GRID" && has(r2.msg, "符号格过多"), "huge bracket -> E_GRID",
              r2.code + " " + r2.msg);
    }

    // ---------------------------------------------------------------- 9. 时间轴上限（与 .xbgd 一致：10 小时）
    std::printf("[9] timeline limit (E_TIME, shared with .xbgd 10h cap)\n");
    {
        // bpm 20：一拍 3 秒；一个音延长 12001 拍 = 36003 秒 > 10 小时
        std::string long_note = "A";
        for (int k = 0; k < 12001; ++k) long_note += " -";
        const std::string j = "{\"bpm\":20,\"sheet\":\"" + long_note + "\"}";
        const JsonChartImport r = json_chart_import_bytes(j, "fb", "long.json", "t");
        check(!r.ok && r.code == "E_TIME" && has(r.msg, "10 小时"), "over 10h hold -> E_TIME",
              r.code + " " + r.msg);

        // 时刻超限：最后一个音起点超过 10 小时
        std::string many;
        many.reserve(12003 * 2);
        for (int k = 0; k < 12002; ++k) many += "A ";
        const std::string j2 = "{\"bpm\":20,\"sheet\":\"" + many + "\"}";
        const JsonChartImport r2 = json_chart_import_bytes(j2, "fb", "long2.json", "t");
        check(!r2.ok && r2.code == "E_TIME", "over 10h start time -> E_TIME",
              r2.code + " " + r2.msg);

        // 上限内的长谱仍正常导入：12000 拍 @ bpm20 = 恰好 10 小时
        std::string ok_sheet;
        ok_sheet.reserve(12000 * 2);
        for (int k = 0; k < 12000; ++k) ok_sheet += "A ";
        const std::string j3 = "{\"bpm\":20,\"sheet\":\"" + ok_sheet + "\"}";
        const JsonChartImport r3 = json_chart_import_bytes(j3, "fb", "ok.json", "t");
        check(r3.ok && r3.chart.notes.size() == 12000, "exactly 10h still imports",
              r3.code + " " + std::to_string(r3.chart.notes.size()));

        // at 与 hold 各自 ≤ 10h，但结束时刻（at + hold）超过 10 小时：同样拒绝
        // 首音在 0（导入会把首音归零），第二音在 11999 拍 = 35997s、持续 2 拍 → 收尾 36003s > 10h
        std::string cross = "A ";
        for (int k = 0; k < 11998; ++k) cross += "- ";
        cross += "A -";
        const std::string j4 = "{\"bpm\":20,\"sheet\":\"" + cross + "\"}";
        const JsonChartImport r4 = json_chart_import_bytes(j4, "fb", "cross.json", "t");
        check(!r4.ok && r4.code == "E_TIME" && has(r4.msg, "10 小时"),
              "at+hold over 10h start+hold -> E_TIME", r4.code + " " + r4.msg);
    }

    // ---------------------------------------------------------------- 标题截断：非法 UTF-8 不截在字符中间
    std::printf("[8] title limit: invalid / truncated UTF-8 bytes skipped, cut on char boundary\n");
    {
        const std::string j =
            "{\"title\":\"AB\xE4\xB8\xE4XY\",\"bpm\":120,\"sheet\":\"0 0 | A A\"}";
        const JsonChartImport r = json_chart_import_bytes(j, "fb", "badutf8.json", "t");
        check(r.ok && r.chart.title == "ABXY", "invalid utf8 bytes dropped from title",
              r.chart.title + " / " + r.code + " " + r.msg);

        std::string t;
        for (int k = 0; k < 80; ++k) t += "\xE4\xB8\xAD";   // 80 × 「中」（每个 3 字节）
        const std::string j2 = "{\"title\":\"" + t + "\",\"bpm\":120,\"sheet\":\"0 0 | A A\"}";
        const JsonChartImport r2 = json_chart_import_bytes(j2, "fb", "longtitle.json", "t");
        check(r2.ok && r2.chart.title.size() == 64 * 3 &&
                  r2.chart.title == t.substr(0, 64 * 3),
              "long utf8 title cut at char boundary (64 chars)",
              std::to_string(r2.chart.title.size()));
    }

    return finish();
}

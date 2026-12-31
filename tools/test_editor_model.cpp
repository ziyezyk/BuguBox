// test_editor_model.cpp —— 编谱器事件表数值编辑与按键记录写入的自检
//
// 构建：build-test.bat。只覆盖不依赖窗口的 StudioModel 逻辑；真实键盘时序
// 由 UI 自动化验证（studio_shell.cpp 的 RecLane / QPC 采集）。
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include <direct.h>   // _wmkdir / _wrmdir / _wunlink：建/清隔离临时目录

#include "studio_model.h"
#include "key_fold.h"
#include "test_common.h"

using namespace testutil;

using studio::StudioModel;

static std::string nums(const std::vector<int64_t>& xs) {
    std::string out;
    for (size_t i = 0; i < xs.size(); ++i) {
        if (i) out += ",";
        out += std::to_string(xs[i]);
    }
    return out;
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("[1] 事件表三列数值编辑\n");
    StudioModel m;
    m.set_base_dir(L".");
    check(m.new_chart(), "new draft chart opens editor");
    check(m.editor_loaded() && m.editor_chart().notes.empty(), "draft starts empty");

    m.editor_insert_lane(0, 20);
    m.editor_insert_lane(2, 20);
    check(m.editor_chart().notes.size() == 2, "two notes inserted");
    std::vector<int64_t> ats;
    for (const auto& n : m.editor_chart().notes) ats.push_back(n.at);
    check(ats[0] == 0 && ats[1] == 294000,
          "default hold/gap from insert (200ms + 94ms)", nums(ats));

    // 点击「起始」格：预填旧值，首个数字覆盖整格，Enter 提交
    check(m.editor_input_begin(1, 0, 20).empty(), "begin inline edit on 起始");
    check(m.editor_edit_active && m.editor_edit_fresh && m.editor_edit_buf == L"294",
          "inline edit prefills old ms value");
    m.editor_input_digit(L'9');
    m.editor_input_digit(L'0');
    m.editor_input_digit(L'0');
    check(m.editor_edit_buf == L"900" && !m.editor_edit_fresh,
          "first digit replaces whole cell", std::string(m.editor_edit_buf.begin(),
                                                         m.editor_edit_buf.end()));
    const std::wstring at_msg = m.editor_input_commit(20);
    check(m.editor_chart().notes[1].at == 900000, "起始 294 → 900 ms", nums({m.editor_chart().notes[1].at}));
    check(!at_msg.empty() && !m.editor_edit_active, "commit returns hint and closes input");
    check(m.editor_chart().gap_us(0) == 700000, "previous gap follows edited 起始",
          std::to_string(m.editor_chart().gap_us(0)));

    m.editor_insert_lane(4, 20);   // 在改后的第 2 音之后补第 3 音：at = 1194000
    check(m.editor_chart().notes.size() == 3, "third note inserted after edited row");

    // 起始被上一音结束与下一音开始夹住
    m.editor_set_field(0);
    const std::wstring clamp_msg = m.editor_set_value_ms(1, 0, 9999999, 20);
    check(m.editor_chart().notes[1].at == 994000, "起始 clamped before next note",
          std::to_string(m.editor_chart().notes[1].at));
    check(clamp_msg.find(L"限制在") != std::wstring::npos, "clamped hint mentions range");
    check(m.editor_undo(20).find(L"撤销") != std::wstring::npos, "undo restores 900 ms");
    check(m.editor_chart().notes[1].at == 900000, "undo actually restored 起始",
          std::to_string(m.editor_chart().notes[1].at));

    // 按下：点击格子 → 直接输入新时长；小于 20ms 夹到下界
    check(m.editor_input_begin(0, 1, 20).empty(), "begin inline edit on 按下");
    m.editor_input_digit(L'5');
    m.editor_input_digit(L'0');
    m.editor_input_digit(L'0');
    m.editor_input_commit(20);
    check(m.editor_chart().notes[0].hold == 500000, "按下 200 → 500 ms",
          std::to_string(m.editor_chart().notes[0].hold));
    m.editor_set_value_ms(0, 1, 1, 20);
    check(m.editor_chart().notes[0].hold == 20000, "按下 clamped to 20 ms",
          std::to_string(m.editor_chart().notes[0].hold));
    check(m.editor_chart().gap_us(0) == 880000, "gap recalculated after hold edit",
          std::to_string(m.editor_chart().gap_us(0)));

    // 间隔：改一格会整体平移后面的音
    const int64_t before_tail = m.editor_chart().notes[2].at;
    check(m.editor_input_begin(0, 2, 20).empty(), "begin inline edit on 间隔");
    m.editor_input_digit(L'3');
    m.editor_input_digit(L'0');
    m.editor_input_digit(L'0');
    m.editor_input_commit(20);
    check(m.editor_chart().gap_us(0) == 300000, "间隔 → 300 ms",
          std::to_string(m.editor_chart().gap_us(0)));
    check(m.editor_chart().notes[2].at - before_tail == 300000 - 880000,
          "tail shifted by gap delta", std::to_string(m.editor_chart().notes[2].at - before_tail));

    // 按下增大到间隔为 0 后继续增大：保持间隔 0，后方音符起始整体后移（可撤销）
    {
        m.editor_select_row(1);
        m.editor_set_field(1);
        const int64_t hold1 = m.editor_chart().notes[1].hold;
        const int64_t at2 = m.editor_chart().notes[2].at;
        m.editor_adjust(100, 20);
        check(m.editor_chart().gap_us(1) == 0, "按下超过间隔后保持间隔 0",
              std::to_string(m.editor_chart().gap_us(1)));
        const int64_t push = m.editor_chart().notes[2].at - at2;
        check(m.editor_chart().notes[1].hold == hold1 + 100000 && push > 0,
              "按下继续增大时后移后方音符起始",
              std::to_string(m.editor_chart().notes[1].hold - hold1) + " push=" +
                  std::to_string(push));
        m.editor_undo(20);
        check(m.editor_chart().notes[1].hold == hold1 && m.editor_chart().notes[2].at == at2,
              "undo restores hold and tail position");
    }

    // 最后一个音没有间隔；Esc 取消、Backspace 逐字删除
    check(m.editor_input_begin(2, 2, 20).find(L"没有") != std::wstring::npos,
          "last note has no 间隔 cell");
    check(!m.editor_edit_active, "failed input does not activate editor");
    m.editor_input_begin(0, 1, 20);
    m.editor_input_digit(L'6');
    m.editor_input_digit(L'6');
    check(m.editor_edit_buf == L"66", "digits append after first replacement");
    m.editor_input_backspace();
    check(m.editor_edit_buf == L"6", "backspace removes one digit");
    const int64_t hold_before_cancel = m.editor_chart().notes[0].hold;
    m.editor_input_cancel();
    check(!m.editor_edit_active && m.editor_chart().notes[0].hold == hold_before_cancel,
          "Esc-style cancel keeps chart untouched");

    // +- 键跟随当前列（含起始列）
    m.editor_select_row(1);
    {
        const double total = (double)(xg::effective_lead_us(m.editor_chart()) +
                                      m.editor_chart().end_us());
        const double want = (double)(xg::effective_lead_us(m.editor_chart()) +
                                     m.editor_chart().notes[1].at) / total;
        check(std::fabs(m.preview_pos - want) < 1e-6,
              "selecting event row seeks preview timeline to note time");
        // 滚轮滚动谱面：步长随缩放窗口缩放，并夹在 0..1
        m.preview_zoom = 2.0;
        m.preview_pos = 0.5;
        m.preview_scroll_win(0.08);
        check(std::fabs(m.preview_pos - 0.54) < 1e-6, "preview wheel scroll moves by 8% window");
        m.preview_scroll_win(10.0);
        check(m.preview_pos == 1.0, "preview scroll clamps at end");
        m.preview_zoom = 1.0;
        m.preview_pos = 0.0;
        // 轨道缩放档位：默认/适应 2×，最高 20×，新增 18×/20× 两档
        m.preview_zoom_fit();
        check(std::fabs(m.preview_zoom - 2.0) < 1e-9, "zoom fit returns to default 2x");
        m.preview_zoom = 2.0;
        for (int i = 0; i < 12; ++i) m.preview_zoom_in();
        check(std::fabs(m.preview_zoom - 20.0) < 1e-9, "zoom in caps at 20x");
        m.preview_zoom_out();
        check(std::fabs(m.preview_zoom - 18.0) < 1e-9, "zoom out step 18x");
        m.preview_zoom_in();
        check(std::fabs(m.preview_zoom - 20.0) < 1e-9, "zoom in 18x -> 20x");
        m.preview_zoom_fit();
        m.preview_zoom_out();
        check(std::fabs(m.preview_zoom - 1.5) < 1e-9, "zoom out from 2x -> 1.5x");
        m.preview_zoom_in();
        check(std::fabs(m.preview_zoom - 2.0) < 1e-9, "zoom in 1.5x -> 2x");
    }
    // 点击轨道预览音符：对应事件表行滚到顶部并选中，预览时间轴不变
    {
        m.editor_scroll = 0;
        m.editor_row = 0;
        m.preview_pos = 0.42;
        m.editor_reveal_row(1, 2);
        check(m.editor_row == 1 && m.editor_scroll == 1 &&
                  m.editor_is_selected(1) && !m.editor_is_selected(0),
              "reveal row selects it and scrolls to top");
        check(std::fabs(m.preview_pos - 0.42) < 1e-6,
              "reveal row keeps preview timeline unchanged");
        m.editor_reveal_row(2, 2);
        check(m.editor_row == 2 && m.editor_scroll == 1 && m.editor_is_selected(2),
              "reveal near end clamps scroll to last page");
        m.editor_reveal_row(0, 20);
        check(m.editor_row == 0 && m.editor_scroll == 0 && m.editor_is_selected(0),
              "reveal first row scrolls back to top");
        m.editor_select_row(1);   // 恢复后续调整用例依赖的当前行
        m.preview_pos = 0.0;
    }
    m.editor_set_field(0);
    const int64_t at_before = m.editor_chart().notes[1].at;
    m.editor_adjust(10, 20);
    check(m.editor_chart().notes[1].at == at_before + 10000, "+10ms adjusts 起始 column",
          std::to_string(m.editor_chart().notes[1].at - at_before));
    m.editor_set_field(1);
    const int64_t hold_before = m.editor_chart().notes[1].hold;
    m.editor_adjust(-10, 20);
    check(m.editor_chart().notes[1].hold == hold_before - 10000, "-10ms adjusts 按下 column",
          std::to_string(m.editor_chart().notes[1].hold - hold_before));
    m.editor_set_field(2);
    const int64_t gap_before = m.editor_chart().gap_us(1);
    m.editor_adjust(10, 20);
    check(m.editor_chart().gap_us(1) == gap_before + 10000, "+10ms adjusts 间隔 column",
          std::to_string(m.editor_chart().gap_us(1) - gap_before));

    // 整毫秒约定：输入只接受数字（小数点被忽略），点开未改不动原值
    {
        StudioModel fm;
        fm.set_base_dir(L".");
        check(fm.new_chart(), "integer-ms test: new draft chart");
        fm.editor_insert_lane(0, 20);
        fm.editor_insert_lane(2, 20);
        fm.editor_input_begin(1, 1, 20);
        check(fm.editor_edit_buf == L"200", "prefill whole ms",
              std::string(fm.editor_edit_buf.begin(), fm.editor_edit_buf.end()));
        fm.editor_input_digit(L'2');
        fm.editor_input_digit(L'4');
        fm.editor_input_digit(L'0');
        fm.editor_input_digit(L'.');
        fm.editor_input_digit(L'5');
        check(fm.editor_edit_buf == L"2405", "dot ignored, digits keep appending",
              std::string(fm.editor_edit_buf.begin(), fm.editor_edit_buf.end()));
        fm.editor_input_commit(20);
        check(fm.editor_chart().notes[1].hold == 2405000, "commit sets whole ms value",
              std::to_string(fm.editor_chart().notes[1].hold));
        fm.editor_input_begin(1, 1, 20);
        fm.editor_input_commit(20);
        check(fm.editor_chart().notes[1].hold == 2405000,
              "untouched commit keeps value",
              std::to_string(fm.editor_chart().notes[1].hold));
    }

    std::printf("\n[2] 按键记录写入谱面\n");
    {
        StudioModel rec;
        rec.set_base_dir(L".");
        check(rec.new_chart(), "record test opens draft chart");
        std::vector<xg::Note> played = {
            {0, 0, 180000},
            {4, 320000, 450000},
            {2, 1050000, 210000},
        };
        const std::wstring msg = rec.editor_apply_recording(played, 0, 20);
        check(rec.editor_chart().notes.size() == 3, "recorded notes written");
        check(rec.editor_chart().event_mode, "recording saved as event chart (real timings)");
        check(rec.editor_chart().notes[0].hold == 180000 &&
                  rec.editor_chart().gap_us(0) == 140000,
              "real hold and interval preserved",
              std::to_string(rec.editor_chart().gap_us(0)));
        check(rec.editor_dirty() && msg.find(L"按键记录完成") != std::wstring::npos,
              "recording marks chart dirty and reports count");
        rec.editor_undo(20);
        check(rec.editor_chart().notes.empty(), "recording is one undoable operation");
        rec.editor_redo(20);
        check(rec.editor_chart().notes.size() == 3, "recording can be redone");
        check(rec.editor_apply_recording({}, 0, 20).find(L"没有录到") != std::wstring::npos,
              "empty recording leaves chart unchanged");
        check(rec.editor_chart().notes.size() == 3, "empty take does not wipe chart");

        // 按键记录改为「插入到选中音符之后」：保留已有音符，后续音符整体后移
        rec.editor_select_row(1);   // 第 2 音 at=320ms hold=450ms → end=770ms
        std::vector<xg::Note> played2 = {
            {1, 0, 100000},
            {2, 200000, 50000},
        };
        const std::wstring ins_msg = rec.editor_apply_recording(played2, 0, 20);
        check(rec.editor_chart().notes.size() == 5,
              "recording inserts after selected note (old notes kept)");
        check(ins_msg.find(L"插入") != std::wstring::npos,
              "recording message mentions insertion");
        check(rec.editor_chart().notes[2].lane == 1 &&
                  rec.editor_chart().notes[2].at == 864000 &&
                  rec.editor_chart().notes[3].at == 1064000,
              "recorded block starts at selected end + gap",
              std::to_string(rec.editor_chart().notes[2].at));
        check(rec.editor_chart().notes[4].lane == 2 &&
                  rec.editor_chart().notes[4].at == 1208000,
              "tail notes shifted after inserted block",
              std::to_string(rec.editor_chart().notes[4].at));
        rec.editor_undo(20);
        check(rec.editor_chart().notes.size() == 3,
              "insert recording undo once restores previous chart");
        rec.editor_redo(20);
        check(rec.editor_chart().notes.size() == 5, "insert recording redo works");

        // 「清空」：撤销左侧按钮对应动作，清空全部音符且可撤销 / 重做
        const std::wstring clear_msg = rec.editor_clear_all(20);
        check(rec.editor_chart().notes.empty() &&
                  clear_msg.find(L"清空") != std::wstring::npos,
              "clear all removes every note");
        check(rec.editor_chart().event_mode, "clear all keeps chart header/mode");
        rec.editor_undo(20);
        check(rec.editor_chart().notes.size() == 5, "clear all is undoable");
        rec.editor_redo(20);
        check(rec.editor_chart().notes.empty(), "clear all is redoable");
        check(rec.editor_clear_all(20).find(L"没有") != std::wstring::npos,
              "clear all on empty chart reports nothing to clear");
    }

    std::printf("\n[3] BPM / 步进编辑与量化面板\n");
    {
        StudioModel q;
        q.set_base_dir(L".");
        check(q.new_chart(), "meta test opens draft chart");
        q.editor_insert_lane(0, 20);
        q.editor_insert_lane(2, 20);
        check(q.editor_chart().bpm == 120 && q.editor_chart().step == 8,
              "draft starts at 120 BPM · 1/8");

        check(q.meta_input_begin(0).empty() && q.meta_edit.active && q.meta_edit.buf == L"120" &&
                  q.meta_edit.caret == 3 && q.meta_edit.fresh,
              "click BPM prefills 120");
        q.meta_input_char(L'1');
        q.meta_input_char(L'4');
        q.meta_input_char(L'0');
        check(q.meta_edit.buf == L"140", "first digit replaces old BPM");
        const std::wstring bpm_msg = q.meta_input_commit(20);
        check(q.editor_chart().bpm == 140.0 && !q.meta_edit.active, "BPM → 140",
              std::to_string(q.editor_chart().bpm));
        check(bpm_msg.find(L"BPM 140") != std::wstring::npos, "commit hint shows new BPM");
        check(q.meta_input_begin(0).empty() && q.meta_edit.buf == L"140", "reopen BPM 140");
        q.meta_edit.caret_left();
        q.meta_input_char(L'5');
        check(q.meta_edit.buf == L"1450" && q.meta_edit.caret == 3,
              "BPM: arrow then digit inserts at caret instead of replacing all");
        q.meta_edit.delete_forward();
        check(q.meta_edit.buf == L"145", "BPM: Delete removes char at caret");
        q.meta_edit.select_all();
        check(q.meta_edit.selection() == L"145", "BPM: Ctrl+A selects all digits");
        q.meta_input_char(L'9');
        check(q.meta_edit.buf == L"9" && q.meta_edit.selection().empty(),
              "BPM: digit replaces selection");
        q.meta_edit.cancel();

        check(q.meta_input_begin(1).empty() && q.meta_edit.buf == L"8", "click 步进 prefills 8");
        q.meta_input_char(L'1');
        q.meta_input_char(L'6');
        check(q.meta_input_commit(20).find(L"步进 1/16") != std::wstring::npos,
              "step → 1/16 hint");
        check(q.editor_chart().step == 16, "step applied");
        check(q.editor_set_meta(10, 8, 20).find(L"20..400") != std::wstring::npos &&
                  q.editor_chart().bpm == 140 && q.editor_chart().step == 16,
              "invalid BPM rejected without change");
        check(q.editor_set_meta(140, 12, 20).find(L"4 / 8 / 16 / 32") != std::wstring::npos &&
                  q.editor_chart().step == 16, "invalid step rejected without change");
        check(q.editor_undo(20).find(L"撤销") != std::wstring::npos &&
                  q.editor_chart().bpm == 140 && q.editor_chart().step == 8,
              "meta edit is one undoable step");
        q.editor_redo(20);
        check(q.editor_chart().step == 16, "meta edit can be redone");

        // 量化：先把首音缩短，第二音落在网格后 4ms，100% 强度应把它拉回网格
        const int64_t grid = (int64_t)(240000000.0 / (140.0 * 16));
        q.editor_set_value_ms(0, 1, 20, 20);
        q.editor_set_value_ms(1, 0, (grid + 4000) / 1000, 20);
        const int64_t off = q.editor_chart().notes[1].at;
        const std::wstring qmsg = q.editor_quantize_ex(16, 100, 20);
        check(qmsg.find(L"已按 1/16 网格量化") != std::wstring::npos, "quantize hint");
        check(std::llabs(q.editor_chart().notes[1].at - grid) < 2000,
              "100% strength snaps to grid",
              std::to_string(q.editor_chart().notes[1].at) + " vs " + std::to_string(grid));
        check(q.editor_chart().notes[1].at < off && q.editor_chart().gap_us(0) >= 0,
              "quantize keeps non-negative gap");
        check(q.editor_undo(20).find(L"撤销") != std::wstring::npos &&
                  q.editor_chart().notes[1].at == off, "quantize is undoable");
        q.editor_redo(20);

        q.editor_set_value_ms(1, 0, (grid + 40000) / 1000, 20);
        const int64_t partial_before = q.editor_chart().notes[1].at;
        q.editor_quantize_ex(16, 50, 20);
        const int64_t partial_after = q.editor_chart().notes[1].at;
        check(std::llabs(partial_after - partial_before) > 0 &&
                  std::llabs(partial_after - partial_before) < 40000,
              "50% strength moves halfway to grid",
              std::to_string(partial_before - partial_after));
        check(q.editor_chart().event_mode, "partial quantize keeps event timings");
        check(q.editor_restore_raw(20).find(L"还原") != std::wstring::npos,
              "R restores pre-quantize notes");
    }

    std::printf("\n[4] 改 BPM 等比缩放时值（整首歌加速/减速）\n");
    {
        StudioModel s;
        s.set_base_dir(L".");
        check(s.new_chart(), "bpm-scale test opens draft chart");
        // 构造已知时值：从后往前设，避免前置音符被后续音符开始时刻 clamp。
        // 音1 at=1000ms hold=280ms；音2 at=2000ms hold=500ms
        s.editor_insert_lane(0, 20);
        s.editor_insert_lane(2, 20);
        s.editor_set_value_ms(1, 0, 2000, 20);   // 先设后面的音
        s.editor_set_value_ms(1, 1, 500, 20);
        s.editor_set_value_ms(0, 0, 1000, 20);
        s.editor_set_value_ms(0, 1, 280, 20);
        // 记录缩放前的实际基准值（用 llround 预期缩放结果，避免取整误差误判）
        const int64_t at0 = s.editor_chart().notes[0].at;
        const int64_t at1 = s.editor_chart().notes[1].at;
        const int64_t hold0 = s.editor_chart().notes[0].hold;
        const int64_t hold1 = s.editor_chart().notes[1].hold;
        const int64_t lead0 = s.editor_chart().lead_us;
        check(at0 == 1000000 && at1 == 2000000, "base at values set (1s / 2s)",
              nums({at0, at1}));

        // 120 → 240：比例 0.5，全部时值减半；lead_us 也减半
        const std::wstring up = s.editor_set_meta(240, 8, 20);
        check(s.editor_chart().bpm == 240.0, "BPM 120→240 applied");
        check(up.find(L"加速") != std::wstring::npos, "hint says faster",
              "msg not faster");
        check(s.editor_chart().notes[0].at == at0 / 2 &&
                  s.editor_chart().notes[1].at == at1 / 2,
              "at halved on 2x speed",
              nums({s.editor_chart().notes[0].at, s.editor_chart().notes[1].at}));
        check(s.editor_chart().notes[0].hold == hold0 / 2 &&
                  s.editor_chart().notes[1].hold == hold1 / 2,
              "hold halved too",
              nums({s.editor_chart().notes[0].hold, s.editor_chart().notes[1].hold}));
        check(s.editor_chart().lead_us == lead0 / 2, "lead_us halved on 2x speed",
              std::to_string(s.editor_chart().lead_us));

        // 撤销：整谱精确还原（含 lead_us）
        s.editor_undo(20);
        check(s.editor_chart().bpm == 120.0 &&
                  s.editor_chart().notes[0].at == at0 &&
                  s.editor_chart().notes[1].at == at1 &&
                  s.editor_chart().notes[0].hold == hold0 &&
                  s.editor_chart().lead_us == lead0,
              "undo restores exact original times");
        // 重做：恢复到缩放后
        s.editor_redo(20);
        check(s.editor_chart().bpm == 240.0 &&
                  s.editor_chart().notes[0].at == at0 / 2,
              "redo reapplies scaling");

        // 只改步进：不缩放时值
        const int64_t at_before_step = s.editor_chart().notes[0].at;
        s.editor_set_meta(240, 16, 20);
        check(s.editor_chart().step == 16 &&
                  s.editor_chart().notes[0].at == at_before_step,
              "step-only change leaves times untouched");
    }

    std::printf("\n[5] 键位列循环改键位（原始音级 lane）\n");
    {
        StudioModel lm;
        lm.set_base_dir(L".");
        check(lm.new_chart(), "lane test opens draft chart");
        lm.editor_insert_lane(0, 20);
        check(lm.editor_chart().notes.size() == 1, "note inserted for lane edit");
        // 默认插入的是 1 键（lane=0），循环一次应到 2 键（lane=1）
        check(lm.editor_chart().notes[0].lane == 0, "starts at lane 0");
        const std::wstring msg = lm.editor_cycle_lane(0);
        check(lm.editor_chart().notes[0].lane == 1, "cycle lane 1→2",
              std::to_string(lm.editor_chart().notes[0].lane));
        check(msg.find(L"键位已改为 2") != std::wstring::npos, "hint shows new key",
              "msg missing new key");
        // 循环 7 次回到原点
        for (int i = 0; i < 6; ++i) lm.editor_cycle_lane(0);
        check(lm.editor_chart().notes[0].lane == 0, "7 cycles wrap back to lane 0",
              std::to_string(lm.editor_chart().notes[0].lane));
        // 撤销 / 重做
        lm.editor_cycle_lane(0);
        check(lm.editor_undo(20).find(L"撤销") != std::wstring::npos &&
                  lm.editor_chart().notes[0].lane == 0, "undo restores lane");
        lm.editor_redo(20);
        check(lm.editor_chart().notes[0].lane == 1, "redo reapplies lane change");
        // 越界行不改动
        const int before = lm.editor_chart().notes[0].lane;
        check(lm.editor_cycle_lane(99).find(L"没有选中") != std::wstring::npos &&
                  lm.editor_chart().notes[0].lane == before, "out-of-range row is no-op");
    }
    {
        // 转换为折叠谱 = 复制新谱：原谱文件不动，副本落盘并切到副本
        const std::wstring dir = L".\\test_fold_tmp";
        const std::wstring chartsDir = dir + L"\\charts";
        _wmkdir(dir.c_str());
        _wmkdir(chartsDir.c_str());

        // 造一个真实原谱文件：测试原谱.xbgd
        const std::string origText =
            "title: 测试原谱\nbpm: 120\nstep: 8\nlead: 2000ms\nmode: event\n\n"
            "@0 1 280\n@374 2 280\n@748 3 280\n";
        const std::wstring origRel = L"charts\\测试原谱.xbgd";
        const std::wstring origAbs = dir + L"\\" + origRel;
        xg::file_write_all(origAbs, origText);

        StudioModel f;
        f.set_base_dir(dir);
        check(f.add_chart_from_text(origRel, origText), "copy test: original chart loaded");
        check(f.open_editor(0), "copy test: editor opened original");
        check(f.editor_path() == origAbs, "copy test: editor path is original");

        const std::wstring msg = f.editor_convert_fold(4);
        check(msg.find(L"副本") != std::wstring::npos &&
                  msg.find(L"原谱未改动") != std::wstring::npos,
              "copy test: hint says original kept + copy",
              std::string(msg.begin(), msg.end()));
        check(f.editor_is_folded() && f.editor_fold_keys() == 4,
              "copy test: editor switched to 4k fold copy");
        // 新路径应为 测试原谱-4k.xbgd
        const std::wstring copyAbs = dir + L"\\charts\\测试原谱-4k.xbgd";
        check(f.editor_path() == copyAbs, "copy test: editor path is -4k copy");

        // 原谱文件字节完全不变
        std::string origAfter;
        xg::file_read_all(origAbs, origAfter);
        check(origAfter == origText, "copy test: original file bytes unchanged");
        // 副本已落盘且带 fold: 4 头
        std::string copyText;
        check(xg::file_read_all(copyAbs, copyText), "copy test: copy file written");
        check(copyText.find("fold: 4") != std::string::npos, "copy test: copy has fold header");
        check(copyText.find("title: 测试原谱-4k") != std::string::npos,
              "copy test: copy title suffixed -4k");

        // 在副本（折叠谱）上点键位胶囊：拒绝改键位，原始音级与显示轨都不变
        const int view0 = xg::note_view(f.editor_chart().notes[0]);
        const int lane0 = f.editor_chart().notes[0].lane;
        const std::wstring fmsg = f.editor_cycle_lane(0);
        check(f.editor_chart().notes[0].lane == lane0, "copy test: folded lane edit rejected");
        check(xg::note_view(f.editor_chart().notes[0]) == view0, "copy test: view unchanged");
        check(fmsg.find(L"折叠谱原始键位固定") != std::wstring::npos,
              "copy test: folded lane edit hint");
        // 副本改动尚未保存，原谱仍不受影响
        std::string origAfter2;
        xg::file_read_all(origAbs, origAfter2);
        check(origAfter2 == origText, "copy test: original still intact after editing copy");

        // 清理临时目录
        _wunlink(origAbs.c_str());
        _wunlink(copyAbs.c_str());
        _wrmdir(chartsDir.c_str());
        _wrmdir(dir.c_str());
    }
    {
        // 布谷快跑：fold: 2 + fold_style: horizontal；摘要标签、头部写回、还原后清除
        const std::wstring dir = L".\\test_fold_h2k_tmp";
        const std::wstring chartsDir = dir + L"\\charts";
        _wmkdir(dir.c_str());
        _wmkdir(chartsDir.c_str());
        const std::string origText =
            "title: 横向测试\nbpm: 120\nstep: 8\nlead: 2000ms\nmode: event\n\n"
            "@0 1 280\n@374 2 280\n@748 3 280\n";
        const std::wstring origRel = L"charts\\横向测试.xbgd";
        const std::wstring origAbs = dir + L"\\" + origRel;
        xg::file_write_all(origAbs, origText);
        StudioModel f;
        f.set_base_dir(dir);
        check(f.add_chart_from_text(origRel, origText) && f.open_editor(0),
              "h2k: original chart opened");
        const std::wstring bad = f.editor_convert_fold(4, true);
        check(bad.find(L"布谷快跑仅支持 2 键") != std::wstring::npos && !f.editor_is_folded(),
              "h2k: horizontal rejected for non-2 keys");
        const std::wstring msg = f.editor_convert_fold(2, true);
        check(f.editor_is_folded() && f.editor_fold_keys() == 2 && f.editor_fold_horizontal(),
              "h2k: editor switched to horizontal 2k",
              std::string(msg.begin(), msg.end()));
        check(f.editor_chart().fold_horizontal, "h2k: chart flag set");
        const std::wstring copyAbs = dir + L"\\charts\\横向测试-布谷快跑.xbgd";
        check(f.editor_path() == copyAbs, "h2k: copy path is -布谷快跑");
        std::string copyText;
        check(xg::file_read_all(copyAbs, copyText) &&
                  copyText.find("fold: 2") != std::string::npos &&
                  copyText.find("fold_style: horizontal") != std::string::npos,
              "h2k: copy file carries fold + fold_style headers");
        const auto& cs = f.charts().back();
        check(cs.fold_keys == 2 && cs.fold_horizontal &&
                  cs.title == L"横向测试-布谷快跑" &&
                  cs.source.find(L"布谷快跑") != std::wstring::npos,
              "h2k: summary marks 布谷快跑 and title ends with -布谷快跑");
        const std::wstring un = f.editor_unfold();
        check(!f.editor_is_folded() && !f.editor_chart().fold_horizontal,
              "h2k: unfold clears horizontal flag", std::string(un.begin(), un.end()));
        _wunlink(origAbs.c_str());
        _wunlink(copyAbs.c_str());
        _wrmdir(chartsDir.c_str());
        _wrmdir(dir.c_str());
    }

    std::printf("\n[6] 折叠谱编辑守卫：只允许改显示轨与合并组\n");
    {
        const std::wstring dir = L".\\test_fold_guard_tmp";
        const std::wstring chartsDir = dir + L"\\charts";
        _wmkdir(dir.c_str());
        _wmkdir(chartsDir.c_str());
        const std::string foldedText =
            "title: 折叠守卫\nbpm: 120\nstep: 8\nlead: 2000ms\nmode: event\nfold: 4\n\n"
            "@0 1 280 1 -1\n@400 2 280 2 -1\n@800 3 280 3 -1\n@1200 4 280 4 -1\n";
        const std::wstring rel = L"charts\\折叠守卫.xbgd";
        const std::wstring abs = dir + L"\\" + rel;
        xg::file_write_all(abs, foldedText);
        StudioModel rf;
        rf.set_base_dir(dir);
        check(rf.add_chart_from_text(rel, foldedText) && rf.open_editor(0) &&
                  rf.editor_is_folded() && rf.editor_fold_keys() == 4,
              "fold guard: folded chart opened");

        const auto before = rf.editor_chart().notes;
        rf.editor_select_row(1);
        check(rf.editor_insert_lane(0, 20).find(L"折叠谱") != std::wstring::npos &&
                  rf.editor_chart().notes.size() == 4,
              "fold guard: insert rejected");
        check(rf.editor_delete(20).find(L"折叠谱") != std::wstring::npos &&
                  rf.editor_chart().notes.size() == 4,
              "fold guard: delete rejected");
        check(rf.editor_clear_all(20).find(L"折叠谱") != std::wstring::npos &&
                  rf.editor_chart().notes.size() == 4,
              "fold guard: clear rejected");
        check(rf.editor_adjust(10, 20).find(L"折叠谱") != std::wstring::npos &&
                  rf.editor_chart().notes[1].at == before[1].at,
              "fold guard: adjust rejected");
        check(rf.editor_set_value_ms(1, 0, 999, 20).find(L"折叠谱") != std::wstring::npos &&
                  rf.editor_chart().notes[1].at == before[1].at,
              "fold guard: set_value rejected");
        check(rf.editor_input_begin(1, 0, 20).find(L"折叠谱") != std::wstring::npos &&
                  !rf.editor_edit_active,
              "fold guard: inline edit rejected");
        check(rf.editor_quantize_ex(16, 100, 20).find(L"折叠谱") != std::wstring::npos &&
                  rf.editor_chart().notes[1].at == before[1].at,
              "fold guard: quantize_ex rejected");
        check(rf.editor_quantize(20).find(L"折叠谱") != std::wstring::npos &&
                  rf.editor_chart().notes[1].at == before[1].at,
              "fold guard: grid quantize rejected");
        check(rf.editor_restore_raw(20).find(L"折叠谱") != std::wstring::npos,
              "fold guard: restore raw rejected");
        std::vector<xg::Note> played;
        for (int i = 0; i < 3; ++i) played.push_back({i, (int64_t)i * 100000, 50000});
        check(rf.editor_apply_recording(played, 0, 20).find(L"折叠谱") != std::wstring::npos &&
                  rf.editor_chart().notes.size() == 4,
              "fold guard: recording rejected");

        // 谱面信息卡：步进只读，标题 / BPM 仍可改
        check(rf.meta_input_begin(1).find(L"只读") != std::wstring::npos &&
                  !rf.meta_edit.active,
              "fold guard: step input rejected as read-only");
        check(rf.meta_input_begin(0).empty() && rf.meta_edit.active,
              "fold guard: bpm input allowed");
        rf.meta_edit.cancel();
        check(rf.meta_input_begin(2).empty() && rf.meta_edit.active,
              "fold guard: title input allowed");
        rf.meta_edit.cancel();
        check(rf.editor_set_meta(240, 16, 20).find(L"只读") != std::wstring::npos &&
                  rf.editor_chart().step == 8,
              "fold guard: step change rejected");
        const std::wstring bmsg = rf.editor_set_meta(240, 8, 20);
        check(bmsg.find(L"BPM") != std::wstring::npos && rf.editor_chart().bpm == 240 &&
                  rf.editor_chart().notes[1].at == before[1].at / 2,
              "fold guard: bpm change scales times in folded chart",
              std::to_string(rf.editor_chart().notes[1].at));

        // 改显示轨仍可用且可撤销，原始音级不变
        const std::wstring vmsg = rf.editor_set_view(0, 2);
        check(vmsg.find(L"显示轨") != std::wstring::npos &&
                  rf.editor_chart().notes[0].view == 2 &&
                  rf.editor_chart().notes[0].lane == before[0].lane,
              "fold guard: set_view still allowed");
        rf.editor_undo(20);
        check(rf.editor_chart().notes[0].view == before[0].view,
              "fold guard: view change undoable");

        // 还原普通谱：曲库筛选立即回「全部」，撤销/重做同步切回；
        // 放弃未保存修改（重读磁盘）后恢复折叠态与折叠库筛选
        check(rf.editor_unfold().find(L"还原为普通") != std::wstring::npos &&
                  !rf.editor_is_folded() && rf.filter() == studio::Filter::All &&
                  rf.fold_type() == 0,
              "unfold: editor switches to normal and filter returns to All");
        check(rf.editor_undo(20).find(L"撤销") != std::wstring::npos &&
                  rf.editor_is_folded() && rf.filter() == studio::Filter::Folded,
              "unfold undo: folded state and Folded filter restored");
        check(rf.editor_redo(20).find(L"重做") != std::wstring::npos &&
                  !rf.editor_is_folded() && rf.filter() == studio::Filter::All,
              "unfold redo: normal state and All filter restored");
        check(rf.editor_reload() && rf.editor_is_folded() &&
                  rf.filter() == studio::Filter::Folded,
              "unfold discard (reload): folded chart and Folded filter restored");

        _wunlink(abs.c_str());
        _wrmdir(chartsDir.c_str());
        _wrmdir(dir.c_str());
    }

    std::printf("\n[7] 曲库删除：内置可删、删文件、草稿与状态收尾\n");
    {
        const std::wstring dir = L".\\test_delete_tmp";
        const std::wstring chartsDir = dir + L"\\charts";
        _wmkdir(dir.c_str());
        _wmkdir(chartsDir.c_str());

        const std::string builtinText =
            "title: 小星星\nbuiltin: xiaoxingxing\nbpm: 120\nstep: 4\nmode: event\n\n@0 1 280\n";
        const std::string aText = "title: 甲谱\nbpm: 100\nstep: 8\nmode: event\n\n@0 1 280\n";
        const std::string bText = "title: 乙谱\nbpm: 140\nstep: 8\nmode: event\n\n@0 2 280\n";
        const std::wstring builtinRel = L"charts\\xiaoxingxing.xbgd";
        const std::wstring aRel = L"charts\\jia.xbgd";
        const std::wstring bRel = L"charts\\yi.xbgd";
        xg::file_write_all(dir + L"\\" + builtinRel, builtinText);
        xg::file_write_all(dir + L"\\" + aRel, aText);
        xg::file_write_all(dir + L"\\" + bRel, bText);

        StudioModel dm;
        dm.set_base_dir(dir);
        check(dm.add_chart_from_text(builtinRel, builtinText) &&
                  dm.add_chart_from_text(aRel, aText) &&
                  dm.add_chart_from_text(bRel, bText) &&
                  dm.charts().size() == 3,
              "delete test: three charts loaded");
        check(dm.charts()[0].builtin && !dm.charts()[1].builtin,
              "delete test: builtin flag set only for 小星星");
        check(dm.charts()[0].instrument == L"recorder" && dm.charts()[0].difficulty == 1,
              "builtin chart defaults to recorder instrument and 1-star difficulty");

        // 内置谱面仍保留到最后一轮再删，避免影响后续索引
        std::string still;
        check(xg::file_read_all(dir + L"\\" + builtinRel, still) && still == builtinText,
              "delete test: builtin file available before deletion");

        // 打开甲谱后删除：文件消失、条目移除、编辑器状态清掉
        check(dm.open_editor(1), "delete test: opened 甲谱 before deleting it");
        check(dm.delete_chart(1), "delete test: 甲谱 deleted",
              std::string(dm.last_error().begin(), dm.last_error().end()));
        check(!xg::file_read_all(dir + L"\\" + aRel, still), "delete test: 甲谱 file removed");
        check(dm.charts().size() == 2 && !dm.editor_loaded() && dm.editing_chart() < 0,
              "delete test: library entry + editor session cleared");

        // 草稿可删（无文件），不留下空壳编辑器
        check(dm.new_chart(), "delete test: draft opened");
        const int draftIdx = dm.selected_chart();
        check(draftIdx >= 0 && dm.charts()[draftIdx].draft, "delete test: draft entry exists");
        check(dm.delete_chart(draftIdx) && !dm.editor_loaded(),
              "delete test: draft removed without file");

        // 越界 no-op；乙谱按内容删除后曲库只剩内置谱
        check(!dm.delete_chart(99) && dm.charts().size() == 2, "delete test: out-of-range no-op");
        check(dm.delete_chart(1) && !xg::file_read_all(dir + L"\\" + bRel, still),
              "delete test: 乙谱 file removed");
        check(dm.charts().size() == 1 && dm.charts()[0].builtin,
              "delete test: only builtin chart remains");

        // 内置谱面现在也可以删除：文件与最后一条曲库条目一起消失
        check(dm.delete_chart(0) && !xg::file_read_all(dir + L"\\" + builtinRel, still) &&
                  dm.charts().empty(),
              "delete test: builtin chart deleted",
              std::string(dm.last_error().begin(), dm.last_error().end()));

        _wrmdir(chartsDir.c_str());
        _wrmdir(dir.c_str());
    }

    // [7] 设置页标签：外观占位已删除、新增赞助，默认进入玩法与判定，无轨玩法默认键盘
    {
        StudioModel sm;
        check(studio::kSettingsTabCount == 5 && sm.settings_tab == studio::SettingsTab::Gameplay,
              "settings: 5 tabs incl. Sponsor, default Gameplay (Appearance removed)");
        check(studio::SettingsTab::Sponsor == static_cast<studio::SettingsTab>(2),
              "settings: Sponsor tab sits between Keys and Target");
        check(!sm.settings.brick_mouse, "settings: brick control defaults to keyboard");
        check(!sm.settings.defense_mouse, "settings: 4k defense control defaults to keyboard");
        check(!sm.welcome_visible, "welcome: hidden by default in model tests");
        sm.open_welcome();
        check(sm.welcome_visible, "welcome: open sets modal flag");
        sm.close_welcome();
        check(!sm.welcome_visible, "welcome: close clears modal flag");
    }

    std::printf("\n[8] 折叠谱：右侧多选、合并压成一行「合N」、拆分恢复、中区只移选择框\n");
    {
        const std::wstring dir = L".\\test_fold_merge_tmp";
        const std::wstring chartsDir = dir + L"\\charts";
        _wmkdir(dir.c_str());
        _wmkdir(chartsDir.c_str());

        // 4 个同一显示轨（view=2 → 「轨3 / 合3」）的连续音 + 1 个另一显示轨（view=1 → 「轨2」）
        const std::string foldedText =
            "title: 合并测试\nbpm: 120\nstep: 8\nlead: 2000ms\nmode: event\nfold: 4\n\n"
            "@0 5 280 3 -1\n@374 6 280 3 -1\n@748 7 280 3 -1\n@1122 5 280 3 -1\n@1500 2 280 2 -1\n";
        const std::wstring rel = L"charts\\合并测试.xbgd";
        const std::wstring abs = dir + L"\\" + rel;
        xg::file_write_all(abs, foldedText);

        StudioModel fm;
        fm.set_base_dir(dir);
        check(fm.add_chart_from_text(rel, foldedText), "merge test: folded chart loaded");
        check(fm.open_editor(0) && fm.editor_is_folded(), "merge test: editor on folded chart");
        check(fm.editor_view_rows().size() == 5, "merge test: 5 display rows initially");
        check(fm.editor_selected.empty() && fm.editor_row == 0,
              "merge test: folded editor starts with cursor on row 0 and empty multi-select");
        fm.editor_toggle_select(0);   // 点第 1 行右侧「间隔 ms」列选中它
        check(fm.editor_selected == std::vector<int>{0} && fm.editor_row == 0,
              "merge test: right-side click selects row into multi-select");

        // 右侧多选（toggle_select 模型语义）：0 → 0,1 → 0,1,2，选择框跟随最后点击行
        fm.editor_toggle_select(1);
        fm.editor_toggle_select(2);
        check(fm.editor_selected == std::vector<int>({0, 1, 2}) && fm.editor_row == 2,
              "merge test: right-side clicks toggle multi-select");
        fm.editor_toggle_select(1);
        check(fm.editor_selected == std::vector<int>({0, 2}) && fm.editor_row == 1,
              "merge test: toggle again removes from selection, cursor follows click");
        const std::wstring gap_msg = fm.editor_merge_selected(20);
        check(gap_msg.find(L"不一致") != std::wstring::npos, "merge test: non-consecutive rejected",
              std::string(gap_msg.begin(), gap_msg.end()));
        check(fm.editor_view_rows().size() == 5, "merge test: rejected merge leaves table unchanged");
        fm.editor_toggle_select(1);   // 选回 0,1,2（连续）

        const std::wstring merge_msg = fm.editor_merge_selected(20);
        check(merge_msg.find(L"合3") != std::wstring::npos, "merge test: hint names 合3",
              std::string(merge_msg.begin(), merge_msg.end()));
        auto rows = fm.editor_view_rows();
        check(rows.size() == 3, "merge test: 3 rows compressed into 1",
              std::to_string(rows.size()));
        check(rows[0].group >= 0 && rows[0].members == 3 && rows[0].view == 2 &&
                  rows[0].at == 0 && rows[0].hold == 1028000,
              "merge test: merged row spans first at to last end",
              std::to_string(rows[0].hold));
        check(fm.editor_selected == std::vector<int>{0},
              "merge test: selection collapses to merged row");
        const auto& mn = fm.editor_chart().notes;
        check(mn[0].merge_group >= 0 && mn[0].merge_group == mn[1].merge_group &&
                  mn[1].merge_group == mn[2].merge_group && mn[3].merge_group == -1,
              "merge test: group assigned to selected notes only");
        const std::wstring edit_msg = fm.editor_input_begin(0, 0, 20);
        check(edit_msg.find(L"折叠谱") != std::wstring::npos && !fm.editor_edit_active,
              "merge test: folded value edit rejected (read-only)");

        // 右侧再点同一行是取消 / 重新选中的对称切换；选回「合3」后拆分恢复独立行
        check(fm.editor_toggle_select(0).empty() && fm.editor_selected.empty(),
              "merge test: right-side click toggles merged row off (empty allowed)");
        check(fm.editor_toggle_select(0).empty() &&
                  fm.editor_selected == std::vector<int>{0},
              "merge test: right-side click toggles merged row back on");
        const std::wstring split_msg = fm.editor_unmerge_selected(20);
        check(split_msg.find(L"恢复 3 行") != std::wstring::npos, "merge test: split hint",
              std::string(split_msg.begin(), split_msg.end()));
        rows = fm.editor_view_rows();
        check(rows.size() == 5 && rows[0].group == -1 && rows[1].group == -1 &&
                  rows[2].group == -1 && rows[0].hold == 280000,
              "merge test: split restores independent rows");
        check(fm.editor_selected == std::vector<int>({0, 1, 2}),
              "merge test: split restores selection to separated rows");

        // 连续但不同显示轨的两行（轨3 + 轨2）→ 提示不一致，不改动
        fm.editor_select_row(3);
        fm.editor_toggle_select(4);
        const std::wstring lane_msg = fm.editor_merge_selected(20);
        check(lane_msg.find(L"不一致") != std::wstring::npos &&
                  fm.editor_view_rows().size() == 5,
              "merge test: cross-lane selection rejected");

        // 右侧再点唯一选中行会取消选中（集合可为空，选择框仍停在该行）
        fm.editor_select_row(0);
        fm.editor_toggle_select(0);
        check(fm.editor_selected.empty() && fm.editor_row == 0,
              "merge test: toggling the last selected row clears multi-select");

        // 撤销：先拆回合并态，再撤销合并回初始 5 行
        check(fm.editor_undo(20).find(L"撤销") != std::wstring::npos &&
                  fm.editor_view_rows().size() == 3,
              "merge test: undo split restores merged row");
        check(fm.editor_undo(20).find(L"撤销") != std::wstring::npos &&
                  fm.editor_view_rows().size() == 5,
              "merge test: undo merge restores 5 rows");

        // 合并/拆分单按钮状态与点胶囊改显示轨（行区域多选沿用 toggle_select）
        {
            StudioModel fm2;
            fm2.set_base_dir(dir);
            check(fm2.add_chart_from_text(rel, foldedText), "fold op: chart reloaded");
            check(fm2.open_editor(0) && fm2.editor_is_folded(), "fold op: editor folded");
            auto st = fm2.editor_fold_op_state();
            check(!st.split && !st.usable, "fold op: empty selection -> merge disabled");
            // 点中区只移动选择框，不把该行加入多选集合
            fm2.editor_focus_row(2);
            st = fm2.editor_fold_op_state();
            check(!st.split && !st.usable && fm2.editor_selected.empty() &&
                      fm2.editor_row == 2,
                  "fold op: mid-row focus moves cursor without selecting");
            fm2.editor_toggle_select(0);
            fm2.editor_toggle_select(2);   // {0,2} 不连续
            st = fm2.editor_fold_op_state();
            check(!st.split && !st.usable, "fold op: non-contiguous selection -> merge disabled");
            fm2.editor_toggle_select(2);   // 回 {0}
            fm2.editor_toggle_select(1);   // {0,1} 连续同轨
            st = fm2.editor_fold_op_state();
            check(!st.split && st.usable, "fold op: contiguous same-view rows -> merge enabled");

            const int beforeView = fm2.editor_view_rows()[4].view;
            const std::wstring cv = fm2.editor_cycle_view(4);
            check(cv.find(L"显示轨") != std::wstring::npos &&
                      fm2.editor_view_rows()[4].view ==
                          (beforeView + 1) % fm2.editor_fold_keys() &&
                      fm2.editor_selected == std::vector<int>({0, 1}),
                  "fold op: cycle view on clicked row only, selection unchanged");
            fm2.editor_set_view(4, beforeView);

            const std::wstring mm = fm2.editor_merge_selected(20);
            st = fm2.editor_fold_op_state();
            check(mm.find(L"合") != std::wstring::npos && fm2.editor_view_rows().size() == 4 &&
                      st.split && st.usable,
                  "fold op: merged selection -> split button");
            // 选中合并行 + 单个同轨行 → 不是全部合并行 → 合并长按可用，并入已有合并组
            fm2.editor_toggle_select(1);
            st = fm2.editor_fold_op_state();
            check(!st.split && st.usable,
                  "fold op: merged + single row -> merge enabled (not split)");
            const std::wstring mm2 = fm2.editor_merge_selected(20);
            auto rows2 = fm2.editor_view_rows();
            st = fm2.editor_fold_op_state();
            check(mm2.find(L"合") != std::wstring::npos && rows2.size() == 3 &&
                      rows2[0].group >= 0 && rows2[0].members == 3 && st.split && st.usable,
                  "fold op: merge extends existing group; all-merged selection -> split");

            // 点中区走 editor_focus_row：移动选择框并清空多选集合，不改谱面
            fm2.editor_toggle_select(1);
            check(fm2.editor_selected == std::vector<int>({0, 1}),
                  "fold op: right-side multi-select holds 2 rows");
            const auto rowsBefore = fm2.editor_view_rows();
            const auto notesBefore = fm2.editor_chart().notes;
            fm2.editor_focus_row(2);
            check(fm2.editor_selected.empty() && fm2.editor_row == 2 &&
                      fm2.editor_view_rows().size() == rowsBefore.size() &&
                      fm2.editor_chart().notes.size() == notesBefore.size(),
                  "fold op: mid-row click moves cursor and clears multi-select");
            // 右侧点击重新建立多选，再逐个取消；清空后选择框停在最后点击行
            fm2.editor_toggle_select(0);
            fm2.editor_toggle_select(1);
            check(fm2.editor_selected == std::vector<int>({0, 1}) && fm2.editor_row == 1,
                  "fold op: right-side click rebuilds multi-select after clear");
            fm2.editor_toggle_select(0);
            fm2.editor_toggle_select(1);
            check(fm2.editor_selected.empty() && fm2.editor_row == 1,
                  "fold op: right-side toggle can clear multi-select; cursor stays");
        }

        _wunlink(abs.c_str());
        _wrmdir(chartsDir.c_str());
        _wrmdir(dir.c_str());
    }

    std::printf("\n[9] 标题行内编辑 / 折叠谱只归折叠库 / 拼音首字母搜索\n");
    {
        const std::wstring dir = L".\\test_lib_search_tmp";
        const std::wstring chartsDir = dir + L"\\charts";
        _wmkdir(dir.c_str());
        _wmkdir(chartsDir.c_str());
        const std::string star =
            "title: 小星星\nbuiltin: xiaoxingxing\nbpm: 120\nstep: 4\nmode: event\n\n@0 1 280\n";
        const std::string holdtest =
            "title: 长按测试\nbpm: 120\nstep: 4\nmode: event\n\n@0 2 280\n";
        const std::string sad =
            "title: 我的悲伤是水做的\nbpm: 100\nstep: 8\nmode: event\n\n@0 3 280\n";
        const std::string fold =
            "title: 折叠测试\nbpm: 120\nstep: 8\nmode: event\nfold: 4\n\n@0 1 280 2 -1\n";
        const std::wstring relStar = L"charts\\小星星.xbgd";
        const std::wstring relHold = L"charts\\长按测试.xbgd";
        const std::wstring relSad = L"charts\\我的悲伤是水做的.xbgd";
        const std::wstring relFold = L"charts\\折叠测试.xbgd";
        xg::file_write_all(dir + L"\\" + relStar, star);
        xg::file_write_all(dir + L"\\" + relHold, holdtest);
        xg::file_write_all(dir + L"\\" + relSad, sad);
        xg::file_write_all(dir + L"\\" + relFold, fold);

        StudioModel sm;
        sm.set_base_dir(dir);
        sm.add_chart_from_text(relStar, star);
        sm.add_chart_from_text(relHold, holdtest);
        sm.add_chart_from_text(relSad, sad);
        sm.add_chart_from_text(relFold, fold);
        check(sm.charts().size() == 4, "library search: 4 charts loaded");

        auto visible_titles = [&](const StudioModel& m) {
            std::vector<std::wstring> out;
            for (int i : m.visible()) out.push_back(m.charts()[i].title);
            return out;
        };
        sm.set_filter(studio::Filter::All);
        check(visible_titles(sm) == std::vector<std::wstring>({L"小星星", L"长按测试", L"我的悲伤是水做的"}),
              "library filter: All hides folded chart");

        sm.set_search(L"x");
        check(visible_titles(sm) == std::vector<std::wstring>({L"小星星"}),
              "pinyin search: x finds 小星星 by first initial");
        sm.set_search(L"X");
        check(visible_titles(sm) == std::vector<std::wstring>({L"小星星"}),
              "pinyin search: uppercase X matches too");
        sm.set_search(L"xx");
        check(visible_titles(sm) == std::vector<std::wstring>({L"小星星"}),
              "pinyin search: xx prefix-matches 小星星 initials xxx");
        sm.set_search(L"ca");
        check(visible_titles(sm) == std::vector<std::wstring>({L"长按测试"}),
              "pinyin search: ca finds 长按测试 (initials cacs)");
        sm.set_search(L"w");
        check(visible_titles(sm) == std::vector<std::wstring>({L"我的悲伤是水做的"}),
              "pinyin search: w finds 我的悲伤是水做的");
        sm.set_search(L"z");
        check(visible_titles(sm).empty(),
              "library filter: folded 折叠测试 not searched from All");
        sm.set_search(L"zd");
        sm.set_filter(studio::Filter::Folded);
        check(visible_titles(sm) == std::vector<std::wstring>({L"折叠测试"}),
              "pinyin search: Folded filter + zd finds 折叠测试");
        sm.set_search(L"小");
        sm.set_filter(studio::Filter::All);
        check(visible_titles(sm) == std::vector<std::wstring>({L"小星星"}),
              "search: Chinese substring still works");
        sm.set_search(L"");
        sm.set_filter(studio::Filter::Folded);
        check(visible_titles(sm) == std::vector<std::wstring>({L"折叠测试"}),
              "library filter: Folded shows only folded chart");

        // 收藏页（原“最近使用”）：列出已收藏的普通谱与折叠谱
        check(sm.open_editor(0), "library filter: open normal chart");
        sm.back_to_library();
        check(sm.open_editor(3) && sm.filter() == studio::Filter::Folded && sm.editor_is_folded(),
              "library filter: opening folded switches to Folded");
        sm.back_to_library();
        sm.set_filter(studio::Filter::Favorite);
        check(visible_titles(sm).empty(), "favorite: opening a chart does not auto-favorite it");
        sm.set_filter(studio::Filter::All);
        check(sm.toggle_favorite(0) && sm.charts()[0].favorite,
              "favorite: toggle on marks 小星星");
        {
            std::string fav;
            check(xg::file_read_all(dir + L"\\favorites.txt", fav) && fav == "xiaoxingxing\n",
                  "favorite: persisted to favorites.txt by chart id");
        }
        sm.set_filter(studio::Filter::Favorite);
        check(visible_titles(sm) == std::vector<std::wstring>({L"小星星"}),
              "favorite: Favorite filter lists favorited chart");
        // 折叠谱也可收藏：收藏后进入收藏页，同时仍保留在折叠库
        check(sm.toggle_favorite(3) && sm.charts()[3].favorite,
              "favorite: folded chart can be favorited");
        {
            std::string fav;
            check(xg::file_read_all(dir + L"\\favorites.txt", fav) &&
                      fav == "xiaoxingxing\n折叠测试\n",
                  "favorite: folded chart id persisted to favorites.txt");
        }
        check(visible_titles(sm) == std::vector<std::wstring>({L"小星星", L"折叠测试"}),
              "favorite: Favorite filter lists normal and folded favorited charts");
        sm.set_filter(studio::Filter::Folded);
        check(visible_titles(sm) == std::vector<std::wstring>({L"折叠测试"}),
              "favorite: favorited folded chart stays in Folded library");
        sm.set_filter(studio::Filter::All);
        check(visible_titles(sm) == std::vector<std::wstring>({L"小星星", L"长按测试", L"我的悲伤是水做的"}),
              "favorite: All still hides folded chart after favoriting");
        sm.set_filter(studio::Filter::Favorite);
        check(sm.is_favorite_id(L"xiaoxingxing") && sm.is_favorite_id(L"折叠测试"),
              "favorite: favorite id lookup includes folded chart");
        // 持久化：新模型读取同一目录即可恢复普通谱与折叠谱的收藏标记
        {
            StudioModel rl;
            rl.set_base_dir(dir);
            rl.add_chart_from_text(relStar, star);
            rl.add_chart_from_text(relSad, sad);
            rl.add_chart_from_text(relFold, fold);
            rl.set_filter(studio::Filter::Favorite);
            check(rl.charts()[0].favorite && !rl.charts()[1].favorite && rl.charts()[2].favorite &&
                      visible_titles(rl) == std::vector<std::wstring>({L"小星星", L"折叠测试"}),
                  "favorite: reload restores normal and folded favorite flags");
            check(rl.toggle_favorite(1) && rl.is_favorite_id(L"我的悲伤是水做的"),
                  "favorite: second chart favorited");
            check(rl.delete_chart(1) && !rl.is_favorite_id(L"我的悲伤是水做的"),
                  "favorite: deleting chart drops its favorite record");
            check(visible_titles(rl) == std::vector<std::wstring>({L"小星星", L"折叠测试"}),
                  "favorite: deleted chart gone from Favorite list");
        }
        sm.set_filter(studio::Filter::All);
        check(!sm.toggle_favorite(0) && !sm.charts()[0].favorite,
              "favorite: toggle off removes favorite");
        sm.set_filter(studio::Filter::Favorite);
        check(visible_titles(sm) == std::vector<std::wstring>({L"折叠测试"}),
              "favorite: folded favorite remains after normal chart un-favorited");
        check(!sm.toggle_favorite(3) && !sm.charts()[3].favorite,
              "favorite: folded chart can be un-favorited");
        check(visible_titles(sm).empty(), "favorite: Favorite filter empties after un-favorite");
        sm.toggle_favorite(0);   // 重新收藏，验证搜索/拼音可与收藏页叠加
        sm.set_filter(studio::Filter::All);

        // 折叠谱拆回普通谱并保存：归回「全部」，不再留在折叠库
        std::wstring saveMsg, saveErr;
        check(sm.open_editor(3), "unfold: reopen folded chart");
        check(sm.editor_unfold().find(L"还原为普通") != std::wstring::npos,
              "unfold folded chart in editor");
        check(sm.editor_save(&saveMsg, &saveErr), "save unfolded chart", xg::to_u8(saveErr));
        check(sm.charts()[3].fold_keys == 7 && sm.charts()[3].source.find(L"折叠") == std::wstring::npos,
              "save syncs fold_keys and source back to normal");
        sm.set_filter(studio::Filter::Folded);
        check(visible_titles(sm).empty(), "unfolded chart leaves Folded library");
        sm.set_filter(studio::Filter::All);
        check(std::find(visible_titles(sm).begin(), visible_titles(sm).end(), L"折叠测试") !=
                  visible_titles(sm).end(),
              "unfolded chart returns to All list");

        // 标题行内编辑：覆盖预填、去首尾空白、可撤销重做、空标题拒绝
        StudioModel td;
        td.set_base_dir(dir);
        check(td.new_chart() && td.editor_chart().title == "新谱面", "title: draft opens");
        check(td.toggle_favorite(0), "favorite: draft can be toggled in memory");
        td.editor_insert_lane(0, 20);
        check(td.meta_input_begin(2).empty() && td.meta_edit.active &&
                  td.meta_edit_field == 2 && td.meta_edit.buf == L"新谱面" &&
                  td.meta_edit.caret == 3 && !td.meta_edit.fresh,
              "title: click prefills current title with caret at end");
        td.meta_edit.caret_left();
        check(td.meta_edit.caret == 2, "title: Left moves caret");
        td.meta_edit.caret_right();
        check(td.meta_edit.caret == 3, "title: Right moves caret");
        td.meta_edit.backspace();
        check(td.meta_edit.buf == L"新谱" && td.meta_edit.caret == 2,
              "title: Backspace deletes one char before caret (not whole field)");
        td.meta_edit.caret_home();
        td.meta_edit.delete_forward();
        check(td.meta_edit.buf == L"谱" && td.meta_edit.caret == 0,
              "title: Home + Delete removes char at caret");
        td.meta_input_char(L'夜');
        td.meta_input_char(L'曲');
        check(td.meta_edit.buf == L"夜曲谱" && td.meta_edit.caret == 2,
              "title: typing inserts at caret");
        td.meta_edit.caret_end();
        td.meta_edit.backspace();
        td.meta_input_text(L" No.1");
        check(td.meta_edit.buf == L"夜曲 No.1" && td.meta_edit.caret == 7,
              "title: paste inserts at caret");
        // Ctrl+A 全选 → Ctrl+C 复制 → 输入 / 退格 / 粘贴替换选区
        check(td.meta_edit.selection().empty() && !td.meta_edit.sel_range(nullptr, nullptr),
              "title: no selection by default");
        td.meta_edit.select_all();
        int slo = -1, shi = -1;
        check(td.meta_edit.sel_range(&slo, &shi) && slo == 0 && shi == 7 &&
                  td.meta_edit.selection() == L"夜曲 No.1",
              "title: Ctrl+A selects all text");
        td.meta_edit.caret_left();
        check(td.meta_edit.selection().empty() && !td.meta_edit.sel_range(&slo, &shi) &&
                  td.meta_edit.caret == 6,
              "title: moving caret clears selection");
        td.meta_edit.select_all();
        td.meta_edit.backspace();
        check(td.meta_edit.buf.empty() && td.meta_edit.caret == 0 &&
                  td.meta_edit.selection().empty(),
              "title: Backspace deletes whole selection");
        td.meta_input_text(L"abc");
        td.meta_edit.select_all();
        td.meta_input_char(L'X');
        check(td.meta_edit.buf == L"X" && td.meta_edit.caret == 1 &&
                  td.meta_edit.selection().empty(),
              "title: typing replaces selection");
        td.meta_edit.select_all();
        td.meta_input_text(L"夜曲 No.1");
        check(td.meta_edit.buf == L"夜曲 No.1" && td.meta_edit.caret == 7,
              "title: paste replaces selection");
        const std::wstring title_msg = td.meta_input_commit(20);
        check(xg::from_u8(td.editor_chart().title) == L"夜曲 No.1" && td.editor_dirty() &&
                  title_msg.find(L"标题已改为") != std::wstring::npos,
              "title: commit trims and applies new title");
        check(td.editor_undo(20).find(L"撤销") != std::wstring::npos &&
                  xg::from_u8(td.editor_chart().title) == L"新谱面",
              "title: undo restores old title");
        check(td.editor_redo(20).find(L"重做") != std::wstring::npos &&
                  xg::from_u8(td.editor_chart().title) == L"夜曲 No.1",
              "title: redo reapplies new title");
        check(td.meta_input_begin(2).empty(), "title: reopen edit");
        while (!td.meta_edit.buf.empty()) td.meta_edit.backspace();
        check(td.meta_edit.buf.empty() && td.meta_edit.caret == 0,
              "title: repeated Backspace clears field at the end");
        const std::wstring empty_msg = td.meta_input_commit(20);
        check(empty_msg.find(L"不能为空") != std::wstring::npos &&
                  xg::from_u8(td.editor_chart().title) == L"夜曲 No.1",
              "title: empty title rejected without change");
        check(td.meta_input_begin(2).empty() && td.meta_input_commit(20).find(L"没有变化") != std::wstring::npos,
              "title: unchanged commit reports no change");
        std::wstring tmsg, terr;
        check(td.editor_save(&tmsg, &terr) && td.charts()[0].title == L"夜曲 No.1",
              "title: save writes file and syncs summary title", xg::to_u8(terr));
        check(td.charts()[0].favorite && td.is_favorite_id(L"夜曲 No.1"),
              "favorite: draft favorite carries over to saved file id");

        _wunlink((dir + L"\\favorites.txt").c_str());
        _wunlink((dir + L"\\charts\\小星星.xbgd").c_str());
        _wunlink((dir + L"\\charts\\长按测试.xbgd").c_str());
        _wunlink((dir + L"\\charts\\我的悲伤是水做的.xbgd").c_str());
        _wunlink((dir + L"\\charts\\折叠测试.xbgd").c_str());
        _wunlink((dir + L"\\charts\\夜曲 No.1.xbgd").c_str());
        _wrmdir(chartsDir.c_str());
        _wrmdir(dir.c_str());
    }

    std::printf("\n[10] 多键折叠库按类型（键数）分类\n");
    {
        const std::wstring dir = L".\\test_fold_type_tmp";
        const std::wstring chartsDir = dir + L"\\charts";
        _wmkdir(dir.c_str());
        _wmkdir(chartsDir.c_str());
        const std::string f2 = "title: 两键谱\nbpm: 120\nstep: 8\nmode: event\nfold: 2\n\n@0 1 280 2 -1\n";
        const std::string f5 = "title: 五键谱\nbpm: 120\nstep: 8\nmode: event\nfold: 5\n\n@0 1 280 2 -1\n";
        const std::string f5b = "title: 另一首五键谱\nbpm: 120\nstep: 8\nmode: event\nfold: 5\n\n@0 2 280 3 -1\n";
        const std::string fh = "title: 横向两键谱\nbpm: 120\nstep: 8\nmode: event\nfold: 2\nfold_style: horizontal\n\n@0 1 280 1 -1\n";
        const std::string normal = "title: 普通谱\nbpm: 120\nstep: 4\nmode: event\n\n@0 1 280\n";
        const std::wstring r2 = L"charts\\两键谱.xbgd";
        const std::wstring r5 = L"charts\\五键谱.xbgd";
        const std::wstring r5b = L"charts\\另一首五键谱.xbgd";
        const std::wstring rh = L"charts\\横向两键谱.xbgd";
        const std::wstring rn = L"charts\\普通谱.xbgd";
        xg::file_write_all(dir + L"\\" + r2, f2);
        xg::file_write_all(dir + L"\\" + r5, f5);
        xg::file_write_all(dir + L"\\" + r5b, f5b);
        xg::file_write_all(dir + L"\\" + rh, fh);
        xg::file_write_all(dir + L"\\" + rn, normal);

        StudioModel fm;
        fm.set_base_dir(dir);
        fm.add_chart_from_text(r2, f2);
        fm.add_chart_from_text(r5, f5);
        fm.add_chart_from_text(r5b, f5b);
        fm.add_chart_from_text(rh, fh);
        fm.add_chart_from_text(rn, normal);
        auto has_title = [](const StudioModel& m, const wchar_t* t) {
            for (int i : m.visible())
                if (m.charts()[i].title == t) return true;
            return false;
        };
        auto index_of = [](const StudioModel& m, const wchar_t* t) {
            for (int i = 0; i < (int)m.charts().size(); ++i)
                if (m.charts()[i].title == t) return i;
            return -1;
        };

        fm.set_filter(studio::Filter::Folded);
        check(fm.fold_type() == 0 && fm.visible().size() == 4,
              "fold type: Folded library defaults to all folded charts");
        check(has_title(fm, L"五键谱") && has_title(fm, L"两键谱") &&
                  has_title(fm, L"横向两键谱-布谷快跑") && !has_title(fm, L"普通谱"),
              "fold type: all folded charts listed, normal chart excluded");

        fm.set_fold_type(5);
        check(fm.visible().size() == 2 && has_title(fm, L"五键谱") && has_title(fm, L"另一首五键谱") &&
                  !has_title(fm, L"两键谱"),
              "fold type: 5-key filter shows only 5-key folded charts");
        fm.set_fold_type(2);
        check(fm.visible().size() == 1 && has_title(fm, L"两键谱") &&
                  !has_title(fm, L"横向两键谱-布谷快跑"),
              "fold type: 2-key filter shows only 2-key folded chart, not 布谷快跑");
        fm.set_fold_type(7);
        check(fm.visible().size() == 1 && has_title(fm, L"横向两键谱-布谷快跑"),
              "fold type: 布谷快跑 filter shows only horizontal 2-key chart");
        fm.set_fold_type(3);
        check(fm.visible().empty(), "fold type: empty type shows no chart");
        fm.set_fold_type(99);
        check(fm.fold_type() == 10 && fm.visible().empty(), "fold type: out-of-range clamps to 10");
        fm.set_fold_type(-1);
        check(fm.fold_type() == 0 && fm.visible().size() == 4, "fold type: 0 restores all folded charts");

        // 类型筛选与搜索叠加
        fm.set_fold_type(5);
        fm.set_search(L"五");
        check(fm.visible().size() == 2, "fold type: type filter combines with search");
        fm.set_search(L"两");
        check(fm.visible().empty(), "fold type: search still respects selected type");
        fm.set_search(L"");
        check(fm.visible().size() == 2, "fold type: clearing search restores type view");

        // 打开不同键数的折叠谱后，类型筛选自动复位，返回列表能看到它
        const int i5 = index_of(fm, L"五键谱");
        const int i2 = index_of(fm, L"两键谱");
        const int in = index_of(fm, L"普通谱");
        fm.set_fold_type(2);
        check(fm.open_editor(i2), "fold type: open 2-key folded chart");
        check(fm.fold_type() == 2, "fold type: matching type kept");
        fm.back_to_library();
        check(fm.fold_type() == 2 && has_title(fm, L"两键谱"), "fold type: back keeps matching type");
        fm.set_fold_type(5);
        check(fm.open_editor(i2), "fold type: open 2-key chart while 5-key filter active");
        check(fm.fold_type() == 0, "fold type: mismatching type resets to all");
        fm.back_to_library();
        check(has_title(fm, L"两键谱") && fm.selected_chart() == i2,
              "fold type: reopened chart visible and selected after back");
        fm.set_fold_type(5);
        check(fm.open_editor(i5), "fold type: open 5-key chart under 5-key filter");
        fm.back_to_library();
        check(fm.fold_type() == 5 && fm.visible().size() == 2, "fold type: matching type preserved after back");

        // 打开普通谱：离开折叠库并清除类型筛选
        check(fm.open_editor(in), "fold type: open normal chart from folded filter");
        check(fm.filter() == studio::Filter::All && fm.fold_type() == 0,
              "fold type: opening normal chart switches to All and clears type");
        fm.back_to_library();
        fm.set_filter(studio::Filter::Folded);
        fm.set_fold_type(5);
        fm.set_filter(studio::Filter::All);
        check(fm.fold_type() == 0, "fold type: switching filter out of Folded clears type");
        fm.set_filter(studio::Filter::Folded);
        check(fm.fold_type() == 0 && fm.visible().size() == 4,
              "fold type: re-entering Folded starts from all charts");

        for (int i = (int)fm.charts().size() - 1; i >= 0; --i)
            if (!fm.charts()[i].chart_file.empty())
                _wunlink((dir + L"\\" + fm.charts()[i].chart_file).c_str());
        _wrmdir(chartsDir.c_str());
        _wrmdir(dir.c_str());
    }

    std::printf("\n[11] 谱面评分：ratings.txt 读取 / 跟弹返回刷新 / 删除清理 / 草稿保存\n");
    {
        const std::wstring dir = L".\\test_rating_model_tmp";
        const std::wstring chartsDir = dir + L"\\charts";
        _wmkdir(dir.c_str());
        _wmkdir(chartsDir.c_str());
        const std::string star =
            "title: 小星星\nbpm: 120\nstep: 4\nmode: event\n\n@0 1 280\n";
        const std::string fold =
            "title: 折叠评分\nbpm: 120\nstep: 8\nmode: event\nfold: 2\n\n@0 1 280 2 -1\n";
        const std::wstring relStar = L"charts\\小星星.xbgd";
        const std::wstring relFold = L"charts\\折叠评分.xbgd";
        xg::file_write_all(dir + L"\\" + relStar, star);
        xg::file_write_all(dir + L"\\" + relFold, fold);

        // 模拟跟弹层曲终已写入：金 S（内置《小星星》按文件主干小星星记）与 A（折叠谱）
        check(chart_rating::record(dir, L"小星星", chart_rating::Grade::SGold) &&
                  chart_rating::record(dir, L"折叠评分", chart_rating::Grade::A),
              "rating model: seed ratings.txt");

        StudioModel rm;
        rm.set_base_dir(dir);
        rm.add_chart_from_text(relStar, star);
        rm.add_chart_from_text(relFold, fold);
        check(rm.charts()[0].rating == chart_rating::Grade::SGold,
              "rating model: builtin chart reads rating by file stem, not special id");
        check(rm.charts()[1].rating == chart_rating::Grade::A,
              "rating model: folded chart reads rating too");

        // 跟弹层退出返回：模拟评分提升后 refresh 重读（不改变选中 / 筛选 / 搜索）
        rm.select_chart(1);
        check(chart_rating::record(dir, L"折叠评分", chart_rating::Grade::SSilver),
              "rating model: overlay writes improved grade");
        rm.refresh_ratings();
        check(rm.charts()[0].rating == chart_rating::Grade::SGold &&
                  rm.charts()[1].rating == chart_rating::Grade::SSilver,
              "rating model: refresh_ratings picks up new grade");
        check(rm.selected_chart() == 1 && rm.filter() == studio::Filter::All &&
                  rm.search().empty(),
              "rating model: refresh keeps selection / filter / search");

        // 删除谱面：同步清掉评分记录，日后同名文件不会继承旧评分
        check(rm.delete_chart(1), "rating model: delete rated chart");
        {
            auto list = chart_rating::load(dir);
            check(list.size() == 1 && chart_rating::lookup(list, L"折叠评分") == chart_rating::Grade::None &&
                      chart_rating::lookup(list, L"小星星") == chart_rating::Grade::SGold,
                  "rating model: deleting chart erases its rating record");
        }

        // 草稿无评分；保存后跟弹层按新文件主干写入，refresh 后显示
        StudioModel dm;
        dm.set_base_dir(dir);
        check(dm.new_chart() && dm.charts()[0].rating == chart_rating::Grade::None,
              "rating model: new draft starts unrated");
        dm.editor_insert_lane(0, 20);
        std::wstring msg, err;
        check(dm.editor_save(&msg, &err), "rating model: save draft", xg::to_u8(err));
        const std::wstring savedStem = chart_rating::key_from_path(dm.charts()[0].chart_file);
        check(!savedStem.empty() && dm.charts()[0].rating == chart_rating::Grade::None,
              "rating model: saved draft still unrated until played");
        check(chart_rating::record(dir, savedStem, chart_rating::Grade::B),
              "rating model: overlay rates saved draft file");
        dm.refresh_ratings();
        check(dm.charts()[0].rating == chart_rating::Grade::B,
              "rating model: refresh shows rating on saved draft file");

        for (int i = (int)dm.charts().size() - 1; i >= 0; --i)
            if (!dm.charts()[i].chart_file.empty())
                _wunlink((dir + L"\\" + dm.charts()[i].chart_file).c_str());
        _wunlink((dir + L"\\charts\\小星星.xbgd").c_str());
        _wunlink((dir + L"\\ratings.txt").c_str());
        _wrmdir(chartsDir.c_str());
        _wrmdir(dir.c_str());
    }

    std::printf("\n[12] 多段变速谱：标记随文件头往返，禁止网格量化\n");
    {
        const std::wstring dir = L".\\test_multi_tempo_tmp";
        const std::wstring chartsDir = dir + L"\\charts";
        _wmkdir(dir.c_str());
        _wmkdir(chartsDir.c_str());
        const std::string mt =
            "title: 变速测试\nbpm: 120\nstep: 8\nlead: 2000ms\ntempo: multi\nmode: event\n\n"
            "@0 1 280\n@500 2 280\n@1000 3 280\n";
        const std::wstring rel = L"charts\\变速测试.xbgd";
        const std::wstring abs = dir + L"\\" + rel;
        xg::file_write_all(abs, mt);
        StudioModel mtm;
        mtm.set_base_dir(dir);
        check(mtm.add_chart_from_text(rel, mt) && mtm.open_editor(0) &&
                  mtm.editor_chart().multi_tempo,
              "multi-tempo: header flag loaded into chart");
        const auto before = mtm.editor_chart().notes;
        const std::wstring q1 = mtm.editor_quantize(20);
        const std::wstring q2 = mtm.editor_quantize_ex(16, 100, 20);
        check(q1.find(L"多段变速") != std::wstring::npos &&
                  q2.find(L"多段变速") != std::wstring::npos,
              "multi-tempo: grid quantize and quantize_ex refused");
        check(mtm.editor_chart().multi_tempo && before.size() == 3 &&
                  mtm.editor_chart().notes.size() == before.size() &&
                  mtm.editor_chart().notes[1].at == before[1].at,
              "multi-tempo: chart unchanged after refused quantize");
        xg::Chart round;
        const std::string saved = xg::chart_serialize(mtm.editor_chart());
        const xg::ParseResult pr = xg::chart_parse(saved, round);
        check(pr.ok && round.multi_tempo, "multi-tempo: serialize/parse round-trip keeps flag");
        _wunlink(abs.c_str());
        _wrmdir(chartsDir.c_str());
        _wrmdir(dir.c_str());
    }

    std::printf("\n[13] JSON 谱面导入：写 charts、入库选中、重名编号、失败报告\n");
    {
        const std::wstring dir = L".\\test_json_import_tmp";
        const std::wstring chartsDir = dir + L"\\charts";
        _wmkdir(dir.c_str());
        _wmkdir(chartsDir.c_str());
        const std::wstring src_json = dir + L"\\星.json";
        const std::string jtext =
            "{\"title\":\"导入测试\",\"bpm\":120,\"sheet\":\"0 [AS] J - [K0]\","
            "\"instrument\":\"guitar\",\"subtitle\":\"出处 · 副标题\",\"author\":\"谱师甲\","
            "\"tags\":[\"游戏\",\"和风\"],\"difficulty\":2,"
            "\"notes\":\"第一行说明\\n第二行说明\"}";
        xg::file_write_all(src_json, jtext);

        StudioModel jm;
        jm.set_base_dir(dir);
        const studio::ImportOutcome r = jm.import_chart_file(src_json);
        check(r.ok && r.json_chart && !r.midi && r.note_count == 4 && r.bpm == 120 &&
                  r.rel_path == L"charts\\导入测试.xbgd",
              "json import ok -> charts\\导入测试.xbgd (4 notes, 120 bpm)",
              xg::to_u8(r.report.head));
        std::string saved;
        check(xg::file_read_all(dir + L"\\" + r.rel_path, saved) &&
                  saved.find("mode: event") != std::string::npos &&
                  saved.find("json: measures1 tokens5 bpm120 notes4") != std::string::npos,
              "imported .xbgd written with event mode & json meta");
        check(jm.charts().size() == 1 && jm.selected_chart() == 0 &&
                  jm.charts()[0].title == L"导入测试",
              "library has imported chart selected");
        {
            const studio::ChartSummary& js = jm.charts()[0];
            check(js.instrument == L"guitar" && js.subtitle == L"出处 · 副标题" &&
                      js.author == L"谱师甲" && js.difficulty == 2 &&
                      js.notes_text == L"第一行说明 第二行说明",
                  "json metadata anno in summary (instrument/subtitle/author/difficulty/notes)",
                  xg::to_u8(js.instrument + L"|" + js.subtitle + L"|" + js.author + L"|" +
                            js.notes_text + L"|" + std::to_wstring(js.difficulty)));
            check(js.tags.size() == 3 && js.tags[0] == L"导入" && js.tags[1] == L"游戏" &&
                      js.tags[2] == L"和风",
                  "json tags appended after 导入",
                  js.tags.size() >= 3 ? xg::to_u8(js.tags[1] + L"/" + js.tags[2]) : "size");
            check(js.description == L"第一行说明 第二行说明", "description uses json notes",
                  xg::to_u8(js.description));
            check(studio::instrument_label(L"recorder") == L"竖笛" &&
                      studio::instrument_label(L"guitar") == L"吉他" &&
                      studio::instrument_label(L"piano") == L"piano" &&
                      studio::difficulty_label(1) == L"入门" && studio::difficulty_label(2) == L"进阶" &&
                      studio::difficulty_label(3) == L"挑战",
                  "metadata display labels");
            StudioModel jm2;
            check(jm2.add_chart_from_text(r.rel_path, saved), "reload saved chart into fresh model");
            const studio::ChartSummary& jr = jm2.charts()[0];
            check(jr.instrument == L"guitar" && jr.subtitle == L"出处 · 副标题" &&
                      jr.author == L"谱师甲" && jr.difficulty == 2 && jr.tags.size() == 3 &&
                      jr.notes_text == L"第一行说明 第二行说明",
                  "json metadata survives reload from .xbgd comments",
                  xg::to_u8(jr.author + L"|" + jr.notes_text));
        }

        const studio::ImportOutcome r2 = jm.import_chart_file(src_json);
        check(r2.ok && r2.rel_path == L"charts\\导入测试-2.xbgd",
              "same title again gets -2 suffix", xg::to_u8(r2.rel_path));

        const std::wstring bad_json = dir + L"\\bad.json";
        xg::file_write_all(bad_json, "{\"bpm\":120,\"sheet\":\"0 | [KX]\"}");
        const studio::ImportOutcome f = jm.import_chart_file(bad_json);
        check(!f.ok && f.json_chart && f.report.visible && f.report.title == L"无法导入 JSON 谱面" &&
                  f.report.code == L"E_TOKEN" &&
                  f.report.head.find(L"第 2 小节第 1 个记号「[KX]」") != std::wstring::npos,
              "bad json import report carries located E_TOKEN", xg::to_u8(f.report.head));
        check(jm.charts().size() == 2, "bad json adds no chart");

        _wunlink((chartsDir + L"\\导入测试.xbgd").c_str());
        _wunlink((chartsDir + L"\\导入测试-2.xbgd").c_str());
        _wunlink(src_json.c_str());
        _wunlink(bad_json.c_str());
        _wrmdir(chartsDir.c_str());
        _wrmdir(dir.c_str());
    }
    {
        // 缺少 charts 目录（只拷贝 exe 到空目录）：导入应自动创建目录并成功，而不是报写文件失败
        const std::wstring dir = L".\\test_import_nocharts_tmp";
        _wmkdir(dir.c_str());
        const std::wstring chartsDir = dir + L"\\charts";
        const std::wstring src_json = dir + L"\\星.json";
        xg::file_write_all(src_json,
                           "{\"title\":\"缺目录导入\",\"bpm\":120,\"sheet\":\"1 2 3\"}");
        StudioModel nm;
        nm.set_base_dir(dir);
        check(!xg::file_exists(chartsDir), "nocharts: charts dir absent before import");
        const studio::ImportOutcome rj = nm.import_chart_file(src_json);
        check(rj.ok && rj.json_chart && rj.rel_path == L"charts\\缺目录导入.xbgd",
              "nocharts: json import auto-creates charts and succeeds",
              xg::to_u8(rj.report.head));
        std::string saved;
        check(xg::file_read_all(dir + L"\\" + rj.rel_path, saved) && !saved.empty() &&
                  xg::file_exists(chartsDir),
              "nocharts: charts dir created and xbgd written");
        check(nm.charts().size() == 1 && nm.selected_chart() == 0,
              "nocharts: imported chart added to library");
        const std::wstring src_xbgd = dir + L"\\外部.xbgd";
        xg::file_write_all(src_xbgd,
                           "title: 外部谱\nbpm: 120\nstep: 8\nmode: event\n\n@0 1 200\n");
        const studio::ImportOutcome rx = nm.import_chart_file(src_xbgd);
        check(rx.ok && rx.rel_path == L"charts\\外部.xbgd" &&
                  xg::file_exists(dir + L"\\charts\\外部.xbgd"),
              "nocharts: xbgd import copies into auto-created charts",
              xg::to_u8(rx.report.head));
        _wunlink((chartsDir + L"\\缺目录导入.xbgd").c_str());
        _wunlink((chartsDir + L"\\外部.xbgd").c_str());
        _wunlink(src_json.c_str());
        _wunlink(src_xbgd.c_str());
        _wrmdir(chartsDir.c_str());
        _wrmdir(dir.c_str());
    }

    std::printf("\n[14] R 还原快照：导入谱打开即保存；量化失败不写假快照；步进/写法一并还原\n");
    {
        const std::wstring dir = L".\\test_raw_snapshot_tmp";
        const std::wstring chartsDir = dir + L"\\charts";
        _wmkdir(dir.c_str());
        _wmkdir(chartsDir.c_str());

        // 1) 导入 JSON（带 imported: 头）：打开编辑器即保存导入时快照，先手工编辑再量化仍能还原
        const std::wstring src = dir + L"\\raw.json";
        xg::file_write_all(src, "{\"title\":\"快照\",\"bpm\":120,\"sheet\":\"A S D\"}");
        StudioModel rm;
        rm.set_base_dir(dir);
        const studio::ImportOutcome r = rm.import_chart_file(src);
        check(r.ok, "raw snapshot: import ok", xg::to_u8(r.report.head));
        int idx = -1;
        for (int i = 0; i < (int)rm.charts().size(); ++i)
            if (rm.charts()[i].chart_file == r.rel_path) { idx = i; break; }
        check(idx >= 0 && rm.open_editor(idx), "raw snapshot: open imported chart");
        const auto imported = rm.editor_chart().notes;
        const int imported_step = rm.editor_chart().step;
        const bool imported_event = rm.editor_chart().event_mode;
        check(imported.size() == 3 && imported_step == 8 && imported_event,
              "raw snapshot: imported chart starts at step 8 / event mode");
        // 手工编辑（改按下）+ 量化（会改 step）后，R 应回到导入时状态而不是“首次量化前”
        rm.editor_set_value_ms(0, 1, 100, 20);
        check(rm.editor_chart().notes[0].hold != imported[0].hold, "raw snapshot: manual edit applied");
        check(rm.editor_quantize_ex(16, 100, 20).find(L"量化") != std::wstring::npos,
              "raw snapshot: quantize_ex runs");
        check(rm.editor_chart().step == 16, "raw snapshot: quantize_ex changed step to 16");
        const std::wstring rmsg = rm.editor_restore_raw(20);
        check(rmsg.find(L"还原") != std::wstring::npos, "raw snapshot: restore message", xg::to_u8(rmsg));
        check(rm.editor_chart().notes.size() == imported.size() &&
                  rm.editor_chart().notes[0].hold == imported[0].hold &&
                  rm.editor_chart().notes[1].at == imported[1].at &&
                  rm.editor_chart().step == imported_step &&
                  rm.editor_chart().event_mode == imported_event,
              "raw snapshot: restored to import-time notes + step + event_mode",
              std::to_string(rm.editor_chart().notes[0].hold) + "/" +
                  std::to_string(rm.editor_chart().step));

        // 2) 非导入谱：量化因超差被拒绝时不得写入快照
        const std::string off_grid =
            "title: 远离网格\nbpm: 120\nstep: 8\nlead: 0ms\nmode: event\n\n@130 1 280\n";
        const std::wstring off_rel = L"charts\\远离网格.xbgd";
        xg::file_write_all(dir + L"\\" + off_rel, off_grid);
        StudioModel nm;
        nm.set_base_dir(dir);
        check(nm.add_chart_from_text(off_rel, off_grid) && nm.open_editor(0),
              "raw snapshot: off-grid chart opened");
        const std::wstring qmsg = nm.editor_quantize(20);
        check(qmsg.find(L"离网格太远") != std::wstring::npos, "raw snapshot: off-grid quantize rejected",
              xg::to_u8(qmsg));
        check(nm.editor_restore_raw(20).find(L"没有可还原") != std::wstring::npos,
              "raw snapshot: rejected quantize leaves no snapshot");

        _wunlink((dir + L"\\" + r.rel_path).c_str());
        _wunlink(src.c_str());
        _wunlink((dir + L"\\" + off_rel).c_str());
        _wrmdir(chartsDir.c_str());
        _wrmdir(dir.c_str());
    }


    std::printf("\n[14] 音色（instrument）：编辑 / 撤销 / 保存 / 曲库摘要\n");
    {
        const std::wstring dir = L".\\test_instrument_tmp";
        const std::wstring chartsDir = dir + L"\\charts";
        _wmkdir(dir.c_str());
        _wmkdir(chartsDir.c_str());
        const std::wstring rel = L"charts\\音色测试.xbgd";
        const std::string base =
            "title: 音色测试\nbpm: 120\nstep: 8\nlead: 2000ms\n\n1 2 3 4\n";
        xg::file_write_all(dir + L"\\" + rel, base);
        StudioModel im;
        im.set_base_dir(dir);
        check(im.add_chart_from_text(rel, base), "instrument: load base chart");
        int idx = -1;
        for (int i = 0; i < (int)im.charts().size(); ++i)
            if (im.charts()[i].chart_file == rel) { idx = i; break; }
        check(idx >= 0 && im.open_editor(idx), "instrument: open editor");
        check(im.editor_chart().instrument == xg::Instrument::Recorder,
              "default instrument recorder in editor");
        check(im.charts()[(size_t)idx].instrument.empty(),
              "recorder not annotated in summary");
        const std::wstring msg = im.editor_set_instrument(xg::Instrument::Guitar);
        check(msg.find(L"吉他") != std::wstring::npos &&
                  im.editor_chart().instrument == xg::Instrument::Guitar,
              "switch to guitar in editor", xg::to_u8(msg));
        check(im.editor_dirty(), "instrument change marks dirty");
        check(im.editor_set_instrument(xg::Instrument::Guitar).find(L"没有变化") !=
                  std::wstring::npos,
              "same instrument is a no-op");
        check(im.editor_undo(20).find(L"撤销") != std::wstring::npos &&
                  im.editor_chart().instrument == xg::Instrument::Recorder,
              "instrument change undoable");
        im.editor_redo(20);
        check(im.editor_chart().instrument == xg::Instrument::Guitar, "instrument redo");
        std::wstring smsg, err;
        check(im.editor_save(&smsg, &err), "save guitar chart", xg::to_u8(err));
        std::string saved;
        check(xg::file_read_all(dir + L"\\" + rel, saved) &&
                  saved.find("instrument: guitar") != std::string::npos,
              "saved .xbgd writes instrument: guitar");
        check(im.charts()[(size_t)idx].instrument == L"guitar",
              "summary shows guitar after save");
        StudioModel m2;
        m2.set_base_dir(dir);
        check(m2.add_chart_from_text(rel, saved), "reload guitar chart from disk");
        check(m2.charts().size() == 1 && m2.charts()[0].instrument == L"guitar" &&
                  m2.charts()[0].chart_file == rel,
              "reloaded summary keeps guitar");
        check(m2.open_editor(0) &&
                  m2.editor_chart().instrument == xg::Instrument::Guitar,
              "reloaded chart opens with guitar");
        check(m2.editor_set_instrument(xg::Instrument::Recorder).find(L"竖笛") !=
                  std::wstring::npos,
              "switch back to recorder");
        std::wstring smsg2, err2;
        check(m2.editor_save(&smsg2, &err2), "save recorder chart", xg::to_u8(err2));
        saved.clear();
        check(xg::file_read_all(dir + L"\\" + rel, saved) &&
                  saved.find("instrument:") == std::string::npos,
              "recorder save drops instrument line");
        check(m2.charts()[0].instrument.empty(), "summary clears guitar label");
        // MIDI 导入（source: .mid + midi: 头）摘要带 midi_import 标记，详情卡据此显示「※ mid导入没有有效信息」；
        // JSON 导入（json: 头）不置该标记。
        const std::string midiLike =
            "title: MIDI导入样例\nbpm: 120\nstep: 8\nmode: event\nsource: demo.mid\n"
            "imported: 2026-12-23T19:00\nmidi: tracks1 notes2 bpm120\nquantize: none\n\n"
            "@0 1 200\n";
        const std::wstring midiRel = L"charts\\MIDI导入样例.xbgd";
        xg::file_write_all(dir + L"\\" + midiRel, midiLike);
        check(m2.add_chart_from_text(midiRel, midiLike) &&
                  m2.charts().size() == 2 && m2.charts()[1].midi_import &&
                  !m2.charts()[0].midi_import,
              "midi-imported summary flagged, json/local not");
        const std::string jsonLike =
            "title: JSON导入样例\nbpm: 120\nstep: 8\nmode: event\nsource: demo.json\n"
            "imported: 2026-12-23T19:00\njson: measures1 tokens2 bpm120 notes2\n\n"
            "@0 1 200\n";
        const std::wstring jsonRel = L"charts\\JSON导入样例.xbgd";
        xg::file_write_all(dir + L"\\" + jsonRel, jsonLike);
        check(m2.add_chart_from_text(jsonRel, jsonLike) &&
                  m2.charts().size() == 3 && !m2.charts()[2].midi_import,
              "json-imported summary not flagged as midi");
        _wunlink((dir + L"\\" + midiRel).c_str());
        _wunlink((dir + L"\\" + jsonRel).c_str());
        _wunlink((dir + L"\\" + rel).c_str());
        _wrmdir(chartsDir.c_str());
        _wrmdir(dir.c_str());
    }

    std::printf("\n[15] 难度（difficulty）：编辑 0..5 / 撤销 / 保存 / 旧注释回退\n");
    {
        const std::wstring dir = L".\\test_difficulty_tmp";
        const std::wstring chartsDir = dir + L"\\charts";
        _wmkdir(dir.c_str());
        _wmkdir(chartsDir.c_str());
        const std::wstring rel = L"charts\\难度测试.xbgd";
        const std::string base =
            "title: 难度测试\nbpm: 120\nstep: 8\nlead: 2000ms\n\n1 2 3 4\n";
        xg::file_write_all(dir + L"\\" + rel, base);
        StudioModel dm;
        dm.set_base_dir(dir);
        check(dm.add_chart_from_text(rel, base) && dm.open_editor(0), "difficulty: load & open");
        check(dm.charts()[0].difficulty == 0 && dm.editor_chart().difficulty == -1,
              "difficulty: unset defaults (summary 0, chart -1)");
        check(dm.editor_set_difficulty(6).find(L"0..5") != std::wstring::npos &&
                  dm.editor_set_difficulty(-1).find(L"0..5") != std::wstring::npos,
              "difficulty: out of range 0..5 rejected");
        // 软件输入通路：点难度格首个数字覆盖旧值，Enter 提交
        check(dm.meta_input_begin(3).empty() && dm.meta_edit.buf == L"0", "difficulty: input begins at 0");
        dm.meta_input_char(L'5');
        const std::wstring imsg = dm.meta_input_commit(20);
        check(imsg.find(L"难度已设为 5") != std::wstring::npos &&
                  dm.editor_chart().difficulty == 5 && dm.editor_dirty(),
              "difficulty: meta input sets 5", xg::to_u8(imsg));
        check(dm.editor_set_difficulty(5).find(L"没有变化") != std::wstring::npos,
              "difficulty: same value is a no-op");
        check(dm.editor_undo(20).find(L"撤销") != std::wstring::npos &&
                  dm.editor_chart().difficulty == 0,
              "difficulty: change undoable");
        dm.editor_redo(20);
        check(dm.editor_chart().difficulty == 5, "difficulty: redo restores 5");
        std::wstring smsg, err;
        check(dm.editor_save(&smsg, &err), "difficulty: save", xg::to_u8(err));
        std::string saved;
        check(xg::file_read_all(dir + L"\\" + rel, saved) &&
                  saved.find("difficulty: 5") != std::string::npos,
              "difficulty: saved .xbgd writes difficulty: 5");
        check(dm.charts()[0].difficulty == 5, "difficulty: summary updated to 5");
        StudioModel m2;
        m2.set_base_dir(dir);
        check(m2.add_chart_from_text(rel, saved) && m2.charts()[0].difficulty == 5 &&
                  m2.open_editor(0) && m2.editor_chart().difficulty == 5,
              "difficulty: reload from header");
        // 设为 0 明确写 difficulty: 0，覆盖旧 JSON 注释里的难度，避免重载后复活
        const std::string legacy =
            "# 难度：4\n# 乐器：guitar\ntitle: 旧注释\ndifficulty: 0\nbpm: 120\nstep: 8\n\n1 2\n";
        const std::wstring legacyRel = L"charts\\旧注释.xbgd";
        xg::file_write_all(dir + L"\\" + legacyRel, legacy);
        check(m2.add_chart_from_text(legacyRel, legacy) &&
                  m2.charts()[1].difficulty == 0,
              "difficulty: explicit 0 header overrides legacy # 难度 comment");
        // 只有旧注释时回退取注释难度（0..5）
        const std::string legacyOnly =
            "# 难度：4\ntitle: 旧注释2\nbpm: 120\nstep: 8\n\n1 2\n";
        const std::wstring legacyRel2 = L"charts\\旧注释2.xbgd";
        xg::file_write_all(dir + L"\\" + legacyRel2, legacyOnly);
        check(m2.add_chart_from_text(legacyRel2, legacyOnly) &&
                  m2.charts()[2].difficulty == 4,
              "difficulty: legacy comment fallback 4");
        xg::Chart bad;
        const xg::ParseResult pr = xg::chart_parse("title: x\ndifficulty: 6\n\n1\n", bad);
        check(!pr.ok && pr.msg.find("0..5") != std::string::npos,
              "difficulty: header validation 0..5");
        _wunlink((dir + L"\\" + rel).c_str());
        _wunlink((dir + L"\\" + legacyRel).c_str());
        _wunlink((dir + L"\\" + legacyRel2).c_str());
        _wrmdir(chartsDir.c_str());
        _wrmdir(dir.c_str());
    }

    {
        // 布谷接盘：复制转换、x 自动生成、只改 x（撤销/重做/回写）、曲库筛选
        const std::wstring dir = L".\\test_brick_tmp";
        const std::wstring chartsDir = dir + L"\\charts";
        _wmkdir(dir.c_str());
        _wmkdir(chartsDir.c_str());
        const std::string origText =
            "title: 无轨原谱\nbpm: 120\nstep: 8\nlead: 2000ms\nmode: event\n\n"
            "@0 1 100\n@500 1 100\n@1000 5 400\n";
        const std::wstring origRel = L"charts\\无轨原谱.xbgd";
        const std::wstring origAbs = dir + L"\\" + origRel;
        xg::file_write_all(origAbs, origText);

        StudioModel bm;
        bm.set_base_dir(dir);
        check(bm.add_chart_from_text(origRel, origText) && bm.open_editor(0),
              "brick: original chart opened");
        const std::wstring msg = bm.editor_convert_brick();
        check(bm.editor_is_brick() && bm.editor_chart().play_brick,
              "brick: editor switched to brick copy", std::string(msg.begin(), msg.end()));
        check(bm.editor_chart().notes.size() == 3 &&
                  bm.editor_chart().notes[0].x_head >= 0 &&
                  bm.editor_chart().notes[2].x_head >= 0 &&
                  bm.editor_chart().notes[2].x_tail >= 0,
              "brick: auto layout generated x for all notes");
        const auto& brows = bm.editor_view_rows();
        check(brows.size() == 3 &&
                  brows[0].x_head == bm.editor_chart().notes[0].x_head &&
                  brows[2].x_head == bm.editor_chart().notes[2].x_head &&
                  brows[2].x_tail == bm.editor_chart().notes[2].x_tail,
              "brick: view rows carry x_head/x_tail for table display");
        const std::wstring copyAbs = dir + L"\\charts\\无轨原谱-布谷接盘.xbgd";
        check(bm.editor_path() == copyAbs, "brick: copy path ends with -布谷接盘");
        std::string origAfter, copyText;
        xg::file_read_all(origAbs, origAfter);
        check(origAfter == origText, "brick: original file bytes unchanged");
        check(xg::file_read_all(copyAbs, copyText) &&
                  copyText.find("play: brick") != std::string::npos &&
                  copyText.find("mode: event") != std::string::npos,
              "brick: copy file carries play: brick + event mode");
        const auto& bs = bm.charts().back();
        check(bs.play_brick && bs.title == L"无轨原谱-布谷接盘" &&
                  bs.source.find(L"布谷接盘") != std::wstring::npos,
              "brick: summary carries play_brick flag and label");
        // 已是布谷接盘谱：再次转换被拒绝（不能把布谷接盘谱再套一层副本）
        const std::wstring msg2 = bm.editor_convert_brick();
        check(msg2.find(L"已是布谷接盘谱") != std::wstring::npos,
              "brick: converting a brick chart is rejected", std::string(msg2.begin(), msg2.end()));

        // 曲库筛选：玩法筛选 8 只含布谷接盘；1 键筛选不含布谷接盘；全部不混入
        bm.set_filter(studio::Filter::Folded);
        bm.set_search(L"");
        bm.set_fold_type(8);
        bool has_brick = false, non_brick_in_8 = false;
        for (int idx : bm.visible()) {
            if (bm.charts()[(size_t)idx].play_brick) has_brick = true;
            else non_brick_in_8 = true;
        }
        check(has_brick && !non_brick_in_8, "brick: filter type 8 lists only brick charts");
        bm.set_fold_type(1);
        bool any_brick_in_1 = false;
        for (int idx : bm.visible())
            if (bm.charts()[(size_t)idx].play_brick) any_brick_in_1 = true;
        check(!any_brick_in_1, "brick: 1-key filter excludes brick charts");
        bm.set_fold_type(0);
        bool brick_in_folded = false;
        for (int idx : bm.visible())
            if (bm.charts()[(size_t)idx].play_brick) brick_in_folded = true;
        check(brick_in_folded, "brick: folded library includes brick charts");
        bm.set_filter(studio::Filter::All);
        bool brick_in_all = false;
        for (int idx : bm.visible())
            if (bm.charts()[(size_t)idx].play_brick) brick_in_all = true;
        check(!brick_in_all, "brick: 全部 does not mix brick charts");

        // 编辑页：只允许改 x，节奏 / 音级 / 时值锁定
        check(!bm.editor_cycle_lane(0).empty() &&
                  bm.editor_chart().notes[0].lane == 0,
              "brick: lane edit rejected");
        check(!bm.editor_insert_lane(1, 20).empty() && bm.editor_chart().notes.size() == 3,
              "brick: insert rejected");
        check(bm.editor_input_begin(0, 0, 20).find(L"布谷接盘") != std::wstring::npos,
              "brick: at/hold inline edit rejected");
        const int x0 = bm.editor_chart().notes[0].x_head;
        check(bm.editor_input_begin(0, 3, 20).empty() && bm.editor_edit_active,
              "brick: x头 inline edit begins");
        bm.editor_input_digit(L'4');
        bm.editor_input_digit(L'2');
        const std::wstring setmsg = bm.editor_input_commit(20);
        check(bm.editor_chart().notes[0].x_head == 42 &&
                  bm.editor_chart().notes[0].x_tail == 42 && bm.editor_chart().notes[0].at == 0,
              "brick: short note x_head/x_tail updated, timing untouched");
        check(bm.editor_undo(20).find(L"撤销") != std::wstring::npos &&
                  bm.editor_chart().notes[0].x_head == x0,
              "brick: x edit undoable");
        bm.editor_redo(20);
        check(bm.editor_chart().notes[0].x_head == 42, "brick: x edit redo");
        // 长条可单独改 x尾；短音拒绝改 x尾
        const int tail_before = bm.editor_chart().notes[2].x_tail;
        check(bm.editor_input_begin_x(2, 1, 20).empty(), "brick: long x尾 edit begins");
        bm.editor_input_digit(L'9');
        bm.editor_input_digit(L'9');
        bm.editor_input_digit(L'9');
        bm.editor_input_commit(20);
        check(bm.editor_chart().notes[2].x_tail == 999 && tail_before != 999,
              "brick: long x_tail updated independently");
        // x尾合法设为 0 不应误报「已到边界」；仅输入被夹紧到 0..1000 时才追加提示
        check(bm.editor_input_begin_x(2, 1, 20).empty(), "brick: x尾 edit begins for zero");
        bm.editor_input_digit(L'0');
        const std::wstring zeroMsg = bm.editor_input_commit(20);
        check(bm.editor_chart().notes[2].x_tail == 0 &&
                  zeroMsg.find(L"x尾") != std::wstring::npos &&
                  zeroMsg.find(L"已到边界") == std::wstring::npos,
              "brick: legal x_tail=0 not reported as boundary", xg::to_u8(zeroMsg));
        const std::wstring clampMsg = bm.editor_set_x_value(2, 1, 1200, 20);
        check(bm.editor_chart().notes[2].x_tail == 1000 &&
                  clampMsg.find(L"已到边界") != std::wstring::npos,
              "brick: out-of-range x_tail clamped with boundary hint", xg::to_u8(clampMsg));
        bm.editor_set_x_value(2, 1, 999, 20);   // 恢复后文断言使用的值
        check(bm.editor_input_begin_x(0, 1, 20).find(L"短音") != std::wstring::npos,
              "brick: short note has no x尾 field");

        // 轨道预览横向拖动：拖动中不改左侧数值，松手提交并显示新值，可撤销
        bm.editor_select_row(0);
        check(bm.preview_x_drag_begin(0), "drag: selected short note begins");
        bm.preview_x_drag_set(100.0);
        check(bm.preview_x_drag && bm.preview_x_drag_head > 141.9 &&
                  bm.preview_x_drag_head < 142.1 &&
                  bm.editor_chart().notes[0].x_head == 42,
              "drag: preview moves while chart value stays");
        const std::wstring dmsg = bm.preview_x_drag_commit(20);
        check(!bm.preview_x_drag && bm.editor_chart().notes[0].x_head == 142 &&
                  bm.editor_chart().notes[0].x_tail == 142 &&
                  dmsg.find(L"42 → 142") != std::wstring::npos,
              "drag: commit writes new x on release");
        check(bm.editor_undo(20).find(L"撤销") != std::wstring::npos &&
                  bm.editor_chart().notes[0].x_head == 42,
              "drag: drag edit undoable");
        check(bm.preview_x_drag_begin(0), "drag: begin again");
        bm.preview_x_drag_set(-9999.0);
        check(bm.preview_x_drag_head == 0.0 && bm.preview_x_drag_tail == 0.0,
              "drag: clamps at left edge");
        bm.preview_x_drag_cancel();
        check(!bm.preview_x_drag && bm.editor_chart().notes[0].x_head == 42,
              "drag: cancel leaves chart untouched");
        bm.editor_select_row(2);
        check(!bm.preview_x_drag_begin(0), "drag: unselected note rejected");
        check(bm.preview_x_drag_begin(2), "drag: selected long note begins");
        const int lh = bm.editor_chart().notes[2].x_head;
        bm.preview_x_drag_set(10.0);
        check(bm.preview_x_drag_head > lh + 0.9 && bm.preview_x_drag_tail == 1000.0,
              "drag: long note shifts both ends, clamps tail at 1000");
        bm.preview_x_drag_set(-30.0);
        check(bm.preview_x_drag_head > lh - 30.01 && bm.preview_x_drag_head < lh - 29.99,
              "drag: long note moves both ends together");
        const std::wstring lmsg = bm.preview_x_drag_commit(20);
        check(bm.editor_chart().notes[2].x_head == lh - 30 &&
                  bm.editor_chart().notes[2].x_tail == 969 &&
                  lmsg.find(L"x尾") != std::wstring::npos,
              "drag: long note commit applies both ends");

        // 布谷接盘：输入框打开时 +/− 也可调整 x（以框内已输入值为基准，步进 10）
        check(bm.editor_input_begin_x(2, 1, 20).empty() && bm.editor_edit_active,
              "brick: x尾 input opened for +/-");
        bm.editor_input_digit(L'1');
        bm.editor_input_digit(L'2');
        bm.editor_input_digit(L'3');
        const std::wstring adj1 = bm.editor_adjust(1, 20);
        check(bm.editor_chart().notes[2].x_tail == 133 && bm.editor_edit_active &&
                  bm.editor_edit_buf == L"133" && adj1.find(L"x尾") != std::wstring::npos,
              "brick: + adjusts typed x value by 10", std::string(adj1.begin(), adj1.end()));
        const std::wstring adj2 = bm.editor_adjust(-1, 20);
        check(bm.editor_chart().notes[2].x_tail == 123 && bm.editor_edit_active &&
                  bm.editor_edit_buf == L"123" && adj2.find(L"x尾") != std::wstring::npos,
              "brick: - adjusts x value by -10");
        bm.editor_input_cancel();
        check(!bm.editor_edit_active && bm.editor_chart().notes[2].x_tail == 123,
              "brick: +/- edits stay committed after cancel");

        // 保存：写回 play: brick 与 x，以及更新摘要
        std::wstring smsg, serr;
        check(bm.editor_save(&smsg, &serr), "brick: save succeeds", xg::to_u8(serr));
        std::string saved;
        check(xg::file_read_all(copyAbs, saved) &&
                  saved.find("play: brick") != std::string::npos &&
                  saved.find("@0 1 100 42") != std::string::npos &&
                  saved.find("@1000 5 400 ") != std::string::npos,
              "brick: save writes x changes with play header");

        // 键位：布谷接盘三键（左/右/加速）校验
        std::wstring kerr;
        check(bm.keys.brick_get(0) == studio::keys::kLeft &&
                  bm.keys.brick_get(1) == studio::keys::kRight &&
                  bm.keys.brick_get(2) == studio::keys::kShift,
              "brick: default keys ← → Shift");
        check(bm.brick_bind_key(0, 'Q', &kerr) && bm.keys.brick_get(0) == 'Q',
              "brick: left key rebind");
        check(!bm.brick_bind_key(1, 'Q', &kerr) && kerr.find(L"左移") != std::wstring::npos,
              "brick: duplicate brick key rejected");
        check(!bm.brick_bind_key(1, studio::keys::kEsc, &kerr),
              "brick: unsupported key rejected");
        check(bm.brick_bind_key(1, 'U', &kerr),
              "brick: brick key may use a free letter key");
        check(bm.brick_bind_key(1, studio::keys::kRight, &kerr),
              "brick: restore right arrow");
        check(!bm.brick_bind_key(1, 'A', &kerr),
              "brick: brick key cannot reuse a lane key");
        check(!bm.bind_key(0, studio::keys::kRight, &kerr),
              "brick: lane key cannot reuse a brick key");
        {
            studio::KeyBindings clash = bm.keys;
            clash.brick_set(0, 'A');
            check(!studio::key_bindings_valid(clash),
                  "brick: key_bindings_valid rejects brick/lane overlap");
        }

        _wunlink(origAbs.c_str());
        _wunlink(copyAbs.c_str());
        _wrmdir(chartsDir.c_str());
        _wrmdir(dir.c_str());
    }

    {
        // 布谷传说：复制转换、来向自动生成、筛选、编辑限制、保存、键组校验
        const std::wstring dir = L".\\test_stage_tmp";
        const std::wstring chartsDir = dir + L"\\charts";
        _wmkdir(dir.c_str());
        _wmkdir(chartsDir.c_str());
        const std::string origText =
            "title: 舞台原谱\nbpm: 120\nstep: 8\nlead: 2000ms\nmode: event\n\n"
            "@0 1 200\n@500 3 200\n@1000 6 500\n";
        const std::wstring origRel = L"charts\\舞台原谱.xbgd";
        const std::wstring origAbs = dir + L"\\" + origRel;
        xg::file_write_all(origAbs, origText);
        const std::string plain3Text =
            "title: 三键普通\nbpm: 120\nstep: 8\nlead: 2000ms\nmode: event\nfold: 3\n\n"
            "@0 1 200 1 -1\n@400 2 200 1 -1\n@800 3 200 2 -1\n";
        const std::wstring plain3Rel = L"charts\\三键普通.xbgd";
        xg::file_write_all(dir + L"\\" + plain3Rel, plain3Text);

        StudioModel sm;
        sm.set_base_dir(dir);
        check(sm.add_chart_from_text(origRel, origText) &&
                  sm.add_chart_from_text(plain3Rel, plain3Text) && sm.open_editor(0),
              "stage: original chart opened");
        const std::wstring msg = sm.editor_convert_stage();
        check(sm.editor_is_stage() && sm.editor_chart().fold_stage &&
                  sm.editor_chart().fold_keys == 3 && sm.editor_chart().event_mode,
              "stage: editor switched to stage copy", xg::to_u8(msg));
        check(sm.editor_chart().notes.size() == 3 &&
                  sm.editor_chart().notes[0].view == 0 &&
                  sm.editor_chart().notes[1].view == 1 &&
                  sm.editor_chart().notes[2].view == 2,
              "stage: auto layout generated left/up/right views");
        check(sm.editor_chart().notes[0].lane == 0 && sm.editor_chart().notes[1].lane == 2 &&
                  sm.editor_chart().notes[2].lane == 5,
              "stage: original lanes unchanged");
        const std::wstring copyAbs = dir + L"\\charts\\舞台原谱-布谷传说.xbgd";
        check(sm.editor_path() == copyAbs, "stage: copy path ends with -布谷传说");
        std::string origAfter, copyText;
        xg::file_read_all(origAbs, origAfter);
        check(origAfter == origText, "stage: original file bytes unchanged");
        check(xg::file_read_all(copyAbs, copyText) &&
                  copyText.find("fold: 3") != std::string::npos &&
                  copyText.find("fold_style: stage") != std::string::npos &&
                  copyText.find("mode: event") != std::string::npos &&
                  copyText.find("@0 1 200 1 -1") != std::string::npos &&
                  copyText.find("@1000 6 500 3 -1") != std::string::npos,
              "stage: copy file carries fold + stage headers and view columns");
        const auto& ss = sm.charts().back();
        check(ss.fold_stage && ss.fold_keys == 3 && !ss.fold_horizontal && !ss.play_brick &&
                  ss.title == L"舞台原谱-布谷传说" &&
                  ss.source.find(L"布谷传说") != std::wstring::npos,
              "stage: summary carries fold_stage and label");
        // 已是舞台谱：再次转换被拒绝
        const std::wstring again = sm.editor_convert_stage();
        check(again.find(L"已是布谷传说谱") != std::wstring::npos,
              "stage: converting a stage chart is rejected", xg::to_u8(again));

        // 曲库筛选：fold_type 9 只含舞台谱；3 键筛选不含舞台谱；玩法 3 按钮对应 9
        sm.set_filter(studio::Filter::Folded);
        sm.set_search(L"");
        sm.set_fold_type(9);
        bool has_stage = false, non_stage_in_9 = false;
        for (int idx : sm.visible()) {
            if (sm.charts()[(size_t)idx].fold_stage) has_stage = true;
            else non_stage_in_9 = true;
        }
        check(has_stage && !non_stage_in_9, "stage: filter type 9 lists only stage charts");
        sm.set_fold_type(3);
        bool any_stage_in_3 = false, any_plain3 = false;
        for (int idx : sm.visible()) {
            if (sm.charts()[(size_t)idx].fold_stage) any_stage_in_3 = true;
            if (!sm.charts()[(size_t)idx].fold_stage && sm.charts()[(size_t)idx].fold_keys == 3)
                any_plain3 = true;
        }
        check(!any_stage_in_3 && any_plain3, "stage: 3-key filter excludes stage charts");
        sm.set_fold_type(9);
        check(sm.visible().size() == 1, "stage: 9 filter shows exactly the stage copy");
        sm.set_fold_type(0);

        // 编辑限制：只能改来向（0..2），节奏 / 音级锁定，禁止插入 / 合并
        check(!sm.editor_cycle_lane(0).empty() && sm.editor_chart().notes[0].lane == 0,
              "stage: lane edit rejected");
        check(!sm.editor_insert_lane(1, 20).empty() && sm.editor_chart().notes.size() == 3,
              "stage: insert rejected");
        check(sm.editor_merge_selected(20).find(L"不支持合并长按") != std::wstring::npos,
              "stage: merge rejected");
        check(!sm.editor_fold_op_state().usable, "stage: fold op button unusable");
        check(sm.editor_set_view(1, 3).find(L"超出范围") != std::wstring::npos &&
                  sm.editor_chart().notes[1].view == 1,
              "stage: view >= 3 rejected");
        const std::wstring vmsg = sm.editor_set_view(1, 2);
        check(sm.editor_chart().notes[1].view == 2 &&
                  sm.editor_chart().notes[1].lane == 2 &&
                  vmsg.find(L"来向已改为「右」") != std::wstring::npos,
              "stage: view edit updates direction only", xg::to_u8(vmsg));
        const std::wstring cmsg = sm.editor_cycle_view(1);
        check(sm.editor_chart().notes[1].view == 0 &&
                  cmsg.find(L"来向已改为「左」") != std::wstring::npos,
              "stage: cycle view wraps 0..2", xg::to_u8(cmsg));
        check(sm.editor_set_view(1, 2).find(L"右") != std::wstring::npos,
              "stage: restore direction for save");
        check(sm.editor_undo(20).find(L"撤销") != std::wstring::npos &&
                  sm.editor_chart().notes[1].view == 0,
              "stage: view edit undoable");
        sm.editor_redo(20);
        check(sm.editor_chart().notes[1].view == 2, "stage: view edit redo");

        // 保存：写回 fold_style: stage 与来向，摘要同步
        std::wstring smsg, serr;
        check(sm.editor_save(&smsg, &serr), "stage: save succeeds", xg::to_u8(serr));
        std::string saved;
        check(xg::file_read_all(copyAbs, saved) &&
                  saved.find("fold_style: stage") != std::string::npos &&
                  saved.find("@500 3 200 3 -1") != std::string::npos,
              "stage: save writes updated direction");
        check(sm.charts().back().fold_stage, "stage: save keeps summary fold_stage");

        // 折叠面板切换标记
        sm.fold_panel_brick = false;
        sm.fold_panel_stage = true;
        check(sm.editor_is_stage(), "stage: editor_is_stage detects stage copy");

        // 重叠原谱：拒绝转换为舞台谱
        const std::string overlapText =
            "title: 重叠原谱\nbpm: 120\nstep: 8\nlead: 2000ms\nmode: event\n\n"
            "@0 1 500\n@300 2 300\n";
        const std::wstring overlapRel = L"charts\\重叠原谱.xbgd";
        xg::file_write_all(dir + L"\\" + overlapRel, overlapText);
        StudioModel om;
        om.set_base_dir(dir);
        check(om.add_chart_from_text(overlapRel, overlapText) && om.open_editor(0),
              "stage: overlap chart opened");
        const std::wstring omsg = om.editor_convert_stage();
        check(!om.editor_is_stage() && omsg.find(L"不重叠") != std::wstring::npos,
              "stage: overlapping chart rejected", xg::to_u8(omsg));

        // 玩法互转：布谷接盘谱 → 布谷传说（以 7 键原始数据重新生成，不再拦截）
        StudioModel bm2;
        bm2.set_base_dir(dir);
        check(bm2.add_chart_from_text(origRel, origText) && bm2.open_editor(0) &&
                  bm2.editor_convert_brick().find(L"已复制") != std::wstring::npos,
              "stage: brick copy prepared");
        const std::wstring bmsg = bm2.editor_convert_stage();
        check(bmsg.find(L"已复制") != std::wstring::npos &&
                  bmsg.find(L"7 键原始数据") != std::wstring::npos &&
                  bm2.editor_is_stage() && !bm2.editor_chart().play_brick &&
                  bm2.editor_chart().fold_keys == 3 && !bm2.editor_chart().fold_defense &&
                  bm2.editor_chart().notes.size() == 3 &&
                  bm2.editor_chart().notes[0].lane == 0 && bm2.editor_chart().notes[1].lane == 2 &&
                  bm2.editor_chart().notes[2].lane == 5 &&
                  bm2.editor_chart().notes[0].at == 0 && bm2.editor_chart().notes[2].hold == 500000 &&
                  bm2.editor_chart().notes[0].view >= 0 && bm2.editor_chart().notes[0].view < 3 &&
                  bm2.editor_chart().notes[0].x_head == -1,
              "stage: brick chart converts to stage via plain base", xg::to_u8(bmsg));
        check(bm2.editor_path() == dir + L"\\charts\\舞台原谱-布谷传说-2.xbgd" &&
                  xg::from_u8(bm2.editor_chart().title) == L"舞台原谱-布谷传说-2",
              "stage: converted copy gets -2 serial in file and title without stacking suffix");

        // 还原普通谱：清掉 fold_stage
        check(sm.editor_unfold().find(L"还原") != std::wstring::npos &&
                  !sm.editor_chart().fold_stage && !sm.editor_is_stage(),
              "stage: unfold clears fold_stage");

        // 键位：默认 A/W/D；改绑校验（同组重复 / 动作键 / 不支持）；可与 7 轨键重叠
        StudioModel km;
        std::wstring kerr;
        check(km.keys.stage_get(0) == 'A' && km.keys.stage_get(1) == 'W' &&
                  km.keys.stage_get(2) == 'D',
              "stage: default keys A / W / D");
        check(studio::key_bindings_valid(km.keys), "stage: default bindings valid");
        check(km.stage_bind_key(1, 'I', &kerr) && km.keys.stage_get(1) == 'I',
              "stage: up key rebind");
        check(!km.stage_bind_key(0, 'I', &kerr) && kerr.find(L"布谷传说 · 上") != std::wstring::npos,
              "stage: duplicate stage key rejected");
        check(!km.stage_bind_key(0, studio::keys::kSpace, &kerr) &&
                  kerr.find(L"播放") != std::wstring::npos,
              "stage: action key rejected");
        check(!km.stage_bind_key(0, studio::keys::kEsc, &kerr),
              "stage: unsupported key rejected");
        check(km.stage_bind_key(0, 'A', &kerr) && km.keys.stage_get(0) == 'A',
              "stage: stage key may reuse a 7-lane key");
        check(km.bind_key(studio::keys::PlayPause, 'I', &kerr) == false &&
                  kerr.find(L"布谷传说") != std::wstring::npos,
              "stage: action key cannot reuse a stage key", xg::to_u8(kerr));
        check(km.bind_key(studio::keys::PlayPause, studio::keys::kSpace, &kerr),
              "stage: action key keep space");
        {
            studio::KeyBindings clash = km.keys;
            clash.stage_set(2, 'I');
            check(!studio::key_bindings_valid(clash),
                  "stage: key_bindings_valid rejects duplicate stage keys");
        }
        {
            studio::KeyBindings clash = km.keys;
            clash.stage_set(2, studio::keys::kSpace);
            check(!studio::key_bindings_valid(clash),
                  "stage: key_bindings_valid rejects stage/action overlap");
        }
        {
            studio::KeyBindings ok = km.keys;
            ok.stage_set(0, 'A');   // 与 7 轨 A 重叠合法
            ok.stage_set(1, 'Z');
            ok.stage_set(2, 'C');
            check(studio::key_bindings_valid(ok),
                  "stage: stage/lane overlap is valid");
        }

        _wunlink(origAbs.c_str());
        _wunlink(copyAbs.c_str());
        _wunlink((dir + L"\\charts\\舞台原谱-布谷传说-2.xbgd").c_str());
        _wunlink((dir + L"\\" + plain3Rel).c_str());
        _wunlink((dir + L"\\charts\\舞台原谱-布谷接盘.xbgd").c_str());
        _wunlink((dir + L"\\" + overlapRel).c_str());
        _wrmdir(chartsDir.c_str());
        _wrmdir(dir.c_str());
    }

    // 布谷御环方向键：默认 W / S / A / D；改绑校验（同组重复 / 动作键 / 不支持）；
    // 可与 7 轨键 / 布谷传说键重叠（不同玩法各自生效）
    {
        StudioModel km;
        std::wstring kerr;
        check(km.keys.defense_get(studio::keys::DefenseUp) == 'W' &&
                  km.keys.defense_get(studio::keys::DefenseDown) == 'S' &&
                  km.keys.defense_get(studio::keys::DefenseLeft) == 'A' &&
                  km.keys.defense_get(studio::keys::DefenseRight) == 'D',
              "defense: default keys W / S / A / D");
        check(studio::key_bindings_valid(km.keys), "defense: default bindings valid");
        check(km.defense_bind_key(studio::keys::DefenseDown, 'I', &kerr) &&
                  km.keys.defense_get(studio::keys::DefenseDown) == 'I',
              "defense: down key rebind");
        check(!km.defense_bind_key(studio::keys::DefenseUp, 'I', &kerr) &&
                  kerr.find(L"布谷御环 · 下") != std::wstring::npos,
              "defense: duplicate defense key rejected", xg::to_u8(kerr));
        kerr.clear();
        check(!km.defense_bind_key(studio::keys::DefenseUp, studio::keys::kSpace, &kerr) &&
                  kerr.find(L"播放") != std::wstring::npos,
              "defense: action key rejected");
        check(!km.defense_bind_key(studio::keys::DefenseUp, studio::keys::kEsc, &kerr),
              "defense: unsupported key rejected");
        check(km.defense_bind_key(studio::keys::DefenseUp, 'F', &kerr) &&
                  km.keys.defense_get(studio::keys::DefenseUp) == 'F',
              "defense: defense key may reuse a 7-lane key");
        {
            StudioModel dm;
            kerr.clear();
            check(dm.defense_bind_key(studio::keys::DefenseUp, 'U', &kerr) &&
                      dm.keys.defense_get(studio::keys::DefenseUp) == 'U',
                  "defense: bind unused key U for action-conflict check");
            kerr.clear();
            check(!dm.bind_key(studio::keys::PlayPause, 'U', &kerr) &&
                      kerr.find(L"布谷御环") != std::wstring::npos,
                  "defense: action key cannot reuse a defense key", xg::to_u8(kerr));
        }
        {
            studio::KeyBindings clash = km.keys;
            clash.defense_set(studio::keys::DefenseRight, 'I');
            check(!studio::key_bindings_valid(clash),
                  "defense: key_bindings_valid rejects duplicate defense keys");
        }
        {
            studio::KeyBindings clash = km.keys;
            clash.defense_set(studio::keys::DefenseRight, studio::keys::kSpace);
            check(!studio::key_bindings_valid(clash),
                  "defense: key_bindings_valid rejects defense/action overlap");
        }
        {
            studio::KeyBindings ok = km.keys;
            ok.defense_set(studio::keys::DefenseUp, 'W');
            ok.defense_set(studio::keys::DefenseDown, 'S');
            ok.defense_set(studio::keys::DefenseLeft, 'A');
            ok.defense_set(studio::keys::DefenseRight, 'D');
            // 默认 WASD 与 7 轨 A/S/D、布谷传说 A/W/D 重叠合法
            check(studio::key_bindings_valid(ok),
                  "defense: defense/lane/stage overlap is valid");
        }
    }

    {
        // 布谷御环：复制转换、圆周角度 x 自动生成、只改 x（输入 / 编辑 / 回写）、曲库筛选 type 10
        const std::wstring dir = L".\\test_defense_tmp";
        const std::wstring chartsDir = dir + L"\\charts";
        _wmkdir(dir.c_str());
        _wmkdir(chartsDir.c_str());
        const std::string origText =
            "title: 防御原谱\nbpm: 120\nstep: 8\nlead: 2000ms\nmode: event\n\n"
            "@0 1 200\n@500 3 200\n@1000 6 500\n";
        const std::wstring origRel = L"charts\\防御原谱.xbgd";
        const std::wstring origAbs = dir + L"\\" + origRel;
        xg::file_write_all(origAbs, origText);
        const std::string plain4Text =
            "title: 四键普通\nbpm: 120\nstep: 8\nlead: 2000ms\nmode: event\nfold: 4\n\n"
            "@0 1 200 1 -1\n@400 2 200 2 -1\n";
        const std::wstring plain4Rel = L"charts\\四键普通.xbgd";
        xg::file_write_all(dir + L"\\" + plain4Rel, plain4Text);

        StudioModel dm;
        dm.set_base_dir(dir);
        check(dm.add_chart_from_text(origRel, origText) &&
                  dm.add_chart_from_text(plain4Rel, plain4Text) && dm.open_editor(0),
              "defense: original chart opened");
        const std::wstring msg = dm.editor_convert_defense();
        check(dm.editor_is_defense() && dm.editor_chart().fold_defense &&
                  dm.editor_chart().fold_keys == 4 && !dm.editor_chart().play_brick &&
                  !dm.editor_chart().fold_stage && dm.editor_chart().event_mode,
              "defense: editor switched to defense copy", xg::to_u8(msg));
        check(dm.editor_chart().notes.size() == 3 &&
                  dm.editor_chart().notes[0].x_head >= 0 &&
                  dm.editor_chart().notes[0].x_head <= 1000 &&
                  dm.editor_chart().notes[2].x_head >= 0 &&
                  dm.editor_chart().notes[2].x_tail >= 0,
              "defense: auto layout generated circular x for all notes");
        check(dm.editor_chart().notes[0].lane == 0 && dm.editor_chart().notes[1].lane == 2 &&
                  dm.editor_chart().notes[2].lane == 5 && dm.editor_chart().notes[0].hold == 200000,
              "defense: original lanes and timing unchanged");
        const auto& drows = dm.editor_view_rows();
        check(drows.size() == 3 && drows[0].x_head == dm.editor_chart().notes[0].x_head &&
                  drows[2].x_tail == dm.editor_chart().notes[2].x_tail,
              "defense: view rows carry x_head/x_tail");
        const std::wstring copyAbs = dir + L"\\charts\\防御原谱-布谷御环.xbgd";
        check(dm.editor_path() == copyAbs, "defense: copy path ends with -布谷御环");
        std::string origAfter, copyText;
        xg::file_read_all(origAbs, origAfter);
        check(origAfter == origText, "defense: original file bytes unchanged");
        check(xg::file_read_all(copyAbs, copyText) &&
                  copyText.find("fold: 4") != std::string::npos &&
                  copyText.find("fold_style: defense") != std::string::npos &&
                  copyText.find("mode: event") != std::string::npos &&
                  copyText.find("@0 1 200 ") != std::string::npos,
              "defense: copy file carries fold/fold_style headers and x columns");
        const auto& ds = dm.charts().back();
        check(ds.fold_defense && ds.fold_keys == 4 && !ds.play_brick && !ds.fold_stage &&
                  ds.title == L"防御原谱-布谷御环" &&
                  ds.source.find(L"布谷御环") != std::wstring::npos,
              "defense: summary carries fold_defense flag and label");
        const std::wstring again = dm.editor_convert_defense();
        check(again.find(L"当前已是布谷御环谱") != std::wstring::npos,
              "defense: converting a defense chart is rejected", xg::to_u8(again));

        // 曲库筛选：type 10 只含布谷御环；4 键筛选不含布谷御环；折叠库包含布谷御环；全部不混入
        dm.set_filter(studio::Filter::Folded);
        dm.set_search(L"");
        dm.set_fold_type(10);
        bool has_defense = false, non_defense_in_10 = false;
        for (int idx : dm.visible()) {
            if (dm.charts()[(size_t)idx].fold_defense) has_defense = true;
            else non_defense_in_10 = true;
        }
        check(has_defense && !non_defense_in_10, "defense: filter type 10 lists only defense charts");
        dm.set_fold_type(4);
        bool any_defense_in_4 = false, any_plain4 = false;
        for (int idx : dm.visible()) {
            if (dm.charts()[(size_t)idx].fold_defense) any_defense_in_4 = true;
            else if (dm.charts()[(size_t)idx].fold_keys == 4) any_plain4 = true;
        }
        check(!any_defense_in_4 && any_plain4, "defense: 4-key filter excludes defense charts");
        dm.set_fold_type(0);
        bool defense_in_folded = false;
        for (int idx : dm.visible())
            if (dm.charts()[(size_t)idx].fold_defense) defense_in_folded = true;
        check(defense_in_folded, "defense: folded library includes defense charts");
        dm.set_filter(studio::Filter::All);
        bool defense_in_all = false;
        for (int idx : dm.visible())
            if (dm.charts()[(size_t)idx].fold_defense) defense_in_all = true;
        check(!defense_in_all, "defense: 全部 does not mix defense charts");
        dm.set_filter(studio::Filter::Folded);
        dm.set_search(L"");

        // 编辑页：只能改 x，节奏 / 音级 / 时值 / 插入 / 合并全部拒绝（还原普通谱见下方）
        check(dm.editor_cycle_lane(0).find(L"布谷御环") != std::wstring::npos &&
                  dm.editor_chart().notes[0].lane == 0,
              "defense: lane edit rejected");
        check(dm.editor_insert_lane(1, 20).find(L"布谷御环") != std::wstring::npos &&
                  dm.editor_chart().notes.size() == 3,
              "defense: insert rejected");
        check(dm.editor_input_begin(0, 0, 20).find(L"布谷御环") != std::wstring::npos,
              "defense: at/hold inline edit rejected");
        check(dm.editor_merge_selected(20).find(L"布谷御环") != std::wstring::npos,
              "defense: merge rejected");
        check(!dm.editor_fold_op_state().usable, "defense: fold op button unusable");
        const int at0_before = (int)dm.editor_chart().notes[0].at;
        check(dm.editor_input_begin(0, 3, 20).empty() && dm.editor_edit_active,
              "defense: x头 inline edit begins");
        dm.editor_input_digit(L'3');
        dm.editor_input_digit(L'0');
        dm.editor_input_commit(20);
        check(dm.editor_chart().notes[0].x_head == 30 &&
                  dm.editor_chart().notes[0].x_tail == 30 &&
                  dm.editor_chart().notes[0].at == at0_before,
              "defense: short note x_head/x_tail updated, timing untouched");
        const std::wstring tailMsg = dm.editor_set_x_value(2, 1, 120, 20);
        check(dm.editor_chart().notes[2].x_tail == 120 &&
                  dm.editor_chart().notes[2].x_head != 120,
              "defense: long note x_tail set independently", xg::to_u8(tailMsg));
        check(dm.editor_input_begin_x(0, 1, 20).find(L"短音") != std::wstring::npos,
              "defense: short note has no x尾 field");

        // 轨道预览横向拖动（沿用布谷接盘同一套 x 拖动）：选中后拖动提交，可撤销
        dm.editor_select_row(0);
        check(dm.preview_x_drag_begin(0), "defense: x drag begins on selected note");
        dm.preview_x_drag_set(100.0);
        const std::wstring dmsg = dm.preview_x_drag_commit(20);
        check(dm.editor_chart().notes[0].x_head == 130 && dm.editor_chart().notes[0].x_tail == 130,
              "defense: x drag commits new circular angle", xg::to_u8(dmsg));
        check(dm.editor_undo(20).find(L"撤销") != std::wstring::npos &&
                  dm.editor_chart().notes[0].x_head == 30,
              "defense: x drag undoable");

        // 保存：写回 fold_style: defense 与 x，摘要保留 fold_defense
        std::wstring smsg, serr;
        check(dm.editor_save(&smsg, &serr), "defense: save succeeds", xg::to_u8(serr));
        std::string saved;
        check(xg::file_read_all(copyAbs, saved) &&
                  saved.find("fold_style: defense") != std::string::npos &&
                  saved.find("@0 1 200 30\n") != std::string::npos,
              "defense: save writes x changes with defense header");
        check(saved.find("@1000 6 500 ") != std::string::npos &&
                  saved.find(" 120\n") != std::string::npos,
              "defense: save writes long note x_tail", saved);
        check(dm.charts().back().fold_defense && dm.charts().back().fold_keys == 4,
              "defense: save keeps summary fold_defense");

        // 布谷御环谱可直接还原为普通 7 键谱：清除 fold / x，保留原始音级与节奏；可撤销 / 重做
        const std::wstring unMsg = dm.editor_unfold();
        check(unMsg.find(L"还原为普通") != std::wstring::npos &&
                  !dm.editor_is_defense() && !dm.editor_chart().fold_defense &&
                  dm.editor_chart().fold_keys == 7 && !dm.editor_chart().event_mode &&
                  dm.editor_chart().notes.size() == 3 &&
                  dm.editor_chart().notes[0].lane == 0 && dm.editor_chart().notes[1].lane == 2 &&
                  dm.editor_chart().notes[2].lane == 5 &&
                  dm.editor_chart().notes[2].x_head == -1 && dm.editor_chart().notes[2].x_tail == -1,
              "defense: unfold restores plain 7-key chart", xg::to_u8(unMsg));
        check(dm.filter() == studio::Filter::All && dm.fold_type() == 0,
              "defense: unfold returns library filter to All");
        check(dm.editor_undo(20).find(L"撤销") != std::wstring::npos && dm.editor_is_defense() &&
                  dm.filter() == studio::Filter::Folded,
              "defense: unfold undo restores defense state and filter");
        dm.editor_redo(20);
        check(dm.filter() == studio::Filter::All && !dm.editor_is_defense(),
              "defense: unfold redo returns to plain and All filter");

        // 非单声部不重叠谱面：拒绝转换
        const std::string overlapText =
            "title: 防御重叠\nbpm: 120\nstep: 8\nlead: 2000ms\nmode: event\n\n"
            "@0 1 500\n@300 2 300\n";
        const std::wstring overlapRel = L"charts\\防御重叠.xbgd";
        xg::file_write_all(dir + L"\\" + overlapRel, overlapText);
        StudioModel om;
        om.set_base_dir(dir);
        check(om.add_chart_from_text(overlapRel, overlapText) && om.open_editor(0),
              "defense: overlap chart opened");
        const std::wstring omsg = om.editor_convert_defense();
        check(!om.editor_is_defense() && omsg.find(L"不重叠") != std::wstring::npos,
              "defense: overlapping chart rejected", xg::to_u8(omsg));

        // 玩法互转：布谷接盘谱 → 布谷御环（以 7 键原始数据重新生成，不再拦截）
        StudioModel bm3;
        bm3.set_base_dir(dir);
        check(bm3.add_chart_from_text(origRel, origText) && bm3.open_editor(0) &&
                  bm3.editor_convert_brick().find(L"已复制") != std::wstring::npos,
              "defense: brick copy prepared");
        const std::wstring bmsg = bm3.editor_convert_defense();
        check(bmsg.find(L"已复制") != std::wstring::npos && bm3.editor_is_defense() &&
                  !bm3.editor_chart().play_brick && !bm3.editor_chart().fold_stage &&
                  bm3.editor_chart().fold_keys == 4 &&
                  bm3.editor_chart().notes.size() == 3 &&
                  bm3.editor_chart().notes[0].lane == 0 && bm3.editor_chart().notes[1].lane == 2 &&
                  bm3.editor_chart().notes[2].lane == 5 &&
                  bm3.editor_chart().notes[2].hold == 500000 &&
                  bm3.editor_chart().notes[0].x_head >= 0 &&
                  bm3.editor_chart().notes[0].x_head <= 1000 &&
                  bm3.editor_chart().notes[2].x_tail >= 0 &&
                  bm3.editor_chart().notes[0].view == -1 &&
                  bm3.editor_chart().notes[0].merge_group == -1,
              "defense: brick chart converts to defense via plain base", xg::to_u8(bmsg));
        check(bm3.editor_path() == dir + L"\\charts\\防御原谱-布谷御环-2.xbgd" &&
                  xg::from_u8(bm3.editor_chart().title) == L"防御原谱-布谷御环-2",
              "defense: converted copy gets -2 serial in file and title");

        _wunlink(origAbs.c_str());
        _wunlink(copyAbs.c_str());
        _wunlink((dir + L"\\" + plain4Rel).c_str());
        _wunlink((dir + L"\\charts\\防御原谱-布谷接盘.xbgd").c_str());
        _wunlink((dir + L"\\charts\\防御原谱-布谷御环-2.xbgd").c_str());
        _wunlink((dir + L"\\" + overlapRel).c_str());
        _wrmdir(chartsDir.c_str());
        _wrmdir(dir.c_str());
    }

    std::printf("\n[玩法互转] 四玩法互转、还原普通谱与重名序号剥离\n");
    {
        const std::wstring dir = L".\\test_cross_mode_tmp";
        const std::wstring chartsDir = dir + L"\\charts";
        _wmkdir(dir.c_str());
        _wmkdir(chartsDir.c_str());
        const std::string origText =
            "title: 互转原谱\nbpm: 120\nstep: 8\nlead: 2000ms\nmode: event\n\n"
            "@0 1 100\n@500 3 200\n@1000 6 500\n";
        const std::wstring origRel = L"charts\\互转原谱.xbgd";
        const std::wstring origAbs = dir + L"\\" + origRel;
        xg::file_write_all(origAbs, origText);

        StudioModel cm;
        cm.set_base_dir(dir);
        check(cm.add_chart_from_text(origRel, origText) && cm.open_editor(0),
              "cross: original chart opened");
        // 接盘：手调 x，再转传说（手工 x 重置、来向重新生成）
        check(cm.editor_convert_brick().find(L"已复制") != std::wstring::npos &&
                  cm.editor_is_brick(),
              "cross: brick copy created");
        const std::wstring brickAbs = dir + L"\\charts\\互转原谱-布谷接盘.xbgd";
        check(cm.editor_path() == brickAbs, "cross: brick path suffixed");
        check(cm.editor_set_x_value(0, 0, 77, 20).find(L"77") != std::wstring::npos &&
                  cm.editor_chart().notes[0].x_head == 77,
              "cross: manually tweak brick x");
        std::string brickBefore;
        xg::file_read_all(brickAbs, brickBefore);
        const std::wstring stMsg = cm.editor_convert_stage();
        check(stMsg.find(L"已复制") != std::wstring::npos &&
                  stMsg.find(L"7 键原始数据") != std::wstring::npos &&
                  cm.editor_is_stage() && !cm.editor_is_brick() &&
                  cm.editor_chart().fold_keys == 3 && cm.editor_chart().fold_stage &&
                  !cm.editor_chart().fold_defense && !cm.editor_chart().fold_horizontal &&
                  cm.editor_chart().notes.size() == 3 &&
                  cm.editor_chart().notes[0].lane == 0 && cm.editor_chart().notes[1].lane == 2 &&
                  cm.editor_chart().notes[2].lane == 5 &&
                  cm.editor_chart().notes[0].at == 0 && cm.editor_chart().notes[1].at == 500000 &&
                  cm.editor_chart().notes[2].hold == 500000 &&
                  cm.editor_chart().notes[0].x_head == -1 && cm.editor_chart().notes[0].x_tail == -1 &&
                  cm.editor_chart().notes[0].view >= 0 && cm.editor_chart().notes[0].view < 3,
              "cross: brick → stage resets manual x and regenerates views", xg::to_u8(stMsg));
        check(cm.editor_path() == dir + L"\\charts\\互转原谱-布谷传说.xbgd" &&
                  xg::from_u8(cm.editor_chart().title) == L"互转原谱-布谷传说",
              "cross: brick → stage title/file suffix replaced, not stacked");
        std::string brickAfter;
        xg::file_read_all(brickAbs, brickAfter);
        check(brickAfter == brickBefore, "cross: source brick file untouched by chained conversion");

        // 传说 → 御环（重算圆周角度 x，清来向与合并组）
        const std::wstring dfMsg = cm.editor_convert_defense();
        check(dfMsg.find(L"已复制") != std::wstring::npos && cm.editor_is_defense() &&
                  cm.editor_chart().fold_keys == 4 && cm.editor_chart().fold_defense &&
                  !cm.editor_chart().fold_stage && !cm.editor_chart().play_brick &&
                  cm.editor_chart().notes.size() == 3 &&
                  cm.editor_chart().notes[0].lane == 0 && cm.editor_chart().notes[2].lane == 5 &&
                  cm.editor_chart().notes[2].hold == 500000 &&
                  cm.editor_chart().notes[0].view == -1 &&
                  cm.editor_chart().notes[0].merge_group == -1 &&
                  cm.editor_chart().notes[0].x_head >= 0 && cm.editor_chart().notes[2].x_tail >= 0,
              "cross: stage → defense regenerates circular x", xg::to_u8(dfMsg));
        check(cm.editor_path() == dir + L"\\charts\\互转原谱-布谷御环.xbgd",
              "cross: stage → defense title/file suffix replaced");

        // 御环 → 接盘（重名自动加序号 -2），再从 -2 副本 → 布谷快跑（序号不阻断后缀剥离）
        const std::wstring brMsg = cm.editor_convert_brick();
        check(brMsg.find(L"已复制") != std::wstring::npos && cm.editor_is_brick() &&
                  cm.editor_path() == dir + L"\\charts\\互转原谱-布谷接盘-2.xbgd" &&
                  xg::from_u8(cm.editor_chart().title) == L"互转原谱-布谷接盘-2" &&
                  cm.charts().back().title == L"互转原谱-布谷接盘-2",
              "cross: defense → brick creates -2 serial copy in file, title and library",
              xg::to_u8(brMsg));
        const std::wstring qrMsg = cm.editor_convert_fold(2, true);
        check(qrMsg.find(L"已复制") != std::wstring::npos && cm.editor_is_folded() &&
                  cm.editor_fold_keys() == 2 && cm.editor_fold_horizontal() &&
                  cm.editor_chart().notes.size() == 3 &&
                  cm.editor_chart().notes[0].lane == 0 && cm.editor_chart().notes[2].lane == 5 &&
                  cm.editor_chart().notes[0].x_head == -1 && cm.editor_chart().notes[0].at == 0 &&
                  cm.editor_chart().notes[2].hold == 500000 &&
                  cm.editor_path() == dir + L"\\charts\\互转原谱-布谷快跑.xbgd",
              "cross: brick-2 → 布谷快跑 strips serial before suffix", xg::to_u8(qrMsg));
        // 快跑 → 普通折叠（3 键）：重新排布显示轨，原始音级不变
        const std::wstring f3Msg = cm.editor_convert_fold(3);
        check(f3Msg.find(L"已复制") != std::wstring::npos && cm.editor_is_folded() &&
                  cm.editor_fold_keys() == 3 && !cm.editor_fold_horizontal() &&
                  cm.editor_path() == dir + L"\\charts\\互转原谱-3k.xbgd" &&
                  cm.editor_chart().notes[0].lane == 0 && cm.editor_chart().notes[1].lane == 2 &&
                  cm.editor_chart().notes[2].lane == 5,
              "cross: 布谷快跑 → 3k fold keeps lanes", xg::to_u8(f3Msg));

        // 布谷接盘谱「还原普通谱」：清 x / play，保留原始音级与节奏；可撤销 / 重做
        const std::wstring br2Msg = cm.editor_convert_brick();
        check(br2Msg.find(L"已复制") != std::wstring::npos && cm.editor_is_brick() &&
                  cm.editor_path() == dir + L"\\charts\\互转原谱-布谷接盘-3.xbgd" &&
                  xg::from_u8(cm.editor_chart().title) == L"互转原谱-布谷接盘-3",
              "cross: 3k fold → brick reuses -3 serial in file and title", xg::to_u8(br2Msg));
        const std::wstring unMsg = cm.editor_unfold();
        check(unMsg.find(L"还原为普通") != std::wstring::npos &&
                  !cm.editor_is_brick() && !cm.editor_chart().play_brick &&
                  cm.editor_chart().fold_keys == 7 && !cm.editor_chart().event_mode &&
                  cm.editor_chart().notes.size() == 3 &&
                  cm.editor_chart().notes[0].x_head == -1 && cm.editor_chart().notes[0].x_tail == -1 &&
                  cm.editor_chart().notes[0].view == -1 && cm.editor_chart().notes[0].merge_group == -1 &&
                  cm.editor_chart().notes[0].lane == 0 && cm.editor_chart().notes[2].lane == 5 &&
                  cm.editor_chart().notes[2].hold == 500000,
              "cross: unfold works from brick chart and clears derived fields", xg::to_u8(unMsg));
        check(cm.filter() == studio::Filter::All && cm.fold_type() == 0,
              "cross: brick unfold returns filter to All");
        check(cm.editor_undo(20).find(L"撤销") != std::wstring::npos && cm.editor_is_brick() &&
                  cm.editor_chart().notes[0].x_head >= 0,
              "cross: brick unfold undo restores brick state");
        cm.editor_redo(20);
        check(!cm.editor_is_brick() && cm.editor_chart().fold_keys == 7,
              "cross: brick unfold redo returns to plain");

        // 含和弦的接盘谱：转传说 / 御环仍被单声部规则拒绝，转布谷快跑可行
        const std::string chordText =
            "title: 和弦原谱\nbpm: 120\nstep: 8\nlead: 2000ms\nmode: event\n\n"
            "@0 1 500\n@300 2 300\n@1000 4 200\n";
        const std::wstring chordRel = L"charts\\和弦原谱.xbgd";
        xg::file_write_all(dir + L"\\" + chordRel, chordText);
        StudioModel om;
        om.set_base_dir(dir);
        check(om.add_chart_from_text(chordRel, chordText) && om.open_editor(0) &&
                  om.editor_convert_brick().find(L"已复制") != std::wstring::npos && om.editor_is_brick(),
              "cross: overlapping brick chart created");
        const std::wstring oStage = om.editor_convert_stage();
        check(oStage.find(L"只支持单声部不重叠") != std::wstring::npos && om.editor_is_brick(),
              "cross: overlapping brick chart still rejected for stage", xg::to_u8(oStage));
        const std::wstring oDef = om.editor_convert_defense();
        check(oDef.find(L"只支持单声部不重叠") != std::wstring::npos && om.editor_is_brick(),
              "cross: overlapping brick chart still rejected for defense", xg::to_u8(oDef));
        const std::wstring oFold = om.editor_convert_fold(2, true);
        check(oFold.find(L"已复制") != std::wstring::npos && om.editor_fold_horizontal() &&
                  om.editor_chart().notes.size() == 3,
              "cross: overlapping brick chart can still convert to 布谷快跑", xg::to_u8(oFold));

        // 布谷快跑 → 布谷传说：成功必须返回完整提示（含来向生成说明与目标标题 / 文件名）
        StudioModel fm;
        fm.set_base_dir(dir);
        check(fm.add_chart_from_text(origRel, origText) && fm.open_editor(0) &&
                  fm.editor_convert_fold(2, true).find(L"已复制") != std::wstring::npos &&
                  fm.editor_fold_horizontal() && fm.editor_path() ==
                      dir + L"\\charts\\互转原谱-布谷快跑-2.xbgd" &&
                  xg::from_u8(fm.editor_chart().title) == L"互转原谱-布谷快跑-2",
              "cross: 布谷快跑 duplicate copy prepared for stage test");
        const std::wstring fsMsg = fm.editor_convert_stage();
        check(fsMsg.find(L"已复制") != std::wstring::npos &&
                  fsMsg.find(L"三向来向") != std::wstring::npos &&
                  fm.editor_is_stage() && !fm.editor_fold_horizontal() &&
                  fm.editor_path() == dir + L"\\charts\\互转原谱-布谷传说-2.xbgd" &&
                  xg::from_u8(fm.editor_chart().title) == L"互转原谱-布谷传说-2" &&
                  fm.charts().back().title == L"互转原谱-布谷传说-2",
              "cross: 布谷快跑 → 布谷传说 succeeds with full success message",
              xg::to_u8(fsMsg));

        // 旧版重名副本：文件名带 -2 但标题未带序号 → 摘要标题补文件名序号；
        // 旧后缀本身带序号时改为新后缀并保留序号。
        const std::string dupBrick =
            "title: 旧重名-布谷接盘\nbpm: 120\nstep: 8\nlead: 2000ms\nmode: event\nplay: brick\n\n"
            "@0 1 100 500\n";
        const std::string dupStage =
            "title: 旧舞台-3k舞台-2\nbpm: 120\nstep: 8\nlead: 2000ms\nmode: event\nfold: 3\nfold_style: stage\n\n"
            "@0 1 100 1 -1\n";
        const std::wstring dupBrickRel = L"charts\\旧重名-布谷接盘-2.xbgd";
        const std::wstring dupStageRel = L"charts\\旧舞台-3k舞台-2.xbgd";
        xg::file_write_all(dir + L"\\" + dupBrickRel, dupBrick);
        xg::file_write_all(dir + L"\\" + dupStageRel, dupStage);
        StudioModel dm;
        dm.set_base_dir(dir);
        const bool dAdded = dm.add_chart_from_text(dupBrickRel, dupBrick) &&
                            dm.add_chart_from_text(dupStageRel, dupStage);
        check(dAdded && dm.charts().size() == 2 &&
                  dm.charts()[0].title == L"旧重名-布谷接盘-2" &&
                  dm.charts()[1].title == L"旧舞台-布谷传说-2",
              "cross: legacy duplicate file serial folded into summary title",
              dAdded && dm.charts().size() == 2
                  ? xg::to_u8(dm.charts()[0].title + L" / " + dm.charts()[1].title)
                  : std::string("not loaded"));

        _wunlink(origAbs.c_str());
        _wunlink(brickAbs.c_str());
        _wunlink((dir + L"\\charts\\互转原谱-布谷传说.xbgd").c_str());
        _wunlink((dir + L"\\charts\\互转原谱-布谷御环.xbgd").c_str());
        _wunlink((dir + L"\\charts\\互转原谱-布谷接盘-2.xbgd").c_str());
        _wunlink((dir + L"\\charts\\互转原谱-布谷快跑.xbgd").c_str());
        _wunlink((dir + L"\\charts\\互转原谱-3k.xbgd").c_str());
        _wunlink((dir + L"\\charts\\互转原谱-布谷接盘-3.xbgd").c_str());
        _wunlink((dir + L"\\charts\\互转原谱-布谷快跑-2.xbgd").c_str());
        _wunlink((dir + L"\\charts\\互转原谱-布谷传说-2.xbgd").c_str());
        _wunlink((dir + L"\\" + chordRel).c_str());
        _wunlink((dir + L"\\charts\\和弦原谱-布谷接盘.xbgd").c_str());
        _wunlink((dir + L"\\charts\\和弦原谱-布谷快跑.xbgd").c_str());
        _wunlink((dir + L"\\" + dupBrickRel).c_str());
        _wunlink((dir + L"\\" + dupStageRel).c_str());
        _wrmdir(chartsDir.c_str());
        _wrmdir(dir.c_str());
    }

    std::printf("\n[12] 普通谱 / 折叠谱轨道预览横向拖动改轨道\n");
    {
        // 普通谱：拖动改键位 lane（拖动中仅预览，松手提交，可撤销）
        StudioModel tm;
        tm.set_base_dir(L".");
        check(tm.new_chart(), "track drag: normal draft opens");
        tm.editor_insert_lane(0, 20);
        tm.editor_insert_lane(3, 20);
        check(tm.editor_chart().notes.size() == 2 && tm.editor_chart().notes[0].lane == 0,
              "track drag: two notes inserted");
        tm.editor_select_row(0);
        check(tm.preview_track_drag_begin(0), "track drag: selected note begins");
        check(tm.preview_track_drag && !tm.preview_track_drag_view &&
                  tm.preview_track_drag_cols == 7 && tm.preview_track_drag_col == 0,
              "track drag: normal starts at lane 0, 7 cols");
        tm.preview_track_drag_set_col(3);
        check(tm.preview_track_drag_col == 3 && tm.editor_chart().notes[0].lane == 0,
              "track drag: preview moves while chart lane stays");
        const std::wstring tmsg = tm.preview_track_drag_commit(20);
        check(!tm.preview_track_drag && tm.editor_chart().notes[0].lane == 3 &&
                  tmsg.find(L"键位已改为 4") != std::wstring::npos,
              "track drag: commit writes lane on release", std::string(tmsg.begin(), tmsg.end()));
        check(tm.editor_undo(20).find(L"撤销") != std::wstring::npos &&
                  tm.editor_chart().notes[0].lane == 0,
              "track drag: lane edit undoable");
        check(tm.preview_track_drag_begin(0), "track drag: begin again");
        tm.preview_track_drag_set_col(99);
        check(tm.preview_track_drag_col == 6, "track drag: clamps at right edge");
        tm.preview_track_drag_set_col(-5);
        check(tm.preview_track_drag_col == 0, "track drag: clamps at left edge");
        check(tm.preview_track_drag_commit(20).empty() && tm.editor_chart().notes[0].lane == 0,
              "track drag: unchanged lane commits nothing");
        check(tm.preview_track_drag_begin(0), "track drag: begin for cancel");
        tm.preview_track_drag_set_col(5);
        tm.preview_track_drag_cancel();
        check(!tm.preview_track_drag && tm.editor_chart().notes[0].lane == 0,
              "track drag: cancel leaves chart untouched");
        tm.editor_select_row(1);
        check(!tm.preview_track_drag_begin(0), "track drag: unselected note rejected");
    }
    {
        // 折叠谱：拖动改显示轨 view（原始音级 lane 不变）；合并组整组一起改
        const std::wstring dir = L".\\test_track_drag_tmp";
        const std::wstring chartsDir = dir + L"\\charts";
        _wmkdir(dir.c_str());
        _wmkdir(chartsDir.c_str());
        const std::string foldedText =
            "title: 拖动测试\nbpm: 120\nstep: 8\nlead: 2000ms\nmode: event\nfold: 4\n\n"
            "@0 1 280 1 -1\n@400 2 280 2 -1\n@800 3 280 3 -1\n@1200 4 280 4 -1\n";
        const std::wstring rel = L"charts\\拖动测试.xbgd";
        const std::wstring abs = dir + L"\\" + rel;
        xg::file_write_all(abs, foldedText);
        StudioModel fm;
        fm.set_base_dir(dir);
        check(fm.add_chart_from_text(rel, foldedText) && fm.open_editor(0) &&
                  fm.editor_is_folded() && fm.editor_fold_keys() == 4,
              "track drag: folded chart opened");
        // 模拟真实点击折叠谱预览音符：editor_reveal_row 只移动选择框并清空多选集合，
        // 该行不在 editor_selected 里，也必须视为“已选中”允许拖动
        fm.editor_selected.assign(1, 0);
        fm.editor_reveal_row(1, 20);
        check(fm.editor_selected.empty() && fm.editor_row == 1 &&
                  fm.editor_preview_selected(1) && !fm.editor_preview_selected(0),
              "track drag: folded revealed row counts as selected");
        const int lane0 = fm.editor_chart().notes[1].lane;
        const int v0 = xg::note_view(fm.editor_chart().notes[1]);
        check(fm.preview_track_drag_begin(1), "track drag: folded note begins");
        check(fm.preview_track_drag && fm.preview_track_drag_view &&
                  fm.preview_track_drag_cols == 4 && fm.preview_track_drag_col == v0,
              "track drag: folded starts at note view, 4 cols");
        fm.preview_track_drag_set_col(3);
        check(fm.preview_track_drag_col == 3 &&
                  xg::note_view(fm.editor_chart().notes[1]) == v0,
              "track drag: folded preview only, view unchanged");
        const std::wstring vmsg = fm.preview_track_drag_commit(20);
        check(!fm.preview_track_drag && xg::note_view(fm.editor_chart().notes[1]) == 3 &&
                  fm.editor_chart().notes[1].lane == lane0 &&
                  vmsg.find(L"显示轨已改为 4") != std::wstring::npos,
              "track drag: folded commit writes view, keeps lane",
              std::string(vmsg.begin(), vmsg.end()));
        check(fm.editor_undo(20).find(L"撤销") != std::wstring::npos &&
                  xg::note_view(fm.editor_chart().notes[1]) == v0,
              "track drag: folded view edit undoable");

        // 合并组：把 1 号音显示轨改到和 0 号一致后合并，再拖动其中一行 → 整组一起移动
        check(fm.editor_set_view(1, xg::note_view(fm.editor_chart().notes[0])).find(L"显示轨") !=
                  std::wstring::npos,
              "track drag: align views for merge");
        fm.editor_selected.clear();
        fm.editor_row = 1;
        fm.editor_toggle_select(0);
        fm.editor_toggle_select(1);
        const std::wstring mmsg = fm.editor_merge_selected(20);
        const int gv0 = xg::note_view(fm.editor_chart().notes[0]);
        const int rowg = fm.editor_view_row_of_note(0);
        check(rowg >= 0 && fm.editor_view_rows()[(size_t)rowg].group >= 0,
              "track drag: row 0-1 merged into group", std::string(mmsg.begin(), mmsg.end()));
        // 选中合并行后开始拖动其中一个成员
        fm.editor_select_row(rowg);
        check(fm.preview_track_drag_begin(0), "track drag: merged note begins");
        fm.preview_track_drag_set_col((gv0 + 1) % 4);
        const std::wstring gmsg = fm.preview_track_drag_commit(20);
        check(xg::note_view(fm.editor_chart().notes[0]) == (gv0 + 1) % 4 &&
                  xg::note_view(fm.editor_chart().notes[1]) == (gv0 + 1) % 4 &&
                  gmsg.find(L"显示轨") != std::wstring::npos,
              "track drag: merged group moves together", std::string(gmsg.begin(), gmsg.end()));

        _wunlink(abs.c_str());
        _wrmdir(chartsDir.c_str());
        _wrmdir(dir.c_str());
    }

    std::printf("\n[16] 普通 7 键谱不允许合并长按（仅折叠谱可合并；糖葫芦样式保留给折叠谱合并长条）\n");
    {
        StudioModel tm;
        tm.set_base_dir(L".");
        check(tm.new_chart(), "no plain merge: draft opens");
        tm.editor_insert_lane(2, 20);
        tm.editor_insert_lane(2, 20);
        tm.editor_insert_lane(2, 20);
        check(tm.editor_chart().notes.size() == 3 && !tm.editor_is_folded() &&
                  !tm.editor_is_brick(),
              "no plain merge: 3 notes in plain 7k chart");
        tm.editor_select_row(0);
        check(!tm.editor_toggle_select(0).empty() && tm.editor_selected == std::vector<int>({0}),
              "no plain merge: multi-select rejected on plain chart");
        const auto op = tm.editor_fold_op_state();
        check(!op.usable && !op.split, "no plain merge: fold op button not usable");
        const std::wstring mmsg = tm.editor_merge_selected(20);
        check(mmsg.find(L"不支持合并") != std::wstring::npos &&
                  tm.editor_chart().notes[0].merge_group == -1 &&
                  tm.editor_chart().notes[1].merge_group == -1 &&
                  tm.editor_chart().notes[2].merge_group == -1 &&
                  tm.editor_view_rows().size() == 3,
              "no plain merge: merge rejected, chart and rows unchanged",
              std::string(mmsg.begin(), mmsg.end()));
        check(tm.editor_unmerge_selected(20).find(L"不支持合并") != std::wstring::npos,
              "no plain merge: split rejected too");

        // 旧版写出的普通 7 键谱合并事件文件：载入后 view 与 merge_group 都归一，按独立音符显示
        const std::string legacy =
            "title: 旧普通合并\nbpm: 120\nstep: 8\nmode: event\n\n"
            "@0 3 200 1 0\n@294 3 200 1 0\n@588 3 200 1 0\n";
        xg::Chart lc;
        xg::ParseResult lr = xg::chart_parse(legacy, lc);
        check(lr.ok && lc.notes.size() == 3 && lc.notes[0].lane == 2 &&
                  lc.notes[0].view == -1 && lc.notes[0].merge_group == -1 &&
                  lc.notes[1].merge_group == -1 && lc.notes[2].merge_group == -1,
              "no plain merge: legacy plain merged file normalized to independent notes",
              lr.msg);
        const std::string lser = xg::chart_serialize(lc);
        check(lser.find("@0 3 200\n") != std::string::npos &&
                  lser.find("@294 3 200\n") != std::string::npos,
              "no plain merge: normalized chart writes plain 3-field events", lser);

        // 折叠谱仍可合并：view 与 merge_group 原样保留（糖葫芦长条的数据来源）
        const std::string foldedText =
            "title: 折叠合并\nbpm: 120\nstep: 8\nfold: 4\nmode: event\n\n"
            "@0 1 200 3 0\n@294 2 200 3 0\n@588 3 200 3 0\n";
        xg::Chart fc;
        xg::ParseResult fr = xg::chart_parse(foldedText, fc);
        check(fr.ok && fc.notes.size() == 3 && fc.notes[0].view == 2 &&
                  fc.notes[0].merge_group == 0 && fc.notes[1].merge_group == 0 &&
                  fc.notes[2].merge_group == 0,
              "folded merge: view & merge_group still round-trip", fr.msg);
        const std::vector<xg::FoldUnit> units =
            xg::fold_collect_units(fc.notes.data(), fc.notes.size());
        check(units.size() == 1 && !units[0].empty() && units[0].views.size() == 3 &&
                  units[0].views[0] == 2 && units[0].views[1] == 2 && units[0].views[2] == 2,
              "folded merge: tanghulu member views preserved for merged bar");
    }

    std::printf("\n[16] 时间轴上界（10 小时）：间隔平移 / 插入 / 按下后移的夹紧与可逆撤销\n");
    {
        const std::wstring dir = L".\\test_timecap_tmp";
        const std::wstring chartsDir = dir + L"\\charts";
        _wmkdir(dir.c_str());
        _wmkdir(chartsDir.c_str());

        // 两音贴近 10 小时上限：n0 [35996000,35997000) 与 n1 [35998500,35999500)，间隔 1500ms；
        // n1 距离上限仅剩 500ms 余量。
        const std::string tailText =
            "title: 时间轴上界\nbpm: 120\nstep: 8\nlead: 0ms\nmode: event\n\n"
            "@35996000 1 1000\n@35998500 2 1000\n";
        const std::wstring tailRel = L"charts\\时间轴上界.xbgd";
        xg::file_write_all(dir + L"\\" + tailRel, tailText);
        StudioModel tm;
        tm.set_base_dir(dir);
        check(tm.add_chart_from_text(tailRel, tailText) && tm.open_editor(0),
              "time cap: near-limit chart opened");
        check(tm.editor_chart().notes.size() == 2 && tm.editor_chart().gap_us(0) == 1500000,
              "time cap: fixture gap is 1500ms",
              std::to_string(tm.editor_chart().gap_us(0)));

        // 间隔调大到 5000ms：尾部只能后移 500ms（到 10 小时上限为止）
        const std::wstring gapMsg = tm.editor_set_value_ms(0, 2, 5000, 20);
        check(tm.editor_chart().gap_us(0) == 2000000 &&
                  tm.editor_chart().notes[1].at == 35999000000LL,
              "time cap: gap shift clamped at 10h",
              std::to_string(tm.editor_chart().gap_us(0)) + " at=" +
                  std::to_string(tm.editor_chart().notes[1].at));
        check(tm.editor_chart().notes[1].at + tm.editor_chart().notes[1].hold ==
                  xg::kMaxTimelineUs,
              "time cap: last note ends exactly at 10h");
        check(gapMsg.find(L"10 小时上限") != std::wstring::npos, "time cap: clamped hint shown",
              xg::to_u8(gapMsg));
        check(tm.editor_undo(20).find(L"撤销") != std::wstring::npos &&
                  tm.editor_chart().notes[1].at == 35998500000LL,
              "time cap: undo restores clamped gap shift",
              std::to_string(tm.editor_chart().notes[1].at));

        // 间隔调小到 0 再撤销：反向平移精确还原
        tm.editor_set_value_ms(0, 2, 0, 20);
        check(tm.editor_chart().gap_us(0) == 0, "time cap: gap reduced to 0",
              std::to_string(tm.editor_chart().gap_us(0)));
        check(tm.editor_undo(20).find(L"撤销") != std::wstring::npos &&
                  tm.editor_chart().notes[1].at == 35998500000LL,
              "time cap: undo restores earlier shift",
              std::to_string(tm.editor_chart().notes[1].at));

        // 按下继续增大并推动后方音符：推动量按剩余 500ms 余量夹紧
        const std::wstring pushMsg = tm.editor_set_value_ms(0, 1, 4000, 20);
        check(tm.editor_chart().notes[0].hold == 3000000 &&
                  tm.editor_chart().notes[1].at == 35999000000LL,
              "time cap: hold push clamped by remaining room",
              std::to_string(tm.editor_chart().notes[0].hold) + " tail=" +
                  std::to_string(tm.editor_chart().notes[1].at));
        check(pushMsg.find(L"10 小时上限") != std::wstring::npos,
              "time cap: hold push hint mentions cap", xg::to_u8(pushMsg));
        check(tm.editor_undo(20).find(L"撤销") != std::wstring::npos &&
                  tm.editor_chart().notes[0].hold == 1000000 &&
                  tm.editor_chart().notes[1].at == 35998500000LL,
              "time cap: undo restores hold push");

        // 尾部已顶到 10 小时：再延长按下应被拒绝且不改变谱面
        tm.editor_set_value_ms(1, 1, 1500, 20);
        check(tm.editor_chart().notes[1].at + tm.editor_chart().notes[1].hold ==
                  xg::kMaxTimelineUs,
              "time cap: tail note now ends at 10h");
        const std::wstring noRoom = tm.editor_set_value_ms(0, 1, 4000, 20);
        check(tm.editor_chart().notes[0].hold == 1000000 &&
                  tm.editor_chart().notes[1].at == 35998500000LL &&
                  noRoom.find(L"10 小时上限") != std::wstring::npos,
              "time cap: hold push rejected when tail at 10h", xg::to_u8(noRoom));

        // 末尾插入：新音起点 = 末音结束 + 94ms > 10 小时 → 拒绝插入
        const std::string endText =
            "title: 末端\nbpm: 120\nstep: 8\nlead: 0ms\nmode: event\n\n@35999800 1 200\n";
        StudioModel e;
        e.set_base_dir(dir);
        xg::file_write_all(dir + L"\\charts\\末端.xbgd", endText);
        check(e.add_chart_from_text(L"charts\\末端.xbgd", endText) && e.open_editor(0),
              "time cap: end-of-range chart opened");
        const std::wstring insMsg = e.editor_insert_lane(0, 20);
        check(e.editor_chart().notes.size() == 1 &&
                  insMsg.find(L"时间轴上限") != std::wstring::npos,
              "time cap: insert past 10h rejected", xg::to_u8(insMsg));

        // 按键记录落谱：与单音插入同一套上界校验，越界的录制应被拒绝且谱面保持不变
        e.editor_select_row(0);
        const std::wstring recEndMsg =
            e.editor_apply_recording({{0, 0, 100000}}, 0, 20);
        check(e.editor_chart().notes.size() == 1 &&
                  recEndMsg.find(L"时间轴上限") != std::wstring::npos,
              "time cap: record past 10h rejected", xg::to_u8(recEndMsg));

        // 录制块本身在界内，但为它让位会把尾部音符推过 10 小时 → 同样拒绝
        const std::string pushText =
            "title: 录制推尾\nbpm: 120\nstep: 8\nlead: 0ms\nmode: event\n\n"
            "@35999600 1 100\n@35999900 2 100\n";
        StudioModel rp;
        rp.set_base_dir(dir);
        xg::file_write_all(dir + L"\\charts\\录制推尾.xbgd", pushText);
        check(rp.add_chart_from_text(L"charts\\录制推尾.xbgd", pushText) && rp.open_editor(0),
              "time cap: record-push chart opened");
        rp.editor_select_row(0);
        const std::wstring recPushMsg =
            rp.editor_apply_recording({{0, 0, 100000}}, 0, 20);
        check(rp.editor_chart().notes.size() == 2 &&
                  rp.editor_chart().notes[1].at == 35999900000LL &&
                  recPushMsg.find(L"时间轴上限") != std::wstring::npos,
              "time cap: record pushing tail past 10h rejected", xg::to_u8(recPushMsg));

        // 清理本用例写出的临时谱面与目录
        _wunlink((dir + L"\\charts\\时间轴上界.xbgd").c_str());
        _wunlink((dir + L"\\charts\\末端.xbgd").c_str());
        _wunlink((dir + L"\\charts\\录制推尾.xbgd").c_str());
        _wrmdir(chartsDir.c_str());
        _wrmdir(dir.c_str());
    }

    {
        // 旧玩法名后缀兼容：更名前的副本标题（-无轨接取 / -3k舞台 / -4k防御）显示统一为新后缀，不叠加
        const std::wstring dir = L".\\test_rename_tmp";
        const std::wstring chartsDir = dir + L"\\charts";
        _wmkdir(dir.c_str());
        _wmkdir(chartsDir.c_str());
        const std::string oldBrick =
            "title: 接盘旧谱-无轨接取\nbpm: 120\nstep: 8\nlead: 2000ms\nmode: event\nplay: brick\n\n"
            "@0 1 100 500\n";
        const std::string oldStage =
            "title: 舞台旧谱-3k舞台\nbpm: 120\nstep: 8\nlead: 2000ms\nmode: event\nfold: 3\nfold_style: stage\n\n"
            "@0 1 200 1 -1\n@500 2 200 2 -1\n";
        const std::string oldDefense =
            "title: 防御旧谱-4k防御\nbpm: 120\nstep: 8\nlead: 2000ms\nmode: event\nfold: 4\nfold_style: defense\n\n"
            "@0 1 200 0\n@500 2 200 500\n";
        const std::wstring bRel = L"charts\\接盘旧谱.xbgd";
        const std::wstring sRel = L"charts\\舞台旧谱.xbgd";
        const std::wstring dRel = L"charts\\防御旧谱.xbgd";
        xg::file_write_all(dir + L"\\" + bRel, oldBrick);
        xg::file_write_all(dir + L"\\" + sRel, oldStage);
        xg::file_write_all(dir + L"\\" + dRel, oldDefense);
        StudioModel rm;
        rm.set_base_dir(dir);
        const bool added = rm.add_chart_from_text(bRel, oldBrick) &&
                           rm.add_chart_from_text(sRel, oldStage) &&
                           rm.add_chart_from_text(dRel, oldDefense);
        check(added && rm.charts().size() == 3, "rename: legacy-suffix charts loaded");
        if (added && rm.charts().size() == 3) {
            check(rm.charts()[0].title == L"接盘旧谱-布谷接盘" &&
                      rm.charts()[0].play_brick,
                  "rename: legacy -无轨接取 title shows -布谷接盘",
                  xg::to_u8(rm.charts()[0].title));
            check(rm.charts()[1].title == L"舞台旧谱-布谷传说" &&
                      rm.charts()[1].fold_stage,
                  "rename: legacy -3k舞台 title shows -布谷传说",
                  xg::to_u8(rm.charts()[1].title));
            check(rm.charts()[2].title == L"防御旧谱-布谷御环" &&
                      rm.charts()[2].fold_defense,
                  "rename: legacy -4k防御 title shows -布谷御环",
                  xg::to_u8(rm.charts()[2].title));
        }
        _wunlink((dir + L"\\" + bRel).c_str());
        _wunlink((dir + L"\\" + sRel).c_str());
        _wunlink((dir + L"\\" + dRel).c_str());
        _wrmdir(chartsDir.c_str());
        _wrmdir(dir.c_str());
    }

    return finish();
}

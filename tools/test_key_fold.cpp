// test_key_fold.cpp —— 多键折叠映射自检
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <string>
#include <vector>

#include "key_fold.h"
#include "test_common.h"

using namespace testutil;

using namespace xg;

static Note note(int lane, int64_t at, int64_t hold) {
    Note n;
    n.lane = lane;
    n.at = at;
    n.hold = hold;
    return n;
}

static std::vector<Note> make_seq(int count, int64_t step_us, int64_t hold_us) {
    std::vector<Note> v;
    v.reserve((size_t)count);
    for (int i = 0; i < count; ++i)
        v.push_back(note(i % 7, (int64_t)i * step_us, hold_us));
    return v;
}

static std::vector<int> view_counts(const std::vector<Note>& notes, int n) {
    std::vector<int> counts((size_t)n, 0);
    for (const Note& x : notes) {
        if (x.view >= 0 && x.view < n) counts[(size_t)x.view]++;
    }
    return counts;
}

static std::string counts_str(const std::vector<int>& c) {
    std::string s;
    for (size_t i = 0; i < c.size(); ++i) {
        if (i) s += ",";
        s += std::to_string(c[i]);
    }
    return s;
}

int main() {
    std::printf("[1] 键数校验\n");
    check(!valid_fold_keys(0) && !valid_fold_keys(8), "0 / 8 非法");
    for (int n = 1; n <= 7; ++n) check(valid_fold_keys(n), "1..7 合法 n=" + std::to_string(n));

    std::printf("\n[2] 按键频率 → 谱型分段\n");
    check(fold_pattern_for_ioi(60000) == FoldPattern::Alt &&
              fold_pattern_for_ioi(kFoldAltIoiUs) == FoldPattern::Alt,
          "≤150ms 归交互");
    check(fold_pattern_for_ioi(kFoldAltIoiUs + 1) == FoldPattern::Stair &&
              fold_pattern_for_ioi(220000) == FoldPattern::Stair &&
              fold_pattern_for_ioi(kFoldStairIoiUs) == FoldPattern::Stair,
          "150–300ms 归楼梯");
    check(fold_pattern_for_ioi(kFoldStairIoiUs + 1) == FoldPattern::Jack &&
              fold_pattern_for_ioi(400000) == FoldPattern::Jack &&
              fold_pattern_for_ioi(kFoldJackIoiUs) == FoldPattern::Jack,
          "300–500ms 归纵连");
    check(fold_pattern_for_ioi(kFoldJackIoiUs + 1) == FoldPattern::Scatter &&
              fold_pattern_for_ioi(1200000) == FoldPattern::Scatter,
          ">500ms 归散键");
    check(std::string(fold_pattern_name(FoldPattern::Alt)) == "交互" &&
              std::string(fold_pattern_name(FoldPattern::Stair)) == "楼梯" &&
              std::string(fold_pattern_name(FoldPattern::Jack)) == "纵连" &&
              std::string(fold_pattern_name(FoldPattern::Scatter)) == "散键",
          "谱型中文名");

    std::printf("\n[3] 显示轨 → 物理键偏移（右偏居中）\n");
    const int wantOff[8] = {-1, 3, 3, 2, 2, 1, 1, 0};
    for (int n = 1; n <= 7; ++n)
        check(fold_key_offset(n) == wantOff[n], "offset n=" + std::to_string(n),
              std::to_string(fold_key_offset(n)));
    check(fold_key_offset(4) + 4 == 6, "4k 落在 D F J K（下标 2..5）");

    // 显示轨颜色：随该轨对应的物理键取 7k 按键色（4k 的 D F J K → 黄 红 紫 青蓝）
    check(fold_view_color(0, 4) == 2 && fold_view_color(1, 4) == 3 &&
              fold_view_color(2, 4) == 4 && fold_view_color(3, 4) == 5,
          "4k 显示轨颜色 = 2,3,4,5（黄红紫青蓝）");
    check(fold_view_color(0, 5) == 1 && fold_view_color(4, 5) == 5,
          "5k 显示轨颜色随 S D F J K（1..5）");
    check(fold_view_color(0, 6) == 1 && fold_view_color(5, 6) == 6,
          "6k 显示轨颜色随 S D F J K L（1..6）");
    check(fold_view_color(0, 1) == 3 && fold_view_color(0, 2) == 3 &&
              fold_view_color(1, 2) == 4,
          "1k 落在 F（红=3）/ 2k 落在 F J（3,4）");
    {
        bool pass7 = true;
        for (int v = 0; v < 7; ++v)
            if (fold_view_color(v, 7) != v) pass7 = false;
        check(pass7, "7k 普通谱颜色直通不变");
    }

    std::printf("\n[4] 按命中音级注入（不再整组发键）\n");
    {
        int hit[kFullKeys] = {};
        int out[kFullKeys] = {};
        int cnt = fold_hit_lanes(nullptr, 0, out);
        check(cnt == 0, "空命中不注入");

        hit[0] = 0;
        cnt = fold_hit_lanes(hit, 1, out);
        check(cnt == 1 && out[0] == 0, "4k 命中音1 只发 A", "cnt=" + std::to_string(cnt));

        hit[0] = 1;
        cnt = fold_hit_lanes(hit, 1, out);
        check(cnt == 1 && out[0] == 1, "4k 命中音2 只发 S", "cnt=" + std::to_string(cnt));

        hit[0] = 0; hit[1] = 1;
        cnt = fold_hit_lanes(hit, 2, out);
        check(cnt == 2 && out[0] == 0 && out[1] == 1, "同刻和弦 音1+2 发 A+S",
              "cnt=" + std::to_string(cnt));

        hit[0] = 0; hit[1] = 0; hit[2] = 1;
        cnt = fold_hit_lanes(hit, 3, out);
        check(cnt == 2 && out[0] == 0 && out[1] == 1, "重复命中去重");

        hit[0] = -1; hit[1] = 7; hit[2] = 3;
        cnt = fold_hit_lanes(hit, 3, out);
        check(cnt == 1 && out[0] == 3, "越界命中忽略");
    }

    std::printf("\n[5] 按单线按键频率排布：交互 / 楼梯 / 纵连 / 散键\n");
    {
        // 交互：100ms 极密段，每 4 个音换一对键；键对可隔轨（如 D K）、可只动一条轨，16 音四轨均载
        std::vector<Note> alt = make_seq(16, 100000, 50000);
        check(fold_layout_notes(alt.data(), alt.size(), 4) == 16, "交互：layout 返回音符数");
        bool alt_alt = true, alt_nonadj = false;
        int alt_pairs[4][2] = {};
        for (int g = 0; g < 4; ++g) {
            const int base = g * kFoldAltPairRun;
            const int a = alt[(size_t)base].view;
            const int b = alt[(size_t)base + 1].view;
            if (a == b || a < 0 || a >= 4 || b < 0 || b >= 4) alt_alt = false;
            for (int j = 0; j < kFoldAltPairRun; ++j) {
                const int want = (j % 2 == 0) ? a : b;
                if (alt[(size_t)base + j].view != want) alt_alt = false;
            }
            alt_pairs[g][0] = a < b ? a : b;
            alt_pairs[g][1] = a < b ? b : a;
            if (a + 1 < b || b + 1 < a) alt_nonadj = true;
        }
        check(alt_alt, "交互：每 4 个音在同一对键之间来回交替");
        check(alt_nonadj, "交互：键对不要求相邻（可出现 D K 等隔轨交互）");
        bool alt_pair_change = true;
        for (int g = 1; g < 4; ++g)
            if (alt_pairs[g][0] == alt_pairs[g - 1][0] && alt_pairs[g][1] == alt_pairs[g - 1][1])
                alt_pair_change = false;
        check(alt_pair_change, "交互：每 4 音换一对键，不一直停在原键对");
        check(view_counts(alt, 4) == std::vector<int>({4, 4, 4, 4}),
              "交互：16 音后四轨各 4 个（雨露均沾）", counts_str(view_counts(alt, 4)));

        // 交互：更长 32 音段，换对时允许只动一条轨（保留上一对里的一个键）
        std::vector<Note> alt32 = make_seq(32, 100000, 50000);
        fold_layout_notes(alt32.data(), alt32.size(), 4);
        bool alt32_alt = true, alt32_share = false;
        int prev_a = -1, prev_b = -1;
        for (int g = 0; g < 8; ++g) {
            const int base = g * kFoldAltPairRun;
            const int first = alt32[(size_t)base].view;
            const int second = alt32[(size_t)base + 1].view;
            const int a = first < second ? first : second;
            const int b = first < second ? second : first;
            if (a == b || a < 0 || a >= 4 || b < 0 || b >= 4) alt32_alt = false;
            for (int j = 0; j < kFoldAltPairRun; ++j) {
                const int want = (j % 2 == 0) ? first : second;
                if (alt32[(size_t)base + j].view != want) alt32_alt = false;
            }
            if (g > 0) {
                const bool shares = a == prev_a || a == prev_b || b == prev_a || b == prev_b;
                const bool same = a == prev_a && b == prev_b;
                if (shares && !same) alt32_share = true;
            }
            prev_a = a;
            prev_b = b;
        }
        check(alt32_alt, "交互：32 音每 4 音仍保持两键交替");
        check(alt32_share, "交互：换键对时可只动一条轨");
        check(view_counts(alt32, 4) == std::vector<int>({8, 8, 8, 8}),
              "交互：32 音后四轨各 8 个", counts_str(view_counts(alt32, 4)));
        std::vector<Note> alt_repeat = make_seq(16, 100000, 50000);
        fold_layout_notes(alt_repeat.data(), alt_repeat.size(), 4);
        bool alt_det = true;
        for (size_t i = 0; i < alt.size(); ++i)
            if (alt[i].view != alt_repeat[i].view) alt_det = false;
        check(alt_det, "交互：键对选择是确定性的（同输入同结果）");

        // 楼梯：200ms 连续段，任意键起步、升降 / 周回 / 折返混合，不再固定 0→3→0
        std::vector<Note> stair = make_seq(24, 200000, 50000);
        fold_layout_notes(stair.data(), stair.size(), 4);
        bool stair_step = true, stair_jump = false;
        for (int i = 0; i < 24; ++i) {
            if (i > 0 && stair[(size_t)i].view == stair[(size_t)i - 1].view) stair_step = false;
            if (i > 0 && std::abs(stair[(size_t)i].view - stair[(size_t)i - 1].view) > 1)
                stair_jump = true;
        }
        check(stair_step, "楼梯：连续楼梯每步都换轨");
        check(stair_jump, "楼梯：可出现周回或绕开一轨的跑动（不只贴邻折返）");
        check(stair[0].view != 0, "楼梯：可从非 D 键起步（本例从 K 起步）",
              std::to_string(stair[0].view));
        check(view_counts(stair, 4) == std::vector<int>({6, 6, 6, 6}),
              "楼梯：24 音后四轨各 6 个（雨露均沾）", counts_str(view_counts(stair, 4)));
        const int oldStair[6] = {0, 1, 2, 3, 2, 1};
        bool old_fixed = true;
        for (int i = 0; i < 24; ++i)
            if (stair[(size_t)i].view != oldStair[i % 6]) old_fixed = false;
        check(!old_fixed, "楼梯：不再固定从 D 到 K 再回 D 的单一序列");
        std::vector<Note> stair_repeat = make_seq(24, 200000, 50000);
        fold_layout_notes(stair_repeat.data(), stair_repeat.size(), 4);
        bool stair_det = true;
        for (size_t i = 0; i < stair.size(); ++i)
            if (stair[i].view != stair_repeat[i].view) stair_det = false;
        check(stair_det, "楼梯：选段是确定性的（同输入同结果）");

        // 纵连：400ms 中速段，每 3 个音同轨，四组轮遍四轨
        std::vector<Note> jack = make_seq(12, 400000, 50000);
        fold_layout_notes(jack.data(), jack.size(), 4);
        bool jack_group = true, jack_switch = true;
        for (int g = 0; g < 4; ++g) {
            const int base = g * 3;
            if (!(jack[(size_t)base].view == jack[(size_t)base + 1].view &&
                  jack[(size_t)base + 1].view == jack[(size_t)base + 2].view))
                jack_group = false;
            if (g > 0 && jack[(size_t)base].view == jack[(size_t)base - 1].view)
                jack_switch = false;
        }
        check(jack_group, "纵连：每 3 个音压在同一显示轨");
        check(jack_switch, "纵连：组与组之间换轨，不连成超长纵连");
        check(view_counts(jack, 4) == std::vector<int>({3, 3, 3, 3}),
              "纵连：12 音后四轨各 3 个", counts_str(view_counts(jack, 4)));

        // 散键：800ms 慢段，四轨均衡、不连续同轨、确定性可复现
        std::vector<Note> scat = make_seq(24, 800000, 50000);
        fold_layout_notes(scat.data(), scat.size(), 4);
        bool scat_repeat = false;
        for (size_t i = 1; i < scat.size(); ++i)
            if (scat[i].view == scat[i - 1].view) scat_repeat = true;
        check(!scat_repeat, "散键：不连续落在同一显示轨");
        check(view_counts(scat, 4) == std::vector<int>({6, 6, 6, 6}),
              "散键：24 音后四轨各 6 个", counts_str(view_counts(scat, 4)));
        std::vector<Note> scat2 = make_seq(24, 800000, 50000);
        fold_layout_notes(scat2.data(), scat2.size(), 4);
        bool deterministic = true;
        for (size_t i = 0; i < scat.size(); ++i)
            if (scat[i].view != scat2[i].view) deterministic = false;
        check(deterministic, "排布是确定性的（同输入同结果）");

        // 混合节奏：四类谱型交替出现，四轨都被用到
        std::vector<Note> mixed;
        int64_t t = 0;
        for (int i = 0; i < 6; ++i) { mixed.push_back(note(i % 7, t, 50000)); t += 100000; }
        for (int i = 0; i < 6; ++i) { mixed.push_back(note(i % 7, t, 50000)); t += 220000; }
        for (int i = 0; i < 6; ++i) { mixed.push_back(note(i % 7, t, 50000)); t += 400000; }
        for (int i = 0; i < 6; ++i) { mixed.push_back(note(i % 7, t, 50000)); t += 800000; }
        fold_layout_notes(mixed.data(), mixed.size(), 4);
        const std::vector<int> mc = view_counts(mixed, 4);
        const int mn = *std::min_element(mc.begin(), mc.end());
        const int mx = *std::max_element(mc.begin(), mc.end());
        check(mn > 0 && mx - mn <= 5,
              "混合节奏：四轨全部用到且负载接近", counts_str(mc));

        // 同刻和弦：整组落在同一显示轨；原始音级不变、合并组清空
        std::vector<Note> chord;
        Note ca = note(0, 0, 100000);      ca.merge_group = 3;
        Note cb = note(1, 5000, 100000);   cb.view = 6;
        Note cc = note(5, 600000, 100000);
        chord = {ca, cb, cc};
        fold_layout_notes(chord.data(), chord.size(), 4);
        check(chord[0].view == chord[1].view, "同刻和弦整组同轨（一次按键注多键）");
        check(chord[2].view >= 0 && chord[2].view < 4, "后续音落在合法显示轨");
        check(chord[0].lane == 0 && chord[1].lane == 1 && chord[2].lane == 5,
              "原始音级完全不变");
        check(chord[0].merge_group == -1 && chord[1].merge_group == -1,
              "排布不创建合并组，并清掉旧合并组");
        check(note_view(chord[0]) == chord[0].view, "note_view 读 view");

        // 单键：全部落轨 0；非法 n：不改动
        std::vector<Note> one = make_seq(8, 100000, 50000);
        fold_layout_notes(one.data(), one.size(), 1);
        bool one_ok = true;
        for (const Note& x : one) if (x.view != 0) one_ok = false;
        check(one_ok, "1k：所有音落轨 0");

        std::vector<Note> keep = make_seq(3, 800000, 50000);
        keep[0].view = 2;
        check(fold_layout_notes(keep.data(), keep.size(), 0) == -1 &&
                  keep[0].view == 2,
              "非法 n 返回 -1 且不改 view");
        // 空指针防御：count>0 必须失败（不能当成功），count=0 允许空数组
        check(fold_layout_notes(nullptr, 3, 4) == -1,
              "notes=null 且 count>0 返回 -1");
        check(fold_layout_notes(nullptr, 0, 4) == 0,
              "notes=null 且 count=0 返回 0");
        std::vector<Note> unsorted = make_seq(2, 800000, 50000);
        unsorted[0].at = 900000;
        check(fold_layout_notes(unsorted.data(), unsorted.size(), 4) == -1,
              "未按 at 升序返回 -1");
    }

    std::printf("\n[6] 编辑期转换：fold_convert_chart 只写 view + 谱头\n");
    {
        Chart c;
        c.title = "fold-test";
        for (int i = 0; i < 7; ++i)
            c.notes.push_back(note(i, (int64_t)i * 1000000, 100000));
        c.notes[0].merge_group = 2;
        check(fold_convert_chart(c, 0) == -1, "非法 n 不转换");
        check(c.fold_keys == 7, "非法 n 不改 chart");
        check(fold_convert_chart(c, 4) == 7, "4k 转换返回音符数");
        check(c.fold_keys == 4 && c.event_mode, "折叠谱头 + 事件模式");
        bool lane_kept = true, no_merge = true, view_ok = true;
        for (int i = 0; i < 7; ++i) {
            if (c.notes[(size_t)i].lane != i) lane_kept = false;
            if (c.notes[(size_t)i].merge_group != -1) no_merge = false;
            if (c.notes[(size_t)i].view < 0 || c.notes[(size_t)i].view >= 4) view_ok = false;
        }
        check(lane_kept, "原始音级完全不变");
        check(no_merge, "转换不创建/保留合并组");
        check(view_ok, "view 落在 0..3");
        c.notes[6].view = 0;
        check(c.notes[6].lane == 6 && note_view(c.notes[6]) == 0, "改 view 不动 lane");
    }

    std::printf("\n[7] 手动合并单元：序列完整保留\n");
    {
        Chart c;
        c.fold_keys = 4;
        Note a = note(0, 0, 100000);       a.view = 0; a.merge_group = 0;
        Note b = note(1, 200000, 100000);  b.view = 0; b.merge_group = 0;
        Note d = note(6, 400000, 100000);  d.view = 3;
        c.notes = {a, b, d};
        check(fold_next_group(c.notes.data(), c.notes.size()) == 1, "下一个组号");
        std::vector<FoldUnit> units = fold_collect_units(c.notes.data(), c.notes.size());
        check(units.size() == 1, "只收集到一个合并组");
        const FoldUnit& u = units[0];
        check(u.view == 0 && u.lanes.size() == 2 && u.lanes[0] == 0 && u.lanes[1] == 1,
              "组内原始音级序列");
        check(u.ats[0] == 0 && u.ats[1] == 200000 && u.end == 300000, "组内时刻与结束");
        check(u.indices.size() == 2 && u.indices[0] == 0 && u.indices[1] == 1, "成员下标");
        check(u.views.size() == 2 && u.views[0] == 0 && u.views[1] == 0,
              "成员显示轨（折叠谱取 view，供布谷快跑长条内小圆行位）");
        // 糖葫芦小圆的颜色与编号取成员原始音级 lanes（0/1），不取折叠显示轨 views（同为 0）
        check(u.lanes.size() == 2 && u.lanes[0] == 0 && u.lanes[1] == 1,
              "成员原始音级（供糖葫芦小圆颜色与编号）");
    }
    {
        // 普通 7 键谱（view=-1）：成员显示轨回退为各自原始音级，供合并长条内小音符上色/编号
        Note a = note(5, 0, 100000);       a.merge_group = 1;
        Note b = note(1, 200000, 100000);  b.merge_group = 1;
        std::vector<Note> ns{a, b};
        const std::vector<FoldUnit> units = fold_collect_units(ns.data(), ns.size());
        check(units.size() == 2 && !units[1].empty() && units[1].view == 5, "普通谱合并组收集");
        check(units[1].views.size() == 2 && units[1].views[0] == 5 && units[1].views[1] == 1,
              "普通谱成员显示轨回退原始音级");
    }
    {
        // 防御：异常大的 merge_group 不按 id 分配内存，超界成员按未合并处理
        Note bad = note(0, 0, 100000);
        bad.view = 0;
        bad.merge_group = 1000000000;
        std::vector<Note> ns{bad};
        const std::vector<FoldUnit> u2 = fold_collect_units(ns.data(), ns.size());
        check(u2.empty(), "oversized merge_group skipped without allocation",
              std::to_string(u2.size()));
    }

    std::printf("\n[7b] 显示轨兜底归一化\n");
    {
        Chart c;
        c.fold_keys = 4;
        Note a = note(0, 0, 100000);
        a.view = 6;                                      // 越界：6 % 4 = 2
        Note b = note(5, 200000, 100000);                // 缺省 view=lane=5：5 % 4 = 1
        Note d = note(3, 400000, 100000);
        d.view = 2;                                      // 已合法，不动
        c.notes = {a, b, d};
        check(fold_normalize_views(c) == 2, "两处越界显示轨被修正");
        check(c.notes[0].view == 2 && c.notes[1].view == 1 && c.notes[2].view == 2,
              "越界按 modulo fold_keys 映射，合法 view 不动");
        check(c.notes[0].lane == 0 && c.notes[1].lane == 5 && c.notes[2].lane == 3,
              "归一化不改原始音级");
        Chart p;
        p.fold_keys = 7;
        Note q = note(5, 0, 100000);
        p.notes = {q};
        check(fold_normalize_views(p) == 0 && p.notes[0].view == -1, "普通谱不处理");
    }

    std::printf("\n[8] .xbgd 落盘读写兼容\n");
    {
        Chart c;
        c.title = "fold-round";
        c.bpm = 120;
        c.step = 8;
        Note a = note(2, 0, 100000);       a.view = 1;
        Note b = note(3, 200000, 100000);  b.view = 1; b.merge_group = 0;
        Note d = note(4, 400000, 100000);  d.view = 2; d.merge_group = 0;
        c.notes = {a, b, d};
        c.fold_keys = 3;
        c.event_mode = true;
        const std::string text = chart_serialize(c);
        check(text.find("fold: 3") != std::string::npos, "头部写 fold");
        Chart r;
        ParseResult pr = chart_parse(text, r);
        check(pr.ok, "折叠谱可解析", pr.msg);
        check(r.fold_keys == 3, "fold 键数读回");
        check(r.notes.size() == 3, "音符数一致");
        check(r.notes[0].view == 1 && r.notes[1].view == 1 && r.notes[2].view == 2, "view 读回");
        check(r.notes[0].lane == 2 && r.notes[1].lane == 3 && r.notes[2].lane == 4, "原始音级读回");
        check(r.notes[0].merge_group == -1 && r.notes[1].merge_group == 0 && r.notes[2].merge_group == 0,
              "合并组读回");

        const std::string old = "title: old\nbpm: 120\nstep: 8\n\n@100 3 280\n";
        Chart o;
        ParseResult po = chart_parse(old, o);
        check(po.ok && o.fold_keys == 7, "老谱默认普通谱", po.msg);
        check(o.notes[0].view == -1 && o.notes[0].merge_group == -1, "老谱 view/group 默认 -1");
    }

    std::printf("\n[9] 布谷接盘横向坐标自动生成\n");
    {
        // 间隔 250ms（≤300ms 同组，步长 = 180 × 250/500 = 90）连续阶梯，每组上限 10 个音符：
        // 前 10 音同组：0, 90, …, 810；第 11 音组已满 → 另起新组：音级 5（lane 4）→ 4×1000/6 = 667，
        // 上一组落点左 6（0..450）/ 右 4（540..810）→ 向少侧（右，+1）；之后组内继续 +90 → 757, 847, 937。
        Chart c;
        c.play_brick = true;
        c.event_mode = true;
        const int lanes14[14] = {0, 0, 4, 4, 5, 5, 4, 0, 0, 4, 4, 5, 5, 4};
        for (int i = 0; i < 14; ++i) c.notes.push_back(note(lanes14[i], (int64_t)i * 250000, 200000));
        check(brick_auto_layout(c) == 14, "brick: layout returns note count");
        const int expect[14] = {0, 90, 180, 270, 360, 450, 540, 630, 720, 810,
                                667, 757, 847, 937};
        bool all_ok = true;
        std::string got;
        for (int i = 0; i < 14; ++i) {
            if (i) got += ",";
            got += std::to_string(c.notes[(size_t)i].x_head);
            if (c.notes[(size_t)i].x_head != expect[i]) all_ok = false;
            if (c.notes[(size_t)i].x_tail != c.notes[(size_t)i].x_head) all_ok = false;
        }
        check(all_ok, "brick: 250ms ladder + group cap 10", got);

        // 组内折返仍生效（组内未到 10 个上限）：音级 2 → 167 向右，间隔 300ms 步长 108：
        // 167, 275, …, 923；第 9 音 923 + 108 = 1031 越界折返 → 2000 − 1031 = 969。
        Chart r;
        r.play_brick = true;
        for (int i = 0; i < 9; ++i) r.notes.push_back(note(1, (int64_t)i * 300000, 200000));
        brick_auto_layout(r);
        const int expect_r[9] = {167, 275, 383, 491, 599, 707, 815, 923, 969};
        bool r_ok = true;
        std::string got_r;
        for (int i = 0; i < 9; ++i) {
            if (i) got_r += ",";
            got_r += std::to_string(r.notes[(size_t)i].x_head);
            if (r.notes[(size_t)i].x_head != expect_r[i]) r_ok = false;
        }
        check(r_ok, "brick: reflect still works within group limit", got_r);

        // 分组阈值 >300ms：正好 300ms 仍留组（步长 180×300/500 = 108）；>300ms 开新组按组头映射重定位
        Chart d;
        d.play_brick = true;
        d.notes.push_back(note(6, 0, 200000));          // 组头 7 → 1000，向左
        d.notes.push_back(note(6, 300000, 200000));     // 同组（=300ms）→ 1000-108 = 892
        d.notes.push_back(note(0, 1000000, 200000));    // 新组头（间隔 700ms）1 → 0
        brick_auto_layout(d);
        check(d.notes[0].x_head == 1000 && d.notes[1].x_head == 892 && d.notes[2].x_head == 0,
              "brick: 300ms stays in group, >300ms opens new group");

        // 长条尾部按 hold 步进；x 始终夹在 0..1000
        Chart e;
        e.play_brick = true;
        e.notes.push_back(note(0, 0, 1000000));         // 组头 1 → 0；尾步长 180×2=360
        e.notes.push_back(note(0, 1000000 + 500000, 200000));   // 新组头（间隔 1.5s）→ 0
        brick_auto_layout(e);
        check(e.notes[0].x_head == 0 && e.notes[0].x_tail == 360,
              "brick: long note tail steps by hold");
        check(e.notes[1].x_head == 0, "brick: x clamped to 0..1000");
        for (const Note& n : e.notes)
            check(n.x_head >= 0 && n.x_head <= 1000 && n.x_tail >= 0 && n.x_tail <= 1000,
                  "brick: x in range");

        // 移动键按住态：注入造成的按下态不算玩家按住；物理按住与正常兜底仍生效
        check(!brick_move_key_down(false, true, true),
              "brick: injected key (moving key = A/D) does not move plate");
        check(brick_move_key_down(true, true, true),
              "brick: physical hold still moves plate while key is also injected");
        check(brick_move_key_down(false, false, true),
              "brick: async fallback still works for non-injected key");
        check(brick_move_key_down(true, false, false),
              "brick: hook hold works without async state");
        check(!brick_move_key_down(false, false, false),
              "brick: released key does not move plate");
    }

    std::printf("\n[10] 布谷传说：三向来向自动生成\n");
    {
        // 空谱：返回 0，不崩
        Chart e0;
        check(stage_auto_layout(e0) == 0 && e0.notes.empty(), "stage: empty chart returns 0");

        // 首音固定左（方向 0）；≤300ms 连续短音按纵连：整段同向、单段最多 6 音（段头 + 5）
        Chart c;
        for (int i = 0; i < 13; ++i) c.notes.push_back(note(i % 7, (int64_t)i * 100000, 100000));
        check(stage_auto_layout(c) == 13, "stage: layout returns note count");
        check(c.notes[0].view == 0, "stage: first note always left");
        bool chain1 = true, chain2 = true, chain3 = true;
        for (int i = 0; i < 6; ++i)
            if (c.notes[(size_t)i].view != 0) chain1 = false;
        for (int i = 6; i < 12; ++i)
            if (c.notes[(size_t)i].view != 1) chain2 = false;
        if (c.notes[12].view != 2) chain3 = false;
        check(chain1, "stage: 100ms chain of 6 stays on left (same direction)");
        check(chain2 && chain3, "stage: 7th note forces a new chain in a different direction");
        check(c.notes[5].merge_group == -1 && c.notes[5].lane == 5,
              "stage: layout keeps lane and does not create merge groups");
        bool lane_kept = true;
        for (int i = 0; i < 13; ++i)
            if (c.notes[(size_t)i].lane != i % 7) lane_kept = false;
        check(lane_kept, "stage: original lanes untouched");

        // 300ms 恰好仍算纵连；300.001ms 断开为新段
        Chart b;
        for (int i = 0; i < 6; ++i) b.notes.push_back(note(i, (int64_t)i * 300000, 100000));
        stage_auto_layout(b);
        bool b_same = true;
        for (int i = 0; i < 6; ++i)
            if (b.notes[(size_t)i].view != 0) b_same = false;
        check(b_same, "stage: exactly 300ms stays in the same chain");
        Chart b2;
        for (int i = 0; i < 6; ++i) b2.notes.push_back(note(i, (int64_t)i * 300001, 100000));
        stage_auto_layout(b2);
        bool b2_change = false;
        for (int i = 1; i < 6; ++i)
            if (b2.notes[(size_t)i].view != b2.notes[(size_t)i - 1].view) b2_change = true;
        check(b2_change, "stage: >300ms starts a new segment (direction may change)");

        // 散键（间隔 1s）：相邻不同向、三方向均衡（差 ≤ 1）、确定性
        Chart s;
        for (int i = 0; i < 30; ++i) s.notes.push_back(note(i % 7, (int64_t)i * 1000000, 100000));
        stage_auto_layout(s);
        bool no_repeat = true;
        for (size_t i = 1; i < s.notes.size(); ++i)
            if (s.notes[i].view == s.notes[i - 1].view) no_repeat = false;
        check(no_repeat, "stage: scatter notes never repeat the same direction twice");
        const std::vector<int> sc = view_counts(s.notes, 3);
        const int smin = *std::min_element(sc.begin(), sc.end());
        const int smax = *std::max_element(sc.begin(), sc.end());
        check(smin > 0 && smax - smin <= 1, "stage: scatter balances 3 directions",
              counts_str(sc));
        Chart s2;
        for (int i = 0; i < 30; ++i) s2.notes.push_back(note(i % 7, (int64_t)i * 1000000, 100000));
        stage_auto_layout(s2);
        bool det = true;
        for (size_t i = 0; i < s.notes.size(); ++i)
            if (s.notes[i].view != s2.notes[i].view) det = false;
        check(det, "stage: layout is deterministic");

        // 混合节奏（短连 + 长间隔 + 长音）：长音按 1 个音计，三方向均衡且全部合法
        Chart m;
        int64_t t = 0;
        for (int i = 0; i < 40; ++i) {
            m.notes.push_back(note(i % 7, t, (i % 5 == 0) ? 500000 : 100000));
            t += (i % 5 == 0) ? 900000 : ((i % 3 == 0) ? 150000 : 400000);
        }
        stage_auto_layout(m);
        bool m_ok = true;
        for (const Note& x : m.notes)
            if (x.view < 0 || x.view > 2) m_ok = false;
        check(m_ok, "stage: all views within 0..2");
        const std::vector<int> mc = view_counts(m.notes, 3);
        const int mmin = *std::min_element(mc.begin(), mc.end());
        const int mmax = *std::max_element(mc.begin(), mc.end());
        check(mmin > 0 && mmax - mmin <= 6, "stage: mixed rhythm keeps directions roughly balanced",
              counts_str(mc));

        // 长音占一个位置：长音之后紧接的音仍按 IOI 判定（长音本身只计 1 个方向）
        Chart l;
        l.notes.push_back(note(0, 0, 1000000));
        l.notes.push_back(note(1, 1100000, 100000));
        l.notes.push_back(note(2, 1200000, 100000));
        stage_auto_layout(l);
        check(l.notes[0].view == 0 && l.notes[1].view == 1 && l.notes[2].view == 1,
              "stage: long note counts once; following short notes chain by IOI");
    }

    std::printf("\n[11] 布谷传说：提前 / 迟到档位（PERFECT / GREAT / GOOD / MISS）\n");
    {
        // offset = 切盾时刻 − at（负 = 提前，正 = 迟到）；0=PERFECT 1=GREAT 2=GOOD 3=MISS
        // 普通档 ±45 / ±85 / ±135ms；简单档 ±90 / ±160 / ±240ms；提前超窗夹 GOOD，迟到超窗 MISS。
        const int64_t np = 45000, ng = 85000, nd = 135000;
        check(stage_grade_from_offset(0, np, ng, nd) == 0, "stage grade: on-time is PERFECT");
        check(stage_grade_from_offset(-np, np, ng, nd) == 0, "stage grade: early perfect boundary is PERFECT");
        check(stage_grade_from_offset(np, np, ng, nd) == 0, "stage grade: late perfect boundary is PERFECT");
        check(stage_grade_from_offset(-(np + 1), np, ng, nd) == 1, "stage grade: just early past perfect is GREAT");
        check(stage_grade_from_offset(np + 1, np, ng, nd) == 1, "stage grade: just late past perfect is GREAT");
        check(stage_grade_from_offset(-ng, np, ng, nd) == 1, "stage grade: early great boundary is GREAT");
        check(stage_grade_from_offset(ng, np, ng, nd) == 1, "stage grade: late great boundary is GREAT");
        check(stage_grade_from_offset(-(ng + 1), np, ng, nd) == 2, "stage grade: just early past great is GOOD");
        check(stage_grade_from_offset(ng + 1, np, ng, nd) == 2, "stage grade: just late past great is GOOD");
        check(stage_grade_from_offset(-nd, np, ng, nd) == 2, "stage grade: early good boundary is GOOD");
        check(stage_grade_from_offset(nd, np, ng, nd) == 2, "stage grade: late good boundary is GOOD");
        check(stage_grade_from_offset(nd + 1, np, ng, nd) == 3, "stage grade: late past good is MISS");
        check(stage_grade_from_offset(-(nd + 1), np, ng, nd) == 2,
              "stage grade: early past good stays GOOD (early never MISS)");

        const int64_t ep = 90000, eg = 160000, ed = 240000;
        check(stage_grade_from_offset(-ep, ep, eg, ed) == 0 && stage_grade_from_offset(ep, ep, eg, ed) == 0,
              "stage grade easy: perfect boundaries");
        check(stage_grade_from_offset(-eg, ep, eg, ed) == 1 && stage_grade_from_offset(eg, ep, eg, ed) == 1,
              "stage grade easy: great boundaries");
        check(stage_grade_from_offset(-ed, ep, eg, ed) == 2 && stage_grade_from_offset(ed, ep, eg, ed) == 2,
              "stage grade easy: good boundaries");
        check(stage_grade_from_offset(ed + 1, ep, eg, ed) == 3, "stage grade easy: late past good is MISS");
        check(stage_grade_from_offset(-(ed + 1), ep, eg, ed) == 2,
              "stage grade easy: early past good stays GOOD");
    }

    std::printf("\n[11b] 布谷传说：长音提前切走余量（按判定难度）\n");
    {
        // 普通：miss_cap=200ms, pct=40%, great=70ms；简单：cap=300ms, pct=55%, great=140ms
        const int64_t cN = 200000, gN = 70000, cE = 300000, gE = 140000;
        const int pN = 40, pE = 55;
        const int64_t hold = 1000000;
        check(stage_hold_release_grade(0, 300000, hold, cN, pN, gN) == 3,
              "hold margin: beyond cap (normal) is MISS");
        check(stage_hold_release_grade(0, 200000, hold, cN, pN, gN) == 1,
              "hold margin: at miss cap boundary is still GREAT (not MISS)");
        check(stage_hold_release_grade(0, 100000, hold, cN, pN, gN) == 1,
              "hold margin: > great margin downgrades PERFECT to GREAT");
        check(stage_hold_release_grade(0, 50000, hold, cN, pN, gN) == 0,
              "hold margin: within great margin keeps PERFECT");
        check(stage_hold_release_grade(2, 100000, hold, cN, pN, gN) == 2,
              "hold margin: early release never upgrades GOOD head grade");
        check(stage_hold_release_grade(1, -5000, hold, cN, pN, gN) == 1,
              "hold margin: switching at/after end keeps head grade");
        // 短长音：hold×pct% 小于硬顶时取百分比
        check(stage_hold_release_grade(0, 150000, 300000, cN, pN, gN) == 3,
              "hold margin: short hold uses pct cap (40% of 300ms = 120ms)");
        // 简单档更宽
        check(stage_hold_release_grade(0, 300001, hold, cE, pE, gE) == 3,
              "hold margin easy: beyond cap is MISS");
        check(stage_hold_release_grade(0, 200000, hold, cE, pE, gE) == 1,
              "hold margin easy: > great margin downgrades to GREAT");
        check(stage_hold_release_grade(0, 100000, hold, cE, pE, gE) == 0,
              "hold margin easy: within great margin keeps head grade");
    }

    std::printf("\n[12] 布谷传说：固定速度与判定线几何\n");
    {
        // 默认设计布局（554×780、流速 1.0s）：7k/NK 下落速度 = (640 − 10) / 1.0s = 630 px/s；
        // 挡位→图标边缘总长 89.42px；普通 ±45/85/135ms，简单 ±90/160/240ms。
        const double total = 89.42;
        const double speed = 630.0 / 1e6;   // px/us
        const int64_t gN = 135000, gE = 240000;
        const int64_t pN = 45000, rN = 85000, pE = 90000, rE = 160000;

        // 判定线位置 = 固定速度 × 滞后时刻，三侧同速、与难度窗口无关
        const double lp = judge_mark_len_px(speed, pN, total);
        const double lg = judge_mark_len_px(speed, rN, total);
        const double ld = judge_mark_len_px(speed, gN, total);
        check(std::fabs(lp - 28.35) < 0.01, "stage geom: normal perfect line ~28.35px");
        check(std::fabs(lg - 53.55) < 0.01, "stage geom: normal great line ~53.55px");
        check(std::fabs(ld - 85.05) < 0.01, "stage geom: normal good line ~85.05px (fits)");
        check(std::fabs((lg - lp) / (double)(rN - pN) - speed) < 1e-12 &&
                  std::fabs((ld - lg) / (double)(gN - rN) - speed) < 1e-12,
              "stage geom: all bands share the fixed falling speed");

        // 简单档：速度不变，只因窗口更长而判定线更靠内；超出总长的部分夹到图标边缘
        const double lpE = judge_mark_len_px(speed, pE, total);
        const double lgE = judge_mark_len_px(speed, rE, total);
        const double ldE = judge_mark_len_px(speed, gE, total);
        check(std::fabs(lpE - 56.7) < 0.01, "stage geom: easy perfect line ~56.7px");
        check(std::fabs(lgE - total) < 1e-9 && std::fabs(ldE - total) < 1e-9,
              "stage geom: easy great/good lines clamp to total (window longer than transit)");

        // 挡位→图标边缘匀速行程：时长 = total / speed（与判定窗口无关）
        const int64_t transit = stage_transit_us(speed, total);
        check(transit == 141937, "stage geom: gate->icon transit ~141.9ms at 1.0s/630px/s");
        check(stage_transit_us(speed * 2.0, total) == transit / 2 ||
                  stage_transit_us(speed * 2.0, total) == transit / 2 + 1,
              "stage geom: transit halves when speed doubles");
        check(ld / (double)gN == speed, "stage geom: band speed independent of good window");

        // 慢流速（5.0s → 126px/s）：判定带很短，MISS 后仍按同速滑到图标
        const double slow = 126.0 / 1e6;
        check(std::fabs(judge_mark_len_px(slow, gN, total) - 17.01) < 0.01,
              "stage geom: slow speed gives short normal band ~17px");
        check(stage_transit_us(slow, total) == 709683,
              "stage geom: slow transit ~709.7ms (window shorter than transit)");

        // 非法 / 零输入不产生负长度或除零
        check(judge_mark_len_px(0.0, gN, total) == 0.0 &&
                  judge_mark_len_px(speed, 0, total) == 0.0 &&
                  judge_mark_len_px(speed, gN, 0.0) == 0.0 &&
                  stage_transit_us(speed, 0.0) == 0 &&
                  stage_transit_us(0.0, total) == 0,
              "stage geom: invalid inputs return zero");

        // 对齐状态图标下移：cy = 面板顶 + 面板半宽 → 上方与左右入口→挡位距离相等
        {
            const float pt = 25.0f, pb = 690.0f, pl = 0.0f, pr = 1000.0f;
            const float ir = 55.0f, pad = 8.0f;
            const float cy = stage_icon_cy_aligned(pt, pb, pl, pr, ir, pad);
            check(std::fabs(cy - 525.0f) < 1e-4f, "stage align: icon cy = panel_t + panel_w/2 (525)");
            check(cy > (pt + pb) * 0.5f, "stage align: icon moves down from geometric center");
            const float gate_d = 140.0f, inset = 25.0f;
            const float side = (pr - pl) * 0.5f - gate_d - inset;
            const float top = (cy - pt) - gate_d - inset;
            check(std::fabs(side - top) < 1e-3f, "stage align: top approach distance equals left/right");
            // 面板过宽扁放不下时夹到底部允许位置（图标下缘留 icon_r + pad）
            check(std::fabs(stage_icon_cy_aligned(pt, pb, pl, 1600.0f, ir, pad) - (pb - ir - pad)) < 1e-4f,
                  "stage align: clamp to bottom when panel too wide");
            // 未对齐横向设计窗口（780×554）同样走本函数：图标下移到 y=390，三侧距离一致
            const float ucy = stage_icon_cy_aligned(0.0f, 554.0f, 0.0f, 780.0f, 32.0f, 8.0f);
            check(std::fabs(ucy - 390.0f) < 1e-4f, "stage unaligned landscape: icon cy = 390");
            check(ucy > 277.0f, "stage unaligned landscape: icon moves down from window center");
            const float ugate = 89.64f, uins = 25.16f;
            check(std::fabs((780.0f * 0.5f - ugate - uins) - (ucy - ugate - uins)) < 1e-3f,
                  "stage unaligned landscape: top approach equals left/right");
            // 窄高面板也不越过上边界
            check(stage_icon_cy_aligned(0.0f, 900.0f, 0.0f, 50.0f, 40.0f, 0.0f) == 40.0f,
                  "stage align: clamp to top bound for narrow tall panel");
        }
    }

    std::printf("\n[13] 通用判定矩形：色带长度 / 宽度（所有模式共用固定速度口径）\n");
    {
        const double speed = 630.0 / 1e6;   // 默认设计布局 1.0s 流速（px/us）
        const int64_t pN = 45000, gN = 85000, dN = 135000;
        const int64_t pE = 90000, gE = 160000, dE = 240000;

        // 色带边界 = 固定速度 × 窗口时刻（与布谷传说同一函数）
        const JudgeBandLen big = judge_band_len(speed, pN, gN, dN, 630.0);
        check(std::fabs(big.perfect - 28.35) < 0.01 && std::fabs(big.great - 53.55) < 0.01 &&
                  std::fabs(big.good - 85.05) < 0.01,
              "judge band: normal windows map to 28.35 / 53.55 / 85.05px at 1.0s speed");

        // 夹到该侧可用行程（与舞台夹到 rect_len / flight_dist 同一规则）
        const JudgeBandLen late = judge_band_len(speed, pN, gN, dN, 138.0);
        check(std::fabs(late.perfect - 28.35) < 0.01 && std::fabs(late.great - 53.55) < 0.01 &&
                  std::fabs(late.good - 85.05) < 0.01,
              "judge band: normal fits default vertical late travel (138px) without clamping");
        const JudgeBandLen easy = judge_band_len(speed, pE, gE, dE, 138.0);
        check(std::fabs(easy.perfect - 56.7) < 0.01 && std::fabs(easy.great - 100.8) < 0.01 &&
                  std::fabs(easy.good - 138.0) < 1e-6,
              "judge band: easy good clamps to late travel 138px, perfect/great intact");
        const JudgeBandLen easy_full = judge_band_len(speed, pE, gE, dE, 630.0);
        check(std::fabs(easy_full.good - 151.2) < 0.01,
              "judge band: easy good is 151.2px when travel is sufficient");

        // 横向未对齐：迟到侧到面板左缘 60px（key_x=60、panel_l=0）
        const JudgeBandLen hlate = judge_band_len(speed, pN, gN, dN, 60.0);
        check(std::fabs(hlate.perfect - 28.35) < 0.01 && std::fabs(hlate.great - 53.55) < 0.01 &&
                  std::fabs(hlate.good - 60.0) < 1e-6,
              "judge band: horizontal late side clamps good to 60px, perfect/great intact");

        // 布谷接盘：good 85.05px 在默认 92px 行程内，GOOD 外留 MISS 段
        check(std::fabs(judge_mark_len_px(speed, dN, 92.0) - 85.05) < 0.01,
              "judge band: brick good window 85.05px fits 92px late travel");

        // 非法 / 零输入不产生负长度或除零
        const JudgeBandLen z = judge_band_len(0.0, pN, gN, dN, 100.0);
        check(z.perfect == 0.0 && z.great == 0.0 && z.good == 0.0,
              "judge band: zero speed gives zero lengths");
        const JudgeBandLen zc = judge_band_len(speed, pN, gN, dN, 0.0);
        check(zc.perfect == 0.0 && zc.great == 0.0 && zc.good == 0.0,
              "judge band: zero cap gives zero lengths");
        check(judge_mark_len_px(speed, -1000, 100.0) == 0.0 &&
                  judge_mark_len_px(speed, 0, 100.0) == 0.0,
              "judge band: non-positive window gives zero");

        // 判定矩形宽度 = 按键直径（2×key_r），夹到轨距 − 2，下限 4
        check(std::fabs(judge_rect_width(32.0f, 74.0f) - 64.0f) < 1e-4f,
              "judge width: design key diameter 64px fits 74px lane gap");
        check(std::fabs(judge_rect_width(53.0f, 74.0f) - 72.0f) < 1e-4f,
              "judge width: clamped to lane gap - 2 when key is oversized");
        check(std::fabs(judge_rect_width(20.0f, 44.0f) - 40.0f) < 1e-4f,
              "judge width: smaller aligned key shrinks rectangle");
        check(std::fabs(judge_rect_width(1.0f, 44.0f) - 4.0f) < 1e-4f,
              "judge width: lower bound is 4px");
    }

    return finish();
}

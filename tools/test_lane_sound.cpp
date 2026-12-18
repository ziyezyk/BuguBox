// test_lane_sound.cpp —— 跟弹层未对齐独立打谱的按键 MIDI 发声自检
// 构建：build-test.bat。纯逻辑 + 状态机；有系统 MIDI 合成器时真实打开设备验证。
#include <cstdio>
#include <string>

#include "lane_sound.h"

using namespace xg;

static int g_fail = 0;
static void check(bool ok, const char* what, const std::string& detail = std::string()) {
    if (ok) std::printf("  PASS  %s\n", what);
    else { std::printf("  FAIL  %s  %s\n", what, detail.c_str()); ++g_fail; }
}

int main() {
    std::printf("[1] key index -> GM pitch\n");
    {
        const int want[7] = {60, 62, 64, 65, 67, 69, 71};
        bool ok = true;
        for (int i = 0; i < 7; ++i) if (lane_sound_pitch(i) != want[i]) ok = false;
        check(ok, "key 0..6 -> MIDI 60 62 64 65 67 69 71 (C4..B4 white keys)");
        check(lane_sound_pitch(-1) == -1 && lane_sound_pitch(7) == -1, "invalid key -> -1");
    }

    std::printf("[1b] folded chart press -> original lane pitch\n");
    {
        // 2 键折叠谱：显示轨 1 的物理键是 F（7 键下标 3，fa / MIDI 65）。
        // 命中该轨上原始音级为 6（下标 5，la / MIDI 69）的音符时，发声必须是原始音级 5。
        const unsigned hit = lane_sound_press_mask(1u << 5, 3);
        check(hit == (1u << 5), "folded hit original lane 6 -> mask bit5, not physical key F",
              "mask=" + std::to_string(hit));
        check(lane_sound_pitch(5) == 69 && lane_sound_pitch(3) == 65,
              "original lane 5 sounds MIDI 69 (la), different from physical key F's 65");
        // 命中同刻多音 / 和弦：保留全部命中原音级位
        check(lane_sound_press_mask((1u << 1) | (1u << 4), 3) == ((1u << 1) | (1u << 4)),
              "multi-lane hit keeps all original lane bits");
        // 空按回退到玩家物理键位置，保持独立打谱按键反馈
        check(lane_sound_press_mask(0, 3) == (1u << 3), "empty press falls back to physical key bit");
        check(lane_sound_press_mask(0, -1) == 0 && lane_sound_press_mask(0, 7) == 0,
              "empty press with invalid physical key -> 0");
        check(lane_sound_press_mask(0xFFFFFFFFu, 2) == 0x7Fu,
              "out-of-range hit bits masked to 0..6");
        // 非折叠谱：显示轨 = 原始音级 = 物理键，行为不变
        check(lane_sound_press_mask(1u << 4, 4) == (1u << 4),
              "unfolded hit lane 4 -> same as physical key bit");
    }

    std::printf("[2] sound condition: only unaligned standalone play may sound\n");
    {
        check(lane_sound_enabled(false, false, false, false),
              "unaligned (recognition failed) standalone play -> sound on");
        check(!lane_sound_enabled(true, false, false, false),
              "aligned (recognition succeeded) -> must stay silent (game has sound)");
        bool any = false;
        for (int m = 0; m < 2; ++m)
            for (int d = 0; d < 2; ++d)
                for (int a = 0; a < 2; ++a)
                    if (lane_sound_enabled(true, m != 0, d != 0, a != 0)) any = true;
        check(!any, "aligned: every manual/demo/auto-play combo stays silent");
        check(!lane_sound_enabled(false, true, false, false), "manual-align mode silent");
        check(!lane_sound_enabled(false, false, true, false), "demo mode silent");
        check(!lane_sound_enabled(false, false, false, true),
              "auto-play silent (injects keys to game which makes sound)");
    }

    std::printf("[3] LaneSound state machine / MIDI device\n");
    {
        LaneSound s;
        check(!s.ready() && !s.sounding(0) && s.sounding_mask() == 0,
              "initial: no device, nothing sounding");
        s.note_off(0);
        s.note_off(-1);
        s.note_off(99);
        check(s.sounding_mask() == 0, "note_off on idle / invalid key is a no-op");
        s.note_on(-5);
        s.note_on(7);
        check(s.sounding_mask() == 0 && !s.ready(), "note_on out-of-range ignored (no device open)");
        s.all_off();
        check(s.sounding_mask() == 0, "all_off on idle is a no-op");

        const bool ok = s.open();
        if (!ok) {
            check(s.last_error() != 0, "no MIDI device: reports MMRESULT error",
                  "err=" + std::to_string(s.last_error()));
            s.note_on(0);
            check(!s.sounding(0), "no MIDI device: note_on does not mark sounding");
            check(!s.open(), "no MIDI device: open failure cached (no retry each key)");
            check(s.ready() == false, "no MIDI device: ready() stays false");
        } else {
            check(s.ready() && s.last_error() == 0, "midiOut opened (MIDI_MAPPER)");
            s.note_on(3);
            check(s.sounding(3) && s.sounding_mask() == (1u << 3), "note_on key 3 -> sounding");
            s.note_on(3);
            check(s.sounding_mask() == (1u << 3), "duplicate note_on same key not stacked");
            s.note_on(0);
            check(s.sounding_mask() == ((1u << 3) | 1u), "second key adds to sounding mask");
            s.note_off(3);
            check(!s.sounding(3) && s.sounding(0), "note_off clears only that key");
            s.note_off(3);
            check(s.sounding_mask() == 1u, "repeated note_off same key is a no-op");
            s.all_off();
            check(s.sounding_mask() == 0, "all_off clears all sounding keys");
            s.note_on(6);
            check(s.sounding(6), "note_on after all_off works");
            s.all_off();
            check(s.sounding_mask() == 0, "all_off clears newly pressed key");
            s.set_mask((1u << 5) | (1u << 2));
            check(s.sounding(5) && s.sounding(2) && s.sounding_mask() == ((1u << 5) | (1u << 2)),
                  "set_mask turns on new bits (original-lane chord / unit step)");
            s.set_mask(1u << 2);
            check(!s.sounding(5) && s.sounding(2), "set_mask diff turns off removed bit only");
            s.set_mask(1u << 2);
            check(s.sounding_mask() == (1u << 2), "set_mask same set is a no-op");
            s.set_mask(0);
            check(s.sounding_mask() == 0, "set_mask(0) releases all");
            s.set_mask(0xFFFFFFFFu);
            check(s.sounding_mask() == 0x7Fu, "set_mask masks out-of-range bits to 0..6");
            s.set_mask(0);
            s.note_on(2);
            s.close();
            check(!s.ready() && s.sounding_mask() == 0, "close releases device and clears state");
            const bool again = s.open();
            check(again && s.ready(), "reopen after close works");
            s.note_on(1);
            check(s.sounding(1), "note_on after reopen");
            // 析构自动 all_off + 关闭（留卡音会被后一用例的 open 检测出来）
        }
    }

    std::printf("\n%s (%d failures)\n", g_fail == 0 ? "ALL PASS" : "FAILED", g_fail);
    return g_fail == 0 ? 0 : 1;
}

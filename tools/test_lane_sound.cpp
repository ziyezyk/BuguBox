// test_lane_sound.cpp —— 跟弹层未对齐独立打谱的按键采样发声自检
// 构建：build-test.bat。纯逻辑 + 状态机；有音频输出设备时真实打开 waveOut 验证。
#include <cmath>
#include <cstdio>
#include <string>

#include "instrument_sample.h"
#include "lane_sound.h"
#include "sample_mixer.h"
#include "test_common.h"

using namespace testutil;

using namespace xg;

int main() {
    std::printf("[1] key index -> game recorder sample pitch\n");
    {
        // 采样 recorder.wav 按 7 个音排列：C5 D5 E5 F5 G5 A5 B5（MIDI 72..83）
        const int want[7] = {72, 74, 76, 77, 79, 81, 83};
        bool ok = true;
        for (int i = 0; i < 7; ++i) if (lane_sound_pitch(i) != want[i]) ok = false;
        check(ok, "key 0..6 -> C5..B5 (MIDI 72 74 76 77 79 81 83) matching recorder.wav slots");
        check(lane_sound_pitch(-1) == -1 && lane_sound_pitch(7) == -1, "invalid key -> -1");
    }

    std::printf("[1b] folded chart press -> original lane pitch\n");
    {
        // 2 键折叠谱：显示轨 1 的物理键是 F（7 键下标 3，fa / MIDI 77）。
        // 命中该轨上原始音级为 6（下标 5，la / MIDI 81）的音符时，发声必须是原始音级 5。
        const unsigned hit = lane_sound_press_mask(1u << 5, 3);
        check(hit == (1u << 5), "folded hit original lane 6 -> mask bit5, not physical key F",
              "mask=" + std::to_string(hit));
        check(lane_sound_pitch(5) == 81 && lane_sound_pitch(3) == 77,
              "original lane 5 sounds sample slot 5 (A5), different from physical key F's F5");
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

    std::printf("[1c] sample mixer guards non-positive fade frame counts\n");
    {
        SampleVoice v;
        SampleTail t;
        v.active = true; v.cursor = 40; v.gain = 0.8;
        sample_voice_retrigger(v, t, 0);
        check(t.active && std::isfinite(t.step) && t.step > 0.0,
              "retrigger with tail_frames=0 yields finite positive fade step",
              "step=" + std::to_string(t.step));
        sample_voice_cut(v, t, -5);
        check(t.active && std::isfinite(t.step) && t.step > 0.0,
              "cut with negative tail_frames yields finite positive fade step");
        SampleVoice v2;
        v2.active = true; v2.gain = 0.6;
        sample_voice_release(v2, 0);
        check(v2.releasing && std::isfinite(v2.release_step) && v2.release_step > 0.0,
              "release with release_frames=0 yields finite positive fade step");
    }

    std::printf("[2] sound condition: only unaligned standalone play may sound\n");
    {
        check(lane_sound_enabled(false, false, false),
              "unaligned (recognition failed) standalone play -> sound on");
        check(!lane_sound_enabled(true, false, false),
              "aligned (recognition succeeded) -> must stay silent (game has sound)");
        bool any = false;
        for (int m = 0; m < 2; ++m)
            for (int d = 0; d < 2; ++d)
                if (lane_sound_enabled(true, m != 0, d != 0)) any = true;
        check(!any, "aligned: every manual/demo combo stays silent");
        check(!lane_sound_enabled(false, true, false), "manual-align mode silent");
        check(!lane_sound_enabled(false, false, true), "demo mode silent");
        check(lane_sound_enabled(false, false, false),
              "unaligned auto-play uses overlay samples too (not aligned -> sound on)");
    }

    std::printf("[3] LaneSound state machine / sample waveOut device\n");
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
            check(s.last_error() != 0, "no audio device / sample missing: reports error",
                  "err=" + std::to_string(s.last_error()));
            s.note_on(0);
            check(!s.sounding(0), "open failure: note_on does not mark sounding");
            s.retrigger(0);
            check(!s.sounding(0), "open failure: retrigger does not mark sounding");
            check(!s.open(), "open failure cached (no retry each key)");
            check(s.ready() == false, "open failure: ready() stays false");
        } else {
            check(s.ready() && s.last_error() == 0, "waveOut opened & recorder sample loaded");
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
            s.retrigger(2);
            check(s.sounding(2) && s.sounding_mask() == (1u << 2),
                  "retrigger sounding key keeps it sounding (note-off + note-on re-attack)");
            s.retrigger(4);
            check(s.sounding(4) && s.sounding_mask() == ((1u << 2) | (1u << 4)),
                  "retrigger silent key starts it");
            s.retrigger(-1);
            s.retrigger(7);
            check(s.sounding_mask() == ((1u << 2) | (1u << 4)),
                  "retrigger invalid key is a no-op");
            s.set_mask(1u << 2);
            // 合并长按 1-1-1：连续同音级成员掩码不变，retrigger 仍保持该位发声
            s.retrigger(2);
            s.retrigger(2);
            check(s.sounding(2) && s.sounding_mask() == (1u << 2),
                  "1-1-1 same-lane consecutive members re-attack without losing state");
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


    std::printf("[4] guitar instrument: samples, state machine & switching\n");
    {
        check(sample_pcm(Instrument::Recorder) != nullptr, "recorder sample present");
        check(sample_pcm(Instrument::Guitar) != nullptr, "guitar sample present");
        check(sample_note_frames(Instrument::Guitar) == 67200 &&
                  sample_release_frames(Instrument::Guitar) == 360 &&
                  sample_tail_frames(Instrument::Guitar) == 360,
              "guitar: 2.8s slot (67200), 15ms cut/tail (360)");
        check(sample_spec(Instrument::Guitar).loop == false &&
                  sample_spec(Instrument::Recorder).loop == true,
              "guitar no loop, recorder loops while held");

        LaneSound g;
        check(g.instrument() == Instrument::Recorder, "default instrument recorder");
        g.set_instrument(Instrument::Guitar);
        check(g.instrument() == Instrument::Guitar, "set_instrument switches to guitar");
        const bool ok = g.open();
        if (ok) {
            check(g.ready(), "guitar waveOut opened & guitar sample loaded");
            g.note_on(0);
            check(g.sounding(0) && g.sounding_mask() == 1u, "guitar note_on marks sounding");
            g.note_off(0);
            check(!g.sounding(0) && g.sounding_mask() == 0,
                  "guitar note_off clears held state (tail rings naturally)");
            g.note_on(0);
            g.note_on(0);
            check(g.sounding_mask() == 1u, "duplicate guitar note_on not stacked");
            g.retrigger(0);
            check(g.sounding_mask() == 1u, "guitar retrigger keeps mask");
            g.set_mask((1u << 1) | (1u << 2));
            check(g.sounding_mask() == ((1u << 1) | (1u << 2)),
                  "guitar set_mask turns on chord lanes");
            g.all_off();
            check(g.sounding_mask() == 0, "guitar all_off clears");
            g.set_instrument(Instrument::Recorder);
            check(g.instrument() == Instrument::Recorder && g.sounding_mask() == 0,
                  "switch back to recorder clears state");
            g.note_on(3);
            check(g.sounding(3), "recorder note_on after switch");
            g.note_off(3);
            check(!g.sounding(3), "recorder note_off after switch");
            g.close();
        } else {
            check(g.last_error() != 0, "guitar open failure reports error",
                  std::to_string(g.last_error()));
        }
    }

    std::printf("[5] single-voice preemption (位对齐弹奏：后按抢占，旧声 10-15ms 淡出)\n");
    {
        LaneSound s;
        check(s.active_voice_count() == 0, "initial active voice count 0");
        const bool ok = s.open();
        if (ok) {
            s.note_on(0);
            check(s.active_voice_count() == 1, "first key -> 1 active voice");
            s.note_on(3);
            // mask 仍记录按住态（松开时按原逻辑清除），但旧键声部已经转为快速淡出
            check(s.sounding(0) && s.sounding(3) && s.sounding_mask() == ((1u << 0) | (1u << 3)),
                  "second key keeps held mask for both");
            check(s.active_voice_count() == 1,
                  "second key preempts first: only 1 sustaining voice",
                  "active=" + std::to_string(s.active_voice_count()));
            s.note_off(0);
            check(s.sounding_mask() == (1u << 3) && s.active_voice_count() == 1,
                  "releasing preempted key leaves new key sounding");
            s.note_off(3);
            check(s.sounding_mask() == 0, "release new key clears mask");

            // 同一批新增（折叠同刻 / 和弦）同时起音，不互相抢占
            s.set_mask((1u << 1) | (1u << 4));
            check(s.active_voice_count() == 2,
                  "same-batch set_mask starts chord together without self-preemption",
                  "active=" + std::to_string(s.active_voice_count()));
            // 下一次单键起音抢占整个和弦
            s.set_mask((1u << 1) | (1u << 4) | (1u << 5));
            check(s.active_voice_count() == 1,
                  "next single new key preempts the held chord",
                  "active=" + std::to_string(s.active_voice_count()));
            // 重触发（同键 / 叠按）也只保留本批
            s.retrigger(5);
            check(s.active_voice_count() == 1 && s.sounding(5), "retrigger keeps single voice");
            s.retrigger_mask((1u << 2) | (1u << 6));
            check(s.active_voice_count() == 2 && s.sounding(2) && s.sounding(6),
                  "retrigger_mask batch starts together and preempts others",
                  "active=" + std::to_string(s.active_voice_count()));
            s.set_mask(1u << 6);
            check(s.active_voice_count() == 1 && s.sounding_mask() == (1u << 6),
                  "dropping one chord bit releases/preempts it");
            s.set_mask(0);
            check(s.active_voice_count() == 0 && s.sounding_mask() == 0,
                  "set_mask(0) releases all voices");

            // 松开最新键后，之前被抢占但仍按住的键不会自动恢复发声
            s.note_on(0);
            s.note_on(2);
            s.note_off(2);
            check(!s.sounding(2) && s.sounding(0) && s.active_voice_count() == 0,
                  "preempted held key does not resume sounding after newest released",
                  "active=" + std::to_string(s.active_voice_count()));
            s.note_off(0);
            s.all_off();

            // 吉他：松键不截断，但新键起音会抢占旧拨弦（15ms 淡出）
            s.set_instrument(Instrument::Guitar);
            s.note_on(1);
            s.note_off(1);
            check(s.active_voice_count() == 1, "guitar release keeps natural ring (still active)");
            s.note_on(4);
            check(s.active_voice_count() == 1,
                  "guitar next key preempts ringing previous chord",
                  "active=" + std::to_string(s.active_voice_count()));
            s.all_off();
            s.close();
        } else {
            check(s.last_error() != 0, "no audio device: preemption test skipped with error code",
                  std::to_string(s.last_error()));
        }
    }

    return finish();
}

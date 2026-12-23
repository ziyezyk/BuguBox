// test_preview_audio.cpp —— 预览播放音频自检（采样音高映射 / 采样播放器 / waveOut 流式输出）
//
// 构建：build-test.bat。数据与播放器段不依赖声卡（读取 res/recorder.wav）；
// 设备段在本机有音频输出设备时启动真实 waveOut 流并确认已消耗采样。
#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "instrument_sample.h"
#include "preview_audio.h"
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

static double rms(const std::vector<int16_t>& pcm, size_t from, size_t to) {
    if (to > pcm.size()) to = pcm.size();
    if (from >= to) return 0.0;
    double sum = 0.0;
    for (size_t i = from; i < to; ++i) {
        const double v = pcm[i];
        sum += v * v;
    }
    return std::sqrt(sum / (double)(to - from));
}

static int peak(const std::vector<int16_t>& pcm, size_t from, size_t to) {
    if (to > pcm.size()) to = pcm.size();
    int p = 0;
    for (size_t i = from; i < to; ++i) {
        const int v = pcm[i] < 0 ? -(int)pcm[i] : (int)pcm[i];
        if (v > p) p = v;
    }
    return p;
}

// 单频幅度（加 Hann 窗，减少泄漏）
static double tone_amp(const std::vector<int16_t>& pcm, size_t from, size_t to, double hz) {
    if (to > pcm.size()) to = pcm.size();
    double re = 0.0, im = 0.0;
    const double n = (double)(to - from);
    for (size_t i = from; i < to; ++i) {
        const double w = 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * (double)(i - from) / n);
        const double x = (double)pcm[i] * w;
        const double ph = 2.0 * 3.14159265358979323846 * hz * (double)(i - from) / (double)kPreviewSampleRate;
        re += x * std::cos(ph);
        im += x * std::sin(ph);
    }
    return 2.0 * std::sqrt(re * re + im * im) / n;
}

static std::vector<PreviewAudioNote> one_note(int lane, int64_t start_us, int64_t end_us) {
    PreviewAudioNote n;
    n.lane = lane;
    n.start_us = start_us;
    n.end_us = end_us;
    return {n};
}

int main() {
    std::printf("[1] lane pitches & chart -> notes\n");
    {
        const int midi[7] = {72, 74, 76, 77, 79, 81, 83};
        bool ok = true;
        for (int i = 0; i < 7; ++i) {
            const double want = 440.0 * std::pow(2.0, (midi[i] - 69) / 12.0);
            if (std::fabs(preview_lane_freq(i) - want) > 0.05) ok = false;
        }
        check(ok, "lane 0..6 = C5 D5 E5 F5 G5 A5 B5 (MIDI 72/74/76/77/79/81/83, sample slots)");
        check(preview_lane_freq(-1) == 0.0 && preview_lane_freq(7) == 0.0, "invalid lane -> 0 Hz");

        Chart c;
        c.lead_us = 2000000;
        c.notes.push_back({6, 250000, 120000});
        c.notes.push_back({0, 0, 280000});
        c.notes.push_back({9, 100000, 100000});
        const std::vector<PreviewAudioNote> ns = preview_audio_notes(c);
        check(ns.size() == 2, "invalid lane skipped", std::to_string(ns.size()));
        check(ns.size() == 2 && ns[0].lane == 0 && ns[0].start_us == 2000000 &&
                  ns[0].end_us == 2280000, "lead + at / hold -> start / end");
        check(ns.size() == 2 && ns[1].lane == 6 && ns[1].start_us == 2250000 &&
                  ns[1].end_us == 2370000, "sorted by start, lane 6 timing");

        Chart short_lead;
        short_lead.lead_us = 0;
        short_lead.notes.push_back({0, 0, 280000});
        const std::vector<PreviewAudioNote> sn = preview_audio_notes(short_lead);
        check(sn.size() == 1 && sn[0].start_us == 2000000,
              "short lead clamped to 2000ms in preview",
              sn.empty() ? "empty" : std::to_string(sn[0].start_us));
    }

    std::printf("[2] sample player: silence, onset timing, release fade\n");
    {
        // 0.01s 开始，持续 0.01s：24kHz 下帧 240..480，松开淡出 80ms（1920 帧）
        PreviewSynth s(one_note(0, 10000, 20000));
        std::vector<int16_t> pcm(3000, 0);
        s.render(pcm.data(), (int)pcm.size());
        bool pre_silent = true;
        for (int i = 0; i < 240; ++i) if (pcm[i] != 0) pre_silent = false;
        check(pre_silent, "silent before note-on (lead / lead-in)");
        int first = -1;
        for (int i = 240; i < 300; ++i) if (pcm[i] != 0) { first = i; break; }
        check(first >= 240 && first <= 250, "onset within 10 samples of event frame",
              "first=" + std::to_string(first));
        check(s.total_frames() == 480, "total_frames = last note-off", std::to_string(s.total_frames()));
        check(peak(pcm, 250, 470) > 1000, "audible sample during hold");
        check(peak(pcm, 480, 580) > 0, "has release tail after note-off");
        const int tail_end = 480 + 1920 + 10;
        check(rms(pcm, (size_t)tail_end, pcm.size()) == 0.0, "silent after 80ms release fade");

        PreviewSynth f1(one_note(0, 0, 1000000));
        PreviewSynth f2(one_note(0, 0, 1000000));
        std::vector<int16_t> fa(240, 0), fb(240, 1);
        f1.render(fa.data(), (int)fa.size());
        f2.render_fade(fb.data(), (int)fb.size());
        check(fb.back() == 0, "stop fade ends at zero sample");
        bool faded = true;
        for (size_t i = 0; i < fb.size(); ++i) {
            const int a = fa[i] < 0 ? -(int)fa[i] : (int)fa[i];
            const int b = fb[i] < 0 ? -(int)fb[i] : (int)fb[i];
            if (b > a) { faded = false; break; }
        }
        check(faded && rms(fb, 0, fb.size()) < rms(fa, 0, fa.size()) * 0.75,
              "stop fade attenuates smoothly (no abrupt cut)",
              "before=" + std::to_string(rms(fa, 0, fa.size())) +
                  " fade=" + std::to_string(rms(fb, 0, fb.size())));
    }

    std::printf("[3] sample timbre & pitch\n");
    {
        PreviewSynth s(one_note(0, 0, 600000));
        std::vector<int16_t> pcm(12000, 0);   // 0.5s
        s.render(pcm.data(), (int)pcm.size());
        const double a_c5 = tone_amp(pcm, 1000, 9000, preview_lane_freq(0));
        const double a_300 = tone_amp(pcm, 1000, 9000, 300.0);
        check(a_c5 > 500.0 && a_c5 > a_300 * 4.0, "energy at lane pitch dominates",
              "c5=" + std::to_string(a_c5) + " 300hz=" + std::to_string(a_300));
        check(peak(pcm, 0, pcm.size()) < 32767, "single note does not clip",
              "peak=" + std::to_string(peak(pcm, 0, pcm.size())));

        PreviewSynth s6(one_note(6, 0, 600000));
        std::vector<int16_t> pcm6(12000, 0);
        s6.render(pcm6.data(), (int)pcm6.size());
        const double a_b5 = tone_amp(pcm6, 1000, 9000, preview_lane_freq(6));
        const double a_c5_in_b5 = tone_amp(pcm6, 1000, 9000, preview_lane_freq(0));
        check(a_b5 > 500.0 && a_b5 > a_c5_in_b5 * 3.0,
              "lane 6 (B5 ~988Hz) sounds at its own sample pitch",
              "b5=" + std::to_string(a_b5) + " c5=" + std::to_string(a_c5_in_b5));
    }

    std::printf("[4] looping sustain & mixing\n");
    {
        // 按住 800ms 应跨越 0.4s 起音段进入循环延音，持续有声音
        PreviewSynth hold(one_note(2, 0, 800000));
        std::vector<int16_t> hpcm(19200, 0);   // 800ms @24k
        hold.render(hpcm.data(), (int)hpcm.size());
        check(peak(hpcm, 9000, 11000) > 1000, "keeps sounding across loop boundary (~0.4s)");
        check(peak(hpcm, 17000, 19000) > 1000, "keeps sounding late in long hold (~0.75s)");

        std::vector<PreviewAudioNote> chord;
        for (int l = 0; l < 7; ++l) chord.push_back({l, 100000 + l * 15000, 500000 + l * 15000});
        PreviewSynth a(chord), b(chord);
        std::vector<int16_t> one(16000, 0);
        a.render(one.data(), (int)one.size());
        std::vector<int16_t> chunks;
        const int blocks[] = {1, 7, 31, 255, 1000, 512, 1000, 512, 1000, 512, 1000, 512, 1000, 512, 2000};
        size_t at = 0;
        for (int n : blocks) {
            if (at >= one.size()) break;
            const int take = (int)std::min<size_t>((size_t)n, one.size() - at);
            chunks.resize(at + (size_t)take);
            b.render(chunks.data() + at, take);
            at += (size_t)take;
        }
        if (at < one.size()) {
            chunks.resize(one.size());
            b.render(chunks.data() + at, (int)(one.size() - at));
        }
        check(std::memcmp(one.data(), chunks.data(), one.size() * sizeof(int16_t)) == 0,
              "render chunking does not change PCM");
        const int pk = peak(one, 0, one.size());
        check(pk > 3000 && pk <= 32768, "7-lane chord sounds and is limited (no wrap/clip)",
              "peak=" + std::to_string(pk));
    }

    std::printf("[5] same-lane retrigger\n");
    {
        // 同轨两音：0..100ms 与 100..300ms，第二音不能被第一音的 off 关掉
        std::vector<PreviewAudioNote> ns = {{0, 0, 100000}, {0, 100000, 300000}};
        PreviewSynth s(ns);
        std::vector<int16_t> pcm(12000, 0);   // 500ms @24k
        s.render(pcm.data(), (int)pcm.size());
        const double mid = rms(pcm, 3000, 7000);     // 125..291ms，第二音仍应发声
        const double late = rms(pcm, 9300, 12000);   // 388..500ms，两音含释放均已结束
        check(mid > 500.0, "second note on same lane survives first note's off",
              "rms=" + std::to_string(mid));
        check(late == 0.0, "silent after second note release", std::to_string(late));
    }

    std::printf("[6] empty input\n");
    {
        PreviewSynth s({});
        std::vector<int16_t> pcm(1000, 123);
        s.render(pcm.data(), (int)pcm.size());
        bool all_zero = true;
        for (int16_t v : pcm) if (v != 0) all_zero = false;
        check(all_zero && s.total_frames() == 0, "empty notes -> silence");
    }

    std::printf("[7] PreviewAudio: sample playback, clock & stop\n");
    {
        const UINT wave_devs = waveOutGetNumDevs();
        const std::vector<PreviewAudioNote> notes = {{0, 0, 300000}, {6, 150000, 450000}};
        if (wave_devs == 0) {
            std::printf("  SKIP  no waveOut output device on this machine\n");
        } else {
            PreviewAudio a;
            std::wstring err;
            const bool ok = a.start(notes, &err);
            check(ok, "Auto start preview audio (recorder sample)", to_u8(err));
            if (ok) {
                check(a.backend() == PreviewAudioBackend::Sample, "backend is Sample (game recorder)",
                      "backend=" + std::to_string((int)a.backend()));
                check(a.sample_rate() == 24000, "sample rate 24000 Hz matches recorder.wav");
                check(a.playing(), "engine reports playing after start");
                int64_t reached = -1;
                for (int i = 0; i < 100; ++i) {
                    const int64_t p = a.played_frames();
                    if (p > reached) reached = p;
                    if (reached >= 4000) break;
                    Sleep(20);
                }
                check(reached > 0, "playback clock advances (audio actually playing)",
                      "played_frames=" + std::to_string(reached));
                const ULONGLONG t0 = GetTickCount64();
                a.stop();
                const ULONGLONG stop_ms = GetTickCount64() - t0;
                check(!a.playing(), "stop() ends playback");
                check(stop_ms < 500, "stop() finishes promptly", std::to_string(stop_ms) + "ms");
                check(a.backend() == PreviewAudioBackend::None, "backend() is None after stop");
                std::wstring err2;
                const bool ok2 = a.start({}, &err2);
                check(ok2, "restart after stop (empty notes)", to_u8(err2));
                a.stop();
            }
            PreviewAudio b;
            std::wstring e2;
            const bool bad = b.start(notes, &e2, PreviewAudioBackend::None);
            check(!bad && !e2.empty(), "explicit None backend rejected with reason", to_u8(e2));
        }
    }

    std::printf("[8] finish(): lets last release tail play out naturally\n");
    {
        if (waveOutGetNumDevs() > 0) {
            PreviewAudio a;
            std::wstring err;
            const bool ok = a.start({{0, 0, 60000}}, &err, PreviewAudioBackend::Sample);
            check(ok, "Sample start short note", to_u8(err));
            if (ok) {
                a.finish();
                check(a.playing(), "finish() keeps release tail playing");
                bool stopped = false;
                for (int i = 0; i < 100; ++i) {
                    if (!a.playing()) { stopped = true; break; }
                    Sleep(20);
                }
                check(stopped, "sample tail finishes on its own after finish()");
                const ULONGLONG t0 = GetTickCount64();
                a.stop();
                check(GetTickCount64() - t0 < 200, "stop() after natural end releases device quickly");
            }
        } else {
            std::printf("  SKIP  no waveOut output device\n");
        }
    }

    std::printf("[9] start offset (pause resume / seek)\n");
    {
        if (waveOutGetNumDevs() > 0) {
            PreviewAudio a;
            std::wstring err;
            // 音符 0..120ms，从 60ms 继续：只应播剩余 60ms
            const bool ok = a.start({{0, 0, 120000}}, &err, PreviewAudioBackend::Sample, 60000);
            check(ok, "Sample start from offset 60ms", to_u8(err));
            if (ok) {
                int64_t reached = -1;
                for (int i = 0; i < 30; ++i) {
                    const int64_t p = a.played_frames();
                    if (p > reached) reached = p;
                    if (reached >= 1000) break;
                    Sleep(20);
                }
                check(reached > 0, "offset playback advances",
                      "played_frames=" + std::to_string(reached));
                a.stop();
            }
            // 起点已在音符结束之后：没有可播事件，应自行结束
            std::wstring err2;
            const bool ok2 = a.start({{0, 0, 120000}}, &err2, PreviewAudioBackend::Sample, 200000);
            check(ok2, "start past last note still succeeds", to_u8(err2));
            if (ok2) {
                bool ended = false;
                for (int i = 0; i < 100; ++i) {
                    if (!a.playing()) { ended = true; break; }
                    Sleep(20);
                }
                check(ended, "no events after offset -> finishes shortly");
                a.stop();
            }
            // 跨起点长音：从 50ms 续播 0..120ms 的音符
            std::wstring err3;
            const bool ok3 = a.start({{6, 0, 120000}}, &err3, PreviewAudioBackend::Sample, 50000);
            check(ok3, "Sample offset inside a held note starts remaining portion", to_u8(err3));
            if (ok3) {
                check(a.playing(), "held note remainder is playing");
                a.stop();
            }
        } else {
            std::printf("  SKIP  no waveOut output device\n");
        }
    }


    std::printf("[10] guitar instrument: single-shot 2.8s, 15ms cut, no loop\n");
    {
        const std::vector<int16_t>* gp = sample_pcm(Instrument::Guitar);
        check(gp != nullptr, "guitar sample present (res/guitar.wav)");
        check(sample_note_frames(Instrument::Guitar) == 67200 &&
                  sample_release_frames(Instrument::Guitar) == 360 &&
                  sample_tail_frames(Instrument::Guitar) == 360 &&
                  !sample_spec(Instrument::Guitar).loop,
              "guitar spec: 2.8s slot, 15ms cut/tail, no loop");
        check(gp && gp->size() == (size_t)7 * 67200,
              "guitar pcm length = 7 * 67200",
              gp ? std::to_string(gp->size()) : "null");
        check(!sample_finished(Instrument::Guitar, 67199) &&
                  sample_finished(Instrument::Guitar, 67200),
              "guitar voice ends at 67200 frames");
        check(!sample_finished(Instrument::Recorder, 1000000),
              "recorder loop never naturally finishes");

        // 长按 4s：吉他 2.8s 自然播完后静音（不循环）
        {
            PreviewSynth g(one_note(0, 0, 4000000), Instrument::Guitar);
            std::vector<int16_t> pcm(72000, 0);   // 3s @24k
            g.render(pcm.data(), (int)pcm.size());
            check(peak(pcm, 1000, 30000) > 1000, "guitar sounds during onset");
            check(peak(pcm, 60000, 66000) > 0, "guitar still rings near 2.5-2.75s");
            check(peak(pcm, 67201, pcm.size()) == 0, "guitar silent after 2.8s (no loop)");
        }
        // 短音 200ms：note-off 后 15ms（360 帧）切音
        {
            PreviewSynth g(one_note(0, 0, 200000), Instrument::Guitar);
            std::vector<int16_t> pcm(24000, 0);   // 1s @24k
            g.render(pcm.data(), (int)pcm.size());
            const size_t off = 4800;
            check(peak(pcm, 1000, off) > 1000, "guitar chord audible while held");
            check(peak(pcm, off, off + 120) > 0, "guitar has 15ms cut tail");
            check(peak(pcm, off + 360, pcm.size()) == 0, "guitar silent after 15ms cut");
        }
        // 同轨重新起音：第二音 100ms 起仍正常发声，release 后不无限延续
        {
            std::vector<PreviewAudioNote> ns = {{0, 0, 100000}, {0, 100000, 300000}};
            PreviewSynth g(ns, Instrument::Guitar);
            std::vector<int16_t> pcm(12000, 0);
            g.render(pcm.data(), (int)pcm.size());
            check(rms(pcm, 3000, 7000) > 500.0, "guitar second note on same lane rings",
                  "rms=" + std::to_string(rms(pcm, 3000, 7000)));
            check(g.instrument() == Instrument::Guitar &&
                      g.release_frames() == 360,
                  "PreviewSynth reports guitar instrument & 15ms release");
        }
        if (waveOutGetNumDevs() > 0) {
            PreviewAudio a;
            std::wstring err;
            const bool ok = a.start({{0, 0, 300000}}, &err, PreviewAudioBackend::Auto, 0,
                                    Instrument::Guitar);
            check(ok, "PreviewAudio start with guitar sample", to_u8(err));
            if (ok) {
                check(a.backend() == PreviewAudioBackend::Sample, "guitar backend is Sample");
                int64_t reached = -1;
                for (int i = 0; i < 60; ++i) {
                    const int64_t p = a.played_frames();
                    if (p > reached) reached = p;
                    if (reached >= 2000) break;
                    Sleep(20);
                }
                check(reached > 0, "guitar playback clock advances",
                      "played_frames=" + std::to_string(reached));
                a.stop();
                check(!a.playing(), "guitar stop ends playback");
            }
        } else {
            std::printf("  SKIP  no waveOut output device\n");
        }
    }

    std::printf("\n%s (%d failures)\n", g_fail == 0 ? "ALL PASS" : "FAILED", g_fail);
    return g_fail == 0 ? 0 : 1;
}

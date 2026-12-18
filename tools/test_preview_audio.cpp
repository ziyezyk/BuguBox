// test_preview_audio.cpp —— 预览播放音频自检（音高映射 / 合成器 / 流式输出）
//
// 构建：build-test.bat。纯数据与合成器测试不依赖声卡；设备段在本机有音频输出设备时
// 启动一次真实 waveOut 流并确认已消耗采样。
#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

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
        const double ph = 2.0 * 3.14159265358979323846 * hz * (double)(i - from) / 44100.0;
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
        const int midi[7] = {60, 62, 64, 65, 67, 69, 71};
        bool ok = true;
        for (int i = 0; i < 7; ++i) {
            const double want = 440.0 * std::pow(2.0, (midi[i] - 69) / 12.0);
            if (std::fabs(preview_lane_freq(i) - want) > 0.01) ok = false;
        }
        check(ok, "lane 0..6 = C4 D4 E4 F4 G4 A4 B4 (MIDI 60/62/64/65/67/69/71)");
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

    std::printf("[2] synth: silence, onset timing, release tail\n");
    {
        // 0.01s 开始，持续 0.01s：帧 441..882，release 85ms
        PreviewSynth s(one_note(0, 10000, 20000));
        std::vector<int16_t> pcm(7000, 0);
        s.render(pcm.data(), (int)pcm.size());
        bool pre_silent = true;
        for (int i = 0; i < 441; ++i) if (pcm[i] != 0) pre_silent = false;
        check(pre_silent, "silent before note-on (lead / lead-in)");
        int first = -1;
        for (int i = 441; i < 600; ++i) if (pcm[i] != 0) { first = i; break; }
        check(first >= 441 && first <= 444, "onset within 3 samples of event frame",
              "first=" + std::to_string(first));
        check(s.total_frames() == 882, "total_frames = last note-off", std::to_string(s.total_frames()));
        check(peak(pcm, 450, 800) > 1000, "audible tone during hold");
        const int tail_start = 882 + (int)std::llround(0.085 * 44100.0) + 30;
        check(rms(pcm, (size_t)tail_start, pcm.size()) == 0.0, "silent after release tail");
        // 音符结束后 release 期内仍有衰减尾巴，不是硬切
        check(peak(pcm, 882, 882 + 300) > 0, "has release tail after note-off");

        PreviewSynth f(one_note(0, 0, 1000000));
        std::vector<int16_t> fa(512, 0), fb(512, 1);
        f.render(fa.data(), (int)fa.size());
        f.render_fade(fb.data(), (int)fb.size());
        check(fb.back() == 0, "stop fade ends at zero sample");
        check(rms(fb, 0, fb.size()) < rms(fa, 0, fa.size()) * 0.75,
              "stop fade attenuates smoothly (no abrupt cut)",
              "before=" + std::to_string(rms(fa, 0, fa.size())) +
                  " fade=" + std::to_string(rms(fb, 0, fb.size())));
    }

    std::printf("[3] timbre & pitch\n");
    {
        PreviewSynth s(one_note(0, 0, 600000));
        std::vector<int16_t> pcm(44100 / 2, 0);
        s.render(pcm.data(), (int)pcm.size());
        const double a_c4 = tone_amp(pcm, 1000, 9000, preview_lane_freq(0));
        const double a_300 = tone_amp(pcm, 1000, 9000, 300.0);
        check(a_c4 > 500.0 && a_c4 > a_300 * 4.0, "energy at lane pitch dominates",
              "c4=" + std::to_string(a_c4) + " 300hz=" + std::to_string(a_300));
        check(peak(pcm, 0, pcm.size()) < 32767, "single note does not clip");
        const double a2 = tone_amp(pcm, 1000, 9000, preview_lane_freq(0) * 2.003);
        check(a2 > 50.0 && a2 < a_c4, "piano-like 2nd partial present but weaker",
              "h2=" + std::to_string(a2));

        PreviewSynth s6(one_note(6, 0, 600000));
        std::vector<int16_t> pcm6(44100 / 2, 0);
        s6.render(pcm6.data(), (int)pcm6.size());
        const double a_b4 = tone_amp(pcm6, 1000, 9000, preview_lane_freq(6));
        check(a_b4 > 500.0, "lane 6 (B4 ~494Hz) sounds at its pitch", std::to_string(a_b4));
    }

    std::printf("[4] chunking invariance & mixing\n");
    {
        std::vector<PreviewAudioNote> chord;
        for (int l = 0; l < 7; ++l) chord.push_back({l, 100000 + l * 15000, 500000 + l * 15000});
        PreviewSynth a(chord), b(chord);
        std::vector<int16_t> one(16000, 0);
        a.render(one.data(), (int)one.size());
        std::vector<int16_t> chunks;
        const int blocks[] = {1, 7, 31, 255, 1000, 512, 1000, 512, 1000, 512, 1000, 512, 1000, 512, 1000, 512, 2000};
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
        check(pk > 3000 && pk <= 32767, "7-lane chord sounds and is limited (no wrap/clip)",
              "peak=" + std::to_string(pk));
    }

    std::printf("[5] same-lane retrigger\n");
    {
        // 同轨两音：0..100ms 与 100..300ms，第二音不能被第一音的 off 关掉
        std::vector<PreviewAudioNote> ns = {{0, 0, 100000}, {0, 100000, 300000}};
        PreviewSynth s(ns);
        std::vector<int16_t> pcm(25000, 0);
        s.render(pcm.data(), (int)pcm.size());
        const double mid = rms(pcm, 5000, 12000);   // 113..272ms，第二音仍应发声
        const double late = rms(pcm, 18000, 25000); // 408..567ms，两音都结束
        check(mid > 400.0, "second note on same lane survives first note's off",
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

    std::printf("[7] PreviewAudio: backend selection, playback & stop\n");
    {
        const UINT midi_devs = midiOutGetNumDevs();
        const UINT wave_devs = waveOutGetNumDevs();
        const std::vector<PreviewAudioNote> notes = {{0, 0, 300000}, {6, 150000, 450000}};

        if (midi_devs == 0 && wave_devs == 0) {
            std::printf("  SKIP  no MIDI / waveOut output device on this machine\n");
        } else {
            PreviewAudio a;
            std::wstring err;
            const bool ok = a.start(notes, &err);
            check(ok, "Auto start preview audio", to_u8(err));
            if (ok) {
                const PreviewAudioBackend expect = midi_devs > 0 ? PreviewAudioBackend::MidiSynth
                                                                 : PreviewAudioBackend::WaveSynth;
                check(a.backend() == expect, "Auto prefers system MIDI synth when available",
                      "backend=" + std::to_string((int)a.backend()));
                check(a.playing(), "engine reports playing after start");
                int64_t reached = -1;
                for (int i = 0; i < 100; ++i) {
                    const int64_t p = a.played_frames();
                    if (p > reached) reached = p;
                    if (reached >= 8000) break;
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
        }

        if (wave_devs > 0) {
            PreviewAudio a;
            std::wstring err;
            const bool ok = a.start(notes, &err, PreviewAudioBackend::WaveSynth);
            check(ok, "WaveSynth fallback start", to_u8(err));
            if (ok) {
                check(a.backend() == PreviewAudioBackend::WaveSynth, "backend reports WaveSynth");
                int64_t reached = -1;
                for (int i = 0; i < 100; ++i) {
                    const int64_t p = a.played_frames();
                    if (p > reached) reached = p;
                    if (reached >= 8000) break;
                    Sleep(20);
                }
                check(reached > 0, "waveOut device consumed samples",
                      "played_frames=" + std::to_string(reached));
                const ULONGLONG t0 = GetTickCount64();
                a.stop();
                check(!a.playing() && GetTickCount64() - t0 < 500,
                      "WaveSynth stop ends promptly after fade-out");
            }
        }
    }

    std::printf("[8] finish(): MIDI natural tail vs WaveSynth fade\n");
    {
        if (midiOutGetNumDevs() > 0) {
            PreviewAudio a;
            std::wstring err;
            const bool ok = a.start({{0, 0, 60000}}, &err, PreviewAudioBackend::MidiSynth);
            check(ok, "MidiSynth start short note", to_u8(err));
            if (ok) {
                Sleep(120);
                a.finish();
                check(a.playing(), "finish() keeps MIDI release tail playing");
                bool stopped = false;
                for (int i = 0; i < 100; ++i) {
                    if (!a.playing()) { stopped = true; break; }
                    Sleep(20);
                }
                check(stopped, "MIDI tail finishes on its own after finish()");
                const ULONGLONG t0 = GetTickCount64();
                a.stop();
                check(GetTickCount64() - t0 < 200, "stop() after natural end releases device quickly");
            }
        } else {
            std::printf("  SKIP  no system MIDI synth\n");
        }
        if (waveOutGetNumDevs() > 0) {
            PreviewAudio a;
            std::wstring err;
            const bool ok = a.start({{0, 0, 60000}}, &err, PreviewAudioBackend::WaveSynth);
            check(ok, "WaveSynth start short note", to_u8(err));
            if (ok) {
                Sleep(50);
                const ULONGLONG t0 = GetTickCount64();
                a.finish();
                check(!a.playing(), "finish() stops WaveSynth immediately via fade-out");
                check(GetTickCount64() - t0 < 500, "WaveSynth finish() completes promptly");
            }
        }
    }

    std::printf("[9] start offset (pause resume / seek)\n");
    {
        if (midiOutGetNumDevs() > 0) {
            PreviewAudio a;
            std::wstring err;
            // 音符 0..120ms，从 60ms 继续：只应播剩余 60ms + 700ms 释放尾音
            const bool ok = a.start({{0, 0, 120000}}, &err, PreviewAudioBackend::MidiSynth, 60000);
            check(ok, "MidiSynth start from offset 60ms", to_u8(err));
            if (ok) {
                Sleep(120);
                check(a.playing(), "offset playback active during remaining note / tail");
                bool ended = false;
                for (int i = 0; i < 100; ++i) {
                    if (!a.playing()) { ended = true; break; }
                    Sleep(20);
                }
                check(ended, "offset playback ends after remaining note + tail");
                a.stop();
            }
            // 起点已在音符结束之后：没有可播事件，应立即结束
            std::wstring err2;
            const bool ok2 = a.start({{0, 0, 120000}}, &err2, PreviewAudioBackend::MidiSynth, 200000);
            check(ok2, "MidiSynth start past last note still succeeds", to_u8(err2));
            if (ok2) {
                Sleep(30);
                check(!a.playing(), "no events after offset -> finished immediately");
                a.stop();
            }
            // 跨起点长音：从 50ms 续播 0..120ms 的音符
            std::wstring err3;
            const bool ok3 = a.start({{6, 0, 120000}}, &err3, PreviewAudioBackend::MidiSynth, 50000);
            check(ok3, "MidiSynth offset inside a held note starts remaining portion", to_u8(err3));
            if (ok3) {
                check(a.playing(), "held note remainder is playing");
                a.stop();
            }
        } else {
            std::printf("  SKIP  no system MIDI synth\n");
        }
        if (waveOutGetNumDevs() > 0) {
            PreviewAudio a;
            std::wstring err;
            const bool ok = a.start({{0, 0, 120000}}, &err, PreviewAudioBackend::WaveSynth, 60000);
            check(ok, "WaveSynth start from offset 60ms", to_u8(err));
            if (ok) {
                int64_t reached = -1;
                for (int i = 0; i < 50; ++i) {
                    const int64_t p = a.played_frames();
                    if (p > reached) reached = p;
                    if (reached >= 1000) break;
                    Sleep(20);
                }
                check(reached > 0, "WaveSynth offset playback advances",
                      "played_frames=" + std::to_string(reached));
                a.stop();
            }
        }
    }

    std::printf("\n%s (%d failures)\n", g_fail == 0 ? "ALL PASS" : "FAILED", g_fail);
    return g_fail == 0 ? 0 : 1;
}

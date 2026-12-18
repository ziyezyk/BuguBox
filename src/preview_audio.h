// preview_audio.h —— 编谱器预览播放的音频输出（系统 MIDI 钢琴音色 + 内置合成器兜底）
//
// 分层：
//   preview_lane_freq / preview_audio_notes  纯数据（轨道 → 音高、谱面 → 预览事件）
//   PreviewSynth                             纯合成器（不依赖 Win32），逐帧生成 16-bit 单声道 PCM
//   PreviewAudio                             主音源：WinMM midiOut → Microsoft GS Wavetable Synth（GM 0 钢琴）
//                                            兜底：WinMM waveOut 流式播放内置合成器（无系统 MIDI 合成器时）
//
// 音高与 MIDI 导入的 C4 白键映射一致：轨道 0..6 → C4 D4 E4 F4 G4 A4 B4
// （MIDI 60 / 62 / 64 / 65 / 67 / 69 / 71）。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "score.h"

namespace xg {

constexpr int kPreviewSampleRate = 44100;

// 一条预览音符：时间相对预览开始（含运行时前置时间，规范到 2–3 秒），微秒。
struct PreviewAudioNote {
    int     lane     = 0;   // 0..6
    int64_t start_us = 0;   // note-on 时刻
    int64_t end_us   = 0;   // note-off 时刻（start_us + hold）
};

// 轨道 0..6 → C4..B4 频率（Hz）；越界返回 0。
double preview_lane_freq(int lane);

// 把谱面转成预览事件：start = effective_lead_us(chart) + at，end = start + hold；跳过非法轨道，按时间排序。
std::vector<PreviewAudioNote> preview_audio_notes(const Chart& c);

// 纯合成器（仅作无系统 MIDI 合成器时的兜底；同一输入分块方式不影响输出）。
class PreviewSynth {
public:
    explicit PreviewSynth(const std::vector<PreviewAudioNote>& notes);

    // 从内部采样位置继续渲染 frames 个 16-bit 单声道采样。
    void render(int16_t* out, int frames);
    // 停止预览时的一小段平滑淡出（与 render 的音频流首尾连续，末采样归零，避免爆音）。
    void render_fade(int16_t* out, int frames);

    int64_t position_frames() const { return pos_frames_; }
    int64_t total_frames() const { return total_frames_; }   // 最后一个 note-off 所在帧

private:
    struct Event {
        int64_t frame = 0;
        int     lane  = 0;
        int     id    = 0;
        bool    on    = false;
    };
    struct Voice {
        bool    active    = false;
        bool    releasing = false;
        int     lane      = 0;
        int     id        = 0;
        double  phase[4]  = {};
        double  inc[4]    = {};
        double  amp[4]    = {};
        double  decay[4]  = {};
        int     attack    = 0;   // 已完成的 attack 采样数
        int     release_left  = 0;
        int     release_total = 0;
    };
    enum { kVoiceCount = 7, kHarm = 4 };

    std::vector<Event> events_;
    size_t             next_     = 0;
    Voice              voices_[kVoiceCount];
    int64_t            pos_frames_ = 0;
    int64_t            total_frames_ = 0;

    void trigger(int lane, int id);
    void release(int lane, int id);
};

// 预览音频引擎的指定后端（Auto = 优先系统 MIDI 合成器，失败回退内置合成器）。
enum class PreviewAudioBackend {
    Auto,
    MidiSynth,   // Microsoft GS Wavetable Synth（WinMM midiOut）
    WaveSynth,   // 内置谐波合成器（WinMM waveOut 流式输出）
    None,        // backend() 查询结果：当前没有在播的引擎
};

// 预览播放音频。start() 失败返回 false 并提供中文原因（如无可用音频设备）。
class PreviewAudio {
public:
    struct Impl;   // 平台实现（MIDI 调度线程 / waveOut 线程）

    PreviewAudio();
    ~PreviewAudio();
    PreviewAudio(const PreviewAudio&) = delete;
    PreviewAudio& operator=(const PreviewAudio&) = delete;

    // start_us > 0：从谱面时间 start_us 处续播/定位（之前已开始的音按剩余时长发声，
    // 已经结束的音跳过），供暂停续播与拖动进度条定位使用。
    bool start(const std::vector<PreviewAudioNote>& notes, std::wstring* err = nullptr,
               PreviewAudioBackend backend = PreviewAudioBackend::Auto, int64_t start_us = 0);
    // 播放到谱面结尾：MIDI 让最后的释放尾音自然衰减；波形回退立即走淡出收尾。
    void finish();
    // 立即停止并释放设备。
    void stop();
    bool playing() const;
    PreviewAudioBackend backend() const;
    int  sample_rate() const { return kPreviewSampleRate; }

    // 已实际播放的采样帧（MIDI 后端按起播时刻折算；waveOut 用 waveOutGetPosition）；不可用返回 -1。
    int64_t played_frames() const;

private:
    Impl* impl_ = nullptr;
};

} // namespace xg

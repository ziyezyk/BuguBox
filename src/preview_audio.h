// preview_audio.h —— 编谱器预览播放的音频输出（游戏乐器采样：竖笛 / 吉他 + WinMM waveOut 混音）
//
// 分层：
//   preview_lane_freq / preview_audio_notes  纯数据（轨道 → 音高、谱面 → 预览事件）
//   PreviewSynth                             采样播放器（不依赖 Win32 输出），逐帧生成 16-bit 单声道 PCM
//   PreviewAudio                             WinMM waveOut 流式播放内嵌的乐器采样混音
//
// 与游戏 / 按键发声使用同一套采样，按谱面音色（Chart::instrument）选择：
//   - 竖笛 recorder.wav：轨道 0..6 → C5..B5；起音 0–0.4s 只播一次，按住循环 0.4–1.56s，松开 80ms 淡出；
//   - 吉他 guitar.wav：轨道 0..6 → C/Dm/Em/F/G/Am/G7 七个和弦；单次拨弦 2.8s 自然衰减，不循环，切音 15ms 淡出。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "score.h"

namespace xg {

constexpr int kPreviewSampleRate = 24000;

// 一条预览音符：时间相对预览开始（含运行时前置时间，规范到 2–3 秒），微秒。
struct PreviewAudioNote {
    int     lane     = 0;   // 0..6
    int64_t start_us = 0;   // note-on 时刻
    int64_t end_us   = 0;   // note-off 时刻（start_us + hold）
};

// 轨道 0..6 → C5..B5 频率（Hz，与游戏竖笛采样一致）；越界返回 0。
double preview_lane_freq(int lane);

// 把谱面转成预览事件：start = effective_lead_us(chart) + at，end = start + hold；跳过非法轨道，按时间排序。
std::vector<PreviewAudioNote> preview_audio_notes(const Chart& c);

// 采样播放器（按乐器采样混音；同一输入分块方式不影响输出）。
class PreviewSynth {
public:
    explicit PreviewSynth(const std::vector<PreviewAudioNote>& notes,
                          Instrument instrument = Instrument::Recorder);

    // 从内部采样位置继续渲染 frames 个 16-bit 单声道采样。
    void render(int16_t* out, int frames);
    // 停止预览时的一小段平滑淡出（与 render 的音频流首尾连续，末采样归零，避免爆音）。
    void render_fade(int16_t* out, int frames);

    int64_t position_frames() const { return pos_frames_; }
    int64_t total_frames() const { return total_frames_; }   // 最后一个 note-off 所在帧
    Instrument instrument() const { return instrument_; }
    int release_frames() const;   // 松开 / note-off 淡出帧数（竖笛 80ms / 吉他 15ms）

private:
    struct Event {
        int64_t frame = 0;
        int     lane  = 0;
        int     id    = 0;
        bool    on    = false;
    };
    struct Voice {
        bool      active    = false;
        bool      releasing = false;
        int       id        = 0;
        long long cursor    = 0;
        double    gain      = 0.0;
        double    release_step = 0.0;
    };
    struct Tail {              // 同轨重新起音时旧声快速淡出（10ms），避免爆音
        bool      active = false;
        long long cursor = 0;
        double    gain   = 0.0;
        double    step   = 0.0;
    };
    enum { kVoiceCount = 7 };

    Instrument         instrument_ = Instrument::Recorder;
    std::vector<Event> events_;
    size_t             next_     = 0;
    Voice              voices_[kVoiceCount];
    Tail               tails_[kVoiceCount];
    int64_t            pos_frames_ = 0;
    int64_t            total_frames_ = 0;

    void trigger(int lane, int id);
    void release(int lane, int id);
};

// 预览音频引擎的指定后端（统一使用游戏乐器采样；Auto = 自动选择可用输出）。
enum class PreviewAudioBackend {
    Auto,
    Sample,   // 游戏乐器音色采样（竖笛 / 吉他，WinMM waveOut 流式输出）
    None,     // backend() 查询结果：当前没有在播的引擎
};

// 预览播放音频。start() 失败返回 false 并提供中文原因（如无可用音频设备 / 采样缺失）。
class PreviewAudio {
public:
    struct Impl;   // 平台实现（waveOut 混音线程）

    PreviewAudio();
    ~PreviewAudio();
    PreviewAudio(const PreviewAudio&) = delete;
    PreviewAudio& operator=(const PreviewAudio&) = delete;

    // start_us > 0：从谱面时间 start_us 处续播/定位（之前已开始的音按剩余时长发声，
    // 已经结束的音跳过），供暂停续播与拖动进度条定位使用。
    bool start(const std::vector<PreviewAudioNote>& notes, std::wstring* err = nullptr,
               PreviewAudioBackend backend = PreviewAudioBackend::Auto, int64_t start_us = 0,
               Instrument instrument = Instrument::Recorder);
    // 播放到谱面结尾：让已在发声的最后一个音自然走完释放尾音后自行停下。
    void finish();
    // 立即停止并释放设备（短淡出，避免爆音）。
    void stop();
    bool playing() const;
    PreviewAudioBackend backend() const;
    int  sample_rate() const { return kPreviewSampleRate; }

    // 已实际播放的采样帧（waveOutGetPosition）；不可用返回 -1。
    int64_t played_frames() const;

private:
    Impl* impl_ = nullptr;
};

} // namespace xg

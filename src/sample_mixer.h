// sample_mixer.h —— 乐器采样声部 / 尾音的逐帧混音与状态迁移（预览播放与未对齐按键发声共用）
//
// 两个播放器（preview_audio.cpp 的 PreviewSynth、lane_sound.cpp 的 LaneSound）使用同一套
// 采样参数与发声规则：正在发声的声部（Voice）+ 同键重新起音时旧声的快速淡出尾音（Tail）。
// 这里只放与线程 / 设备无关的纯状态迁移与单帧混音，锁与 waveOut 由调用方管理。
#pragma once

#include <cmath>
#include <cstdint>
#include <vector>

#include "instrument_sample.h"

namespace xg {

struct SampleVoice {
    bool      active = false;
    bool      releasing = false;
    long long cursor = 0;          // 采样帧位置（循环采样按 sample_at 取模）
    double    gain = 0.0;
    double    release_step = 0.0;  // 松开淡出每帧衰减量
};

struct SampleTail {
    bool      active = false;
    long long cursor = 0;
    double    gain = 0.0;
    double    step = 0.0;          // 尾音淡出每帧衰减量
};

// 起音：若该键当前声部还在发声，先把旧声移入尾音按 tail_frames 线性淡出，再重置声部从 0 起音。
inline void sample_voice_retrigger(SampleVoice& v, SampleTail& t, int tail_frames) {
    if (v.active) {
        if (tail_frames <= 0) tail_frames = 1;   // 防除零 / 负步长
        t.active = true;
        t.cursor = v.cursor;
        t.gain = v.gain;
        t.step = v.gain / (double)tail_frames;
    }
    v.active = true;
    v.releasing = false;
    v.cursor = 0;
    v.gain = 1.0;
    v.release_step = 0.0;
}

// 立即切音（抢占 / 全部松开）：当前声部移入尾音按 tail_frames 快速淡出后停止。
inline void sample_voice_cut(SampleVoice& v, SampleTail& t, int tail_frames) {
    if (!v.active) return;
    if (tail_frames <= 0) tail_frames = 1;   // 防除零 / 负步长
    t.active = true;
    t.cursor = v.cursor;
    t.gain = v.gain;
    t.step = v.gain / (double)tail_frames;
    v.active = false;
    v.releasing = false;
    v.gain = 0.0;
    v.release_step = 0.0;
}

// 松开：按 release_frames 线性淡出（已在淡出中则不重复设置）。
inline void sample_voice_release(SampleVoice& v, int release_frames) {
    if (v.active && !v.releasing) {
        if (release_frames <= 0) release_frames = 1;   // 防除零 / 负步长
        v.releasing = true;
        v.release_step = v.gain / (double)release_frames;
    }
}

// 推进一个键位的声部与尾音各一帧并返回混音贡献（pcm 为空时只推进状态不取采样）。
inline double sample_mix_voice_tail(SampleVoice& v, SampleTail& t, Instrument inst,
                                    const std::vector<int16_t>* pcm, int key) {
    double sum = 0.0;
    if (v.active) {
        if (pcm) sum += (double)sample_at(inst, *pcm, key, v.cursor) * v.gain;
        ++v.cursor;
        if (sample_finished(inst, v.cursor)) {
            v.active = false;   // 吉他：2.8s 单次采样自然播完
            v.releasing = false;
            v.gain = 0.0;
        } else if (v.releasing) {
            v.gain -= v.release_step;
            if (v.gain <= 0.0) {
                v.gain = 0.0;
                v.active = false;
                v.releasing = false;
            }
        }
    }
    if (t.active) {
        if (pcm) sum += (double)sample_at(inst, *pcm, key, t.cursor) * t.gain;
        ++t.cursor;
        t.gain -= t.step;
        if (t.gain <= 0.0 || sample_finished(inst, t.cursor)) {
            t.gain = 0.0;
            t.active = false;
        }
    }
    return sum;
}

// 混合浮点结果饱和并量化为 16-bit 单声道采样。
inline int16_t sample_mix_to_i16(double v) {
    if (v >= 32767.0) return 32767;
    if (v <= -32768.0) return -32768;
    return static_cast<int16_t>(std::llround(v));
}

} // namespace xg

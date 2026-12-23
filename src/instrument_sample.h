// instrument_sample.h —— 游戏乐器音色采样（竖笛 recorder.wav / 吉他 guitar.wav）的解码与播放参数
//
// 两套采样与 BuguTunes 一致：24000Hz / 16-bit / 单声道，各含 7 个键位槽位（键 0..6）。
//   - 竖笛 recorder.wav：C5..B5 七个单音，每音 1.6s（38400 帧）；
//     起音段 0–0.4s 只播一次，按住后 0.4–1.56s 循环延音；松开约 80ms 线性淡出；
//     同键重新起音时旧声 10ms 快速淡出，避免爆音。
//   - 吉他 guitar.wav：C / Dm / Em / F / G / Am / G7 七个和弦，每和弦 2.8s（67200 帧）；
//     单次拨弦自然衰减、不循环；切音 / 重新起音 15ms 淡出；松键不截断（自然余音）。
// 采样以 RCDATA 编入 exe（竖笛 101、吉他 102）；同时保留 res/*.wav 供测试 / 兜底读取。
#pragma once

#include <windows.h>
#include <mmsystem.h>

#include <cstdint>
#include <cstring>
#include <fstream>
#include <vector>

#include "score.h"

namespace xg {

constexpr int  kSampleRate = 24000;
constexpr int  kSampleKeys = 7;
constexpr WORD kRecorderResId = 101;
constexpr WORD kGuitarResId   = 102;

// 单种乐器的采样参数与回退文件名。
struct SampleSpec {
    const wchar_t* file;           // res\ 下回退文件名 / 错误提示用
    WORD           res_id;         // 内嵌 RCDATA 资源 ID
    int            note_frames;    // 每键采样帧数
    bool           loop;           // 按住时是否循环延音
    int            loop_start;     // 循环起点（帧）
    int            loop_end;       // 循环终点（帧，不含）
    int            release_frames; // 松开 / 预览 note-off 线性淡出帧数
    int            tail_frames;    // 同键重新起音时旧声快速淡出帧数
};

inline const SampleSpec& sample_spec(Instrument inst) {
    static const SampleSpec kRecorder = {
        L"recorder.wav", kRecorderResId, 38400, true, 9600, 37440, 1920, 240,
    };
    static const SampleSpec kGuitar = {
        L"guitar.wav", kGuitarResId, 67200, false, 0, 0, 360, 360,
    };
    return inst == Instrument::Guitar ? kGuitar : kRecorder;
}

inline int sample_note_frames(Instrument inst) { return sample_spec(inst).note_frames; }
inline int sample_release_frames(Instrument inst) { return sample_spec(inst).release_frames; }
inline int sample_tail_frames(Instrument inst) { return sample_spec(inst).tail_frames; }

// 解码 24kHz / 16-bit / 单声道 WAV 的前 7 键 PCM（每键 note_frames 帧）。
inline bool decode_sample_wav(const uint8_t* data, size_t size, int note_frames,
                              std::vector<int16_t>& out) {
    if (!data || size < 12) return false;
    if (std::memcmp(data, "RIFF", 4) != 0 || std::memcmp(data + 8, "WAVE", 4) != 0) return false;
    bool fmt_ok = false;
    const uint8_t* pcm_data = nullptr;
    size_t pcm_bytes = 0;
    size_t off = 12;
    while (off + 8 <= size) {
        const uint8_t* id = data + off;
        uint32_t chunk_size = 0;
        std::memcpy(&chunk_size, data + off + 4, sizeof(chunk_size));
        const size_t body_off = off + 8;
        if (chunk_size > size - body_off) break;   // 截断块
        if (std::memcmp(id, "fmt ", 4) == 0 && chunk_size >= 16) {
            uint16_t tag = 0, channels = 0, bits = 0;
            uint32_t rate = 0;
            std::memcpy(&tag, data + body_off, 2);
            std::memcpy(&channels, data + body_off + 2, 2);
            std::memcpy(&rate, data + body_off + 4, 4);
            std::memcpy(&bits, data + body_off + 14, 2);
            fmt_ok = (tag == 1 && channels == 1 && bits == 16 && rate == (uint32_t)kSampleRate);
        } else if (std::memcmp(id, "data", 4) == 0) {
            pcm_data = data + body_off;
            pcm_bytes = chunk_size;
        }
        off = body_off + chunk_size + (chunk_size & 1u);
    }
    if (!fmt_ok || !pcm_data) return false;
    const size_t need = (size_t)kSampleKeys * (size_t)note_frames * sizeof(int16_t);
    if (pcm_bytes < need) return false;
    out.resize((size_t)kSampleKeys * (size_t)note_frames);
    std::memcpy(out.data(), pcm_data, need);
    return true;
}

inline std::vector<int16_t> load_sample_file(const SampleSpec& spec) {
    std::vector<int16_t> pcm;
    // 1) 内嵌 RCDATA（正式 exe）
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(spec.res_id), RT_RCDATA);
    if (res) {
        HGLOBAL h = LoadResource(nullptr, res);
        const void* ptr = h ? LockResource(h) : nullptr;
        const DWORD sz = SizeofResource(nullptr, res);
        if (ptr && sz &&
            decode_sample_wav(static_cast<const uint8_t*>(ptr), sz, spec.note_frames, pcm))
            return pcm;
        pcm.clear();
    }
    // 2) 回退：工作目录 / 程序目录旁的 res/<乐器>.wav（测试或资源未编入时）
    std::wstring paths[2] = {L"res\\", L"res/"};
    for (const std::wstring& dir : paths) {
        std::ifstream f(dir + spec.file, std::ios::binary);
        if (!f.is_open()) continue;
        f.seekg(0, std::ios::end);
        const std::streamoff len = f.tellg();
        if (len <= 0) continue;
        f.seekg(0, std::ios::beg);
        std::vector<uint8_t> raw((size_t)len);
        if (!f.read(reinterpret_cast<char*>(raw.data()), len)) continue;
        if (decode_sample_wav(raw.data(), raw.size(), spec.note_frames, pcm)) return pcm;
        pcm.clear();
    }
    return pcm;
}

// 返回指定乐器已解码的 7 键采样（各乐器懒加载一次）；缺失 / 格式不符返回 nullptr。
inline const std::vector<int16_t>* sample_pcm(Instrument inst) {
    static const std::vector<int16_t> recorder = load_sample_file(sample_spec(Instrument::Recorder));
    static const std::vector<int16_t> guitar = load_sample_file(sample_spec(Instrument::Guitar));
    const std::vector<int16_t>& pcm = inst == Instrument::Guitar ? guitar : recorder;
    return pcm.empty() ? nullptr : &pcm;
}

// 读取某键（0..6）在采样游标 cursor 处的样本值：
//   - 竖笛：越过 loop_end 后在 loop_start..loop_end 之间循环；
//   - 吉他：不循环，越过 note_frames 返回 0（自然衰减完毕）。
inline int sample_at(Instrument inst, const std::vector<int16_t>& pcm, int lane, long long cursor) {
    const SampleSpec& spec = sample_spec(inst);
    if (lane < 0 || lane >= kSampleKeys || cursor < 0) return 0;
    long long idx;
    if (spec.loop) {
        if (cursor < spec.loop_end) idx = cursor;
        else idx = spec.loop_start + (cursor - spec.loop_start) % (spec.loop_end - spec.loop_start);
    } else {
        if (cursor >= spec.note_frames) return 0;
        idx = cursor;
    }
    const size_t pos = (size_t)lane * (size_t)spec.note_frames + (size_t)idx;
    return pos < pcm.size() ? (int)pcm[pos] : 0;
}

// 采样游标是否已自然播完（仅非循环乐器有意义；循环乐器恒为 false）。
inline bool sample_finished(Instrument inst, long long cursor) {
    const SampleSpec& spec = sample_spec(inst);
    return !spec.loop && cursor >= spec.note_frames;
}

} // namespace xg

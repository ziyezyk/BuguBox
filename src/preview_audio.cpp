// preview_audio.cpp —— 预览播放音频：系统 MIDI 钢琴音色（GS Wavetable）+ 内置合成器兜底
#include "preview_audio.h"

#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>

namespace xg {
namespace {

constexpr double kPi = 3.14159265358979323846;

// 轨道 0..6 → C4..B4（与 MIDI 导入的 C4 白键 60/62/64/65/67/69/71 等音）
constexpr double kLaneFreq[7] = {
    261.6255653005986,   // C4
    293.6647679174076,   // D4
    329.6275569128700,   // E4
    349.2282314330039,   // F4
    391.9954359817493,   // G4
    440.0000000000000,   // A4
    493.8833012561241,   // B4
};

// 轨道 0..6 → GM 音高（C4..B4 白键）
constexpr int kLaneMidi[7] = {60, 62, 64, 65, 67, 69, 71};

// 系统 MIDI 合成器：通道 0，GM Program 0（Acoustic Grand Piano）
constexpr int    kMidiChannel  = 0;
constexpr int    kMidiProgram  = 0;
constexpr int    kMidiVelocity = 100;
constexpr int    kMidiTailMs   = 700;      // 最后一个 note-off 后留给钢琴释放尾音的时间
constexpr int64_t kMidiTailUs  = (int64_t)kMidiTailMs * 1000;

// 兜底合成器的钢琴式谐波：幅度、轻微非整数倍泛音、独立衰减时间常数（秒）
constexpr int    kHarm        = 4;
constexpr double kHarmAmp[kHarm]   = {1.00, 0.46, 0.20, 0.09};
constexpr double kHarmRatio[kHarm] = {1.000, 2.003, 3.008, 4.015};
constexpr double kHarmTau[kHarm]   = {1.35, 0.82, 0.48, 0.30};
constexpr double kVoiceGain  = 0.25;
constexpr double kAttackSec  = 0.004;
constexpr double kReleaseSec = 0.085;

long long us_to_frame(int64_t us) {
    if (us <= 0) return 0;
    return (long long)std::llround((long double)us * (long double)kPreviewSampleRate / 1000000.0L);
}

} // namespace

double preview_lane_freq(int lane) {
    return (lane >= 0 && lane < 7) ? kLaneFreq[lane] : 0.0;
}

std::vector<PreviewAudioNote> preview_audio_notes(const Chart& c) {
    std::vector<PreviewAudioNote> out;
    out.reserve(c.notes.size());
    for (const Note& n : c.notes) {
        if (n.lane < 0 || n.lane >= 7) continue;
        PreviewAudioNote a;
        a.lane = n.lane;
        a.start_us = effective_lead_us(c) + (n.at > 0 ? n.at : 0);
        a.end_us = a.start_us + (n.hold > 0 ? n.hold : 0);
        out.push_back(a);
    }
    std::sort(out.begin(), out.end(), [](const PreviewAudioNote& a, const PreviewAudioNote& b) {
        if (a.start_us != b.start_us) return a.start_us < b.start_us;
        if (a.lane != b.lane) return a.lane < b.lane;
        return a.end_us < b.end_us;
    });
    return out;
}

// ---------------------------------------------------------------- PreviewSynth（兜底）

PreviewSynth::PreviewSynth(const std::vector<PreviewAudioNote>& notes) {
    struct Tmp {
        int64_t on_frame, off_frame;
        int lane, id;
    };
    std::vector<Tmp> tmp;
    tmp.reserve(notes.size());
    int id = 0;
    for (const PreviewAudioNote& n : notes) {
        if (n.lane < 0 || n.lane >= 7) continue;
        int64_t st = n.start_us > 0 ? n.start_us : 0;
        int64_t en = n.end_us > st ? n.end_us : n.start_us + 10000;   // 极短音也给 10ms 发声
        if (en <= st) en = st + 10000;
        const long long f_on = us_to_frame(st);
        long long f_off = us_to_frame(en);
        if (f_off <= f_on) f_off = f_on + 1;
        tmp.push_back({(int64_t)f_on, (int64_t)f_off, n.lane, id++});
        total_frames_ = std::max(total_frames_, (int64_t)f_off);
    }
    events_.reserve(tmp.size() * 2);
    for (const Tmp& t : tmp) {
        events_.push_back({t.on_frame, t.lane, t.id, true});
        events_.push_back({t.off_frame, t.lane, t.id, false});
    }
    // 同帧先处理 note-off（释放旧音），再处理 note-on（同轨重触发不被旧 off 误关）
    std::sort(events_.begin(), events_.end(), [](const Event& a, const Event& b) {
        if (a.frame != b.frame) return a.frame < b.frame;
        if (a.on != b.on) return !a.on;
        if (a.lane != b.lane) return a.lane < b.lane;
        return a.id < b.id;
    });
}

void PreviewSynth::trigger(int lane, int id) {
    Voice& v = voices_[lane];
    v = Voice{};
    v.active = true;
    v.lane = lane;
    v.id = id;
    const double f = preview_lane_freq(lane);
    for (int k = 0; k < kHarm; ++k) {
        v.phase[k] = 0.0;
        v.inc[k] = 2.0 * kPi * f * kHarmRatio[k] / (double)kPreviewSampleRate;
        v.amp[k] = kHarmAmp[k] * kVoiceGain;
        v.decay[k] = std::exp(-1.0 / (kHarmTau[k] * (double)kPreviewSampleRate));
    }
}

void PreviewSynth::release(int lane, int id) {
    Voice& v = voices_[lane];
    if (!v.active || v.id != id || v.releasing) return;
    v.releasing = true;
    v.release_total = std::max(1, (int)std::llround(kReleaseSec * (double)kPreviewSampleRate));
    v.release_left = v.release_total;
}

void PreviewSynth::render(int16_t* out, int frames) {
    if (!out || frames <= 0) return;
    const int attack_len = std::max(1, (int)std::llround(kAttackSec * (double)kPreviewSampleRate));
    for (int i = 0; i < frames; ++i, ++pos_frames_) {
        while (next_ < events_.size() && events_[next_].frame <= pos_frames_) {
            const Event& e = events_[next_++];
            if (e.on) trigger(e.lane, e.id);
            else release(e.lane, e.id);
        }
        double mix = 0.0;
        for (int lane = 0; lane < kVoiceCount; ++lane) {
            Voice& v = voices_[lane];
            if (!v.active) continue;
            double env = 1.0;
            if (v.attack < attack_len) {
                ++v.attack;
                env = (double)v.attack / (double)attack_len;
            }
            if (v.releasing) {
                env *= (double)v.release_left / (double)v.release_total;
                if (--v.release_left <= 0) {
                    // 本采样仍按最后一级输出（可能已很小），随后关闭
                    v.active = false;
                }
            }
            double s = 0.0;
            for (int k = 0; k < kHarm; ++k) {
                s += v.amp[k] * std::sin(v.phase[k]);
                v.phase[k] += v.inc[k];
                if (v.phase[k] >= 2.0 * kPi) v.phase[k] -= 2.0 * kPi;
                v.amp[k] *= v.decay[k];
            }
            mix += s * env;
        }
        if (mix > -1e-6 && mix < 1e-6) {
            out[i] = 0;
        } else {
            const double y = std::tanh(mix);   // 多音叠加软限幅，避免削波
            int v = (int)std::llround(y * 30000.0);
            if (v > 32767) v = 32767;
            if (v < -32768) v = -32768;
            out[i] = (int16_t)v;
        }
    }
}

void PreviewSynth::render_fade(int16_t* out, int frames) {
    if (!out || frames <= 0) return;
    render(out, frames);
    for (int i = 0; i < frames; ++i) {
        const double gain = 1.0 - (double)(i + 1) / (double)frames;   // 末采样为 0
        out[i] = (int16_t)std::llround((double)out[i] * gain);
    }
}

// ---------------------------------------------------------------- PreviewAudio

namespace {

// ---- 系统 MIDI 合成器（主音源） ----

struct MidiEvent {
    int64_t us  = 0;
    int     pitch = 0;
    int     vel = 0;
    int     lane = 0;
    int     seq = 0;
    bool    on  = false;
};

struct MidiStream {
    HMIDIOUT  hmo = nullptr;
    HANDLE    thread = nullptr;
    bool      timer_raised = false;
    LARGE_INTEGER freq{};
    LARGE_INTEGER start{};
    std::vector<MidiEvent> events;
    int64_t   tail_end_us = 0;
    std::atomic<bool> stop_req{false};
    std::atomic<bool> playing{false};
    // 关闭超时后的所有权交接（mu 保护）：finished=线程已到收尾点、等待关闭方销毁；
    // detached=关闭方已放手，线程退出时必须自行销毁；两者互斥，保证只销毁一次。
    std::mutex mu;
    bool detached = false;
    bool finished = false;
};

int64_t qpc_elapsed_us(const MidiStream& ms) {
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    LONGLONG d = now.QuadPart - ms.start.QuadPart;
    if (d < 0) d = 0;
    return (int64_t)((double)d * 1000000.0 / (double)ms.freq.QuadPart);
}

void midi_silence(HMIDIOUT hmo) {
    if (!hmo) return;
    for (int ch = 0; ch < 16; ++ch)
        midiOutShortMsg(hmo, 0xB0u | (DWORD)ch | (120u << 8));   // CC120 All Sound Off
    midiOutReset(hmo);
}

// 线程已确认退出后调用：释放设备、句柄并删除对象
void destroy_midi_stream(MidiStream* ms) {
    if (!ms) return;
    if (ms->thread) {
        CloseHandle(ms->thread);
        ms->thread = nullptr;
    }
    if (ms->hmo) {
        midi_silence(ms->hmo);
        midiOutClose(ms->hmo);
        ms->hmo = nullptr;
    }
    if (ms->timer_raised) {
        timeEndPeriod(1);
        ms->timer_raised = false;
    }
    ms->playing.store(false);
    delete ms;
}

void shutdown_midi(MidiStream* ms) {
    if (!ms) return;
    ms->stop_req.store(true);
    if (ms->thread) {
        WaitForSingleObject(ms->thread, 1500);   // 超时不再阻塞界面
        bool main_frees = false;
        {
            std::lock_guard<std::mutex> lk(ms->mu);
            if (ms->finished) main_frees = true;
            else ms->detached = true;            // 线程仍卡在驱动调用里：交手给它退出时自清理
        }
        if (!main_frees) return;
    }
    destroy_midi_stream(ms);
}

// 按绝对 QPC 时间发送 note-on/off；同一音高重叠时累计计数，最后一个 off 才真正松键。
DWORD WINAPI preview_midi_thread(LPVOID param) {
    auto* ms = static_cast<MidiStream*>(param);
    size_t i = 0;
    int active[128] = {};
    for (;;) {
        if (ms->stop_req.load(std::memory_order_relaxed)) break;
        if (i >= ms->events.size()) {
            // 最后一个音松键后留一段释放尾音，让钢琴自然衰减
            const int64_t remain = ms->tail_end_us - qpc_elapsed_us(*ms);
            if (remain <= 0) break;
            int64_t ms_sleep = remain / 1000;
            if (ms_sleep > 5) ms_sleep = 5;
            if (ms_sleep < 1) ms_sleep = 1;
            Sleep((DWORD)ms_sleep);
            continue;
        }
        const MidiEvent& e = ms->events[i];
        const int64_t now = qpc_elapsed_us(*ms);
        if (e.us <= now) {
            const DWORD key = (DWORD)e.pitch << 8;
            if (e.on) {
                if (active[e.pitch] > 0)
                    midiOutShortMsg(ms->hmo, 0x80u | key | (64u << 16));
                ++active[e.pitch];
                midiOutShortMsg(ms->hmo, 0x90u | key | ((DWORD)e.vel << 16));
            } else {
                if (active[e.pitch] > 0) --active[e.pitch];
                if (active[e.pitch] == 0)
                    midiOutShortMsg(ms->hmo, 0x80u | key | (64u << 16));
            }
            ++i;
            continue;
        }
        const int64_t remain = e.us - now;
        if (remain > 2000) {
            int64_t ms_sleep = (remain - 1000) / 1000;
            if (ms_sleep > 5) ms_sleep = 5;
            if (ms_sleep < 1) ms_sleep = 1;
            Sleep((DWORD)ms_sleep);
        }
        // 最后 2ms 自旋等待，保证事件时刻误差在毫秒内（播放线程独立，不占 UI 线程）
    }
    ms->playing.store(false);
    bool free_me = false;
    {
        std::lock_guard<std::mutex> lk(ms->mu);
        if (ms->detached) free_me = true;
        else ms->finished = true;
    }
    if (free_me) destroy_midi_stream(ms);
    return 0;
}

// ---- 内置合成器兜底（waveOut 流式播放） ----

struct WaveStream {
    static constexpr int kFrames = 512;   // 11.6ms @ 44.1k
    static constexpr int kBufs = 3;

    HWAVEOUT  hwo = nullptr;
    HANDLE    thread = nullptr;
    HANDLE    evt = nullptr;
    bool      timer_raised = false;
    PreviewSynth* synth = nullptr;

    WAVEHDR   hdr[kBufs] = {};
    int16_t   buf[kBufs][kFrames] = {};
    bool      prepared[kBufs] = {};

    std::atomic<bool> fade_req{false};    // stop()：自然淡出后收尾（不立即截断）
    std::atomic<bool> abort_req{false};   // 超时兜底：立即重置
    std::atomic<bool> playing{false};
    // 关闭超时后的所有权交接（mu 保护），语义同 MidiStream：detached 与 finished 互斥。
    std::mutex mu;
    bool detached = false;
    bool finished = false;
};

// 线程已确认退出后调用：清设备队列、释放句柄并删除对象
void destroy_wave_stream(WaveStream* im) {
    if (!im) return;
    if (im->hwo) {
        waveOutReset(im->hwo);        // 线程已停：清空队列，异常路径在此清干净
        for (int i = 0; i < WaveStream::kBufs; ++i) {
            if (!im->prepared[i]) continue;
            waveOutUnprepareHeader(im->hwo, &im->hdr[i], sizeof(WAVEHDR));
            im->prepared[i] = false;
        }
        waveOutClose(im->hwo);
        im->hwo = nullptr;
    }
    if (im->evt) {
        CloseHandle(im->evt);
        im->evt = nullptr;
    }
    if (im->thread) {
        CloseHandle(im->thread);
        im->thread = nullptr;
    }
    if (im->timer_raised) {
        timeEndPeriod(1);
        im->timer_raised = false;
    }
    im->playing.store(false);
    delete im->synth;
    im->synth = nullptr;
    delete im;
}

DWORD WINAPI preview_wave_thread(LPVOID param) {
    auto* im = static_cast<WaveStream*>(param);
    bool fade_written = false;
    for (;;) {
        if (im->abort_req.load(std::memory_order_relaxed)) break;
        if (fade_written) {
            // 淡出缓冲已排到队尾：等所有已入队缓冲播完再退出（不截断）
            bool pending = false;
            for (int i = 0; i < WaveStream::kBufs; ++i) {
                if (im->prepared[i] && !(im->hdr[i].dwFlags & WHDR_DONE)) {
                    pending = true;
                    break;
                }
            }
            if (!pending) break;
        }
        WaitForSingleObject(im->evt, 20);
        if (im->abort_req.load(std::memory_order_relaxed)) break;
        for (int i = 0; i < WaveStream::kBufs; ++i) {
            if (im->abort_req.load(std::memory_order_relaxed)) break;
            if (!im->prepared[i]) continue;
            if (!(im->hdr[i].dwFlags & WHDR_DONE)) continue;
            if (fade_written) continue;   // 淡出之后不再补缓冲，等队尾播完

            MMRESULT r = waveOutUnprepareHeader(im->hwo, &im->hdr[i], sizeof(WAVEHDR));
            if (r != MMSYSERR_NOERROR && r != WAVERR_STILLPLAYING) {
                im->playing.store(false);
                im->abort_req.store(true);
                break;
            }
            if (r == WAVERR_STILLPLAYING) continue;   // 还没真正还给驱动，下轮再看
            im->prepared[i] = false;
            if (im->abort_req.load(std::memory_order_relaxed)) break;

            if (im->fade_req.load(std::memory_order_relaxed)) {
                im->synth->render_fade(im->buf[i], WaveStream::kFrames);
                fade_written = true;
            } else {
                im->synth->render(im->buf[i], WaveStream::kFrames);
            }
            if (im->abort_req.load(std::memory_order_relaxed)) break;

            r = waveOutPrepareHeader(im->hwo, &im->hdr[i], sizeof(WAVEHDR));
            if (r != MMSYSERR_NOERROR) {
                im->playing.store(false);
                im->abort_req.store(true);
                break;
            }
            im->prepared[i] = true;
            if (im->abort_req.load(std::memory_order_relaxed)) break;

            r = waveOutWrite(im->hwo, &im->hdr[i], sizeof(WAVEHDR));
            if (r != MMSYSERR_NOERROR) {
                im->playing.store(false);
                im->abort_req.store(true);
                break;
            }
        }
    }
    im->playing.store(false);
    bool free_me = false;
    {
        std::lock_guard<std::mutex> lk(im->mu);
        if (im->detached) free_me = true;
        else im->finished = true;
    }
    if (free_me) destroy_wave_stream(im);
    return 0;
}

void shutdown_wave(WaveStream* im) {
    if (!im) return;
    // 先让队列里的缓冲 + 一段淡出自然播完（避免直接 reset 截断波形产生爆音）
    im->fade_req.store(true);
    if (im->evt) SetEvent(im->evt);   // 唤醒等待中的音频线程
    if (im->thread) {
        DWORD w = WaitForSingleObject(im->thread, 1500);
        if (w != WAIT_OBJECT_0) {      // 设备卡住时的硬兜底
            im->abort_req.store(true);
            if (im->hwo) waveOutReset(im->hwo);
            WaitForSingleObject(im->thread, 1000);
        }
        bool main_frees = false;
        {
            std::lock_guard<std::mutex> lk(im->mu);
            if (im->finished) main_frees = true;
            else im->detached = true;   // 线程仍在驱动调用里：退出时自行清理并删除
        }
        if (!main_frees) return;
    }
    destroy_wave_stream(im);
}

bool start_midi_stream(MidiStream*& out, const std::vector<PreviewAudioNote>& notes, std::wstring* err) {
    auto* ms = new MidiStream();
    out = ms;
    auto fail = [&](const wchar_t* what, MMRESULT code) {
        if (err) {
            if (code == 0) *err = what;
            else *err = std::wstring(what) + L"（错误 " + std::to_wstring((unsigned)code) + L"）";
        }
        shutdown_midi(ms);
        out = nullptr;
        return false;
    };

    if (midiOutGetNumDevs() == 0) return fail(L"未检测到系统 MIDI 合成器", 0);
    MMRESULT r = midiOutOpen(&ms->hmo, MIDI_MAPPER, 0, 0, CALLBACK_NULL);
    if (r != MMSYSERR_NOERROR) {
        r = midiOutOpen(&ms->hmo, 0, 0, 0, CALLBACK_NULL);
    }
    if (r != MMSYSERR_NOERROR) return fail(L"无法打开系统 MIDI 合成器", r);

    // 清掉设备上可能残留的旧音，再选 GM 0 号钢琴音色
    midiOutShortMsg(ms->hmo, 0xB0u | (DWORD)kMidiChannel | (120u << 8));
    midiOutShortMsg(ms->hmo, 0xB0u | (DWORD)kMidiChannel | (123u << 8));
    midiOutShortMsg(ms->hmo, 0xB0u | (DWORD)kMidiChannel | (121u << 8));
    midiOutShortMsg(ms->hmo, 0xC0u | (DWORD)kMidiChannel | ((DWORD)kMidiProgram << 8));

    std::vector<MidiEvent> evs;
    evs.reserve(notes.size() * 2);
    int seq = 0;
    int64_t last_us = 0;
    for (const PreviewAudioNote& n : notes) {
        if (n.lane < 0 || n.lane >= 7) continue;
        const int64_t st = n.start_us > 0 ? n.start_us : 0;
        int64_t en = n.end_us > st ? n.end_us : n.start_us + 10000;   // 极短音也给 10ms 发声
        if (en <= st) en = st + 10000;
        const int pitch = kLaneMidi[n.lane];
        evs.push_back({st, pitch, kMidiVelocity, n.lane, seq++, true});
        evs.push_back({en, pitch, 64, n.lane, seq++, false});
        if (en > last_us) last_us = en;
    }
    // 同刻先 off 后 on（同轨重触发不被旧 off 误关）
    std::sort(evs.begin(), evs.end(), [](const MidiEvent& a, const MidiEvent& b) {
        if (a.us != b.us) return a.us < b.us;
        if (a.on != b.on) return !a.on;
        if (a.lane != b.lane) return a.lane < b.lane;
        return a.seq < b.seq;
    });
    ms->events = std::move(evs);
    ms->tail_end_us = ms->events.empty() ? 0 : (last_us + kMidiTailUs);

    if (timeBeginPeriod(1) == TIMERR_NOERROR) ms->timer_raised = true;
    QueryPerformanceFrequency(&ms->freq);
    if (ms->freq.QuadPart <= 0) return fail(L"无法读取系统时钟频率", 0);
    ms->stop_req.store(false);
    QueryPerformanceCounter(&ms->start);
    ms->playing.store(true);
    ms->thread = CreateThread(nullptr, 0, preview_midi_thread, ms, 0, nullptr);
    if (!ms->thread) return fail(L"无法创建音频线程", 0);
    return true;
}

bool start_wave_stream(WaveStream*& out, const std::vector<PreviewAudioNote>& notes, std::wstring* err) {
    auto* im = new WaveStream();
    out = im;
    im->synth = new PreviewSynth(notes);
    auto fail = [&](const wchar_t* what, MMRESULT code) {
        if (err) {
            *err = std::wstring(what) + L"（错误 " + std::to_wstring((unsigned)code) + L"）";
        }
        shutdown_wave(im);
        out = nullptr;
        return false;
    };

    im->evt = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!im->evt) return fail(L"无法创建音频事件", 0);

    WAVEFORMATEX fmt{};
    fmt.wFormatTag = WAVE_FORMAT_PCM;
    fmt.nChannels = 1;
    fmt.nSamplesPerSec = kPreviewSampleRate;
    fmt.wBitsPerSample = 16;
    fmt.nBlockAlign = (WORD)(fmt.nChannels * fmt.wBitsPerSample / 8);
    fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;
    fmt.cbSize = 0;

    MMRESULT r = waveOutOpen(&im->hwo, WAVE_MAPPER, &fmt, (DWORD_PTR)im->evt, 0, CALLBACK_EVENT);
    if (r != MMSYSERR_NOERROR) return fail(L"无法打开音频输出设备", r);

    if (timeBeginPeriod(1) == TIMERR_NOERROR) im->timer_raised = true;

    for (int i = 0; i < WaveStream::kBufs; ++i) {
        im->hdr[i].lpData = reinterpret_cast<LPSTR>(im->buf[i]);
        im->hdr[i].dwBufferLength = (DWORD)(WaveStream::kFrames * sizeof(int16_t));
        r = waveOutPrepareHeader(im->hwo, &im->hdr[i], sizeof(WAVEHDR));
        if (r != MMSYSERR_NOERROR) return fail(L"无法准备音频缓冲", r);
        im->prepared[i] = true;
        im->synth->render(im->buf[i], WaveStream::kFrames);
        r = waveOutWrite(im->hwo, &im->hdr[i], sizeof(WAVEHDR));
        if (r != MMSYSERR_NOERROR) return fail(L"无法写入音频缓冲", r);
    }

    im->fade_req.store(false);
    im->abort_req.store(false);
    im->playing.store(true);
    im->thread = CreateThread(nullptr, 0, preview_wave_thread, im, 0, nullptr);
    if (!im->thread) return fail(L"无法创建音频线程", 0);
    return true;
}

} // namespace

struct PreviewAudio::Impl {
    PreviewAudioBackend backend = PreviewAudioBackend::None;
    MidiStream* midi = nullptr;
    WaveStream* wave = nullptr;
};

PreviewAudio::PreviewAudio() = default;

PreviewAudio::~PreviewAudio() {
    stop();
}

namespace {

// 把预览音符平移到从 start_us 开始的相对时间轴：跨过起点的长音保留剩余时长，
// 已经结束的音直接丢弃（暂停续播 / 拖动进度条定位都走这一处）。
std::vector<PreviewAudioNote> offset_notes(const std::vector<PreviewAudioNote>& notes,
                                           int64_t start_us) {
    if (start_us <= 0) return notes;
    std::vector<PreviewAudioNote> out;
    out.reserve(notes.size());
    for (const PreviewAudioNote& n : notes) {
        const int64_t raw_st = n.start_us > 0 ? n.start_us : 0;
        int64_t raw_en = n.end_us > raw_st ? n.end_us : raw_st + 10000;
        if (raw_en <= start_us) continue;
        PreviewAudioNote m = n;
        m.start_us = std::max<int64_t>(0, raw_st - start_us);
        m.end_us = raw_en - start_us;
        out.push_back(m);
    }
    return out;
}

} // namespace

bool PreviewAudio::start(const std::vector<PreviewAudioNote>& notes, std::wstring* err,
                         PreviewAudioBackend backend, int64_t start_us) {
    stop();
    const std::vector<PreviewAudioNote> shifted = offset_notes(notes, start_us);
    const std::vector<PreviewAudioNote>& src = shifted;
    std::wstring midi_err;
    if (backend == PreviewAudioBackend::Auto || backend == PreviewAudioBackend::MidiSynth) {
        auto* im = new Impl();
        impl_ = im;
        if (start_midi_stream(im->midi, src, &midi_err)) {
            im->backend = PreviewAudioBackend::MidiSynth;
            return true;
        }
        stop();   // 释放部分初始化的 MIDI 资源
        if (backend == PreviewAudioBackend::MidiSynth) {
            if (err) *err = midi_err;
            return false;
        }
    }
    std::wstring wave_err;
    auto* im = new Impl();
    impl_ = im;
    if (start_wave_stream(im->wave, src, &wave_err)) {
        im->backend = PreviewAudioBackend::WaveSynth;
        return true;
    }
    stop();
    if (err) {
        if (!midi_err.empty())
            *err = L"系统 MIDI 合成器：" + midi_err + L"；备用音频设备：" + wave_err;
        else
            *err = wave_err;
    }
    return false;
}

void PreviewAudio::finish() {
    if (!impl_) return;
    if (impl_->backend == PreviewAudioBackend::WaveSynth) {
        stop();   // 波形回退没有自然收尾，走淡出
        return;
    }
    // MIDI：事件线程播完剩余音符后留出释放尾音，再自行结束；设备在下一次 stop() 释放
}

void PreviewAudio::stop() {
    if (!impl_) return;
    Impl* im = impl_;
    impl_ = nullptr;
    if (im->midi) shutdown_midi(im->midi);
    if (im->wave) shutdown_wave(im->wave);
    im->backend = PreviewAudioBackend::None;
    delete im;
}

bool PreviewAudio::playing() const {
    if (!impl_) return false;
    if (impl_->midi) return impl_->midi->playing.load(std::memory_order_relaxed);
    if (impl_->wave) return impl_->wave->playing.load(std::memory_order_relaxed);
    return false;
}

PreviewAudioBackend PreviewAudio::backend() const {
    return impl_ ? impl_->backend : PreviewAudioBackend::None;
}

int64_t PreviewAudio::played_frames() const {
    if (!impl_) return -1;
    if (impl_->midi) {
        const MidiStream* ms = impl_->midi;
        if (ms->freq.QuadPart <= 0) return -1;
        const int64_t us = qpc_elapsed_us(*ms);
        return (int64_t)((double)us * (double)kPreviewSampleRate / 1000000.0);
    }
    if (impl_->wave && impl_->wave->hwo) {
        MMTIME mt{};
        mt.wType = TIME_SAMPLES;
        if (waveOutGetPosition(impl_->wave->hwo, &mt, sizeof(mt)) != MMSYSERR_NOERROR) return -1;
        if (mt.wType == TIME_SAMPLES) return (int64_t)mt.u.sample;
        if (mt.wType == TIME_BYTES) return (int64_t)mt.u.cb / 2;
    }
    return -1;
}

} // namespace xg

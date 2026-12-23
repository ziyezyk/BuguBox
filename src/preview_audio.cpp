// preview_audio.cpp —— 预览播放音频：游戏乐器采样（竖笛 recorder.wav / 吉他 guitar.wav）+ WinMM waveOut 实时混音
#include "preview_audio.h"

#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

#include "instrument_sample.h"

namespace xg {
namespace {

// 轨道 0..6 → C5..B5（与游戏 / 按键发声采样一致，MIDI 72..83）
constexpr double kLaneFreq[7] = {
    523.2511306011972,   // C5
    587.3295358348151,   // D5
    659.2551138257398,   // E5
    698.4564628660078,   // F5
    783.9908719634986,   // G5
    880.0000000000000,   // A5
    987.7666025122483,   // B5
};

inline int64_t us_to_frame(int64_t us) {
    if (us <= 0) return 0;
    return (int64_t)std::llround((long double)us * (long double)kPreviewSampleRate / 1000000.0L);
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

// ---------------------------------------------------------------- PreviewSynth（采样播放器）

PreviewSynth::PreviewSynth(const std::vector<PreviewAudioNote>& notes, Instrument instrument)
    : instrument_(instrument) {
    struct Tmp {
        int64_t on_frame, off_frame;
        int lane, id;
    };
    std::vector<Tmp> tmp;
    tmp.reserve(notes.size());
    int id = 0;
    for (const PreviewAudioNote& n : notes) {
        if (n.lane < 0 || n.lane >= 7) continue;
        const int64_t st = n.start_us > 0 ? n.start_us : 0;
        int64_t en = n.end_us > st ? n.end_us : n.start_us + 10000;   // 极短音也给 10ms 发声
        if (en <= st) en = st + 10000;
        const int64_t f_on = us_to_frame(st);
        int64_t f_off = us_to_frame(en);
        if (f_off <= f_on) f_off = f_on + 1;
        tmp.push_back({f_on, f_off, n.lane, id++});
        total_frames_ = std::max(total_frames_, f_off);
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

int PreviewSynth::release_frames() const {
    return sample_release_frames(instrument_);
}

void PreviewSynth::trigger(int lane, int id) {
    Voice& v = voices_[lane];
    if (v.active) {
        Tail& t = tails_[lane];
        t.active = true;
        t.cursor = v.cursor;
        t.gain = v.gain;
        t.step = v.gain / (double)sample_tail_frames(instrument_);
    }
    v.active = true;
    v.releasing = false;
    v.id = id;
    v.cursor = 0;
    v.gain = 1.0;
    v.release_step = 0.0;
}

void PreviewSynth::release(int lane, int id) {
    Voice& v = voices_[lane];
    if (!v.active || v.id != id || v.releasing) return;
    v.releasing = true;
    v.release_step = v.gain / (double)sample_release_frames(instrument_);
}

void PreviewSynth::render(int16_t* out, int frames) {
    if (!out || frames <= 0) return;
    const std::vector<int16_t>* pcm = sample_pcm(instrument_);
    for (int i = 0; i < frames; ++i, ++pos_frames_) {
        while (next_ < events_.size() && events_[next_].frame <= pos_frames_) {
            const Event& e = events_[next_++];
            if (e.on) trigger(e.lane, e.id);
            else release(e.lane, e.id);
        }
        double mix = 0.0;
        for (int lane = 0; lane < kVoiceCount; ++lane) {
            Voice& v = voices_[lane];
            if (v.active) {
                if (pcm) mix += (double)sample_at(instrument_, *pcm, lane, v.cursor) * v.gain;
                ++v.cursor;
                if (sample_finished(instrument_, v.cursor)) {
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
            Tail& t = tails_[lane];
            if (t.active) {
                if (pcm) mix += (double)sample_at(instrument_, *pcm, lane, t.cursor) * t.gain;
                ++t.cursor;
                t.gain -= t.step;
                if (t.gain <= 0.0 || sample_finished(instrument_, t.cursor)) {
                    t.gain = 0.0;
                    t.active = false;
                }
            }
        }
        if (mix >= 32767.0) out[i] = 32767;
        else if (mix <= -32768.0) out[i] = -32768;
        else out[i] = (int16_t)std::llround(mix);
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

// ---------------------------------------------------------------- PreviewAudio（waveOut 流式输出）

namespace {

struct WaveStream {
    static constexpr int kFrames = 240;   // 10ms @24k，降低预览起音延迟
    static constexpr int kBufs = 4;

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
    // 关闭超时后的所有权交接（mu 保护）：detached 与 finished 互斥，保证只销毁一次。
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
            // 淡出 / 自然收尾后不再补缓冲：等所有已入队缓冲播完再退出（不截断）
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
            if (fade_written) continue;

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
            } else if (im->synth->total_frames() <= 0 ||
                       im->synth->position_frames() >=
                           im->synth->total_frames() + im->synth->release_frames()) {
                // 自然播完（含最后一个音的释放尾音）：不再补缓冲，等队列里剩余缓冲播完自行收尾
                fade_written = true;
                break;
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
    // 先让队列里的缓冲 + 一小段淡出自然播完（避免直接 reset 截断波形产生爆音）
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

bool start_wave_stream(WaveStream*& out, const std::vector<PreviewAudioNote>& notes, Instrument inst,
                       std::wstring* err) {
    auto* im = new WaveStream();
    out = im;
    auto fail = [&](const wchar_t* what, MMRESULT code) {
        if (err) {
            if (code == 0) *err = what;
            else *err = std::wstring(what) + L"（错误 " + std::to_wstring((unsigned)code) + L"）";
        }
        shutdown_wave(im);
        out = nullptr;
        return false;
    };

    if (!sample_pcm(inst)) {
        const std::wstring what =
            std::wstring(L"缺少游戏音色采样（") + sample_spec(inst).file + L"）";
        return fail(what.c_str(), 0);
    }
    im->synth = new PreviewSynth(notes, inst);

    im->evt = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!im->evt) return fail(L"无法创建音频事件", (MMRESULT)GetLastError());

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
    if (!im->thread) return fail(L"无法创建音频线程", (MMRESULT)GetLastError());
    return true;
}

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

struct PreviewAudio::Impl {
    PreviewAudioBackend backend = PreviewAudioBackend::None;
    WaveStream* wave = nullptr;
};

PreviewAudio::PreviewAudio() = default;

PreviewAudio::~PreviewAudio() {
    stop();
}

bool PreviewAudio::start(const std::vector<PreviewAudioNote>& notes, std::wstring* err,
                         PreviewAudioBackend backend, int64_t start_us, Instrument instrument) {
    stop();
    if (backend == PreviewAudioBackend::None) {
        if (err) *err = L"未指定音频输出后端";
        return false;
    }
    const std::vector<PreviewAudioNote> shifted = offset_notes(notes, start_us);
    auto* im = new Impl();
    impl_ = im;
    std::wstring wave_err;
    if (start_wave_stream(im->wave, shifted, instrument, &wave_err)) {
        im->backend = PreviewAudioBackend::Sample;
        return true;
    }
    stop();
    if (err) *err = wave_err;
    return false;
}

void PreviewAudio::finish() {
    // 采样播放：事件线程播完剩余音符与释放尾音后自行停下；设备在下一次 stop() 释放
}

void PreviewAudio::stop() {
    if (!impl_) return;
    Impl* im = impl_;
    impl_ = nullptr;
    if (im->wave) shutdown_wave(im->wave);
    im->backend = PreviewAudioBackend::None;
    delete im;
}

bool PreviewAudio::playing() const {
    if (!impl_ || !impl_->wave) return false;
    return impl_->wave->playing.load(std::memory_order_relaxed);
}

PreviewAudioBackend PreviewAudio::backend() const {
    return impl_ ? impl_->backend : PreviewAudioBackend::None;
}

int64_t PreviewAudio::played_frames() const {
    if (!impl_ || !impl_->wave) return -1;
    WaveStream* w = impl_->wave;
    // 持 mu 检查并调用：音频线程收尾（detached）或主线程销毁（finished）后 hwo 可能已关闭，
    // 无锁读取会与 destroy_wave_stream() 竞争；持锁期间线程无法进入收尾销毁分支。
    std::lock_guard<std::mutex> lk(w->mu);
    if (w->detached || w->finished || !w->hwo) return -1;
    MMTIME mt{};
    mt.wType = TIME_SAMPLES;
    if (waveOutGetPosition(w->hwo, &mt, sizeof(mt)) != MMSYSERR_NOERROR) return -1;
    if (mt.wType == TIME_SAMPLES) return (int64_t)mt.u.sample;
    if (mt.wType == TIME_BYTES) return (int64_t)mt.u.cb / 2;
    return -1;
}

} // namespace xg

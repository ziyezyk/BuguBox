// lane_sound.cpp —— 未对齐独立打谱的按键发声（游戏乐器采样：竖笛 / 吉他 + WinMM waveOut 混音）
//
// 采样与 BuguTunes 一致（24000Hz / 16bit / 单声道，各 7 个键位）：
//   - 竖笛 recorder.wav：每音 1.6 秒；起音 0–0.4s 只播一次，之后在 0.4–1.56s 循环延音；松开 80ms 淡出。
//   - 吉他 guitar.wav：每和弦 2.8 秒；单次拨弦自然衰减、不循环；松键不截断，切音 / 重触发 15ms 淡出。
//   - 单声部抢占：新按键 / 重触发把其余键位声部（含淡出中与尾音）在 10–15ms 内快速淡出，只留最新音；
//     同一批新增的多个位（折叠同刻 / 和音）同批起音、互不抢占。mask 仍表示按住态，被抢占键松开不会自动恢复。
// 采样作为 RCDATA（资源 ID 101 / 102）编进 exe，同时保留 res/*.wav 作为测试 / 兜底回退。
#include "lane_sound.h"

#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "instrument_sample.h"

namespace xg {
namespace {

constexpr int kBlockFrames = 240;                       // 10ms 一块，降低按键延迟
constexpr int kBufferCount = 4;

// 0..6 → 采样槽位基准音高 C5..B5（MIDI 72..83；吉他和弦按槽位原样播放，不按音高变调）
constexpr int kKeyPitch[kLaneSoundKeys] = {72, 74, 76, 77, 79, 81, 83};

constexpr int kErrNoSample = 2;   // 内嵌 / 外部采样均缺失

} // namespace

int lane_sound_pitch(int key_index) {
    return (key_index >= 0 && key_index < kLaneSoundKeys) ? kKeyPitch[key_index] : -1;
}

struct LaneSound::Impl {
    struct Voice {
        bool  active = false;
        bool  releasing = false;
        long long cursor = 0;
        double gain = 0.0;
        double release_step = 0.0;
    };
    struct Tail {              // 旧声快速淡出尾音（重新起音时不爆音）
        bool  active = false;
        long long cursor = 0;
        double gain = 0.0;
        double step = 0.0;
    };

    Instrument inst = Instrument::Recorder;

    CRITICAL_SECTION cs{};
    Voice voice[kLaneSoundKeys];
    Tail  tail[kLaneSoundKeys];
    unsigned mask = 0;

    HWAVEOUT wave_out = nullptr;
    HANDLE   wave_event = nullptr;
    HANDLE   thread = nullptr;
    bool     quit = false;
    bool     tried = false;
    bool     open_ok = false;
    int      last_error = 0;

    Impl() { InitializeCriticalSection(&cs); }
    ~Impl() { DeleteCriticalSection(&cs); }

    static DWORD WINAPI thread_proc(LPVOID param) {
        return static_cast<Impl*>(param)->audio_loop();
    }

    int read_sample(int key, long long cursor, const std::vector<int16_t>* pcm) const {
        return pcm ? sample_at(inst, *pcm, key, cursor) : 0;
    }

    // 必须在锁内调用：开始新的一轮起音，旧的还在发声则移入尾音快速淡出
    void start_voice_locked(int key) {
        Voice& v = voice[key];
        if (v.active) {
            Tail& t = tail[key];
            t.active = true;
            t.cursor = v.cursor;
            t.gain = v.gain;
            t.step = v.gain / (double)sample_tail_frames(inst);
        }
        v.active = true;
        v.releasing = false;
        v.cursor = 0;
        v.gain = 1.0;
        v.release_step = 0.0;
    }

    void stop_voice_fast_locked(int key) {
        Voice& v = voice[key];
        if (!v.active) return;
        Tail& t = tail[key];
        t.active = true;
        t.cursor = v.cursor;
        t.gain = v.gain;
        t.step = v.gain / (double)sample_tail_frames(inst);
        v.active = false;
        v.releasing = false;
        v.gain = 0.0;
        v.release_step = 0.0;
    }

    // 单声部抢占：把某键位正在发声 / 已松开淡出的声部以及旧尾音在 10–15ms 内快速淡出。
    // 不改变 mask（按住态），因此松开该键时不会自动恢复，需再次按下才重新起音。
    void fade_voice_fast_locked(int key) {
        const double frames = (double)sample_tail_frames(inst);
        Voice& v = voice[key];
        if (v.active) {
            const double fast = v.gain / frames;
            if (!v.releasing) {
                v.releasing = true;
                v.release_step = fast;
            } else if (v.release_step < fast) {
                v.release_step = fast;   // 竖笛 80ms 释放中再被抢占 → 加速到 10ms
            }
        }
        Tail& t = tail[key];
        if (t.active) {
            const double fast = t.gain / frames;
            if (t.step < fast) t.step = fast;
        }
    }

    // 抢占除 keep（本批新起音的键位集合）以外的全部声部 / 尾音
    void preempt_others_locked(unsigned keep) {
        for (int k = 0; k < kLaneSoundKeys; ++k)
            if ((keep & (1u << k)) == 0) fade_voice_fast_locked(k);
    }

    void fill_block(int16_t* dst, int frames) {
        EnterCriticalSection(&cs);
        // 采样 PCM 为线程安全静态缓存，锁内取一次即可（inst 的读写都在锁内）
        const std::vector<int16_t>* pcm = sample_pcm(inst);
        for (int i = 0; i < frames; ++i) {
            double sum = 0.0;
            for (int k = 0; k < kLaneSoundKeys; ++k) {
                Voice& v = voice[k];
                if (v.active) {
                    sum += (double)read_sample(k, v.cursor, pcm) * v.gain;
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
                Tail& t = tail[k];
                if (t.active) {
                    sum += (double)read_sample(k, t.cursor, pcm) * t.gain;
                    ++t.cursor;
                    t.gain -= t.step;
                    if (t.gain <= 0.0 || sample_finished(inst, t.cursor)) {
                        t.gain = 0.0;
                        t.active = false;
                    }
                }
            }
            if (sum > 32767.0) sum = 32767.0;
            if (sum < -32768.0) sum = -32768.0;
            dst[i] = (int16_t)std::lround(sum);
        }
        LeaveCriticalSection(&cs);
    }

    DWORD audio_loop() {
        int16_t buffers[kBufferCount][kBlockFrames] = {};
        WAVEHDR headers[kBufferCount] = {};
        for (int b = 0; b < kBufferCount; ++b) {
            headers[b].lpData = reinterpret_cast<LPSTR>(buffers[b]);
            headers[b].dwBufferLength = kBlockFrames * (DWORD)sizeof(int16_t);
            headers[b].dwFlags = WHDR_DONE;
        }
        for (;;) {
            EnterCriticalSection(&cs);
            const bool stop = quit;
            LeaveCriticalSection(&cs);
            if (stop) break;

            bool queued_any = false;
            for (int b = 0; b < kBufferCount; ++b) {
                if ((headers[b].dwFlags & WHDR_DONE) == 0) continue;
                if (headers[b].dwFlags & WHDR_PREPARED)
                    waveOutUnprepareHeader(wave_out, &headers[b], sizeof(WAVEHDR));
                fill_block(buffers[b], kBlockFrames);
                headers[b].dwFlags = 0;
                headers[b].dwBufferLength = kBlockFrames * (DWORD)sizeof(int16_t);
                if (waveOutPrepareHeader(wave_out, &headers[b], sizeof(WAVEHDR)) == MMSYSERR_NOERROR &&
                    waveOutWrite(wave_out, &headers[b], sizeof(WAVEHDR)) == MMSYSERR_NOERROR) {
                    queued_any = true;
                } else {
                    headers[b].dwFlags |= WHDR_DONE;
                }
            }
            if (!queued_any) WaitForSingleObject(wave_event, 10);
        }
        waveOutReset(wave_out);
        for (int b = 0; b < kBufferCount; ++b) {
            if (headers[b].dwFlags & WHDR_PREPARED)
                waveOutUnprepareHeader(wave_out, &headers[b], sizeof(WAVEHDR));
        }
        return 0;
    }
};

LaneSound::LaneSound() : impl_(new Impl()) {}

LaneSound::~LaneSound() {
    close();
    delete impl_;
    impl_ = nullptr;
}

void LaneSound::set_instrument(Instrument instrument) {
    if (!impl_) return;
    Impl& im = *impl_;
    EnterCriticalSection(&im.cs);
    if (im.inst != instrument) {
        for (int k = 0; k < kLaneSoundKeys; ++k) {
            im.voice[k] = Impl::Voice{};
            im.tail[k] = Impl::Tail{};
        }
        im.mask = 0;
        im.inst = instrument;
        if (im.wave_out == nullptr) {
            im.tried = false;
            im.open_ok = false;
            im.last_error = 0;
        }
    }
    LeaveCriticalSection(&im.cs);
}

Instrument LaneSound::instrument() const {
    return impl_ ? impl_->inst : Instrument::Recorder;
}

bool LaneSound::open() {
    if (!impl_) return false;
    Impl& im = *impl_;
    EnterCriticalSection(&im.cs);
    if (im.wave_out) { LeaveCriticalSection(&im.cs); return true; }
    if (im.tried && !im.open_ok) { LeaveCriticalSection(&im.cs); return false; }
    LeaveCriticalSection(&im.cs);

    // im.inst 只在临界区内读写；采样缓存由 sample_pcm 自身静态初始化的线程安全保证。
    const std::vector<int16_t>* pcm = nullptr;
    EnterCriticalSection(&im.cs);
    pcm = sample_pcm(im.inst);
    LeaveCriticalSection(&im.cs);
    if (!pcm) {
        EnterCriticalSection(&im.cs);
        im.tried = true;
        im.open_ok = false;
        im.last_error = kErrNoSample;
        LeaveCriticalSection(&im.cs);
        return false;
    }

    WAVEFORMATEX fmt{};
    fmt.wFormatTag = WAVE_FORMAT_PCM;
    fmt.nChannels = 1;
    fmt.nSamplesPerSec = kSampleRate;
    fmt.wBitsPerSample = 16;
    fmt.nBlockAlign = 2;
    fmt.nAvgBytesPerSec = kSampleRate * 2;
    fmt.cbSize = 0;

    HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!ev) {
        EnterCriticalSection(&im.cs);
        im.tried = true;
        im.open_ok = false;
        im.last_error = (int)GetLastError();
        LeaveCriticalSection(&im.cs);
        return false;
    }
    HWAVEOUT h = nullptr;
    const MMRESULT r = waveOutOpen(&h, WAVE_MAPPER, &fmt, reinterpret_cast<DWORD_PTR>(ev), 0, CALLBACK_EVENT);
    if (r != MMSYSERR_NOERROR || !h) {
        CloseHandle(ev);
        EnterCriticalSection(&im.cs);
        im.tried = true;
        im.open_ok = false;
        im.last_error = (int)r;
        LeaveCriticalSection(&im.cs);
        return false;
    }

    EnterCriticalSection(&im.cs);
    im.wave_out = h;
    im.wave_event = ev;
    im.quit = false;
    im.mask = 0;
    for (int k = 0; k < kLaneSoundKeys; ++k) {
        im.voice[k] = Impl::Voice{};
        im.tail[k] = Impl::Tail{};
    }
    LeaveCriticalSection(&im.cs);

    HANDLE th = CreateThread(nullptr, 0, &Impl::thread_proc, &im, 0, nullptr);
    if (!th) {
        const DWORD err = GetLastError();
        waveOutReset(h);
        waveOutClose(h);
        CloseHandle(ev);
        EnterCriticalSection(&im.cs);
        im.wave_out = nullptr;
        im.wave_event = nullptr;
        im.tried = true;
        im.open_ok = false;
        im.last_error = (int)err;
        LeaveCriticalSection(&im.cs);
        return false;
    }
    EnterCriticalSection(&im.cs);
    im.thread = th;
    im.tried = true;
    im.open_ok = true;
    im.last_error = 0;
    LeaveCriticalSection(&im.cs);
    return true;
}

void LaneSound::close() {
    if (!impl_) return;
    Impl& im = *impl_;
    EnterCriticalSection(&im.cs);
    im.quit = true;
    HANDLE th = im.thread;
    HANDLE ev = im.wave_event;
    if (ev) SetEvent(ev);
    LeaveCriticalSection(&im.cs);
    if (th) {
        // 必须等音频线程真正退出后再关闭它正在使用的 wave_out / wave_event / 线程句柄：
        // 超时后强行关闭会造成 use-after-close（驱动卡死时线程仍在 waveOut 调用里）。
        // quit 已置位并 SetEvent 唤醒，正常 10ms 内退出；无限等待保证句柄生命周期安全。
        WaitForSingleObject(th, INFINITE);
        CloseHandle(th);
        EnterCriticalSection(&im.cs);
        im.thread = nullptr;
        LeaveCriticalSection(&im.cs);
    }
    EnterCriticalSection(&im.cs);
    HWAVEOUT h = im.wave_out;
    im.wave_out = nullptr;
    im.wave_event = nullptr;
    im.mask = 0;
    for (int k = 0; k < kLaneSoundKeys; ++k) {
        im.voice[k] = Impl::Voice{};
        im.tail[k] = Impl::Tail{};
    }
    LeaveCriticalSection(&im.cs);
    if (h) {
        waveOutReset(h);
        waveOutClose(h);
    }
    if (ev) CloseHandle(ev);
    EnterCriticalSection(&im.cs);
    im.tried = false;
    im.open_ok = false;
    im.quit = false;
    LeaveCriticalSection(&im.cs);
}

bool LaneSound::ready() const {
    if (!impl_) return false;
    Impl& im = *impl_;
    EnterCriticalSection(&im.cs);
    const bool ok = im.open_ok && im.wave_out != nullptr;
    LeaveCriticalSection(&im.cs);
    return ok;
}

int LaneSound::last_error() const {
    return impl_ ? impl_->last_error : 0;
}

void LaneSound::note_on(int key_index) {
    if (key_index < 0 || key_index >= kLaneSoundKeys) return;
    if (!open()) return;
    Impl& im = *impl_;
    EnterCriticalSection(&im.cs);
    const unsigned bit = 1u << key_index;
    if ((im.mask & bit) == 0) {
        im.preempt_others_locked(bit);   // 单声部抢占：其余键位 10–15ms 淡出
        im.start_voice_locked(key_index);
        im.mask |= bit;
    }
    LeaveCriticalSection(&im.cs);
}

void LaneSound::note_off(int key_index) {
    if (key_index < 0 || key_index >= kLaneSoundKeys) return;
    if (!impl_) return;
    Impl& im = *impl_;
    EnterCriticalSection(&im.cs);
    const unsigned bit = 1u << key_index;
    if (im.mask & bit) {
        im.mask &= ~bit;
        if (im.inst == Instrument::Guitar) {
            // 吉他：松键不截断，拨弦余音自然衰减（2.8s）；仅清按住态，重按重新起音
            LeaveCriticalSection(&im.cs);
            return;
        }
        Impl::Voice& v = im.voice[key_index];
        if (v.active && !v.releasing) {
            v.releasing = true;
            v.release_step = v.gain / (double)sample_release_frames(im.inst);
        }
    }
    LeaveCriticalSection(&im.cs);
}

void LaneSound::retrigger_mask(unsigned keys) {
    keys &= (1u << kLaneSoundKeys) - 1u;
    if (!keys) return;
    if (!open()) return;
    Impl& im = *impl_;
    EnterCriticalSection(&im.cs);
    im.preempt_others_locked(keys);      // 本批键位一起起音，其余声部淡出
    for (int k = 0; k < kLaneSoundKeys; ++k) {
        const unsigned bit = 1u << k;
        if ((keys & bit) == 0) continue;
        im.start_voice_locked(k);
        im.mask |= bit;
    }
    LeaveCriticalSection(&im.cs);
}

void LaneSound::retrigger(int key_index) {
    if (key_index < 0 || key_index >= kLaneSoundKeys) return;
    retrigger_mask(1u << key_index);
}

void LaneSound::set_mask(unsigned want) {
    want &= (1u << kLaneSoundKeys) - 1u;
    if (!impl_) return;
    Impl& im = *impl_;
    const unsigned cur = sounding_mask();
    const unsigned add = want & ~cur;
    const unsigned rem = cur & ~want;
    if (add && !open()) {
        // 打不开输出：仍按原逻辑清掉被移除键位的按住态
        for (int i = 0; i < kLaneSoundKeys; ++i)
            if (rem & (1u << i)) note_off(i);
        return;
    }
    EnterCriticalSection(&im.cs);
    for (int i = 0; i < kLaneSoundKeys; ++i) {
        const unsigned bit = 1u << i;
        if ((rem & bit) == 0) continue;
        // 与 note_off 相同：竖笛 80ms 松开淡出；吉他仅清按住态、余音自然衰减
        if (im.inst == Instrument::Recorder) {
            Impl::Voice& v = im.voice[i];
            if (v.active && !v.releasing) {
                v.releasing = true;
                v.release_step = v.gain / (double)sample_release_frames(im.inst);
            }
        }
    }
    if (add) {
        // 同一批新增位（折叠同刻 / 和音）一起起音，其余旧声部被抢占淡出
        im.preempt_others_locked(add);
        for (int i = 0; i < kLaneSoundKeys; ++i) {
            const unsigned bit = 1u << i;
            if ((add & bit) == 0) continue;
            im.start_voice_locked(i);
        }
    }
    im.mask = want;
    LeaveCriticalSection(&im.cs);
}

void LaneSound::all_off() {
    if (!impl_) return;
    Impl& im = *impl_;
    EnterCriticalSection(&im.cs);
    for (int k = 0; k < kLaneSoundKeys; ++k) im.stop_voice_fast_locked(k);
    im.mask = 0;
    LeaveCriticalSection(&im.cs);
}

bool LaneSound::sounding(int key_index) const {
    if (key_index < 0 || key_index >= kLaneSoundKeys) return false;
    if (!impl_) return false;
    Impl& im = *impl_;
    EnterCriticalSection(&im.cs);
    const bool on = (im.mask & (1u << key_index)) != 0;
    LeaveCriticalSection(&im.cs);
    return on;
}

unsigned LaneSound::sounding_mask() const {
    if (!impl_) return 0;
    Impl& im = *impl_;
    EnterCriticalSection(&im.cs);
    const unsigned m = im.mask;
    LeaveCriticalSection(&im.cs);
    return m;
}

int LaneSound::active_voice_count() const {
    if (!impl_) return 0;
    Impl& im = *impl_;
    EnterCriticalSection(&im.cs);
    int n = 0;
    for (int k = 0; k < kLaneSoundKeys; ++k)
        if (im.voice[k].active && !im.voice[k].releasing) ++n;
    LeaveCriticalSection(&im.cs);
    return n;
}

} // namespace xg

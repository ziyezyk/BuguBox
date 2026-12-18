// lane_sound.cpp —— 未对齐独立打谱的按键 MIDI 发声（WinMM midiOut，GM 0 钢琴）
#include "lane_sound.h"

#include <windows.h>
#include <mmsystem.h>

namespace xg {
namespace {

// 0..6 → MIDI 60/62/64/65/67/69/71（C4..B4 白键，与预览音频同一套映射）
constexpr int kKeyPitch[kLaneSoundKeys] = {60, 62, 64, 65, 67, 69, 71};

inline HMIDIOUT as_handle(void* p) { return static_cast<HMIDIOUT>(p); }

} // namespace

int lane_sound_pitch(int key_index) {
    return (key_index >= 0 && key_index < kLaneSoundKeys) ? kKeyPitch[key_index] : -1;
}

LaneSound::~LaneSound() { close(); }

bool LaneSound::open() {
    if (hmo_) return true;
    if (tried_ && !open_ok_) return false;   // 上次打开失败：不在每次按键时重试卡顿
    tried_ = true;
    HMIDIOUT h = nullptr;
    const MMRESULT r = midiOutOpen(&h, MIDI_MAPPER, 0, 0, CALLBACK_NULL);
    last_error_ = (int)r;
    if (r != MMSYSERR_NOERROR || !h) {
        open_ok_ = false;
        return false;
    }
    // GM 0 原声钢琴音色 + 关掉该通道全部发声/控制器残留，避免复用设备时带出旧音
    midiOutShortMsg(h, 0xC0u | (DWORD)kMidiChannel | ((DWORD)kPianoProgram << 8));
    midiOutShortMsg(h, 0xB0u | (DWORD)kMidiChannel | (123u << 8));
    hmo_ = h;
    open_ok_ = true;
    return true;
}

void LaneSound::close() {
    if (hmo_) {
        all_off();
        midiOutReset(as_handle(hmo_));
        midiOutClose(as_handle(hmo_));
        hmo_ = nullptr;
    }
    mask_ = 0;
    open_ok_ = false;
    tried_ = false;
}

void LaneSound::note_on(int key_index) {
    if (key_index < 0 || key_index >= kLaneSoundKeys) return;
    const unsigned bit = 1u << key_index;
    if (mask_ & bit) return;                 // 同键已在发声：不重复触发
    if (!open()) return;
    mask_ |= bit;
    const DWORD pitch = (DWORD)lane_sound_pitch(key_index);
    midiOutShortMsg(as_handle(hmo_),
                    0x90u | (DWORD)kMidiChannel | (pitch << 8) | ((DWORD)kVelocity << 16));
}

void LaneSound::note_off(int key_index) {
    if (key_index < 0 || key_index >= kLaneSoundKeys) return;
    const unsigned bit = 1u << key_index;
    if (!(mask_ & bit)) return;              // 未发声：无动作
    mask_ &= ~bit;
    if (!hmo_) return;
    const DWORD pitch = (DWORD)lane_sound_pitch(key_index);
    midiOutShortMsg(as_handle(hmo_), 0x80u | (DWORD)kMidiChannel | (pitch << 8) | (64u << 16));
}

void LaneSound::set_mask(unsigned want) {
    want &= (1u << kLaneSoundKeys) - 1u;
    for (int i = 0; i < kLaneSoundKeys; ++i) {
        const unsigned bit = 1u << i;
        const bool w = (want & bit) != 0;
        const bool c = (mask_ & bit) != 0;
        if (w && !c) note_on(i);
        else if (!w && c) note_off(i);
    }
}

void LaneSound::all_off() {
    if (hmo_ && mask_) {
        for (int i = 0; i < kLaneSoundKeys; ++i) {
            if (!(mask_ & (1u << i))) continue;
            const DWORD pitch = (DWORD)kKeyPitch[i];
            midiOutShortMsg(as_handle(hmo_),
                            0x80u | (DWORD)kMidiChannel | (pitch << 8) | (64u << 16));
        }
    }
    mask_ = 0;
}

bool LaneSound::sounding(int key_index) const {
    return key_index >= 0 && key_index < kLaneSoundKeys && (mask_ & (1u << key_index)) != 0;
}

} // namespace xg

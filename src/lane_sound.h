// lane_sound.h —— 跟弹层「识别失败（未对齐游戏）」独立打谱时的按键 MIDI 发声
//
// 规则：
//   - 键帽识别失败 / 未对齐游戏（g_L.aligned = false）：叠加层仍可按谱面独立打谱，
//     玩家每按下一个轨道键，调用系统 MIDI（MIDI_MAPPER → Microsoft GS Wavetable
//     Synth，GM 0 原声钢琴）发出对应白键音，松开即停；按住期间持续发声。
//   - 识别成功 / 已对齐游戏（g_L.aligned = true）：游戏自己会为按键发声，
//     叠加层必须保持静音，绝不叠加发声。
#pragma once

namespace xg {

constexpr int kLaneSoundKeys = 7;

// 物理键在 7 键序列中的位置 0..6 → GM 音高（C4 D4 E4 F4 G4 A4 B4 =
// 60 62 64 65 67 69 71，与预览音频 / MIDI 导入的 C4 白键一致）；越界返回 -1。
int lane_sound_pitch(int key_index);

// 折叠谱按键发声的原始音级掩码：bit i = 原始音级 i 发声。
//   - 命中显示轨上的音符时：返回 hit_lanes（各命中音符的原始音级集合，可能多个）；
//   - 空按（未命中任何音符）时：回退到玩家按下的物理键位置 phys_key，
//     保证未对齐独立打谱时每次按键都有声音反馈。
// 只保留 0..6 内有效位；越界 / 0 返回 0。
inline unsigned lane_sound_press_mask(unsigned hit_lanes, int phys_key) {
    const unsigned valid = (1u << kLaneSoundKeys) - 1u;
    if (hit_lanes) return hit_lanes & valid;
    if (phys_key < 0 || phys_key >= kLaneSoundKeys) return 0u;
    return 1u << phys_key;
}

// 是否允许叠加层发声：只有未对齐游戏（识别失败）且非手动对齐 / 演示 / 自动弹奏时
// 才出声；已对齐游戏时无论其它开关如何一律静音（游戏自带声音）。
inline bool lane_sound_enabled(bool aligned, bool manual_mode, bool demo, bool auto_play) {
    return !aligned && !manual_mode && !demo && !auto_play;
}

// 7 键 MIDI 键盘输出：每键单音，按下 note-on / 松开 note-off；同键重复按下不叠加。
class LaneSound {
public:
    static constexpr int kPianoProgram = 0;   // GM 0 = Acoustic Grand Piano
    static constexpr int kMidiChannel  = 0;
    static constexpr int kVelocity     = 100;

    LaneSound() = default;
    ~LaneSound();
    LaneSound(const LaneSound&) = delete;
    LaneSound& operator=(const LaneSound&) = delete;

    // 惰性打开 MIDI 输出并选钢琴音色；失败后本次会话不再反复尝试（close 后可重开）
    bool open();
    void close();                     // all_off + 重置并关闭设备
    bool ready() const { return hmo_ != nullptr; }
    int  last_error() const { return last_error_; }   // MMRESULT，0 = 成功

    void note_on(int key_index);
    void note_off(int key_index);
    // 把正在发声的集合调整为 want（bit i = 原始音级 i 应发声）：
    // 新出现的位 note-on，消失的位 note-off；未变化的位保持不动。
    void set_mask(unsigned want);
    void all_off();                   // 松开所有正在发声的键（暂停 / 曲终 / 退出 / 切到已对齐）
    bool sounding(int key_index) const;
    unsigned sounding_mask() const { return mask_; }

private:
    void*    hmo_ = nullptr;          // HMIDIOUT（头文件不引入 winmm）
    unsigned mask_ = 0;               // 正在发声的物理键位（bit i = key_index i）
    bool     tried_ = false;          // 已尝试打开（失败不反复重试）
    bool     open_ok_ = false;
    int      last_error_ = 0;
};

} // namespace xg

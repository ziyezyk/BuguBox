// lane_sound.h —— 跟弹层「识别失败（未对齐游戏）」独立打谱时的按键发声
//
// 规则：
//   - 键帽识别失败 / 未对齐游戏（g_L.aligned = false）：叠加层仍可按谱面独立打谱，
//     玩家每按下一个轨道键（以及未对齐时的自动弹奏）即用谱面所选乐器采样发声
//     （竖笛 recorder.wav / 吉他 guitar.wav），绝不叠加游戏自身的声音。
//   - 竖笛：7 音各 1.6 秒，起音 0–0.4s 只播一次，按住期间在 0.4–1.56s 循环延音，松开 80ms 淡出。
//   - 吉他：7 个和弦各 2.8 秒，单次拨弦自然衰减、不循环；松键不截断，切音 / 重新起音 15ms 淡出。
//   - 单声部抢占（位对齐弹奏）：任何新按键 / 重触发都会把其余键位正在发声与淡出的声部
//     在 10–15ms 内快速淡出，只保留最新按下的音；同一次触发批次内的多键（如折叠同刻）仍同时起音。
//     被抢占的键位保留按住态（mask），松开后不会自动恢复发声，再次按下才重新起音。
//   - 识别成功 / 已对齐游戏（g_L.aligned = true）：游戏自己会为按键发声，
//     叠加层必须保持静音，绝不叠加发声。
#pragma once

#include "score.h"

namespace xg {

constexpr int kLaneSoundKeys = 7;

// 物理键在 7 键序列中的位置 0..6 → 采样槽位基准音高（C5 D5 E5 F5 G5 A5 B5，
// MIDI 72 74 76 77 79 81 83，与 BuguTunes 竖笛采样槽位一致）；吉他和弦按槽位
// 原样播放、不按音高变调；越界返回 -1。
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

// 是否允许叠加层发声：只有未对齐游戏（识别失败）且非手动对齐 / 演示时才出声；
// 未对齐状态下自动弹奏同样由叠加层按谱面音色发声（此时不向游戏注入按键）。
// 已对齐游戏时无论其它开关如何一律静音（游戏自带声音）。
inline bool lane_sound_enabled(bool aligned, bool manual_mode, bool demo) {
    return !aligned && !manual_mode && !demo;
}

// 7 键采样键盘输出：内部用 WinMM waveOut 混音内嵌的乐器采样，每键一条独立声；
// 按谱面音色（竖笛 / 吉他）选择播放规则；Hold 状态的判定与重触发逻辑两类乐器共用。
class LaneSound {
public:
    LaneSound();
    ~LaneSound();
    LaneSound(const LaneSound&) = delete;
    LaneSound& operator=(const LaneSound&) = delete;

    // 切换乐器采样（竖笛 / 吉他）；未打开时记下，已打开时立即切换并停掉旧音
    void set_instrument(Instrument instrument);
    Instrument instrument() const;

    // 惰性打开音频输出并加载采样；失败后本次会话不再反复尝试（close 后可重开）
    bool open();
    void close();                     // all_off + 停止线程并关闭设备
    bool ready() const;
    int  last_error() const;          // MMRESULT，0 = 成功

    // 单声部抢占：新按下的键立即发声，其余键位声部快速淡出（10–15ms）；
    // 竖笛松键 80ms 淡出；吉他松键仅清按住态，余音自然衰减直到被下一次起音抢占。
    void note_on(int key_index);
    void note_off(int key_index);   // 竖笛：80ms 淡出；吉他：仅清按住态，声音自然余音
    // 同键强制重新起音：该位已在发声也从头重播采样（旧声快速淡出），其余键位声部被抢占淡出。
    void retrigger(int key_index);
    // 同批次重触发多个键位（折叠谱同刻 / 同音级叠按）：这批键位一起重新起音并抢占其余声部。
    void retrigger_mask(unsigned keys);
    // 把正在发声的集合调整为 want（bit i = 原始音级 i 应发声）：
    // 新出现的位同批一起起音并抢占其余旧声部，消失的位 note-off；未变化的位保持不动。
    void set_mask(unsigned want);
    void all_off();                   // 松开所有正在发声的键（暂停 / 曲终 / 退出 / 切到已对齐）
    bool sounding(int key_index) const;   // 按住态（mask）；被抢占但未松开的键仍为 true
    unsigned sounding_mask() const;
    // 当前处于持续发声（非淡出）状态的声部数：单声部抢占后最多 1（同批和弦 / 折叠同刻除外）
    int active_voice_count() const;

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

} // namespace xg

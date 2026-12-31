// defense_input.h —— 布谷御环键盘方向合成（四键 → 8 方向）
//
// 规则（与布谷传说 / 布谷接盘不同，布谷御环用四键组合出 8 个方向）：
//   - 上 W / 下 S 共用纵轴，左 A / 右 D 共用横轴；两轴各自独立决定 -1/0/+1。
//   - 同轴两键同时按住：按下时间晚的胜出（先按的立即被覆盖）；
//     两键按下时间完全相同（同一时刻 / 同一帧，或测试合成）→ 该轴抵消为 0。
//   - 两轴合成：四角 = 相邻两键；某一轴抵消时保留另一轴（如 A+W+D 同刻 → W 向上）；
//     两轴都为 0（全松开 / W+S 同刻 / A+D 同刻 / 四键同刻）→ 不产生新方向，盾牌保持之前角度。
//   - 组合只依赖当前按住集合与按下时间戳：松开冲突中的后按键会回落到仍按住的另一键。
//   - 按住时的系统自动重复按下不得刷新按下时间（由调用方保证只记录 up→down 的边沿）。
#pragma once

#include <cmath>

namespace xg {

enum DefenseKeyIndex {
    kDefenseKeyUp = 0,
    kDefenseKeyDown = 1,
    kDefenseKeyLeft = 2,
    kDefenseKeyRight = 3,
    kDefenseKeyCount = 4,
};

// 四个方向键的按住态与按下时刻（qpc us；仅按下边沿写入，0 表示未按住）
struct DefenseKeyState {
    bool down[kDefenseKeyCount] = {false, false, false, false};
    long long down_at[kDefenseKeyCount] = {0, 0, 0, 0};
};

// 单轴方向：-1 = 负向（上 / 左），+1 = 正向（下 / 右），0 = 无输入或同刻冲突抵消。
inline int defense_axis_dir(bool neg, long long neg_at, bool pos, long long pos_at) {
    if (!neg && !pos) return 0;
    if (neg && !pos) return -1;
    if (!neg && pos) return 1;
    if (neg_at == pos_at) return 0;     // 绝对同时：抵消，保持该轴中立
    return pos_at > neg_at ? 1 : -1;    // 后按下的胜出
}

// 由四键状态求出盾牌中心角（弧度，0 = 12 点、顺时针；上 0、右上 π/4、右 π/2 …）。
// 返回 false 表示结果中立（无键或冲突抵消），调用方应保持之前的盾牌角度不变。
inline bool defense_key_angle(const DefenseKeyState& s, float* ang_out) {
    const int dy = defense_axis_dir(s.down[kDefenseKeyUp], s.down_at[kDefenseKeyUp],
                                    s.down[kDefenseKeyDown], s.down_at[kDefenseKeyDown]);
    const int dx = defense_axis_dir(s.down[kDefenseKeyLeft], s.down_at[kDefenseKeyLeft],
                                    s.down[kDefenseKeyRight], s.down_at[kDefenseKeyRight]);
    if (dx == 0 && dy == 0) return false;
    if (ang_out) {
        // 屏幕上 x 向右为 +，y 向下为 +；方向向量 (dx, dy) 对应角度 0=上、顺时针
        const float a = (float)std::atan2((double)dx, (double)(-dy));
        *ang_out = a < 0.0f ? a + 6.28318530718f : a;
    }
    return true;
}

} // namespace xg

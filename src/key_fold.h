// key_fold.h —— 多键折叠：把 7 级音谱面排布到 n 个显示轨 / 操作键
// 独立实现，谱面数据始终是 7 级，不改写原始音级。
// 折叠只发生在"跟弹显示 + 判定 + 注入"三层：
//   显示/按键：按单线按键频率分配显示轨 view(0..n-1)，与原始音级解耦
//   注入      ：命中显示轨上的音符后，按本次命中的原始音级发原始游戏键
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "score.h"

namespace xg {

// 完整音级轨道数（谱面恒定 7 级）
constexpr int kFullKeys = 7;

// 键数是否有效（1..7，7 = 不折叠直通）
bool valid_fold_keys(int n);

// 显示轨对应的物理键在原 7 键里的起始下标（右偏居中，(7-n+1)/2）。
// 4 键 → 2 → D F J K；1 键 → 3 → F。
int fold_key_offset(int n);

// 折叠谱显示轨在 7 键轨道调色板中的颜色下标：随该轨对应物理键取 7k 的按键色。
// 4k 的轨 1..4 → 下标 2,3,4,5（黄 红 紫 青蓝，对应 D F J K）；5k → 1..5；7k 直通。
// 供编辑页轨道预览 / 事件表胶囊与跟弹层统一折叠谱轨道颜色。
inline int fold_view_color(int view, int fold_keys) {
    if (!valid_fold_keys(fold_keys)) return view;
    if (fold_keys == kFullKeys) return view;
    const int idx = fold_key_offset(fold_keys) + view;
    if (idx < 0) return 0;
    return idx >= kFullKeys ? kFullKeys - 1 : idx;
}

// 已命中的原始音级列表 → 实际注入的音级列表（去重、忽略越界）。
// 只发命中的音：单音命中不发同轨另一个未命中音，同刻和弦才发多个。
// 返回数量，写入 out（容量至少 kFullKeys）。
int fold_hit_lanes(const int* hit, int cnt, int* out);

// 折叠排布谱型：先把全谱当作一条单线判断按键频率，再按频率分段生成音游谱型。
//   交互（Alt）    ：相邻按键间隔 <= 150ms，任意两键来回交替（可隔轨、可只换一条轨）
//   楼梯（Stair）  ：<= 300ms，从任意键起步的顺/逆阶跑动（周回或触边折返，可绕开最忙一轨）
//   纵连（Jack）   ：<= 500ms，同键连按成组（默认 3 个一组）
//   散键（Scatter）：更慢的段落，在低负载轨之间跳散，避开同键与贴邻
enum class FoldPattern { Alt, Stair, Jack, Scatter };

// 间隔分段阈值（微秒，相邻按键起始差；同刻和弦归为一个按键组）。
constexpr int64_t kFoldAltIoiUs    = 150000;   // ≤150ms → 交互
constexpr int64_t kFoldStairIoiUs  = 300000;   // ≤300ms → 楼梯
constexpr int64_t kFoldJackIoiUs   = 500000;   // ≤500ms → 纵连；更慢 → 散键
constexpr int kFoldAltPairRun      = 4;        // 交互每 4 个音换一对键（两键各按 2 次）
constexpr int kFoldStairRun        = 6;        // 楼梯每 6 个音换一次起步键 / 方向 / 走法
constexpr int kFoldJackRun         = 3;        // 纵连每 3 个音换一次锚定轨
constexpr int64_t kFoldChordUs     = 15000;    // 同刻和弦归并阈值（|Δat| ≤ 15ms）

// 按键间隔 → 谱型（只看频率分段；ioi_us <= 0 归交互，缺失用散键）。
FoldPattern fold_pattern_for_ioi(int64_t ioi_us);
// 谱型中文名（UTF-8：交互 / 楼梯 / 纵连 / 散键），用于提示与文档测试。
const char* fold_pattern_name(FoldPattern p);

// 按单线按键频率为每个音符分配显示轨（只写 Note.view；merge_group 清为 -1；
// 不改 Note.lane 等其它字段，也不改 chart.fold_keys / event_mode）。
// 要求 notes 已按 at 升序；同刻和弦（≤15ms）整组落在同一显示轨。
// 每轨负载尽量均衡（雨露均沾），确定性地只依赖节奏，不随机（散键的并列打破用固定散列）。
// 返回音符数；n 非法或 notes 未按 at 升序返回 -1（不修改数组）。
int fold_layout_notes(Note* notes, size_t count, int n);

// 编辑期一次性转换：把普通谱变成 n 键折叠谱（复制/落盘由调用方负责）。
// 按 fold_layout_notes 重新排布显示轨，lane（原始音级）保持不变；fold_keys = n；
// 不做任何自动合并——合并长按始终由玩家在编辑页手工决定。
// 返回处理的音符数；n 非法时不改动 chart，返回 -1。
int fold_convert_chart(Chart& chart, int n);

// 兜底归一化折叠谱显示轨：把越界 / 非法的 view（缺省回退 lane 后仍不在
// 0..fold_keys-1）按 % fold_keys 映射到合法显示轨，只改内存中的 Note.view，不写盘。
// 普通谱（fold_keys == 7）不处理。返回被修正的音符数。
int fold_normalize_views(Chart& chart);

// 合并长按单元：同 view 且同 merge_group(>=0) 的音符构成一个单元。
// 取出该单元内按 at 升序排列的原始音级与时刻，供跟弹层在按住期间逐键注入。
struct FoldUnit {
    int view = 0;
    int group = -1;
    int64_t at = 0;                 // 单元起始（第一个成员 at）
    int64_t end = 0;                // 单元结束（最后一个成员 at + hold）
    std::vector<int> lanes;         // 原始音级，按 at 升序
    std::vector<int64_t> ats;       // 与 lanes 对应
    std::vector<int> views;         // 每个成员合并前的显示轨（note_view）；与 ats/lanes 对齐，供跟弹层画“糖葫芦”小音符
    std::vector<size_t> indices;    // 成员在 notes 里的下标（合并视图用）
    bool empty() const { return lanes.empty(); }
};

// 从已排序的 notes 收集所有 merge_group>=0 的单元。
// 返回的 vector 以 group id 直接下标（空槽表示未使用的组），便于判定层按 group 关联。
std::vector<FoldUnit> fold_collect_units(const Note* notes, size_t count);

// 下一个未被占用的 merge_group id（用于编辑页"合并为长按"分配组号）。
int fold_next_group(const Note* notes, size_t count);

// ---- 布谷接盘横向坐标自动生成 ----
// 按相邻起点间隔（IOI，>300ms 切组、≤300ms 留组，且每组最多 10 个音符）分组：组头按原始音级线性映射到 0..1000，
// 组内按阶梯累加（方向由组头决定：1/2 向右、6/7 向左、3/4/5 参考上一组少侧、相等/无上一组向右；
// 步长 = 归一化按键宽度 × IOI/500ms；长条尾部用 hold 替 IOI），越界按边界折返并反向，
// 最后按 Shift 两倍速可达距离夹取（reach = 2 × 1000/0.7 × dt）。结果写回每个 Note 的 x_head/x_tail
// （0..1000 整数；短音 x_tail = x_head）。要求 notes 已按 at 升序。
// 返回处理的音符数。
int brick_auto_layout(Chart& chart);
constexpr double kBrickNormKeyWidth = 180.0;   // 归一化按键宽度默认示意值（生成算法用）
constexpr int64_t kBrickGroupIoiUs = 300000;   // 起点间隔分组阈值：>300ms 开新组
constexpr int kBrickGroupMaxNotes = 10;        // 每组音符数上限（含组头）：满后下一音即使 IOI≤300ms 也另起新组
constexpr int64_t kBrickStepIoiUs = 500000;    // 步长归一化参考间隔：正好 500ms 时步长 = 一个按键宽度
constexpr double kBrickTraverseSec = 0.7;      // 盘子从活动区一端匀速到另一端的常速耗时（秒）

// ---- 布谷传说来向自动生成 ----
// 按相邻音头间隔（IOI）分段：≤300ms 的连续短音归同一纵连段（整段同一方向，段头 + 后续最多 5 个，
// 合计最多 6 音；满段后下一音即使 ≤300ms 也另起新段）；>300ms 为散键（独立成段）。
// 每个新段头（含散键）选择当前累计音符数最少的方向（并列避开上一音方向，按左→上→右循环取首个），
// 因此三方向数量长期均衡且任意时刻差不超过 6。只写 Note.view（0=左→右 / 1=上→下 / 2=右→左），
// 不改 lane / at / hold。要求 notes 已按 at 升序（单声部、不重叠）。返回处理的音符数。
int stage_auto_layout(Chart& chart);
constexpr int64_t kStageChainIoiUs = 300000;   // ≤300ms 连续短音归纵连；>300ms 为散键
constexpr int kStageChainMaxNotes = 6;         // 纵连段上限（含段头，即段头 + 后续最多 5 个）

// 布谷传说：带提前判定的档位（0=PERFECT / 1=GREAT / 2=GOOD / 3=MISS）。
// offset = 盾切入正确侧的时刻 − 音符到达时刻（us）：负值 = 提前，正值 = 迟到。
// 两侧同用设置里的判定窗口：|offset| ≤ perfect → PERFECT、≤ great → GREAT、≤ good → GOOD；
// 迟到超过 good → MISS；提前超过 good 仍记 GOOD（提前量不产生 MISS）。
constexpr int stage_grade_from_offset(int64_t offset, int64_t perfect, int64_t great, int64_t good) {
    const int64_t mag = offset < 0 ? -offset : offset;
    if (mag <= perfect) return 0;
    if (mag <= great) return 1;
    if (mag <= good) return 2;
    return offset > 0 ? 3 : 2;
}

// 布谷传说：长音在保持期间切走（离开正确侧）的结算档位。
// remain = (at + hold) − 切走时刻（us），越大表示松得越早；余量沿用设置里当前判定难度的
// 「长按余量」：remain > min(hold_miss_cap, hold × hold_miss_pct%) → MISS（3）；
// remain > great_margin → 至少降为 GREAT（1）；否则保留头部档位。remain ≤ 0 视为完整保持。
inline int stage_hold_release_grade(int head_grade, int64_t remain, int64_t hold,
                                    int64_t miss_cap, int miss_pct, int64_t great_margin) {
    int grade = head_grade;
    if (grade < 0 || grade > 2) grade = 0;
    if (remain <= 0) return grade;
    const int64_t cap = hold > 0 ? hold * (int64_t)miss_pct / 100 : 0;
    const int64_t miss = cap < miss_cap ? cap : miss_cap;
    if (remain > miss) return 3;
    if (remain > great_margin && grade < 1) grade = 1;
    return grade;
}

// 布谷传说：固定速度模型（与普通 7k / NK 下落速度同口径）。
// speed = 7k/NK 的下落速度（px/us，= (判定点 y − 进场顶端 y) / 音符流速设置），三侧来音轨与
// 飞行 / 判定带 / 越过判定线后的滑行共用同一速度，不随判定难度窗口变化，只随音符流速设置改变。
// 通用固定速度标记长度（7k / 折叠 / 布谷快跑 / 布谷接盘 / 布谷传说共用同一口径）：
// 判定带上某一时刻（或滞后 lag_us）对应的空间长度 px = speed × 时间，夹到 [0, total]；
// total 为该侧可用行程（0 或非法输入返回 0）。判定难度只决定 perfect / great / good
// 三个时刻落在哪，不改变速度。
inline double judge_mark_len_px(double speed, int64_t lag_us, double total) {
    if (speed <= 0.0 || lag_us <= 0 || total <= 0.0) return 0.0;
    double len = speed * (double)lag_us;
    if (len < 0.0) len = 0.0;
    if (len > total) len = total;
    return len;
}

// 一侧（提前侧或迟到侧）三档色带边界距判定点的长度（px，均已夹到 cap）。
// 调用方用 perfect / great / good 三个边界依次画 PERFECT / GREAT / GOOD 色带；
// good 之外（若还有行程）在迟到侧即 MISS 段。
struct JudgeBandLen {
    double perfect = 0.0;
    double great = 0.0;
    double good = 0.0;
};

inline JudgeBandLen judge_band_len(double speed, int64_t perfect, int64_t great, int64_t good,
                                   double cap) {
    JudgeBandLen b;
    b.perfect = judge_mark_len_px(speed, perfect, cap);
    b.great   = judge_mark_len_px(speed, great, cap);
    b.good    = judge_mark_len_px(speed, good, cap);
    return b;
}

// 判定矩形宽度（垂直于音符行进方向）= 识别到的游戏按键直径 2×key_r（未对齐取设计键帽直径），
// 夹到 lane_gap − 2 防止相邻判定区互相覆盖，下限 4px。
inline float judge_rect_width(float key_r, float lane_gap) {
    float w = key_r * 2.0f;
    const float hi = lane_gap - 2.0f;
    if (hi > 4.0f && w > hi) w = hi;
    if (w < 4.0f) w = 4.0f;
    return w;
}

// 布谷传说：挡位 → 图标边缘（total）的匀速走完时长（us）。音符到达图标边缘的时刻 = at + 本值，
// 与判定窗口无关；判定本身仍按窗口（MISS 在 at + good 判，未到图标则继续匀速滑到图标）。
inline int64_t stage_transit_us(double speed, double total) {
    if (speed <= 0.0 || total <= 0.0) return 0;
    return (int64_t)(total / speed + 0.5);
}

// 布谷传说（对齐游戏状态）：图标中心的 y。图标不在舞台几何中心，而是下移到
// “面板顶 + 面板半宽”，使上方入口→挡位距离与左 / 右相等（三向来音反应窗口一致）：
//   左右距离 = 面板半宽 − gate_d − inset；上方距离 = (cy − panel_t) − gate_d − inset；
//   相等条件即 cy = panel_t + 面板半宽。
// 空间不足时夹在面板内（图标上下各留 icon_r + pad），面板为横向宽扁时放到允许的最低位；
// 非对齐状态不调用本函数（保持居中）。
inline float stage_icon_cy_aligned(float panel_t, float panel_b, float panel_l, float panel_r,
                                   float icon_r, float pad) {
    const float w = panel_r - panel_l;
    const float mid = (panel_t + panel_b) * 0.5f;
    if (!(w > 0.0f) || !(panel_b > panel_t)) return mid;
    float cy = panel_t + w * 0.5f;
    const float lo = panel_t + icon_r + pad;
    const float hi = panel_b - icon_r - pad;
    if (lo > hi) return mid;
    if (cy > hi) cy = hi;
    if (cy < lo) cy = lo;
    return cy;
}

// 布谷接盘移动键是否视为玩家按住：钩子层记录的物理按住态优先；异步键态兜底只在
// “该键当前不是本软件自动注入的按下态”时采信，避免移动键与注入的游戏原键重合
// （如移动键 = A/D、游戏原键也是 A/D）时，自动发键被误当成玩家在按移动键。
// hook_held = 钩子记录的物理按住态；injected_down = 该 vk 当前处于本软件注入按下态；
// async_down = GetAsyncKeyState 的全局按下态（已排除注入态后的兜底值也可直接传入）。
inline bool brick_move_key_down(bool hook_held, bool injected_down, bool async_down) {
    return hook_held || (!injected_down && async_down);
}

} // namespace xg

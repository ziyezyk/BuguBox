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

// ---- 无轨接取横向坐标自动生成（见 docs/无轨接取玩法设计方案.md 第 4 节） ----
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

// 无轨接取移动键是否视为玩家按住：钩子层记录的物理按住态优先；异步键态兜底只在
// “该键当前不是本软件自动注入的按下态”时采信，避免移动键与注入的游戏原键重合
// （如移动键 = A/D、游戏原键也是 A/D）时，自动发键被误当成玩家在按移动键。
// hook_held = 钩子记录的物理按住态；injected_down = 该 vk 当前处于本软件注入按下态；
// async_down = GetAsyncKeyState 的全局按下态（已排除注入态后的兜底值也可直接传入）。
inline bool brick_move_key_down(bool hook_held, bool injected_down, bool async_down) {
    return hook_held || (!injected_down && async_down);
}

} // namespace xg

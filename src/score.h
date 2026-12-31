// score.h —— 谱面数据模型与 .xbgd 读写
// 独立实现
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace xg {

constexpr int kLaneCount = 7;

// 单音（点一下即判定）的按住时长（微秒）：200ms，网格写法里不带 ~ 的音固定用这个值。
constexpr int64_t kTapHoldUs = 200000;

// 判定分界：按住时长超过此值（> 200ms）视为长音，要求持续按住并渲染成带尾巴的胶囊；
// 不超过 200ms 的音按下即结算，只画圆点、不画尾巴。
constexpr int64_t kLongHoldUs = 200000;

// 时间轴上限：10 小时（毫秒 / 微秒）。.xbgd 解析、JSON 导入、MIDI 导入共用同一上限，
// 保证导入生成的谱面一定能被自身回读，同时挡住 long double / double 转 int64 的溢出。
constexpr int64_t kMaxTimelineMs = 36000000LL;
constexpr int64_t kMaxTimelineUs = kMaxTimelineMs * 1000LL;

struct Note {
    int     lane = 0;   // 0..6，原始音级，对应 1..7 / A S D F J K L（注入用，折叠时不变）
    int64_t at   = 0;   // 微秒，相对曲首
    int64_t hold = 0;   // 微秒，按下时长

    // 多键折叠（编辑期转换后落盘）：以下两项仅在折叠谱有意义，普通谱保持默认。
    int     view = -1;         // 显示/操作轨 0..6；-1 = 等同 lane（普通谱行为）
    int     merge_group = -1;  // 手动合并的长按单元 id；-1 = 独立音符。
                               // 同 view 且同 merge_group 的若干音符视为一个长按单元：
                               // 玩家按住一次，程序按各成员 lane/at 依次注入原始游戏键。

    // 布谷接盘（play: brick）：每个音符的横向坐标，0–1000 归一化（0 = 最左，1000 = 最右），
    // 映射到盘子中心可移动区间。短音只有 x_head（x_tail 等同 x_head）；长条两端各一个 x，
    // 头部到尾部随时间线性横移。-1 = 未设置（普通谱 / 折叠谱恒为 -1）。
    int     x_head = -1;
    int     x_tail = -1;
};

// 时间轴上限校验：单项上限只挡住 at / hold 各自越界；音符的结束时刻（at + hold）
// 同样必须落在 10 小时内，否则谱面会出现「.xbgd 能解析但导入 / 导出拒绝」的不一致。
// 用减法比较，避免 at + hold 相加溢出。
inline bool note_time_in_range(int64_t at, int64_t hold) {
    return at >= 0 && hold >= 0 && hold <= kMaxTimelineUs && at <= kMaxTimelineUs - hold;
}
inline bool note_time_in_range(const Note& n) { return note_time_in_range(n.at, n.hold); }

inline bool note_has_x(const Note& n) {
    return n.x_head >= 0 && n.x_head <= 1000 && n.x_tail >= 0 && n.x_tail <= 1000;
}

inline int  note_view(const Note& n) { return n.view >= 0 ? n.view : n.lane; }
inline bool note_merged(const Note& n) { return n.merge_group >= 0; }

// 谱面音色（乐器）：recorder = 竖笛（缺省，竖笛/钢琴式持续音）；guitar = 吉他（拨弦和弦采样）。
// 写入 .xbgd 头部 `instrument: recorder|guitar`，每首歌可单独设置。
enum class Instrument { Recorder = 0, Guitar = 1 };
inline const char* instrument_id(Instrument i) {
    return i == Instrument::Guitar ? "guitar" : "recorder";
}

struct Chart {
    std::string title = "未命名";
    double  bpm    = 120.0;
    int     step   = 8;
    int64_t lead_us = 2000000;
    Instrument instrument = Instrument::Recorder;   // 音色：竖笛 / 吉他（头部 instrument:）
    int     difficulty = -1;            // 难度：-1 = 未设置；0..5（头部 difficulty:，旧注释 # 难度： 回退）
    bool    event_mode = false;          // 保存时用事件行还是网格行
    bool    multi_tempo = false;         // 多段变速事件谱（原 MIDI 含多个速度段）：
                                         // bpm 只记录首段，网格量化不适用于后半段（文件头 tempo: multi）

    int     fold_keys = 7;      // 多键折叠键数：7 = 普通谱（未折叠）；1..6 = 折叠谱，显示轨数
    bool    fold_horizontal = false;  // 仅 fold_keys == 2 有意义：布谷快跑（键在左侧竖排，音符横向滚动）
    bool    fold_stage = false;       // 仅 fold_keys == 3 有意义：布谷传说（view 0/1/2 = 左/上/右来向）
    bool    fold_defense = false;     // 仅 fold_keys == 4 有意义：布谷御环（fold_style: defense；
                                      // 事件行沿用无轨格式 @时刻 音级 按下 x头 [x尾]，x 为圆周角度 0..1000，
                                      // 0=12 点、顺时针、500=6 点；与 play_brick / fold_stage / fold_horizontal 互斥）
    bool    play_brick = false; // 布谷接盘（头部 play: brick）；与 fold 互斥
    std::vector<std::string> preamble;   // 文件头注释块，原样保留
    std::vector<std::string> meta_extra; // 未识别的头部行，原样保留
    std::vector<Note> notes;             // 按 at 升序

    double  grid_us() const;             // 一格 = 240000000 / (bpm * step) 微秒
    void    sort_notes();
    int64_t end_us() const;              // 最后一个音的结束时刻
    int64_t gap_us(size_t i) const;      // 到下一个音的间隔；最后一个返回 -1
};

// 运行时前置时间规范：短于 2 秒补齐，长于 3 秒收紧。
// 只影响播放 / 预览 / 显示，不改写谱面文件里的 lead_us。
constexpr int64_t kRuntimeMinLeadUs = 2000000;
constexpr int64_t kRuntimeMaxLeadUs = 3000000;

inline int64_t effective_lead_us(int64_t raw) {
    return raw < kRuntimeMinLeadUs ? kRuntimeMinLeadUs
                                   : (raw > kRuntimeMaxLeadUs ? kRuntimeMaxLeadUs : raw);
}
inline int64_t effective_lead_us(const Chart& c) { return effective_lead_us(c.lead_us); }

struct ParseResult {
    bool        ok = true;
    std::string msg;
    int         line = 0;
};

ParseResult chart_parse(const std::string& text, Chart& out);
// 谱面时间轴越界检查：返回首个结束时刻（at + hold）超过 10 小时上限的音符下标；
// 全部合法返回 notes.size()。
size_t chart_time_overflow_index(const Chart& c);
std::string chart_serialize(const Chart& c);
// chart_serialize 是否会采用事件行格式（与 chart_serialize 共用同一判定，避免反向解析文本猜测）
bool chart_uses_event_format(const Chart& c);

// 谱面时值精度统一为整毫秒：把 at / hold 四舍五入到 1000us 整（最短 1ms），
// 若取整把原本不重叠的相邻音变成了重叠，优先裁短前音到后音起点（保住后音起点），
// 前音不足 1ms 无法裁时才顺延后音起始。要求 notes 已按 at 升序；
// 原本就重叠的音符保持原有重叠关系。创建 / 导入 / 量化后调用。
void notes_round_ms(std::vector<Note>& notes);

// 全部音符的 at / hold 是否都能落在网格上（能则可用网格格式保存）
bool chart_fits_grid(const Chart& c, int64_t* worst_err_us);

// 事件序列 → 尝试吸附到 step 网格（供编辑页量化使用）。
// 成功返回量化前输入离网格的最大偏差与取整后残留偏差的较大者（微秒），
// 并按最终结果设置 event_mode（取整后仍落格才写网格格式）；有音离网格超过 tol_us
// 或量化后重叠返回 -1 且不改动 chart。
int64_t chart_quantize_to_grid(Chart& chart, int step, int64_t tol_us);

// 文本与文件工具
std::string  u8_trim(const std::string& s);
std::string  u8_lower(const std::string& s);

// 宽字符大小写辅助：w_lower 返回拷贝，其余比较/查找不分配内存（逐字符 towlower）。
std::wstring w_lower(std::wstring s);
bool         w_iequals(const std::wstring& a, const std::wstring& b);
bool         w_iequals(const std::wstring& a, const wchar_t* b);
bool         w_icontains(const std::wstring& hay, const std::wstring& needle);
bool         w_iends_with(const std::wstring& s, const wchar_t* suffix);
std::string  to_u8(const std::wstring& w);
std::wstring from_u8(const std::string& s);
bool         file_read_all(const std::wstring& path, std::string& out);
bool         file_write_all(const std::wstring& path, const std::string& text);
bool         file_remove(const std::wstring& path);   // 删除单个文件；不存在 / 占用均返回 false
bool         file_exists(const std::wstring& path);   // 文件或目录是否存在（GetFileAttributesW）
bool         ensure_directory(const std::wstring& path);   // 目录不存在则创建（父目录需已存在）

// 显示用
const char* lane_key(int lane);        // "A".."L"
const char* lane_solfege(int lane);    // "do".."ti"

} // namespace xg

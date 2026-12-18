// score.h —— 谱面数据模型与 .xbgd 读写
// 独立实现
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace xg {

constexpr int kLaneCount = 7;

// 单音默认按下时长（微秒）。280ms 左右，足够让游戏识别一次按键，短到不会触发长按。
constexpr int64_t kTapHoldUs = 280000;

// 超过此值视为"按住"，渲染成长条，判定上要求持续按住
constexpr int64_t kLongHoldUs = 300000;

struct Note {
    int     lane = 0;   // 0..6，原始音级，对应 1..7 / A S D F J K L（注入用，折叠时不变）
    int64_t at   = 0;   // 微秒，相对曲首
    int64_t hold = 0;   // 微秒，按下时长

    // 多键折叠（编辑期转换后落盘）：以下两项仅在折叠谱有意义，普通谱保持默认。
    int     view = -1;         // 显示/操作轨 0..6；-1 = 等同 lane（普通谱行为）
    int     merge_group = -1;  // 手动合并的长按单元 id；-1 = 独立音符。
                               // 同 view 且同 merge_group 的若干音符视为一个长按单元：
                               // 玩家按住一次，程序按各成员 lane/at 依次注入原始游戏键。
};

inline int  note_view(const Note& n) { return n.view >= 0 ? n.view : n.lane; }
inline bool note_merged(const Note& n) { return n.merge_group >= 0; }

struct Chart {
    std::string title = "未命名";
    double  bpm    = 120.0;
    int     step   = 8;
    int64_t lead_us = 2000000;
    bool    event_mode = false;          // 保存时用事件行还是网格行
    bool    multi_tempo = false;         // 多段变速事件谱（原 MIDI 含多个速度段）：
                                         // bpm 只记录首段，网格量化不适用于后半段（文件头 tempo: multi）

    int     fold_keys = 7;      // 多键折叠键数：7 = 普通谱（未折叠）；1..6 = 折叠谱，显示轨数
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
std::string chart_serialize(const Chart& c);
// chart_serialize 是否会采用事件行格式（与 chart_serialize 共用同一判定，避免反向解析文本猜测）
bool chart_uses_event_format(const Chart& c);

// 谱面时值精度统一为整毫秒：把 at / hold 四舍五入到 1000us 整（最短 1ms），
// 若取整把原本不重叠的音符变成了重叠，则顺延起始或裁短前音时长以保持不重叠。
// 要求 notes 已按 at 升序；原本就重叠的音符保持原有重叠关系。创建 / 导入 / 量化后调用。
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

// 显示用
const char* lane_key(int lane);        // "A".."L"
const char* lane_solfege(int lane);    // "do".."ti"

} // namespace xg

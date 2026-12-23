// midi_import.h —— 自写 SMF（.mid）解析与 C4 / C5 白键谱导入
//
// 只读标准 MIDI 文件（MThd / MTrk），不依赖第三方库。
// 规格：只接受单个音域（C4 或 C5）的 7 个白键；
// 两个音域混用 / 黑键 / 音域外 / 挂音一律硬失败，
// 混用时按音符数多者为主音域，把另一副音域的音符列入错误清单；
// 跨轨同刻（和弦）同样硬失败（编谱器只支持单声部谱面）；
// 全部违规给出可定位到音符序号、时刻与音名的错误清单。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "score.h"

namespace xg {

enum class MidiIssueKind { Mixed, Black, Range, Hang, Unclosed, Chord };

struct MidiIssue {
    int           index = 0;        // 第几个音符（1 起，按开始时刻排序后编号）
    int64_t       at_us = 0;        // 开始时刻（相对文件开头，微秒）
    int64_t       hold_us = 0;      // 持续时长（微秒；未闭合为到文件末尾）
    int           pitch = 0;        // MIDI 音高（0..127）
    MidiIssueKind kind = MidiIssueKind::Range;
};

struct MidiImport {
    bool        ok = false;
    std::string code;               // "" 成功；E_NOHEAD / E_EMPTY / E_MIXED / E_BLACK / E_RANGE / E_HANG / E_CHORD / E_TIME
    std::string msg;                // 首条错误（UTF-8，含定位）；成功为空
    std::vector<MidiIssue> issues;  // 全部违规音符（按音符序号升序；混用时含副音域音符；和弦时含同刻各音）
    std::vector<Note> notes;        // 成功时：at 已归零（最早音 = 0），hold = 时值，lane 0..6

    int     format = 0;             // SMF format 0 / 1
    int     tracks = 0;             // 读到的 MTrk 数
    int     tempo_changes = 0;      // FF 51 速度事件数（无则按 120 BPM）
    bool    variable_tempo = false; // 实际存在多个不同速度段（多段变速；BPM 字段只记首段）
    double  bpm = 120.0;            // 初始速度（第一个速度事件，取整到 0.001）
    int     pitch_min = 0, pitch_max = 0;
    int     total_notes = 0;        // 解析到的音符总数（含违规音）
    int64_t first_us = 0;           // 原始最早音时刻
    int64_t lead_us = 0;            // 写入谱面的前置时间 = max(0, first_us - 800ms)
    int64_t total_us = 0;           // 首个音到最后一个音结束（归零后的总长）
    int     overlaps_trimmed = 0;   // 自动消除的相邻重叠处数（前音时值截到后音起点）
    std::string midi_info;          // "format1 tracks3 tempo104"（写入文件头 midi:）
    std::string title_hint;         // 首个非空轨名（可为空，仅作诊断）
};

// 解析 MIDI 字节：
// - 只接受 Format 0 / 1，排除打击乐通道 10；多段变速按 tempo map 分段积分；
// - 同（通道, 音高）重叠按首次音开始、并入最后一次松键；跨通道同音高同轨重叠在出谱时合并。
// - C4 音域：60 C4→0, 62 D4→1, 64 E4→2, 65 F4→3, 67 G4→4, 69 A4→5, 71 B4→6；
//   C5 音域：72 C5→0, 74 D5→1, 76 E5→2, 77 F5→3, 79 G5→4, 81 A5→5, 83 B5→6。
// - 一份 MIDI 只能选用其中一个音域；同时出现两个音域的白键 → 整份拒绝：
//   主音域取音符数多者（相同取最早音所在音域），另一副音域白键以 Mixed 列入 issues；
//   若同时还有黑键 / 越界 / 挂音等更具体违规，优先报告该具体违规（E_BLACK / E_RANGE / E_HANG），
//   否则返回 E_MIXED 与固定提示（文案见实现）。
// - 两个八度的黑键 {61,63,66,68,70,73,75,78,80,82} → E_BLACK；其余 0..127 音高 → E_RANGE。
// - 相邻连奏重叠（前音尚未松键、后音已开始）：自动把前音时值截到后音起点（间隔 0），
//   保留每个音的起始时刻，出谱后不再有负间隔（编辑器中不会显示「重叠」）；
// - 合并同轨重叠后，不同轨道在同一时刻（整毫秒）开始 → E_CHORD（编谱器只保存单声部谱面，
//   和弦无法编辑保存）；issues 列出同刻的各个音符（kind=Chord）。
// - 任一违规音 → ok=false，只填 issues / code / msg，不产出 notes（硬失败，不静默丢音）。
// - 时间轴上限与 .xbgd 一致（10 小时），超限返回 E_TIME。
MidiImport midi_import_bytes(const std::string& bytes);

// 成功导入时构建谱面：事件写法（不量化）、原始相对时刻保留到微秒，
// 文件头记录 source / imported / midi / quantize: none。
Chart midi_import_chart(const MidiImport& mi, const std::string& title,
                        const std::string& source_name, const std::string& imported_iso);

std::string midi_note_name(int pitch);                // "C#4" / "G3"
std::string midi_time_text(int64_t us);               // "00:03.500"
std::string midi_issue_reason(const MidiIssue& is);   // "黑键（C#4），只支持白键" / "属于副音域 C5（与主音域 C4 冲突）..." / ...
std::string midi_issue_line(const MidiIssue& is);     // "第 12 个音符 · 00:03.500（3500 ms）· C#4（MIDI 61）· ..."
std::string midi_error_report(const MidiImport& mi, const std::string& source_name); // 完整清单（全部违规音）

} // namespace xg

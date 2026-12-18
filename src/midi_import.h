// midi_import.h —— 自写 SMF（.mid）解析与 C4 白键谱导入
//
// 只读标准 MIDI 文件（MThd / MTrk），不依赖第三方库。
// 规格：只接受 C4 音域 7 个白键，
// 黑键 / 音域外 / 挂音一律硬失败，错误清单可定位到音符序号、时刻与音名。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "score.h"

namespace xg {

enum class MidiIssueKind { Black, Range, Hang, Unclosed };

struct MidiIssue {
    int           index = 0;        // 第几个音符（1 起，按开始时刻排序后编号）
    int64_t       at_us = 0;        // 开始时刻（相对文件开头，微秒）
    int64_t       hold_us = 0;      // 持续时长（微秒；未闭合为到文件末尾）
    int           pitch = 0;        // MIDI 音高（0..127）
    MidiIssueKind kind = MidiIssueKind::Range;
};

struct MidiImport {
    bool        ok = false;
    std::string code;               // "" 成功；E_NOHEAD / E_EMPTY / E_BLACK / E_RANGE / E_HANG
    std::string msg;                // 首条错误（UTF-8，含定位）；成功为空
    std::vector<MidiIssue> issues;  // 全部违规音符（按音符序号升序）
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
    std::string midi_info;          // "format1 tracks3 tempo104"（写入文件头 midi:）
    std::string title_hint;         // 首个非空轨名（可为空，仅作诊断）
};

// 解析 MIDI 字节：
// - 只接受 Format 0 / 1，排除打击乐通道 10；多段变速按 tempo map 分段积分；
// - 同（通道, 音高）重叠按首次音开始、并入最后一次松键；跨通道同音高同轨重叠在出谱时合并。
// - 60 C4→0, 62 D4→1, 64 E4→2, 65 F4→3, 67 G4→4, 69 A4→5, 71 B4→6；
//   黑键 {61,63,66,68,70} → E_BLACK；其余 0..127 音高 → E_RANGE。
// - 任一违规音 → ok=false，只填 issues / code / msg，不产出 notes（硬失败，不静默丢音）。
MidiImport midi_import_bytes(const std::string& bytes);

// 成功导入时构建谱面：事件写法（不量化）、原始相对时刻保留到微秒，
// 文件头记录 source / imported / midi / quantize: none。
Chart midi_import_chart(const MidiImport& mi, const std::string& title,
                        const std::string& source_name, const std::string& imported_iso);

std::string midi_note_name(int pitch);                // "C#4" / "G3"
std::string midi_time_text(int64_t us);               // "00:03.500"
std::string midi_issue_reason(const MidiIssue& is);   // "黑键（C#4），只支持白键" / ...
std::string midi_issue_line(const MidiIssue& is);     // "第 12 个音符 · 00:03.500（3500 ms）· C#4（MIDI 61）· ..."
std::string midi_error_report(const MidiImport& mi, const std::string& source_name); // 完整清单（全部违规音）

} // namespace xg

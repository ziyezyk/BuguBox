// chart_export.h —— 把 .xbgd 谱面逆向导出为 MIDI（.mid）与外部 JSON（.json）
//
// 目标格式：
//   - MIDI：SMF Format 0（单轨），480 ticks/拍，C4 白键（A..L → 60 62 64 65 67 69 71，
//     可直接再被本程序 MIDI 导入，并与预览音频音域一致）；
//   - JSON：bugu-tunes 兼容的 { title, bpm, sheet, ... } 结构，bpm 必须为整数，
//     sheet 每拍一个记号，[X…] 把一拍平分给 L 个符号；输出按 4 拍一小节排版。
// 转换只读谱面，不改动原 .xbgd 文件。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "score.h"

namespace xg {

// 谱面自带的标注（来自 ChartSummary；没有的字段留空即可）
struct ExportMeta {
    std::string title;       // 曲名（为空时回退 Chart::title）
    std::string subtitle;    // 歌曲出处
    std::string author;      // 谱面创作者
    std::string instrument;  // recorder / guitar（其他值在 JSON 中忽略）
    std::string notes;       // 改编说明
    std::vector<std::string> tags;   // 已由调用方过滤掉界面标签（导入 / 本地 / 折叠 …）
    int difficulty = 0;      // 0 = 不写；1..3 写入 JSON
};

struct ChartExportResult {
    bool        ok = false;
    std::string code;          // "" 成功；E_EMPTY / E_BPM / E_LANE / E_TIME / E_CHORD / E_GRID / E_TEMPO
    std::string msg;           // UTF-8 失败原因（含音符序号与时刻）
    size_t      bytes = 0;     // 生成内容字节数
    int         notes = 0;     // 导出音符数

    // 以下字段供提示与测试使用
    int    bpm = 0;            // 导出使用的整数 BPM（四舍五入）
    int    beats = 0;          // JSON：输出拍数（含补齐到整小节）
    int    bars = 0;           // JSON：输出小节数（4 拍一小节）
    double max_shift_ms = 0.0; // JSON：吸附到节拍网格的最大偏移（毫秒）
    int    fallback_beats = 0; // JSON：超出容差、只能取最接近格的拍数
    int    truncated_holds = 0;// JSON：因单声部被下一音截短超过 2ms 的长音数
    bool   multi_tempo_downgraded = false; // MIDI：原谱为多段变速，已按首段 BPM 输出单速 MIDI
};

// .xbgd → MIDI（SMF Format 0，单轨，C4 白键）。out 为二进制内容。
// 多段变速谱（multi_tempo）仍可导出，但速度曲线会按首段 BPM 抹平为单速，结果置
// multi_tempo_downgraded=true 供调用方明确提示。
ChartExportResult chart_export_midi_bytes(const Chart& c, const ExportMeta& meta, std::string& out);

// .xbgd → JSON（bugu-tunes 兼容）。out 为 UTF-8 JSON 文本。
// bpm 非整数（误差超过 0.0005）时返回 E_BPM；多段变速谱返回 E_TEMPO；
// 同时按下 / 量化后重合格返回 E_CHORD / E_GRID。
// 网格谱（!event_mode）的固定 200ms 单音按“占一格”还原为音乐时值；
// 事件谱（event_mode）保留真实时值，只把越过下一音起点的长音截到下一音前（单声部语义）。
ChartExportResult chart_export_json_bytes(const Chart& c, const ExportMeta& meta, std::string& out);

} // namespace xg

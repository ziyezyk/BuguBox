// json_chart.h —— 兼容外部 JSON 谱面（sheet 字符格）导入
//
// 目标格式（示例片段）：
//   { "title": "…", "bpm": 144, "sheet": "0 0 | [KK] [A0] [0K] [A0] | J [FJ] J J |", … }
//
// sheet 的记号规则（对齐 bugu-tunes 的 parseSheet，一拍一个记号，一小节 4 拍只是书写习惯）：
//   - 空白与 | 只作分隔，不参与计时；首尾 / 连续的 | 不产生空小节；
//   - 每个记号占一拍，可以是单个符号，或 [X…] 把一拍平分给括号内的 L 个符号（每格 1/L 拍）：
//       按键 X（A S D F J K L，不分大小写）或数字简谱 1–7：该格起一个音，持续 1/L 拍
//       0  ：该格休止，并清空延音目标
//       -  ：该格延长前一个音 1/L 拍；若前面是休止或开头，则只是休止
//     例：A = 整拍；[AS] = 两个八分音符；[X-] = X 占半拍后延半拍；
//         [SSAA] = 四个十六分音符；[A-J] = A 占 2/3 拍、J 占 1/3 拍（附点）。
//   - 键位映射与 .xbgd 一致：A S D F J K L（数字 1–7）→ 音级 1..7（lane 0..6），
//     与 MIDI 的 C4/C5 白键无关，直接按谱面按键落轨。
//   - 每个音按下时长 = 起始格与其后连续 - 格之和；可跨拍、跨小节延长。
//
// 其他字段只做展示保存（写入注释）：subtitle / author / tags / difficulty / instrument / notes；
// 未知字段忽略。音符时刻按 一拍 = 60000 / bpm 毫秒 计算，并把首个音归零，
// 首音前的留白写入 lead（与 MIDI 导入一致：lead = max(0, first - 800ms)）。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "score.h"

namespace xg {

struct JsonChartImport {
    bool        ok = false;
    std::string code;     // "" 成功；E_JSON / E_NO_SHEET / E_BPM / E_TOKEN / E_EMPTY / E_GRID / E_TIME
    std::string msg;      // 首条错误（UTF-8，含小节 / 记号定位）；成功为空
    Chart       chart;    // 成功时生成的谱面（事件写法，整毫秒）

    std::string info;     // "measures140 tokens560 bpm144 notes490"（写入文件头 json:）
    int         measures = 0;     // 非空小节数（按 | 分组）
    int         tokens = 0;       // 记号总数（一拍一个）
    int         total_notes = 0;  // 音符数
    int64_t     first_us = 0;     // 首个音在 sheet 中的原始时刻
    int64_t     lead_us = 0;      // 写入谱面的前置时间
};

// 解析 JSON 字节并生成谱面；bytes 为文件原始内容（自动跳过 UTF-8 BOM）。
// fallback_title：JSON 未给 title 或 title 为空时用作曲名（通常为文件名主干）。
// source_name / imported_iso 写入谱面头 source: / imported:。
// 规模上限：200000 拍 / 2000000 个符号格（与导出上限对称），超限返回 E_GRID；
// 时间轴上限与 .xbgd 一致（10 小时），超限返回 E_TIME。
// 失败时不修改 chart，只填 code / msg。
JsonChartImport json_chart_import_bytes(const std::string& bytes,
                                        const std::string& fallback_title,
                                        const std::string& source_name,
                                        const std::string& imported_iso);

} // namespace xg

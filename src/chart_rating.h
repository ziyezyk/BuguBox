// chart_rating.h —— 谱面评分：按一局结算的判定统计计算 S(金/银)/A/B/C，落盘 ratings.txt
//
// 纯数据 / 文件层，不依赖 Win32 与 GDI+：播放层（app_main）曲终写入，
// 主界面（StudioModel）启动/返回时读取，用于把曲库图标里的音符替换成评分字母。
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace chart_rating {

// None = 未评分；SGold / SSilver 都显示字母 S，用金色 / 银色区分。
enum class Grade { None = 0, SGold, SSilver, A, B, C };

inline bool rated(Grade g) { return g != Grade::None; }

// 评分规则：
//   - acc == 100%（全部 PERFECT）→ 金色 S
//   - 全连（无 MISS）且 acc ≥ 95% → 银色 S
//   - 其余按 acc 分档：≥ 90% → A，≥ 80% → B，其余 → C
//   - 没有任何判定（空谱 / 未开打）→ None
// acc 采用播放层同一公式：(PERFECT*1.0 + GREAT*0.7 + GOOD*0.4) / 判定总数 * 100%。
Grade grade_from_counts(int perfect, int great, int good, int miss);
// 与 grade_from_counts 同源的准确率（0..100）；无判定返回 0。
double accuracy_from_counts(int perfect, int great, int good, int miss);

const wchar_t* label(Grade g);          // L"S" / L"A" / L"B" / L"C"；未评分为空串
const wchar_t* token(Grade g);          // "S_GOLD" / "S_SILVER" / "A" / "B" / "C" / ""
Grade from_token(const std::string& t); // 未知 / 空 → None
// 两档里取更高的一档（金色 S > 银色 S > A > B > C）；记录时只升不降。
Grade better(Grade a, Grade b);

// 谱面键：文件路径或 charts 相对路径 → 文件名主干（去目录与 .xbgd 等扩展名）。
// 播放层拿到的是绝对路径，主界面拿到的是 charts\\xxx.xbgd，两者归一到同一键。
std::wstring key_from_path(const std::wstring& path);
std::wstring ratings_path(const std::wstring& base_dir);

// ratings.txt 格式：每行 "<key>\\t<token>"，UTF-8 无 BOM；读取时兼容跳过 BOM、
// 空行、去首尾空白，损坏行忽略；同一键出现多行时保留更高评分（只升不降）。
std::vector<std::pair<std::wstring, Grade>> load(const std::wstring& base_dir);
Grade lookup(const std::vector<std::pair<std::wstring, Grade>>& list, const std::wstring& key);
bool save(const std::wstring& base_dir,
          const std::vector<std::pair<std::wstring, Grade>>& list);

// 记录一次评分（只升不降：已有更高评分时保持原记录并返回 true）；
// 写入 <base_dir>\ratings.txt。grade 为 None 或 key 为空返回 false。
bool record(const std::wstring& base_dir, const std::wstring& key, Grade grade);
// 删除某谱面的评分记录（删谱时同步清理）；文件里没有该键也返回 true。
bool erase(const std::wstring& base_dir, const std::wstring& key);

} // namespace chart_rating

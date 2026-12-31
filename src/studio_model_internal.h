// studio_model_internal.h —— studio_model 系列源文件的内部共享辅助（不对外公开）
//
// studio_model.cpp          曲库 / 收藏评分 / 设置与键位
// studio_model_editor.cpp   编辑页内核、谱面转换与导入落盘
// 两组文件共享的纯函数放在 studio::detail 并以 inline 定义，避免两份实现漂移。
#pragma once

#include "studio_model.h"

#include "common_util.h"
#include "json_chart.h"
#include "key_fold.h"
#include "midi_import.h"
#include "pinyin_initials.h"
#include "score.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <cwchar>
#include <cwctype>
#include <initializer_list>

namespace studio {
namespace detail {


// 折叠谱只是少按键布局的微调副本：原始音级与节奏时刻必须与原 7 键谱一致。
// 因此折叠态只允许改显示轨 / 合并组；涉及节奏、音符集合、量化的入口统一拒绝。
inline const wchar_t* const kFoldedEditDenied =
    L"折叠谱只调整显示轨与合并组；改节奏、增删音符请先「还原普通谱」或到 7 键原谱编辑";
inline const wchar_t* const kFoldedStepReadonly =
    L"折叠谱的步进为只读（保持与原谱一致）；标题与 BPM 仍可修改";
inline const wchar_t* const kBrickEditDenied =
    L"布谷接盘谱只调整横向坐标 x；改节奏、增删音符请到原 7 键谱编辑";
inline const wchar_t* const kBrickStepReadonly =
    L"布谷接盘谱的节奏为只读（保持与原谱一致）；横向坐标 x 可直接修改";
inline const wchar_t* const kDefenseEditDenied =
    L"布谷御环谱只调整圆周角度 x；改节奏、增删音符请到原 7 键谱编辑";
inline const wchar_t* const kDefenseStepReadonly =
    L"布谷御环谱的节奏为只读（保持与原谱一致）；圆周角度 x 可直接修改";

inline std::wstring lower_w(std::wstring s) {
    return xg::w_lower(std::move(s));
}

inline std::wstring ms_text(int64_t us) {
    // 统一整毫秒显示：毫秒以下四舍五入（1–2ms 无可感差异，显示不再带小数）
    const long long ms = (long long)std::llround(static_cast<double>(us) / 1000.0);
    return std::to_wstring(ms);
}

// [from, end) 范围内音符的最晚结束时刻（at + hold）：编辑时整体平移 / 后移的余量按它夹紧，
// 保证任何一次编辑结果都满足 at + hold ≤ kMaxTimelineUs（与谱面解析 / 导入同一上限）。
inline int64_t tail_end_from(const std::vector<xg::Note>& notes, size_t from) {
    int64_t e = 0;
    for (size_t j = from; j < notes.size(); ++j) {
        const int64_t end = notes[j].at + notes[j].hold;
        if (end > e) e = end;
    }
    return e;
}

inline std::wstring lane_label(int lane) {
    return xg::from_u8(xg::lane_key(lane)) + L" " + xg::from_u8(xg::lane_solfege(lane));
}

inline PreviewNote preview_note_from(const xg::Chart& c, size_t i) {
    const xg::Note& n = c.notes[i];
    PreviewNote p;
    p.lane = n.lane;
    p.at_ms = (int)std::llround(static_cast<double>(n.at) / 1000.0);
    p.hold_ms = (int)std::llround(static_cast<double>(n.hold) / 1000.0);
    const int64_t g = c.gap_us(i);
    p.gap_ms = g < 0 ? 0 : (int)std::llround(static_cast<double>(g) / 1000.0);
    return p;
}

inline std::vector<PreviewNote> preview_notes_from(const xg::Chart& c) {
    std::vector<PreviewNote> out;
    out.reserve(c.notes.size());
    for (size_t i = 0; i < c.notes.size(); ++i) out.push_back(preview_note_from(c, i));
    return out;
}

inline int accent_for_title(const std::wstring& title) {
    unsigned h = 0;
    for (wchar_t ch : title) h = h * 131u + static_cast<unsigned>(ch);
    return static_cast<int>(h % 7u);
}

// 路径拆分统一走 common_util.h 的公共实现（与外壳导出 / 保存路径共用同一套规则）。
inline std::wstring file_name_w(const std::wstring& path) { return xg::path_file_name(path); }

inline std::wstring stem_w(const std::wstring& path) { return xg::path_stem(path); }

inline std::wstring ext_lower_w(const std::wstring& path) {
    std::wstring name = file_name_w(path);
    const size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos) return std::wstring();
    return lower_w(name.substr(dot + 1));
}

// 文件名清洗：Windows 非法字符换成 '_'，去首尾空格 / 点；空则「未命名」
inline std::wstring sanitize_stem(const std::wstring& title) {
    std::wstring clean;
    for (wchar_t ch : title) {
        if (ch == L'<' || ch == L'>' || ch == L':' || ch == L'"' || ch == L'/' ||
            ch == L'\\' || ch == L'|' || ch == L'?' || ch == L'*' || ch < 32) {
            clean.push_back(L'_');
        } else {
            clean.push_back(ch);
        }
    }
    while (!clean.empty() &&
           (clean.front() == L' ' || clean.front() == L'\t' || clean.front() == L'.'))
        clean.erase(clean.begin());
    while (!clean.empty() &&
           (clean.back() == L' ' || clean.back() == L'\t' || clean.back() == L'.'))
        clean.pop_back();
    if (clean.empty()) clean = L"未命名";
    return clean;
}

// "YYYY-MM-DDTHH:MM"（本地时间）：写入导入谱文件头的 imported:
inline std::string local_iso_minute() {
    const std::time_t t = std::time(nullptr);
    std::tm tmv{};
    if (const std::tm* p = std::localtime(&t)) tmv = *p;
    char buf[32] = {0};
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M", &tmv);
    return buf;
}

inline bool rel_exists(const std::wstring& base_dir, const std::wstring& rel) {
    return xg::file_exists(base_dir + L"\\" + rel);
}

// 生成不重名的谱面相对路径：charts\<base>.xbgd，重名依次加 -2、-3…；探测上限与编辑器保存一致。
inline std::wstring make_unique_chart_rel(const std::wstring& base_dir, const std::wstring& base) {
    const int kMaxSerial = 9999;
    for (int n = 1; n <= kMaxSerial; ++n) {
        const std::wstring rel = n == 1
            ? L"charts\\" + base + L".xbgd"
            : L"charts\\" + base + L"-" + std::to_wstring(n) + L".xbgd";
        if (!rel_exists(base_dir, rel)) return rel;
    }
    return std::wstring();
}

// 转换副本不是随包内置谱：去掉 builtin 标识，避免副本被当成内置曲目。
inline void strip_builtin_meta(xg::Chart& c) {
    c.meta_extra.erase(
        std::remove_if(c.meta_extra.begin(), c.meta_extra.end(),
                       [](const std::string& l) {
                           return xg::u8_lower(xg::u8_trim(l)).rfind("builtin:", 0) == 0;
                       }),
        c.meta_extra.end());
}

// charts 目录可能不存在（用户只拷贝了 exe 到空目录）：任何写入前先确保目录存在。
inline bool ensure_charts_dir(const std::wstring& base_dir) {
    if (base_dir.empty()) return false;
    return xg::ensure_directory(base_dir + L"\\charts");
}

// 是否由外部格式（MIDI / JSON）导入并带有 imported: 头：这类谱面打开即保存原始时值快照，
// 供「R 还原」回到导入时的状态；非导入谱（本地 / 内置 / 草稿）仍在首次量化前懒保存。
inline bool chart_is_imported(const xg::Chart& c) {
    for (const std::string& line : c.meta_extra) {
        if (xg::u8_lower(xg::u8_trim(line)).rfind("imported:", 0) == 0) return true;
    }
    return false;
}

// 事件表显示行：折叠谱同一 merge_group 的音符压缩为一行「合N」；普通 7 键谱不允许合并，
// 每个音符独立一行（历史文件里残留的 merge_group 在解析时已清除）。
// 合并行放在组内首音的位置，起始=首音 at，按下=末音结束−首音起始（至少 1us），
// 间隔等派生值由调用方按相邻显示行计算。
inline std::vector<StudioModel::EditorViewRow> build_editor_rows(const xg::Chart& c) {
    std::vector<StudioModel::EditorViewRow> rows;
    const size_t n = c.notes.size();
    const bool folded = c.fold_keys >= 1 && c.fold_keys < xg::kLaneCount && !c.fold_defense;
    rows.reserve(n);
    if (!folded) {
        for (size_t i = 0; i < n; ++i) {
            const xg::Note& nt = c.notes[i];
            StudioModel::EditorViewRow r;
            r.note = r.last_note = (int)i;
            r.lane = nt.lane;
            r.view = nt.lane;   // 普通 7 键谱的显示轨即音级
            r.at = nt.at;
            r.group = -1;
            r.members = 1;
            r.hold = nt.hold;
            r.end = nt.at + nt.hold;
            r.x_head = nt.x_head;   // 布谷接盘谱行内 x 头 / x 尾（其余谱面为 -1）
            r.x_tail = nt.x_tail;
            rows.push_back(r);
        }
        return rows;
    }
    std::vector<char> emitted(n, 0);
    for (size_t i = 0; i < n; ++i) {
        if (emitted[i]) continue;
        const xg::Note& nt = c.notes[i];
        StudioModel::EditorViewRow r;
        r.note = r.last_note = (int)i;
        r.lane = nt.lane;
        r.view = folded ? xg::note_view(nt) : nt.lane;   // 普通 7 键谱的显示轨即音级
        r.at = nt.at;
        if (!xg::note_merged(nt)) {
            r.group = -1;
            r.members = 1;
            r.hold = nt.hold;
            r.end = nt.at + nt.hold;
            emitted[i] = 1;
            rows.push_back(r);
            continue;
        }
        const int g = nt.merge_group;
        r.group = g;
        r.members = 0;
        int64_t end = nt.at + nt.hold;
        for (size_t j = i; j < n; ++j) {
            const xg::Note& m = c.notes[j];
            if (m.merge_group != g) continue;
            emitted[j] = 1;
            ++r.members;
            r.last_note = (int)j;
            end = std::max(end, m.at + m.hold);
        }
        r.end = end;
        r.hold = std::max<int64_t>(1, end - r.at);
        rows.push_back(r);
    }
    return rows;
}

// 将任意玩法 / 折叠谱还原为 7 键原始数据基座：清除全部玩法派生字段与展示层字段。
// 衍生玩法谱的编辑页只允许改展示层（显示轨 / 来向 / 合并组 / x 坐标）与 BPM 等比缩放，
// 原始音级、节奏与时长（lane / at / hold）始终保留，因此清掉派生字段即与从原 7 键谱出发
// 等价；四种玩法互转与「还原普通谱」统一使用这一基座。
inline void reset_chart_to_plain_seven(xg::Chart& c) {
    c.play_brick = false;
    c.fold_keys = 7;
    c.fold_horizontal = false;
    c.fold_stage = false;
    c.fold_defense = false;
    c.event_mode = false;
    for (xg::Note& n : c.notes) {
        n.view = -1;
        n.merge_group = -1;
        n.x_head = -1;
        n.x_tail = -1;
    }
}

// 转换 / 还原共用的 7 键原始数据基座：复制当前谱，去掉内置标识并清掉全部玩法派生字段。
inline xg::Chart plain_seven_base(const xg::Chart& src) {
    xg::Chart c = src;
    strip_builtin_meta(c);
    reset_chart_to_plain_seven(c);
    return c;
}

// 单声部不重叠校验（布谷传说 / 布谷御环共用）：通过返回空串，否则返回带玩法名的拒绝提示。
inline std::wstring single_voice_error(const xg::Chart& c, const wchar_t* mode) {
    std::vector<const xg::Note*> sorted;
    sorted.reserve(c.notes.size());
    for (const xg::Note& n : c.notes) sorted.push_back(&n);
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const xg::Note* a, const xg::Note* b) { return a->at < b->at; });
    for (size_t i = 0; i + 1 < sorted.size(); ++i) {
        if (sorted[i + 1]->at < sorted[i]->at + sorted[i]->hold) {
            return std::wstring(mode) + L"只支持单声部不重叠谱面：第 " +
                   std::to_wstring(i + 1) + L" 个音符与下一个重叠或同时开始";
        }
    }
    return std::wstring();
}

// 拆出末尾重名序号「-N」（1–4 位数字，且前面还有非空主干）：head = 去掉序号的部分，serial = "-N"。
inline bool split_trailing_serial(const std::wstring& s, std::wstring& head, std::wstring& serial) {
    const size_t dash = s.find_last_of(L'-');
    if (dash == std::wstring::npos || dash == 0 || dash + 1 >= s.size() || s.size() - dash - 1 > 4)
        return false;
    for (size_t i = dash + 1; i < s.size(); ++i)
        if (s[i] < L'0' || s[i] > L'9') return false;
    head = s.substr(0, dash);
    serial = s.substr(dash);
    return true;
}

// 去掉标题/文件名末尾已有的新/旧命名后缀，避免重复转换叠加：
//   "-布谷接盘" / "-布谷快跑" / "-布谷传说" / "-布谷御环"（现行命名），
//   "-无轨接取" / "-3k舞台" / "-4k防御"（更名前旧名兼容），
//   "-1k砖块" / "-2k横向" / "-Nk横向" / "-Nk"（更早旧版命名）。
// 重名副本文件名会带重名序号（如「曲名-布谷御环-2.xbgd」）：先剥尾部序号再剥后缀，
// 避免链式转换时序号阻断后缀识别、导致标题 / 文件名叠加。
inline std::wstring strip_fold_suffix(const std::wstring& s) {
    auto strip_once = [](const std::wstring& str) -> std::wstring {
        auto strip_if = [&str](const std::wstring& suf) -> std::wstring {
            if (str.size() > suf.size() && lower_w(str.substr(str.size() - suf.size())) == suf)
                return str.substr(0, str.size() - suf.size());
            return std::wstring();
        };
        for (const std::wstring& suf : {std::wstring(L"-布谷接盘"), std::wstring(L"-布谷快跑"),
                                        std::wstring(L"-布谷传说"), std::wstring(L"-布谷御环"),
                                        std::wstring(L"-无轨接取"), std::wstring(L"-3k舞台"),
                                        std::wstring(L"-4k防御"),
                                        std::wstring(L"-1k砖块"), std::wstring(L"-2k横向")}) {
            const std::wstring r = strip_if(suf);
            if (!r.empty()) return r;
        }
        // 旧版横向 2 键后缀 "-Nk横向" 带「横向」：先剥它，再剥普通 "-Nk"
        for (int n = 1; n <= 6; ++n) {
            const std::wstring r = strip_if(L"-" + std::to_wstring(n) + L"k横向");
            if (!r.empty()) return r;
        }
        for (int n = 1; n <= 6; ++n) {
            const std::wstring r = strip_if(L"-" + std::to_wstring(n) + L"k");
            if (!r.empty()) return r;
        }
        return std::wstring();
    };
    const std::wstring direct = strip_once(s);
    if (!direct.empty()) return direct;
    std::wstring head, serial;
    if (split_trailing_serial(s, head, serial)) {
        const std::wstring without_serial = strip_once(head);
        if (!without_serial.empty()) return without_serial;
    }
    return s;
}

// 标题是否已以目标玩法后缀结尾；允许后缀后紧跟重名序号「-N」（如「曲名-布谷传说-2」）。
inline bool title_ends_with_fold_suffix(const std::wstring& title, const std::wstring& suffix) {
    auto ends = [&suffix](const std::wstring& s) {
        return s.size() > suffix.size() && lower_w(s.substr(s.size() - suffix.size())) == suffix;
    };
    if (ends(title)) return true;
    std::wstring head, serial;
    return split_trailing_serial(title, head, serial) && ends(head);
}

// 将缺后缀 / 旧后缀的标题规范为目标玩法后缀；若末尾带重名序号「-N」则保留在最后。
inline std::wstring canonical_fold_title(const std::wstring& title, const std::wstring& suffix) {
    std::wstring head, serial;
    const bool has_serial = split_trailing_serial(title, head, serial);
    const std::wstring core = has_serial ? head : title;
    const std::wstring base = strip_fold_suffix(core);
    return (base.empty() ? core : base) + suffix + (has_serial ? serial : std::wstring());
}

// 是否为多键折叠谱摘要（折叠键数 1–6）。
inline bool is_folded_summary(const ChartSummary& c) {
    return c.fold_keys >= 1 && c.fold_keys < xg::kLaneCount;
}

// 是否为布谷接盘摘要（play: brick）。
inline bool is_brick_summary(const ChartSummary& c) {
    return c.play_brick;
}

// 是否为布谷御环摘要（fold: 4 + fold_style: defense）。
inline bool is_defense_summary(const ChartSummary& c) {
    return c.fold_defense && c.fold_keys == 4;
}

// 「多键折叠库」大分类同时收录折叠谱、布谷接盘谱与布谷御环谱。
inline bool in_fold_library_summary(const ChartSummary& c) {
    return is_folded_summary(c) || is_brick_summary(c) || is_defense_summary(c);
}

// 折叠库类型筛选是否命中：0=全部；1..6=该键数（不含布谷快跑 / 布谷传说 / 布谷御环）；
// 7=布谷快跑；8=布谷接盘；9=布谷传说；10=布谷御环。
// 公共实现：ChartSummary 与 xg::Chart 都带同名玩法字段，两个入口只做转调。
template <typename ChartLike>
inline bool fold_type_matches(int t, const ChartLike& c) {
    if (t == 0) return true;
    if (t == 8) return c.play_brick;
    if (c.play_brick) return false;
    if (t == 7) return c.fold_keys == 2 && c.fold_horizontal;
    if (t == 9) return c.fold_keys == 3 && c.fold_stage;
    if (t == 10) return c.fold_defense && c.fold_keys == 4;
    if (c.fold_defense) return false;
    if (c.fold_stage) return false;
    // 布谷快跑虽为 2 键折叠，但只归「布谷快跑」分类，不并入 2 键集合
    if (c.fold_keys == 2 && c.fold_horizontal) return false;
    return c.fold_keys == t;
}
inline bool fold_type_matches_summary(int t, const ChartSummary& c) {
    return fold_type_matches(t, c);
}
inline bool fold_type_matches_chart(int t, const xg::Chart& c) {
    return fold_type_matches(t, c);
}

// 命名玩法元数据表（布谷快跑 / 布谷传说 / 布谷御环 / 布谷接盘）：标题后缀规范化、
// 来源 / 简介 / 标签标注共用同一份描述。普通 N 键折叠谱（无专名）走通用文案，不在表内。
struct PlayModeMeta {
    const wchar_t* suffix;          // 标题 / 文件名后缀
    bool force_suffix;              // true：缺后缀或旧后缀时规范为 suffix；false：仅替换 old_suffix
    const wchar_t* old_suffix;      // 旧名后缀（可为空）
    const wchar_t* source;          // 曲库来源文案
    const wchar_t* description;     // 曲库简介
    std::initializer_list<const wchar_t*> tags;
};

inline const PlayModeMeta kRunMeta = {
    L"-布谷快跑", true, nullptr, L"多键折叠 · 布谷快跑",
    L"由原谱转换的布谷快跑谱（2 键横移折叠：左侧两键竖排、音符横向滚动）；"
    L"显示轨与原始音级分离，可在编辑页继续改轨 / 合并长按。",
    {L"折叠", L"布谷快跑"}};
inline const PlayModeMeta kStageMeta = {
    L"-布谷传说", true, nullptr, L"更多玩法 · 布谷传说",
    L"由原谱转换的布谷传说谱（左 / 上 / 右三向来音 + 单盾防御）："
    L"用三键把盾牌切到对应一侧挡住来音，软件自动按原音级发键。",
    {L"折叠", L"布谷传说"}};
inline const PlayModeMeta kDefenseMeta = {
    L"-布谷御环", true, nullptr, L"更多玩法 · 布谷御环",
    L"由原谱转换的布谷御环谱（圆环四周来音 + 鼠标移动盾牌防御）："
    L"移动鼠标转动圆环上的盾牌挡住来音，软件自动按原音级发键。",
    {L"折叠", L"布谷御环"}};
inline const PlayModeMeta kBrickMeta = {
    L"-布谷接盘", false, L"-无轨接取", L"更多玩法 · 布谷接盘",
    L"由原谱转换的布谷接盘谱面：玩家移动底部盘子接住下落的音符，软件自动按原音级发键。",
    {L"布谷接盘"}};

// ChartSummary 与 xg::Chart 都带同名玩法字段：按玩法返回命名玩法元数据（普通折叠 / 7 键返回空）。
template <typename ChartLike>
inline const PlayModeMeta* play_mode_meta(const ChartLike& c) {
    if (c.fold_keys == 2 && c.fold_horizontal) return &kRunMeta;
    if (c.fold_keys == 3 && c.fold_stage) return &kStageMeta;
    if (c.fold_keys == 4 && c.fold_defense) return &kDefenseMeta;
    if (c.play_brick) return &kBrickMeta;
    return nullptr;
}

// 标题按命名玩法规范后缀：缺后缀 / 旧后缀时补齐（保留重名序号），布谷接盘仅在带旧名时替换、不强行追加。
inline std::wstring normalize_play_title(const std::wstring& raw_title, const PlayModeMeta* m) {
    if (!m) return raw_title;
    std::wstring title = raw_title;
    if (m->force_suffix) {
        if (!title_ends_with_fold_suffix(title, m->suffix))
            title = canonical_fold_title(title, m->suffix);
        return title;
    }
    if (m->old_suffix) {
        std::wstring head, serial;
        const bool has_serial = split_trailing_serial(title, head, serial);
        const std::wstring core = has_serial ? head : title;
        const std::wstring old_suf(m->old_suffix);
        if (core.size() > old_suf.size() &&
            lower_w(core.substr(core.size() - old_suf.size())) == old_suf) {
            title = core.substr(0, core.size() - old_suf.size()) + m->suffix +
                    (has_serial ? serial : std::wstring());
        }
    }
    return title;
}

// 统一标注来源 / 简介 / 标签：命名玩法查元数据表；普通 N 键折叠谱按通用文案（含键数）。
inline void apply_play_meta(ChartSummary& s) {
    if (const PlayModeMeta* m = play_mode_meta(s)) {
        s.source = m->source;
        s.description = m->description;
        s.tags.assign(m->tags.begin(), m->tags.end());
        return;
    }
    if (!(s.fold_keys >= 1 && s.fold_keys < xg::kLaneCount)) return;
    s.source = L"多键折叠 · " + std::to_wstring(s.fold_keys) + L" 键";
    s.description = L"由原谱转换的 " + std::to_wstring(s.fold_keys) +
                    L" 键折叠谱；显示轨与原始音级分离，可在编辑页继续改轨 / 合并长按。";
    s.tags = {L"折叠", std::to_wstring(s.fold_keys) + L"键"};
}

inline bool is_ascii_alnum(const std::wstring& s) {
    if (s.empty()) return false;
    for (wchar_t ch : s)
        if (!((ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9'))) return false;
    return true;
}

// 从路径取文件名主干（去目录与 .xbgd 扩展名）。
inline std::wstring file_stem(const std::wstring& path) {
    std::wstring f = path;
    const size_t slash = f.find_last_of(L"\\/");
    if (slash != std::wstring::npos) f = f.substr(slash + 1);
    if (f.size() >= 5 && lower_w(f.substr(f.size() - 5)) == L".xbgd")
        f = f.substr(0, f.size() - 5);
    else {
        const size_t dot = f.find_last_of(L'.');
        if (dot != std::wstring::npos) f = f.substr(0, dot);
    }
    return f;
}

// 从解析好的 .xbgd 生成曲库摘要；随包两首内置谱保留手写简介，其余用通用说明
inline ChartSummary summary_from_chart(const std::wstring& rel_path, const xg::Chart& c) {
    ChartSummary s;
    const std::wstring stem = file_stem(rel_path);   // 校验 .xbgd 后再去后缀，非 .xbgd 走去扩展名兜底

    std::wstring title = xg::from_u8(c.title);
    // 命名玩法显示标题按元数据表规范后缀：缺后缀 / 旧后缀统一为现行名称（保留重名序号）。
    title = normalize_play_title(title, play_mode_meta(c));
    s.chart_file = rel_path;
    s.title = title.empty() ? std::wstring(L"未命名") : title;
    s.bpm = (int)std::lround(c.bpm);
    s.note_count = (int)c.notes.size();
    s.fold_keys = c.fold_keys;
    s.fold_horizontal = (c.fold_keys == 2 && c.fold_horizontal);
    s.fold_stage = (c.fold_keys == 3 && c.fold_stage);
    s.fold_defense = (c.fold_keys == 4 && c.fold_defense);
    s.play_brick = c.play_brick;
    // 旧版本重名副本只在文件名追加「-N」、标题未带序号：显示标题同步补上文件名序号，
    // 避免曲库列表出现完全相同的名称（新转换已直接写入标题）。
    {
        std::wstring stem_head, stem_serial;
        if (in_fold_library_summary(s) && split_trailing_serial(stem, stem_head, stem_serial) &&
            lower_w(stem_head) == lower_w(s.title)) {
            s.title += stem_serial;
        }
    }
    s.duration_sec = (int)std::ceil(
        static_cast<double>(xg::effective_lead_us(c) + c.end_us()) / 1000000.0);
    if (s.duration_sec < 1 && !c.notes.empty()) s.duration_sec = 1;
    s.preview_notes = preview_notes_from(c);

    // MIDI 导入的谱面在文件头留有 source:（来源文件名）与 midi:（曲速/音域摘要）；
    // 随包内置谱留有 builtin:（内置 id）；JSON 导入则为 json: 摘要。
    std::wstring import_source;
    std::string builtin_id;
    bool has_midi_meta = false;
    for (const std::string& l : c.meta_extra) {
        const std::string low = xg::u8_lower(xg::u8_trim(l));
        if (low.rfind("source:", 0) == 0)
            import_source = xg::from_u8(xg::u8_trim(l.substr(7)));
        else if (low.rfind("builtin:", 0) == 0)
            builtin_id = xg::u8_trim(l.substr(8));
        else if (low.rfind("midi:", 0) == 0)
            has_midi_meta = true;
    }

    // JSON 谱面自带的标注（写在生成谱面的注释里；MIDI 导入没有这些行，保持为空）：
    //   # 副标题：…（歌曲出处）  # 作者：…（谱面创作者）  # 乐器：recorder / guitar
    //   # 难度：1..3  # 标签：a / b  # 说明：…（可多行，合并为一行）
    std::wstring j_subtitle, j_author, j_instrument, j_notes;
    std::vector<std::wstring> j_tags;
    int j_difficulty = 0;
    for (const std::string& pl : c.preamble) {
        auto trim_w = [](const std::wstring& v) {
            size_t a = 0, b = v.size();
            while (a < b && (v[a] == L' ' || v[a] == L'\t' || v[a] == L'\r' || v[a] == L'\n')) ++a;
            while (b > a && (v[b - 1] == L' ' || v[b - 1] == L'\t' || v[b - 1] == L'\r' ||
                             v[b - 1] == L'\n'))
                --b;
            return v.substr(a, b - a);
        };
        const std::wstring t = trim_w(xg::from_u8(pl));
        if (t.rfind(L"# ", 0) != 0) continue;
        const std::wstring body = trim_w(t.substr(2));
        auto after = [&](const wchar_t* prefix) -> std::wstring {
            const std::wstring p(prefix);
            if (body.compare(0, p.size(), p) != 0) return std::wstring();
            return trim_w(body.substr(p.size()));
        };
        std::wstring v;
        if (!(v = after(L"副标题：")).empty()) {
            j_subtitle = v;
        } else if (!(v = after(L"作者：")).empty()) {
            j_author = v;
        } else if (!(v = after(L"乐器：")).empty()) {
            j_instrument = v;
        } else if (!(v = after(L"标签：")).empty()) {
            j_tags.clear();
            size_t pos = 0;
            while (pos <= v.size()) {
                const size_t sep = v.find(L" / ", pos);
                const size_t end = sep == std::wstring::npos ? v.size() : sep;
                const std::wstring tag = trim_w(v.substr(pos, end - pos));
                if (!tag.empty()) j_tags.push_back(tag);
                if (sep == std::wstring::npos) break;
                pos = sep + 3;
            }
        } else if (!(v = after(L"说明：")).empty()) {
            if (!j_notes.empty()) j_notes += L" ";
            j_notes += v;
        } else if (!(v = after(L"难度：")).empty()) {
            int d = 0;
            if (xg::parse_int_strict(v, &d) && d >= 0 && d <= 5) j_difficulty = d;
        }
    }

    // 内置曲目按谱面头部的 builtin: 标识识别（不再按标题猜），避免本地同名谱被误判。
    struct BuiltinMeta {
        const char* id;
        const wchar_t* source;
        const wchar_t* desc;
        int accent;
        const wchar_t* tag;
    };
    static const BuiltinMeta kBuiltinMeta[] = {
        {"xiaoxingxing", L"内置曲库",
         L"随包的公有领域旋律，音程简单、节奏规整，适合第一次跟着节拍按键。", 0, L"入门"},
        {"hold-test", L"内置测试谱面",
         L"3 条长条与 4 个单音交替，用来验证长按判定、持续条渲染与松手结算。", 3, L"长按"},
        {"frere-jacques", L"内置曲库",
         L"法国民谣《Frère Jacques》（约 18 世纪，公有领域）；短句重复、只用到 1–6 级，适合入门跟弹。",
         1, L"民谣"},
        {"ode-to-joy", L"内置曲库",
         L"贝多芬《第九交响曲》第四乐章主题（1824，公有领域）；以级进为主，节奏规整。", 4, L"古典"},
        {"london-bridge", L"内置曲库",
         L"英国传统童谣《London Bridge Is Falling Down》（曲调 1879 年刊印，公有领域）；三音上行乐句重复，适合练级进与跳进。",
         2, L"童谣"},
        {"mary-lamb", L"内置曲库",
         L"美国传统童谣《Mary Had a Little Lamb》（歌词 1830 年，公有领域）；只用到 do / re / mi / sol 四个音，难度最低。",
         5, L"童谣"},
        {"jingle-bells", L"内置曲库",
         L"James Lord Pierpont《Jingle Bells》副歌（1857，公有领域）；7 键简化版，以 mi 音反复与跳进为主。",
         6, L"儿歌"},
    };
    const BuiltinMeta* bm = nullptr;
    if (!builtin_id.empty() && !(s.fold_keys >= 1 && s.fold_keys < 7) && !c.play_brick &&
        !s.fold_defense) {
        for (const BuiltinMeta& b : kBuiltinMeta)
            if (builtin_id == b.id) { bm = &b; break; }
    }
    if (bm) {
        s.id = xg::from_u8(bm->id);
        s.source = bm->source;
        s.description = bm->desc;
        s.builtin = true;
        s.accent = bm->accent;
        s.tags = {L"内置", bm->tag};
        // 随包内置曲目统一按竖笛、难度 1 星展示（详情卡与列表音色胶囊）
        s.instrument = L"recorder";
        s.difficulty = 1;
    } else if (!import_source.empty()) {
        s.id = stem;
        s.source = L"导入谱面 · " + import_source;
        {
            const std::wstring low_src = xg::w_lower(import_source);
            const bool mid_ext = low_src.size() >= 4 &&
                                 (low_src.compare(low_src.size() - 4, 4, L".mid") == 0 ||
                                  (low_src.size() >= 5 &&
                                   low_src.compare(low_src.size() - 5, 5, L".midi") == 0));
            s.midi_import = has_midi_meta || mid_ext;
        }
        s.subtitle = j_subtitle;
        s.author = j_author;
        s.instrument = j_instrument;
        s.notes_text = j_notes;
        s.difficulty = j_difficulty;
        s.description =
            j_notes.empty()
                ? L"由 " + import_source +
                      L" 导入的事件谱（未量化）；可在编辑页继续打磨，保存后自动更新音符数与时长。"
                : j_notes;
        s.builtin = false;
        s.accent = accent_for_title(s.title);
        s.tags = {L"导入"};
        // JSON 谱面自带的标签跟在「导入」之后（去重）；MIDI 导入仍只有「导入」
        for (const std::wstring& tag : j_tags)
            if (std::find(s.tags.begin(), s.tags.end(), tag) == s.tags.end()) s.tags.push_back(tag);
    } else {
        s.id = stem;
        s.source = L"本地谱面 · charts 目录";
        s.description = L"来自 charts 目录的本地谱面，可在编辑页继续打磨；保存后自动更新音符数与时长。";
        s.builtin = false;
        s.accent = accent_for_title(s.title);
        s.tags = {L"本地"};
    }
    // 音色：吉他谱面在曲库详情 / JSON 导出中标注 guitar；切回竖笛后不再保留旧的吉他标注。
    if (c.instrument == xg::Instrument::Guitar) s.instrument = L"guitar";
    else if (xg::w_lower(s.instrument) == L"guitar") s.instrument.clear();
    // 难度：头部 difficulty:（含编辑页保存的显式 0）优先于旧 JSON 注释 # 难度：
    if (c.difficulty >= 0 && c.difficulty <= 5) s.difficulty = c.difficulty;
    // 折叠谱 / 布谷接盘 / 布谷御环统一标注来源与标签，方便在「多键折叠库」筛选里识别。
    apply_play_meta(s);
    return s;
}

inline ChartSummary make_draft_summary(int n) {
    ChartSummary c;
    c.id = L"draft-" + std::to_wstring(n);
    c.title = L"新谱面";
    c.source = L"本地草稿 · 未保存";
    c.description = L"新建的空白谱面：按 1–7 或 A S D F J K L 录入音符，Ctrl+S 保存到 charts 目录后即可跟弹。";
    c.bpm = 120;
    c.duration_sec = 0;
    c.note_count = 0;
    c.draft = true;
    c.favorite = false;
    c.accent = 2;
    c.tags = {L"草稿"};
    c.chart_file.clear();
    return c;
}

inline xg::Chart draft_chart(const ChartSummary& sm) {
    xg::Chart c;
    c.title = xg::to_u8(sm.title.empty() ? std::wstring(L"新谱面") : sm.title);
    c.bpm = sm.bpm > 0 ? (double)sm.bpm : 120.0;
    c.step = 8;
    c.lead_us = 2000000;
    return c;
}


// 入库 / 草稿保存时给 chart id 去重（定义在 studio_model.cpp）
std::wstring unique_chart_id(const std::vector<ChartSummary>& charts, const std::wstring& base,
                             int skip_index = -1);

} // namespace detail
} // namespace studio

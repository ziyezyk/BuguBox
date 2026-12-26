// studio_model.cpp —— 主界面状态、真实曲库装载与编谱器编辑内核
#include "studio_model.h"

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

namespace studio {
namespace {

// 折叠谱只是少按键布局的微调副本：原始音级与节奏时刻必须与原 7 键谱一致。
// 因此折叠态只允许改显示轨 / 合并组；涉及节奏、音符集合、量化的入口统一拒绝。
const wchar_t* const kFoldedEditDenied =
    L"折叠谱只调整显示轨与合并组；改节奏、增删音符请先「还原普通谱」或到 7 键原谱编辑";
const wchar_t* const kFoldedStepReadonly =
    L"折叠谱的步进为只读（保持与原谱一致）；标题与 BPM 仍可修改";
const wchar_t* const kBrickEditDenied =
    L"无轨接取谱只调整横向坐标 x；改节奏、增删音符请到原 7 键谱编辑";
const wchar_t* const kBrickStepReadonly =
    L"无轨接取谱的节奏为只读（保持与原谱一致）；横向坐标 x 可直接修改";

std::wstring lower_w(std::wstring s) {
    return xg::w_lower(std::move(s));
}

std::wstring ms_text(int64_t us) {
    // 统一整毫秒显示：毫秒以下四舍五入（1–2ms 无可感差异，显示不再带小数）
    const long long ms = (long long)std::llround(static_cast<double>(us) / 1000.0);
    return std::to_wstring(ms);
}

std::wstring lane_label(int lane) {
    return xg::from_u8(xg::lane_key(lane)) + L" " + xg::from_u8(xg::lane_solfege(lane));
}

PreviewNote preview_note_from(const xg::Chart& c, size_t i) {
    const xg::Note& n = c.notes[i];
    PreviewNote p;
    p.lane = n.lane;
    p.at_ms = (int)std::llround(static_cast<double>(n.at) / 1000.0);
    p.hold_ms = (int)std::llround(static_cast<double>(n.hold) / 1000.0);
    const int64_t g = c.gap_us(i);
    p.gap_ms = g < 0 ? 0 : (int)std::llround(static_cast<double>(g) / 1000.0);
    return p;
}

std::vector<PreviewNote> preview_notes_from(const xg::Chart& c) {
    std::vector<PreviewNote> out;
    out.reserve(c.notes.size());
    for (size_t i = 0; i < c.notes.size(); ++i) out.push_back(preview_note_from(c, i));
    return out;
}

int accent_for_title(const std::wstring& title) {
    unsigned h = 0;
    for (wchar_t ch : title) h = h * 131u + static_cast<unsigned>(ch);
    return static_cast<int>(h % 7u);
}

std::wstring file_name_w(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

std::wstring stem_w(const std::wstring& path) {
    std::wstring name = file_name_w(path);
    const size_t dot = name.find_last_of(L'.');
    return dot == std::wstring::npos ? name : name.substr(0, dot);
}

std::wstring ext_lower_w(const std::wstring& path) {
    std::wstring name = file_name_w(path);
    const size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos) return std::wstring();
    return lower_w(name.substr(dot + 1));
}

// 文件名清洗：Windows 非法字符换成 '_'，去首尾空格 / 点；空则「未命名」
std::wstring sanitize_stem(const std::wstring& title) {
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
std::string local_iso_minute() {
    const std::time_t t = std::time(nullptr);
    std::tm tmv{};
    if (const std::tm* p = std::localtime(&t)) tmv = *p;
    char buf[32] = {0};
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M", &tmv);
    return buf;
}

bool rel_exists(const std::wstring& base_dir, const std::wstring& rel) {
    return xg::file_exists(base_dir + L"\\" + rel);
}

// charts 目录可能不存在（用户只拷贝了 exe 到空目录）：任何写入前先确保目录存在。
bool ensure_charts_dir(const std::wstring& base_dir) {
    if (base_dir.empty()) return false;
    return xg::ensure_directory(base_dir + L"\\charts");
}

// 是否由外部格式（MIDI / JSON）导入并带有 imported: 头：这类谱面打开即保存原始时值快照，
// 供「R 还原」回到导入时的状态；非导入谱（本地 / 内置 / 草稿）仍在首次量化前懒保存。
bool chart_is_imported(const xg::Chart& c) {
    for (const std::string& line : c.meta_extra) {
        if (xg::u8_lower(xg::u8_trim(line)).rfind("imported:", 0) == 0) return true;
    }
    return false;
}

// 事件表显示行：折叠谱同一 merge_group 的音符压缩为一行「合N」；普通 7 键谱不允许合并，
// 每个音符独立一行（历史文件里残留的 merge_group 在解析时已清除）。
// 合并行放在组内首音的位置，起始=首音 at，按下=末音结束−首音起始（至少 1us），
// 间隔等派生值由调用方按相邻显示行计算。
std::vector<StudioModel::EditorViewRow> build_editor_rows(const xg::Chart& c) {
    std::vector<StudioModel::EditorViewRow> rows;
    const size_t n = c.notes.size();
    const bool folded = c.fold_keys >= 1 && c.fold_keys < xg::kLaneCount;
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
            r.x_head = nt.x_head;   // 无轨接取谱行内 x 头 / x 尾（其余谱面为 -1）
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

// 去掉标题/文件名末尾已有的新/旧命名后缀，避免重复转换叠加：
//   "-无轨接取" / "-布谷快跑"（现行命名），"-1k砖块" / "-2k横向" / "-Nk横向" / "-Nk"（旧版命名）。
std::wstring strip_fold_suffix(const std::wstring& s) {
    auto strip_if = [&s](const std::wstring& suf) -> std::wstring {
        if (s.size() > suf.size() && lower_w(s.substr(s.size() - suf.size())) == suf)
            return s.substr(0, s.size() - suf.size());
        return std::wstring();
    };
    for (const std::wstring& suf : {std::wstring(L"-无轨接取"), std::wstring(L"-布谷快跑"),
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
    return s;
}

// 是否为多键折叠谱摘要（折叠键数 1–6）。
bool is_folded_summary(const ChartSummary& c) {
    return c.fold_keys >= 1 && c.fold_keys < xg::kLaneCount;
}

// 是否为无轨接取摘要（play: brick）。
bool is_brick_summary(const ChartSummary& c) {
    return c.play_brick;
}

// 「多键折叠库」大分类同时收录折叠谱与无轨接取谱。
bool in_fold_library_summary(const ChartSummary& c) {
    return is_folded_summary(c) || is_brick_summary(c);
}

// 折叠库类型筛选是否命中：0=全部；1..6=该键数（不含布谷快跑）；7=布谷快跑（2 键横移谱）；8=无轨接取。
bool fold_type_matches_summary(int t, const ChartSummary& c) {
    if (t == 0) return true;
    if (t == 8) return c.play_brick;
    if (c.play_brick) return false;
    if (t == 7) return c.fold_keys == 2 && c.fold_horizontal;
    // 布谷快跑虽为 2 键折叠，但只归「布谷快跑」分类，不并入 2 键集合
    if (c.fold_keys == 2 && c.fold_horizontal) return false;
    return c.fold_keys == t;
}
bool fold_type_matches_chart(int t, const xg::Chart& c) {
    if (t == 0) return true;
    if (t == 8) return c.play_brick;
    if (c.play_brick) return false;
    if (t == 7) return c.fold_keys == 2 && c.fold_horizontal;
    if (c.fold_keys == 2 && c.fold_horizontal) return false;
    return c.fold_keys == t;
}

// 无轨接取统一标注来源与标签（列表 / 详情显示「无轨接取」）。
void apply_brick_meta(ChartSummary& s) {
    if (!s.play_brick) return;
    s.source = L"更多玩法 · 无轨接取";
    s.description = L"由原谱转换的无轨接取谱面：玩家移动底部盘子接住下落的音符，软件自动按原音级发键。";
    s.tags = {L"无轨接取"};
}

// 折叠谱统一标注来源与标签：布谷快跑单独命名，其余仍按键数。
void apply_fold_meta(ChartSummary& s) {
    if (!(s.fold_keys >= 1 && s.fold_keys < 7)) return;
    if (s.fold_keys == 2 && s.fold_horizontal) {
        s.source = L"多键折叠 · 布谷快跑";
        s.description = L"由原谱转换的布谷快跑谱（2 键横移折叠：左侧两键竖排、音符横向滚动）；"
                        L"显示轨与原始音级分离，可在编辑页继续改轨 / 合并长按。";
        s.tags = {L"折叠", L"布谷快跑"};
        return;
    }
    s.source = L"多键折叠 · " + std::to_wstring(s.fold_keys) + L" 键";
    s.description = L"由原谱转换的 " + std::to_wstring(s.fold_keys) +
                    L" 键折叠谱；显示轨与原始音级分离，可在编辑页继续改轨 / 合并长按。";
    s.tags = {L"折叠", std::to_wstring(s.fold_keys) + L"键"};
}

bool is_ascii_alnum(const std::wstring& s) {
    if (s.empty()) return false;
    for (wchar_t ch : s)
        if (!((ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9'))) return false;
    return true;
}

// 从路径取文件名主干（去目录与 .xbgd 扩展名）。
std::wstring file_stem(const std::wstring& path) {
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
ChartSummary summary_from_chart(const std::wstring& rel_path, const xg::Chart& c) {
    ChartSummary s;
    const std::wstring stem = file_stem(rel_path);   // 校验 .xbgd 后再去后缀，非 .xbgd 走去扩展名兜底

    std::wstring title = xg::from_u8(c.title);
    // 布谷快跑显示标题统一以「-布谷快跑」结尾：旧版转换出的 "-2k横向" / "-2k" 标题也按新名称展示
    if (c.fold_keys == 2 && c.fold_horizontal) {
        const std::wstring suffix = L"-布谷快跑";
        const bool has = title.size() > suffix.size() &&
                         lower_w(title.substr(title.size() - suffix.size())) == suffix;
        if (!has) {
            const std::wstring base = strip_fold_suffix(title);
            title = (base.empty() ? title : base) + suffix;
        }
    }
    s.chart_file = rel_path;
    s.title = title.empty() ? std::wstring(L"未命名") : title;
    s.bpm = (int)std::lround(c.bpm);
    s.note_count = (int)c.notes.size();
    s.fold_keys = c.fold_keys;
    s.fold_horizontal = (c.fold_keys == 2 && c.fold_horizontal);
    s.play_brick = c.play_brick;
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
            wchar_t* endp = nullptr;
            const long d = std::wcstol(v.c_str(), &endp, 10);
            if (endp && *endp == L'\0' && d >= 0 && d <= 5) j_difficulty = (int)d;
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
    if (!builtin_id.empty() && !(s.fold_keys >= 1 && s.fold_keys < 7) && !c.play_brick) {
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
    // 折叠谱 / 无轨接取统一标注来源与标签，方便在「多键折叠库」筛选里识别。
    apply_fold_meta(s);
    apply_brick_meta(s);
    return s;
}

ChartSummary make_draft_summary(int n) {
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

xg::Chart draft_chart(const ChartSummary& sm) {
    xg::Chart c;
    c.title = xg::to_u8(sm.title.empty() ? std::wstring(L"新谱面") : sm.title);
    c.bpm = sm.bpm > 0 ? (double)sm.bpm : 120.0;
    c.step = 8;
    c.lead_us = 2000000;
    return c;
}

} // namespace

std::wstring instrument_label(const std::wstring& raw) {
    const std::wstring l = xg::w_lower(raw);
    if (l == L"recorder") return L"竖笛";
    if (l == L"guitar") return L"吉他";
    return raw;
}

std::wstring difficulty_label(int difficulty) {
    switch (difficulty) {
    case 1:  return L"入门";
    case 2:  return L"进阶";
    case 3:  return L"挑战";
    default: return std::wstring();
    }
}

bool load_chart_with_summary(const std::wstring& abs_path, xg::Chart& chart, ChartSummary& summary,
                             std::wstring& err) {
    err.clear();
    std::string text;
    if (!xg::file_read_all(abs_path, text)) {
        err = L"读不到文件：" + abs_path;
        return false;
    }
    const xg::ParseResult pr = xg::chart_parse(text, chart);
    if (!pr.ok) {
        err = L"谱面解析失败";
        if (pr.line > 0) err += L"（第 " + std::to_wstring(pr.line) + L" 行）";
        err += L"：" + xg::from_u8(pr.msg);
        return false;
    }
    std::wstring name = abs_path;
    const size_t slash = name.find_last_of(L"\\/");
    if (slash != std::wstring::npos) name = name.substr(slash + 1);
    summary = summary_from_chart(L"charts\\" + name, chart);
    return true;
}

StudioModel::StudioModel() = default;

void StudioModel::set_base_dir(const std::wstring& dir) {
    base_dir_ = dir;
    load_favorites();
    load_ratings();
}

void StudioModel::load_ratings() {
    ratings_ = chart_rating::load(base_dir_);
}

chart_rating::Grade StudioModel::rating_for_chart_file(const std::wstring& rel) const {
    if (rel.empty()) return chart_rating::Grade::None;
    return chart_rating::lookup(ratings_, chart_rating::key_from_path(rel));
}

void StudioModel::refresh_ratings() {
    load_ratings();
    for (ChartSummary& c : charts_) {
        if (c.draft) {
            c.rating = chart_rating::Grade::None;
            continue;
        }
        // 摘要的 chart_file 与评分键（文件主干）一一对应；已有真实文件名的草稿转正也在此同步。
        c.rating = rating_for_chart_file(c.chart_file);
    }
    // 评分不参与筛选 / 排序：不重建 visible_，选中项、筛选与搜索原样保留。
}

std::wstring StudioModel::favorites_path() const {
    return base_dir_ + L"\\favorites.txt";
}

bool StudioModel::is_favorite_id(const std::wstring& id) const {
    if (id.empty()) return false;
    return std::find(favorite_ids_.begin(), favorite_ids_.end(), id) != favorite_ids_.end();
}

void StudioModel::load_favorites() {
    favorite_ids_.clear();
    if (base_dir_.empty()) return;
    std::string text;
    if (!xg::file_read_all(favorites_path(), text)) return;
    if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB &&
        (unsigned char)text[2] == 0xBF)
        text.erase(0, 3);   // 跳过 UTF-8 BOM
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        std::string line = text.substr(pos, eol - pos);
        pos = eol + 1;
        size_t a = 0, b = line.size();
        while (a < b && (line[a] == ' ' || line[a] == '\t' || line[a] == '\r')) ++a;
        while (b > a && (line[b - 1] == ' ' || line[b - 1] == '\t' || line[b - 1] == '\r')) --b;
        if (a < b) {
            const std::wstring id = xg::from_u8(line.substr(a, b - a));
            if (!id.empty() && !is_favorite_id(id)) favorite_ids_.push_back(id);
        }
        if (eol >= text.size()) break;
    }
}

void StudioModel::save_favorites() const {
    if (base_dir_.empty()) return;
    std::string out;
    for (const std::wstring& id : favorite_ids_) out += xg::to_u8(id) + "\n";
    xg::file_write_all(favorites_path(), out);
}

bool StudioModel::toggle_favorite(int idx) {
    if (idx < 0 || idx >= (int)charts_.size()) return false;
    ChartSummary& sm = charts_[idx];
    sm.favorite = !sm.favorite;
    if (!sm.draft) {
        auto it = std::find(favorite_ids_.begin(), favorite_ids_.end(), sm.id);
        if (sm.favorite) {
            if (it == favorite_ids_.end()) favorite_ids_.push_back(sm.id);
        } else if (it != favorite_ids_.end()) {
            favorite_ids_.erase(it);
        }
        save_favorites();
    }
    rebuild_visible();   // 在「收藏」页取消收藏会立刻从列表移除
    return sm.favorite;
}

void StudioModel::clear_library() {
    charts_.clear();
    visible_.clear();
    selected_ = -1;
    library_scroll = 0.0;
    editing_ = -1;
    editor_loaded_ = false;
    editor_dirty_ = false;
    editor_chart_ = xg::Chart();
    invalidate_editor_rows();
    editor_path_.clear();
    editor_row = editor_field = editor_scroll = 0;
    editor_selected.clear();
    editor_edit_active = editor_edit_fresh = false;
    editor_edit_buf.clear();
    recording = false;
    record_notes = record_held = record_elapsed_ms = 0;
    preview_playing = false;
    preview_pos = 0.0;
    preview_zoom = 2.0;
    preview_x_drag_cancel();
    preview_track_drag_cancel();
    preview_panel_ratio = 0.74;
    fold_panel_visible = false;
    fold_panel_keys = 4;
    fold_panel_horiz = false;
    fold_panel_brick = false;
    quantize_panel_visible = false;
    quantize_grid = 8;
    quantize_strength = 100;
    meta_edit_active = false;
    meta_edit_fresh = false;
    meta_edit_field = 0;
    meta_edit_buf.clear();
    undo_.clear();
    redo_.clear();
    imported_raw_.clear();
    has_raw_ = false;
    last_error_.clear();
}

// 入库 / 草稿保存时给 chart id 去重：被其它条目占用时追加 -2 / -3… 后缀。
// 仅用于避免与内置拼音 id、草稿 id 等撞名，正常情况直接返回 base。
std::wstring unique_chart_id(const std::vector<ChartSummary>& charts, const std::wstring& base,
                             int skip_index = -1) {
    auto taken = [&](const std::wstring& id) {
        for (size_t i = 0; i < charts.size(); ++i) {
            if (static_cast<int>(i) == skip_index) continue;
            if (charts[i].id == id) return true;
        }
        return false;
    };
    if (!taken(base)) return base;
    for (int n = 2; n < 100000; ++n) {
        const std::wstring cand = base + L"-" + std::to_wstring(n);
        if (!taken(cand)) return cand;
    }
    return base + L"-x";
}

bool StudioModel::add_chart_from_text(const std::wstring& rel_path, const std::string& text) {
    xg::Chart c;
    const xg::ParseResult r = xg::chart_parse(text, c);
    if (!r.ok) return false;
    ChartSummary sm = summary_from_chart(rel_path, c);
    sm.id = unique_chart_id(charts_, sm.id);
    sm.favorite = is_favorite_id(sm.id);
    sm.rating = rating_for_chart_file(sm.chart_file);
    charts_.push_back(sm);
    rebuild_visible();
    return true;
}

bool StudioModel::delete_chart(int idx) {
    if (idx < 0 || idx >= (int)charts_.size()) {
        last_error_ = L"没有选中的谱面";
        return false;
    }
    const std::wstring rel = charts_[idx].chart_file;
    if (!rel.empty()) {
        const std::wstring abs = base_dir_ + L"\\" + rel;
        if (!xg::file_remove(abs)) {
            last_error_ = L"删除谱面文件失败：" + rel;
            return false;
        }
    }
    // 收藏记录同步移除，避免日后同名文件误带收藏标记
    if (!charts_[idx].draft && charts_[idx].favorite) {
        auto fit = std::find(favorite_ids_.begin(), favorite_ids_.end(), charts_[idx].id);
        if (fit != favorite_ids_.end()) {
            favorite_ids_.erase(fit);
            save_favorites();
        }
    }
    // 评分记录同步移除，避免日后同名文件继承旧的评分字母
    if (!charts_[idx].draft) {
        const std::wstring rkey = chart_rating::key_from_path(charts_[idx].chart_file);
        if (!rkey.empty()) {
            ratings_.erase(std::remove_if(ratings_.begin(), ratings_.end(),
                                          [&](const std::pair<std::wstring, chart_rating::Grade>& kv) {
                                              return kv.first == rkey;
                                          }),
                           ratings_.end());
            chart_rating::erase(base_dir_, rkey);
        }
    }
    const bool was_editing = (editing_ == idx);
    charts_.erase(charts_.begin() + idx);
    if (was_editing) {
        editing_ = -1;
        editor_loaded_ = false;
        editor_dirty_ = false;
        editor_chart_ = xg::Chart();
        invalidate_editor_rows();
        editor_path_.clear();
        clear_editor_session();
    } else if (editing_ > idx) {
        --editing_;
    }
    if (selected_ == idx) selected_ = -1;
    else if (selected_ > idx) --selected_;
    rebuild_visible();
    last_error_.clear();
    return true;
}

void StudioModel::go(Page p) {
    if (p == Page::Editor && !editor_loaded_) {
        int idx = editing_ >= 0 ? editing_ : selected_;
        if (idx < 0 && !charts_.empty()) idx = 0;
        if (idx >= 0 && open_editor(idx)) return;
        if (charts_.empty() && new_chart()) return;
        page = Page::Library;
        return;
    }
    page = p;
    if (p != Page::Editor) preview_playing = false;
    if (p != Page::Settings) {
        speed_input_cancel();
        settings_keys_detail = false;
        settings_more_keys_detail = false;
        settings_scroll = 0.0f;
        settings_scroll_max = 0.0f;
    }
}

void StudioModel::back_to_library() {
    preview_playing = false;
    page = Page::Library;
}

void StudioModel::clear_editor_session() {
    editor_row = editor_field = editor_scroll = 0;
    editor_selected.clear();
    // 普通谱打开即选中第 1 行；折叠谱选择框独立于多选集合，多选只由右侧点击建立，初始为空。
    if (!editor_is_folded() && !editor_view_rows().empty()) editor_selected.push_back(0);
    editor_edit_active = false;
    editor_edit_fresh = false;
    editor_edit_buf.clear();
    meta_edit_active = false;
    meta_edit_fresh = false;
    meta_edit_buf.clear();
    quantize_panel_visible = false;
    recording = false;
    record_notes = record_held = record_elapsed_ms = 0;
    preview_playing = false;
    preview_pos = 0.0;
    preview_zoom = 2.0;
    preview_x_drag_cancel();
    preview_track_drag_cancel();
    undo_.clear();
    redo_.clear();
    imported_raw_.clear();
    imported_raw_step_ = 8;
    imported_raw_event_mode_ = false;
    has_raw_ = false;
}

void StudioModel::save_import_snapshot() {
    imported_raw_ = editor_chart_.notes;
    imported_raw_step_ = editor_chart_.step;
    imported_raw_event_mode_ = editor_chart_.event_mode;
    has_raw_ = true;
}

// ---- 轨道预览缩放（判定线固定底部，谱面从上往下落） ----
namespace {
constexpr double kPreviewZooms[] = {1.0, 1.5, 2.0, 3.0, 4.0, 6.0, 8.0, 12.0, 16.0, 18.0, 20.0};
constexpr double kPreviewZoomMax = 20.0;
constexpr double kPreviewZoomDefault = 2.0;   // 默认倍率，也是「适应」回到的倍率
}  // namespace

void StudioModel::preview_zoom_in() {
    for (double z : kPreviewZooms) {
        if (z > preview_zoom + 1e-6) {
            preview_zoom = z;
            return;
        }
    }
    preview_zoom = kPreviewZoomMax;
}

void StudioModel::preview_zoom_out() {
    double prev = 1.0;
    for (double z : kPreviewZooms) {
        if (z >= preview_zoom - 1e-6) break;
        prev = z;
    }
    preview_zoom = prev;
}

void StudioModel::preview_zoom_fit() {
    preview_zoom = kPreviewZoomDefault;
}

void StudioModel::preview_scroll_win(double delta_win) {
    // 步长按判定线上方可视窗口占比换算成整曲比例；滚轮在缩放后步长随之变小
    const double win = 1.0 / std::max(1.0, preview_zoom);
    preview_pos = std::max(0.0, std::min(1.0, preview_pos + delta_win * win));
}

void StudioModel::preview_seek_to_row(int row) {
    if (!editor_loaded_) return;
    const auto rows = editor_view_rows();
    if (row < 0 || row >= (int)rows.size()) return;
    const xg::Chart& ch = editor_chart_;
    const double total = (double)(xg::effective_lead_us(ch) + ch.end_us());
    if (total <= 1.0) return;
    const double t = (double)xg::effective_lead_us(ch) + (double)rows[(size_t)row].at;
    preview_pos = std::max(0.0, std::min(1.0, t / total));
}

bool StudioModel::open_editor(int chart_index) {
    if (chart_index < 0 || chart_index >= (int)charts_.size()) return false;
    ChartSummary& sm = charts_[chart_index];
    xg::Chart c;
    std::wstring abs_path;
    if (!sm.chart_file.empty()) {
        abs_path = base_dir_ + L"\\" + sm.chart_file;
        std::string text;
        if (!xg::file_read_all(abs_path, text)) {
            last_error_ = L"读不到谱面文件：" + sm.chart_file;
            return false;
        }
        const xg::ParseResult r = xg::chart_parse(text, c);
        if (!r.ok) {
            last_error_ = L"谱面解析失败（" + sm.chart_file + L" 第 " + std::to_wstring(r.line) +
                          L" 行）：" + xg::from_u8(r.msg);
            return false;
        }
    } else {
        c = draft_chart(sm);
    }
    editing_ = chart_index;
    selected_ = chart_index;
    // 折叠谱只归「多键折叠库」：从其它入口（--start-chart 等）打开时同步筛选，
    // 保证返回曲库后它仍在列表里；从折叠库打开普通谱则切回「全部」。
    // 类型筛选与谱面键数不一致时复位为「全部」，避免返回曲库后看不到刚打开的谱面。
    if (in_fold_library_summary(sm)) {
        filter_ = Filter::Folded;
        if (fold_type_ != 0 && !fold_type_matches_summary(fold_type_, sm)) fold_type_ = 0;
    } else {
        if (filter_ == Filter::Folded) filter_ = Filter::All;
        fold_type_ = 0;
    }
    editor_chart_ = c;
    invalidate_editor_rows();
    editor_path_ = abs_path;
    editor_loaded_ = true;
    editor_dirty_ = false;
    clear_editor_session();
    if (chart_is_imported(editor_chart_)) save_import_snapshot();   // 导入时快照，R 可随时还原
    rebuild_visible();
    page = Page::Editor;
    return true;
}

bool StudioModel::new_chart() {
    for (int i = 0; i < (int)charts_.size(); ++i) {
        if (charts_[i].draft) return open_editor(i);
    }
    int n = 1;
    for (;;) {
        const std::wstring cand = L"draft-" + std::to_wstring(n);
        bool used = false;
        for (const auto& c : charts_) {
            if (c.id == cand) { used = true; break; }
        }
        if (!used) break;
        ++n;
    }
    charts_.push_back(make_draft_summary(n));
    filter_ = Filter::All;   // 草稿归「全部」；折叠库里新建后也能返回看到
    fold_type_ = 0;
    rebuild_visible();
    return open_editor((int)charts_.size() - 1);
}

void StudioModel::select_chart(int idx) {
    if (idx >= 0 && idx < (int)charts_.size()) selected_ = idx;
}

void StudioModel::select_next(int delta) {
    if (visible_.empty()) return;
    int pos = -1;
    for (int i = 0; i < (int)visible_.size(); ++i)
        if (visible_[i] == selected_) { pos = i; break; }
    if (pos < 0) pos = 0;
    else pos = (pos + delta + (int)visible_.size()) % (int)visible_.size();
    selected_ = visible_[pos];
}

void StudioModel::set_filter(Filter f) {
    filter_ = f;
    if (f != Filter::Folded) fold_type_ = 0;   // 类型筛选只在折叠库内生效
    library_scroll = 0.0;                      // 列表内容变化后回到顶部
    rebuild_visible();
}

void StudioModel::set_fold_type(int n) {
    if (n < 0) n = 0;
    if (n > 8) n = 8;   // 1..6 键数 / 7 = 布谷快跑 / 8 = 无轨接取
    fold_type_ = n;
    library_scroll = 0.0;
    rebuild_visible();
}

void StudioModel::set_search(const std::wstring& q) {
    search_ = q;
    library_scroll = 0.0;
    rebuild_visible();
}

namespace {
// q_lower 为已小写的查询串（空 = 不按关键词过滤）；标题/来源/描述逐字符忽略大小写匹配，不再反复拷贝小写串。
bool matches_chart(const ChartSummary& c, Filter f, int fold_type, const std::wstring& q_lower,
                   bool has_query) {
    // 「全部」排除折叠谱与无轨接取（它们只在「多键折叠库」）；「收藏」列出所有已收藏谱面（含折叠谱 / 无轨接取）。
    const bool folded = in_fold_library_summary(c);
    if (f == Filter::Folded) {
        if (!folded) return false;
        if (!fold_type_matches_summary(fold_type, c)) return false;   // 按键数 / 布谷快跑 / 无轨接取分类
    } else if (f == Filter::Favorite) {
        if (!c.favorite) return false;                                  // 收藏页列出已收藏的普通谱与折叠谱
    } else {
        if (folded) return false;
    }
    if (!has_query) return true;
    if (xg::w_icontains(c.title, q_lower) ||
        xg::w_icontains(c.source, q_lower) ||
        xg::w_icontains(c.description, q_lower) ||
        xg::w_icontains(c.subtitle, q_lower) ||
        xg::w_icontains(c.author, q_lower))
        return true;
    for (const std::wstring& tag : c.tags)
        if (xg::w_icontains(tag, q_lower)) return true;
    // 拼音首字母搜索：查询为纯 ASCII 字母/数字时，按标题各字（含拉丁字母、数字）
    // 的首字母串前缀匹配。例：标题「小星星」→ 首字母串 "xxx"，输入 x / xx 都能命中。
    if (is_ascii_alnum(q_lower)) {
        const std::wstring ini = py::initials(c.title);
        if (ini.size() >= q_lower.size() && ini.compare(0, q_lower.size(), q_lower) == 0)
            return true;
    }
    return false;
}
} // namespace

bool StudioModel::matches(const ChartSummary& c, Filter f, int fold_type, const std::wstring& q) {
    return matches_chart(c, f, fold_type, xg::w_lower(q), !q.empty());
}

void StudioModel::rebuild_visible() {
    visible_.clear();
    const std::wstring q_lower = xg::w_lower(search_);
    const bool has_query = !search_.empty();
    for (int i = 0; i < (int)charts_.size(); ++i)
        if (matches_chart(charts_[i], filter_, fold_type_, q_lower, has_query)) visible_.push_back(i);
    bool still = false;
    for (int i : visible_) if (i == selected_) { still = true; break; }
    if (!still) selected_ = visible_.empty() ? -1 : visible_.front();
}

const ChartSummary* StudioModel::selected_summary() const {
    if (selected_ < 0 || selected_ >= (int)charts_.size()) return nullptr;
    return &charts_[selected_];
}

const ChartSummary* StudioModel::editing_summary() const {
    if (editing_ < 0 || editing_ >= (int)charts_.size()) return nullptr;
    return &charts_[editing_];
}

// ---------------------------------------------------------------- 编辑页（编谱器内核）

namespace {
constexpr int kEditorUndoMax = 200;
constexpr int64_t kInsertGapUs = 94000;   // 插入默认间隔 94ms（样本中位数）
constexpr size_t kMaxTitleChars = 64;     // 谱名上限（宽字符数），避免标题撑破头部与卡片
} // namespace

void StudioModel::apply_edit(const EditorEdit& e, bool forward) {
    invalidate_editor_rows();
    auto& notes = editor_chart_.notes;
    switch (e.kind) {
    case EditorEdit::Insert:
        if (forward) {
            notes.insert(notes.begin() + (long long)e.idx, e.note);
            if (e.delta != 0) {
                for (size_t i = e.idx + 1; i < notes.size(); ++i) notes[i].at += e.delta;
            }
        } else {
            if (e.delta != 0) {
                for (size_t i = e.idx + 1; i < notes.size(); ++i) notes[i].at -= e.delta;
            }
            notes.erase(notes.begin() + (long long)e.idx);
        }
        break;
    case EditorEdit::Remove:
        if (forward) notes.erase(notes.begin() + (long long)e.idx);
        else notes.insert(notes.begin() + (long long)e.idx, e.note);
        break;
    case EditorEdit::SetHold:
        notes[e.idx].hold = forward ? e.hold_after : e.note.hold;
        break;
    case EditorEdit::SetAt:
        notes[e.idx].at = forward ? e.at_after : e.note.at;
        break;
    case EditorEdit::ShiftTail:
        for (size_t i = e.idx; i < notes.size(); ++i) {
            notes[i].at += forward ? e.delta : -e.delta;
            if (notes[i].at < 0) notes[i].at = 0;
        }
        break;
    case EditorEdit::SetMeta:
        if (e.scale_meta) {
            // 改 BPM 连带缩放了全部时值：整谱还原，避免浮点往返误差累积。
            editor_chart_ = forward ? e.after : e.before;
            imported_raw_ = forward ? e.raw_after : e.raw_before;
            has_raw_ = forward ? e.has_raw_after : e.has_raw_before;
            imported_raw_step_ = forward ? e.raw_step_after : e.raw_step_before;
            imported_raw_event_mode_ = forward ? e.raw_event_after : e.raw_event_before;
        } else {
            editor_chart_.bpm = forward ? e.bpm_after : e.bpm_before;
            editor_chart_.step = forward ? e.step_after : e.step_before;
        }
        break;
    case EditorEdit::SetTitle:
        editor_chart_.title = xg::to_u8(forward ? e.title_after : e.title_before);
        break;
    case EditorEdit::SetInstrument:
        editor_chart_.instrument = forward ? e.instrument_after : e.instrument_before;
        break;
    case EditorEdit::SetDifficulty:
        editor_chart_.difficulty = forward ? e.difficulty_after : e.difficulty_before;
        break;
    case EditorEdit::SetX:
        if (e.idx < notes.size()) {
            notes[e.idx].x_head = forward ? e.x_head_after : e.x_head_before;
            notes[e.idx].x_tail = forward ? e.x_tail_after : e.x_tail_before;
        }
        break;
    case EditorEdit::Load: {
        const bool was_in_fold = editor_is_folded() || editor_is_brick();
        editor_chart_ = forward ? e.after : e.before;
        const bool now_in_fold = editor_is_folded() || editor_is_brick();
        if (now_in_fold != was_in_fold) {
            // 折叠谱 / 无轨接取 ↔ 普通谱：曲库筛选与折叠状态同步归位，
            // 避免还原后仍停在折叠库，或撤销回折叠态却留在「全部」。
            if (now_in_fold) {
                filter_ = Filter::Folded;
                if (fold_type_ != 0 && !fold_type_matches_chart(fold_type_, editor_chart_))
                    fold_type_ = 0;
            } else {
                filter_ = Filter::All;
                fold_type_ = 0;
            }
            rebuild_visible();
        }
        break;
    }
    }
}

void StudioModel::commit_edit(const EditorEdit& e) {
    apply_edit(e, true);
    undo_.push_back(e);
    if ((int)undo_.size() > kEditorUndoMax) undo_.erase(undo_.begin());
    redo_.clear();
    editor_dirty_ = true;
}

const std::vector<StudioModel::EditorViewRow>& StudioModel::editor_view_rows() const {
    if (!editor_rows_valid_) {
        editor_rows_cache_ = build_editor_rows(editor_chart_);
        editor_rows_valid_ = true;
    }
    return editor_rows_cache_;
}

int StudioModel::editor_view_row_of_note(int note_idx) const {
    const int n = (int)editor_chart_.notes.size();
    if (note_idx < 0 || note_idx >= n) return -1;
    const auto rows = editor_view_rows();
    const int g = editor_chart_.notes[(size_t)note_idx].merge_group;
    for (int r = 0; r < (int)rows.size(); ++r) {
        if (rows[(size_t)r].note == note_idx) return r;
        if (g >= 0 && rows[(size_t)r].group == g) return r;
    }
    return -1;
}

void StudioModel::editor_normalize_selection() {
    const int nr = (int)editor_view_rows().size();
    if (nr <= 0) {
        editor_row = 0;
        editor_selected.clear();
        return;
    }
    editor_row = std::max(0, std::min(nr - 1, editor_row));
    std::vector<int> sel;
    sel.reserve(editor_selected.size() + 1);
    for (int r : editor_selected)
        if (r >= 0 && r < nr) sel.push_back(r);
    // 折叠谱的多选集合只由右侧多选区维护，不把选择框所在行自动加入；普通谱保持当前行必选中。
    if (!editor_is_folded()) sel.push_back(editor_row);
    std::sort(sel.begin(), sel.end());
    sel.erase(std::unique(sel.begin(), sel.end()), sel.end());
    editor_selected.swap(sel);
}

void StudioModel::editor_reset_selection_to_active() {
    const int nr = (int)editor_view_rows().size();
    if (nr <= 0) {
        editor_row = 0;
        editor_selected.clear();
        return;
    }
    editor_row = std::max(0, std::min(nr - 1, editor_row));
    if (editor_is_folded()) editor_selected.clear();
    else editor_selected.assign(1, editor_row);
}

bool StudioModel::editor_is_selected(int row) const {
    if (row < 0) return false;
    for (int r : editor_selected)
        if (r == row) return true;
    return false;
}

void StudioModel::editor_ensure_visible(int rows_visible) {
    const int n = (int)editor_view_rows().size();
    if (n <= 0) {
        editor_row = 0;
        editor_selected.clear();
        editor_scroll = 0;
        return;
    }
    if (rows_visible < 1) rows_visible = 1;
    editor_normalize_selection();
    if (editor_scroll > editor_row) editor_scroll = editor_row;
    if (editor_row >= editor_scroll + rows_visible) editor_scroll = editor_row - rows_visible + 1;
    const int max_scroll = n > rows_visible ? n - rows_visible : 0;
    if (editor_scroll > max_scroll) editor_scroll = max_scroll;
    if (editor_scroll < 0) editor_scroll = 0;
}

void StudioModel::editor_select_row(int idx) {
    const int nr = (int)editor_view_rows().size();
    if (nr <= 0) {
        editor_row = 0;
        editor_selected.clear();
        return;
    }
    editor_row = std::max(0, std::min(nr - 1, idx));
    editor_selected.assign(1, editor_row);
    preview_seek_to_row(editor_row);
}

void StudioModel::editor_focus_row(int idx) {
    const int nr = (int)editor_view_rows().size();
    if (nr <= 0) {
        editor_row = 0;
        editor_selected.clear();
        return;
    }
    editor_row = std::max(0, std::min(nr - 1, idx));
    editor_selected.clear();             // 点中区：移动选择框并清空多选集合（该行不自动加入）
    preview_seek_to_row(editor_row);
}

// 由轨道预览音符反查事件表：行为与点击事件表整行一致（普通谱单选该行、
// 折叠谱移动选择框并清空多选），但不调用 preview_seek_to_row，避免画面跳动。
void StudioModel::editor_reveal_row(int row, int rows_visible) {
    const int nr = (int)editor_view_rows().size();
    if (nr <= 0) {
        editor_row = 0;
        editor_selected.clear();
        editor_scroll = 0;
        return;
    }
    editor_row = std::max(0, std::min(nr - 1, row));
    if (editor_is_folded()) editor_selected.clear();
    else editor_selected.assign(1, editor_row);
    if (rows_visible < 1) rows_visible = 1;
    // 选中行尽量贴到可视区顶部；靠近末尾时夹到最后一页，避免下方出现空白
    const int max_scroll = std::max(0, nr - rows_visible);
    editor_scroll = std::min(editor_row, max_scroll);
    if (editor_scroll < 0) editor_scroll = 0;
}

std::wstring StudioModel::editor_toggle_select(int row) {
    if (!editor_loaded_) return L"请先打开谱面";
    if (!editor_is_folded()) return L"普通 7 键谱为单选，仅折叠谱支持多选合并";
    const int nr = (int)editor_view_rows().size();
    if (nr <= 0) return L"谱面还没有音符";
    if (row < 0 || row >= nr) return L"没有选中的音符";
    std::vector<int> sel;
    for (int r : editor_selected)
        if (r >= 0 && r < nr) sel.push_back(r);
    std::sort(sel.begin(), sel.end());
    sel.erase(std::unique(sel.begin(), sel.end()), sel.end());
    const auto it = std::find(sel.begin(), sel.end(), row);
    if (it != sel.end()) sel.erase(it);   // 再点一次取消选中（允许清空多选集合）
    else {
        sel.push_back(row);
        std::sort(sel.begin(), sel.end());
    }
    editor_selected.swap(sel);
    editor_row = row;                     // 选择框跟随点击行；选中集合与选择框互不绑定
    preview_seek_to_row(editor_row);
    return std::wstring();
}

void StudioModel::editor_step_row(int delta, int rows_visible) {
    const int nr = (int)editor_view_rows().size();
    if (nr <= 0) return;
    editor_row = std::max(0, std::min(nr - 1, editor_row + delta));
    // 折叠谱 ↑↓ 只移动选择框，不改右侧多选集合；普通谱保持单选该行。
    if (!editor_is_folded()) editor_selected.assign(1, editor_row);
    editor_ensure_visible(rows_visible);
    preview_seek_to_row(editor_row);
}

void StudioModel::editor_set_field(int field) {
    editor_field = std::max(0, std::min(2, field));
}

void StudioModel::editor_choose_column(int col) {
    if (col >= 2 && col <= 4) editor_field = col - 2;
}

void StudioModel::editor_scroll_by(int delta_rows, int rows_visible) {
    const int n = (int)editor_view_rows().size();
    if (rows_visible < 1) rows_visible = 1;
    const int max_scroll = n > rows_visible ? n - rows_visible : 0;
    editor_scroll = std::max(0, std::min(max_scroll, editor_scroll + delta_rows));
}

std::wstring StudioModel::editor_insert_lane(int lane, int rows_visible) {
    if (!editor_loaded_) return std::wstring();
    if (editor_is_folded()) return kFoldedEditDenied;
    if (editor_is_brick()) return kBrickEditDenied;
    if (lane < 0 || lane >= xg::kLaneCount) return std::wstring();
    xg::Note n;
    n.lane = lane;
    n.hold = xg::kTapHoldUs;

    EditorEdit e;
    const auto rows = editor_view_rows();
    if (rows.empty()) {
        n.at = 0;
        e.kind = EditorEdit::Insert;
        e.idx = 0;
        e.note = n;
        commit_edit(e);
        editor_row = 0;
        editor_selected.assign(1, 0);
        editor_ensure_visible(rows_visible);
        return L"插入音符 1（" + lane_label(lane) + L"）";
    }
    const int cur = std::max(0, std::min((int)rows.size() - 1, editor_row));
    const EditorViewRow& cr = rows[(size_t)cur];
    n.at = cr.end + kInsertGapUs;
    const size_t pos = (size_t)cr.last_note + 1;
    int64_t tail_shift = 0;
    if (pos < editor_chart_.notes.size()) {
        const int64_t need = n.at + n.hold + kInsertGapUs;
        if (need > editor_chart_.notes[pos].at) tail_shift = need - editor_chart_.notes[pos].at;
    }
    e.kind = EditorEdit::Insert;
    e.idx = pos;
    e.note = n;
    e.delta = tail_shift;
    commit_edit(e);
    editor_row = cur + 1;   // 新音显示在所选行之后
    editor_selected.assign(1, editor_row);
    editor_ensure_visible(rows_visible);
    return L"插入音符 " + std::to_wstring(editor_row + 1) + L"（" + lane_label(lane) + L"）";
}

std::wstring StudioModel::editor_delete(int rows_visible) {
    if (!editor_loaded_) return std::wstring();
    if (editor_is_folded()) return kFoldedEditDenied;
    if (editor_is_brick()) return kBrickEditDenied;
    const auto rows = editor_view_rows();
    if (rows.empty()) return L"没有可删除的音符";
    const int cur = std::max(0, std::min((int)rows.size() - 1, editor_row));
    if (rows[(size_t)cur].group >= 0) return L"合并单元请先「拆分单元」再删除";
    const size_t i = (size_t)rows[(size_t)cur].note;
    EditorEdit e;
    e.kind = EditorEdit::Remove;
    e.idx = i;
    e.note = editor_chart_.notes[i];
    commit_edit(e);
    const int nr = (int)editor_view_rows().size();
    editor_row = nr > 0 ? std::min(cur, nr - 1) : 0;
    if (nr > 0) editor_selected.assign(1, editor_row);
    else editor_selected.clear();
    editor_ensure_visible(rows_visible);
    return L"已删除第 " + std::to_wstring(cur + 1) + L" 个音符";
}

std::wstring StudioModel::editor_set_value_us(int row, int field, int64_t us, int rows_visible) {
    if (!editor_loaded_) return std::wstring();
    if (editor_is_folded()) return kFoldedEditDenied;
    if (editor_is_brick()) return kBrickEditDenied;
    const auto rows = editor_view_rows();
    if (rows.empty()) return L"没有可调整的音符";
    const int ridx = std::max(0, std::min((int)rows.size() - 1, row));
    if (rows[(size_t)ridx].group >= 0) return L"合并单元请先「拆分单元」再改时值";
    const size_t i = (size_t)rows[(size_t)ridx].note;
    const int n = (int)editor_chart_.notes.size();
    const xg::Note& note = editor_chart_.notes[i];
    const wchar_t* names[3] = {L"起始", L"按下", L"间隔"};

    constexpr int64_t kMinHoldUs = 20000;
    constexpr int64_t kMaxValueUs = 3600000000LL;   // 单值上限 1 小时，防止误输入爆表
    if (field == 2) {
        const int64_t gap = (ridx + 1 < (int)rows.size())
                                ? rows[(size_t)ridx + 1].at - rows[(size_t)ridx].end
                                : -1;
        if (gap == -1) return L"最后一个音没有「间隔」";
        const int64_t target = std::max<int64_t>(0, std::min(kMaxValueUs, us));
        const int64_t d = target - gap;
        if (d == 0) return L"间隔已到边界";
        EditorEdit e;
        e.kind = EditorEdit::ShiftTail;
        e.idx = i + 1;
        e.delta = d;
        commit_edit(e);
        editor_ensure_visible(rows_visible);
        return L"间隔 " + std::to_wstring(ridx + 1) + L" → " +
               ms_text(target) + L" ms（后面的音整体平移）";
    }

    int64_t lo = 0, hi = kMaxValueUs;
    if (field == 0) {
        // 起始只能落在上一音结束与下一音开始之间，保证事件序列仍可保存
        if (i > 0) {
            const xg::Note& prev = editor_chart_.notes[i - 1];
            lo = prev.at + prev.hold;
        }
        if (i + 1 < (size_t)n) hi = editor_chart_.notes[i + 1].at - note.hold;
        if (hi < lo) return L"起始无法调整：前后音符已经重叠，先调「间隔」或「按下」";
    } else {
        lo = kMinHoldUs;
        if (i + 1 < (size_t)n) hi = editor_chart_.notes[i + 1].at - note.at;
        if (hi < lo) return L"按下无法调整：与下一个音符重叠，先调「间隔」";
        // 按下继续增大超过与下一音的间隔（间隔已为 0）时：
        // 保持间隔为 0，把后方所有音符的起始整体后移同样距离
        if (i + 1 < (size_t)n && us > hi) {
            const int64_t target2 = std::min(kMaxValueUs, us);
            const int64_t push = target2 - hi;
            if (push > 0) {
                xg::Chart after = editor_chart_;
                after.notes[i].hold = target2;
                for (size_t j = i + 1; j < after.notes.size(); ++j) after.notes[j].at += push;
                EditorEdit e;
                e.kind = EditorEdit::Load;
                e.before = editor_chart_;
                e.after = after;
                commit_edit(e);
                editor_ensure_visible(rows_visible);
                return L"按下 " + std::to_wstring(ridx + 1) + L" → " + ms_text(target2) +
                       L" ms（间隔保持 0，后方音符起始整体后移 " + ms_text(push) + L" ms）";
            }
        }
    }
    const int64_t target = std::max(lo, std::min(hi, us));
    const int64_t old = (field == 0) ? note.at : note.hold;
    if (target == old) return std::wstring(names[field]) + L"已到边界";
    EditorEdit e;
    e.kind = (field == 0) ? EditorEdit::SetAt : EditorEdit::SetHold;
    e.idx = i;
    e.note = note;
    if (field == 0) e.at_after = target;
    else e.hold_after = target;
    commit_edit(e);
    editor_ensure_visible(rows_visible);
    std::wstring msg = std::wstring(names[field]) + L" " + std::to_wstring(ridx + 1) + L" → " +
                       ms_text((field == 0) ? editor_chart_.notes[i].at
                                            : editor_chart_.notes[i].hold) + L" ms";
    if (target != us) {
        msg += L"（限制在 " + ms_text(lo) + L"–" + ms_text(hi) + L" ms）";
    }
    return msg;
}

std::wstring StudioModel::editor_set_value_ms(int row, int field, int64_t ms, int rows_visible) {
    if (field < 0 || field > 2) return std::wstring();
    ms = std::max<int64_t>(0, std::min<int64_t>(3600000, ms));
    return editor_set_value_us(row, field, ms * 1000, rows_visible);
}

std::wstring StudioModel::editor_set_x_value(int row, int which, int x, int rows_visible) {
    if (!editor_loaded_) return std::wstring();
    if (!editor_is_brick()) return L"当前不是无轨接取谱";
    const auto rows = editor_view_rows();
    if (rows.empty()) return L"谱面还没有音符";
    const int ridx = std::max(0, std::min((int)rows.size() - 1, row));
    const size_t i = (size_t)rows[(size_t)ridx].note;
    if (i >= editor_chart_.notes.size()) return L"没有选中的音符";
    const xg::Note& note = editor_chart_.notes[i];
    const bool longNote = note.hold > xg::kLongHoldUs;
    if (which != 0 && which != 1) return std::wstring();
    if (which == 1 && !longNote) return L"短音只有单点 x（x头即 x尾）";
    if (x < 0) x = 0;
    if (x > 1000) x = 1000;
    const int oldH = note.x_head, oldT = note.x_tail;
    int newH = oldH, newT = oldT;
    if (which == 0) {
        newH = x;
        if (!longNote) newT = x;
    } else {
        newT = x;
    }
    if (newH == oldH && newT == oldT) return L"x 已到边界";
    EditorEdit e;
    e.kind = EditorEdit::SetX;
    e.idx = i;
    e.x_head_before = oldH;
    e.x_tail_before = oldT;
    e.x_head_after = newH;
    e.x_tail_after = newT;
    commit_edit(e);
    editor_ensure_visible(rows_visible);
    std::wstring msg = std::wstring(which == 0 ? L"x头 " : L"x尾 ") + std::to_wstring(ridx + 1) +
                       L" → " + std::to_wstring(which == 0 ? newH : newT);
    if (which == 1 && newT == 0) msg += L"（已到边界）";
    return msg;
}

std::wstring StudioModel::editor_set_x(int row, int which, int x, int rows_visible) {
    return editor_set_x_value(row, which, x, rows_visible);
}

// ---- 无轨接取轨道预览：选中音符横向拖动 ----
// 拖动中只更新 preview_x_drag_head/tail（预览绘制覆盖用），不改 editor_chart_，
// 所以左侧事件表数值保持原值；松手 commit 才写回（整条音符同步平移，长音头尾相对形状不变）。
bool StudioModel::preview_x_drag_begin(int note_idx) {
    if (!editor_loaded_ || !editor_is_brick()) return false;
    if (note_idx < 0 || note_idx >= (int)editor_chart_.notes.size()) return false;
    const int row = editor_view_row_of_note(note_idx);
    if (row < 0 || !editor_is_selected(row)) return false;
    const xg::Note& n = editor_chart_.notes[(size_t)note_idx];
    int h = n.x_head < 0 ? (n.x_tail < 0 ? 500 : (int)n.x_tail) : (int)n.x_head;
    const bool longNote = n.hold > xg::kLongHoldUs;
    int t = longNote ? (n.x_tail < 0 ? h : (int)n.x_tail) : h;
    h = std::max(0, std::min(1000, h));
    t = std::max(0, std::min(1000, t));
    preview_x_drag = true;
    preview_x_drag_note = note_idx;
    preview_x_drag_head = preview_x_drag_head0 = h;
    preview_x_drag_tail = preview_x_drag_tail0 = t;
    return true;
}

void StudioModel::preview_x_drag_set(double delta) {
    if (!preview_x_drag) return;
    // 头尾整体平移，夹到 0..1000（长条不压缩、不出界）
    const double lo = -(double)std::min(preview_x_drag_head0, preview_x_drag_tail0);
    const double hi = 1000.0 - (double)std::max(preview_x_drag_head0, preview_x_drag_tail0);
    delta = std::max(lo, std::min(hi, delta));
    preview_x_drag_head = (double)preview_x_drag_head0 + delta;
    preview_x_drag_tail = (double)preview_x_drag_tail0 + delta;
}

void StudioModel::preview_x_drag_cancel() {
    preview_x_drag = false;
    preview_x_drag_note = -1;
    preview_x_drag_head = preview_x_drag_tail = 0.0;
    preview_x_drag_head0 = preview_x_drag_tail0 = 0;
}

std::wstring StudioModel::preview_x_drag_commit(int rows_visible) {
    if (!preview_x_drag) return std::wstring();
    const int ni = preview_x_drag_note;
    const int oh = preview_x_drag_head0, ot = preview_x_drag_tail0;
    const int nh = std::max(0, std::min(1000, (int)std::llround(preview_x_drag_head)));
    const int nt = std::max(0, std::min(1000, (int)std::llround(preview_x_drag_tail)));
    preview_x_drag_cancel();
    if (ni < 0 || ni >= (int)editor_chart_.notes.size()) return std::wstring();
    if (nh == oh && nt == ot) return std::wstring();   // 未移动（纯点击）：不产生编辑记录
    const xg::Note& note = editor_chart_.notes[(size_t)ni];
    const bool longNote = note.hold > xg::kLongHoldUs;
    EditorEdit e;
    e.kind = EditorEdit::SetX;
    e.idx = ni;
    e.x_head_before = note.x_head;
    e.x_tail_before = note.x_tail;
    e.x_head_after = nh;
    e.x_tail_after = longNote ? nt : nh;
    commit_edit(e);
    editor_ensure_visible(rows_visible);
    if (!longNote) return L"x " + std::to_wstring(oh) + L" → " + std::to_wstring(nh);
    return L"x头 " + std::to_wstring(oh) + L" → " + std::to_wstring(nh) +
           L" / x尾 " + std::to_wstring(ot) + L" → " + std::to_wstring(longNote ? nt : nh);
}

// ---- 普通谱 / 折叠谱轨道预览：选中音符横向拖动改轨道 ----
// 拖动中只更新 preview_track_drag_col（预览绘制覆盖用），不改 editor_chart_，
// 所以左侧事件表保持原值；松手 commit 才写回（普通谱改 lane；折叠谱改 view，合并组整组）。
bool StudioModel::preview_track_drag_begin(int note_idx) {
    if (!editor_loaded_ || editor_is_brick()) return false;
    if (note_idx < 0 || note_idx >= (int)editor_chart_.notes.size()) return false;
    const int row = editor_view_row_of_note(note_idx);
    if (row < 0 || !editor_preview_selected(row)) return false;
    const bool folded = editor_is_folded();
    const int cols = folded ? std::max(1, std::min(6, editor_fold_keys())) : 7;
    const xg::Note& n = editor_chart_.notes[(size_t)note_idx];
    int cur = folded ? xg::note_view(n) : n.lane;
    cur = std::max(0, std::min(cols - 1, cur));
    preview_track_drag = true;
    preview_track_drag_note = note_idx;
    preview_track_drag_col = preview_track_drag_col0 = cur;
    preview_track_drag_cols = cols;
    preview_track_drag_view = folded;
    return true;
}

void StudioModel::preview_track_drag_set_col(int col) {
    if (!preview_track_drag) return;
    preview_track_drag_col = std::max(0, std::min(preview_track_drag_cols - 1, col));
}

void StudioModel::preview_track_drag_cancel() {
    preview_track_drag = false;
    preview_track_drag_note = -1;
    preview_track_drag_col = preview_track_drag_col0 = 0;
    preview_track_drag_cols = 7;
    preview_track_drag_view = false;
}

std::wstring StudioModel::preview_track_drag_commit(int rows_visible) {
    if (!preview_track_drag) return std::wstring();
    const int ni = preview_track_drag_note;
    const int oldc = preview_track_drag_col0;
    const int newc = preview_track_drag_col;
    const bool isView = preview_track_drag_view;
    preview_track_drag_cancel();
    if (ni < 0 || ni >= (int)editor_chart_.notes.size()) return std::wstring();
    if (newc == oldc) return std::wstring();   // 未换轨（纯点击）：不产生编辑记录
    if (isView != editor_is_folded()) return std::wstring();   // 途中谱面状态已变，放弃
    const xg::Chart before = editor_chart_;
    xg::Chart after = before;
    if (isView) {
        if (newc < 0 || newc >= editor_fold_keys()) return std::wstring();
        const int g = after.notes[(size_t)ni].merge_group;
        if (g >= 0) {
            for (xg::Note& n : after.notes)
                if (n.merge_group == g) n.view = newc;
        } else {
            after.notes[(size_t)ni].view = newc;
        }
    } else {
        const int lane = std::max(0, std::min(6, newc));
        after.notes[(size_t)ni].lane = lane;
        after.notes[(size_t)ni].view = -1;   // 普通谱没有独立显示轨，清掉可能残留的旧 view
    }
    EditorEdit e;
    e.kind = EditorEdit::Load;
    e.before = before;
    e.after = after;
    commit_edit(e);
    editor_ensure_visible(rows_visible);
    if (isView) return L"显示轨已改为 " + std::to_wstring(newc + 1) + L"（原始音级不变）";
    return L"键位已改为 " + std::to_wstring(newc + 1) + L"（" + lane_key_w(newc) + L"）";
}

// ---- 多键折叠（编辑期）：所有批量改动用整谱 Load edit 包装，可撤销 ----
std::wstring StudioModel::editor_convert_fold(int n, bool horizontal) {
    if (!editor_loaded_) return L"请先打开谱面";
    if (editor_is_brick()) return L"无轨接取谱不能再转换为折叠谱；请对原 7 键谱转换";
    if (!xg::valid_fold_keys(n) || n >= 7) return L"折叠键数需在 1..6 之间";
    if (horizontal && n != 2) return L"布谷快跑仅支持 2 键";
    if (editor_chart_.notes.empty()) return L"谱面还没有音符";

    // 复制一份再转换：原谱（内存谱面 + 磁盘文件 + 曲库条目）完全不动。
    xg::Chart fold = editor_chart_;
    fold.play_brick = false;
    // 折叠副本不是随包内置谱：去掉 builtin 标识，避免副本被当成内置曲目
    fold.meta_extra.erase(
        std::remove_if(fold.meta_extra.begin(), fold.meta_extra.end(),
                       [](const std::string& l) {
                           return xg::u8_lower(xg::u8_trim(l)).rfind("builtin:", 0) == 0;
                       }),
        fold.meta_extra.end());
    if (xg::fold_convert_chart(fold, n) < 0) return L"转换失败";
    fold.fold_horizontal = horizontal && n == 2;

    // 新谱命名「原谱面名-Nk」：标题与文件名都加后缀，避免重复转换叠加；
    // 布谷快跑用「-布谷快跑」与普通 2 键折叠谱区分。
    const std::wstring suffix = (horizontal && n == 2)
        ? std::wstring(L"-布谷快跑")
        : (L"-" + std::to_wstring(n) + L"k");
    const std::wstring oldTitle = xg::from_u8(fold.title);
    fold.title = xg::to_u8(strip_fold_suffix(oldTitle) + suffix);

    // 文件名以当前谱面文件的 stem 为准；草稿用标题。
    std::wstring stem = editor_path_.empty()
        ? sanitize_stem(strip_fold_suffix(oldTitle))
        : strip_fold_suffix(file_stem(editor_path_));
    if (stem.empty()) stem = L"未命名";
    const std::wstring base = stem + suffix;
    std::wstring rel = L"charts\\" + base + L".xbgd";
    int serial = 2;
    while (rel_exists(base_dir_, rel)) {
        rel = L"charts\\" + base + L"-" + std::to_wstring(serial) + L".xbgd";
        ++serial;
    }
    const std::wstring abs = base_dir_ + L"\\" + rel;

    // 折叠谱只能写事件格式；直接落盘为新文件，不碰原谱文件。
    ensure_charts_dir(base_dir_);
    const std::string text = xg::chart_serialize(fold);
    if (!xg::file_write_all(abs, text)) return L"写入折叠谱副本失败：" + rel;

    // 把副本加入曲库并切换到它，原谱条目保持原样。
    ChartSummary fold_summary = summary_from_chart(rel, fold);
    fold_summary.id = unique_chart_id(charts_, fold_summary.id);   // 与其它入库路径一致
    charts_.push_back(fold_summary);
    const int newIndex = (int)charts_.size() - 1;
    editing_ = newIndex;
    selected_ = newIndex;
    filter_ = Filter::Folded;   // 折叠谱归「多键折叠库」：转换后切到折叠库，返回时仍可见
    if (fold_type_ != 0 && !fold_type_matches_chart(fold_type_, fold)) fold_type_ = 0;
    editor_chart_ = fold;
    invalidate_editor_rows();
    editor_path_ = abs;
    editor_loaded_ = true;
    editor_dirty_ = false;
    clear_editor_session();   // 切到新谱面：撤销栈重置，和打开谱面一致
    rebuild_visible();
    page = Page::Editor;

    return L"已复制为「" + xg::from_u8(fold.title) + L"」并保存（" + rel +
           L"）；原谱未改动，正在编辑副本（收藏与评分不随副本继承）";
}

std::wstring StudioModel::editor_convert_brick() {
    if (!editor_loaded_) return L"请先打开谱面";
    if (editor_chart_.play_brick) return L"当前已是无轨接取谱";
    if (editor_chart_.notes.empty()) return L"谱面还没有音符";

    // 复制一份再转换：原谱（内存谱面 + 磁盘文件 + 曲库条目）完全不动。
    xg::Chart b = editor_chart_;
    // 副本不是随包内置谱
    b.meta_extra.erase(
        std::remove_if(b.meta_extra.begin(), b.meta_extra.end(),
                       [](const std::string& l) {
                           return xg::u8_lower(xg::u8_trim(l)).rfind("builtin:", 0) == 0;
                       }),
        b.meta_extra.end());
    // 独立玩法：去除折叠字段与显示轨 / 合并组，保留原始音级、节奏与时长
    b.fold_keys = 7;
    b.fold_horizontal = false;
    for (xg::Note& n : b.notes) {
        n.view = -1;
        n.merge_group = -1;
        n.x_head = -1;
        n.x_tail = -1;
    }
    b.play_brick = true;
    b.event_mode = true;
    xg::brick_auto_layout(b);

    // 新谱命名「原谱面名-无轨接取」：标题与文件名都加后缀，避免重复转换叠加。
    const std::wstring suffix = L"-无轨接取";
    const std::wstring oldTitle = xg::from_u8(b.title);
    const std::wstring stripped = strip_fold_suffix(oldTitle);
    b.title = xg::to_u8(stripped + suffix);

    std::wstring stem = editor_path_.empty()
        ? sanitize_stem(stripped)
        : strip_fold_suffix(file_stem(editor_path_));
    if (stem.empty()) stem = L"未命名";
    const std::wstring base = stem + suffix;
    std::wstring rel = L"charts\\" + base + L".xbgd";
    int serial = 2;
    while (rel_exists(base_dir_, rel)) {
        rel = L"charts\\" + base + L"-" + std::to_wstring(serial) + L".xbgd";
        ++serial;
    }
    const std::wstring abs = base_dir_ + L"\\" + rel;

    ensure_charts_dir(base_dir_);
    const std::string text = xg::chart_serialize(b);
    if (!xg::file_write_all(abs, text)) return L"写入无轨接取谱副本失败：" + rel;

    ChartSummary brick_summary = summary_from_chart(rel, b);
    brick_summary.id = unique_chart_id(charts_, brick_summary.id);
    charts_.push_back(brick_summary);
    const int newIndex = (int)charts_.size() - 1;
    editing_ = newIndex;
    selected_ = newIndex;
    filter_ = Filter::Folded;   // 归「多键折叠库」
    if (fold_type_ != 0 && !fold_type_matches_chart(fold_type_, b)) fold_type_ = 0;
    editor_chart_ = b;
    invalidate_editor_rows();
    editor_path_ = abs;
    editor_loaded_ = true;
    editor_dirty_ = false;
    clear_editor_session();
    rebuild_visible();
    page = Page::Editor;

    return L"已复制为「" + xg::from_u8(b.title) + L"」并保存（" + rel +
           L"）；原谱未改动，已自动生成横向坐标，正在编辑副本（收藏与评分不随副本继承）";
}

std::wstring StudioModel::editor_unfold() {
    if (!editor_loaded_ || !editor_is_folded()) return L"当前不是折叠谱";
    const xg::Chart before = editor_chart_;
    xg::Chart after = before;
    for (xg::Note& n : after.notes) { n.view = -1; n.merge_group = -1; }
    after.fold_keys = 7;
    after.fold_horizontal = false;
    after.event_mode = false;
    EditorEdit e;
    e.kind = EditorEdit::Load;
    e.before = before;
    e.after = after;
    commit_edit(e);
    editor_reset_selection_to_active();
    return L"已还原为普通 7 键谱（原始音级未改动）";
}

std::wstring StudioModel::editor_set_view(int row, int view) {
    if (!editor_loaded_ || !editor_is_folded()) return L"当前不是折叠谱";
    const auto rows = editor_view_rows();
    if (row < 0 || row >= (int)rows.size()) return L"没有选中的音符";
    if (view < 0 || view >= editor_fold_keys()) return L"显示轨超出范围";
    const EditorViewRow& vr = rows[(size_t)row];
    const xg::Chart before = editor_chart_;
    xg::Chart after = before;
    if (vr.group >= 0) {
        // 合并单元整组一起改显示轨，保持同一单元的成员轨一致
        for (xg::Note& n : after.notes)
            if (n.merge_group == vr.group) n.view = view;
    } else {
        after.notes[(size_t)vr.note].view = view;
    }
    EditorEdit e;
    e.kind = EditorEdit::Load;
    e.before = before;
    e.after = after;
    commit_edit(e);
    return L"显示轨已改为 " + std::to_wstring(view + 1) + L"（原始音级不变）";
}

std::wstring StudioModel::editor_cycle_view(int row) {
    if (!editor_loaded_ || !editor_is_folded()) return L"当前不是折叠谱";
    const auto rows = editor_view_rows();
    if (rows.empty()) return L"谱面还没有音符";
    if (row < 0 || row >= (int)rows.size()) return L"没有选中的音符";
    const int cur = rows[(size_t)row].view;
    const int next = (cur + 1) % editor_fold_keys();
    return editor_set_view(row, next);
}

StudioModel::FoldOpState StudioModel::editor_fold_op_state() const {
    FoldOpState st;
    if (!editor_loaded_ || editor_is_brick() || !editor_is_folded()) return st;
    const auto& rows = editor_view_rows();
    if (rows.empty()) return st;
    std::vector<int> sel;
    for (int r : editor_selected)
        if (r >= 0 && r < (int)rows.size()) sel.push_back(r);
    std::sort(sel.begin(), sel.end());
    sel.erase(std::unique(sel.begin(), sel.end()), sel.end());
    if (sel.empty()) return st;
    bool all_merged = true;
    for (int r : sel)
        if (rows[(size_t)r].group < 0) { all_merged = false; break; }
    if (all_merged) {
        st.split = true;
        st.usable = true;
        return st;
    }
    if (sel.size() < 2) return st;
    for (size_t k = 1; k < sel.size(); ++k) {
        if (sel[k] != sel[k - 1] + 1 ||
            rows[(size_t)sel[k]].view != rows[(size_t)sel[0]].view)
            return st;
    }
    st.usable = true;
    return st;
}

std::wstring StudioModel::editor_cycle_lane(int row) {
    if (!editor_loaded_) return L"请先打开谱面";
    if (editor_is_folded())
        return L"折叠谱原始键位固定，不能改键位；请用「改显示轨」或先「还原普通谱」";
    if (editor_is_brick()) return L"无轨接取谱的原始音级固定，不能改音级";
    const auto rows = editor_view_rows();
    if (row < 0 || row >= (int)rows.size()) return L"没有选中的音符";
    const size_t i = (size_t)rows[(size_t)row].note;
    const xg::Chart before = editor_chart_;
    xg::Chart after = before;
    const int lane = (before.notes[i].lane + 1) % 7;
    after.notes[i].lane = lane;
    after.notes[i].view = -1;   // 普通谱显示轨=音级，清掉可能残留的旧 view
    EditorEdit e;
    e.kind = EditorEdit::Load;
    e.before = before;
    e.after = after;
    commit_edit(e);
    return L"键位已改为 " + std::to_wstring(lane + 1) + L"（" + lane_key_w(lane) + L"）";
}

// 合并选中行（仅折叠谱；普通 7 键谱不允许合并长按）：严格要求同一显示轨且行号连续；
// 合并后压缩成一行「合N」。
// 选中里已有合并单元时连同其整组音符一起并入新组（合N + 单音 → 更大的合N）。
std::wstring StudioModel::editor_merge_selected(int rows_visible) {
    if (!editor_loaded_) return L"请先打开谱面";
    if (editor_is_brick()) return L"无轨接取谱不支持合并长按";
    if (!editor_is_folded()) return L"普通 7 键谱不支持合并长按；请先转换为折叠谱";
    const auto rows = editor_view_rows();
    if (rows.empty()) return L"谱面还没有音符";
    std::vector<int> sel;
    for (int r : editor_selected)
        if (r >= 0 && r < (int)rows.size()) sel.push_back(r);
    std::sort(sel.begin(), sel.end());
    sel.erase(std::unique(sel.begin(), sel.end()), sel.end());
    if (sel.size() < 2)
        return L"请先在「间隔 ms」列及其右侧区域点选至少两个连续且同一显示轨的胶囊";
    for (size_t k = 1; k < sel.size(); ++k) {
        if (sel[k] != sel[k - 1] + 1 ||
            rows[(size_t)sel[k]].view != rows[(size_t)sel[0]].view)
            return L"所选胶囊不一致：只能合并同一显示轨上的连续行";
    }

    const xg::Chart before = editor_chart_;
    xg::Chart after = before;
    const int g = xg::fold_next_group(after.notes.data(), after.notes.size());
    if (g < 0) return L"合并组编号已达上限，无法继续合并";
    std::vector<char> mark(after.notes.size(), 0);
    for (int r : sel) {
        const EditorViewRow& vr = rows[(size_t)r];
        if (vr.group >= 0) {
            for (size_t j = 0; j < after.notes.size(); ++j)
                if (after.notes[j].merge_group == vr.group) mark[j] = 1;
        } else {
            mark[(size_t)vr.note] = 1;
        }
    }
    int merged_notes = 0;
    for (size_t i = 0; i < after.notes.size(); ++i) {
        if (!mark[i]) continue;
        after.notes[i].merge_group = g;
        ++merged_notes;
    }
    EditorEdit e;
    e.kind = EditorEdit::Load;
    e.before = before;
    e.after = after;
    commit_edit(e);

    editor_row = sel.front();   // 合并后整组压在这一行
    editor_selected.assign(1, editor_row);
    editor_ensure_visible(rows_visible);
    return L"已把 " + std::to_wstring(merged_notes) + L" 个连续音符合并为一个长按单元（合" +
           std::to_wstring(rows[(size_t)sel.front()].view + 1) +
           L"，按住期间按原始音级逐键发）";
}

// 拆分选中的「合N」行：组内全部音符恢复独立行，选中集合回到拆分后的各行。
std::wstring StudioModel::editor_unmerge_selected(int rows_visible) {
    if (!editor_loaded_) return L"请先打开谱面";
    if (!editor_is_folded()) return L"普通 7 键谱不支持合并长按";
    const auto rows = editor_view_rows();
    if (rows.empty()) return L"谱面还没有音符";
    std::vector<int> groups;
    for (int r : editor_selected)
        if (r >= 0 && r < (int)rows.size() && rows[(size_t)r].group >= 0)
            groups.push_back(rows[(size_t)r].group);
    std::sort(groups.begin(), groups.end());
    groups.erase(std::unique(groups.begin(), groups.end()), groups.end());
    if (groups.empty()) return L"选中的音符不在合并单元里";

    const xg::Chart before = editor_chart_;
    xg::Chart after = before;
    std::vector<char> was(after.notes.size(), 0);
    int split_notes = 0;
    for (size_t i = 0; i < after.notes.size(); ++i) {
        if (std::find(groups.begin(), groups.end(), after.notes[i].merge_group) == groups.end())
            continue;
        after.notes[i].merge_group = -1;
        was[i] = 1;
        ++split_notes;
    }
    EditorEdit e;
    e.kind = EditorEdit::Load;
    e.before = before;
    e.after = after;
    commit_edit(e);

    const auto new_rows = editor_view_rows();
    editor_selected.clear();
    for (int r = 0; r < (int)new_rows.size(); ++r) {
        const EditorViewRow& vr = new_rows[(size_t)r];
        if (vr.group < 0 && was[(size_t)vr.note]) editor_selected.push_back(r);
    }
    if (editor_selected.empty()) editor_reset_selection_to_active();
    else editor_row = editor_selected.front();
    editor_ensure_visible(rows_visible);
    return L"已拆分长按单元（恢复 " + std::to_wstring(split_notes) + L" 行独立音符）";
}

std::wstring StudioModel::editor_adjust(int delta_ms, int rows_visible) {
    if (!editor_loaded_) return std::wstring();
    if (editor_is_folded()) return kFoldedEditDenied;
    const auto rows = editor_view_rows();
    if (rows.empty()) return L"没有可调整的音符";
    // 无轨接取：+/− 同样调整打开中的 x 输入框（x头 / x尾），步进 10 / 次；节奏列仍拒绝
    if (editor_is_brick()) {
        if (editor_field < 3) return kBrickEditDenied;
        const int ridx = std::max(0, std::min((int)rows.size() - 1, editor_row));
        const size_t ni = (size_t)rows[(size_t)ridx].note;
        if (ni >= editor_chart_.notes.size()) return std::wstring();
        const xg::Note& nt = editor_chart_.notes[ni];
        int cur = (editor_field == 4) ? nt.x_tail : nt.x_head;
        // 输入框打开且用户已改写数字时，以框内数值为基准调整（与普通谱一致）
        if (editor_edit_active && !editor_edit_fresh && !editor_edit_buf.empty())
            cur = (int)_wtoi64(editor_edit_buf.c_str());
        const int step = delta_ms * 10;   // x 归一化步进 10 / 次（± 键）
        const std::wstring msg =
            editor_set_x_value(ridx, editor_field == 4 ? 1 : 0, cur + step, rows_visible);
        if (editor_edit_active) {
            const auto nr = editor_view_rows();
            if (ridx >= 0 && ridx < (int)nr.size() &&
                nr[(size_t)ridx].note < (int)editor_chart_.notes.size()) {
                const xg::Note& nt2 = editor_chart_.notes[(size_t)nr[(size_t)ridx].note];
                editor_edit_buf = std::to_wstring(editor_field == 4 ? nt2.x_tail : nt2.x_head);
                editor_edit_fresh = true;
            }
        }
        return msg;
    }
    const int ridx = std::max(0, std::min((int)rows.size() - 1, editor_row));
    if (rows[(size_t)ridx].group >= 0) return L"合并单元请先「拆分单元」再调整时值";
    const EditorViewRow& vr = rows[(size_t)ridx];
    int64_t cur = 0;
    if (editor_field == 0) cur = vr.at;
    else if (editor_field == 1) cur = vr.hold;
    else {
        if (ridx + 1 >= (int)rows.size()) return L"最后一个音没有「间隔」";
        cur = rows[(size_t)ridx + 1].at - vr.end;
    }
    // 输入框打开且用户已改写数字时，以框内数值为基准调整（未改写则沿用谱面原值以保留亚毫秒）
    if (editor_edit_active && !editor_edit_fresh && !editor_edit_buf.empty())
        cur = (int64_t)_wtoi64(editor_edit_buf.c_str()) * 1000;
    // 保留谱面里的亚毫秒时值：在原微秒值上直接增减，不先取整到 ms
    const int64_t target = cur + (int64_t)delta_ms * 1000;
    const std::wstring msg = editor_set_value_us(ridx, editor_field, target, rows_visible);
    // 行内输入框仍打开时，把预填值同步为调整后的结果，避免框内显示旧值
    if (editor_edit_active) {
        const auto nr = editor_view_rows();
        if (ridx >= 0 && ridx < (int)nr.size()) {
            const EditorViewRow& vr2 = nr[(size_t)ridx];
            int64_t us = 0;
            if (editor_field == 0) us = vr2.at;
            else if (editor_field == 1) us = vr2.hold;
            else if (ridx + 1 < (int)nr.size()) us = nr[(size_t)ridx + 1].at - vr2.end;
            wchar_t buf[32] = {};
            swprintf(buf, 32, L"%lld", (long long)std::llround(static_cast<double>(us) / 1000.0));
            editor_edit_buf = buf;
            editor_edit_fresh = true;
        }
    }
    return msg;
}

std::wstring StudioModel::editor_input_begin(int row, int field, int rows_visible) {
    if (!editor_loaded_) return std::wstring();
    if (editor_is_folded()) {
        editor_edit_active = false;
        return kFoldedEditDenied;
    }
    const bool brick = editor_is_brick();
    // 无轨接取：起始 / 按下 / 间隔锁定只读，只允许行内输入 x头(3) / x尾(4)
    if (brick && field < 3) {
        editor_edit_active = false;
        return kBrickEditDenied;
    }
    if (!brick && field >= 3) {
        editor_edit_active = false;
        return std::wstring();
    }
    const auto rows = editor_view_rows();
    if (rows.empty()) return L"没有可编辑的音符";
    const int ridx = std::max(0, std::min((int)rows.size() - 1, row));
    if (rows[(size_t)ridx].group >= 0) {
        editor_edit_active = false;
        return L"合并单元请先「拆分单元」再改时值";
    }
    editor_row = ridx;
    editor_selected.assign(1, ridx);
    editor_field = brick ? field : std::max(0, std::min(2, field));
    editor_ensure_visible(rows_visible);
    preview_seek_to_row(ridx);
    const EditorViewRow& vr = rows[(size_t)ridx];
    if (brick) {
        const size_t ni = (size_t)vr.note;
        if (ni >= editor_chart_.notes.size()) {
            editor_edit_active = false;
            return std::wstring();
        }
        const xg::Note& nt = editor_chart_.notes[ni];
        if (editor_field == 4 && !(nt.hold > xg::kLongHoldUs)) {
            editor_edit_active = false;
            return L"短音只有单点 x（x头即 x尾）";
        }
        const int cur = editor_field == 4 ? nt.x_tail : nt.x_head;
        wchar_t buf[32] = {};
        swprintf(buf, 32, L"%d", cur < 0 ? 0 : cur);
        editor_edit_buf = buf;
        editor_edit_active = true;
        editor_edit_fresh = true;
        return std::wstring();
    }
    int64_t us = 0;
    if (editor_field == 0) us = vr.at;
    else if (editor_field == 1) us = vr.hold;
    else {
        if (ridx + 1 >= (int)rows.size()) {
            editor_edit_active = false;
            return L"最后一个音没有「间隔」";
        }
        us = rows[(size_t)ridx + 1].at - vr.end;
    }
    wchar_t buf[32] = {};
    swprintf(buf, 32, L"%lld", (long long)std::llround(static_cast<double>(us) / 1000.0));
    editor_edit_buf = buf;   // 整毫秒预填，与表格显示一致
    editor_edit_active = true;
    editor_edit_fresh = true;
    return std::wstring();
}

void StudioModel::editor_input_digit(wchar_t ch) {
    if (!editor_edit_active || ch < L'0' || ch > L'9') return;
    if (editor_edit_fresh) {
        editor_edit_buf.clear();
        editor_edit_fresh = false;
    }
    const size_t maxLen = editor_field >= 3 ? 4u : 7u;   // x 为 0..1000 最多 4 位
    if (editor_edit_buf.size() < maxLen) editor_edit_buf.push_back(ch);
}

void StudioModel::editor_input_backspace() {
    if (!editor_edit_active) return;
    if (editor_edit_fresh) {
        editor_edit_buf.clear();
        editor_edit_fresh = false;
    } else if (!editor_edit_buf.empty()) {
        editor_edit_buf.pop_back();
    }
}

void StudioModel::editor_input_cancel() {
    editor_edit_active = false;
    editor_edit_fresh = false;
    editor_edit_buf.clear();
}

std::wstring StudioModel::editor_input_commit(int rows_visible) {
    if (!editor_edit_active) return std::wstring();
    const std::wstring buf = editor_edit_buf;
    const bool untouched = editor_edit_fresh;   // 只点开、没输入：不改动原值
    const int row = editor_row, field = editor_field;
    editor_input_cancel();
    if (untouched || buf.empty()) return std::wstring();     // 空输入 / 未改 = 放弃本次编辑
    if (field >= 3) return editor_set_x_value(row, field - 3, (int)_wtoi64(buf.c_str()), rows_visible);
    return editor_set_value_ms(row, field, _wtoi64(buf.c_str()), rows_visible);
}

// 无轨接取谱的行内 x 输入入口（外壳点击 x 格时调用：field 3 = x头，4 = x尾）
std::wstring StudioModel::editor_input_begin_x(int row, int which, int rows_visible) {
    return editor_input_begin(row, which == 1 ? 4 : 3, rows_visible);
}

// ---------------------------------------------------------------- 谱面信息卡：BPM / 步进
namespace {
std::wstring meta_number_text(double v) {
    wchar_t buf[32] = {};
    if (std::fabs(v - std::floor(v + 0.5)) < 0.0005) swprintf(buf, 32, L"%.0f", v);
    else swprintf(buf, 32, L"%.3f", v);
    std::wstring s = buf;
    while (s.size() > 1 && s.back() == L'0' && s.find(L'.') != std::wstring::npos)
        s.pop_back();
    if (!s.empty() && s.back() == L'.') s.pop_back();
    return s;
}
} // namespace

std::wstring StudioModel::meta_input_begin(int field) {
    if (!editor_loaded_) return std::wstring();
    if (editor_is_folded() && field == 1) return kFoldedStepReadonly;
    if (editor_is_brick() && (field == 0 || field == 1)) return kBrickStepReadonly;
    editor_edit_active = false;
    editor_edit_buf.clear();
    meta_edit_field = (field == 1) ? 1 : (field == 2 ? 2 : (field == 3 ? 3 : 0));
    if (meta_edit_field == 0) meta_edit_buf = meta_number_text(editor_chart_.bpm);
    else if (meta_edit_field == 1) meta_edit_buf = std::to_wstring(editor_chart_.step);
    else if (meta_edit_field == 3) {
        int d = editor_chart_.difficulty;
        if (d < 0 && editing_ >= 0 && editing_ < (int)charts_.size())
            d = charts_[(size_t)editing_].difficulty;   // 内置 / 未写 difficulty 头的谱面沿用摘要难度
        meta_edit_buf = std::to_wstring(std::max(0, std::min(5, d)));
    } else meta_edit_buf = xg::from_u8(editor_chart_.title);
    meta_edit_active = true;
    // 光标停在末尾；标题保留原文，可直接方向键移到要改的位置；
    // BPM / 步进保留「首个数字覆盖整格」的老习惯（移动光标后改为局部插入）。
    meta_edit_caret = (int)meta_edit_buf.size();
    meta_edit_sel_anchor = -1;
    meta_edit_fresh = (meta_edit_field != 2);
    return std::wstring();
}

bool StudioModel::meta_input_sel_range(int* lo, int* hi) const {
    if (!meta_edit_active || meta_edit_sel_anchor < 0 || meta_edit_sel_anchor == meta_edit_caret)
        return false;
    const int n = (int)meta_edit_buf.size();
    int a = std::max(0, std::min(n, meta_edit_sel_anchor));
    int c = std::max(0, std::min(n, meta_edit_caret));
    if (a == c) return false;
    if (lo) *lo = std::min(a, c);
    if (hi) *hi = std::max(a, c);
    return true;
}

std::wstring StudioModel::meta_input_selection() const {
    int lo = 0, hi = 0;
    if (!meta_input_sel_range(&lo, &hi)) return std::wstring();
    return meta_edit_buf.substr((size_t)lo, (size_t)(hi - lo));
}

void StudioModel::meta_input_select_all() {
    if (!meta_edit_active) return;
    meta_edit_fresh = false;
    meta_edit_sel_anchor = 0;
    meta_edit_caret = (int)meta_edit_buf.size();
}

bool StudioModel::meta_erase_selection() {
    int lo = 0, hi = 0;
    if (!meta_input_sel_range(&lo, &hi)) return false;
    meta_edit_buf.erase(meta_edit_buf.begin() + lo, meta_edit_buf.begin() + hi);
    meta_edit_caret = lo;
    meta_edit_sel_anchor = -1;
    meta_edit_fresh = false;
    return true;
}

void StudioModel::meta_input_char(wchar_t ch) {
    if (!meta_edit_active) return;
    if (meta_edit_caret < 0) meta_edit_caret = 0;
    if (meta_edit_caret > (int)meta_edit_buf.size())
        meta_edit_caret = (int)meta_edit_buf.size();
    if (meta_edit_field == 2) {
        // 标题：任意可打印字符，换行 / Tab 归一为空格；在光标处插入（有选区时先替换选区）
        if (ch == L'\r' || ch == L'\n' || ch == L'\t') ch = L' ';
        if (ch < 32 || ch == 127) return;
        meta_erase_selection();
        meta_edit_fresh = false;
        if (meta_edit_buf.size() >= (size_t)kMaxTitleChars) return;
        meta_edit_buf.insert(meta_edit_buf.begin() + meta_edit_caret, ch);
        ++meta_edit_caret;
        return;
    }
    if (ch != L'.' && (ch < L'0' || ch > L'9')) return;
    if ((meta_edit_field == 1 || meta_edit_field == 3) && ch == L'.') return;   // 步进 / 难度是整数
    const bool dot = ch == L'.';
    meta_erase_selection();                           // 数字格有选区时同样先替换选区
    if (dot && meta_edit_buf.find(L'.') != std::wstring::npos) return;
    if (meta_edit_fresh) {
        meta_edit_buf.clear();
        meta_edit_caret = 0;
        meta_edit_fresh = false;
    }
    if (meta_edit_buf.size() >= 8) return;
    meta_edit_buf.insert(meta_edit_buf.begin() + meta_edit_caret, ch);
    ++meta_edit_caret;
}

void StudioModel::meta_input_text(const std::wstring& s) {
    if (!meta_edit_active || meta_edit_field != 2) return;
    for (wchar_t ch : s) meta_input_char(ch);
}

void StudioModel::meta_input_backspace() {
    if (!meta_edit_active) return;
    if (meta_erase_selection()) return;
    if (meta_edit_fresh) {
        meta_edit_buf.clear();
        meta_edit_caret = 0;
        meta_edit_fresh = false;
        return;
    }
    if (meta_edit_caret > (int)meta_edit_buf.size())
        meta_edit_caret = (int)meta_edit_buf.size();
    if (meta_edit_caret > 0) {
        meta_edit_buf.erase(meta_edit_buf.begin() + (meta_edit_caret - 1));
        --meta_edit_caret;
    }
}

void StudioModel::meta_input_delete() {
    if (!meta_edit_active) return;
    if (meta_erase_selection()) return;
    if (meta_edit_fresh) {
        meta_edit_buf.clear();
        meta_edit_caret = 0;
        meta_edit_fresh = false;
        return;
    }
    if (meta_edit_caret < 0) meta_edit_caret = 0;
    if (meta_edit_caret < (int)meta_edit_buf.size())
        meta_edit_buf.erase(meta_edit_buf.begin() + meta_edit_caret);
}

void StudioModel::meta_input_caret_left() {
    if (!meta_edit_active) return;
    meta_edit_sel_anchor = -1;   // 移动光标即取消选区
    meta_edit_fresh = false;   // 移动光标意味着要原地修改，不再整格覆盖
    if (meta_edit_caret > 0) --meta_edit_caret;
    if (meta_edit_caret > (int)meta_edit_buf.size())
        meta_edit_caret = (int)meta_edit_buf.size();
}

void StudioModel::meta_input_caret_right() {
    if (!meta_edit_active) return;
    meta_edit_sel_anchor = -1;
    meta_edit_fresh = false;
    if (meta_edit_caret < (int)meta_edit_buf.size()) ++meta_edit_caret;
    if (meta_edit_caret < 0) meta_edit_caret = 0;
}

void StudioModel::meta_input_caret_home() {
    if (!meta_edit_active) return;
    meta_edit_sel_anchor = -1;
    meta_edit_fresh = false;
    meta_edit_caret = 0;
}

void StudioModel::meta_input_caret_end() {
    if (!meta_edit_active) return;
    meta_edit_sel_anchor = -1;
    meta_edit_fresh = false;
    meta_edit_caret = (int)meta_edit_buf.size();
}

void StudioModel::meta_input_cancel() {
    meta_edit_active = false;
    meta_edit_fresh = false;
    meta_edit_buf.clear();
    meta_edit_caret = 0;
    meta_edit_sel_anchor = -1;
}

std::wstring StudioModel::meta_input_commit(int rows_visible) {
    if (!meta_edit_active) return std::wstring();
    const std::wstring buf = meta_edit_buf;
    const int field = meta_edit_field;
    meta_input_cancel();
    if (field == 2) return editor_set_title(buf);
    if (buf.empty()) return std::wstring();
    if (field == 3) return editor_set_difficulty(_wtoi(buf.c_str()));
    if (field == 0) {
        const double v = wcstod(buf.c_str(), nullptr);
        return editor_set_meta(v, editor_chart_.step, rows_visible);
    }
    return editor_set_meta(editor_chart_.bpm, _wtoi(buf.c_str()), rows_visible);
}

// ---------------------------------------------------------------- 设置页：音符流速输入
void StudioModel::speed_input_begin() {
    speed_edit_active = true;
    wchar_t buf[16] = {};
    swprintf(buf, 16, L"%.1f", note_speed_seconds(settings.note_speed));
    speed_edit_buf = buf;
    speed_edit_caret = (int)speed_edit_buf.size();
    speed_edit_sel_anchor = -1;
    speed_edit_fresh = true;   // 与 BPM / 步进一致：首个数字覆盖整格旧值
}

bool StudioModel::speed_input_sel_range(int* lo, int* hi) const {
    if (!speed_edit_active || speed_edit_sel_anchor < 0 ||
        speed_edit_sel_anchor == speed_edit_caret)
        return false;
    const int n = (int)speed_edit_buf.size();
    int a = std::max(0, std::min(n, speed_edit_sel_anchor));
    int c = std::max(0, std::min(n, speed_edit_caret));
    if (a == c) return false;
    if (lo) *lo = std::min(a, c);
    if (hi) *hi = std::max(a, c);
    return true;
}

std::wstring StudioModel::speed_input_selection() const {
    int lo = 0, hi = 0;
    if (!speed_input_sel_range(&lo, &hi)) return std::wstring();
    return speed_edit_buf.substr((size_t)lo, (size_t)(hi - lo));
}

void StudioModel::speed_input_select_all() {
    if (!speed_edit_active) return;
    speed_edit_fresh = false;
    speed_edit_sel_anchor = 0;
    speed_edit_caret = (int)speed_edit_buf.size();
}

bool StudioModel::speed_erase_selection() {
    int lo = 0, hi = 0;
    if (!speed_input_sel_range(&lo, &hi)) return false;
    speed_edit_buf.erase(speed_edit_buf.begin() + lo, speed_edit_buf.begin() + hi);
    speed_edit_caret = lo;
    speed_edit_sel_anchor = -1;
    speed_edit_fresh = false;
    return true;
}

void StudioModel::speed_input_char(wchar_t ch) {
    if (!speed_edit_active) return;
    if (ch != L'.' && (ch < L'0' || ch > L'9')) return;
    if (speed_edit_caret < 0) speed_edit_caret = 0;
    if (speed_edit_caret > (int)speed_edit_buf.size())
        speed_edit_caret = (int)speed_edit_buf.size();
    std::wstring cand = speed_edit_buf;
    int caret = speed_edit_caret;
    int lo = 0, hi = 0;
    if (speed_input_sel_range(&lo, &hi)) {
        cand.erase(cand.begin() + lo, cand.begin() + hi);
        caret = lo;
    }
    if (speed_edit_fresh) {
        cand.clear();
        caret = 0;
    }
    cand.insert(cand.begin() + caret, ch);
    if (!note_speed_input_shape_ok(cand)) return;   // 第二位小数等非法输入直接忽略
    speed_edit_buf = cand;
    speed_edit_caret = caret + 1;
    speed_edit_sel_anchor = -1;
    speed_edit_fresh = false;
}

void StudioModel::speed_input_backspace() {
    if (!speed_edit_active) return;
    if (speed_erase_selection()) return;
    if (speed_edit_fresh) {
        speed_edit_buf.clear();
        speed_edit_caret = 0;
        speed_edit_fresh = false;
        return;
    }
    if (speed_edit_caret > (int)speed_edit_buf.size())
        speed_edit_caret = (int)speed_edit_buf.size();
    if (speed_edit_caret > 0) {
        speed_edit_buf.erase(speed_edit_buf.begin() + (speed_edit_caret - 1));
        --speed_edit_caret;
    }
}

void StudioModel::speed_input_delete() {
    if (!speed_edit_active) return;
    if (speed_erase_selection()) return;
    if (speed_edit_fresh) {
        speed_edit_buf.clear();
        speed_edit_caret = 0;
        speed_edit_fresh = false;
        return;
    }
    if (speed_edit_caret < 0) speed_edit_caret = 0;
    if (speed_edit_caret < (int)speed_edit_buf.size())
        speed_edit_buf.erase(speed_edit_buf.begin() + speed_edit_caret);
}

void StudioModel::speed_input_caret_left() {
    if (!speed_edit_active) return;
    speed_edit_sel_anchor = -1;
    speed_edit_fresh = false;
    if (speed_edit_caret > 0) --speed_edit_caret;
    if (speed_edit_caret > (int)speed_edit_buf.size())
        speed_edit_caret = (int)speed_edit_buf.size();
}

void StudioModel::speed_input_caret_right() {
    if (!speed_edit_active) return;
    speed_edit_sel_anchor = -1;
    speed_edit_fresh = false;
    if (speed_edit_caret < (int)speed_edit_buf.size()) ++speed_edit_caret;
    if (speed_edit_caret < 0) speed_edit_caret = 0;
}

void StudioModel::speed_input_caret_home() {
    if (!speed_edit_active) return;
    speed_edit_sel_anchor = -1;
    speed_edit_fresh = false;
    speed_edit_caret = 0;
}

void StudioModel::speed_input_caret_end() {
    if (!speed_edit_active) return;
    speed_edit_sel_anchor = -1;
    speed_edit_fresh = false;
    speed_edit_caret = (int)speed_edit_buf.size();
}

void StudioModel::speed_input_cancel() {
    speed_edit_active = false;
    speed_edit_fresh = false;
    speed_edit_buf.clear();
    speed_edit_caret = 0;
    speed_edit_sel_anchor = -1;
}

std::wstring StudioModel::speed_input_commit(bool* applied) {
    if (applied) *applied = false;
    if (!speed_edit_active) return std::wstring();
    const std::wstring buf = speed_edit_buf;
    const bool untouched = speed_edit_fresh;   // 只点开、没输入：不改动原值
    speed_input_cancel();
    if (untouched || buf.empty()) return std::wstring();
    const int tenths = parse_note_speed_seconds(buf);
    if (tenths < 0)
        return L"音符流速需在 0.1–5.0 秒之间，且最多一位小数（未改动）";
    settings.note_speed = clamp_note_speed(tenths);
    if (applied) *applied = true;
    return std::wstring();
}

std::wstring StudioModel::editor_set_title(const std::wstring& title) {
    if (!editor_loaded_) return std::wstring();
    std::wstring clean;
    for (wchar_t ch : title) {
        const wchar_t c = (ch == L'\r' || ch == L'\n' || ch == L'\t') ? L' ' : ch;
        if (c < 32 || c == 127) continue;   // 控制字符不进入标题（避免破坏单行头部）
        clean.push_back(c);
    }
    auto is_ws = [](wchar_t c) {
        return c == L' ' || c == L'\t' || c == 0x3000;
    };
    while (!clean.empty() && is_ws(clean.front())) clean.erase(clean.begin());
    while (!clean.empty() && is_ws(clean.back())) clean.pop_back();
    if (clean.empty()) return L"标题不能为空（未改动）";
    if (clean.size() > kMaxTitleChars) clean.resize(kMaxTitleChars);
    const std::wstring before = xg::from_u8(editor_chart_.title);
    if (clean == before) return L"标题没有变化";
    EditorEdit e;
    e.kind = EditorEdit::SetTitle;
    e.title_before = before;
    e.title_after = clean;
    commit_edit(e);
    return L"标题已改为「" + clean + L"」（Ctrl+S 保存后生效，可撤销）";
}

std::wstring StudioModel::editor_set_instrument(xg::Instrument instrument) {
    if (!editor_loaded_) return std::wstring();
    const xg::Instrument before = editor_chart_.instrument;
    if (before == instrument) return L"音色没有变化";
    EditorEdit e;
    e.kind = EditorEdit::SetInstrument;
    e.instrument_before = before;
    e.instrument_after = instrument;
    commit_edit(e);
    return std::wstring(L"音色已改为") +
           (instrument == xg::Instrument::Guitar ? L"吉他" : L"竖笛") +
           L"（Ctrl+S 保存后生效，可撤销）";
}

std::wstring StudioModel::editor_set_difficulty(int difficulty) {
    if (!editor_loaded_) return std::wstring();
    if (difficulty < 0 || difficulty > 5) return L"难度需在 0..5 之间（未改动）";
    // 未写头部 difficulty: 的谱面（内置 / 旧本地谱）编辑前先同步摘要里的默认难度
    int before = editor_chart_.difficulty;
    if (before < 0 && editing_ >= 0 && editing_ < (int)charts_.size())
        before = charts_[(size_t)editing_].difficulty;
    if (before < 0) before = 0;
    if (before == difficulty) return L"难度没有变化";
    EditorEdit e;
    e.kind = EditorEdit::SetDifficulty;
    e.difficulty_before = before;
    e.difficulty_after = difficulty;
    commit_edit(e);
    return L"难度已设为 " + std::to_wstring(difficulty) + L"（Ctrl+S 保存后生效，可撤销）";
}

// 把谱面所有时值按 ratio 缩放：at / hold / lead_us 同乘。
// ratio = 旧BPM / 新BPM，BPM 升高 → ratio<1 → 时间缩短 → 播放变快。
// 比例缩放保持音符相对网格的位置不变（格宽也随 BPM 同比例变化）。
namespace {
void scale_note_times(std::vector<xg::Note>& notes, double ratio) {
    for (xg::Note& n : notes) {
        n.at = (int64_t)std::llround((double)n.at * ratio);
        if (n.at < 0) n.at = 0;
        if (n.hold > 0) {
            n.hold = (int64_t)std::llround((double)n.hold * ratio);
            if (n.hold < 1) n.hold = 1;   // 保持按下时长为正，避免整音消失
        }
    }
    // 等比例缩放不改变先后顺序；仅防浮点取整造成极小的相邻重叠。
    for (size_t i = 1; i < notes.size(); ++i) {
        if (notes[i].at < notes[i - 1].at) notes[i].at = notes[i - 1].at;
    }
    notes_round_ms(notes);   // 缩放后的时值同样取整到整毫秒
}
void scale_chart_time(xg::Chart& c, double ratio) {
    c.lead_us = (int64_t)std::llround((double)c.lead_us * ratio);
    if (c.lead_us < 0) c.lead_us = 0;
    scale_note_times(c.notes, ratio);
}
} // namespace

std::wstring StudioModel::editor_set_meta(double bpm, int step, int rows_visible) {
    if (!editor_loaded_) return std::wstring();
    if (!(bpm >= 20.0 && bpm <= 400.0)) return L"BPM 需在 20..400 之间（未改动）";
    if (step != 4 && step != 8 && step != 16 && step != 32)
        return L"步进只能是 4 / 8 / 16 / 32（未改动）";
    if (editor_is_brick()) return kBrickStepReadonly;
    if (editor_is_folded() && step != editor_chart_.step) return kFoldedStepReadonly;
    if (bpm == editor_chart_.bpm && step == editor_chart_.step)
        return L"BPM 与步进没有变化";

    EditorEdit e;
    e.kind = EditorEdit::SetMeta;
    e.bpm_before = editor_chart_.bpm;
    e.step_before = editor_chart_.step;
    e.bpm_after = bpm;
    e.step_after = step;

    if (bpm != editor_chart_.bpm) {
        // BPM 变化 → 全部时值按 旧/新 比例缩放，整首歌随 BPM 加速/减速。
        const double old_bpm = editor_chart_.bpm;
        const double ratio = old_bpm / bpm;
        e.scale_meta = true;
        e.before = editor_chart_;
        e.raw_before = imported_raw_;
        e.has_raw_before = has_raw_;
        e.raw_step_before = imported_raw_step_;
        e.raw_event_before = imported_raw_event_mode_;
        xg::Chart after = editor_chart_;
        scale_chart_time(after, ratio);
        after.bpm = bpm;
        after.step = step;
        e.after = after;
        e.raw_after = imported_raw_;
        e.has_raw_after = has_raw_;
        e.raw_step_after = imported_raw_step_;
        e.raw_event_after = imported_raw_event_mode_;
        if (has_raw_) scale_note_times(e.raw_after, ratio);
        commit_edit(e);
        editor_ensure_visible(rows_visible);
        const bool faster = bpm > old_bpm;
        return L"BPM " + meta_number_text(bpm) + L"（" + (faster ? L"加速" : L"减速") +
               L"：全部音符/前置时值已按 " + meta_number_text(old_bpm) + L"→" +
               meta_number_text(bpm) + L" 等比缩放，可撤销）";
    }

    // 仅步进变化：不改任何时值，沿用标量差分。
    editor_chart_.bpm = bpm;
    editor_chart_.step = step;
    commit_edit(e);
    editor_ensure_visible(rows_visible);
    return L"步进 1/" + std::to_wstring(step) + L"（网格已更新，音符时刻不变，可撤销）";
}

std::wstring StudioModel::editor_apply_recording(const std::vector<xg::Note>& notes, int trimmed,
                                                 int rows_visible) {
    if (!editor_loaded_) return std::wstring();
    if (editor_is_folded()) return kFoldedEditDenied;
    if (editor_is_brick()) return kBrickEditDenied;
    if (notes.empty()) return L"没有录到按键，谱面保持不变";

    // 插入锚点：当前选中的那一个音节（显示行）之后；空谱从 0 开始。
    // 已有音符保留，后续音符整体后移为录制块让出空间（与单音插入同一套规则）。
    const auto before_rows = editor_view_rows();
    const bool had_anchor = !before_rows.empty();
    int64_t base = 0;
    size_t pos = editor_chart_.notes.size();
    int cur_row = -1;
    if (had_anchor) {
        cur_row = std::max(0, std::min((int)before_rows.size() - 1, editor_row));
        const EditorViewRow& cr = before_rows[(size_t)cur_row];
        base = cr.end + kInsertGapUs;
        pos = (size_t)cr.last_note + 1;
    }
    int64_t rec_end = 0;
    for (const auto& n : notes) rec_end = std::max(rec_end, n.at + n.hold);
    int64_t tail_shift = 0;
    if (pos < editor_chart_.notes.size()) {
        const int64_t need = base + rec_end + kInsertGapUs;
        if (need > editor_chart_.notes[pos].at) tail_shift = need - editor_chart_.notes[pos].at;
    }

    EditorEdit e;
    e.kind = EditorEdit::Load;
    e.before = editor_chart_;
    e.after = editor_chart_;
    std::vector<xg::Note> merged;
    merged.reserve(editor_chart_.notes.size() + notes.size());
    for (size_t i = 0; i < pos; ++i) merged.push_back(editor_chart_.notes[i]);
    for (const xg::Note& n : notes) {
        xg::Note m = n;
        m.at += base;
        merged.push_back(m);
    }
    for (size_t i = pos; i < editor_chart_.notes.size(); ++i) {
        xg::Note m = editor_chart_.notes[i];
        m.at += tail_shift;
        merged.push_back(m);
    }
    e.after.notes = std::move(merged);
    xg::notes_round_ms(e.after.notes);   // 录制时刻取整到整毫秒
    e.after.event_mode = true;      // 真实时值通常不在网格上，按事件行保存
    commit_edit(e);

    // 选中首个新插入的音符，方便继续编辑或接着往后录
    const int first_new = (int)pos;
    editor_row = editor_view_row_of_note(first_new);
    if (editor_row < 0) editor_row = had_anchor ? cur_row + 1 : 0;
    const auto after_rows = editor_view_rows();
    if (after_rows.empty()) {
        editor_row = 0;
        editor_selected.clear();
    } else {
        editor_row = std::max(0, std::min((int)after_rows.size() - 1, editor_row));
        editor_selected.assign(1, editor_row);
    }
    record_notes = (int)notes.size();   // 外壳收尾会清运行时计数，这里保留本次写入的音符数供显示
    record_held = 0;
    editor_ensure_visible(rows_visible);
    std::wstring msg = std::wstring(L"按键记录完成：") +
                       (had_anchor ? L"在选中音符之后插入 " : L"写入 ") +
                       std::to_wstring(notes.size()) + L" 个音符 · 时长 " +
                       ms_text(e.after.end_us()) + L" ms";
    if (trimmed > 0)
        msg += L"（" + std::to_wstring(trimmed) + L" 个重叠按住已截到下一音前）";
    return msg;
}

std::wstring StudioModel::editor_clear_all(int rows_visible) {
    if (!editor_loaded_) return std::wstring();
    if (editor_is_folded()) return kFoldedEditDenied;
    if (editor_is_brick()) return kBrickEditDenied;
    if (editor_chart_.notes.empty()) return L"谱面没有音符可清空";
    EditorEdit e;
    e.kind = EditorEdit::Load;
    e.before = editor_chart_;
    e.after = editor_chart_;
    e.after.notes.clear();
    commit_edit(e);
    editor_row = 0;
    editor_selected.clear();
    editor_scroll = 0;
    editor_ensure_visible(rows_visible);
    return L"已清空全部音符（Ctrl+Z 撤销，Ctrl+Y 重做）";
}

std::wstring StudioModel::editor_undo(int rows_visible) {
    if (!editor_loaded_) return std::wstring();
    if (undo_.empty()) return L"没有可撤销的操作";
    EditorEdit e = undo_.back();
    undo_.pop_back();
    apply_edit(e, false);
    redo_.push_back(e);
    editor_dirty_ = true;
    if (editor_is_folded()) editor_normalize_selection();
    else editor_reset_selection_to_active();
    editor_ensure_visible(rows_visible);
    return L"已撤销一步（Ctrl+Y 可重做）";
}

std::wstring StudioModel::editor_redo(int rows_visible) {
    if (!editor_loaded_) return std::wstring();
    if (redo_.empty()) return L"没有可重做的操作";
    EditorEdit e = redo_.back();
    redo_.pop_back();
    apply_edit(e, true);
    undo_.push_back(e);
    editor_dirty_ = true;
    if (editor_is_folded()) editor_normalize_selection();
    else editor_reset_selection_to_active();
    editor_ensure_visible(rows_visible);
    return L"已重做一步";
}

std::wstring StudioModel::editor_quantize(int rows_visible) {
    if (!editor_loaded_) return std::wstring();
    if (editor_is_folded()) return kFoldedEditDenied;
    if (editor_is_brick()) return kBrickEditDenied;
    if (editor_chart_.multi_tempo)
        return L"多段变速谱的 BPM 只记录首段，不能按单一网格量化";
    if (editor_chart_.notes.empty()) return L"还没有音符可吸附";
    xg::Chart tmp = editor_chart_;
    const int64_t err = xg::chart_quantize_to_grid(tmp, editor_chart_.step, 40000);
    if (err < 0) return L"有音符离网格太远（>40ms），不做量化；可用「间隔」逐音微调";
    if (!has_raw_) save_import_snapshot();   // 首次量化前才存快照；失败不置位
    EditorEdit e;
    e.kind = EditorEdit::Load;
    e.before = editor_chart_;
    e.after = tmp;
    commit_edit(e);
    editor_reset_selection_to_active();
    editor_ensure_visible(rows_visible);
    return L"已吸附到 1/" + std::to_wstring(editor_chart_.step) + L" 网格，最大偏差 " +
           ms_text(err) + L" ms（可撤销）";
}

std::wstring StudioModel::editor_quantize_ex(int grid, int strength, int rows_visible) {
    if (!editor_loaded_) return std::wstring();
    if (editor_is_folded()) return kFoldedEditDenied;
    if (editor_is_brick()) return kBrickEditDenied;
    if (editor_chart_.multi_tempo)
        return L"多段变速谱的 BPM 只记录首段，不能按单一网格量化";
    if (editor_chart_.notes.empty()) return L"还没有音符可量化";
    if (grid != 4 && grid != 8 && grid != 16 && grid != 32) grid = editor_chart_.step;
    strength = std::max(25, std::min(100, strength));
    xg::Chart tmp = editor_chart_;
    tmp.step = grid;
    const double us = tmp.grid_us();
    if (us < 1.0) return L"量化网格无效";
    if (!has_raw_) save_import_snapshot();   // 首次量化前才存快照；失败不置位
    const double k = strength / 100.0;
    int moved = 0;
    for (size_t i = 0; i < tmp.notes.size(); ++i) {
        xg::Note& n = tmp.notes[i];
        const int64_t snapped = (int64_t)std::llround(std::floor((double)n.at / us + 0.5) * us);
        int64_t target = n.at + (int64_t)std::llround((double)(snapped - n.at) * k);
        // 量化不能制造负间隔：夹在上一音结束与下一音开始之间
        if (i > 0) target = std::max(target, tmp.notes[i - 1].at + tmp.notes[i - 1].hold);
        if (i + 1 < tmp.notes.size())
            target = std::min(target, tmp.notes[i + 1].at - n.hold);
        if (target < 0) target = 0;
        if (target != n.at) { n.at = target; ++moved; }
        if (n.hold > xg::kLongHoldUs) {
            const int64_t hs = (int64_t)std::llround(std::floor((double)n.hold / us + 0.5) * us);
            int64_t hold = n.hold + (int64_t)std::llround((double)(hs - n.hold) * k);
            if (hold < 20000) hold = 20000;
            if (i + 1 < tmp.notes.size())
                hold = std::min(hold, tmp.notes[i + 1].at - n.at);
            if (hold >= 20000) n.hold = hold;
        }
    }
    tmp.sort_notes();
    xg::notes_round_ms(tmp.notes);   // 量化结果取整到整毫秒（网格可能含小数毫秒）
    // 强度 < 100 通常不落格；直接按取整后的最终结果判定保存格式，避免内存态与写盘不一致
    tmp.event_mode = !xg::chart_fits_grid(tmp, nullptr);
    EditorEdit e;
    e.kind = EditorEdit::Load;
    e.before = editor_chart_;
    e.after = tmp;
    commit_edit(e);
    editor_reset_selection_to_active();
    editor_ensure_visible(rows_visible);
    return L"已按 1/" + std::to_wstring(grid) + L" 网格量化（强度 " +
           std::to_wstring(strength) + L"%）：" + std::to_wstring(moved) +
           L" 个音符移动" + (moved == 0 ? L"，已对齐" : L"") + L"（可撤销）";
}

std::wstring StudioModel::editor_restore_raw(int rows_visible) {
    if (!editor_loaded_) return std::wstring();
    if (editor_is_folded()) return kFoldedEditDenied;
    if (editor_is_brick()) return kBrickEditDenied;
    if (!has_raw_) return L"没有可还原的原始导入数据";
    xg::Chart tmp = editor_chart_;
    tmp.notes = imported_raw_;
    tmp.step = imported_raw_step_;               // 连同量化时可能改掉的步进一起还原
    tmp.event_mode = imported_raw_event_mode_;   // 原始快照若为网格写法，还原后仍可走网格
    EditorEdit e;
    e.kind = EditorEdit::Load;
    e.before = editor_chart_;
    e.after = tmp;
    commit_edit(e);
    editor_reset_selection_to_active();
    editor_ensure_visible(rows_visible);
    return L"已还原为导入时的原始时值（非导入谱为首次量化前）";
}

bool StudioModel::editor_save(std::wstring* msg, std::wstring* err) {
    auto fail = [&](const std::wstring& s) {
        if (err) *err = s;
        return false;
    };
    if (!editor_loaded_ || editing_ < 0 || editing_ >= (int)charts_.size())
        return fail(L"没有打开的谱面");
    if (editor_chart_.notes.empty())
        return fail(L"谱面里没有音符：按 1–7 或 A S D F J K L 录入至少一个音再保存");
    for (size_t i = 0; i + 1 < editor_chart_.notes.size(); ++i) {
        if (editor_chart_.gap_us(i) < 0) {
            const int rr = editor_view_row_of_note((int)i);
            editor_row = rr >= 0 ? rr : 0;
            if (!editor_is_folded()) editor_selected.assign(1, editor_row);
            if (editor_chart_.notes[i + 1].at == editor_chart_.notes[i].at)
                return fail(L"第 " + std::to_wstring(i + 1) +
                            L" 个音符与下一个同时开始（和弦）；本程序只支持单声部谱面，请错开或只保留一个再保存");
            return fail(L"第 " + std::to_wstring(i + 1) + L" 个音符与下一个重叠，先把「间隔」调正再保存");
        }
    }

    ChartSummary& sm = charts_[editing_];
    std::wstring rel = sm.chart_file;
    std::wstring abs = editor_path_;
    if (abs.empty()) {
        // 新草稿：<程序目录>\charts\<标题>.xbgd；重名自动加 -2、-3…（探测有上限，防极端死循环）
        const std::wstring clean = sanitize_stem(xg::from_u8(editor_chart_.title));
        std::wstring cand;
        bool found = false;
        for (int n = 1; n <= 9999; ++n) {
            const std::wstring try_cand = n == 1
                ? L"charts\\" + clean + L".xbgd"
                : L"charts\\" + clean + L"-" + std::to_wstring(n) + L".xbgd";
            if (!xg::file_exists(base_dir_ + L"\\" + try_cand)) {
                cand = try_cand;
                found = true;
                break;
            }
        }
        if (!found)
            return fail(L"同名文件过多：「" + clean + L"」在 charts 目录已有 9999 个重名文件，请先清理或改用其它标题");
        rel = cand;
        abs = base_dir_ + L"\\" + rel;
    }

    ensure_charts_dir(base_dir_);
    const std::string text = xg::chart_serialize(editor_chart_);
    if (!xg::file_write_all(abs, text)) return fail(L"写文件失败：" + rel + L"（检查 charts 目录权限）");

    editor_path_ = abs;
    // 与 chart_serialize 共用同一判定，不靠搜索序列化文本里的 "mode: event" 猜测
    editor_chart_.event_mode = xg::chart_uses_event_format(editor_chart_);
    editor_dirty_ = false;

    // 同步曲库摘要
    const bool was_draft = sm.draft;
    const bool was_special = is_folded_summary(sm) || is_brick_summary(sm);
    sm.title = xg::from_u8(editor_chart_.title);
    sm.bpm = (int)std::lround(editor_chart_.bpm);
    if (editor_chart_.instrument == xg::Instrument::Guitar) sm.instrument = L"guitar";
    else if (xg::w_lower(sm.instrument) == L"guitar") sm.instrument.clear();
    if (editor_chart_.difficulty >= 0 && editor_chart_.difficulty <= 5)
        sm.difficulty = editor_chart_.difficulty;
    sm.fold_keys = editor_chart_.fold_keys;
    sm.fold_horizontal = (editor_chart_.fold_keys == 2 && editor_chart_.fold_horizontal);
    sm.play_brick = editor_chart_.play_brick;
    sm.note_count = (int)editor_chart_.notes.size();
    sm.duration_sec = (int)std::ceil(static_cast<double>(
        xg::effective_lead_us(editor_chart_) + editor_chart_.end_us()) / 1000000.0);
    if (sm.duration_sec < 1) sm.duration_sec = 1;
    sm.chart_file = rel;
    sm.preview_notes = preview_notes_from(editor_chart_);
    // 折叠 / 无轨接取状态随保存同步：归「多键折叠库」，拆回普通谱后归回「全部」。
    const bool now_folded = is_folded_summary(sm);
    const bool now_special = is_brick_summary(sm) || now_folded;
    if (is_brick_summary(sm)) {
        apply_brick_meta(sm);
        sm.accent = accent_for_title(sm.title);
        if (fold_type_ != 0 && !fold_type_matches_summary(fold_type_, sm)) fold_type_ = 0;
    } else if (now_folded) {
        apply_fold_meta(sm);
        sm.accent = accent_for_title(sm.title);
        if (fold_type_ != 0 && !fold_type_matches_summary(fold_type_, sm)) fold_type_ = 0;
    } else if (was_special) {
        sm.source = L"本地谱面 · charts 目录";
        sm.description = L"来自 charts 目录的本地谱面，可在编辑页继续打磨；保存后自动更新音符数与时长。";
        sm.tags = {L"本地"};
        sm.accent = accent_for_title(sm.title);
        filter_ = Filter::All;
        fold_type_ = 0;
    }
    if (was_draft) {
        sm.draft = false;
        sm.id = unique_chart_id(charts_, file_stem(rel), editing_);
        if (!now_special) {
            sm.source = L"本地谱面 · charts 目录";
            sm.description = L"来自 charts 目录的本地谱面，可在编辑页继续打磨；保存后自动更新音符数与时长。";
            sm.tags = {L"本地"};
        }
        sm.accent = accent_for_title(sm.title);
        sm.rating = rating_for_chart_file(rel);   // 新文件名通常未评分，已有记录则沿用
        // 草稿期间点过收藏：保存后把收藏从草稿标记落到真实文件 id（折叠草稿同样保留收藏）
        if (sm.favorite) {
            if (!is_favorite_id(sm.id)) favorite_ids_.push_back(sm.id);
            save_favorites();
        }
    }
    rebuild_visible();
    if (msg) *msg = L"已保存 " + rel + L"（" + std::to_wstring(sm.note_count) + L" 个音符）";
    return true;
}

bool StudioModel::editor_reload() {
    if (editing_ < 0 || editing_ >= (int)charts_.size()) return false;
    const ChartSummary& sm = charts_[editing_];
    xg::Chart c;
    std::wstring abs;
    if (!sm.chart_file.empty()) {
        abs = base_dir_ + L"\\" + sm.chart_file;
        std::string text;
        if (!xg::file_read_all(abs, text)) return false;
        if (!xg::chart_parse(text, c).ok) return false;
    } else {
        c = draft_chart(sm);
    }
    editor_chart_ = c;
    invalidate_editor_rows();
    editor_path_ = abs;
    editor_loaded_ = true;
    editor_dirty_ = false;
    clear_editor_session();
    if (chart_is_imported(editor_chart_)) save_import_snapshot();   // 与 open_editor 一致：重载后仍可 R 还原
    // 放弃未保存修改回到磁盘版本：曲库筛选按磁盘谱面的折叠 / 无轨接取状态重新对齐（与 open_editor 一致）
    if (in_fold_library_summary(sm)) {
        filter_ = Filter::Folded;
        if (fold_type_ != 0 && !fold_type_matches_summary(fold_type_, sm)) fold_type_ = 0;
    } else if (filter_ == Filter::Folded) {
        filter_ = Filter::All;
        fold_type_ = 0;
    }
    rebuild_visible();
    return true;
}

// ---------------------------------------------------------------- 导入谱面

ImportOutcome StudioModel::import_chart_file(const std::wstring& abs_path) {
    ImportOutcome out;
    import_report = ImportOutcome::Report{};
    const std::wstring fname = file_name_w(abs_path);
    auto fail = [&](const std::wstring& title, const std::wstring& head, const std::wstring& code) {
        ImportOutcome r;
        r.ok = false;
        r.report.visible = true;
        r.report.title = title;
        r.report.head = head;
        r.report.code = code;
        r.report.source = fname;
        r.report.report_all = head + (fname.empty() ? std::wstring() : L"\n文件：" + fname);
        return r;
    };
    // 把生成的谱面（MIDI / JSON 导入）写入 charts 并入库选中；文件名取曲名，重名自动加 -2/-3
    auto save_generated = [&](const xg::Chart& c, const std::wstring& title_w,
                              const std::wstring& lib_fail_title) -> ImportOutcome {
        ImportOutcome r;
        const std::string text = xg::chart_serialize(c);
        const std::wstring clean = sanitize_stem(title_w);
        std::wstring rel;
        bool found_name = false;
        for (int n = 1; n <= 9999; ++n) {
            const std::wstring name =
                clean + (n == 1 ? std::wstring() : L"-" + std::to_wstring(n)) + L".xbgd";
            rel = L"charts\\" + name;
            if (!rel_exists(base_dir_, rel)) { found_name = true; break; }
        }
        if (!found_name)
            return fail(L"无法保存导入的谱面",
                        L"同名文件过多：「" + clean + L"」已占用 9999 个文件名，请先清理 charts 目录", L"");
        const std::wstring abs = base_dir_ + L"\\" + rel;
        if (!xg::file_write_all(abs, text)) {
            return fail(L"无法保存导入的谱面",
                        L"写文件失败：" + rel + L"（无法创建或写入 charts 目录，检查目录权限）", L"");
        }
        if (!add_chart_from_text(rel, text)) {
            xg::file_remove(abs);   // 入库失败：清掉刚写出的孤儿文件
            return fail(L"无法保存导入的谱面", L"生成的文件无法解析：" + rel, L"");
        }
        int idx = -1;
        for (int i = 0; i < (int)charts_.size(); ++i)
            if (lower_w(charts_[i].chart_file) == lower_w(rel)) { idx = i; break; }
        if (idx < 0) {
            xg::file_remove(abs);
            return fail(lib_fail_title, L"入库失败：" + rel, L"");
        }
        filter_ = Filter::All;
        search_.clear();
        rebuild_visible();
        selected_ = idx;
        r.ok = true;
        r.title = charts_[idx].title;
        r.rel_path = rel;
        r.note_count = charts_[idx].note_count;
        r.bpm = charts_[idx].bpm;
        r.duration_sec = charts_[idx].duration_sec;
        return r;
    };
    if (fname.empty()) return fail(L"无法导入谱面", L"路径为空", L"");
    ensure_charts_dir(base_dir_);   // 缺少 charts 目录时自动创建，避免直接报写文件失败
    std::string bytes;
    if (!xg::file_read_all(abs_path, bytes))
        return fail(L"无法导入谱面", L"读不到文件：" + fname, L"");
    const std::wstring ext = ext_lower_w(abs_path);

    // ---- MIDI（.mid / .midi）----
    if (ext == L"mid" || ext == L"midi") {
        const xg::MidiImport mi = xg::midi_import_bytes(bytes);
        if (!mi.ok) {
            ImportOutcome r;
            r.midi = true;
            r.report.visible = true;
            r.report.title = L"无法导入 MIDI";
            r.report.code = xg::from_u8(mi.code);
            r.report.head = xg::from_u8(mi.msg);
            r.report.source = fname;
            r.report.total = (int)mi.issues.size();
            for (size_t i = 0; i < mi.issues.size() && i < 10; ++i)
                r.report.rows.push_back(xg::from_u8(xg::midi_issue_line(mi.issues[i])));
            r.report.report_all = xg::from_u8(xg::midi_error_report(mi, xg::to_u8(fname)));
            return r;
        }
        const std::wstring raw_stem = stem_w(fname);
        const std::wstring title_w = raw_stem.empty() ? std::wstring(L"未命名") : raw_stem;
        const xg::Chart c = xg::midi_import_chart(mi, xg::to_u8(title_w), xg::to_u8(fname),
                                                  local_iso_minute());
        out = save_generated(c, title_w, L"无法导入 MIDI");
        out.midi = true;
        if (!out.ok) return out;
        out.multi_tempo = mi.variable_tempo;
        out.overlaps_trimmed = mi.overlaps_trimmed;
        if (mi.variable_tempo) {
            // 多段变速成功导入：给明确警告（不是失败）。谱面按事件绝对时刻保存，
            // 但 Chart 只有一个 bpm（首段），网格量化对后半段会错位，已禁用。
            wchar_t bpm_buf[32];
            swprintf(bpm_buf, 32, L"%g", mi.bpm);
            out.report = ImportOutcome::Report{};
            out.report.visible = true;
            out.report.title = L"MIDI 已导入（多段变速提示）";
            out.report.code = L"多段变速";
            out.report.source = fname;
            out.report.head =
                std::wstring(L"这份 MIDI 含多个速度段（") + std::to_wstring(mi.tempo_changes) +
                L" 个速度事件）：谱面已按事件绝对时刻完整保留；但 BPM 只记录首段 " +
                bpm_buf + L"，因此编辑页的网格量化已禁用，避免按单一 BPM 吸附后半段。";
            out.report.report_all = out.report.head +
                                    (fname.empty() ? std::wstring() : L"\n文件：" + fname);
        }
        return out;
    }

    // ---- 外部 JSON 谱面（.json）----
    if (ext == L"json") {
        const std::wstring raw_stem = stem_w(fname);
        const std::wstring fallback = raw_stem.empty() ? std::wstring(L"未命名") : raw_stem;
        const xg::JsonChartImport ji = xg::json_chart_import_bytes(
            bytes, xg::to_u8(fallback), xg::to_u8(fname), local_iso_minute());
        if (!ji.ok) {
            out = fail(L"无法导入 JSON 谱面", xg::from_u8(ji.msg), xg::from_u8(ji.code));
            out.json_chart = true;
            return out;
        }
        out = save_generated(ji.chart, xg::from_u8(ji.chart.title), L"无法导入 JSON 谱面");
        out.json_chart = true;
        return out;
    }

    // ---- 文本谱面（.xbgd）----
    if (ext != L"xbgd")
        return fail(L"无法导入谱面", L"只支持 .xbgd / .mid / .midi / .json 文件：" + fname, L"");

    xg::Chart c;
    const xg::ParseResult pr = xg::chart_parse(bytes, c);
    if (!pr.ok) {
        return fail(L"无法导入谱面",
                    L"谱面解析失败（第 " + std::to_wstring(pr.line) + L" 行）：" +
                        xg::from_u8(pr.msg), L"");
    }

    const std::wstring charts_prefix = lower_w(base_dir_ + L"\\charts\\");
    const std::wstring low_abs = lower_w(abs_path);
    const bool in_charts =
        low_abs.size() > charts_prefix.size() &&
        low_abs.compare(0, charts_prefix.size(), charts_prefix) == 0 &&
        low_abs.find(L'\\', charts_prefix.size()) == std::wstring::npos &&
        low_abs.find(L'/', charts_prefix.size()) == std::wstring::npos;
    std::wstring rel;
    bool copied_new = false;   // 本次新拷贝进 charts 的文件（入库失败时需清理）
    if (in_charts) {
        rel = L"charts\\" + fname;
    } else {
        const std::wstring stem = stem_w(fname);
        for (int n = 1; n <= 9999; ++n) {
            const std::wstring name =
                (n == 1 ? fname : stem + L"-" + std::to_wstring(n) + L".xbgd");
            const std::wstring cand = L"charts\\" + name;
            const std::wstring abs = base_dir_ + L"\\" + cand;
            std::string existing;
            if (!xg::file_read_all(abs, existing)) {     // 不存在：拷贝入库
                if (!xg::file_write_all(abs, bytes)) {
                    return fail(L"无法导入谱面",
                                L"写文件失败：" + cand + L"（无法创建或写入 charts 目录，检查目录权限）", L"");
                }
                rel = cand;
                copied_new = true;
                break;
            }
            if (existing == bytes) {                     // 已有同内容文件：不重复拷贝
                rel = cand;
                break;
            }
        }
        if (rel.empty())
            return fail(L"无法导入谱面",
                        L"同名文件过多：" + fname + L" 已占用 9999 个文件名，请先清理 charts 目录", L"");
    }

    int idx = -1;
    for (int i = 0; i < (int)charts_.size(); ++i)
        if (lower_w(charts_[i].chart_file) == lower_w(rel)) { idx = i; break; }
    const bool existed = idx >= 0;   // 是否原本就在曲库列表中（新文件不算“已在曲库”）
    if (idx >= 0) {
        // 命中已有条目：磁盘文件可能被外部改过，重读一次刷新摘要（保留 id / 收藏 / 评分）
        std::string text;
        xg::Chart rc;
        if (xg::file_read_all(base_dir_ + L"\\" + rel, text) && xg::chart_parse(text, rc).ok) {
            ChartSummary fresh = summary_from_chart(rel, rc);
            fresh.id = charts_[(size_t)idx].id;
            fresh.favorite = charts_[(size_t)idx].favorite;
            fresh.rating = charts_[(size_t)idx].rating;
            charts_[(size_t)idx] = fresh;
            rebuild_visible();
        }
    } else {
        std::string text;
        if (!xg::file_read_all(base_dir_ + L"\\" + rel, text) || !add_chart_from_text(rel, text)) {
            if (copied_new) xg::file_remove(base_dir_ + L"\\" + rel);
            return fail(L"无法导入谱面", L"谱面无法入库：" + rel, L"");
        }
        for (int i = 0; i < (int)charts_.size(); ++i)
            if (lower_w(charts_[i].chart_file) == lower_w(rel)) { idx = i; break; }
    }
    if (idx < 0) return fail(L"无法导入谱面", L"谱面无法入库：" + rel, L"");
    // 导入的折叠谱 / 无轨接取谱自动切到「多键折叠库」，普通谱切回「全部」，导入完即可看到并选中。
    if (in_fold_library_summary(charts_[idx])) {
        filter_ = Filter::Folded;
        if (fold_type_ != 0 && !fold_type_matches_summary(fold_type_, charts_[idx])) fold_type_ = 0;
    } else {
        filter_ = Filter::All;
        fold_type_ = 0;
    }
    search_.clear();
    rebuild_visible();
    selected_ = idx;
    out.ok = true;
    out.existed = existed;
    out.title = charts_[idx].title;
    out.rel_path = rel;
    out.note_count = charts_[idx].note_count;
    out.bpm = charts_[idx].bpm;
    out.duration_sec = charts_[idx].duration_sec;
    return out;
}

void StudioModel::reset_keys() {
    keys = KeyBindings{};
}

void StudioModel::reset_settings() {
    settings = SettingsState{};
    keys = KeyBindings{};
}

bool StudioModel::bind_key(int idx, int vk, std::wstring* err) {
    if (idx < 0 || idx >= keys::Count) return false;
    if (!key_supported(vk)) {
        if (err) *err = L"该键不支持改绑（支持 A–Z、0–9、空格、方向键、F1–F12 与符号键 ; = , - . / ` [ \\ ] '）";
        return false;
    }
    if (keys.get(idx) == vk) return true;
    for (int i = 0; i < keys::Count; ++i) {
        if (i != idx && keys.get(i) == vk) {
            if (err) *err = L"「" + key_label(vk) + L"」已绑定给「" + binding_name(i) + L"」";
            return false;
        }
    }
    // 动作键（播放/暂停、重新对齐、手动对齐、退出）不能占用键组（2K F/J 轨与 1K）里的键；
    // 7 个轨道键与键组重叠是允许的（折叠谱只按显示轨判定）。
    // 无轨接取键不得与 7 轨演奏键或动作键重叠（动作键不可抢占；轨道键与无轨键同按会歧义）
    for (int b = 0; b < keys::BrickKeyCount; ++b) {
        if (keys.brick_get(b) == vk) {
            if (err) *err = L"「" + key_label(vk) + L"」已用于「" + brick_binding_name(b) + L"」";
            return false;
        }
    }
    if (idx >= keys::LaneCount) {
        const int hg = group_find_key(keys, vk);
        if (hg >= 0) {
            if (err) *err = L"「" + key_label(vk) + L"」已用于「" + group_binding_name(hg) + L"」";
            return false;
        }
    }
    keys.set(idx, vk);
    return true;
}

bool StudioModel::brick_bind_key(int which, int vk, std::wstring* err) {
    if (which < 0 || which >= keys::BrickKeyCount) return false;
    if (!key_supported_brick(vk)) {
        if (err) *err = L"该键不支持改绑（支持 A–Z、0–9、空格、方向键、F1–F12、Shift 与符号键 ; = , - . / ` [ \\ ] '）";
        return false;
    }
    if (keys.brick_get(which) == vk) return true;
    for (int b = 0; b < keys::BrickKeyCount; ++b) {
        if (b != which && keys.brick_get(b) == vk) {
            if (err) *err = L"「" + key_label(vk) + L"」已绑定给「" + brick_binding_name(b) + L"」";
            return false;
        }
    }
    for (int i = 0; i < keys::Count; ++i) {
        if (keys.get(i) == vk) {
            if (err) *err = L"「" + key_label(vk) + L"」已绑定给「" + binding_name(i) + L"」";
            return false;
        }
    }
    keys.brick_set(which, vk);
    return true;
}

bool StudioModel::group_bind_key(int group, int slot, int vk, std::wstring* err) {
    if (group < 0 || group >= keys::GroupCount) return false;
    const int maxK = keys.group_max_keys(group);
    const int n = keys.group_count(group);
    if (maxK <= 0 || slot < 0 || slot > n || n <= 0) return false;
    const bool appending = (slot == n);
    if (appending && n >= maxK) {
        if (err) *err = L"「" + group_binding_name(group) + L"」最多绑定 " +
                        std::to_wstring(maxK) + L" 个按键";
        return false;
    }
    if (!key_supported(vk)) {
        if (err) *err = L"该键不支持改绑（支持 A–Z、0–9、空格、方向键、F1–F12 与符号键 ; = , - . / ` [ \\ ] '）";
        return false;
    }
    if (!appending && keys.group_key(group, slot) == vk) return true;   // 保持原键
    // 同组内重复优先拒绝（group_find_key 只返回首个命中的组，2K 与 1K 共用键时
    // 可能先命中 2K 组，必须先单独查本组）
    for (int s = 0; s < n; ++s) {
        if (!appending && s == slot) continue;
        if (keys.group_key(group, s) == vk) {
            if (err) *err = L"「" + key_label(vk) + L"」已绑定给「" +
                            group_binding_name(group) + L"」";
            return false;
        }
    }
    const int dupGroup = group_find_key(keys, vk);
    if (dupGroup >= 0) {
        // 跨组时只有 1K 与 2K 两组之间允许重叠（1K / 2K 谱面各自只用自己那组）；
        // 两组 2K（F 轨 / J 轨）之间同时生效，不可重复。
        const bool crossMode = (group == keys::Group1K) != (dupGroup == keys::Group1K);
        if (!crossMode) {
            if (err) *err = L"「" + key_label(vk) + L"」已绑定给「" +
                            group_binding_name(dupGroup) + L"」";
            return false;
        }
    }
    for (int i = keys::LaneCount; i < keys::Count; ++i) {
        if (keys.get(i) == vk) {
            if (err) *err = L"「" + key_label(vk) + L"」已绑定给「" + binding_name(i) + L"」";
            return false;
        }
    }
    // 无轨接取键组互不重复即可，不与 1K/2K 键组冲突（不同玩法各自生效）
    keys.group_set(group, appending ? n : slot, vk);
    return true;
}

bool StudioModel::group_remove_key(int group, int slot, std::wstring* err) {
    if (group < 0 || group >= keys::GroupCount) return false;
    const int n = keys.group_count(group);
    if (slot < 0 || slot >= n) return false;
    if (n <= 1) {
        if (err) *err = L"「" + group_binding_name(group) + L"」至少保留 1 个按键";
        return false;
    }
    for (int i = slot; i + 1 < n; ++i) keys.group_set(group, i, keys.group_key(group, i + 1));
    keys.group_set(group, n - 1, 0);
    return true;
}

void StudioModel::notify(const std::wstring& s) {
    toast = s;
    ++toast_seq;
}

// ---------------------------------------------------------------- 键位工具

int KeyBindings::get(int idx) const {
    if (idx >= 0 && idx < keys::LaneCount) return lane[idx];
    switch (idx) {
    case keys::PlayPause:   return play_pause;
    case keys::Restart:     return restart;
    case keys::Realign:     return realign;
    case keys::ManualAlign: return manual_align;
    case keys::Exit:        return exit;
    default:            return 0;
    }
}

void KeyBindings::set(int idx, int vk) {
    if (idx >= 0 && idx < keys::LaneCount) lane[idx] = vk;
    else if (idx == keys::PlayPause) play_pause = vk;
    else if (idx == keys::Restart) restart = vk;
    else if (idx == keys::Realign) realign = vk;
    else if (idx == keys::ManualAlign) manual_align = vk;
    else if (idx == keys::Exit) exit = vk;
}

int KeyBindings::brick_get(int which) const {
    return (which >= 0 && which < keys::BrickKeyCount) ? brick[which] : 0;
}

void KeyBindings::brick_set(int which, int vk) {
    if (which >= 0 && which < keys::BrickKeyCount) brick[which] = vk;
}

int normalize_key_vk(int vk) {
    if (vk == 0xA0 || vk == 0xA1) return keys::kShift;   // VK_LSHIFT / VK_RSHIFT
    if (vk == 0xA2 || vk == 0xA3) return 0x11;           // VK_LCONTROL / VK_RCONTROL
    if (vk == 0xA4 || vk == 0xA5) return 0x12;           // VK_LMENU / VK_RMENU
    return vk;
}

namespace {

// 符号键表：VK、界面显示符号、ini/命令行 token（全小写存表；输出时转大写）、别名（可空）。
// 物理键位按 US 101 布局；, 等符号不能直接写进逗号分隔的 ini 列表，所以 token 一律用英文名。
struct PunctKeyDef {
    int vk;
    wchar_t label;
    const wchar_t* token;   // 小写
    const wchar_t* alias;   // 小写，可 nullptr
};
const PunctKeyDef kPunctKeys[] = {
    {keys::kSemicolon, L';',  L"semicolon", L"semi"},
    {keys::kEquals,    L'=',  L"equals",    L"eq"},
    {keys::kComma,     L',',  L"comma",     nullptr},
    {keys::kMinus,     L'-',  L"minus",     nullptr},
    {keys::kPeriod,    L'.',  L"period",    nullptr},
    {keys::kSlash,     L'/',  L"slash",     nullptr},
    {keys::kBacktick,  L'`',  L"backtick",  L"grave"},
    {keys::kLBracket,  L'[',  L"lbracket",  nullptr},
    {keys::kBackslash, L'\\', L"backslash", nullptr},
    {keys::kRBracket,  L']',  L"rbracket",  nullptr},
    {keys::kQuote,     L'\'', L"quote",     L"apostrophe"},
};

const PunctKeyDef* find_punct_vk(int vk) {
    for (const PunctKeyDef& p : kPunctKeys)
        if (p.vk == vk) return &p;
    return nullptr;
}

} // namespace

bool key_supported(int vk) {
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) return true;
    if (vk == keys::kSpace) return true;
    if (vk >= keys::kLeft && vk <= keys::kDown) return true;
    if (vk >= keys::kF1 && vk <= keys::kF12) return true;
    if (find_punct_vk(vk)) return true;
    return false;
}

// 无轨接取三键额外允许 Shift（按住加速）；Shift 不属于动作键 / 键组可改绑范围
// （动作键与键组按物理 vk 精确匹配，Shift 的左右键码不同，绑了也收不到）。
bool key_supported_brick(int vk) {
    return vk == keys::kShift || key_supported(vk);
}

std::wstring key_token(int vk) {
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9'))
        return std::wstring(1, (wchar_t)vk);
    if (vk == keys::kSpace) return L"SPACE";
    if (vk == keys::kShift) return L"SHIFT";
    if (const PunctKeyDef* p = find_punct_vk(vk)) {
        std::wstring t(p->token);
        for (wchar_t& ch : t) ch = (wchar_t)std::towupper(ch);
        return t;
    }
    if (vk == keys::kLeft)  return L"LEFT";
    if (vk == keys::kUp)    return L"UP";
    if (vk == keys::kRight) return L"RIGHT";
    if (vk == keys::kDown)  return L"DOWN";
    if (vk >= keys::kF1 && vk <= keys::kF12)
        return L"F" + std::to_wstring(vk - keys::kF1 + 1);
    return std::wstring();
}

int key_from_token(const std::wstring& token) {
    const std::wstring t = lower_w(token);
    if (t.size() == 1) {
        const wchar_t ch = (wchar_t)towupper(t[0]);
        if ((ch >= L'A' && ch <= L'Z') || (ch >= L'0' && ch <= L'9')) return (int)ch;
        for (const PunctKeyDef& p : kPunctKeys)
            if (p.label == t[0]) return p.vk;
        return 0;
    }
    if (t == L"space") return keys::kSpace;
    if (t == L"shift") return keys::kShift;
    for (const PunctKeyDef& p : kPunctKeys)
        if (t == p.token || (p.alias && t == p.alias)) return p.vk;
    if (t == L"left")  return keys::kLeft;
    if (t == L"up")    return keys::kUp;
    if (t == L"right") return keys::kRight;
    if (t == L"down")  return keys::kDown;
    if (t == L"enter" || t == L"return") return 0x0D;   // 调试 token（不可改绑，--key-at 手动对齐用）
    if (t == L"esc")   return keys::kEsc;
    if (t.size() >= 2 && t[0] == L'f') {
        // 严格接受 F1–F12：f 后只能是 1–2 位数字且无前导零（拒绝 F5abc / F05 / F+1）
        if (t.size() > 3 || t[1] == L'0') return 0;
        for (size_t i = 1; i < t.size(); ++i)
            if (t[i] < L'0' || t[i] > L'9') return 0;
        const int n = _wtoi(t.c_str() + 1);
        if (n >= 1 && n <= 12) return keys::kF1 + n - 1;
    }
    return 0;
}

std::wstring key_label(int vk) {
    if (vk == keys::kSpace) return L"空格";
    if (vk == keys::kShift) return L"Shift";
    if (const PunctKeyDef* p = find_punct_vk(vk)) return std::wstring(1, p->label);
    if (vk == keys::kLeft)  return L"←";
    if (vk == keys::kUp)    return L"↑";
    if (vk == keys::kRight) return L"→";
    if (vk == keys::kDown)  return L"↓";
    const std::wstring t = key_token(vk);
    return t.empty() ? L"?" : t;
}

int editor_key_lane(int vk) {
    if (vk >= '1' && vk <= '7') return vk - '1';
    if (vk >= keys::kNumpad1 && vk <= keys::kNumpad7) return vk - keys::kNumpad1;
    switch (vk) {
    case 'A': return 0;
    case 'S': return 1;
    case 'D': return 2;
    case 'F': return 3;
    case 'J': return 4;
    case 'K': return 5;
    case 'L': return 6;
    default: return -1;
    }
}

std::wstring group_binding_name(int group) {
    if (group == keys::Group2KF) return L"2K 按键绑定 F";
    if (group == keys::Group2KJ) return L"2K 按键绑定 J";
    return L"1K 按键绑定";
}

std::wstring brick_binding_name(int which) {
    if (which == keys::BrickLeft) return L"无轨接取 · 左移";
    if (which == keys::BrickRight) return L"无轨接取 · 右移";
    if (which == keys::BrickBoost) return L"无轨接取 · 加速";
    return std::wstring();
}

int KeyBindings::horiz_count(int group) const {
    if (group < 0 || group >= keys::HorizLaneCount) return 0;
    int n = 0;
    while (n < keys::HorizMaxKeys && horiz[group][n]) ++n;
    return n;
}

int KeyBindings::group_max_keys(int group) const {
    if (group >= 0 && group < keys::HorizLaneCount) return keys::HorizMaxKeys;
    if (group == keys::Group1K) return keys::OneMaxKeys;
    return 0;
}

int KeyBindings::group_count(int group) const {
    if (group >= 0 && group < keys::HorizLaneCount) return horiz_count(group);
    if (group == keys::Group1K) {
        int n = 0;
        while (n < keys::OneMaxKeys && one[n]) ++n;
        return n;
    }
    return 0;
}

int KeyBindings::group_key(int group, int slot) const {
    if (slot < 0) return 0;
    if (group >= 0 && group < keys::HorizLaneCount)
        return slot < keys::HorizMaxKeys ? horiz[group][slot] : 0;
    if (group == keys::Group1K)
        return slot < keys::OneMaxKeys ? one[slot] : 0;
    return 0;
}

void KeyBindings::group_set(int group, int slot, int vk) {
    if (slot < 0) return;
    if (group >= 0 && group < keys::HorizLaneCount) {
        if (slot < keys::HorizMaxKeys) horiz[group][slot] = vk;
    } else if (group == keys::Group1K) {
        if (slot < keys::OneMaxKeys) one[slot] = vk;
    }
}

int group_find_key(const KeyBindings& kb, int vk, int* slot) {
    if (vk == 0) return -1;
    for (int g = 0; g < keys::GroupCount; ++g) {
        const int n = kb.group_count(g);
        for (int s = 0; s < n; ++s) {
            if (kb.group_key(g, s) == vk) {
                if (slot) *slot = s;
                return g;
            }
        }
    }
    return -1;
}

std::wstring binding_name(int idx) {
    if (idx >= 0 && idx < keys::LaneCount)
        return L"轨道 " + std::to_wstring(idx + 1) + L" · " + lane_solfege_w(idx);
    switch (idx) {
    case keys::PlayPause:   return L"播放 / 暂停";
    case keys::Restart:     return L"重新开始";
    case keys::Realign:     return L"重新对齐";
    case keys::ManualAlign: return L"手动对齐";
    case keys::Exit:        return L"退出跟弹层";
    default:            return std::wstring();
    }
}

bool key_bindings_valid(const KeyBindings& kb) {
    for (int i = 0; i < keys::Count; ++i) {
        const int v = kb.get(i);
        if (!key_supported(v)) return false;
        for (int j = 0; j < i; ++j)
            if (kb.get(j) == v) return false;
    }
    // 键组：每组 1..max 键、键都受支持；组内不重复；2K 两组之间不重复；
    // 1K 组与 2K 两组允许重叠（1K / 2K 谱面各用自己那组）；任何键组不得与动作键冲突
    // （与 7 轨键重叠允许）。
    for (int g = 0; g < keys::GroupCount; ++g) {
        const int maxK = kb.group_max_keys(g);
        const int n = kb.group_count(g);
        if (maxK <= 0 || n < 1 || n > maxK) return false;
        for (int s = 0; s < n; ++s) {
            const int v = kb.group_key(g, s);
            if (!key_supported(v)) return false;
            for (int a = keys::LaneCount; a < keys::Count; ++a)
                if (kb.get(a) == v) return false;
            for (int s2 = s + 1; s2 < n; ++s2)
                if (kb.group_key(g, s2) == v) return false;
            // 只有 2K 两组之间互斥；1K 组不参与跨组互斥
            if (g < keys::HorizLaneCount) {
                const int other = (g == 0) ? 1 : 0;
                for (int s2 = 0; s2 < kb.group_count(other); ++s2)
                    if (kb.group_key(other, s2) == v) return false;
            }
        }
    }
    // 无轨接取键组：三键受支持、互不重复、不与 7 轨键 / 动作键冲突（可与 1K/2K 键组重叠，不同玩法各自生效）
    for (int b = 0; b < keys::BrickKeyCount; ++b) {
        const int v = kb.brick_get(b);
        if (!key_supported_brick(v)) return false;
        for (int a = 0; a < keys::Count; ++a)
            if (kb.get(a) == v) return false;
        for (int b2 = b + 1; b2 < keys::BrickKeyCount; ++b2)
            if (kb.brick_get(b2) == v) return false;
    }
    return true;
}

int remap_lane_for_key(const KeyBindings& kb, int vk, int* fixed_vk) {
    if (vk <= 0) return -1;
    for (int i = 0; i < keys::LaneCount; ++i) {
        if (kb.lane[i] != vk) continue;
        // 默认键位（物理键就是游戏固定键）：不需要拦截，直接透传给游戏
        if (kb.lane[i] == keys::kGameLaneKeys[i]) return -1;
        if (fixed_vk) *fixed_vk = keys::kGameLaneKeys[i];
        return i;
    }
    return -1;
}

bool lane_remap_custom(const KeyBindings& kb) {
    for (int i = 0; i < keys::LaneCount; ++i)
        if (kb.lane[i] != keys::kGameLaneKeys[i]) return true;
    return false;
}

bool manual_align_valid(const ManualAlign& ma) {
    if (!ma.valid) return false;
    if (ma.client_w < 320 || ma.client_w > 20000 || ma.client_h < 240 || ma.client_h > 20000)
        return false;
    if (!(ma.spacing >= 8.0f && ma.spacing <= 1600.0f)) return false;
    if (!(ma.key_r >= 4.0f && ma.key_r <= 800.0f)) return false;
    if (!(ma.cx0 >= -2000.0f && ma.cx0 <= 20000.0f)) return false;
    if (!(ma.cy >= 0.0f && ma.cy <= 20000.0f)) return false;
    return true;
}

const wchar_t* lane_key_w(int lane) {
    static const wchar_t* keys[7] = {L"A", L"S", L"D", L"F", L"J", L"K", L"L"};
    return keys[std::max(0, std::min(6, lane))];
}

const wchar_t* lane_solfege_w(int lane) {
    static const wchar_t* sf[7] = {L"do", L"re", L"mi", L"fa", L"so", L"la", L"ti"};
    return sf[std::max(0, std::min(6, lane))];
}

int lane_number(int lane) {
    return std::max(0, std::min(6, lane)) + 1;
}

} // namespace studio

// settings_store.cpp —— settings.ini 读写实现（不依赖 GDI / 界面）
#include "settings_store.h"
#include "common_util.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwctype>
#include <string>
#include <vector>

namespace studio {
namespace {

// 严格数值解析与编辑页 / 命令行共用同一实现（见 common_util.h），避免 locales / 十六进制浮点差异。
using xg::parse_double_strict;
using xg::parse_int_strict;

// 写入 ini 单行值的清洗：换行 / 制表符 / 其它控制字符会破坏分行或注入新节，
// 换行统一替换成空格、其余控制字符剔除（窗口标题等外部字符串不可信）。
std::string ini_value(const std::wstring& w) {
    const std::string raw = xg::to_u8(w);
    std::string out;
    out.reserve(raw.size());
    for (unsigned char ch : raw) {
        if (ch == '\r' || ch == '\n' || ch == '\t') {
            out.push_back(' ');
            continue;
        }
        if (ch < 0x20 || ch == 0x7F) continue;
        out.push_back(static_cast<char>(ch));
    }
    return out;
}

std::wstring trim(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && (iswspace(s[a]) || s[a] == 0xFEFF)) ++a;
    while (b > a && iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::wstring lower(const std::wstring& s) {
    std::wstring o = s;
    for (auto& ch : o) ch = (wchar_t)towlower(ch);
    return o;
}

bool parse_bool(const std::wstring& v, bool* out) {
    const std::wstring l = lower(trim(v));
    if (l == L"1" || l == L"true" || l == L"on" || l == L"yes") { *out = true; return true; }
    if (l == L"0" || l == L"false" || l == L"off" || l == L"no") { *out = false; return true; }
    return false;
}

int clamp_ms(int v) {
    return std::max(-100, std::min(100, v));
}

std::vector<std::wstring> split_comma(const std::wstring& s) {
    std::vector<std::wstring> out;
    size_t a = 0;
    while (a <= s.size()) {
        size_t b = s.find(L',', a);
        if (b == std::wstring::npos) b = s.size();
        out.push_back(trim(s.substr(a, b - a)));
        if (b >= s.size()) break;
        a = b + 1;
    }
    return out;
}

constexpr size_t kMaxSettingsBytes = 1024 * 1024;   // settings.ini 上限 1MiB：异常大文件不读入

// 表驱动 INI 解析：节名 + 键名 → 处理函数。上下文承载各节收集用的临时状态，
// 字段按表分派，新增字段只需在 kIniFields 中追加一行（与 app_main 的 flags[]/vals[] 同风格）。
struct IniCtx {
    SettingsState& s;
    KeyBindings& kb;
    std::vector<std::pair<int, TargetEntry>>& target_tmp;
    bool& ma_flag;
    int& ma_w;
    int& ma_h;
    float& ma_cx0;
    float& ma_cy;
    float& ma_spacing;
    float& ma_key_r;
    bool& ma_have_cx0;
    bool& ma_have_cy;
    bool& ma_have_sp;
    bool& ma_have_r;
    bool (&h_seen)[keys::GroupCount];
    bool (&h_ok)[keys::GroupCount];
    int (&h_keys)[keys::GroupCount][keys::MaxGroupKeys];
    int (&h_count)[keys::GroupCount];
    bool (&b_seen)[keys::BrickKeyCount];
    int (&b_val)[keys::BrickKeyCount];
    bool (&b_ok)[keys::BrickKeyCount];
    bool (&st_seen)[keys::StageKeyCount];
    int (&st_val)[keys::StageKeyCount];
    bool (&st_ok)[keys::StageKeyCount];
    bool (&df_seen)[keys::DefenseKeyCount];
    int (&df_val)[keys::DefenseKeyCount];
    bool (&df_ok)[keys::DefenseKeyCount];
    bool& pp_explicit;
    bool& legacy_restart_seen;
    int& legacy_restart_vk;
};

void ini_set_bool(const std::wstring& val, bool* dst) {
    bool b = false;
    if (parse_bool(val, &b)) *dst = b;
}

void ini_judge(IniCtx& c, const std::wstring& val) {
    const std::wstring lv = lower(val);
    if (lv == L"normal") c.s.judge_mode = 0;
    else if (lv == L"easy") c.s.judge_mode = 1;
}

void ini_note_speed(IniCtx& c, const std::wstring& val) {
    // 秒（十进制文本，如 2.4）；严格解析后夹取到 0.1–5.0 秒（十分之一秒整数），非法保留默认
    double sec = 0.0;
    if (parse_double_strict(val, &sec)) {
        // 先夹到 0.1–5.0 秒再取整，避免超大有限值（如 1e300）llround 溢出（UB）
        const double clamped = std::max(0.1, std::min(5.0, sec));
        const int tenths = (int)std::llround(clamped * 10.0);
        c.s.note_speed = clamp_note_speed(tenths);
    }
}

void ini_lane_keys(IniCtx& c, const std::wstring& val) {
    const std::vector<std::wstring> toks = split_comma(val);
    if ((int)toks.size() != keys::LaneCount) return;
    int tmp[keys::LaneCount] = {};
    for (int i = 0; i < keys::LaneCount; ++i) {
        tmp[i] = key_from_token(toks[(size_t)i]);
        if (!tmp[i] || !key_supported(tmp[i])) return;
    }
    for (int i = 0; i < keys::LaneCount; ++i) c.kb.lane[i] = tmp[i];
}

void ini_group_keys(IniCtx& c, int g, const std::wstring& val) {
    // 键组：2K F 轨 / 2K J 轨各 1..4 键，1K 1..8 键；逗号分隔的受支持按键，组内不可重复
    c.h_seen[g] = true;
    c.h_ok[g] = false;
    const std::vector<std::wstring> toks = split_comma(val);
    if (toks.empty() || toks.size() > (size_t)keys::MaxGroupKeys) return;
    int tmp[keys::MaxGroupKeys] = {};
    int cnt = 0;
    for (const std::wstring& tok : toks) {
        const int k = key_from_token(tok);
        if (!k || !key_supported(k)) return;
        for (int j = 0; j < cnt; ++j)
            if (tmp[j] == k) return;
        tmp[cnt++] = k;
    }
    if (cnt < 1) return;
    for (int j = 0; j < cnt; ++j) c.h_keys[g][j] = tmp[j];
    c.h_count[g] = cnt;
    c.h_ok[g] = true;
}

void ini_brick_key(IniCtx& c, int bi, const std::wstring& val) {
    c.b_seen[bi] = true;
    const int v = key_from_token(val);
    if (v && key_supported_brick(v)) {
        c.b_val[bi] = v;
        c.b_ok[bi] = true;
    } else {
        c.b_ok[bi] = false;
    }
}

void ini_stage_key(IniCtx& c, int si, const std::wstring& val) {
    c.st_seen[si] = true;
    const int v = key_from_token(val);
    if (v && key_supported(v)) {
        c.st_val[si] = v;
        c.st_ok[si] = true;
    } else {
        c.st_ok[si] = false;
    }
}

void ini_defense_key(IniCtx& c, int di, const std::wstring& val) {
    c.df_seen[di] = true;
    const int v = key_from_token(val);
    if (v && key_supported(v)) {
        c.df_val[di] = v;
        c.df_ok[di] = true;
    } else {
        c.df_ok[di] = false;
    }
}

void ini_action_key(IniCtx& c, int KeyBindings::* field, const std::wstring& val) {
    const int v = key_from_token(val);
    if (v && key_supported(v)) c.kb.*field = v;
}

using IniFn = void (*)(IniCtx&, const std::wstring&);
struct IniField {
    const wchar_t* section;
    const wchar_t* key;
    IniFn fn = nullptr;                           // 非空：调用处理函数
    bool SettingsState::* bool_member = nullptr;  // 非空（fn 为空时）：布尔字段直接写入
};

const IniField kIniFields[] = {
    // [play]
    {L"play", L"judge", &ini_judge},
    {L"play", L"note_speed", &ini_note_speed},
    {L"play", L"fps_limit", [](IniCtx& c, const std::wstring& v) {
         int n = 0;
         if (parse_int_strict(v, &n)) c.s.fps_limit = clamp_fps_limit(n);
     }},
    {L"play", L"judge_rect", nullptr, &SettingsState::show_judge_rect},
    {L"play", L"brick_mouse", nullptr, &SettingsState::brick_mouse},
    {L"play", L"defense_mouse", nullptr, &SettingsState::defense_mouse},
    {L"play", L"hud", nullptr, &SettingsState::show_hud},
    {L"play", L"panel", nullptr, &SettingsState::show_panel},
    {L"play", L"click_through", nullptr, &SettingsState::click_through},
    {L"play", L"auto_calibrate", nullptr, &SettingsState::auto_calibrate},
    {L"play", L"fold_keys", [](IniCtx& c, const std::wstring& v) {
         int foldN = 0;
         if (parse_int_strict(v, &foldN) && foldN >= 1 && foldN <= keys::LaneCount)
             c.s.fold_keys = foldN;
     }},
    // 功能开关（闸一），与 [autoplay] 留痕分开存储；是否注入仍由 consent_valid 决定
    {L"play", L"auto_play", nullptr, &SettingsState::auto_play},

    // [timing]
    {L"timing", L"visual_offset_ms", [](IniCtx& c, const std::wstring& v) {
         int ms = 0;
         if (parse_int_strict(v, &ms)) c.s.visual_offset_ms = clamp_ms(ms);
     }},
    {L"timing", L"judge_offset_ms", [](IniCtx& c, const std::wstring& v) {
         int ms = 0;
         if (parse_int_strict(v, &ms)) c.s.judge_offset_ms = clamp_ms(ms);
     }},

    // [keys]
    {L"keys", L"lane", &ini_lane_keys},
    {L"keys", L"horiz_f", [](IniCtx& c, const std::wstring& v) {
         ini_group_keys(c, keys::Group2KF, v);
     }},
    {L"keys", L"horiz_j", [](IniCtx& c, const std::wstring& v) {
         ini_group_keys(c, keys::Group2KJ, v);
     }},
    {L"keys", L"one", [](IniCtx& c, const std::wstring& v) {
         ini_group_keys(c, keys::Group1K, v);
     }},
    {L"keys", L"brick_left", [](IniCtx& c, const std::wstring& v) {
         ini_brick_key(c, keys::BrickLeft, v);
     }},
    {L"keys", L"brick_right", [](IniCtx& c, const std::wstring& v) {
         ini_brick_key(c, keys::BrickRight, v);
     }},
    {L"keys", L"brick_boost", [](IniCtx& c, const std::wstring& v) {
         ini_brick_key(c, keys::BrickBoost, v);
     }},
    {L"keys", L"stage_left", [](IniCtx& c, const std::wstring& v) {
         ini_stage_key(c, keys::StageLeft, v);
     }},
    {L"keys", L"stage_up", [](IniCtx& c, const std::wstring& v) {
         ini_stage_key(c, keys::StageUp, v);
     }},
    {L"keys", L"stage_right", [](IniCtx& c, const std::wstring& v) {
         ini_stage_key(c, keys::StageRight, v);
     }},
    {L"keys", L"defense_up", [](IniCtx& c, const std::wstring& v) {
         ini_defense_key(c, keys::DefenseUp, v);
     }},
    {L"keys", L"defense_down", [](IniCtx& c, const std::wstring& v) {
         ini_defense_key(c, keys::DefenseDown, v);
     }},
    {L"keys", L"defense_left", [](IniCtx& c, const std::wstring& v) {
         ini_defense_key(c, keys::DefenseLeft, v);
     }},
    {L"keys", L"defense_right", [](IniCtx& c, const std::wstring& v) {
         ini_defense_key(c, keys::DefenseRight, v);
     }},
    {L"keys", L"play_pause", [](IniCtx& c, const std::wstring& v) {
         const int k = key_from_token(v);
         if (k && key_supported(k)) {
             c.kb.play_pause = k;
             c.pp_explicit = true;
         }
     }},
    {L"keys", L"restart", [](IniCtx& c, const std::wstring& v) {
         // restart 是上一版 ini 的旧名（那个键当时是「重新开始」即现在的播放 / 暂停），
         // 先暂存，读完整个 [keys] 再应用（若与新版 restart_song 同键则忽略，避免碰撞）。
         const int k = key_from_token(v);
         if (k && key_supported(k)) {
             c.legacy_restart_vk = k;
             c.legacy_restart_seen = true;
         }
     }},
    {L"keys", L"restart_song", [](IniCtx& c, const std::wstring& v) {
         ini_action_key(c, &KeyBindings::restart, v);
     }},
    {L"keys", L"realign", [](IniCtx& c, const std::wstring& v) {
         ini_action_key(c, &KeyBindings::realign, v);
     }},
    {L"keys", L"manual_align", [](IniCtx& c, const std::wstring& v) {
         ini_action_key(c, &KeyBindings::manual_align, v);
     }},
    {L"keys", L"exit", [](IniCtx& c, const std::wstring& v) {
         ini_action_key(c, &KeyBindings::exit, v);
     }},

    // [align] 数值项严格解析：非法值不置 have_*，整组校验时按坏档处理（保留原对齐档案）
    {L"align", L"manual", [](IniCtx& c, const std::wstring& v) {
         ini_set_bool(v, &c.ma_flag);
     }},
    {L"align", L"client_w", [](IniCtx& c, const std::wstring& v) {
         int w = 0;
         if (parse_int_strict(v, &w)) c.ma_w = w;
     }},
    {L"align", L"client_h", [](IniCtx& c, const std::wstring& v) {
         int h = 0;
         if (parse_int_strict(v, &h)) c.ma_h = h;
     }},
    {L"align", L"cx0", [](IniCtx& c, const std::wstring& v) {
         double x = 0.0;
         if (parse_double_strict(v, &x)) {
             c.ma_cx0 = (float)x;
             c.ma_have_cx0 = true;
         }
     }},
    {L"align", L"cy", [](IniCtx& c, const std::wstring& v) {
         double y = 0.0;
         if (parse_double_strict(v, &y)) {
             c.ma_cy = (float)y;
             c.ma_have_cy = true;
         }
     }},
    {L"align", L"spacing", [](IniCtx& c, const std::wstring& v) {
         double sp = 0.0;
         if (parse_double_strict(v, &sp)) {
             c.ma_spacing = (float)sp;
             c.ma_have_sp = true;
         }
     }},
    {L"align", L"key_r", [](IniCtx& c, const std::wstring& v) {
         double r = 0.0;
         if (parse_double_strict(v, &r)) {
             c.ma_key_r = (float)r;
             c.ma_have_r = true;
         }
     }},

    // [autoplay]：授权留痕。四项都读到才可能是有效授权，最终由 consent_valid 校验。
    // 字段映射固定为：ack（true/false）↔ 内存 AutoPlayConsent::granted（撤销后写 ack=false
    // 并清空 date / version / doc_hash，见下文 save_settings_ini 的 [autoplay] 段）；
    // date / version / doc_hash 分别对应授权日期、版本与风险告知书哈希，语义同名字段。
    {L"autoplay", L"ack", [](IniCtx& c, const std::wstring& v) {
         ini_set_bool(v, &c.s.consent.granted);
     }},
    {L"autoplay", L"date", [](IniCtx& c, const std::wstring& v) { c.s.consent.date = v; }},
    {L"autoplay", L"version", [](IniCtx& c, const std::wstring& v) { c.s.consent.version = v; }},
    {L"autoplay", L"doc_hash", [](IniCtx& c, const std::wstring& v) { c.s.consent.doc_hash = v; }},
};

// [target.<n>] 编号段的字段表（动态节名，单独按前缀处理）
struct TargetField {
    const wchar_t* key;
    std::wstring TargetEntry::* member;
};
const TargetField kTargetFields[] = {
    {L"name", &TargetEntry::name},
    {L"exe", &TargetEntry::exe},
    {L"title", &TargetEntry::title},
    {L"cls", &TargetEntry::cls},
};

// 键位项（布谷接盘 / 布谷传说）：任一字段出现即整体校验（未写的取默认值），
// 逐项 key_bind_check 通过才写回 kb；坏档整组保留默认。
template <size_t N, typename GetFn, typename SetFn>
void merge_flat_keys(KeyBindings& kb, const bool (&seen)[N], const bool (&ok_in)[N],
                     const int (&val)[N], BindKind kind, GetFn get, SetFn set) {
    bool any = false;
    for (size_t i = 0; i < N; ++i) any = any || seen[i];
    if (!any) return;
    const KeyBindings def;
    KeyBindings probe = kb;
    bool ok = true;
    for (size_t i = 0; i < N; ++i) {
        if (seen[i]) {
            if (!ok_in[i]) { ok = false; break; }
            set(probe, (int)i, val[i]);
        } else {
            set(probe, (int)i, get(def, (int)i));
        }
    }
    for (size_t i = 0; i < N && ok; ++i) {
        BindTarget t;
        t.kind = kind;
        t.index = (int)i;
        ok = key_bind_check(probe, t, get(probe, (int)i)).code == BindCheck::Code::Ok;
    }
    if (ok) kb = probe;
}

// 键组（2K F / J 轨各 1..4 键，1K 1..8 键）：只写其中一组时其余用默认值；整体校验
// （每组 1..上限、组内不重复、两组 2K 之间不重复、1K 与 2K 可重叠、不与动作键冲突）
// 通过才写入，任一坏档三组都保留默认，避免半截覆盖。
void merge_group_keys(KeyBindings& kb, const bool (&seen)[keys::GroupCount],
                      const bool (&ok_in)[keys::GroupCount],
                      const int (&val)[keys::GroupCount][keys::MaxGroupKeys],
                      const int (&count)[keys::GroupCount]) {
    bool any = false;
    for (int g = 0; g < keys::GroupCount; ++g) any = any || seen[g];
    if (!any) return;
    const KeyBindings def;
    KeyBindings probe = kb;   // 候选稿：整体校验通过才写回 kb
    bool ok = true;
    for (int g = 0; g < keys::GroupCount; ++g) {
        const int maxK = probe.group_max_keys(g);
        for (int j = 0; j < maxK; ++j) probe.group_set(g, j, 0);
        if (seen[g]) {
            if (!ok_in[g] || count[g] < 1 || count[g] > maxK) { ok = false; break; }
            for (int j = 0; j < count[g]; ++j) probe.group_set(g, j, val[g][j]);
        } else {
            const int n = def.group_count(g);
            for (int j = 0; j < n; ++j) probe.group_set(g, j, def.group_key(g, j));
        }
    }
    // 与设置页改绑共用同一套冲突规则（组内不重复、2K 两组互斥、1K 与 2K 可重叠、不占动作键）
    for (int g = 0; g < keys::GroupCount && ok; ++g) {
        const int n = probe.group_count(g);
        if (n < 1 || n > probe.group_max_keys(g)) { ok = false; break; }
        for (int j = 0; j < n && ok; ++j) {
            BindTarget t;
            t.kind = BindKind::Group;
            t.index = g;
            t.slot = j;
            ok = key_bind_check(probe, t, probe.group_key(g, j)).code == BindCheck::Code::Ok;
        }
    }
    if (ok) kb = probe;
}

} // namespace

std::wstring default_settings_path() {
    const std::wstring p = xg::module_path();
    const size_t pos = p.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return L"settings.ini";   // 取不到模块路径：退回当前目录
    return p.substr(0, pos) + L"\\settings.ini";
}

bool load_settings_ini(const std::wstring& path, SettingsState& s, KeyBindings& kb,
                       ManualAlign& ma) {
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return false;
    std::string text;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (text.size() + n > kMaxSettingsBytes) {
            fclose(f);
            return false;   // 异常大的文件：不读入，调用方保留默认设置
        }
        text.append(buf, n);
    }
    fclose(f);

    // [align] 先收集到临时变量，文件读完时整组校验通过才覆盖 ma，半截/坏档不生效。
    bool   ma_flag = false;
    int    ma_w = 0, ma_h = 0;
    float  ma_cx0 = 0.0f, ma_cy = 0.0f, ma_spacing = 0.0f, ma_key_r = 0.0f;
    bool   ma_have_cx0 = false, ma_have_cy = false, ma_have_sp = false, ma_have_r = false;

    // [target.N] 先收集到临时 map（按编号排序），读完再整体覆盖 s.targets。
    std::vector<std::pair<int, TargetEntry>> target_tmp;

    // [keys] horiz_f / horiz_j / one：先收集，读完整组校验后再采用（坏档保留默认）。
    bool h_seen[keys::GroupCount] = {false, false, false};
    bool h_ok[keys::GroupCount] = {false, false, false};
    int  h_keys[keys::GroupCount][keys::MaxGroupKeys] = {};
    int  h_count[keys::GroupCount] = {0, 0, 0};
    // [keys] brick_left / brick_right / brick_boost：布谷接盘三键，先收集再整体校验
    bool b_seen[keys::BrickKeyCount] = {false, false, false};
    int  b_val[keys::BrickKeyCount] = {0, 0, 0};
    bool b_ok[keys::BrickKeyCount] = {false, false, false};
    // [keys] stage_left / stage_up / stage_right：布谷传说三键（左 / 上 / 右），先收集再整体校验
    bool st_seen[keys::StageKeyCount] = {false, false, false};
    int  st_val[keys::StageKeyCount] = {0, 0, 0};
    bool st_ok[keys::StageKeyCount] = {false, false, false};
    // [keys] defense_up / down / left / right：布谷御环方向键（W / S / A / D），先收集再整体校验
    bool df_seen[keys::DefenseKeyCount] = {false, false, false, false};
    int  df_val[keys::DefenseKeyCount] = {0, 0, 0, 0};
    bool df_ok[keys::DefenseKeyCount] = {false, false, false, false};
    // 旧版 restart 字段（现 play/pause）先暂存，读完整个 [keys] 再与最终 restart_song 比较，
    // 避免结果依赖文件里 restart 与 restart_song 的行顺序。
    bool pp_explicit = false;
    bool legacy_restart_seen = false;
    int  legacy_restart_vk = 0;

    IniCtx ctx{ s, kb, target_tmp, ma_flag, ma_w, ma_h, ma_cx0, ma_cy, ma_spacing, ma_key_r,
                ma_have_cx0, ma_have_cy, ma_have_sp, ma_have_r,
                h_seen, h_ok, h_keys, h_count, b_seen, b_val, b_ok,
                st_seen, st_val, st_ok, df_seen, df_val, df_ok, pp_explicit,
                legacy_restart_seen, legacy_restart_vk };

    std::wstring section;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        std::string line = text.substr(pos, eol - pos);
        pos = eol + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::wstring w = trim(xg::from_u8(line));
        if (w.empty() || w[0] == L';' || w[0] == L'#') continue;
        if (w.front() == L'[' && w.back() == L']') {
            section = lower(trim(w.substr(1, w.size() - 2)));
            continue;
        }
        const size_t eq = w.find(L'=');
        if (eq == std::wstring::npos) continue;      // 不是 key=value：跳过这一行
        const std::wstring key = lower(trim(w.substr(0, eq)));
        const std::wstring val = trim(w.substr(eq + 1));

        // [target.<n>]：编号段，逐项收集到 target_tmp（整组在文件末尾覆盖）
        if (section.compare(0, 7, L"target.") == 0) {
            int idx = 0;
            if (!parse_int_strict(section.substr(7), &idx) || idx <= 0)
                continue;                        // 编号须为严格正十进制整数（[target.1abc] 忽略）
            TargetEntry* dst = nullptr;
            for (auto& kv : target_tmp)
                if (kv.first == idx) { dst = &kv.second; break; }
            if (!dst) {
                target_tmp.push_back({idx, TargetEntry{}});
                dst = &target_tmp.back().second;
            }
            for (const TargetField& tf : kTargetFields)
                if (key == tf.key) {
                    dst->*tf.member = val;
                    break;
                }
            continue;
        }

        // 其余节按字段表分派；未知节 / 未知键忽略（保留默认值）
        for (const IniField& field : kIniFields) {
            if (section != field.section || key != field.key) continue;
            if (field.fn) field.fn(ctx, val);
            else if (field.bool_member) ini_set_bool(val, &(ctx.s.*(field.bool_member)));
            break;
        }
    }
    // 旧版 restart 字段按播放 / 暂停兼容：显式 play_pause 优先，其余以最终 restart_song 为准。
    if (!pp_explicit && legacy_restart_seen && legacy_restart_vk != kb.restart)
        kb.play_pause = legacy_restart_vk;
    // 键位三组（键组 / 布谷接盘三键 / 布谷传说三键）：由 merge_* 统一收集、校验、写回
    merge_group_keys(kb, h_seen, h_ok, h_keys, h_count);
    merge_flat_keys(kb, b_seen, b_ok, b_val, BindKind::Brick,
                    [](const KeyBindings& k, int i) { return k.brick_get(i); },
                    [](KeyBindings& k, int i, int v) { k.brick_set(i, v); });
    merge_flat_keys(kb, st_seen, st_ok, st_val, BindKind::Stage,
                    [](const KeyBindings& k, int i) { return k.stage_get(i); },
                    [](KeyBindings& k, int i, int v) { k.stage_set(i, v); });
    merge_flat_keys(kb, df_seen, df_ok, df_val, BindKind::Defense,
                    [](const KeyBindings& k, int i) { return k.defense_get(i); },
                    [](KeyBindings& k, int i, int v) { k.defense_set(i, v); });
    if (ma_flag && ma_have_cx0 && ma_have_cy && ma_have_sp && ma_have_r) {
        ManualAlign tmp;
        tmp.valid = true;
        tmp.client_w = ma_w;
        tmp.client_h = ma_h;
        tmp.cx0 = ma_cx0;
        tmp.cy = ma_cy;
        tmp.spacing = ma_spacing;
        tmp.key_r = ma_key_r;
        if (manual_align_valid(tmp)) ma = tmp;
    }
    // 目标列表：按编号排序，只收有效项（三者全空 = 半截坏档，忽略）。
    // 目标窗口只能绑定一个：旧配置里若残留多条，保留编号最大的那条（最后一次绑定）。
    if (!target_tmp.empty()) {
        std::sort(target_tmp.begin(), target_tmp.end(),
                  [](const std::pair<int, TargetEntry>& a, const std::pair<int, TargetEntry>& b) {
                      return a.first < b.first;
                  });
        std::vector<TargetEntry> loaded;
        for (const auto& kv : target_tmp)
            if (target_entry_valid(kv.second)) loaded.push_back(kv.second);
        s.targets.clear();
        if (!loaded.empty()) s.targets.push_back(loaded.back());
    }
    // 无轨玩法切换为单一开关（布谷接盘 + 布谷御环共用键盘 / 鼠标模式）：兼容旧档里只写了
    // brick_mouse 或 defense_mouse 之一的情况，任一为鼠标则两项统一为鼠标。
    s.brick_mouse = s.defense_mouse = (s.brick_mouse || s.defense_mouse);
    return true;
}

bool save_settings_ini(const std::wstring& path, const SettingsState& s, const KeyBindings& kb,
                       const ManualAlign& ma) {
    const std::wstring tmp = path + L".tmp";
    FILE* f = _wfopen(tmp.c_str(), L"wb");
    if (!f) return false;

    std::string lane;
    for (int i = 0; i < keys::LaneCount; ++i) {
        if (i) lane += ",";
        lane += xg::to_u8(key_token(kb.lane[i]));
    }

    fprintf(f, "; BuguBox settings (auto-generated; hand edits are fine and read on next launch)\r\n");
    fprintf(f, "[play]\r\n");
    fprintf(f, "judge=%s\r\n", s.judge_mode == 1 ? "easy" : "normal");
    fprintf(f, "note_speed=%.1f\r\n", note_speed_seconds(s.note_speed));
    fprintf(f, "fps_limit=%d\r\n", clamp_fps_limit(s.fps_limit));
    fprintf(f, "judge_rect=%s\r\n", s.show_judge_rect ? "true" : "false");
    fprintf(f, "brick_mouse=%s\r\n", s.brick_mouse ? "true" : "false");
    fprintf(f, "defense_mouse=%s\r\n", s.defense_mouse ? "true" : "false");
    fprintf(f, "hud=%s\r\n", s.show_hud ? "true" : "false");
    fprintf(f, "panel=%s\r\n", s.show_panel ? "true" : "false");
    fprintf(f, "click_through=%s\r\n", s.click_through ? "true" : "false");
    fprintf(f, "auto_calibrate=%s\r\n", s.auto_calibrate ? "true" : "false");
    fprintf(f, "auto_play=%s\r\n", s.auto_play ? "true" : "false");
    fprintf(f, "\r\n[timing]\r\n");
    fprintf(f, "visual_offset_ms=%d\r\n", s.visual_offset_ms);
    fprintf(f, "judge_offset_ms=%d\r\n", s.judge_offset_ms);
    fprintf(f, "\r\n[keys]\r\n");
    fprintf(f, "lane=%s\r\n", lane.c_str());
    for (int g = 0; g < keys::GroupCount; ++g) {
        std::string hg;
        const int n = kb.group_count(g);
        for (int j = 0; j < n; ++j) {
            if (j) hg += ",";
            hg += xg::to_u8(key_token(kb.group_key(g, j)));
        }
        fprintf(f, "%s=%s\r\n",
                g == keys::Group2KF ? "horiz_f" : (g == keys::Group2KJ ? "horiz_j" : "one"),
                hg.c_str());
    }
    fprintf(f, "brick_left=%s\r\n", xg::to_u8(key_token(kb.brick_get(keys::BrickLeft))).c_str());
    fprintf(f, "brick_right=%s\r\n", xg::to_u8(key_token(kb.brick_get(keys::BrickRight))).c_str());
    fprintf(f, "brick_boost=%s\r\n", xg::to_u8(key_token(kb.brick_get(keys::BrickBoost))).c_str());
    fprintf(f, "stage_left=%s\r\n", xg::to_u8(key_token(kb.stage_get(keys::StageLeft))).c_str());
    fprintf(f, "stage_up=%s\r\n", xg::to_u8(key_token(kb.stage_get(keys::StageUp))).c_str());
    fprintf(f, "stage_right=%s\r\n", xg::to_u8(key_token(kb.stage_get(keys::StageRight))).c_str());
    fprintf(f, "defense_up=%s\r\n", xg::to_u8(key_token(kb.defense_get(keys::DefenseUp))).c_str());
    fprintf(f, "defense_down=%s\r\n", xg::to_u8(key_token(kb.defense_get(keys::DefenseDown))).c_str());
    fprintf(f, "defense_left=%s\r\n", xg::to_u8(key_token(kb.defense_get(keys::DefenseLeft))).c_str());
    fprintf(f, "defense_right=%s\r\n", xg::to_u8(key_token(kb.defense_get(keys::DefenseRight))).c_str());
    fprintf(f, "play_pause=%s\r\n", xg::to_u8(key_token(kb.play_pause)).c_str());
    fprintf(f, "restart_song=%s\r\n", xg::to_u8(key_token(kb.restart)).c_str());
    fprintf(f, "realign=%s\r\n", xg::to_u8(key_token(kb.realign)).c_str());
    fprintf(f, "manual_align=%s\r\n", xg::to_u8(key_token(kb.manual_align)).c_str());
    fprintf(f, "exit=%s\r\n", xg::to_u8(key_token(kb.exit)).c_str());
    fprintf(f, "\r\n[align]\r\n");
    fprintf(f, "manual=%s\r\n", ma.valid ? "true" : "false");
    if (ma.valid) {
        fprintf(f, "client_w=%d\r\n", ma.client_w);
        fprintf(f, "client_h=%d\r\n", ma.client_h);
        fprintf(f, "cx0=%.2f\r\n", ma.cx0);
        fprintf(f, "cy=%.2f\r\n", ma.cy);
        fprintf(f, "spacing=%.2f\r\n", ma.spacing);
        fprintf(f, "key_r=%.2f\r\n", ma.key_r);
    }
    // 目标窗口只绑定一个：跳过无效项（exe/title/cls 全空），多条时只写最后一条有效项。
    const TargetEntry* one_target = nullptr;
    for (const TargetEntry& t : s.targets)
        if (target_entry_valid(t)) one_target = &t;
    if (one_target) {
        fprintf(f, "\r\n[target.1]\r\n");
        fprintf(f, "name=%s\r\n", ini_value(one_target->name).c_str());
        fprintf(f, "exe=%s\r\n", ini_value(one_target->exe).c_str());
        fprintf(f, "title=%s\r\n", ini_value(one_target->title).c_str());
        fprintf(f, "cls=%s\r\n", ini_value(one_target->cls).c_str());
    }
    // 自动弹奏授权留痕 [autoplay]：撤销后 granted=false，只写 ack=false 并清空其它项。
    fprintf(f, "\r\n[autoplay]\r\n");
    fprintf(f, "ack=%s\r\n", s.consent.granted ? "true" : "false");
    if (s.consent.granted) {
        fprintf(f, "date=%s\r\n", ini_value(s.consent.date).c_str());
        fprintf(f, "version=%s\r\n", ini_value(s.consent.version).c_str());
        fprintf(f, "doc_hash=%s\r\n", ini_value(s.consent.doc_hash).c_str());
    }

    const bool ok = fflush(f) == 0 && !ferror(f);
    fclose(f);
    if (!ok) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

} // namespace studio

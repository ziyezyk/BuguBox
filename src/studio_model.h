// studio_model.h —— 主界面（Studio）状态与数据层
//
// 这一层不依赖 Win32 / GDI+，只描述"界面要展示什么、操作后状态怎么变"：
// 曲库来自 charts 目录的真实 .xbgd 扫描，收藏 / 评分 / 设置各自同步落盘。
#pragma once

#include <algorithm>
#include <string>
#include <vector>

#include "score.h"
#include "auto_play_notice.h"
#include "chart_rating.h"

namespace studio {

enum class Page { Library, Editor, Settings };
enum class Filter { All, Folded, Favorite }; // Folded = 多键折叠谱（fold_keys 1..6）；Favorite = 收藏页
enum class SettingsTab { Gameplay, Keys, Sponsor, Target, Advanced };
constexpr int kSettingsTabCount = 5;
constexpr int kJudgeModeCount = 2;   // 0 普通 / 1 简单（与播放层 JudgeWindow 表同序）

// 音符流速：以秒为单位的音符下落时长（从进场顶端落到判定点），内部用十分之一秒
// 整数保存，保证精度恰好到小数点后一位（0.1–5.0 秒，默认 1.0 秒）。
// 数值越大下落越慢、音符纵向间距越大；只改下落视觉，不影响判定时刻与曲速。
constexpr int kNoteSpeedMin = 1;        // 0.1 秒
constexpr int kNoteSpeedMax = 50;       // 5.0 秒
constexpr int kNoteSpeedDefault = 10;   // 1.0 秒
inline int clamp_note_speed(int tenths) {
    return tenths < kNoteSpeedMin ? kNoteSpeedMin
         : (tenths > kNoteSpeedMax ? kNoteSpeedMax : tenths);
}
inline double note_speed_travel_ms(int tenths) {
    return (double)clamp_note_speed(tenths) * 100.0;
}
inline double note_speed_seconds(int tenths) {
    return (double)clamp_note_speed(tenths) / 10.0;
}

// 渲染帧率上限（设置 → 目标窗口与对齐「帧率上限」）：30–240，步长 10，默认 120。
// 只限制渲染帧率；实际显示不会超过显示器刷新率（高刷屏选与刷新率一致更稳）。
constexpr int kFpsLimitMin = 30;
constexpr int kFpsLimitMax = 240;
constexpr int kFpsLimitStep = 10;
constexpr int kFpsLimitDefault = 120;
inline int clamp_fps_limit(int v) {
    if (v < kFpsLimitMin) v = kFpsLimitMin;
    if (v > kFpsLimitMax) v = kFpsLimitMax;
    v = ((v + kFpsLimitStep / 2) / kFpsLimitStep) * kFpsLimitStep;   // 对齐到步长整数倍
    if (v < kFpsLimitMin) v = kFpsLimitMin;
    if (v > kFpsLimitMax) v = kFpsLimitMax;
    return v;
}

// 玩家输入（秒，最多一位小数，范围 0.1–5.0）→ 十分之一秒整数；非法返回 -1。
// 例："2.4"→24、"5"→50、".5"→5、"2."→20、"0.001"→-1、"5.1"→-1、"0"→-1、"abc"→-1。
inline int parse_note_speed_seconds(const std::wstring& text) {
    size_t a = 0, b = text.size();
    auto is_space = [](wchar_t c) { return c == L' ' || c == L'\t' || c == 0x3000; };
    while (a < b && is_space(text[a])) ++a;
    while (b > a && is_space(text[b - 1])) --b;
    if (a >= b) return -1;
    int int_part = 0, int_digits = 0, frac_digit = 0, frac_digits = 0;
    bool dot = false;
    for (size_t i = a; i < b; ++i) {
        const wchar_t ch = text[i];
        if (ch == L'.') {
            if (dot) return -1;
            dot = true;
        } else if (ch >= L'0' && ch <= L'9') {
            if (dot) {
                if (++frac_digits > 1) return -1;   // 只允许小数点后一位
                frac_digit = (int)(ch - L'0');
            } else {
                if (++int_digits > 2) return -1;    // 最大 5.0，整数部分最多两位
                int_part = int_part * 10 + (int)(ch - L'0');
            }
        } else {
            return -1;
        }
    }
    if (int_digits == 0 && frac_digits == 0) return -1;
    const int tenths = int_part * 10 + frac_digit;
    if (tenths < kNoteSpeedMin || tenths > kNoteSpeedMax) return -1;
    return tenths;
}

// 行内输入逐字过滤用的形状约束：只允许数字 / 一个小数点，最多两位整数 + 一位小数，总长 ≤4。
inline bool note_speed_input_shape_ok(const std::wstring& s) {
    if (s.size() > 4) return false;
    bool dot = false;
    int int_digits = 0, frac_digits = 0;
    for (wchar_t ch : s) {
        if (ch == L'.') {
            if (dot) return false;
            dot = true;
        } else if (ch >= L'0' && ch <= L'9') {
            if (dot) {
                if (++frac_digits > 1) return false;
            } else {
                if (++int_digits > 2) return false;
            }
        } else {
            return false;
        }
    }
    return true;
}

// 编辑页事件表的占位行，字段与事件模型一致：
// 键（lane）/ 起始 / 按下 / 到下一音的间隔。
struct PreviewNote {
    int lane   = 0;      // 0..6 → 1..7 / A S D F J K L
    int at_ms  = 0;      // 起始 ms
    int hold_ms = 200;   // 按下 ms
    int gap_ms = 240;    // 间隔 ms
};

// 谱面库条目（由 charts 目录里的 .xbgd 解析而来；草稿为尚未保存的空白谱面）
struct ChartSummary {
    std::wstring id;
    std::wstring title;
    std::wstring source;
    std::wstring description;
    int  bpm         = 120;
    int  duration_sec = 0;   // ceil((lead + 最后一个音结束) / 1s)
    int  note_count  = 0;
    int  fold_keys   = 7;     // 7 = 普通谱；1..6 = 多键折叠谱
    bool fold_horizontal = false;  // 仅 fold_keys==2：布谷快跑（左侧两键竖排、音符横向滚动）
    bool fold_stage      = false;  // 仅 fold_keys==3：布谷传说（三向来音 + 盾牌，view 0/1/2 = 左/上/右）
    bool fold_defense    = false;  // 仅 fold_keys==4：布谷御环（fold_style: defense，x 为圆周角度 0..1000）
    bool play_brick  = false;      // 布谷接盘（play: brick，独立玩法；与折叠谱互斥，fold_keys 保持 7）
    bool builtin     = false;
    bool favorite    = false;   // 已收藏（持久化到程序目录 favorites.txt，普通谱与折叠谱均可）
    chart_rating::Grade rating = chart_rating::Grade::None;   // 最佳评分（ratings.txt，按文件主干记）
    bool draft       = false;   // 新建的未保存草稿：chart_file 为空
    std::wstring chart_file;    // 相对程序目录的 .xbgd；空 = 草稿（不可跟弹）
    int  accent      = 0;       // 缩略图/强调色索引（7 轨配色）
    std::vector<std::wstring> tags;
    std::vector<PreviewNote> preview_notes;
    // 外部 JSON 谱面自带的标注（来自生成谱面的注释；MIDI / 普通 .xbgd 为空，界面不显示）
    std::wstring subtitle;      // 歌曲出处（JSON subtitle）
    std::wstring author;        // 谱面创作者昵称（JSON author）
    std::wstring instrument;    // 乐器原始值 recorder / guitar（空 = 未标注）
    std::wstring notes_text;    // 改编说明（JSON notes，已折成单行）
    int  difficulty  = 0;       // 0 = 未标注；1..5 难度（0..5 均可由编辑页设置；详情卡五颗星点亮数 = 难度）
    bool midi_import = false;   // MIDI 导入（头部含 midi: 或来源为 .mid/.midi）：详情卡提示无有效元信息
};

// 元信息展示名：乐器（recorder→竖笛、guitar→吉他，其他原样）；难度（1 入门 / 2 进阶 / 3 挑战，4/5 无文字档名）
std::wstring instrument_label(const std::wstring& raw);
std::wstring difficulty_label(int difficulty);

// 读取并解析单个 .xbgd（不写入曲库），同时给出库摘要（含 JSON 注释里的标注）；
// 供设置-高级的格式转换读取谱面与元信息。失败返回 false 并填 err。
bool load_chart_with_summary(const std::wstring& abs_path, xg::Chart& chart, ChartSummary& summary,
                             std::wstring& err);

// 编谱器的一次可撤销操作（差分，不存全量快照；Load/SetMeta 存操作前后的整谱）
struct EditorEdit {
    enum Kind { Insert, Remove, SetHold, SetAt, ShiftTail, SetMeta, SetTitle, SetInstrument, SetDifficulty, SetX, Load } kind = Insert;
    int x_head_before = -1, x_head_after = -1;   // SetX：改动前后的 x 头
    int x_tail_before = -1, x_tail_after = -1;   // SetX：改动前后的 x 尾
    size_t   idx = 0;
    xg::Note note{};          // Insert/Remove：被插/删的音；SetHold/SetAt：改动前的值在此
    int64_t  hold_after = 0;  // SetHold：改动后的按下时长（微秒）
    int64_t  at_after = 0;    // SetAt：改动后的起始时刻（微秒）
    int64_t  delta = 0;       // Insert：尾部平移量；ShiftTail：从 idx 起整体平移量（微秒）
    double   bpm_after = 0;   // SetMeta：改动后的 BPM
    int      step_after = 0;  // SetMeta：改动后的步进（4/8/16/32）
    double   bpm_before = 0;  // SetMeta：改动前的 BPM
    int      step_before = 0; // SetMeta：改动前的步进
    std::wstring title_before, title_after;  // SetTitle：改动前后的标题
    xg::Instrument instrument_before = xg::Instrument::Recorder;  // SetInstrument：改动前后的音色
    xg::Instrument instrument_after = xg::Instrument::Recorder;
    int      difficulty_before = -1;  // SetDifficulty：改动前后的难度（-1 未设置；0..5）
    int      difficulty_after = -1;
    xg::Chart before, after;  // Load：量化 / 还原 / 按键记录；SetMeta：改 BPM 缩放前后整谱
    // SetMeta 改 BPM 时 imported_raw_ 的前后快照（仅 bpm 变化时携带）
    std::vector<xg::Note> raw_before, raw_after;
    bool     has_raw_before = false, has_raw_after = false;
    int      raw_step_before = 8, raw_step_after = 8;            // 快照对应的步进
    bool     raw_event_before = false, raw_event_after = false;  // 快照对应的写法（网格 / 事件）
    bool     scale_meta = false;  // true = SetMeta 携带整谱/原始快照，走整谱还原
};

// 一个目标窗口配置（settings.ini [target.N]）。
// exe 精确匹配优先（不区分大小写），title 只作兜底（包含匹配），cls 再兜底。
struct TargetEntry {
    std::wstring name;   // 显示名（可空 = 用 exe）
    std::wstring exe;    // 进程 exe 文件名，如 target.exe
    std::wstring title;  // 窗口标题片段（兜底）
    std::wstring cls;    // 窗口类名（最后兜底，如 UnityWndClass）
};
inline bool target_entry_valid(const TargetEntry& t) {
    return !t.exe.empty() || !t.title.empty() || !t.cls.empty();
}

// 设置页“选择窗口”列表里的一项（纯数据；HWND 由外壳持有，用 slot 索引回指）。
struct WindowPickItem {
    int  slot = 0;             // 外壳枚举列表里的下标
    std::wstring title, cls, exe;
    int  w = 0, h = 0;
    bool foreground = false;
    bool selected = false;
};

// “立即重新对齐”抓屏实测的结果（纯数据）。
struct MeasureResult {
    bool  done = false;        // 是否已完成一次实测（成功或失败）
    bool  ok = false;          // 是否成功识别到键帽
    std::wstring message;      // 成功摘要 / 失败原因
    std::wstring title;        // 命中的窗口标题
    std::wstring cls;          // 命中的窗口类名（exe 取不到时的识别/展示兜底）
    bool  by_config = false;   // 是否由目标列表命中（否则自动识别兜底）
    int   client_w = 0, client_h = 0;
    float cx0 = 0.0f, cy = 0.0f, spacing = 0.0f, key_r = 0.0f;
};

struct SettingsState {
    int  judge_mode        = 0;      // 0 普通 / 1 简单 → 跟弹层 --judge=
    int  note_speed        = kNoteSpeedDefault;  // 音符流速（十分之一秒，0.1–5.0 秒）→ --note-speed=
    int  fps_limit         = kFpsLimitDefault;   // 渲染帧率上限（30–240 步长 10）→ --fps-limit=
    int  visual_offset_ms  = 0;      // 只影响音符落点 → --visual-offset=
    int  judge_offset_ms   = 0;      // 只影响判定时刻 → --judge-offset=
    bool show_judge_rect   = false;  // 全局显示判定窗口（各玩法判定矩形，默认关闭；设置 → 高级）→ --judge-rect=1
    // 无轨玩法切换（布谷接盘 + 布谷御环，键盘 / 鼠标二选一）：两项始终同步为同一取值
    bool brick_mouse       = false;  // 布谷接盘：false = 键盘，true = 鼠标移动盘子 → --brick-mouse=1
    bool defense_mouse     = false;  // 布谷御环：false = 键盘（WASD 八方向），true = 鼠标转动盾牌 → --defense-mouse=1
    bool show_hud          = true;   // 演奏 HUD（原 F4）→ --hud=0
    bool show_panel        = true;   // 轨道底板黑底（原 F2）→ --panel=0
    bool click_through     = true;   // 演奏时点击穿透（原 F1）→ --no-click-through
    bool auto_calibrate    = true;   // 自动对齐 → false 时传 --no-align
    bool auto_play         = false;  // 自动弹奏开关；需 consent_valid 才真正注入
    AutoPlayConsent consent;          // 风险告知授权留痕 [autoplay]
    int  fold_keys         = 7;      // 已废弃：折叠改由谱面 fold 头决定；此字段仅为兼容旧 settings.ini 保留
    std::vector<TargetEntry> targets; // 目标窗口（仅保留最后一个有效绑定）[target.N]，不写命令行，跟弹层读 ini
};

// ---------------------------------------------------------------- 键位绑定
//
// 数值与 Win32 虚拟键码一致（字母/数字用大写 ASCII）；模型层不 include windows.h。
// 0..6 = 轨道 1..7 的演奏键；7 播放/暂停；8 重新对齐；9 手动对齐；10 退出跟弹层。
namespace keys {
constexpr int Count       = 12;
constexpr int LaneCount   = 7;
constexpr int PlayPause   = 7;
constexpr int Restart     = 8;     // 暂停 / 待开始 / 曲终时重开本局（默认 F2）
constexpr int Realign     = 9;
constexpr int ManualAlign = 10;    // 识别失败时进入手动兜底（键帽大小/位置/间距）
constexpr int Exit        = 11;
constexpr int HorizLaneCount = 2; // 2K 两条显示轨（0 = F 轨，1 = J 轨），横向 / 竖向 2K 通用
constexpr int HorizMaxKeys   = 4; // 2K 每条显示轨最多绑定 4 个按键（含主键）
constexpr int OneMaxKeys     = 8; // 1K 单轨按键组最多绑定 8 个按键
constexpr int GroupCount     = 3; // 键组总数：0 = 2K F 轨，1 = 2K J 轨，2 = 1K 单轨
constexpr int Group2KF       = 0;
constexpr int Group2KJ       = 1;
constexpr int Group1K        = 2;
constexpr int MaxGroupKeys   = 8; // 键组最大槽位数（= OneMaxKeys）
// 布谷接盘键组：左移 / 右移 / 加速（独立于 2K / 1K 键组，只在布谷接盘玩法中轮询）
constexpr int BrickKeyCount  = 3;
constexpr int BrickLeft      = 0;
constexpr int BrickRight     = 1;
constexpr int BrickBoost     = 2;
// 布谷传说键组：盾牌切到左 / 上 / 右（默认 A / W / D；独立于 2K / 1K 键组，可与 7 轨键重叠）
constexpr int StageKeyCount  = 3;
constexpr int StageLeft      = 0;
constexpr int StageUp        = 1;
constexpr int StageRight     = 2;
// 布谷御环方向键组：上 / 下 / 左 / 右（默认 W / S / A / D；四键组合成 8 方向）
constexpr int DefenseKeyCount = 4;
constexpr int DefenseUp       = 0;
constexpr int DefenseDown     = 1;
constexpr int DefenseLeft     = 2;
constexpr int DefenseRight    = 3;
constexpr int kShift         = 0x10;   // VK_SHIFT（左右 Shift 统一归一化为它）
constexpr int kEsc   = 0x1B;
constexpr int kSpace = 0x20;
constexpr int kLeft  = 0x25, kUp = 0x26, kRight = 0x27, kDown = 0x28;
constexpr int kF1    = 0x70, kF12 = 0x7B;   // F1..F12 = 0x70..0x7B
constexpr int kF2    = kF1 + 1;   // 编辑页：按键记录开关
constexpr int kF5    = kF1 + 4;
constexpr int kF6    = kF1 + 5;
constexpr int kF9    = kF1 + 8;
constexpr int kNumpad1 = 0x61, kNumpad7 = 0x67;  // 小键盘 1..7（谱面编辑 / 按键记录同样可录入）
// 游戏内固定轨道键（A S D F J K L → 原始音级 0..6）：游戏不能改键。
// 设置页改绑的 lane[] 只是玩家要按的键；向游戏发送/注入时一律用对应的固定游戏键
// （例：轨道 1 改为 Z → 玩家按 Z，游戏收到 A）。
constexpr int kGameLaneKeys[LaneCount] = {'A', 'S', 'D', 'F', 'J', 'K', 'L'};
// 常见符号键（US 101 键盘 OEM 键，VK 码随键盘布局定义但键位物理位置一致）。
// 口令（ini / 命令行 token）用大写英文名，界面显示用符号本身；key_from_token 同时接受符号字符与英文名。
constexpr int kSemicolon = 0xBA;  // ;:  —— 布谷快跑 J 轨默认第 4 键
constexpr int kEquals    = 0xBB;  // =+
constexpr int kComma     = 0xBC;  // ,<
constexpr int kMinus     = 0xBD;  // -_
constexpr int kPeriod    = 0xBE;  // .>
constexpr int kSlash     = 0xBF;  // /?
constexpr int kBacktick  = 0xC0;  // `~
constexpr int kLBracket  = 0xDB;  // [{
constexpr int kBackslash = 0xDC;  // \|
constexpr int kRBracket  = 0xDD;  // ]}
constexpr int kQuote     = 0xDE;  // '"
} // namespace keys

struct KeyBindings {
    int lane[keys::LaneCount] = {'A', 'S', 'D', 'F', 'J', 'K', 'L'};
    int play_pause   = keys::kSpace;   // 播放 / 暂停（对齐后按它开始滚动；结算后按它再来一次）
    int restart      = keys::kF2;      // 重开本局：暂停 / 待开始 / 曲终时清空进度从头开始
    int realign      = keys::kF5;      // 重新对齐
    int manual_align = keys::kF6;      // 手动对齐（失败兜底：调按键大小 / 位置 / 间距并保存）
    int exit         = keys::kF9;      // 退出（Esc 仍只在对齐前退出，且不可改绑）
    // 键组：2K 谱面（横向 / 竖向）用组 0/1（F 轨 / J 轨），1K 谱面用组 2（单轨）。
    // 组内 1..max 个键顺序紧排，0 表示空槽；按组内任意键都判定为该显示轨的按下。
    // 默认 2K：F/D/S/A 与 J/K/L/;；1K：F/D/S/A/J/K/L/;（8 键）。
    // 1K 组与 2K 两组允许重叠（1K 谱面只用 1K 组，2K 谱面只用 2K 两组，互不同时生效）；
    // 两组 2K 之间不可重复；与 7 键 lane[] 重叠是设计使然。
    int horiz[keys::HorizLaneCount][keys::HorizMaxKeys] = {
        {'F', 'D', 'S', 'A'},
        {'J', 'K', 'L', keys::kSemicolon},
    };
    int one[keys::OneMaxKeys] = {'F', 'D', 'S', 'A', 'J', 'K', 'L', keys::kSemicolon};
    // 布谷接盘三键：左移 / 右移 / 加速（默认 ← / → / Shift）；不参与 2K/1K 键组互斥
    int brick[keys::BrickKeyCount] = {keys::kLeft, keys::kRight, keys::kShift};
    // 布谷传说三键：盾牌切到左 / 上 / 右（默认 A / W / D）；允许与 7 轨键重叠，不与动作键冲突
    int stage[keys::StageKeyCount] = {'A', 'W', 'D'};
    // 布谷御环方向键：上 / 下 / 左 / 右（默认 W / S / A / D）；四键互不重复，可与 7 轨键 /
    // 布谷传说键 / 布谷接盘键 / 键组重叠，不与动作键冲突（与布谷传说同规则）
    int defense[keys::DefenseKeyCount] = {'W', 'S', 'A', 'D'};

    int  get(int idx) const;
    void set(int idx, int vk);
    int  brick_get(int which) const;
    void brick_set(int which, int vk);
    int  stage_get(int which) const;
    void stage_set(int which, int vk);
    int  defense_get(int which) const;
    void defense_set(int which, int vk);
    int  horiz_count(int group) const;    // 2K 组 0/1 已绑按键数（1..4；越界返回 0）
    int  group_max_keys(int group) const; // 该组上限：2K 为 4，1K 为 8；越界返回 0
    int  group_count(int group) const;    // 键组 g 已绑按键数（1..max；越界返回 0）
    int  group_key(int group, int slot) const;  // 键组 g 槽位 slot 的 vk；越界返回 0
    void group_set(int group, int slot, int vk); // 写槽位（slot < group_max_keys）
};

bool key_supported(int vk);                     // 允许改绑：A–Z / 0–9 / 空格 / 方向键 / F1–F12 / 符号键
bool key_supported_brick(int vk);               // 布谷接盘三键额外允许 Shift（动作键 / 键组仍不接受 Shift）

// 键位冲突规则的单一真源：把 vk 绑到指定目标是否允许（设置页改绑、键盘录入、命令行覆盖、
// 整份键位校验与 settings.ini 载入校验全部经此判断）。
// 规则：
//   - 7 轨键与动作键共用一个命名空间（互不重复）；
//   - 动作键不得占用键组与布谷传说键（键组键 / 舞台键会被输入层吞掉或抢占动作键）；
//   - 键组：组内不重复、2K 两组互斥、1K 与 2K 可重叠、不得占用动作键；
//   - 布谷接盘键：额外允许 Shift，三键互不重复，不得占用 7 轨键 / 动作键（可与键组重叠）；
//   - 布谷传说键：三键互不重复，不得占用动作键（可与 7 轨键 / 布谷接盘键 / 键组重叠）；
//   - 布谷御环方向键：四键互不重复，不得占用动作键（可与 7 轨键 / 布谷传说键 / 布谷接盘键 / 键组重叠）；
//   - 7 轨键与键组、布谷传说键重叠是设计使然（折叠谱只按显示轨判定）。
enum class BindKind { Lane, Action, Brick, Stage, Defense, Group };
struct BindTarget {
    BindKind kind = BindKind::Lane;
    int index = 0;   // Lane: 0..6；Action: keys::PlayPause..Exit；Brick/Stage: 0..2；Group: 0..2
    int slot = 0;    // Group：槽位（等于当前键数表示追加；其它类别忽略）
};
struct BindCheck {
    enum class Code { Ok, Unsupported, Conflict };
    Code code = Code::Ok;
    std::wstring conflict;          // 冲突对象显示名（轨道名 / 动作名 / 键组名 / 布谷接盘或布谷传说键名）
    bool conflict_is_used = false;  // true：文案用「已用于」；false：用「已绑定给」
};
BindCheck key_bind_check(const KeyBindings& kb, const BindTarget& target, int vk);
// 不支持改绑的提示片段：模型层 err 文案与命令行告警共用同一份支持范围说明。
inline constexpr const wchar_t* kKeyUnsupportedHint =
    L"（支持 A–Z、0–9、空格、方向键、F1–F12 与符号键 ; = , - . / ` [ \\ ] '）";
inline constexpr const wchar_t* kKeyUnsupportedBrickHint =
    L"（支持 A–Z、0–9、空格、方向键、F1–F12、Shift 与符号键 ; = , - . / ` [ \\ ] '）";
inline std::wstring key_unsupported_text(bool brick) {
    return std::wstring(L"该键不支持改绑") + (brick ? kKeyUnsupportedBrickHint : kKeyUnsupportedHint);
}
// 改绑统一真源（设置页 / 命令行 / 自检）：支持性检查 → 同键早退 → key_bind_check → 写回。
// 调用方按 check.code 生成提示（Unsupported / Conflict 带冲突对象）。
struct BindAttempt {
    bool ok = false;
    bool unchanged = false;   // 目标已绑定同一按键：视为成功且无需写回
    BindCheck check;
};
BindAttempt bind_key_checked(KeyBindings& kb, const BindTarget& target, int vk,
                             bool (*supported)(int));
std::wstring key_token(int vk);                 // ini 与命令行 token：A / SPACE / SEMICOLON / COMMA / UP / F5
int key_from_token(const std::wstring& token);  // 反解（符号字符或英文名均可）；0 = 不认识
std::wstring key_label(int vk);                 // 界面显示：A / ; / , / 空格 / ↑ / F5
// 谱面编辑 / 按键记录：物理键 → 轨道 0..6（数字 1–7、小键盘 1–7、字母 A S D F J K L）；其它返回 -1
int editor_key_lane(int vk);
std::wstring binding_name(int idx);             // 「轨道 1 · do」「播放 / 暂停」…
// 键组名：0「2K 按键绑定 F」/ 1「2K 按键绑定 J」/ 2「1K 按键绑定」
std::wstring group_binding_name(int group);
// 布谷接盘按键名：0「布谷接盘 · 左移」/ 1「布谷接盘 · 右移」/ 2「布谷接盘 · 加速」
std::wstring brick_binding_name(int which);
// 布谷传说按键名：0「布谷传说 · 左」/ 1「布谷传说 · 上」/ 2「布谷传说 · 右」
std::wstring stage_binding_name(int which);
// 布谷御环按键名：0「布谷御环 · 上」/ 1「布谷御环 · 下」/ 2「布谷御环 · 左」/ 3「布谷御环 · 右」
std::wstring defense_binding_name(int which);
// 归一化虚拟键：左右 Shift → VK_SHIFT（其余原样返回）
int normalize_key_vk(int vk);
// 在三个键组里查 vk：返回组下标（0/1/2），*slot 写槽位；不在任何组里返回 -1
int group_find_key(const KeyBindings& kb, int vk, int* slot = nullptr);
bool key_bindings_valid(const KeyBindings& kb); // 全部受支持且无冲突（含三个键组）
// 改键映射（游戏内固定 A S D F J K L）：玩家按 vk 命中某轨自定义轨道键时，
// 返回该轨下标并在 *fixed_vk 写应向游戏发送的固定键；默认键（无需拦截）或未命中返回 -1。
int remap_lane_for_key(const KeyBindings& kb, int vk, int* fixed_vk = nullptr);
// 是否有任一轨道键偏离游戏固定键 A S D F J K L。true = 跟弹时会拦截自定义键并转发固定键
// （属于截获按键输入，需先完成风险告知授权）；false = 全默认键位，直接透传使用键盘原生输入。
bool lane_remap_custom(const KeyBindings& kb);

// 手动对齐档案（保存到 settings.ini [align]）：键帽大小 / 位置 / 间距，客户区像素坐标。
// client_w/client_h 是校准时游戏客户区尺寸；换分辨率/h 变化时按高度比例缩放并水平居中。
struct ManualAlign {
    bool  valid    = false;
    int   client_w = 0, client_h = 0;
    float cx0      = 0.0f;   // 轨道 1 键帽圆心 x
    float cy       = 0.0f;   // 判定点（键帽圆心 y）
    float spacing  = 0.0f;   // 相邻键帽圆心距
    float key_r    = 0.0f;   // 键帽半径
};
bool manual_align_valid(const ManualAlign& ma);

// 导入谱面（.xbgd / .mid / .midi / .json）的结果；失败时 report 带可定位到音符与时刻的错误清单。
struct ImportOutcome {
    bool         ok = false;
    bool         midi = false;          // 源文件是 MIDI
    bool         json_chart = false;    // 源文件是外部 JSON 谱面
    bool         existed = false;       // 曲库已有同一文件（.xbgd 同路径 / 内容相同）
    bool         multi_tempo = false;   // MIDI 含多段变速：成功时 report 带警告提示（非失败）
    int          overlaps_trimmed = 0;  // MIDI 导入时自动消除的相邻重叠处数
    std::wstring title;
    std::wstring rel_path;              // charts\xxx.xbgd
    int          note_count = 0;
    int          bpm = 0;
    int          duration_sec = 0;

    struct Report {
        bool         visible = false;
        std::wstring title;             // "无法导入 MIDI" / "无法导入谱面"
        std::wstring head;              // 首条原因（含音符序号 / 时间）
        std::wstring code;              // E_MIXED / E_BLACK / E_RANGE / E_HANG / E_CHORD / E_EMPTY / E_NOHEAD / 空
        std::wstring source;            // 源文件名
        std::vector<std::wstring> rows; // 界面列出的前 10 条（序号 · 时间 · 音名 · 原因）
        int          total = 0;         // 违规音符总数
        std::wstring report_all;        // 「复制清单」全文（全部违规音）
        bool         copied = false;    // 本次已点「复制清单」
    } report;
};

// 版本检查状态（后台线程请求 GitHub Releases，结果经 WM_APP + 2 写回模型）
enum class UpdateState {
    Unknown,    // 尚未完成首次检查
    Checking,   // 后台检查进行中
    Latest,     // 当前已是最新版
    Available,  // 发现更高版本
    Failed,     // 最近一次检查失败（网络 / 限流 / 响应异常）
};

// 行内文本输入状态（谱面信息卡的 BPM / 步进 / 标题 / 难度 与设置页的音符流速共用）：
// 文本缓冲、光标、选区锚点、整格覆盖标志。选区由 sel_anchor 与 caret 组成，
// sel_anchor == -1 或与 caret 相等表示无选区。
struct TextEditState {
    bool         active = false;
    bool         fresh = false;      // 首个输入字符覆盖整格旧值（数字格）
    std::wstring buf;
    int          caret = 0;          // 输入光标（0..buf.size()）
    int          sel_anchor = -1;    // 选区锚点（-1 = 无选区）

    void begin(std::wstring text, bool fresh_mode) {
        active = true;
        fresh = fresh_mode;
        buf = std::move(text);
        caret = (int)buf.size();
        sel_anchor = -1;
    }
    void cancel() {
        active = false;
        fresh = false;
        buf.clear();
        caret = 0;
        sel_anchor = -1;
    }
    void clamp_caret() {
        if (caret < 0) caret = 0;
        if (caret > (int)buf.size()) caret = (int)buf.size();
    }
    bool sel_range(int* lo, int* hi) const {
        if (!active || sel_anchor < 0 || sel_anchor == caret) return false;
        const int n = (int)buf.size();
        const int a = std::max(0, std::min(n, sel_anchor));
        const int c = std::max(0, std::min(n, caret));
        if (a == c) return false;
        if (lo) *lo = std::min(a, c);
        if (hi) *hi = std::max(a, c);
        return true;
    }
    std::wstring selection() const {
        int lo = 0, hi = 0;
        if (!sel_range(&lo, &hi)) return std::wstring();
        return buf.substr((size_t)lo, (size_t)(hi - lo));
    }
    void select_all() {
        if (!active) return;
        fresh = false;
        sel_anchor = 0;
        caret = (int)buf.size();
    }
    bool erase_selection() {
        int lo = 0, hi = 0;
        if (!sel_range(&lo, &hi)) return false;
        buf.erase(buf.begin() + lo, buf.begin() + hi);
        caret = lo;
        sel_anchor = -1;
        fresh = false;
        return true;
    }
    void backspace() {
        if (!active) return;
        if (erase_selection()) return;
        if (fresh) {
            buf.clear();
            caret = 0;
            fresh = false;
            return;
        }
        clamp_caret();
        if (caret > 0) {
            buf.erase(buf.begin() + (caret - 1));
            --caret;
        }
    }
    void delete_forward() {
        if (!active) return;
        if (erase_selection()) return;
        if (fresh) {
            buf.clear();
            caret = 0;
            fresh = false;
            return;
        }
        clamp_caret();
        if (caret < (int)buf.size()) buf.erase(buf.begin() + caret);
    }
    void caret_left() {
        if (!active) return;
        sel_anchor = -1;   // 移动光标即取消选区
        fresh = false;     // 移动光标意味着要原地修改，不再整格覆盖
        if (caret > 0) --caret;
        clamp_caret();
    }
    void caret_right() {
        if (!active) return;
        sel_anchor = -1;
        fresh = false;
        if (caret < (int)buf.size()) ++caret;
        clamp_caret();
    }
    void caret_home() {
        if (!active) return;
        sel_anchor = -1;
        fresh = false;
        caret = 0;
    }
    void caret_end() {
        if (!active) return;
        sel_anchor = -1;
        fresh = false;
        caret = (int)buf.size();
    }
};

class StudioModel {
public:
    StudioModel();

    // ---- 曲库（charts 目录里的真实 .xbgd；文件发现与读取由外壳负责） ----
    void set_base_dir(const std::wstring& dir);
    const std::wstring& base_dir() const { return base_dir_; }
    void clear_library();
    bool add_chart_from_text(const std::wstring& rel_path, const std::string& text);
    bool delete_chart(int idx);   // 删除选中谱面（含内置）；成功移除条目与磁盘文件
    // 收藏切换：普通谱与折叠谱都可收藏；返回切换后的状态。
    // 按 id 写入 / 移出 <程序目录>\favorites.txt；草稿只改内存标记。
    bool toggle_favorite(int idx);
    bool is_favorite_id(const std::wstring& id) const;
    // 评分：重读 ratings.txt 并刷新各谱面摘要；跟弹层退出返回曲库时调用，
    // 不改变选中项 / 筛选 / 搜索。
    void refresh_ratings();

    // ---- 导航 ----
    Page page = Page::Library;
    void go(Page p);
    void back_to_library();
    bool open_editor(int chart_index);   // 进入指定谱面：真实文件从磁盘读取，草稿用内存空谱
    bool new_chart();                    // 新建/打开草稿并进入编辑
    const std::wstring& last_error() const { return last_error_; }

    // ---- 谱面库 ----
    const std::vector<ChartSummary>& charts() const { return charts_; }
    const std::vector<int>& visible() const { return visible_; }
    int  selected_chart() const { return selected_; }
    double library_scroll = 0.0;   // 曲库列表纵向滚动偏移（像素，0 = 顶部）
    void select_chart(int idx);
    void select_next(int delta);
    Filter filter() const { return filter_; }
    void set_filter(Filter f);
    int  fold_type() const { return fold_type_; }   // 「多键折叠库」类型：0=全部；1..6=只看该键数；7=布谷快跑（2 键横移折叠）；8=布谷接盘；9=布谷传说；10=布谷御环
    void set_fold_type(int n);
    const std::wstring& search() const { return search_; }
    void set_search(const std::wstring& q);
    const ChartSummary* selected_summary() const;
    int  editing_chart() const { return editing_; }
    const ChartSummary* editing_summary() const;

    // ---- 编辑页（编谱器：事件表） ----
    // 事件表按"显示行"操作：普通谱一行=一个音符；折叠谱里同一 merge_group 的多个
    // 音符压缩成一行「合N」（见 editor_view_rows）。editor_row 是当前行 / 选择框：
    // 普通谱 editor_selected 为当前行的单选；折叠谱 editor_selected 只由「间隔 ms」
    // 列及右侧区域的多选切换维护（可为空，且不要求包含 editor_row）。
    int    editor_row = 0;        // 当前行（显示行下标，0 起）
    std::vector<int> editor_selected;   // 选中的显示行集合
    int    editor_field = 0;      // 0 = 起始 ms，1 = 按下 ms，2 = 间隔 ms
    int    editor_scroll = 0;     // 事件表首行
    bool   editor_edit_active = false;   // 事件表数值格正在行内输入（输入期间数字不插入音符）
    bool   editor_edit_fresh = false;    // 首个数字替换整格旧值（符合「直接输入即覆盖」）
    std::wstring editor_edit_buf;        // 行内输入的毫秒整数文本

    // 谱面信息卡 标题 / BPM / 步进 / 难度 正在行内输入（数字格首个字符覆盖整格旧值，标题不覆盖）
    TextEditState meta_edit;
    int    meta_edit_field = 0;          // 0 = BPM，1 = 步进，2 = 标题，3 = 难度

    // 设置页「音符流速」行内输入（秒，最多一位小数；光标 / 选区规则同 BPM / 步进）
    TextEditState speed_edit;

    bool   quantize_panel_visible = false;  // 量化选项面板
    int    quantize_grid = 8;               // 吸附网格 4 / 8 / 16 / 32
    int    quantize_strength = 100;         // 强度 25 / 50 / 75 / 100

    bool   fold_panel_visible = false;      // 转折叠谱选项面板
    int    fold_panel_keys = 4;             // 待转换的键数 1..6
    bool   fold_panel_horiz = false;        // true = 选中「布谷快跑」（仅搭配 2 键）
    bool   fold_panel_brick = false;        // true = 选中「布谷接盘」（独立于键数选择）
    bool   fold_panel_stage = false;        // true = 选中「布谷传说」（固定 3 轨 + fold_style: stage）
    bool   fold_panel_defense = false;      // true = 选中「布谷御环」（固定 4 轨 + fold_style: defense）

    bool   recording = false;     // 按键记录中（真实按键时刻由外壳采集）
    int    record_notes = 0;      // 已完成的按键记录数（显示用）
    int    record_held = 0;       // 当前按住的轨道位掩码（bit lane）
    int    record_elapsed_ms = 0; // 距首次按键的毫秒数（显示用）

    bool   preview_playing = false;
    double preview_pos = 0.0;     // 预览播放头 0..1（含前置 lead），固定在判定线对应的当前时刻
    double preview_zoom = 2.0;    // 轨道预览纵向缩放：默认 2.0×（1.0=整曲铺满，放大=判定线上方窗口变短、音符更快下落）
    double preview_panel_ratio = 0.74;  // 编辑页右栏轨道预览卡占工作区高度比例（可拖分隔条）
    void preview_zoom_in();
    void preview_zoom_out();
    void preview_zoom_fit();
    void preview_scroll_win(double delta_win);   // 按可视窗口比例上下滚动谱面（正值=时间前进、谱面下移）
    bool editor_loaded() const { return editor_loaded_; }
    bool editor_dirty() const { return editor_dirty_; }
    const xg::Chart& editor_chart() const { return editor_chart_; }
    const std::wstring& editor_path() const { return editor_path_; }   // 磁盘绝对路径；空=未保存草稿
    bool editor_can_undo() const { return !undo_.empty(); }
    bool editor_can_redo() const { return !redo_.empty(); }

    void editor_ensure_visible(int rows_visible);
    void editor_select_row(int idx);          // 单行选中（替换整个选中集合）
    void editor_focus_row(int idx);           // 折叠谱点行中区：移动选择框（editor_row）并清空多选集合
    void editor_step_row(int delta, int rows_visible);
    std::wstring editor_toggle_select(int row);   // 折叠谱点击「间隔 ms」列及右侧区域：切换该行是否在多选集合中（可为空）
    bool editor_is_selected(int row) const;       // 显示行是否在多选选中集合里
    // 轨道预览的“已选中”判定：普通谱/布谷接盘=多选集合；折叠谱另含当前选择框行
    // （折叠谱点预览音符只移动选择框 editor_row 并清空多选，不会写入多选集合）。
    bool editor_preview_selected(int row) const {
        return editor_is_selected(row) || (editor_is_folded() && editor_row == row);
    }
    void editor_normalize_selection();            // 夹取/去重选中集合；普通谱保证包含当前行，折叠谱不自动加入
    void editor_reset_selection_to_active();      // 普通谱仅保留当前行；折叠谱清空多选集合
    void editor_set_field(int field);     // 0 起始 / 1 按下 / 2 间隔
    void editor_choose_column(int col);   // 表列号 2 / 3 / 4 → 上述三个字段
    void editor_scroll_by(int delta_rows, int rows_visible);
    void preview_seek_to_row(int row);   // 轨道预览时间轴对准该显示行的起始时刻
    // 点击轨道预览里的音符：选中对应显示行并把事件表滚到该行为顶部；
    // 不移动预览时间轴（由音符反查事件表，不是由事件表定位预览）
    void editor_reveal_row(int row, int rows_visible);
    std::wstring editor_insert_lane(int lane, int rows_visible);   // 返回操作提示（空 = 无动作）
    std::wstring editor_delete(int rows_visible);
    std::wstring editor_adjust(int delta_ms, int rows_visible);

    // 事件表数值格行内输入：点格子开始（预填旧值的整毫秒，首个数字覆盖），Enter 提交 / Esc 取消
    // 只接受整数毫秒；只点开未修改时提交不改动原值
    std::wstring editor_input_begin(int row, int field, int rows_visible);
    void editor_input_digit(wchar_t ch);
    void editor_input_backspace();
    void editor_input_cancel();
    std::wstring editor_input_commit(int rows_visible);
    std::wstring editor_input_begin_x(int row, int which, int rows_visible);   // 布谷接盘 x 行内输入（0 头 / 1 尾）
    // 直接把第 row 行的某一列设为毫秒值（夹到合法范围）；返回提示文案
    std::wstring editor_set_value_ms(int row, int field, int64_t ms, int rows_visible);

    // ---- 多键折叠（编辑期）----
    // 布谷御环（fold: 4 + fold_style: defense）虽带 fold: 4，但不是折叠布局谱：不走折叠的显示轨 / 合并逻辑
    bool editor_is_folded() const {
        return editor_chart_.fold_keys >= 1 && editor_chart_.fold_keys < 7 &&
               !editor_chart_.fold_defense;
    }
    // 布谷接盘谱（play: brick）：只允许改横向坐标 x，节奏 / 音级 / 时值只读、禁止增删
    bool editor_is_brick() const { return editor_chart_.play_brick; }
    // 布谷御环谱（fold: 4 + fold_style: defense）：只允许改圆周角度 x，其余只读、禁止增删与合并
    bool editor_is_defense() const {
        return editor_chart_.fold_keys == 4 && editor_chart_.fold_defense;
    }
    // 可编辑 x 的玩法谱（布谷接盘 / 布谷御环）：表格显示 x头 / x尾 列并允许直接输入。
    bool editor_is_xmode() const { return editor_is_brick() || editor_is_defense(); }
    // 普通 7 键谱整谱编辑的统一守卫：未打开返回空串；折叠 / 布谷接盘 / 布谷御环谱返回拒绝文案；
    // 允许编辑返回 nullptr。多数编辑入口第一行直接走它，避免每处重复同一组四行判断。
    const wchar_t* editor_plain_edit_denied() const;
    int  editor_fold_keys() const { return editor_chart_.fold_keys; }
    bool editor_fold_horizontal() const {
        return editor_chart_.fold_keys == 2 && editor_chart_.fold_horizontal;
    }
    // 布谷传说谱（fold: 3 + fold_style: stage）：三向来向 view 0/1/2 = 左 / 上 / 右；
    // 编辑页可改来向，节奏 / 音级 / 时值只读、禁止合并长按与增删
    bool editor_is_stage() const {
        return editor_chart_.fold_keys == 3 && editor_chart_.fold_stage;
    }
    // 转换入口统一以当前谱的 7 键原始数据为基座（清除玩法派生字段后重新生成目标玩法），
    // 四种玩法与折叠谱可互相转换；每次生成副本，原谱（内存 + 磁盘 + 曲库条目）不动。
    std::wstring editor_convert_fold(int n, bool horizontal = false);   // 任意谱面 → n 键折叠谱 / 布谷快跑（写 view，不动 lane）
    std::wstring editor_convert_brick();       // 任意谱面 → 布谷接盘副本（写 play: brick + 自动生成 x）
    std::wstring editor_convert_stage();       // 任意谱面 → 布谷传说副本（fold: 3 + stage + 自动生成来向；限单声部）
    std::wstring editor_convert_defense();     // 任意谱面 → 布谷御环副本（fold: 4 + defense + 自动生成角度 x；限单声部）
    // 转换副本统一收尾（加后缀、唯一路径、落盘、入库并切到副本）；what 用于失败提示，tail_tip 用于成功提示
    std::wstring commit_converted_copy(xg::Chart copy, const std::wstring& suffix,
                                       const std::wstring& what, const std::wstring& tail_tip);
    std::wstring editor_unfold();              // 折叠谱 / 布谷快跑 / 布谷接盘 / 布谷传说 / 布谷御环 → 普通 7 键谱（清派生字段）
    std::wstring editor_set_view(int row, int view);          // 只改显示轨，不改原始音级
    std::wstring editor_cycle_view(int row);                   // 循环切换指定行的显示轨（点胶囊；合并行整组）
    std::wstring editor_cycle_lane(int row);                   // 仅普通谱循环改键位（折叠谱只读，拒绝改键位）
    // 布谷接盘：设置某行横向坐标（which: 0 = x头，1 = x尾；短音只能改 x头，x尾自动同步）。
    // 值夹到 0..1000 整数，可撤销 / 重做。
    std::wstring editor_set_x_value(int row, int which, int x, int rows_visible);
    std::wstring editor_set_x(int row, int which, int x, int rows_visible);
    // 布谷接盘轨道预览：选中音符横向拖动（拖动期间仅改预览位置、左侧表格数值不变；
    // 松手 preview_x_drag_commit 时一次性写回谱面并生成新值，可撤销/重做）。
    bool preview_x_drag_begin(int note_idx);
    void preview_x_drag_set(double delta);
    void preview_x_drag_cancel();
    std::wstring preview_x_drag_commit(int rows_visible);
    bool   preview_x_drag = false;        // 正在拖动（绘制预览时覆盖该音符 x）
    int    preview_x_drag_note = -1;      // 被拖动的音符下标（notes 下标）
    double preview_x_drag_head = 0.0;     // 拖动中 x头（0..1000，浮点）
    double preview_x_drag_tail = 0.0;     // 拖动中 x尾（短音与头相同）
    int    preview_x_drag_head0 = 0;      // 拖动起点 x头（整数，提交文案用）
    int    preview_x_drag_tail0 = 0;      // 拖动起点 x尾
    // 普通谱 / 折叠谱轨道预览：选中音符横向拖动改轨道（拖动期间仅预览位置变化，左侧表格不变；
    // 松手 preview_track_drag_commit 一次性写回谱面，可撤销/重做。普通谱改键位 lane，
    // 折叠谱改显示轨 view（合并组整组一起改），原始音级不变）。
    bool preview_track_drag_begin(int note_idx);
    void preview_track_drag_set_col(int col);
    void preview_track_drag_cancel();
    std::wstring preview_track_drag_commit(int rows_visible);
    bool   preview_track_drag = false;        // 正在拖动轨道
    int    preview_track_drag_note = -1;      // 被拖动的音符下标（notes 下标）
    int    preview_track_drag_col = 0;        // 拖动中的目标轨道列
    int    preview_track_drag_col0 = 0;       // 起始轨道列
    int    preview_track_drag_cols = 7;       // 可选轨道列数（普通谱 7；折叠谱 fold_keys）
    bool   preview_track_drag_view = false;   // true=折叠谱改显示轨 view；false=普通谱改键位 lane
    std::wstring editor_merge_selected(int rows_visible);      // 合并选中的连续同轨行 → 一行「合N」
    std::wstring editor_unmerge_selected(int rows_visible);    // 拆分选中的「合N」→ 恢复独立行
    // 工具栏「合并长按 / 拆分单元」单按钮状态：
    // 全部选中行都是合并行 → split（拆分单元，可点）；否则合并长按，仅选中 ≥2 个
    // 连续同显示轨行时 usable；置灰仍可点击，由合并操作返回提示文案。
    struct FoldOpState {
        bool split = false;
        bool usable = false;
    };
    FoldOpState editor_fold_op_state() const;

    // 折叠谱事件表的显示行：同一 merge_group 的音符压缩成一行（合N）。
    struct EditorViewRow {
        int     note = 0;        // 代表音符下标（合并行=组内首音）
        int     last_note = 0;   // 最大成员下标（合并行=组尾；用于在其后插入）
        int     group = -1;      // merge_group；>=0 表示合并行
        int     members = 1;     // 成员音符数
        int     lane = 0;        // 代表音符原始音级（颜色 / 「原X」）
        int     view = 0;        // 显示轨 0..n-1
        int64_t at = 0;          // 行起始（合并行=首音 at）
        int64_t hold = 0;        // 单音=原 hold；合并行=末音结束 − 首音起始
        int64_t end = 0;         // at + hold（合并行=组内最大 at+hold）
        int     x_head = -1;     // 仅布谷接盘谱有效（0..1000）；其余为 -1
        int     x_tail = -1;
    };
    // 返回缓存引用：editor_chart_ 变化处必须调用 invalidate_editor_rows()。
    // 调用方若需跨修改持有数组，请拷贝（const auto rows = editor_view_rows()）。
    const std::vector<EditorViewRow>& editor_view_rows() const;
    void invalidate_editor_rows() const { editor_rows_valid_ = false; }
    int editor_view_row_of_note(int note_idx) const;   // notes 下标 → 显示行下标（越界 -1）

    // 谱面信息卡：标题 / BPM / 步进行内输入（与事件表共用数字输入通路，字段独立）
    // field: 0 = BPM（数字/小数），1 = 步进（整数），2 = 标题（任意可打印文本），3 = 难度（整数 0..5）
    std::wstring meta_input_begin(int field);
    void meta_input_char(wchar_t ch);             // 按字段过滤并在光标处插入：数字格只收 0-9 与 '.'，标题收可打印字符
    void meta_input_text(const std::wstring& s);  // 粘贴整段文本（标题；控制字符 / 换行转空格后在光标处逐个插入）
    // 光标移动 / 删除 / 选区 / 取消等通用编辑直接调用公开的 meta_edit（TextEditState），不再逐个转发。
    std::wstring meta_input_commit(int rows_visible);

    // 设置页「音符流速」行内输入（秒，只接受最多一位小数，范围 0.1–5.0）
    void speed_input_begin();
    void speed_input_char(wchar_t ch);            // 数字 / 小数点过滤；小数点后最多一位，多余输入直接忽略
    // 光标移动 / 删除 / 选区 / 取消等通用编辑直接调用公开的 speed_edit（TextEditState）。
    // 提交：合法则写回 settings.note_speed（并置 *applied=true）；非法返回提示文案、不改动。
    std::wstring speed_input_commit(bool* applied = nullptr);
    std::wstring editor_set_meta(double bpm, int step, int rows_visible);
    std::wstring editor_set_title(const std::wstring& title);   // 改标题（可撤销；空标题拒绝）
    std::wstring editor_set_instrument(xg::Instrument instrument);   // 改音色（竖笛 / 吉他，可撤销）
    std::wstring editor_set_difficulty(int difficulty);   // 改难度（0..5，可撤销；0 = 未点亮）

    // 量化面板：按网格 + 强度吸附（强度 100 = 完全吸附，25 = 向网格靠近 1/4）
    std::wstring editor_quantize_ex(int grid, int strength, int rows_visible);

    // 按键记录：把外壳采集到的真实按下/松开时刻一次性写入谱面（可撤销）
    std::wstring editor_apply_recording(const std::vector<xg::Note>& notes, int trimmed,
                                        int rows_visible);
    std::wstring editor_clear_all(int rows_visible);   // 清空全部音符（可撤销 / 重做）

    std::wstring editor_undo(int rows_visible);
    std::wstring editor_redo(int rows_visible);
    std::wstring editor_quantize(int rows_visible);
    std::wstring editor_restore_raw(int rows_visible);
    // 保存：校验重叠 → 按能否落格自动选网格/事件写法 → 写入磁盘 → 同步曲库摘要
    bool editor_save(std::wstring* msg, std::wstring* err);
    bool editor_reload();                 // 放弃未保存修改：真实谱面重读磁盘，草稿清空

    // ---- 导入谱面（.xbgd / .mid / .midi / .json；文件选择与错误面板由外壳负责） ----
    // 成功：新文件写入 <程序目录>\charts 并选中；失败：返回带清单的 report，不写盘。
    ImportOutcome import_chart_file(const std::wstring& abs_path);
    ImportOutcome::Report import_report;  // 当前展示的导入失败清单（visible=false 时无）

    // ---- 设置 ----
    SettingsTab settings_tab = SettingsTab::Gameplay;
    bool        settings_keys_detail = false;   // 按键绑定页：已点开「游戏键位设置」详情
    bool        settings_more_keys_detail = false; // 按键绑定页：已点开「更多玩法键位设置」详情
    float       settings_scroll = 0.0f;         // 设置页正文纵向滚动像素（0 = 顶部；小窗口滚动）
    float       settings_scroll_max = 0.0f;     // 绘制时算出的最大滚动像素
    SettingsState settings;
    KeyBindings keys;

    // 目标窗口与对齐页的 UI 状态（外壳负责枚举窗口 / 抓屏，只把纯数据放这里给页面画）
    bool  target_picker_visible = false;        // “选择窗口”模态列表
    std::vector<WindowPickItem> window_picks;   // 候选窗口（含 title/cls/exe/尺寸）
    float target_pick_scroll = 0.0f;            // 窗口选择列表当前滚动像素（向下为正）
    float target_pick_scroll_max = 0.0f;        // 窗口选择列表绘制时算出的最大滚动像素
    MeasureResult measure_result;               // 最近一次抓屏实测结果
    ManualAlign align_profile;                  // 当前 [align] 手动档镜像（外壳同步，仅供展示）

    // 风险告知弹窗状态：外壳负责计时（open_ms=GetTickCount64）与滚动像素
    bool     risk_dialog_visible = false;
    float    risk_scroll = 0.0f;                // 当前滚动像素（向下为正）
    float    risk_scroll_max = 0.0f;            // 绘制时算出的最大滚动像素
    unsigned long long risk_open_ms = 0;        // 打开时刻，用于 3s 确认冷却
    bool risk_at_bottom() const { return risk_scroll >= risk_scroll_max - 1.0f; }
    void open_risk_dialog(unsigned long long now_ms) {
        risk_dialog_visible = true; risk_scroll = 0.0f; risk_open_ms = now_ms;
    }

    // 启动欢迎弹窗：每次 run_ui 打开，点「知道了」/Esc/Enter 关闭；
    // 不写 settings.ini、不记忆上次关闭时间。
    bool welcome_visible = false;
    void open_welcome()  { welcome_visible = true; }
    void close_welcome() { welcome_visible = false; }

    // 版本检查状态（外壳在 WM_APP + 2 写回；设置页可手动触发重新检查）
    UpdateState update_state = UpdateState::Unknown;
    bool update_available() const { return update_state == UpdateState::Available; }

    void reset_keys();                  // 只恢复默认键位
    void reset_settings();              // 恢复默认设置 + 默认键位
    // 改绑单项：不支持或与别的动作撞键时返回 false，原因写进 err（状态不变）
    bool bind_key(int idx, int vk, std::wstring* err = nullptr);
    // 键组改绑 / 追加 / 移除（2K 每组 1..4 键，1K 1..8 键；组内、两组 2K 之间不可重复，
    // 1K 与 2K 组允许重叠；不可与动作键冲突）。slot 0..count-1 为改绑，slot == count 为追加；
    // 失败原因写进 err（状态不变）
    bool group_bind_key(int group, int slot, int vk, std::wstring* err = nullptr);
    bool group_remove_key(int group, int slot, std::wstring* err = nullptr);
    // 布谷接盘键位改绑（which: 0 左移 / 1 右移 / 2 加速）：三键互不重复、不与动作键冲突
    bool brick_bind_key(int which, int vk, std::wstring* err = nullptr);
    // 布谷传说键位改绑（which: 0 左 / 1 上 / 2 右）：三键互不重复、不与动作键冲突（可与 7 轨键 / 布谷接盘键重叠）
    bool stage_bind_key(int which, int vk, std::wstring* err = nullptr);
    // 布谷御环方向键改绑（上 / 下 / 左 / 右）：验证冲突并写入 keys.defense
    bool defense_bind_key(int which, int vk, std::wstring* err = nullptr);

    // ---- 一次性轻提示 ----
    std::wstring toast;
    unsigned     toast_seq = 0;
    void notify(const std::wstring& s);

private:
    void rebuild_visible();
    void load_favorites();
    void save_favorites() const;
    std::wstring favorites_path() const;
    void load_ratings();
    chart_rating::Grade rating_for_chart_file(const std::wstring& rel) const;
    static bool matches(const ChartSummary& c, Filter f, int fold_type, const std::wstring& q);
    void apply_edit(const EditorEdit& e, bool forward);
    void commit_edit(const EditorEdit& e);
    std::wstring editor_history_step(bool undo, int rows_visible);   // 撤销 / 重做共用一步历史迁移
    std::wstring editor_set_value_us(int row, int field, int64_t us, int rows_visible);
    void clear_editor_session();
    void save_import_snapshot();        // 保存导入/首次量化前的原始时值、step 与 event_mode，供 R 还原

    std::vector<ChartSummary> charts_;
    std::vector<int> visible_;
    int selected_ = -1;
    int editing_ = -1;
    Filter filter_ = Filter::All;
    int fold_type_ = 0;   // 折叠库类型筛选；切换出折叠库时复位为 0
    std::wstring search_;

    std::wstring base_dir_;
    std::wstring last_error_;
    std::vector<std::wstring> favorite_ids_;   // 收藏谱面 id（与 favorites.txt 同步）
    std::vector<std::pair<std::wstring, chart_rating::Grade>> ratings_;   // 评分表（与 ratings.txt 同步，键=文件主干）

    // 编辑页会话状态
    xg::Chart editor_chart_;
    std::wstring editor_path_;
    bool editor_loaded_ = false;
    bool editor_dirty_ = false;
    std::vector<EditorEdit> undo_, redo_;
    std::vector<xg::Note> imported_raw_;   // 导入时（非导入谱为首次量化前）的原始时值，供 R 还原
    int  imported_raw_step_ = 8;           // 原始导入快照的步进（quantize_ex 可能改动 step）
    bool imported_raw_event_mode_ = false; // 原始导入快照的写法（网格 / 事件）
    bool has_raw_ = false;

    // editor_view_rows() 缓存（热路径避免一帧内多次重建显示行）
    mutable std::vector<EditorViewRow> editor_rows_cache_;
    mutable bool editor_rows_valid_ = false;
};

// 显示辅助（页面层与后续模块共用）
const wchar_t* lane_key_w(int lane);      // L"A" .. L"L"
const wchar_t* lane_solfege_w(int lane);  // L"do" .. L"ti"
int lane_number(int lane);                // 1..7

} // namespace studio

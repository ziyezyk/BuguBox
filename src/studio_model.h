// studio_model.h —— 主界面（Studio）状态与数据层
//
// 这一层不依赖 Win32 / GDI+，只描述"界面要展示什么、操作后状态怎么变"：
// 曲库来自 charts 目录的真实 .xbgd 扫描，收藏 / 评分 / 设置各自同步落盘。
#pragma once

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
// 整数保存，保证精度恰好到小数点后一位（0.1–5.0 秒，默认 2.4 秒与原默认观感一致）。
// 数值越大下落越慢、音符纵向间距越大；只改下落视觉，不影响判定时刻与曲速。
constexpr int kNoteSpeedMin = 1;        // 0.1 秒
constexpr int kNoteSpeedMax = 50;       // 5.0 秒
constexpr int kNoteSpeedDefault = 24;   // 2.4 秒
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
    int hold_ms = 280;   // 按下 ms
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
    bool builtin     = false;
    bool favorite    = false;   // 已收藏（持久化到程序目录 favorites.txt，普通谱与折叠谱均可）
    chart_rating::Grade rating = chart_rating::Grade::None;   // 最佳评分（ratings.txt，按文件主干记）
    bool draft       = false;   // 新建的未保存草稿：chart_file 为空
    std::wstring chart_file;    // 相对程序目录的 .xbgd；空 = 草稿（不可跟弹）
    int  accent      = 0;       // 缩略图/强调色索引（7 轨配色）
    std::vector<std::wstring> tags;
    std::vector<PreviewNote> preview_notes;
};

// 编谱器的一次可撤销操作（差分，不存全量快照；Load/SetMeta 存操作前后的整谱）
struct EditorEdit {
    enum Kind { Insert, Remove, SetHold, SetAt, ShiftTail, SetMeta, SetTitle, Load } kind = Insert;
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
    xg::Chart before, after;  // Load：量化 / 还原 / 按键记录；SetMeta：改 BPM 缩放前后整谱
    // SetMeta 改 BPM 时 imported_raw_ 的前后快照（仅 bpm 变化时携带）
    std::vector<xg::Note> raw_before, raw_after;
    bool     has_raw_before = false, has_raw_after = false;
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
    bool show_track_preview = true;  // 编辑页右侧轨道预览
    int  judge_mode        = 0;      // 0 普通 / 1 简单 → 跟弹层 --judge=
    int  note_speed        = kNoteSpeedDefault;  // 音符流速（十分之一秒，0.1–5.0 秒）→ --note-speed=
    int  visual_offset_ms  = 0;      // 只影响音符落点 → --visual-offset=
    int  judge_offset_ms   = 0;      // 只影响判定时刻 → --judge-offset=
    bool show_hud          = true;   // 演奏 HUD（原 F4）→ --hud=0
    bool show_panel        = true;   // 轨道底板黑底（原 F2）→ --panel=0
    bool click_through     = true;   // 演奏时点击穿透（原 F1）→ --no-click-through
    bool auto_calibrate    = true;   // 自动对齐 → false 时传 --no-align
    bool auto_play         = false;  // 自动弹奏开关；需 consent_valid 才真正注入
    AutoPlayConsent consent;          // 风险告知授权留痕 [autoplay]
    int  fold_keys         = 7;      // 已废弃：折叠改由谱面 fold 头决定；此字段仅为兼容旧 settings.ini 保留
    std::vector<TargetEntry> targets; // 目标窗口列表 [target.N]，不写命令行，跟弹层读 ini
};

// ---------------------------------------------------------------- 键位绑定
//
// 数值与 Win32 虚拟键码一致（字母/数字用大写 ASCII）；模型层不 include windows.h。
// 0..6 = 轨道 1..7 的演奏键；7 播放/暂停；8 重新对齐；9 手动对齐；10 退出跟弹层。
namespace keys {
constexpr int Count       = 11;
constexpr int LaneCount   = 7;
constexpr int PlayPause   = 7;
constexpr int Realign     = 8;
constexpr int ManualAlign = 9;    // 识别失败时进入手动兜底（键帽大小/位置/间距）
constexpr int Exit        = 10;
constexpr int kEsc   = 0x1B;
constexpr int kSpace = 0x20;
constexpr int kLeft  = 0x25, kUp = 0x26, kRight = 0x27, kDown = 0x28;
constexpr int kF1    = 0x70, kF12 = 0x7B;   // F1..F12 = 0x70..0x7B
constexpr int kF2    = kF1 + 1;   // 编辑页：按键记录开关
constexpr int kF5    = kF1 + 4;
constexpr int kF6    = kF1 + 5;
constexpr int kF9    = kF1 + 8;
} // namespace keys

struct KeyBindings {
    int lane[keys::LaneCount] = {'A', 'S', 'D', 'F', 'J', 'K', 'L'};
    int play_pause   = keys::kSpace;   // 播放 / 暂停（对齐后按它开始滚动；结算后按它再来一次）
    int realign      = keys::kF5;      // 重新对齐
    int manual_align = keys::kF6;      // 手动对齐（失败兜底：调按键大小 / 位置 / 间距并保存）
    int exit         = keys::kF9;      // 退出（Esc 仍只在对齐前退出，且不可改绑）

    int  get(int idx) const;
    void set(int idx, int vk);
};

bool key_supported(int vk);                     // 允许改绑：A–Z / 0–9 / 空格 / 方向键 / F1–F12
std::wstring key_token(int vk);                 // ini 与命令行 token：A / SPACE / UP / F5
int key_from_token(const std::wstring& token);  // 反解；0 = 不认识
std::wstring key_label(int vk);                 // 界面显示：A / 空格 / ↑ / F5
std::wstring binding_name(int idx);             // 「轨道 1 · do」「播放 / 暂停」…
bool key_bindings_valid(const KeyBindings& kb); // 全部受支持且无重复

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

// 导入谱面（.xbgd / .mid / .midi）的结果；失败时 report 带可定位到音符与时刻的错误清单。
struct ImportOutcome {
    bool         ok = false;
    bool         midi = false;          // 源文件是 MIDI
    bool         existed = false;       // 曲库已有同一文件（.xbgd 同路径 / 内容相同）
    bool         multi_tempo = false;   // MIDI 含多段变速：成功时 report 带警告提示（非失败）
    std::wstring title;
    std::wstring rel_path;              // charts\xxx.xbgd
    int          note_count = 0;
    int          bpm = 0;
    int          duration_sec = 0;

    struct Report {
        bool         visible = false;
        std::wstring title;             // "无法导入 MIDI" / "无法导入谱面"
        std::wstring head;              // 首条原因（含音符序号 / 时间）
        std::wstring code;              // E_BLACK / E_RANGE / E_HANG / E_EMPTY / E_NOHEAD / 空
        std::wstring source;            // 源文件名
        std::vector<std::wstring> rows; // 界面列出的前 10 条（序号 · 时间 · 音名 · 原因）
        int          total = 0;         // 违规音符总数
        std::wstring report_all;        // 「复制清单」全文（全部违规音）
        bool         copied = false;    // 本次已点「复制清单」
    } report;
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
    int  fold_type() const { return fold_type_; }   // 「多键折叠库」类型：0=全部；1..6=只看该键数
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

    bool   meta_edit_active = false;     // 谱面信息卡 标题 / BPM / 步进 正在行内输入
    bool   meta_edit_fresh = false;      // 数字格：首个数字覆盖整格旧值；标题不整格覆盖
    int    meta_edit_field = 0;          // 0 = BPM，1 = 步进，2 = 标题
    std::wstring meta_edit_buf;
    int    meta_edit_caret = 0;          // 输入光标（0..meta_edit_buf.size()），支持方向键局部修改
    int    meta_edit_sel_anchor = -1;    // 选区锚点（-1 = 无选区）；与 meta_edit_caret 组成选区，支持 Ctrl+A / Ctrl+C

    // 设置页「音符流速」行内输入（秒，最多一位小数；光标 / 选区规则同 BPM / 步进）
    bool   speed_edit_active = false;
    bool   speed_edit_fresh = false;     // 首个数字覆盖整格旧值
    std::wstring speed_edit_buf;
    int    speed_edit_caret = 0;
    int    speed_edit_sel_anchor = -1;

    bool   quantize_panel_visible = false;  // 量化选项面板
    int    quantize_grid = 8;               // 吸附网格 4 / 8 / 16 / 32
    int    quantize_strength = 100;         // 强度 25 / 50 / 75 / 100

    bool   fold_panel_visible = false;      // 转折叠谱选项面板
    int    fold_panel_keys = 4;             // 待转换的键数 1..6

    bool   recording = false;     // 按键记录中（真实按键时刻由外壳采集）
    int    record_notes = 0;      // 已完成的按键记录数（显示用）
    int    record_held = 0;       // 当前按住的轨道位掩码（bit lane）
    int    record_elapsed_ms = 0; // 距首次按键的毫秒数（显示用）

    bool   preview_playing = false;
    double preview_pos = 0.0;     // 预览播放头 0..1（含前置 lead），固定在判定线对应的当前时刻
    double preview_zoom = 1.0;    // 轨道预览纵向缩放：1.0=整曲铺满（看全曲），放大=判定线上方窗口变短（音符更快下落）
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
    // 直接把第 row 行的某一列设为毫秒值（夹到合法范围）；返回提示文案
    std::wstring editor_set_value_ms(int row, int field, int64_t ms, int rows_visible);

    // ---- 多键折叠（编辑期）----
    bool editor_is_folded() const { return editor_chart_.fold_keys >= 1 && editor_chart_.fold_keys < 7; }
    int  editor_fold_keys() const { return editor_chart_.fold_keys; }
    std::wstring editor_convert_fold(int n);   // 普通谱 → n 键折叠谱（写 view，不动 lane）
    std::wstring editor_unfold();              // 折叠谱 → 普通谱（清除 view/group）
    std::wstring editor_set_view(int row, int view);          // 只改显示轨，不改原始音级
    std::wstring editor_cycle_view(int row);                   // 循环切换指定行的显示轨（点胶囊；合并行整组）
    std::wstring editor_cycle_lane(int row);                   // 仅普通谱循环改键位（折叠谱只读，拒绝改键位）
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
    };
    // 返回缓存引用：editor_chart_ 变化处必须调用 invalidate_editor_rows()。
    // 调用方若需跨修改持有数组，请拷贝（const auto rows = editor_view_rows()）。
    const std::vector<EditorViewRow>& editor_view_rows() const;
    void invalidate_editor_rows() const { editor_rows_valid_ = false; }
    int editor_view_row_of_note(int note_idx) const;   // notes 下标 → 显示行下标（越界 -1）

    // 谱面信息卡：标题 / BPM / 步进行内输入（与事件表共用数字输入通路，字段独立）
    // field: 0 = BPM（数字/小数），1 = 步进（整数），2 = 标题（任意可打印文本）
    std::wstring meta_input_begin(int field);
    void meta_input_char(wchar_t ch);             // 按字段过滤并在光标处插入：数字格只收 0-9 与 '.'，标题收可打印字符
    void meta_input_text(const std::wstring& s);  // 粘贴整段文本（标题；控制字符 / 换行转空格后在光标处逐个插入）
    void meta_input_backspace();                  // 删除光标前一个字符（数字格 fresh 时清空整格）
    void meta_input_delete();                     // 删除光标处字符（数字格 fresh 时清空整格）
    void meta_input_caret_left();
    void meta_input_caret_right();
    void meta_input_caret_home();
    void meta_input_caret_end();
    void meta_input_select_all();                 // Ctrl+A：全选当前输入框文字
    bool meta_input_sel_range(int* lo, int* hi) const;   // 当前选区 [lo, hi)（无选区返回 false）
    std::wstring meta_input_selection() const;    // 当前选中的文字（无选区返回空串）
    void meta_input_cancel();
    std::wstring meta_input_commit(int rows_visible);

    // 设置页「音符流速」行内输入（秒，只接受最多一位小数，范围 0.1–5.0）
    void speed_input_begin();
    void speed_input_char(wchar_t ch);            // 数字 / 小数点过滤；小数点后最多一位，多余输入直接忽略
    void speed_input_backspace();
    void speed_input_delete();
    void speed_input_caret_left();
    void speed_input_caret_right();
    void speed_input_caret_home();
    void speed_input_caret_end();
    void speed_input_select_all();
    bool speed_input_sel_range(int* lo, int* hi) const;
    std::wstring speed_input_selection() const;
    void speed_input_cancel();
    // 提交：合法则写回 settings.note_speed（并置 *applied=true）；非法返回提示文案、不改动。
    std::wstring speed_input_commit(bool* applied = nullptr);
    std::wstring editor_set_meta(double bpm, int step, int rows_visible);
    std::wstring editor_set_title(const std::wstring& title);   // 改标题（可撤销；空标题拒绝）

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

    // ---- 导入谱面（.xbgd / .mid / .midi；文件选择与错误面板由外壳负责） ----
    // 成功：新文件写入 <程序目录>\charts 并选中；失败：返回带清单的 report，不写盘。
    ImportOutcome import_chart_file(const std::wstring& abs_path);
    ImportOutcome::Report import_report;  // 当前展示的导入失败清单（visible=false 时无）

    // ---- 设置 ----
    SettingsTab settings_tab = SettingsTab::Gameplay;
    SettingsState settings;
    KeyBindings keys;

    // 目标窗口与对齐页的 UI 状态（外壳负责枚举窗口 / 抓屏，只把纯数据放这里给页面画）
    bool  target_picker_visible = false;        // “选择窗口”模态列表
    std::vector<WindowPickItem> window_picks;   // 候选窗口（含 title/cls/exe/尺寸）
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

    void reset_keys();                  // 只恢复默认键位
    void reset_settings();              // 恢复默认设置 + 默认键位
    // 改绑单项：不支持或与别的动作撞键时返回 false，原因写进 err（状态不变）
    bool bind_key(int idx, int vk, std::wstring* err = nullptr);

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
    std::wstring editor_set_value_us(int row, int field, int64_t us, int rows_visible);
    bool meta_erase_selection();        // 删除当前选区并把光标放到选区起点（无选区返回 false）
    bool speed_erase_selection();       // 同上，用于设置页音符流速输入
    void clear_editor_session();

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
    std::vector<xg::Note> imported_raw_;   // 量化前的原始时值，供 R 还原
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

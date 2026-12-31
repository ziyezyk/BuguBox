// app_core.inl —— app_main.cpp 节段实现：核心配置与全局状态（告警、时间、布局、判定窗口、输入 / 注入状态）
// 由 app_main.cpp 在匿名命名空间内 #include；与本编译单元共享全部内部状态，不单独编译。


// 命令行参数告警：GUI 子系统下没有控制台，stderr 不可见；改为立即输出到调试器并暂存，
// 在运行日志 app-run.log 打开后写入（主界面模式追加写入同一日志）。
std::vector<std::wstring> g_cli_warnings;

void cli_warn(const wchar_t* fmt, ...) {
    wchar_t buf[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(buf, _countof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    OutputDebugStringW(buf);
    g_cli_warnings.emplace_back(buf);
}

void write_cli_warnings(FILE* f) {
    if (!f || g_cli_warnings.empty()) return;
    for (const std::wstring& w : g_cli_warnings)
        fprintf(f, "cli: %s\n", to_u8(w).c_str());
    fflush(f);
}

// 运行日志详细模式（--log-verbose）：默认日志不写本机绝对路径、屏幕几何坐标与钩子地址，
// 只有显式加此开关才会输出完整对齐 / 手动对齐几何，便于排查对齐问题。
bool g_log_verbose = false;

// 日志脱敏：只取路径最后一段（避免把用户名 / 目录结构写进可直接分享的日志）。
std::wstring log_basename(const std::wstring& path) {
    const size_t p = path.find_last_of(L"\\/");
    return p == std::wstring::npos ? path : path.substr(p + 1);
}

// ---------------------------------------------------------------- 时间

using i64 = long long;

i64 qpc_us() {
    // C++11 静态局部只初始化一次（线程安全）；频率拿不到时退化为毫秒时钟，避免除零。
    static const i64 freq = [] {
        LARGE_INTEGER f{};
        return ::QueryPerformanceFrequency(&f) && f.QuadPart > 0 ? (i64)f.QuadPart : (i64)0;
    }();
    if (freq <= 0) return (i64)::GetTickCount64() * 1000;
    LARGE_INTEGER now{};
    ::QueryPerformanceCounter(&now);
    return (i64)((long double)now.QuadPart * 1000000.0L / (long double)freq);
}

// ---------------------------------------------------------------- 布局

constexpr int kLanes   = kLaneCount;      // 7
int    g_note_speed = studio::kNoteSpeedDefault;   // 音符流速（十分之一秒，0.1–5.0 秒；--note-speed= / settings.ini）
double g_travel_ms  = studio::note_speed_travel_ms(g_note_speed);  // 音符从进场顶端走到判定点的时间

// 布局是运行期量。默认一套设计尺寸（画面居中放）；对齐游戏时换成实测的
// 键帽几何（客户区像素坐标）——键帽圆心、轨距、半径都取实测值，不再靠估算。
// 注意半径与轨距是两个独立参数：游戏的 r/间距 ≈ 0.373，设计里是 0.432，
// 只按轨距缩放会把键帽画大一圈、压到相邻圆外的边框。
struct Layout {
    int   win_w = 554, win_h = 780;
    float cx0     = 55.0f;    // 第 1 轨键帽圆心 x
    float spacing = 74.0f;    // 轨距 = 相邻键帽圆心距
    float cy      = 640.0f;   // 判定点 = 键帽圆心 y
    float top_y   = 10.0f;    // 音符进场顶端
    float key_r   = 32.0f;
    float note_r  = 22.0f;
    float ppu     = 0.0f;     // px / us，由 (cy - top_y) 与 kTravelMs 派生
    float k       = 1.0f;     // 音符/判定文字的字号缩放（相对设计值）
    float bottom_y = 700.0f;  // 底部信息条顶端
    bool  glyphs  = true;     // 键帽里画数字/唱名/字母（对齐游戏时关掉，游戏自己会画）
    bool  aligned = false;
    // 面板带（对齐游戏时只压住轨道区，不糊住整个画面）
    float panel_l = 0.0f, panel_r = 554.0f, panel_t = 0.0f, panel_b = 780.0f;

    void finish() {
        ppu      = (cy - top_y) / (g_travel_ms * 1000.0);
        note_r   = key_r * (22.0f / 32.0f);
        k        = key_r / 32.0f;
        panel_l  = cx0 - spacing * 0.5f - 6.0f;
        panel_r  = cx0 + spacing * ((float)kLanes - 0.5f) + 6.0f;
    }
};
Layout g_L;

// 识别失败（未对齐游戏）独立打谱时的按键采样发声（游戏竖笛音色）；对齐游戏后必须静音
LaneSound g_lane_sound;

// 折叠谱按键发声跟随命中原音的「原始音级」（不是玩家按的物理键音高）。
// g_sound_want[显示轨] = 该轨当前应发声的原始音级掩码（bit i = 原始音级 i）；
// 多条显示轨同时按住时取并集，再与当前实际发声集合做差异同步。
unsigned g_sound_want[kLanes] = {};
unsigned g_press_lanes_mask[kLanes] = {};   // judge_at 本次按下命中的原始音级

void lane_sound_sync() {
    unsigned want = 0;
    for (int d = 0; d < kLanes; ++d) want |= g_sound_want[d];
    g_lane_sound.set_mask(want);
}

// 去重同步后补一次「同音重新起音」：本次按键 / 切换命中的原始音级里，若该音级本来就在
// 发声（连续同音级成员 / 另一条显示轨按住同一原始键），set_mask 会视为未变化而跳过，
// 这里只对这些「本次命中且已在发声」的位显式重触发（单声部抢占下只抢占旧声部，
// 不会把另一条一直按着、但本次没按的旧音级重新拉起）。
void lane_sound_retrigger_overlap(unsigned prev_sounding, unsigned attacked) {
    const unsigned overlap = attacked & prev_sounding;
    if (overlap) g_lane_sound.retrigger_mask(overlap);
}

void lane_sound_stop_all() {
    for (int d = 0; d < kLanes; ++d) g_sound_want[d] = 0;
    g_lane_sound.all_off();
}

// 判定窗口。
// 两档只改"容差"，不改档位语义（PERFECT/GREAT/GOOD/MISS）与计分权重，
// 这样同一首歌在两档下的 ACC 是同一把尺子量出来的，可以直接对比。
struct JudgeWindow {
    const wchar_t* name;
    const char*    key;
    i64 perfect;         // |Δ| ≤ perfect → PERFECT
    i64 great;           // ≤ great     → GREAT
    i64 good;            // ≤ good      → GOOD；超过就不判，由 sweep_miss 判 MISS
    i64 hold_miss_cap;   // 长按余量硬顶
    int hold_miss_pct;   // 余量 > min(cap, hold×pct%) → MISS
    i64 hold_great;      // 余量 > hold_great → GREAT，否则取头部档位
};

const JudgeWindow kJudgeWindows[] = {
    // 普通：现役值。PERFECT ±45ms ≈ 60fps 三帧，听得见拍子就进得去。
    {L"普通", "normal", 45000, 85000, 135000, 200000, 40, 70000},
    // 简单：PERFECT 放宽一倍，接近"在拍上就给"。GOOD 上限 240ms 特意压在
    // 120BPM 八分格（250ms）以内：窗口一旦跨格，一次按键就会被算到下一个音头上。
    {L"简单", "easy", 90000, 160000, 240000, 300000, 55, 140000},
};
constexpr int kJudgeWindowCount = (int)(sizeof(kJudgeWindows) / sizeof(kJudgeWindows[0]));

int g_judge_mode = 0;                                  // 0 = 普通（默认）
inline const JudgeWindow& jw() { return kJudgeWindows[g_judge_mode]; }

// 键位与"演奏中不切换"的偏好：默认值 → settings.ini → 命令行参数（后两者都能覆盖，命令行优先）。
// 难度、HUD、底板、穿透、偏移、键位全部由主界面设置页决定；演奏层不再响应 F1–F4、
// 方向键、[ ] 这些全局开关，减少和游戏抢键。只剩绑定键本身（轨道 / 播放暂停 / 对齐 / 退出）。
// 进曲后先对齐、音符停在起点等待，按「播放 / 暂停」键才开始滚动。
studio::KeyBindings g_keys;
// 普通 7 轨谱改键映射状态：g_remap_down[lane] = 该轨自定义物理键已映射注入固定游戏键（按下态）。
// 改绑只是玩家侧映射：按自定义键时吞掉物理键，向游戏发送该轨固定键 A/S/D/F/J/K/L（按 Z 发 A）。
bool g_remap_down[kLanes] = {};
// 键组物理键按住态：[组][槽位]；组 0/1 = 2K F / J 轨，组 2 = 1K 单轨；槽位即 g_keys.group_key 组内下标。
// 这是物理键电平（用于挡掉键盘自动重复）；每组的按住态归属见 g_group_active。
bool g_horiz_down[studio::keys::GroupCount][studio::keys::MaxGroupKeys] = {};
// 键组当前「生效中」的槽位（-1 = 该组没有键在生效）：同轨多键时以最后按下的键为准。
// 旧键还按着就按下同组新键 → 断开旧键（视为抬起，长按此时结算）并立即重新按下新键，
// 让同轨连续音不用等旧键完全松开也能判定成功；旧键后来抬起不影响新键。
int g_group_active[studio::keys::GroupCount] = {-1, -1, -1};
// 组内按下顺序（末尾 = 最后按下），用于队列溢出重同步时恢复「最后按下生效」语义
int g_group_order[studio::keys::GroupCount][studio::keys::MaxGroupKeys] = {};
int g_group_order_n[studio::keys::GroupCount] = {0, 0, 0};
studio::ManualAlign g_manual;       // settings.ini [align] 手动对齐档案（识别失败兜底 / 手动键微调后保存）
std::vector<studio::TargetEntry> g_targets;  // settings.ini [target.*] 目标窗口（仅保留最后一个有效绑定）
studio::AutoPlayConsent g_consent;  // settings.ini [autoplay] 风险告知授权留痕
bool g_auto_play = false;           // 自动弹奏开关（闸一）；真正注入还需 consent_valid（闸二）
bool g_click_through_pref = true;   // 演奏时点击穿透（--no-click-through 关掉）
int  g_fold_keys = kFullKeys;       // 当前谱面的折叠键数（加载谱面时从 chart.fold_keys 同步），7 = 普通谱
bool g_fold_horiz = false;          // 布谷快跑：fold: 2 + fold_style: horizontal（左侧两键竖排、音符横移）
bool g_brick = false;               // 布谷接盘（play: brick）玩法（与折叠谱互斥）
bool g_brick_mouse = false;         // 无轨玩法切换（布谷接盘）：false = 键盘，true = 鼠标移动盘子（设置 → 玩法与判定，二选一）
bool g_defense_mouse = false;       // 无轨玩法切换（布谷御环）：false = 键盘（WASD 八方向），true = 鼠标方向角（同一开关）
bool g_brick_held[studio::keys::BrickKeyCount] = {false, false, false};   // 布谷接盘三键的钩子按住态（左/右/加速）
// 本软件最近一次注入到系统的按键状态（按 vk 下标，真 = 最后一次注入是按下）：
// 用于把“自动发键造成的全局按下态”与玩家物理按键区分开，避免移动键与注入键重合时误触发。
bool g_inj_key_down[256] = {};

// 手动合并的长按单元：来自谱面 merge_group，决定按住期间的逐键注入序列。
std::vector<FoldUnit> g_fold_units;             // 以 group id 直接下标
std::vector<size_t>   g_merge_bars;             // 当前谱面里“合并长条”在 notes 中的下标（逐单位判定 / 绘制用）
int    g_unit_idx[kLanes] = {-1, -1, -1, -1, -1, -1, -1};   // 每条显示轨当前按住的 unit group（-1 = 无）
size_t g_unit_step[kLanes] = {};                // 当前注入到 unit 的第几个成员
i64    g_merge_fx_at[kLanes] = {};              // 布谷快跑合并长条：该显示轨已响应到条内哪个原音节（歌曲微秒时刻）

// 演示模式标记（定义在 g_app 之后）：演示只喂判定、不注入任何输入，也不应触发折叠映射。
bool demo_active();

// 折叠是否激活（显示与判定层）：仅看键数，不需要授权。
inline bool fold_active() { return g_fold_keys < kFullKeys; }
// 映射注入是否允许（"按 D 发 A"）：需要 consent 有效，复用风险告知闸门；
// 自动弹奏开启时不走手动映射（系统已按谱面自动发全部原始键）；
// 演示模式也不走映射（演示按 7 键原轨喂判定，不向游戏注入输入）。
// 显示折叠但无授权时：玩家按显示轨只在本机判定，不往游戏注入原始键。
inline bool fold_inject_armed() {
    // 折叠映射注入由手动跟弹和折叠谱自动弹奏共用：两者都需要已对齐的目标游戏
    // 和有效的风险告知授权；未对齐时只做本机判定与叠加层采样发声，不注入；
    // 演示模式不产生任何注入。
    return fold_active() && g_L.aligned && !demo_active() && studio::consent_valid(g_consent);
}
// 显示轨 disp 对应的玩家物理键（g_keys.lane 下标）
inline int fold_key_index(int disp) { return fold_key_offset(g_fold_keys) + disp; }

// ---- 布谷接盘 ---------------------------------------------------------------
// 独立于折叠/普通谱的玩法分支：无轨道键判定，玩家只移动盘子（左/右/加速）。
// brick_active() = 谱面带 play: brick 且非内部演示（演示走原始 7 轨直通）。
inline bool brick_active() { return g_brick && !demo_active(); }
// 布谷接盘自动发键闸门：已对齐游戏 + 有效授权（未对齐只做本机判定与计分，不注入）。
inline bool brick_inject_armed() {
    return brick_active() && g_L.aligned && studio::consent_valid(g_consent);
}

// ---- 布谷传说 -----------------------------------------------------------------
// 独立玩法分支（fold: 3 + fold_style: stage）：三向来音 + 单盾防御。
// 盾牌切到左 / 上 / 右三侧挡位，音符到达时盾在正确侧即 PERFECT，错侧进入容错窗口。
bool g_stage = false;               // 当前谱面是否布谷传说谱（加载谱面时从 chart.fold_stage 同步）

// 布谷快跑应用图标特效与移动状态（与布谷传说中央图标同款特效；只有一个图标，
// 在上下两个键帽之间移动，跟随键盘：按上键（F 轨）上移，按下键（J 轨）下移）
struct KeyIconFx {
    int row = 1;          // 图标当前显示轨（0 上 / 1 下），默认停在下键（J 轨）
    int from = 1;         // 本次滑动的起始显示轨
    i64 move_t0 = 0;      // 本次滑动开始时刻（0 = 未滑动）
    i64 pulse_t0 = 0;     // 最近一次命中（图标脉冲）
    i64 miss_t0  = 0;     // 最近一次 MISS（红闪 + 抖动）
    i64 aura_t0  = 0;     // 连击光环里程碑加强时刻
    i64 tap_t0   = 0;     // 最近一次按键轻响应（空按也触发；命中时由 pulse_t0 叠加）
};
KeyIconFx g_key_icon;
constexpr i64 kKeyIconMoveUs = 180000;   // 图标在上下键帽间滑动的时长（ease-out：起步快、落位慢）
constexpr i64 kKeyIconTapUs  = 150000;   // 按键轻响应时长（轻微缩放 + 微光，先快后慢衰减）
inline bool stage_active() { return g_stage && !demo_active(); }
// 布谷传说自动发键闸门：已对齐游戏 + 有效授权（未对齐只做本机判定与发声，不注入）。
inline bool stage_inject_armed() {
    return stage_active() && g_L.aligned && studio::consent_valid(g_consent);
}
// 是否为本局绑定的舞台键（A / W / D 或改绑后的三键）
inline bool is_stage_key(int vk) {
    for (int b = 0; b < studio::keys::StageKeyCount; ++b)
        if (vk == g_keys.stage_get(b)) return true;
    return false;
}

// ---- 布谷御环 -----------------------------------------------------------------
// 独立玩法分支（fold: 4 + fold_style: defense）：键盘（WASD 四键组合 8 方向）或
// 鼠标相对中央图标的方向角驱动盾牌，盾牌弧覆盖来音方向即命中；几何与固定速度沿用
// 布谷传说 stage_geom() 口径。键盘 / 鼠标二选一（设置 → 玩法与判定）。
bool g_defense = false;             // 当前谱面是否布谷御环谱（加载谱面时从 chart.fold_defense 同步）
xg::DefenseKeyState g_defense_keys; // 布谷御环方向键按住态与按下时刻（钩子全局维护；仅按下边沿写时刻）
inline bool defense_active() { return g_defense && !demo_active(); }
inline void defense_clear_keys() { g_defense_keys = xg::DefenseKeyState{}; }
// 是否为本局绑定的布谷御环方向键（上 / 下 / 左 / 右，默认 W / S / A / D 或改绑后的四键）
inline bool is_defense_key(int vk) {
    for (int b = 0; b < studio::keys::DefenseKeyCount; ++b)
        if (vk == g_keys.defense_get(b)) return true;
    return false;
}
// 布谷御环自动发键闸门：已对齐游戏 + 有效授权（未对齐只做本机判定与发声，不注入）。
inline bool defense_inject_armed() {
    return defense_active() && g_L.aligned && studio::consent_valid(g_consent);
}

// 渲染帧率上限（设置 → 目标窗口与对齐「帧率上限」，30–240 步长 10，默认 120）
int  g_fps_limit = studio::kFpsLimitDefault;
i64  g_frame_us  = 1000000 / studio::kFpsLimitDefault;   // 每帧节拍（微秒）

void apply_fps_limit(int v) {
    g_fps_limit = studio::clamp_fps_limit(v);
    g_frame_us = 1000000 / g_fps_limit;
}

const BYTE            kLaneArgb[kLanes][3] = {
    {76, 125, 240}, {52, 178, 123}, {232, 163, 61}, {226, 96, 79},
    {142, 107, 224}, {47, 168, 199}, {210, 84, 140},
};

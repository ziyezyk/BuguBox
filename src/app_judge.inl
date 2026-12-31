// app_judge.inl —— app_main.cpp 节段实现：判定内核、手动对齐兜底与未对齐独立演奏发声
// 由 app_main.cpp 在匿名命名空间内 #include；与本编译单元共享全部内部状态，不单独编译。

// ---------------------------------------------------------------- 判定

enum Grade { kPerfect = 0, kGreat, kGood, kMiss, kGradeCount };
const wchar_t* const kGradeText[kGradeCount] = {L"PERFECT", L"GREAT", L"GOOD", L"MISS"};
const Color kGradeColor[kGradeCount] = {
    rgba(255, 255, 236, 150), rgba(255, 150, 240, 190),
    rgba(255, 170, 205, 255), rgba(255, 255, 120, 120),
};

struct Fx {
    int lane;
    int grade;
    i64 t0;
};

// --key-at=<ms>:<token>[:<hold_ms>],...：调试用，在会话内指定时刻向判定队列投递一次合成
// 按下 + 抬起（和钩子写入的是同一个队列、同一套分发；不验证钩子收键本身）。
// 可选的第 3 段是按住时长（默认 45ms），用于模拟「旧键还没松开就按新键」的重叠按键。
struct TestKey {
    i64 at_ms = 0;
    int vk = 0;
    i64 hold_ms = 45;
    bool down_sent = false;
    bool up_sent = false;
    i64 up_at_ms = 0;
};

struct App {
    Chart     chart;
    std::wstring rating_key;   // 当前谱面的评分键（文件主干，与曲库 / ratings.txt 一致）
    Surface   sf;
    Font*     f_title = nullptr;
    Font*     f_sub   = nullptr;
    Font*     f_key   = nullptr;
    Font*     f_combo = nullptr;
    Font*     f_tiny  = nullptr;
    Font*     f_grade = nullptr;
    Font*     f_num   = nullptr;   // 键帽大数字
    Font*     f_note  = nullptr;   // 音符里的数字
    Font*     f_note_s  = nullptr; // 合并长条内“糖葫芦”小音符的数字（纵向）
    Font*     f_badge = nullptr;   // 键帽下方字母胶囊
    // 布谷快跑对齐游戏后收起为紧凑卡片时的字号（随卡片几何一起缩，避免大圆配小字 / 小圆配大字）
    Font*     f_note_h  = nullptr;
    Font*     f_note_s_h = nullptr;   // 合并长条内小音符的数字（布谷快跑卡片）
    Font*     f_num_h   = nullptr;
    Font*     f_grade_h = nullptr;
    Font*     f_badge_h = nullptr;
    Font*     f_tiny_h  = nullptr;   // 键帽唱名

    std::vector<unsigned char> judged;
    std::vector<unsigned char> holding;      // 1 = 头部已命中、正在按住，等松手或走完
    // 与 chart.notes 等长：>=0 表示该音符是运行时压缩出来的“合并长条”，值为 g_fold_units 下标；
    // -1 = 普通音符（含未压缩的合并组成员）。绘制层据此在长条内串上原音符小圆（糖葫芦）。
    std::vector<int> merged_bar;
    // 合并长条逐单位结算（仅 merged_bar[i] >= 0 使用）：
    // 判定单位 = 条内每个原始音或同刻和弦（|Δat| ≤ kFoldChordUs 合为 1 个单位）。
    //   merge_next[i]        = 下一个待结算单位序号（0..单位数）；== 单位数 表示全部已结算 / 已过期
    //   merge_catch_grade[i] = 按住期间后续单位沿用的档位（正常接头部 = 头部档位；续接 = GOOD）
    std::vector<int>         merge_next;
    std::vector<signed char> merge_catch_grade;
    std::vector<signed char>   head_grade;   // 头部档位，长按结算时"取头部档位"要用
    bool  held[kLanes] = {false, false, false, false, false, false, false};
    i64   press_t[kLanes] = {0, 0, 0, 0, 0, 0, 0};
    std::vector<Fx> fx;

    i64    start = 0;         // 会话（或再开一局）的墙钟起点：--exit-after / --key-at 用
    i64    run_t0 = 0;        // 当前这段播放开始的墙钟时刻
    double played_us = 0.0;   // 之前各段已播放的谱面时间（已乘 speed）；暂停/等待时保留
    bool   running = false;   // true = 音符正在滚动并判定；false = 等待开始 / 已暂停 / 已结束
    bool   paused = false;    // true = 由「播放 / 暂停」键暂停：保留 held/holding，恢复后续算余量
    bool   finished = false;
    bool   panel = true;
    bool   click_through = false;
    bool   demo = false;         // 内部演示：按谱面时刻喂判定，不注入任何输入
    bool   want_align = true;    // 启动时尝试对齐游戏（--no-align 关掉）
    bool   hud = true;           // 标题/性能/得分/底部提示（设置页「演奏 HUD」；--hud=0 关）
    bool   judge_rect = false;   // 全局判定矩形可视化（设置 → 高级「显示判定窗口」，默认关；--judge-rect=1 开）
    double speed = 1.0;          // 时间倍率（只影响曲子推进，不影响下落视觉时长）
    i64    exit_after_ms = 0;    // >0 时到点自动退出，方便脚本化跑一遍再读日志
    i64    freeze_at = -1;       // >=0 时把曲子钉在此刻（逐像素核对渲染用）
    i64    demo_cut_us = 0;      // 演示里让长条提前这么多微秒松手，用来验证 GREAT/MISS 分支
    i64    demo_off_us = 0;      // 演示里统一晚这么多微秒按下，用来对比两档窗口的差别
    std::vector<TestKey> test_keys;   // --key-at= 的合成按键计划（调试）

    double judge_ms  = 0.0;
    double visual_ms = 0.0;

    int combo = 0, max_combo = 0, score = 0;
    int count[kGradeCount] = {0, 0, 0, 0};
    int long_n = 0, hold_full = 0, hold_cut = 0;   // 长按统计：总条数 / 按满 / 提前松手

    bool   dirty_bg = true;       // 静态层需要重烘（换谱 / 底板开关变化）
    double bake_us[3] = {0};      // 首次烘焙 / 每帧烘焙累计 / 次数
    int    bakes = 0;

    double sec_us[6] = {0};       // 背景拷贝/音符/特效/文字/结算 的累计耗时
    int    frames = 0;

    // 绩效
    double work_ms[240] = {0};
    int    work_n = 0;
    int    work_i = 0;
    double p50 = 0, p99 = 0;
    int    fps = 0;
    i64    fps_t0 = 0;
    int    fps_n = 0;
    double ulw_ms = 0, draw_ms = 0;
};

App g_app;
bool g_focus_paused = false;   // 自动弹奏因目标窗口失去前台而自动暂停（回到游戏后自动续播）
size_t g_miss_scan = 0;        // sweep_miss 游标：at 已越过 MISS 线的音符不再重复扫描
size_t g_demo_scan = 0;        // 演示 / 自动弹奏游标：按 at 升序只推进新到时刻的音符
std::vector<size_t> g_holding_idx[kLanes];   // 每显示轨当前 holding 的音符下标缓存（holding_end 用）
std::vector<size_t> g_holding_all;           // 全局活跃长音下标（tick_holds 用）

// 三套独立玩法（布谷传说 / 布谷御环 / 布谷接盘）的判定游标与待撞击表：
// 音符按 at 升序（chart_parse → sort_notes 保证）。游标只记录首个未判定音符下标，
// 每帧从游标扫到「到达时刻 ≤ 当前判定时刻（+ 少量提前量）」的上界，不再从 0 遍历全谱；
// 已判 MISS、尚在滑向图标的音符单独登记，2.5 段只扫这张小表。
size_t g_stage_scan = 0;
size_t g_defense_scan = 0;
size_t g_brick_scan = 0;
std::vector<size_t> g_stage_slam_pending;
std::vector<size_t> g_defense_slam_pending;

// 升序音符表中首个 at > t 的下标（从 from 起；from 之前视为已处理）
inline size_t note_scan_upper(const std::vector<xg::Note>& v, size_t from, i64 t) {
    size_t lo = from, hi = v.size();
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (v[mid].at <= t) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

// 游标推进：跳过已判定音符（长音保持中 judged 仍为 0，会被保留继续逐帧处理）
inline size_t note_cursor_advance(size_t cur, const std::vector<unsigned char>& judged) {
    const size_t n = judged.size();
    if (cur > n) cur = n;
    while (cur < n && judged[cur]) ++cur;
    return cur;
}

// 扫描上界用的时间：取当前判定时刻与所有「保持中长音」的 at 的较大值
// （长音判定分支不检查 tj < at，中途调整判定偏移使时基回退时仍需按原逻辑处理）
inline i64 note_scan_time_hi(i64 tj) {
    i64 hi = tj;
    for (size_t i : g_holding_all)
        if (i < g_app.chart.notes.size() && g_app.chart.notes[i].at > hi) hi = g_app.chart.notes[i].at;
    return hi;
}
// 自动弹奏当前按住音的注入键提前抬起时刻（Bugu Tunes 竖笛时值规则，见 inject_release_us）。
// 判定仍按音符自然结束时刻 natural_end 结算，只缩短注入按键时长。
i64 auto_inj_lift_at(int l, i64 natural_end) {
    if (l < 0 || l >= kLanes) return natural_end;
    return inject_release_us(g_app.press_t[l], natural_end);
}

bool demo_active() { return g_app.demo; }

// 原子替换绘制表面：先在临时对象上建好新 DIB，成功后再释放旧表面并接管。
// 失败时旧表面保持可用（返回 false），避免 bits/bg_bits 为空还继续渲染导致空指针崩溃。
bool replace_surface(HWND hwnd, int w, int h) {
    if (g_gfx_gpu) {
        // GPU 路径：新建交换链与离屏静态位图并原子替换（失败保留旧表面）
        if (!gfx_replace_surface(w, h)) return false;
        g_app.sf.hwnd = hwnd;
        g_app.sf.w = w;
        g_app.sf.h = h;
        g_app.sf.gpu = true;
        return true;
    }
    Surface next;
    if (!next.create(hwnd, w, h)) {
        next.destroy_all();
        return false;
    }
    g_app.sf.destroy_all();
    g_app.sf = next;
    return true;
}

// 当前实际用于显示/判定的轨道数：跟弹界面跟随谱面折叠键数（自动弹奏折叠谱
// 同样按折叠轨下落）；只有内部演示模式按原始 7 轨直通。
inline int display_keys() {
    return g_app.demo ? kLanes : g_fold_keys;
}
inline bool display_folded() { return display_keys() < kLanes; }

// 显示轨 disp 的屏幕 x：
//   - 已对齐：落在实测 7 轨位置；折叠谱落在玩家物理键所在槽位（4K → D F J K），
//     提示条正好压在玩家要按的游戏键帽上。
//   - 未对齐：n 条显示轨以当前窗口中线水平居中（窗口尺寸不变；n=7 时与设计 cx0 重合）。
float display_cx(int disp) {
    if (!g_L.aligned) {
        const float center = (float)g_L.win_w * 0.5f;
        return center + ((float)disp - ((float)display_keys() - 1.0f) * 0.5f) * g_L.spacing;
    }
    return lane_cx(display_folded() ? fold_key_index(disp) : disp);
}

// 活动 n 轨深色底板左右边界（仅已对齐且 n<7 时使用）：
// 贴合当前 n 条活动显示轨的实测槽位（4K → D..K），左右各留半个轨距 + 6px 边距，
// 比轨格分界线多伸入相邻未使用轨 6px。g_L.panel_l/r 仍保持 7 轨完整底板范围
// （供外层浅色底板与贯穿全宽的五线谱横线使用）。
void active_panel_bounds(float* l, float* r) {
    const int n     = display_keys();
    const int first = display_folded() ? fold_key_index(0) : 0;
    const int last  = first + n - 1;
    if (l) *l = g_L.cx0 + g_L.spacing * ((float)first - 0.5f) - 6.0f;
    if (r) *r = g_L.cx0 + g_L.spacing * ((float)last + 0.5f) + 6.0f;
}

// 显示轨的轨道颜色下标：折叠后随该轨对应的物理键取 7k 按键色（4k → 黄红紫青蓝），
// 与编辑页轨道预览 / 事件表胶囊保持一致；普通谱即原始音级。
inline int display_color_index(int disp) {
    return display_folded() ? fold_view_color(disp, display_keys()) : disp;
}

// 布谷快跑（fold: 2 + fold_style: horizontal）：左侧两键竖排、音符从右向左横移。
// 仅影响绘制几何；判定、按键映射（F/J）与注入仍走折叠显示轨逻辑。
inline bool horizontal_active() {
    return !g_app.demo && g_fold_horiz && g_fold_keys == 2;
}
// 键组激活：折叠谱 1K / 2K 走设置页的键组绑定（2K 不分横向与竖向：布谷快跑与竖向2K 通用；
// 1K 用「1K 按键绑定」）。其它折叠键数（3–6）与 7 键普通谱仍走 7 轨 lane 键。
inline bool key_groups_active() {
    return !g_app.demo && (g_fold_keys == 1 || g_fold_keys == 2);
}
// 显示轨 disp 对应的激活键组下标：2K → 0/1（F 轨 / J 轨）；1K → 2（单轨）；无返回 -1。
inline int group_for_disp(int disp) {
    if (!key_groups_active() || disp < 0) return -1;
    if (g_fold_keys == 2) return disp < studio::keys::HorizLaneCount ? disp : -1;
    return disp == 0 ? studio::keys::Group1K : -1;
}
// 键组查询：只有激活键组内的键算轨道键（键组是权威键表，不回退到 7 轨 lane 键）；
// 返回组下标（0/1/2）；*disp_out 写显示轨（2K：0/1，1K：0），*slot_out 写组内槽位。
inline int key_group_lookup(int vk, int* disp_out, int* slot_out) {
    if (!key_groups_active() || vk <= 0) return -1;
    const int g_first = (g_fold_keys == 2) ? 0 : studio::keys::Group1K;
    const int g_num   = (g_fold_keys == 2) ? studio::keys::HorizLaneCount : 1;
    for (int g = g_first; g < g_first + g_num; ++g) {
        const int n = g_keys.group_count(g);
        for (int s = 0; s < n; ++s) {
            if (g_keys.group_key(g, s) == vk) {
                if (disp_out) *disp_out = (g_fold_keys == 2) ? g : 0;
                if (slot_out) *slot_out = s;
                return g;
            }
        }
    }
    return -1;
}

// 普通 7 轨改键映射（按 Z 发 A）是否可生效：跟弹滚动中、非折叠普通谱、非演示、
// 非自动弹奏、非手动对齐、已取得有效风险告知授权（改绑属于截获按键输入），
// 且目标游戏窗口确实在前台（SendInput 会发给前台窗口）。
// 未授权时自定义键一律不拦截，按键盘原生输入透传。
// 未对齐独立演奏（桌面叠层自己当界面）：手动对齐（调参按键全局记录但不吞键）、
// 演示模式（自动喂判定）与已对齐游戏不适用。
bool standalone_play_mode() {
    return !g_L.aligned && !g_manual_mode && !demo_active();
}
// 未对齐独立演奏且叠层位于前台（拥有键盘焦点）：只有此时才拦截全部按键。
bool standalone_overlay_focused() {
    if (!standalone_play_mode()) return false;
    const HWND hwnd = g_overlay_hwnd;
    return hwnd && IsWindow(hwnd) && GetForegroundWindow() == hwnd;
}

// 是否为本局绑定的轨道键：2K/1K 走激活键组；其余（含折叠 3–6K / 普通 7K）走显示轨物理键。
bool is_bound_lane_key(int vk) {
    // 布谷御环：鼠标驱动盾牌，没有任何绑定的轨道键
    if (defense_active()) return false;
    // 布谷传说：只认舞台键（左 / 上 / 右），轨道键不再入队
    if (stage_active()) return is_stage_key(vk);
    if (key_groups_active()) return key_group_lookup(vk) >= 0;
    const int nkeys = display_keys();
    for (int l = 0; l < nkeys; ++l) {
        const int physIdx = display_folded() ? fold_key_index(l) : l;
        if (vk == g_keys.lane[physIdx]) return true;
    }
    return false;
}

// 普通 7 轨改键映射（按 Z 发 A）是否可生效：跟弹滚动中、非折叠普通谱、非演示、
// 非自动弹奏、非手动对齐、已取得有效风险告知授权（改绑属于截获按键输入），
// 且目标游戏窗口确实在前台（SendInput 会发给前台窗口）。
// 未授权时自定义键一律不拦截，按键盘原生输入透传。
bool remap_armed() {
    return !g_app.demo && !g_manual_mode && !auto_play_armed() && !defense_active() &&
           studio::consent_valid(g_consent) &&
           g_app.running && !g_app.finished && !display_folded() && game_in_foreground();
}

// 普通 7 轨改键映射：游戏内 A S D F J K L 固定不可改，设置页改绑只是玩家按键映射。
// 玩家按自定义轨道键时：吞掉物理键并注入该轨固定游戏键（按 Z 发 A），事件照常入队判定。
// 返回 true = 已处理且物理键需吞掉；false = 不属于映射范围，交回原有透传/折叠流程。
bool remap_key_filter(int vk, bool down) {
    int fixed = 0;
    const int lane = studio::remap_lane_for_key(g_keys, vk, &fixed);
    if (lane < 0) return false;              // 非自定义轨道键（默认键 / 动作键 / 未绑定键）
    if (g_remap_down[lane]) {
        // 之前已由映射按下：自动重复的 down 只入队不重复注入；up 同步释放固定键
        if (!down) {
            g_remap_down[lane] = false;
            inject_key_raw(fixed, false);
        }
        keyq_push(vk, qpc_us(), down);
        return true;
    }
    if (!down) return false;                 // 未映射过的抬起不拦截
    if (!remap_armed()) return false;
    g_remap_down[lane] = true;
    inject_key_raw(fixed, true);
    keyq_push(vk, qpc_us(), true);
    return true;
}

struct HGeom {
    float key_x = 80.0f;       // 判定点（键帽圆心）x
    float row_y[2] = {300.0f, 420.0f};   // 上键 / 下键圆心 y
    float row_gap = 120.0f;    // 两键圆心纵向间距
    float key_r = 32.0f;
    float note_r = 22.0f;
    float k = 1.0f;            // 设计单位系数：字号 / 线宽 / 内边距 / 字母胶囊
    bool  card = false;        // 对齐游戏后：收起为浮动面板，不再铺满整个窗口
    float panel_l = 0.0f, panel_r = 0.0f, panel_t = 0.0f, panel_b = 0.0f;   // 轨道带
    // 对齐态底板（7k 大小的整块底板 = 7k 对齐态同一矩形）：半透明底板 → 其上更深轨道带
    float base_l = 0.0f, base_r = 0.0f, base_t = 0.0f, base_b = 0.0f;
    double ppu = 0.3;          // px / us（横向）
};
HGeom horiz_geom() {
    // 识别（对齐）游戏成功后：布谷快跑不再铺满窗口，底板改用 7k 对齐态那块整底板
    // （7k 面板左右沿 / 进场顶端到判定键帽底 + 24）；轨道带左对齐底板（左沿 = 底板左沿，
    // 两键竖排在左侧），右沿一直铺到 7k 底板右沿 —— 右侧多出来的整段宽度都成为反应窗口
    // （音符速度仍取竖向 ppu，同 7k 下落速度，于是从更靠右处进场、提前更久看到）。
    // 面板内的键帽 / 音符 / 字号 / 两行间距沿用 7k / NK 的实测尺寸（不再减半），
    // 音符与 7k 绝对同尺寸、键帽与音符的比例也与 7k 一致。
    constexpr float kCardCenterY = 0.43f;
    HGeom h;
    if (g_L.aligned) {
        h.card   = true;
        h.key_r  = std::max(12.0f, g_L.key_r);
        h.k      = std::max(0.35f, g_L.k);
        h.note_r = std::max(8.0f, g_L.note_r);
        // 底板 = 7k 对齐态整块底板；轨道带左右与底板同沿（左对齐底板）
        h.base_l = h.panel_l = g_L.panel_l;
        h.base_r = h.panel_r = g_L.panel_r;
        h.base_t = g_L.panel_t;
        h.base_b = g_L.panel_b;
        const float left_pad  = h.key_r + 10.0f * h.k;
        // 与竖向端统一：像素/时间比例沿用竖向的 ppu（横向进场不再限制在固定行程内，
        // 整条底板宽度都是行程，横向反应窗口随 7k 底板宽度自动变长）。
        h.row_gap = std::max(g_L.spacing, h.key_r * 2.0f + 24.0f * h.k);
        const float center_y = (float)g_L.win_h * kCardCenterY;
        h.row_y[0] = center_y - h.row_gap * 0.5f;
        h.row_y[1] = center_y + h.row_gap * 0.5f;
        h.panel_t = h.row_y[0] - h.key_r - 12.0f * h.k;
        h.panel_b = h.row_y[1] + h.key_r + 22.0f * h.k;   // 含下键字母胶囊
        h.key_x   = h.panel_l + left_pad;
        h.ppu     = (double)g_L.ppu;
        return h;
    }
    // 未对齐（独立设计窗口）：沿用窗口内铺开的设计尺寸
    h.key_r = std::max(14.0f, g_L.key_r);
    h.k     = g_L.k;
    const float usable_h = std::max(h.key_r * 2.0f + 20.0f,
                                    (float)g_L.win_h - g_L.top_y - 84.0f);
    h.row_gap = std::max(g_L.spacing, h.key_r * 2.0f + 14.0f);
    if (h.row_gap > usable_h * 0.62f) h.row_gap = usable_h * 0.62f;
    if (h.row_gap < h.key_r * 2.0f + 6.0f) h.row_gap = h.key_r * 2.0f + 6.0f;
    const float center_y = g_L.top_y + usable_h * 0.5f;
    h.row_y[0] = center_y - h.row_gap * 0.5f;
    h.row_y[1] = center_y + h.row_gap * 0.5f;
    h.key_x = h.key_r + 28.0f;
    if (h.key_x > (float)g_L.win_w * 0.32f)
        h.key_x = std::max(h.key_r + 8.0f, (float)g_L.win_w * 0.32f);
    h.note_r  = std::max(10.0f, g_L.note_r);
    h.panel_l = 0.0f;
    h.panel_r = (float)g_L.win_w;
    h.panel_t = h.row_y[0] - h.row_gap * 0.5f - 12.0f;
    h.panel_b = h.row_y[1] + h.row_gap * 0.5f + 12.0f;
    h.ppu = (double)g_L.ppu;   // 与竖向端同一比例（px / µs）
    return h;
}

// 字体按布局缩放重建：对齐游戏后键帽半径变大（32 → 53 这类），
// 音符里的数字与判定文字要跟着大，HUD 的固定文字不跟着变。
// 合并长条（糖葫芦）里原音符小圆的缩放：半径 = 音头半径 × 此比例（小一号）。
constexpr float kMergeInnerScale = 0.66f;
FontFamily* g_fam = nullptr;

void build_fonts() {
    gfx_clear_text_cache();   // 文本布局缓存引用旧字体对象，重建字前先清
    Font** all[] = {&g_app.f_title, &g_app.f_sub,   &g_app.f_key,  &g_app.f_combo,
                    &g_app.f_tiny,  &g_app.f_grade, &g_app.f_num,  &g_app.f_note,
                    &g_app.f_note_s, &g_app.f_badge, &g_app.f_note_h, &g_app.f_note_s_h,
                    &g_app.f_num_h, &g_app.f_grade_h, &g_app.f_badge_h, &g_app.f_tiny_h};
    for (Font** p : all) {
        delete *p;
        *p = nullptr;
    }
    if (!g_fam) {
        FontFamily* ff = new FontFamily(L"Microsoft YaHei UI");
        if (!ff->IsAvailable()) {
            delete ff;
            WCHAR nm[LF_FACESIZE] = {};
            FontFamily::GenericSansSerif()->GetFamilyName(nm);
            ff = new FontFamily(nm);
        }
        g_fam = ff;
    }
    const float k = g_L.k;
    g_app.f_title = new Font(g_fam, 15.0f, FontStyleBold, UnitPixel);
    g_app.f_sub   = new Font(g_fam, 11.0f, FontStyleRegular, UnitPixel);
    g_app.f_tiny  = new Font(g_fam, 10.5f, FontStyleRegular, UnitPixel);
    g_app.f_combo = new Font(g_fam, 36.0f, FontStyleBold, UnitPixel);
    g_app.f_key   = new Font(g_fam, 16.0f * k, FontStyleBold, UnitPixel);
    g_app.f_grade = new Font(g_fam, 11.0f * k, FontStyleBold, UnitPixel);
    g_app.f_num   = new Font(g_fam, 25.0f * k, FontStyleBold, UnitPixel);
    g_app.f_note  = new Font(g_fam, 21.0f * k, FontStyleBold, UnitPixel);
    g_app.f_note_s = new Font(g_fam, 21.0f * k * kMergeInnerScale, FontStyleBold, UnitPixel);
    g_app.f_badge = new Font(g_fam, 10.0f * k, FontStyleBold, UnitPixel);
    // 布谷快跑（含对齐后的浮动面板）与 7k / NK 同为实测尺寸，字号不再单独减半
    const float kh = k;
    g_app.f_note_h  = new Font(g_fam, 21.0f * kh, FontStyleBold, UnitPixel);
    g_app.f_note_s_h = new Font(g_fam, 21.0f * kh * kMergeInnerScale, FontStyleBold, UnitPixel);
    g_app.f_num_h   = new Font(g_fam, 25.0f * kh, FontStyleBold, UnitPixel);
    g_app.f_grade_h = new Font(g_fam, 11.0f * kh, FontStyleBold, UnitPixel);
    g_app.f_badge_h = new Font(g_fam, 10.0f * kh, FontStyleBold, UnitPixel);
    g_app.f_tiny_h  = new Font(g_fam, 10.5f * kh, FontStyleRegular, UnitPixel);
}

void free_fonts() {
    gfx_clear_text_cache();
    Font** all[] = {&g_app.f_title, &g_app.f_sub,   &g_app.f_key,  &g_app.f_combo,
                    &g_app.f_tiny,  &g_app.f_grade, &g_app.f_num,  &g_app.f_note,
                    &g_app.f_note_s, &g_app.f_badge, &g_app.f_note_h, &g_app.f_note_s_h,
                    &g_app.f_num_h, &g_app.f_grade_h, &g_app.f_badge_h, &g_app.f_tiny_h};
    for (Font** p : all) {
        delete *p;
        *p = nullptr;
    }
    delete g_fam;
    g_fam = nullptr;
}

// 重新对齐（F5）：必须先把窗口藏起来再抓图，否则抓到的是自己画的轨道和键帽
GameGeom g_game;                 // 最近一次对齐结果的快照（打日志用）
std::string g_align_why;         // 对齐失败的原因（打日志用）
FILE* g_log = nullptr;           // 运行日志（对齐跟踪也用；run_gui 里打开）
i64   g_next_poll_us = 0;        // 游戏窗口几何轮询节拍
i64   g_next_align_try_us = 0;   // 自动重试对齐的节拍
constexpr int kAutoAlignRetryMax = 5;  // 未对齐时最多自动重试 5 次，之后等玩家手动对齐
int   g_align_retry_n = 0;       // 已用掉的自动重试次数（成功后清零）
bool  g_align_gave_up = false;   // 重试用尽：停止自动重试，界面提示玩家手动按对齐键
bool  g_aligned_by_manual = false;   // 当前贴合来自保存的手动档（或刚手动保存）

// ---- 手动对齐（兜底）：键帽大小 / 位置 / 间距，保存到 settings.ini [align] ----
bool  g_manual_mode = false;     // true = 正在手动微调（全屏贴游戏，按键只给调参用）
GameGeom g_manual_frame;         // 进入手动对齐时的游戏客户区
Layout   g_manual_prev_L;        // 进入前的布局/窗口位置：Esc 放弃时还原
GameGeom g_manual_prev_game;
bool   g_manual_prev_transparent = false;
RECT   g_manual_prev_rect{};
int    g_manual_sel = 0;         // 0 大小 / 1 X / 2 Y / 3 间距
int    g_manual_drag = -1;       // 正在拖动的滑块行号（-1 = 未拖动）
std::wstring g_manual_msg;       // 顶部临时提示（保存成功 / 找不到窗口等）
i64    g_manual_msg_until = 0;
std::wstring g_manual_save_err;  // 面板内保存失败原因

void set_manual_notice(const std::wstring& s) {
    g_manual_msg = s;
    g_manual_msg_until = qpc_us() + 2500000;
}

// ---- 未对齐独立打谱的按键采样发声 ----
// 仅识别失败（未对齐游戏）且真正在演奏（含未对齐时的自动弹奏）才出声；
// 已对齐游戏 / 手动对齐 / 演示一律静音，绝不与游戏声音叠加。
// 未对齐自动弹奏不向游戏注入按键，声音完全由这里播放。
inline bool lane_sound_on() {
    return lane_sound_enabled(g_L.aligned, g_manual_mode, g_app.demo);
}

// 开播前预先打开音频输出并加载采样，避免第一下按键才初始化带来起音延迟
void lane_sound_prepare() {
    if (!lane_sound_on()) {
        if (g_log) {
            fprintf(g_log, "lane-sound: silent (aligned=%d manual=%d demo=%d auto_play=%d)\n",
                    (int)g_L.aligned, (int)g_manual_mode, (int)g_app.demo,
                    (int)auto_play_armed());
            fflush(g_log);
        }
        return;
    }
    g_lane_sound.set_instrument(g_app.chart.instrument);   // 按键发声跟随谱面音色（竖笛 / 吉他）
    if (!g_app.running || g_lane_sound.ready()) return;
    if (g_lane_sound.open()) {
        if (g_log) {
            fprintf(g_log, "lane-sound: sample out ready (unaligned standalone play)\n");
            fflush(g_log);
        }
    } else if (g_log) {
        fprintf(g_log, "lane-sound: audio open failed err=%d\n", g_lane_sound.last_error());
        fflush(g_log);
    }
}

// 切换点击穿透（WS_EX_TRANSPARENT）：手动对齐进入/退出时保持一致
void set_overlay_click_through(bool on) {
    HWND hwnd = g_overlay_hwnd;
    if (!hwnd) return;
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    const bool has = (ex & WS_EX_TRANSPARENT) != 0;
    if (has == on && g_app.click_through == on) return;
    if (on) ex |= WS_EX_TRANSPARENT;
    else    ex &= ~(LONG_PTR)WS_EX_TRANSPARENT;
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex);
    g_app.click_through = on;
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
}

// 未对齐独立演奏：主动把叠层提到前台并取得键盘焦点，避免每次都要先用鼠标点一下。
// 焦点被系统拒绝或被切走时仍由钩子全局捕获绑定键，判定照常可用且不漏到后方程序。
void focus_overlay_if_standalone() {
    HWND hwnd = g_overlay_hwnd;
    if (!hwnd || g_L.aligned || g_manual_mode) return;
    if (GetForegroundWindow() == hwnd) {
        SetFocus(hwnd);
        return;
    }
    const HWND fg = GetForegroundWindow();
    const DWORD fg_tid = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    const DWORD my_tid = GetCurrentThreadId();
    const bool attached = (fg_tid && fg_tid != my_tid &&
                           AttachThreadInput(my_tid, fg_tid, TRUE) != 0);
    ShowWindow(hwnd, SW_SHOW);
    BringWindowToTop(hwnd);
    SetForegroundWindow(hwnd);
    if (GetForegroundWindow() != hwnd) SwitchToThisWindow(hwnd, TRUE);
    SetFocus(hwnd);
    if (attached) AttachThreadInput(my_tid, fg_tid, FALSE);
}

// 手动档按当前客户区尺寸换算：高度等比缩放，水平按客户端中心守恒（带鱼屏只改宽时键距不拉伸）。
bool make_manual_geom(const GameGeom& frame, const studio::ManualAlign& ma, GameGeom* out) {
    if (!studio::manual_align_valid(ma)) return false;
    GameGeom gg = frame;
    const float s = (float)frame.h / (float)ma.client_h;
    gg.cx0     = (float)frame.w * 0.5f + (ma.cx0 - (float)ma.client_w * 0.5f) * s;
    gg.cy      = ma.cy * s;
    gg.spacing = ma.spacing * s;
    gg.key_r   = ma.key_r * s;
    gg.ok      = true;
    if (out) *out = gg;
    return true;
}

// 把一份几何真正贴到游戏客户区（重建表面与字体）。
// 返回 false 时保留原布局与旧表面不变（调用方按对齐失败处理）。
bool adopt_game_layout(const GameGeom& gg) {
    HWND hwnd = g_app.sf.hwnd;
    if (!hwnd) {
        apply_game_layout(gg);
        g_game = gg;
        return true;
    }
    const Layout prev_L = g_L;
    const GameGeom prev_game = g_game;
    apply_game_layout(gg);
    if (!replace_surface(hwnd, g_L.win_w, g_L.win_h)) {
        g_L = prev_L;
        g_game = prev_game;
        if (g_log) {
            fprintf(g_log, "surface: rebuild failed for %dx%d, keeping previous surface\n",
                    gg.w, gg.h);
            fflush(g_log);
        }
        return false;
    }
    SetWindowPos(hwnd, HWND_TOPMOST, gg.x, gg.y, g_L.win_w, g_L.win_h, SWP_NOACTIVATE);
    build_fonts();
    if (g_click_through_pref) set_overlay_click_through(true);
    g_app.dirty_bg = true;
    g_game = gg;
    return true;
}

bool realign_now(GameGeom* out, bool hide_on_fail = false) {
    HWND hwnd = g_app.sf.hwnd;
    // 已对齐态才需要先藏起自己：叠加层铺满游戏客户区，不藏会抓到自己的键帽/面板。
    // 未对齐态叠加层按设计尺寸显示、抓屏排除分层窗口，重试时不必也不该隐藏，
    // 否则每 1.5s 藏 ~100ms 再显示，画面一直在闪。
    const bool hid = hwnd && g_L.aligned;
    if (hid) {
        ShowWindow(hwnd, SW_HIDE);
        Sleep(100);          // 让桌面合成一次，藏起来的窗口不再参与抓图
    }
    GameGeom gg;
    std::string why;
    bool ok = align_to_game(gg, &why);
    bool fallback = false;
    std::string auto_why = why;
    if (!ok && studio::manual_align_valid(g_manual)) {
        // 自动识别失败：有保存的手动档就直接按当前客户区换算兜底
        GameGeom frame;
        if (find_game(frame) && make_manual_geom(frame, g_manual, &gg)) {
            ok = true;
            fallback = true;
        }
    }
    if (ok && !adopt_game_layout(gg)) {
        ok = false;
        why = "对齐识别成功但无法重建绘制表面";
    }
    g_align_why = ok ? std::string() : why;
    if (ok) {
        g_align_retry_n = 0;
        g_align_gave_up = false;
        g_aligned_by_manual = fallback;
        if (fallback && g_log) {
            fprintf(g_log, "manual-align: fallback applied after auto-align fail: %s\n",
                    auto_why.c_str());
            fflush(g_log);
        }
        if (out) *out = gg;
    }
    // 尺寸变了但认不出键帽（结算/菜单/被挡）时保持隐藏：别拿旧尺寸的叠加层
    // 继续压着游戏——面板会盖暗键帽、错位的 HUD 也会让人以为"对齐失败了"。
    if (hid && (ok || !hide_on_fail)) ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    return ok;
}

// 游戏窗口会改分辨率、挪位置、最小化再恢复；玩家也可能先开程序后开游戏。
// 每 600ms 看一眼客户区几何：
//   - 只挪了位置 → 直接跟过去（不抓屏、不重烘，零闪烁）
//   - 尺寸变了（1600x900 → 1920x1080 这种）→ 重新实测键帽并重建窗口
//   - 还没对齐 → 只在游戏是前台窗口时重试，避免在别的程序上反复抓屏
void poll_game_window(i64 now) {
    // 设置页关掉「自动对齐」（--no-align）后：不抓屏、不自动重试、也不跟随窗口；
    // 启动按设计尺寸布局，想对齐仍可按绑定的「重新对齐」键手动触发一次。
    if (!g_app.want_align) return;
    if (g_manual_mode) return;       // 手动对齐中不轮询/不自动重测
    if (now < g_next_poll_us) return;
    g_next_poll_us = now + 600000;
    GameGeom cur;
    if (!find_game(cur)) return;

    if (g_L.aligned) {
        if (cur.hwnd == g_game.hwnd && cur.x == g_game.x && cur.y == g_game.y &&
            cur.w == g_game.w && cur.h == g_game.h) return;
        if (cur.w == g_game.w && cur.h == g_game.h) {
            if (g_app.sf.hwnd)
                SetWindowPos(g_app.sf.hwnd, HWND_TOPMOST, cur.x, cur.y, cur.w, cur.h,
                             SWP_NOACTIVATE);
            g_game = cur;
            if (g_log) {
                if (g_log_verbose)
                    fprintf(g_log, "track: game moved to (%d,%d), overlay follows\n", cur.x, cur.y);
                else
                    fprintf(g_log, "track: game moved, overlay follows\n");
                fflush(g_log);
            }
            return;
        }
        if (now < g_next_align_try_us) return;
        g_next_align_try_us = now + 1500000;
        const bool ok = realign_now(&g_game, true);
        if (g_log) {
            static std::string last_why;
            static i64 last_log_us = 0;
            if (ok || g_align_why != last_why || now - last_log_us > 5000000) {
                if (g_log_verbose)
                    fprintf(g_log, "track: game resized %dx%d@(%d,%d) -> realign=%d%s%s%s\n",
                            cur.w, cur.h, cur.x, cur.y, (int)ok, ok ? "" : " why=",
                            ok ? "" : g_align_why.c_str(),
                            ok ? "" : " [overlay hidden]");
                else
                    fprintf(g_log, "track: game resized -> realign=%d%s%s%s\n", (int)ok,
                            ok ? "" : " why=", ok ? "" : g_align_why.c_str(),
                            ok ? "" : " [overlay hidden]");
                fflush(g_log);
                last_why = ok ? std::string() : g_align_why;
                last_log_us = now;
            }
        }
        return;
    }

    if (GetForegroundWindow() != reinterpret_cast<HWND>(cur.hwnd))
        return;   // 游戏不在前台，别打扰别的程序
    if (g_align_retry_n >= kAutoAlignRetryMax) return;   // 重试用尽：等玩家手动按对齐键
    if (now < g_next_align_try_us) return;
    g_next_align_try_us = now + 1500000;
    const bool ok = realign_now(&g_game);
    if (!ok) {
        ++g_align_retry_n;
        if (g_align_retry_n >= kAutoAlignRetryMax) g_align_gave_up = true;
    }
    if (g_log) {
        static std::string last_why2;
        static i64 last_log_us2 = 0;
        if (ok || g_align_why != last_why2 || now - last_log_us2 > 5000000) {
            fprintf(g_log, "track: auto-align=%d%s%s\n", (int)ok, ok ? "" : " why=",
                    ok ? "" : g_align_why.c_str());
            fflush(g_log);
            last_why2 = ok ? std::string() : g_align_why;
            last_log_us2 = now;
        }
        if (g_align_gave_up) {
            fprintf(g_log,
                    "track: auto-align gave up after %d tries; press %s to realign manually\n",
                    g_align_retry_n, to_u8(studio::key_token(g_keys.realign)).c_str());
            fflush(g_log);
        }
    }
}

i64 song_us_at(i64 ts) {
    if (g_app.freeze_at >= 0) return g_app.freeze_at;   // 定格：用于逐像素核对渲染
    double el = g_app.played_us;
    if (g_app.running) {
        const i64 dt = ts > g_app.run_t0 ? ts - g_app.run_t0 : 0;
        el += (double)dt * g_app.speed;
    }
    return (i64)el - effective_lead_us(g_app.chart);
}

i64 song_us(i64 now) { return song_us_at(now); }

double accuracy() {
    // 分母用"已判定的音数"：中途看不会因为还没弹到而显得很低；
    // 结算时两者相等，读数一致。
    const int judged_n = g_app.count[kPerfect] + g_app.count[kGreat] + g_app.count[kGood] +
                         g_app.count[kMiss];
    if (!judged_n) return 0.0;
    const double hit =
        g_app.count[kPerfect] * 1.0 + g_app.count[kGreat] * 0.7 + g_app.count[kGood] * 0.4;
    return hit / judged_n * 100.0;
}

// 加载谱面后同步折叠信息：键数来自谱面本身（不再来自设置 / 命令行）。
// 手工合并组在运行时压缩成一条长按 Note（只改内存，不写 .xbgd）：
//   - 显示/判定：一条长按，玩家按一次即可；
//   - 注入：g_fold_units 保留组内每个成员的原始音级与时刻，按住期间逐键发。
void sync_fold_from_chart() {
    g_brick = g_app.chart.play_brick;
    g_stage = false;
    g_defense = false;
    g_merge_bars.clear();
    if (g_brick) {
        // 布谷接盘与折叠谱互斥：不走任何折叠归一 / 合并组压缩（x 头尾、原始音级保持原样）
        g_fold_keys = kFullKeys;
        g_fold_horiz = false;
        g_fold_units.clear();
        g_app.merged_bar.clear();
        return;
    }
    if (g_app.chart.fold_keys == 4 && g_app.chart.fold_defense) {
        // 布谷御环（fold: 4 + fold_style: defense）与折叠谱 / 布谷传说互斥：同样不走折叠归一 /
        // 合并长按单元；每个音只有一条独立事件（x 头尾为圆周角度），原始音级保持原样。
        g_defense = true;
        g_fold_keys = kFullKeys;
        g_fold_horiz = false;
        g_fold_units.clear();
        g_app.merged_bar.assign(g_app.chart.notes.size(), -1);
        return;
    }
    g_fold_keys = valid_fold_keys(g_app.chart.fold_keys) ? g_app.chart.fold_keys : kFullKeys;
    g_fold_horiz = (g_fold_keys == 2 && g_app.chart.fold_horizontal);
    g_stage = (g_fold_keys == 3 && g_app.chart.fold_stage);
    // 兜底：即使谱面绕过了解析层校验，越界显示轨也先归一到 0..fold_keys-1，
    // 避免跟弹层只监听 fold_keys 个物理键却存在永远按不到 / 画到轨道外的音符。
    if (g_fold_keys < kFullKeys) fold_normalize_views(g_app.chart);
    if (g_stage) {
        // 布谷传说：不走合并长按单元（谱面本身禁止 merge_group），view 仅表示来向
        g_fold_units.clear();
        g_app.merged_bar.assign(g_app.chart.notes.size(), -1);
        return;
    }
    g_fold_units = fold_collect_units(g_app.chart.notes.data(), g_app.chart.notes.size());

    // 演示模式按原始 7 轨直通，不压缩合并组；折叠谱的自动弹奏与手动跟弹一样
    // 合并成单条长按视图，由折叠注入路径按原始时刻逐键切换（judge_at / tick_fold_units）。
    if (g_fold_units.empty() || g_app.demo || (auto_play_armed() && !fold_active())) {
        g_app.merged_bar.assign(g_app.chart.notes.size(), -1);
        return;
    }
    const size_t n = g_app.chart.notes.size();
    std::vector<char> consumed(n, 0);
    std::vector<Note> view;
    std::vector<int> bar;        // 与 view 对齐：合并长条音符 -> 单元号，其余 -1
    view.reserve(n);
    bar.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        if (consumed[i]) continue;
        const Note& src = g_app.chart.notes[i];
        if (!note_merged(src)) { view.push_back(src); bar.push_back(-1); continue; }
        const int g = src.merge_group;
        // 防御：非法 / 越界 / 空槽组号按普通音符处理，避免索引 g_fold_units 越界
        if (g < 0 || g >= (int)g_fold_units.size() || g_fold_units[g].empty()) {
            Note plain = src;
            plain.merge_group = -1;
            view.push_back(plain);
            bar.push_back(-1);
            continue;
        }
        const FoldUnit& u = g_fold_units[g];
        Note m;
        m.lane = src.lane;          // 原始音级（显示颜色 / 编号用首音）
        m.view = note_view(src);    // 显示轨
        m.at = u.at;
        m.hold = std::max<i64>(u.end - u.at, kLongHoldUs + 1);  // 强制识别为长按
        m.merge_group = g;          // 保留组号：判定层据此启动逐键注入
        view.push_back(m);
        bar.push_back(g);
        for (size_t j : u.indices) consumed[j] = 1;
    }
    g_app.chart.notes.swap(view);
    g_app.chart.sort_notes();       // 稳定排序：合并长条仍在其首成员的位置，bar 与 notes 并行
    g_app.merged_bar.swap(bar);
    g_merge_bars.clear();
    for (size_t i = 0; i < g_app.merged_bar.size(); ++i)
        if (g_app.merged_bar[i] >= 0) g_merge_bars.push_back(i);
}

inline int note_display_lane(const Note& n);   // 下方定义：音符的显示轨（折叠后归并）

// 音符 i 若是运行时压缩出来的“合并长条”（merge_group 单元），返回其单元；否则 nullptr。
// 演示 / 非折叠自动弹奏不压缩合并组，merged_bar 全为 -1，这里自然返回 nullptr。
inline const FoldUnit* merge_bar_unit(size_t i) {
    if (i >= g_app.merged_bar.size()) return nullptr;
    const int g = g_app.merged_bar[i];
    if (g < 0 || g >= (int)g_fold_units.size() || g_fold_units[g].empty()) return nullptr;
    return &g_fold_units[g];
}

// 合并成员 k 的显示轨（合并前该音符画在哪条显示轨）：优先 views，兜底原始音级。
// 仅用于决定 2K 横向长条内小圆的行位（同组显示轨一致，实际都在长条所在轨）。
inline int merge_member_view(const FoldUnit& u, size_t k) {
    if (k < u.views.size()) return u.views[k];
    return k < u.lanes.size() ? u.lanes[k] : 0;
}

// 合并成员 k 的原始音级（0..6）：糖葫芦小圆的颜色与数字取它被合并前所在的原轨道，
// 而不是折叠后的显示轨（同一显示轨的成员也会呈现各自原来的颜色与编号）。
inline int merge_member_lane(const FoldUnit& u, size_t k) {
    const int lane = k < u.lanes.size() ? u.lanes[k] : 0;
    return lane < 0 ? 0 : (lane >= kLanes ? kLanes - 1 : lane);
}

// 合并长条的判定单位：条内每个原始音或同刻和弦（|Δat| ≤ kFoldChordUs 合为 1 个）各算 1 个单位。
// 返回从成员下标 start 开始、同刻批的下一批起始成员下标（即下一单位起点）。
inline size_t merge_unit_next_member(const FoldUnit& u, size_t start) {
    if (start >= u.ats.size()) return u.ats.size();
    const i64 t0 = u.ats[start];
    size_t k = start + 1;
    while (k < u.ats.size() && u.ats[k] <= t0 + kFoldChordUs) ++k;
    return k;
}
inline int merge_unit_count(const FoldUnit& u) {
    int n = 0;
    for (size_t k = 0; k < u.ats.size(); k = merge_unit_next_member(u, k)) ++n;
    return n;
}
inline size_t merge_unit_member_start(const FoldUnit& u, int ordinal) {
    size_t k = 0;
    for (int j = 0; j < ordinal && k < u.ats.size(); ++j) k = merge_unit_next_member(u, k);
    return k;
}
inline i64 merge_unit_time(const FoldUnit& u, int ordinal) {
    const size_t k = merge_unit_member_start(u, ordinal);
    return k < u.ats.size() ? u.ats[k] : u.at;
}

// 总判定单位数（合并长条按条内单位数计，其余每个音符 1 个单位）：HUD 音数 / 评级分母统一口径。
int total_judge_units() {
    int n = 0;
    for (size_t i = 0; i < g_app.chart.notes.size(); ++i) {
        if (const FoldUnit* u = merge_bar_unit(i)) n += merge_unit_count(*u);
        else n += 1;
    }
    return n;
}

void reset_session() {
    lane_sound_stop_all();          // 重开一局：先松开上一局可能仍按住的按键音
    remap_release_all();            // 改键映射注入的固定键也先松开
    if (g_brick) brick_reset();     // 布谷接盘：盘子回到活动区中央，清空自动发键状态
    if (g_stage) stage_reset();     // 布谷传说：盾牌朝首音来向，清空自动发键与反馈状态
    if (g_defense) defense_reset(); // 布谷御环：盾牌朝首音方向，清空自动发键与反馈状态
    g_key_icon = KeyIconFx{};       // 布谷快跑图标：回到下键（J 轨）并清空反馈状态
    g_app.judged.assign(g_app.chart.notes.size(), 0);
    g_app.holding.assign(g_app.chart.notes.size(), 0);
    g_app.head_grade.assign(g_app.chart.notes.size(), (signed char)kPerfect);
    g_app.merge_next.assign(g_app.chart.notes.size(), 0);
    g_app.merge_catch_grade.assign(g_app.chart.notes.size(), (signed char)kGood);
    g_miss_scan = 0;
    g_demo_scan = 0;
    g_stage_scan = 0;
    g_defense_scan = 0;
    g_brick_scan = 0;
    g_stage_slam_pending.clear();
    g_defense_slam_pending.clear();
    for (int l = 0; l < kLanes; ++l) g_holding_idx[l].clear();
    g_holding_all.clear();
    for (int l = 0; l < kLanes; ++l) {
        g_app.held[l] = false;
        g_unit_idx[l] = -1;
        g_unit_step[l] = 0;
        g_merge_fx_at[l] = 0;
    }
    fold_lifts_clear();
    for (int g = 0; g < studio::keys::GroupCount; ++g) {
        for (int s = 0; s < studio::keys::MaxGroupKeys; ++s) g_horiz_down[g][s] = false;
        g_group_active[g] = -1;
        g_group_order_n[g] = 0;
    }
    g_app.fx.clear();
    g_app.combo = g_app.max_combo = g_app.score = 0;
    for (int i = 0; i < kGradeCount; ++i) g_app.count[i] = 0;
    g_app.long_n = g_app.hold_full = g_app.hold_cut = 0;
    for (const Note& n : g_app.chart.notes)
        if (n.hold > kLongHoldUs) g_app.long_n++;
    const i64 t_reset = qpc_us();
    g_app.run_t0 = t_reset;
    g_app.played_us = 0.0;
    g_app.running = false;      // 先对齐并停在起点等玩家按「播放 / 暂停」键
    g_app.paused = false;
    g_app.finished = false;
    if (g_app.demo || auto_play_armed()) {
        g_app.running = true;   // 演示 / 自动弹奏自动开播
        lane_sound_prepare();   // 自动开播不经 start_playing：未对齐独立演奏仍须先打开采样输出
    }
    g_app.work_n = g_app.work_i = 0;
    for (double& v : g_app.sec_us) v = 0.0;
    g_app.frames = 0;
}

bool is_long_note(const Note& n) { return n.hold > kLongHoldUs; }

inline int note_display_lane(const Note& n);   // 下方定义：音符的显示轨（折叠后归并）

// holding 下标缓存维护：仅记录 g_app.holding[i] == 1 的音符，按显示轨分桶并维护全局活跃表。
// 所有对 g_app.holding 的写入统一走 hold_begin / hold_end，避免直接赋值漏维护索引。
void hold_index_add(size_t i) {
    const int l = note_display_lane(g_app.chart.notes[i]);
    if (l >= 0 && l < kLanes) g_holding_idx[l].push_back(i);
    g_holding_all.push_back(i);
}
void hold_index_remove(size_t i) {
    const int l = note_display_lane(g_app.chart.notes[i]);
    if (l >= 0 && l < kLanes) {
        auto& v = g_holding_idx[l];
        for (auto it = v.begin(); it != v.end(); ++it)
            if (*it == i) { v.erase(it); break; }
    }
    for (auto it = g_holding_all.begin(); it != g_holding_all.end(); ++it)
        if (*it == i) { g_holding_all.erase(it); break; }
}
inline void hold_begin(size_t i) {
    if (i >= g_app.holding.size() || g_app.holding[i]) return;
    g_app.holding[i] = 1;
    hold_index_add(i);
}
inline void hold_end(size_t i) {
    if (i >= g_app.holding.size() || !g_app.holding[i]) return;
    g_app.holding[i] = 0;
    hold_index_remove(i);
}

// 连击光环里程碑间隔（布谷传说中央图标与布谷快跑键帽图标共用）
constexpr int kComboAuraStep = 25;

// 计分与连击的唯一出口：单音在按下时结算，长按在松手/走完时结算。
// icon_fx = false：长音尾部结算不再触发布谷快跑图标脉冲（长音只在头部响应一次）。
void award(int lane, int grade, bool icon_fx = true) {
    g_app.count[grade]++;
    if (grade == kMiss) {
        g_app.combo = 0;
    } else {
        g_app.combo++;
        if (g_app.combo > g_app.max_combo) g_app.max_combo = g_app.combo;
    }
    g_app.score += grade == kPerfect ? 1000 : (grade == kGreat ? 600 : (grade == kGood ? 300 : 0));
    const i64 t_fx = qpc_us();
    g_app.fx.push_back(Fx{lane, grade, t_fx});
    if (horizontal_active()) {
        // 布谷快跑图标位置只由按键驱动（press_lane），这里仅做命中 / MISS 特效。
        // 单音在按下时脉冲；长音只在头部响应（judge_at 里直接置 pulse_t0），
        // 尾部结算（icon_fx=false）不再补脉冲，仅保留 MISS 红闪与连击光环。
        if (grade == kMiss) {
            g_key_icon.miss_t0 = t_fx;
        } else {
            if (icon_fx) g_key_icon.pulse_t0 = t_fx;
            if (g_app.combo > 0 && g_app.combo % kComboAuraStep == 0)
                g_key_icon.aura_t0 = t_fx;
        }
    }
}

void finish_hold(int i, int grade) {
    hold_end((size_t)i);
    g_app.judged[i] = 1;
    award(note_display_lane(g_app.chart.notes[i]), grade, false);   // 长音尾部不补脉冲
}

// 松手：余量 = (at + hold) - now，越大说明松得越早
void release_hold(int i, i64 tj) {
    const JudgeWindow& w = jw();
    const Note& n = g_app.chart.notes[i];
    const i64 remain = (n.at + n.hold) - tj;
    int grade = g_app.head_grade[i];
    if (remain > std::min<i64>(w.hold_miss_cap, n.hold * w.hold_miss_pct / 100)) grade = kMiss;
    else if (remain > w.hold_great) grade = kGreat;
    if (remain > 0) g_app.hold_cut++;
    else g_app.hold_full++;
    finish_hold(i, grade);
}

// 合并长条松手（含掉键兜底）：逐单位结算，而非整条判 MISS。
//   · 先把松手时刻前已到点的单位按当前按住档位结算（按住期间已经吃掉的部分照算）；
//   · “松手部分” = 紧接的下一未结算单位 → 立即判 MISS；
//   · 其余未结算单位保留在长条里：之后可再按续接（后续判 GOOD），或各自过期 MISS。
void release_merged_note(int i, i64 tj) {
    if (!g_app.holding[i]) return;
    const FoldUnit* u = merge_bar_unit((size_t)i);
    if (!u) return;
    const Note& n = g_app.chart.notes[(size_t)i];
    const int disp = note_display_lane(n);
    const int M = merge_unit_count(*u);
    const int cg = (int)g_app.merge_catch_grade[i];
    hold_end((size_t)i);
    while (g_app.merge_next[i] < M && merge_unit_time(*u, g_app.merge_next[i]) <= tj) {
        award(disp, cg, false);
        g_app.merge_next[i]++;
    }
    if (g_app.merge_next[i] < M) {
        award(disp, kMiss, false);      // 松手部分判 MISS
        g_app.merge_next[i]++;
    }
    if (tj >= n.at + n.hold) g_app.hold_full++;
    else g_app.hold_cut++;
    if (g_app.merge_next[i] >= M) g_app.judged[i] = 1;
}

// 显示轨：折叠谱读谱面自带的 view（编辑期转换写入、玩家可改）；普通谱 view=-1 回退到 lane。
// 折叠谱的自动弹奏与手动跟弹走同一套折叠显示与判定；仅演示模式按原始 7 轨直通。
inline bool note_on_display(const Note& n, int disp) {
    return note_display_lane(n) == disp;
}

inline int note_display_lane(const Note& n) {
    if (g_app.demo) return n.lane;
    return note_view(n);   // view>=0 用它；普通谱 view=-1 → lane
}

// 合并长条续接（头部已错过 / 中途松手后，长条与判定区仍重叠时再次按下）：
//   · 已过期单位各自判 MISS；
//   · 第一个没过期的单位及之后全部判 GOOD：当前已到点的立即结算，未到点的按住期间到点逐个结算；
//   · 在两条小圆之间按下时，从即将到来的下一个单位起算。
// 返回 true 表示已接上（注入 / 发声由本函数与调用方 press_lane 处理）。
bool catch_merged_continuation(size_t i, int disp, i64 tj) {
    const FoldUnit* u = merge_bar_unit(i);
    if (!u) return false;
    const Note& n = g_app.chart.notes[i];
    const i64 good = jw().good;
    const int M = merge_unit_count(*u);
    int& next = g_app.merge_next[i];
    while (next < M && merge_unit_time(*u, next) + good < tj) {
        award(disp, kMiss, false);
        ++next;
    }
    if (next >= M) {
        g_app.judged[i] = 1;        // 全部过期：无可续接
        return false;
    }
    const int first_ord = next;
    const size_t step = merge_unit_member_start(*u, first_ord);
    hold_begin(i);
    g_app.head_grade[i] = (signed char)kGood;
    g_app.merge_catch_grade[i] = (signed char)kGood;   // 续接后的后续单位一律 GOOD
    int lanes[kLanes] = {};
    const int cnt = fold_unit_group_lanes(*u, step, lanes);
    unsigned mask = 0;
    for (int j = 0; j < cnt; ++j) mask |= 1u << lanes[j];
    while (next < M && merge_unit_time(*u, next) <= tj) {
        award(disp, kGood, false);   // 判定区重叠时已到点、尚未过期：立即 GOOD
        ++next;
    }
    if (display_folded() && n.merge_group >= 0 && n.merge_group < (int)g_fold_units.size()) {
        // 折叠注入：从接住的这个单位起，向游戏补发对应的原始键
        g_unit_idx[disp] = n.merge_group;
        g_unit_step[disp] = step;
        fold_switch_lanes(disp, lanes, cnt);
    }
    g_press_lanes_mask[disp] = mask;
    if (horizontal_active()) {
        g_key_icon.pulse_t0 = qpc_us();
        g_merge_fx_at[disp & 1] = merge_unit_time(*u, first_ord);
    }
    return true;
}

void judge_at(int disp, i64 tj) {
    g_press_lanes_mask[disp] = 0;      // 本次按下命中的原始音级（发声用）
    const JudgeWindow& w = jw();
    const std::vector<Note>& notes = g_app.chart.notes;
    const size_t ncount = notes.size();
    // notes 按 at 升序：只扫描 [tj-good, tj+good] 窗口内的音符（二分定位起点），
    // 长谱下判定不再每按一次就遍历全谱。
    const i64 win_lo = tj - w.good;
    const i64 win_hi = tj + w.good;
    size_t scan = 0;
    {
        size_t lo = 0, hi = ncount;
        while (lo < hi) {
            const size_t mid = lo + (hi - lo) / 2;
            if (notes[mid].at < win_lo) lo = mid + 1;
            else hi = mid;
        }
        scan = lo;
    }
    int best = -1;
    i64 bestd = 0;
    for (size_t i = scan; i < ncount; ++i) {
        const Note& n = notes[i];
        if (n.at > win_hi) break;
        if (g_app.judged[i] || g_app.holding[i]) continue;
        if (!note_on_display(n, disp)) continue;
        // 头部已结算的合并长条（错过 / 松手）不再走头部判定，统一由下方续接路径处理
        if (merge_bar_unit(i) && g_app.merge_next[i] > 0) continue;
        const i64 d = n.at >= tj ? n.at - tj : tj - n.at;
        if (best < 0 || d < bestd) { best = (int)i; bestd = d; }
    }
    if (best < 0 || bestd > w.good) {
        // 合并长条续接：头部已错过 / 中途松手后，长条仍与判定区重叠时可在任意时刻按下接上；
        // 在两条小圆之间按下时用即将到来的后面部分（已过期单位先记 MISS）。
        size_t pick = (size_t)-1;
        i64 pick_t = 0;
        for (size_t i : g_merge_bars) {
            if (g_app.judged[i] || g_app.holding[i]) continue;
            const Note& n = notes[i];
            if (!note_on_display(n, disp)) continue;
            if (g_app.merge_next[i] <= 0) continue;   // 头部尚未错过：等头部时间窗处理
            const FoldUnit* u = merge_bar_unit(i);
            if (!u) continue;
            const int M = merge_unit_count(*u);
            if (g_app.merge_next[i] >= M) continue;
            if (tj < n.at || tj > n.at + n.hold) continue;   // 长条与判定区有重叠
            int k = g_app.merge_next[i];
            while (k < M && merge_unit_time(*u, k) + w.good < tj) ++k;   // 跳过已过期单位
            if (k >= M) continue;
            const i64 t = merge_unit_time(*u, k);
            if (pick == (size_t)-1 || t < pick_t) { pick = i; pick_t = t; }
        }
        if (pick != (size_t)-1) catch_merged_continuation(pick, disp, tj);
        return;
    }

    const Note& hit_note = notes[best];
    const int grade = bestd <= w.perfect ? kPerfect : (bestd <= w.great ? kGreat : kGood);
    // 分组判定只在"显示折叠"时成立：非折叠显示（普通 7 键谱 / 演示）按原始 7 轨直通，
    // 不能再用 fold_active() 把原始轨上的同刻音当折叠和弦并进同一次按下。
    const bool group_chord = display_folded();

    // 折叠后一条显示轨可能承载多个原始音：只把"同刻且同轨"的音并进这次按下。
    // 单音命中绝不带出同轨另一个未命中音；非折叠模式仍只判 best 一个音。
    int hit_lanes[kLanes] = {};
    int hit_cnt = 0;
    unsigned hit_mask = 0;
    const i64 chord_lo = hit_note.at - kFoldChordUs;
    const i64 chord_hi = hit_note.at + kFoldChordUs;
    size_t chord_scan = 0;
    {
        size_t lo = 0, hi = ncount;
        while (lo < hi) {
            const size_t mid = lo + (hi - lo) / 2;
            if (notes[mid].at < chord_lo) lo = mid + 1;
            else hi = mid;
        }
        chord_scan = lo;
    }
    for (size_t i = chord_scan; i < ncount; ++i) {
        const Note& n = notes[i];
        if (n.at > chord_hi) break;
        if (g_app.judged[i] || g_app.holding[i]) continue;
        if (!note_on_display(n, disp)) continue;
        if (!group_chord && i != (size_t)best) continue;
        const i64 dt = n.at >= hit_note.at ? n.at - hit_note.at : hit_note.at - n.at;
        if (dt > kFoldChordUs) continue;
        if (merge_bar_unit(i) && g_app.merge_next[i] > 0) continue;   // 头部已结算的合并长条不重复判头

        if (is_long_note(n)) {
            if (const FoldUnit* mb = merge_bar_unit(i)) {
                // 合并长条：头部（首音/首和弦）作为一个判定单位立即按档位结算；
                // 后续同刻归为一个单位的和弦成员不再单独计分；后续单位按住期间逐个继承头部档位。
                hold_begin(i);
                g_app.head_grade[i] = (signed char)grade;
                g_app.merge_catch_grade[i] = (signed char)grade;
                g_app.merge_next[i] = 1;
                award(disp, grade, true);
                if (horizontal_active())
                    g_merge_fx_at[disp & 1] = mb->ats.front();
            } else {
                // 长按头部只定"起步档位"，不立刻计分，但折叠模式仍要注入原始键。
                hold_begin(i);
                g_app.head_grade[i] = (signed char)grade;
                // 布谷快跑：长音只在头部响应一次（尾部结算不补脉冲）。
                if (horizontal_active()) {
                    g_key_icon.pulse_t0 = qpc_us();
                }
            }
        } else {
            g_app.judged[i] = 1;
            // 每个命中单音各记一次判定：折叠后同轨同刻的和弦按音符逐个计分
            award(disp, grade);
        }
        if (hit_cnt < kLanes) hit_lanes[hit_cnt++] = n.lane;
        hit_mask |= 1u << n.lane;
    }

    const int group = hit_note.merge_group;
    if (display_folded() && group >= 0 && group < (int)g_fold_units.size() &&
        !g_fold_units[group].empty()) {
        // 手工合并单元：按下时注入首音，之后由 tick_fold_units 按谱面原始时刻逐键切换。
        const FoldUnit& u = g_fold_units[group];
        int lanes[kLanes] = {};
        const int cnt = fold_unit_group_lanes(u, 0, lanes);
        g_unit_idx[disp] = group;
        g_unit_step[disp] = 0;
        fold_switch_lanes(disp, lanes, cnt);
        g_press_lanes_mask[disp] = 0;
        for (int j = 0; j < cnt; ++j) g_press_lanes_mask[disp] |= 1u << lanes[j];
    } else if (display_folded()) {
        int inject_lanes[kLanes] = {};
        const int inject_cnt = fold_hit_lanes(hit_lanes, hit_cnt, inject_lanes);
        fold_inject_lanes(disp, inject_lanes, inject_cnt, true);
        g_press_lanes_mask[disp] = hit_mask;
        // 手动跟弹：为每个已注入的原始音级安排提前抬键——在谱面下一个同音级音符到达前
        // kInjMaxRegapUs 松开当前注入键，让同键连音（折叠后常落在另一条显示轨上）之间有
        // 真实抬起间隙；没有下一同音级音符时留到玩家松手。自动弹奏由主循环定时抬键。
        if (!g_app.demo && !auto_play_armed()) {
            for (int j = 0; j < inject_cnt; ++j) {
                const int lane = inject_lanes[j];
                i64 next_at = -1;
                for (size_t k = (size_t)best + 1; k < ncount; ++k) {
                    const Note& nn = notes[k];
                    if (nn.at <= hit_note.at + kFoldChordUs) continue;   // 同刻和弦不算下一音
                    if (nn.lane == lane) { next_at = nn.at; break; }
                }
                if (next_at > 0) {
                    g_fold_lift_at[lane] = std::max(tj + 1000, next_at - kInjMaxRegapUs);
                    g_fold_lift_owner[lane] = disp;
                } else {
                    g_fold_lift_at[lane] = 0;
                    g_fold_lift_owner[lane] = -1;
                }
            }
        }
    } else {
        // 非折叠显示（普通 7 键谱 / 演示）：只记录命中原始音级供发声用，不做折叠映射注入
        g_press_lanes_mask[disp] = hit_mask;
    }
}

void press_lane(int disp, i64 tj) {
    if (!g_app.running) {
        // 等待开始 / 已结束：不判定也不记按住。
        // 暂停中：只给"仍处于 holding 的显示轨"同步重新按住态（不判定、不注入），
        // 恢复后按剩余时长续算；没有长条在按住时不接受新按键，避免暂停中误触卡住。
        if (g_app.paused && !g_app.finished && !g_app.held[disp]) {
            const bool has_hold =
                disp >= 0 && disp < kLanes && !g_holding_idx[disp].empty();
            if (has_hold) {
                g_app.held[disp] = true;
                g_app.press_t[disp] = tj;
            }
        }
        return;
    }
    if (g_app.held[disp]) return;          // 自动重复的 keydown 不算新按下
    g_app.held[disp] = true;
    g_app.press_t[disp] = tj;
    if (horizontal_active()) {
        // 布谷快跑：图标是接音的手，响应键盘而不是响应音符——
        // 按上键（显示轨 0 / F 轨）图标滑到上键帽，按下键（显示轨 1 / J 轨）滑到下键帽；
        // 每次新按下都给一次轻微响应（没有音符的空按同样生效，与键帽按下反馈对应）
        g_key_icon.tap_t0 = qpc_us();
        const int row = disp & 1;
        if (row != g_key_icon.row) {
            g_key_icon.from = g_key_icon.row;
            g_key_icon.row = row;
            // 动画用墙钟时间：tj 是歌曲时间（相对曲首），与绘制里的 now（qpc_us）不同基，
            // 写 tj 会让 now - move_t0 直接超过时长而被判成"动画已结束"→瞬切。
            g_key_icon.move_t0 = qpc_us();
        }
    }
    judge_at(disp, tj);
    // 未对齐独立打谱时按键发声。折叠谱按命中原音的原始音级发声
    // （与轨道数字/颜色对应的原轨道音）；空按回退到物理键本身音高。
    if (lane_sound_on()) {
        const unsigned prev_sounding = g_lane_sound.sounding_mask();
        const int phys = display_folded() ? fold_key_index(disp) : disp;
        const unsigned pressed = lane_sound_press_mask(g_press_lanes_mask[disp], phys);
        g_sound_want[disp] = pressed;
        lane_sound_sync();
        // 同一原始音级若已被别的显示轨按着，新按下仍应重新起音（并抢占其余键位声部）
        lane_sound_retrigger_overlap(prev_sounding, pressed);
    }
}

void release_lane(int disp, i64 tj) {
    if (g_sound_want[disp]) {           // 松开显示轨：停掉该轨当前发声音
        g_sound_want[disp] = 0;
        lane_sound_sync();
    }
    if (!g_app.held[disp]) return;
    g_app.held[disp] = false;
    fold_release_injected(disp);           // 松开显示轨：释放折叠注入的原始键
    g_unit_idx[disp] = -1;                 // 合并单元提前松手：停止内部逐键切换
    g_unit_step[disp] = 0;
    if (!g_app.running) return;
    if (disp < 0 || disp >= kLanes) return;
    // 只遍历该显示轨的活跃长音缓存（反向遍历以兼容循环内移除自身）
    auto& active = g_holding_idx[disp];
    for (size_t k = active.size(); k-- > 0;) {
        const size_t i = active[k];
        if (!g_app.holding[i]) continue;
        if (!note_on_display(g_app.chart.notes[i], disp)) continue;
        if (merge_bar_unit(i)) release_merged_note((int)i, tj);
        else release_hold((int)i, tj);
    }
}

// 组内按下顺序维护：touch 把槽位移到末尾（最后按下），remove 移除槽位
void group_order_touch(int g, int slot) {
    int* ord = g_group_order[g];
    int& n = g_group_order_n[g];
    for (int i = 0; i < n; ++i) {
        if (ord[i] != slot) continue;
        for (int j = i; j + 1 < n; ++j) ord[j] = ord[j + 1];
        --n;
        break;
    }
    if (n < studio::keys::MaxGroupKeys) ord[n++] = slot;
}
void group_order_remove(int g, int slot) {
    int* ord = g_group_order[g];
    int& n = g_group_order_n[g];
    for (int i = 0; i < n; ++i) {
        if (ord[i] != slot) continue;
        for (int j = i; j + 1 < n; ++j) ord[j] = ord[j + 1];
        --n;
        break;
    }
}

// 键组物理键事件：按显示轨归并组内多键（2K：F 轨组 / J 轨组；1K：单组最多 8 键）。
// 每组同一时刻只有一个「生效键」：
//   · 按下：同轨旧键还按着就按同组新键 → 先断开旧键（释放显示轨，长按在此结算），
//     再立刻重新按下新键 —— 同轨连续音不必等旧键完全松开，按 J 还没抬就按 K 也算 K 按下。
//   · 抬起：只有生效键抬起才释放显示轨；已被新键断开的旧键抬起不再影响显示轨。
//   · 键盘自动重复（同一物理键重复 down）忽略。返回 true 表示 vk 已归属激活键组（调用方不再走普通轨道匹配）。
bool group_key_event(int vk, bool down, i64 te) {
    int lane = -1, slot = -1;
    const int g = key_group_lookup(vk, &lane, &slot);
    if (g < 0 || lane < 0 || slot < 0 || slot >= studio::keys::MaxGroupKeys) return false;
    if (down) {
        if (g_horiz_down[g][slot]) return true;        // 自动重复（含已被新键断开的旧键）
        g_horiz_down[g][slot] = true;
        group_order_touch(g, slot);
        const int prev = g_group_active[g];
        g_group_active[g] = slot;
        if (prev >= 0 && prev != slot) {
            // 同轨旧键还没松开就按了新键：断开旧键（释放显示轨），随后立刻重新按下新键
            release_lane(lane, te);
        }
        press_lane(lane, te);
    } else {
        const bool isActive = (g_group_active[g] == slot);
        const bool wasDown = g_horiz_down[g][slot];
        g_horiz_down[g][slot] = false;
        group_order_remove(g, slot);
        if (isActive) {
            g_group_active[g] = -1;
            release_lane(lane, te);                    // 生效键抬起：释放显示轨
        } else if (!wasDown && g_group_active[g] < 0) {
            // 未登记按下的键抬起（手动对齐时按键不进键组）：兜底清掉可能残留的按住态
            release_lane(lane, te);
        }
    }
    return true;
}

// 每帧收口：松手（含丢失 keyup 的兜底）与"按满整条"两种结局
void tick_holds(i64 tj) {
    // 只遍历全局活跃长音下标（反向遍历以兼容循环内移除自身），不再全谱扫描
    for (size_t k = g_holding_all.size(); k-- > 0;) {
        const size_t i = g_holding_all[k];
        if (!g_app.holding[i]) continue;
        if (merge_bar_unit(i)) continue;   // 合并长条由 tick_merge_bars 逐单位处理
        const Note& n = g_app.chart.notes[i];
        if (!g_app.held[note_display_lane(n)]) { release_hold((int)i, tj); continue; }
        if (tj >= n.at + n.hold) {
            g_app.hold_full++;
            finish_hold((int)i, g_app.head_grade[i]);
        }
    }
}

// 合并长条每帧收口（逐单位结算）：
//   · 按住期间：到点的未结算单位逐个结算（沿用 merge_catch_grade：正常接头部 = 头部档位，续接 = GOOD），
//     全部单位结算完仍保持按住直到条尾；条尾到达才结束整条；
//   · 未按住：过了各自判定窗（at + good）仍未结算的单位各自记 MISS（一直不按就每个单位各记一次 MISS）；
//   · 全部单位都结算完（且未按住）→ 整条结束隐藏。
void tick_merge_bars(i64 tj) {
    const i64 good = jw().good;
    for (size_t i : g_merge_bars) {
        if (g_app.judged[i]) continue;
        const FoldUnit* u = merge_bar_unit(i);
        if (!u) continue;
        const Note& n = g_app.chart.notes[i];
        const int disp = note_display_lane(n);
        const int M = merge_unit_count(*u);
        if (g_app.holding[i]) {
            if (!g_app.held[disp]) {            // keyup 丢失兜底：按松手处理
                release_merged_note((int)i, tj);
                continue;
            }
            const int cg = (int)g_app.merge_catch_grade[i];
            while (g_app.merge_next[i] < M && merge_unit_time(*u, g_app.merge_next[i]) <= tj) {
                award(disp, cg, false);
                g_app.merge_next[i]++;
            }
            if (tj >= n.at + n.hold) {
                hold_end(i);
                g_app.judged[i] = 1;
                g_app.hold_full++;
            }
            continue;
        }
        while (g_app.merge_next[i] < M && merge_unit_time(*u, g_app.merge_next[i]) + good < tj) {
            award(disp, kMiss, false);
            g_app.merge_next[i]++;
        }
        if (g_app.merge_next[i] >= M) g_app.judged[i] = 1;
    }
}

// 合并单元内部：玩家一直按住显示轨，程序按谱面原始时刻逐键切换注入。
// 视觉/判定只需一次长按，游戏收到的仍是谱面里手工合并的那串原始按键。
// 布谷快跑合并长条（糖葫芦）：按住期间条内原音节逐个滑到判定点被"吃掉"时，
// 图标与应用图标脉冲一次（头部由 judge_at 触发；同刻和弦合一，不重复响应）。
// 只看歌曲时刻 s_draw，不依赖注入 / 发声开关，未对齐独立演奏同样生效。
void tick_merge_bar_fx(i64 s_draw) {
    if (!horizontal_active()) return;
    bool hit = false;
    for (int disp = 0; disp < kLanes; ++disp) {
        const FoldUnit* u = nullptr;
        for (size_t i : g_holding_idx[disp])
            if ((u = merge_bar_unit(i)) != nullptr) break;
        if (!u || !g_app.held[disp]) continue;
        for (size_t k = 1; k < u->ats.size(); ++k) {
            const i64 at = u->ats[k];
            const i64 last = g_merge_fx_at[disp];
            if (at <= last) continue;                  // 已响应过（含头部已计入的）
            if (at <= last + kFoldChordUs) {           // 与上一批同刻的和弦：并入上一批
                g_merge_fx_at[disp] = at;
                continue;
            }
            if (at > s_draw) break;                    // 还没滑到判定点
            g_merge_fx_at[disp] = at;
            hit = true;
        }
    }
    if (hit) g_key_icon.pulse_t0 = qpc_us();
}

void tick_fold_units(i64 tj) {
    const bool inject = fold_inject_armed();
    const bool sound = lane_sound_on();
    if (!inject && !sound) return;
    const int nkeys = display_keys();
    for (int disp = 0; disp < nkeys; ++disp) {
        const int group = g_unit_idx[disp];
        if (group < 0 || group >= (int)g_fold_units.size()) continue;
        const FoldUnit& u = g_fold_units[group];
        size_t step = g_unit_step[disp];
        if (step >= u.ats.size()) { g_unit_idx[disp] = -1; continue; }

        while (true) {
            size_t next = step + 1;
            while (next < u.ats.size() && u.ats[next] <= u.ats[step] + kFoldChordUs)
                ++next;                      // 同刻原始音属于同一批，不重复切换
            if (next >= u.ats.size() || tj < u.ats[next]) break;
            step = next;
            int lanes[kLanes] = {};
            const int cnt = fold_unit_group_lanes(u, step, lanes);
            if (inject) fold_switch_lanes(disp, lanes, cnt);
            if (sound) {
                // 合并长按内部切到下一个原音时，独立打谱的发声也跟着换原始音级。
                // 连续成员原始音级相同（如 1-1-1）时掩码不变，set_mask 不会重新起音，
                // 需对仍在新掩码里的已发声音显式 retrigger，否则多个音会被拖成一个长音。
                const unsigned prev_sounding = g_lane_sound.sounding_mask();
                unsigned m = 0;
                for (int j = 0; j < cnt; ++j) m |= 1u << lanes[j];
                g_sound_want[disp] = m;
                lane_sound_sync();
                lane_sound_retrigger_overlap(prev_sounding, m);
            }
        }
        g_unit_step[disp] = step;

        // 注入键按步提前抬起（Bugu Tunes 竖笛时值规则，见 inject_release_us）：当前步在
        // 结束前 gap 松开注入键，下一步同键在原始时刻按下时便有真实抬起间隙；显示轨仍按住、
        // 判定不变。最后一步的结束即单元结尾 u.end。
        if (inject && tj < u.end) {
            size_t next = step + 1;
            while (next < u.ats.size() && u.ats[next] <= u.ats[step] + kFoldChordUs)
                ++next;                      // 同刻原始音属于同一批，不重复切换
            const i64 step_end = next < u.ats.size() ? u.ats[next] : u.end;
            // 手动跟弹可能晚按（press_t 晚于谱面时刻）：本步注入键实际按下不早于 press_t，
            // 提前抬键以它为起点算，避免晚按后刚按下就到点被松开。
            const i64 step_down = std::max(u.ats[step], g_app.press_t[disp]);
            if (tj >= inject_release_us(step_down, step_end))
                fold_release_injected(disp);
        }

        if (tj >= u.end) {
            fold_release_injected(disp);     // 单元最后一个音结束，不再向游戏按键
            g_unit_idx[disp] = -1;
        }
    }
}

// 恢复演奏时把暂停前仍按住的轨道重新注入游戏（暂停时已松开注入键，保持游戏侧状态一致）。
void resume_injections() {
    // 非折叠的自动弹奏走 auto_press；折叠谱自动弹奏与手动跟弹统一由下方折叠注入恢复
    if (auto_play_armed() && !display_folded()) {
        for (int l = 0; l < kLanes; ++l)
            if (g_app.held[l]) auto_press(l);
    }
    // 普通 7 轨改键映射：暂停时释放过注入键，恢复时按物理键仍按住的状态补发固定键
    if (remap_armed()) {
        for (int l = 0; l < kLanes; ++l) {
            if (g_keys.lane[l] == studio::keys::kGameLaneKeys[l]) continue;
            if ((GetAsyncKeyState(g_keys.lane[l]) & 0x8000) == 0) continue;
            g_remap_down[l] = true;
            inject_key_raw(studio::keys::kGameLaneKeys[l], true);
        }
    }
    if (!fold_inject_armed()) return;
    const int nkeys = display_keys();
    for (int disp = 0; disp < nkeys; ++disp) {
        if (!g_app.held[disp]) continue;
        int lanes[kLanes] = {};
        int cnt = 0;
        const int group = g_unit_idx[disp];
        if (group >= 0 && group < (int)g_fold_units.size() && !g_fold_units[group].empty()) {
            cnt = fold_unit_group_lanes(g_fold_units[group], g_unit_step[disp], lanes);
        } else {
            for (int l = 0; l < kLanes; ++l)
                if (g_press_lanes_mask[disp] & (1u << l)) lanes[cnt++] = l;
        }
        if (cnt > 0) fold_inject_lanes(disp, lanes, cnt, true);
    }
}

// 暂停时 lane_sound_stop_all() 清空了 g_sound_want[]；恢复滚动时按仍按住的显示轨
// 重建发声掩码并同步，否则未对齐独立演奏中「按住长条 → 暂停 → 继续」会按键无声。
// 合并长按进行中按当前步的原始音级发声；普通按住沿用按下时命中的音级（空按回退物理键）。
void resume_lane_sound() {
    if (!lane_sound_on()) return;
    const int nkeys = display_keys();
    for (int d = 0; d < nkeys; ++d) {
        if (!g_app.held[d]) {
            g_sound_want[d] = 0;
            continue;
        }
        unsigned m = 0;
        const int group = g_unit_idx[d];
        if (group >= 0 && group < (int)g_fold_units.size() && !g_fold_units[group].empty()) {
            const FoldUnit& u = g_fold_units[group];
            const size_t step = g_unit_step[d] < u.ats.size() ? g_unit_step[d] : 0;
            int lanes[kLanes] = {};
            const int cnt = fold_unit_group_lanes(u, step, lanes);
            for (int j = 0; j < cnt; ++j) m |= 1u << lanes[j];
        }
        if (!m) {
            const int phys = display_folded() ? fold_key_index(d) : d;
            m = lane_sound_press_mask(g_press_lanes_mask[d], phys);
        }
        g_sound_want[d] = m;
    }
    lane_sound_sync();
}

// 开始 / 继续滚动：之后 song_us 才随时间推进。
void start_playing(i64 now) {
    g_app.run_t0 = now;
    g_app.running = true;
    g_app.paused = false;
    lane_sound_prepare();            // 未对齐独立打谱：先打开采样输出，首键即响
    resume_lane_sound();             // 暂停时清空的按键发声按仍按住轨道重建
    resume_injections();             // 从暂停恢复：把仍按住的轨道重新注入游戏
}

// 暂停：只松开注入键与按键音、冻结时钟，保留 held / holding 状态（paused 标记），
// 恢复后按剩余时长续算——暂停本身不能当成提前松手（否则长按会被判 MISS 并断连击）。
void pause_playing(i64 now) {
    if (!g_app.running) return;
    for (int l = 0; l < kLanes; ++l) {
        if (!g_app.held[l]) continue;
        fold_release_injected(l);    // 释放折叠映射注入的原始键
        auto_release(l);             // 释放自动弹奏注入的键
    }
    if (auto_play_armed()) auto_release_all();   // 兜底：未 held 的残留注入键也一并松开
    remap_release_all();             // 普通 7 轨改键映射：暂停先松开固定键，恢复时按物理键重发
    brick_release_all_injected();    // 布谷接盘：暂停先松开已注入的原键，恢复后按住中的长条会补发
    stage_release_all_injected();    // 布谷传说：暂停先松开已注入的原键，恢复后按住中的长条会补发
    defense_release_all_injected();  // 布谷御环：暂停先松开已注入的原键，恢复后按住中的长条会补发
    lane_sound_stop_all();           // 暂停时按住音的按键全部停声
    g_app.played_us += (double)(now - g_app.run_t0) * g_app.speed;
    g_app.running = false;
    g_app.paused = true;
    g_app.run_t0 = now;
}

// 按键队列溢出（卡顿后事件回灌）丢弃了最旧事件：以物理键盘状态为准重同步按住态，
// 重点兜住"丢了 keyup 导致长按卡住 / 误算按满"的情况。
void resync_held_keys() {
    if (g_manual_mode) {
        for (int l = 0; l < kLanes; ++l)
            if (g_app.held[l]) release_lane(l, 0);
        return;
    }
    if (g_app.demo || auto_play_armed()) return;   // 演示 / 自动弹奏不走物理键盘按住态
    const i64 now = qpc_us();
    const i64 tj = song_us_at(now) - (i64)(g_app.judge_ms * 1000.0);
    if (key_groups_active()) {
        // 键组（2K 两组 / 1K 单组）：物理电平以实际键态为准，生效键优先沿用原槽位；
        // 失效时按组内按下顺序取最后一个仍按住的键（与按下时「最后按下的键生效」一致）。
        const int g_first = (g_fold_keys == 2) ? 0 : studio::keys::Group1K;
        const int g_num   = (g_fold_keys == 2) ? studio::keys::HorizLaneCount : 1;
        for (int g = g_first; g < g_first + g_num; ++g) {
            const int lane = (g_fold_keys == 2) ? g : 0;
            const int n = g_keys.group_count(g);
            const int keep = g_group_active[g];
            bool keepDown = false;
            for (int s = 0; s < studio::keys::MaxGroupKeys; ++s) {
                const bool d = s < n && (GetAsyncKeyState(g_keys.group_key(g, s)) & 0x8000) != 0;
                g_horiz_down[g][s] = d;
                if (s == keep && d) keepDown = true;
            }
            int active = keepDown ? keep : -1;
            if (active < 0) {
                for (int i = g_group_order_n[g] - 1; i >= 0; --i) {
                    const int s = g_group_order[g][i];
                    if (s >= 0 && s < studio::keys::MaxGroupKeys && g_horiz_down[g][s]) {
                        active = s;
                        break;
                    }
                }
            }
            if (active < 0)
                for (int s = studio::keys::MaxGroupKeys - 1; s >= 0; --s)
                    if (g_horiz_down[g][s]) { active = s; break; }
            // 重建按下顺序：其余仍按住的键保持原顺序，生效键放末尾
            {
                int rebuilt[studio::keys::MaxGroupKeys] = {};
                int rn = 0;
                for (int i = 0; i < g_group_order_n[g]; ++i) {
                    const int s = g_group_order[g][i];
                    if (s < 0 || s >= studio::keys::MaxGroupKeys || !g_horiz_down[g][s] || s == active)
                        continue;
                    rebuilt[rn++] = s;
                }
                for (int s = 0; s < studio::keys::MaxGroupKeys && rn < studio::keys::MaxGroupKeys; ++s) {
                    if (!g_horiz_down[g][s] || s == active) continue;
                    bool seen = false;
                    for (int j = 0; j < rn; ++j)
                        if (rebuilt[j] == s) { seen = true; break; }
                    if (!seen) rebuilt[rn++] = s;
                }
                if (active >= 0 && rn < studio::keys::MaxGroupKeys) rebuilt[rn++] = active;
                for (int i = 0; i < rn; ++i) g_group_order[g][i] = rebuilt[i];
                g_group_order_n[g] = rn;
            }
            g_group_active[g] = active;
            const bool down = active >= 0;
            if (down && !g_app.held[lane]) press_lane(lane, tj);
            else if (!down && g_app.held[lane]) release_lane(lane, tj);
        }
        return;
    }
    const int nkeys = display_keys();
    for (int l = 0; l < nkeys; ++l) {
        const int physIdx = display_folded() ? fold_key_index(l) : l;
        const bool down = (GetAsyncKeyState(g_keys.lane[physIdx]) & 0x8000) != 0;
        // 改键映射状态同步（仅普通 7 轨）：物理键已松开但映射按下态还在 → 补发固定键抬起
        if (!display_folded() && !down && g_remap_down[l]) {
            g_remap_down[l] = false;
            inject_key_raw(studio::keys::kGameLaneKeys[l], false);
        }
        if (down && !g_app.held[l]) press_lane(l, tj);
        else if (!down && g_app.held[l]) release_lane(l, tj);
    }
}

void sweep_miss(i64 tj) {
    const i64 deadline = tj - jw().good;
    const size_t n = g_app.chart.notes.size();
    if (g_miss_scan > n) g_miss_scan = n;
    while (g_miss_scan < n && g_app.chart.notes[g_miss_scan].at < deadline) {
        const size_t i = g_miss_scan++;
        if (g_app.judged[i] || g_app.holding[i]) continue;
        if (merge_bar_unit(i)) continue;   // 合并长条逐单位判定 / 过期由 tick_merge_bars 处理
        g_app.judged[i] = 1;
        award(note_display_lane(g_app.chart.notes[i]), kMiss);
    }
}

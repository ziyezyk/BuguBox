// app_modes.inl —— app_main.cpp 节段实现：布谷接盘 / 自动发键队列 / 判定矩形可视化
// 由 app_main.cpp 在匿名命名空间内 #include；与本编译单元共享全部内部状态，不单独编译。

// ---------------------------------------------------------------- 布谷接盘
//
// 布局（全部由当前布局 g_L 派生，窗口 / 对齐变化后自动跟随）：
//   - 判定线 y = 7 键圆心上端切线 = cy - key_r（已对齐取实测圆心/半径，未对齐取设计值）；
//   - 音符半径 / 长条半宽 = g_L.note_r（与下落式音符同尺寸：key_r × 22/32），判定半径同值；
//   - 盘子为倒梯形（上宽下窄），盘口（上沿）宽度 = 2 个按键直径 = 4 × key_r（已对齐取实测游戏
//     按键圆直径，未对齐取设计按键直径 64 → 盘口 128），判定宽度同值；
//   - 活动区 [L, R] = 底板左右内缘各内收半个盘口宽度；归一化 x ∈ [0, 1000] 映射到 [L, R]。
// 判定：二元命中 / MISS，窗口沿用 jw().good；短音窗口内首次落入盘口（|dx| ≤ 盘口半宽）锁定命中；
//       长条接住后每帧需与长条当前位置落入盘口，失去即 MISS（不可恢复、立即隐藏并松键）。

struct BrickGeom {
    float note_r  = 22.0f;     // 音符半径 / 长条半宽 = 判定半径（与下落式音符同尺寸）
    float note_d  = 44.0f;     // 音符直径（= 长条宽度）
    float plate_w = 128.0f;    // 盘口（上沿）宽度 = 2 个按键直径 = 4 × key_r（= 判定宽度）
    float plate_h = 22.0f;     // 盘子高度（倒梯形高，扁平样式）
    float judge_y = 608.0f;    // 判定线 y（按键上端切线）
    float L = 0.0f, R = 0.0f;  // 盘子中心可移动范围（屏幕 x）
};

BrickGeom brick_geom() {
    BrickGeom b;
    b.note_r  = std::max(4.0f, g_L.note_r);
    b.note_d  = b.note_r * 2.0f;
    // 接盘面积 / 判定宽度 = 2 个按键直径：已对齐取实测游戏按键圆直径（2 × key_r），
    // 未对齐取软件内设计按键直径（key_r = 32）；与上方下落音符直径无关。
    b.plate_w = std::max(8.0f, g_L.key_r * 4.0f);
    b.plate_h = b.plate_w * 0.17f;
    b.judge_y = g_L.cy - g_L.key_r;
    const float pl = g_L.aligned ? g_L.panel_l : 0.0f;
    const float pr = g_L.aligned ? g_L.panel_r : (float)g_L.win_w;
    const float half_plate = b.plate_w * 0.5f;
    b.L = pl + half_plate;
    b.R = pr - half_plate;
    if (b.R < b.L) {
        const float mid = (pl + pr) * 0.5f;
        b.L = b.R = mid;
    }
    return b;
}

inline float brick_px(const BrickGeom& b, float x_norm) {
    return b.L + x_norm * (b.R - b.L) / 1000.0f;
}

// 长条在时刻 t 的横向位置（归一化）：t ≤ at 取 x头，at..at+hold 线性插值到头尾，之后取 x尾。
inline float brick_note_x(const Note& n, i64 t) {
    const float xh = (float)(n.x_head < 0 ? 500 : n.x_head);
    const float xt = (float)(n.x_tail < 0 ? n.x_head : n.x_tail);
    if (!is_long_note(n) || n.hold <= 0 || t <= n.at) return xh;
    if (t >= n.at + n.hold) return xt;
    const double u = (double)(t - n.at) / (double)n.hold;
    return (float)((double)xh + ((double)xt - (double)xh) * u);
}

// ---------------------------------------------------------------- 自动发键队列
// 布谷接盘 / 布谷传说共用：按谱面音符下标记录自动发键脚本的状态。
//   inj[i]：0 未安排 / 1 待按下 / 2 已按下 / 3 已结束（已松开或放弃，不再重新安排；
//   提前抬键后长条仍在按住时调用方每帧补 schedule，靠 3 避免把已松开的音重新按下）。
//   press_at / release_at 为判定时基上的计划时刻。
//   release_at 按 Bugu Tunes 竖笛时值规则在自然结束前提前 gap（见 inject_release_us）：
//   同键连续音之间自然留出真实抬起间隙，不再需要「先松开旧键再按下」的键冲突补丁。
struct InjectQueue {
    std::vector<unsigned char> inj;
    std::vector<i64> press_at;
    std::vector<i64> release_at;

    // 松开单个音符对应的原始键并标记已结束（判定 MISS / 切走 / 收尾）。
    void release_note(size_t i) {
        if (i >= inj.size()) return;
        if (inj[i] == 2u && i < g_app.chart.notes.size()) {
            const Note& n = g_app.chart.notes[i];
            if (n.lane >= 0 && n.lane < kLanes)
                inject_key_raw(studio::keys::kGameLaneKeys[n.lane], false);
        }
        if (inj[i] != 0u) inj[i] = 3u;
    }

    // 松开全部已按下的原始键并清空队列。
    void release_all() {
        for (size_t i = 0; i < inj.size(); ++i) release_note(i);
        inj.clear();
        press_at.clear();
        release_at.clear();
    }

    void reset(size_t n) {
        release_all();
        inj.assign(n, 0);
        press_at.assign(n, 0);
        release_at.assign(n, 0);
    }

    // 音源切换时按当前音符数调整队列长度（保留已有状态）。
    void ensure_size(size_t n) {
        if (inj.size() == n) return;
        inj.resize(n, 0);
        press_at.resize(n, 0);
        release_at.resize(n, 0);
    }

    // 安排一次发键：按下时刻取 max(当前, 音符 at)；自然结束按音符时长（长条到 at+hold），
    // 实际松开提前 gap 留出同键间隙（与 Bugu Tunes 竖笛编译规则一致）。
    void schedule(size_t i, bool armed, i64 t_now) {
        if (!armed) return;
        if (i >= g_app.chart.notes.size() || i >= inj.size()) return;
        if (inj[i] != 0) return;
        const Note& n = g_app.chart.notes[i];
        if (n.lane < 0 || n.lane >= kLanes) return;
        const i64 press_t = std::max(t_now, n.at);
        i64 end_t = press_t + std::max<i64>(n.hold, 20000);
        if (is_long_note(n)) end_t = std::max(press_t + 20000, n.at + n.hold);
        inj[i] = 1;
        press_at[i] = press_t;
        release_at[i] = inject_release_us(press_t, end_t);
    }

    // 按计划发送 / 松开原始音级键（游戏固定键 A S D F J K L）。
    void tick(bool armed, i64 tj) {
        const size_t n = g_app.chart.notes.size();
        for (size_t i = 0; i < n && i < inj.size(); ++i) {
            unsigned char& st = inj[i];
            if (st == 0 || st == 3) continue;
            const Note& nt = g_app.chart.notes[i];
            const int vk = (nt.lane >= 0 && nt.lane < kLanes)
                               ? studio::keys::kGameLaneKeys[nt.lane] : 0;
            if (st == 1) {
                if (tj >= release_at[i]) { st = 3; continue; }   // 已过窗口：放弃本次发键
                if (!armed || !vk) continue;
                if (tj >= press_at[i]) {
                    inject_key(vk, true);
                    st = 2;
                }
            } else {
                if (tj >= release_at[i]) {
                    if (vk) inject_key_raw(vk, false);
                    st = 3;
                }
            }
        }
    }
};

// 未对齐独立演奏的单声部发声（布谷接盘 / 布谷传说共用）：接住音符即按该音原始音级起音
// （与轨道模式同一套采样输出）。已对齐游戏时静音（游戏自己发声）；单声部，新音直接抢占
// 旧音，同音级连续接取强制重新起音。
struct SoloNoteSound {
    int note = -1;      // 当前发声音符下标（-1 无）
    i64 off_at = 0;     // 该音停声时刻（判定时基）

    void begin(size_t i, i64 off) {
        if (!lane_sound_on()) return;
        if (i >= g_app.chart.notes.size()) return;
        const Note& n = g_app.chart.notes[i];
        if (n.lane < 0 || n.lane >= kLanes) return;
        note = (int)i;
        off_at = off;
        const unsigned prev = g_lane_sound.sounding_mask();
        const unsigned m = 1u << n.lane;
        g_sound_want[0] = m;
        lane_sound_sync();
        lane_sound_retrigger_overlap(prev, m);
    }

    void end(size_t i) {
        if (note == (int)i) note = -1;
    }
};

// 三套玩法（布谷传说 / 布谷御环 / 布谷接盘）共用的发声同步：按当前发声音符更新按键采样输出。
// 每帧按状态收敛；暂停被 lane_sound_stop_all 清空后，恢复时接住中的长音会自动重建起音。
void sync_solo_note_sound(SoloNoteSound& snd, size_t note_count, i64 tj) {
    if (lane_sound_on()) {
        if (snd.note >= 0 && tj >= snd.off_at) snd.note = -1;
        unsigned m = 0;
        if (snd.note >= 0 && snd.note < (int)note_count) {
            const int lane = g_app.chart.notes[(size_t)snd.note].lane;
            if (lane >= 0 && lane < kLanes) m = 1u << lane;
        }
        g_sound_want[0] = m;
        lane_sound_sync();
    } else if (snd.note >= 0 || g_sound_want[0]) {
        snd.note = -1;
        if (g_sound_want[0]) {
            g_sound_want[0] = 0;
            lane_sound_sync();
        }
    }
}

// 自动弹奏路径锚点：每个音符头部 / 长条尾部各一个（归一化 x），
// 相邻锚点间插值得到盘子位置 —— 锚点处精确到位，段内平滑过渡，无过冲、无瞬移。
struct BrickPathPt {
    i64   t;      // 曲子时刻（微秒）
    float x;      // 归一化位置 0..1000
    bool  linear; // true：本锚点→下一锚点为同一条长条的头→尾（线性跟随，与判定同一公式）
    bool  tail;   // true：长条尾部锚点（可被微间隙平滑微调）
    float m = 0.0f;   // 该锚点处的速度斜率（x/微秒），构建路径后按单调三次 Hermite 预计算
};

struct BrickState {
    float x = 500.0f;            // 盘子中心归一化位置 0..1000（初始居中）
    i64   last_us = 0;           // 上一帧时刻（移动用 dt）
    InjectQueue q;               // 自动发原键队列
    std::vector<unsigned char> tap_hit;   // 短音已命中：判分即时生效，视觉继续沉到盘底再消失
    SoloNoteSound snd;           // 未对齐独立演奏：当前发声音符
    i64   hit_t0 = 0;             // 图标：最近一次接到（脉冲提亮）的墙钟时刻
    i64   miss_t0 = 0;            // 图标：最近一次 MISS（红闪 + 抖动）的墙钟时刻
    float vx = 0.0f;              // 图标拖尾：平滑后的盘子横向速度（屏幕 px/s，带符号）
    float boost = 0.0f;           // 图标拖尾：加速平滑（0..1，按住 Shift 时趋近 1）
    std::vector<BrickPathPt> path;   // 自动弹奏轨迹锚点（brick_reset 时构建）
};
BrickState g_brick_s;

void brick_release_all_injected() { g_brick_s.q.release_all(); }

void brick_reset() {
    brick_release_all_injected();
    const size_t n = g_app.chart.notes.size();
    g_brick_s.q.reset(n);
    g_brick_s.tap_hit.assign(n, 0);
    g_brick_s.x = 500.0f;
    g_brick_s.snd = SoloNoteSound{};
    g_brick_s.last_us = qpc_us();
    g_brick_s.hit_t0 = 0;
    g_brick_s.miss_t0 = 0;
    g_brick_s.vx = 0.0f;
    g_brick_s.boost = 0.0f;
    // 自动弹奏轨迹：起始锚点（播放开始时刻 -lead，盘子居中）→ 每个音符头部
    // → 长条尾部（头→尾标记 linear，线性跟随长条横移）。锚点按时间升序：
    // 时刻相同的相邻锚点（长条尾部结束恰为下一音符的 at 且位置一致）合并为一个。
    g_brick_s.path.clear();
    {
        auto push_pt = [](std::vector<BrickPathPt>& v, i64 t, float x, bool lin, bool tail) {
            if (!v.empty() && v.back().t == t && v.back().x == x) {
                v.back().linear = v.back().linear || lin;   // 出段是否线性以合并后的下一段为准
                v.back().tail   = v.back().tail || tail;
                return;
            }
            v.push_back(BrickPathPt{t, x, lin, tail});
        };
        const i64 lead = std::max<i64>(0, effective_lead_us(g_app.chart));
        push_pt(g_brick_s.path, -lead, 500.0f, false, false);
        for (size_t i = 0; i < n; ++i) {
            const Note& nt = g_app.chart.notes[i];
            const float xh = (float)(nt.x_head < 0 ? 500 : nt.x_head);
            const bool lg = is_long_note(nt);
            push_pt(g_brick_s.path, nt.at, xh, lg, false);
            if (lg) {
                const float xt = (float)(nt.x_tail < 0 ? nt.x_head : nt.x_tail);
                push_pt(g_brick_s.path, nt.at + nt.hold, xt, false, true);
            }
        }
        // 微间隙平滑：长条尾部与下一音符头部几乎相接（间隔 ≤ 50ms）但位置不同时，把尾部
        // 锚点取为下一音符的位置 —— 盘子沿长条末端温和地提前偏过去（偏差 ≤ 60 归一化 ≈
        // 38px，远小于所有布局下盘口半宽容差 ≥ 98 归一化），长条结束瞬间不再 20~30px 硬跳。
        // 偏差超过上限（较大位置差）不微调，保持精确贴合长条。
        constexpr i64 kNudgeGapUs = 50000;
        constexpr float kNudgeMaxDx = 60.0f;
        auto& P = g_brick_s.path;
        for (size_t i = 0; i + 1 < P.size(); ++i) {
            if (!P[i].tail || P[i].linear) continue;
            const i64 gap = P[i + 1].t - P[i].t;
            if (gap <= 0 || gap > kNudgeGapUs) continue;
            if (std::fabs(P[i + 1].x - P[i].x) > kNudgeMaxDx) continue;
            P[i].x = P[i + 1].x;
        }
    }
    // 预计算锚点斜率（Fritsch–Carlson 单调三次 Hermite）：内部锚点取相邻两段割线的
    // 加权调和平均（相邻两段反向 / 一段为零时取 0，段内不过冲），端点取 0（起止静止）。
    // 长条段两端斜率强制为段割线，保证段内严格线性、与 brick_note_x 判定位置一致。
    {
        auto& P = g_brick_s.path;
        const size_t m = P.size();
        std::vector<double> sec(m > 0 ? m - 1 : 0, 0.0);
        for (size_t i = 0; i + 1 < m; ++i) {
            const double h = (double)(P[i + 1].t - P[i].t);
            sec[i] = h > 0.0 ? ((double)P[i + 1].x - (double)P[i].x) / h : 0.0;
        }
        for (size_t i = 1; i + 1 < m; ++i) {
            const double s0 = sec[i - 1], s1 = sec[i];
            if (s0 * s1 <= 0.0) continue;                 // 极值点 / 平台：斜率 0
            const double h0 = (double)(P[i].t - P[i - 1].t);
            const double h1 = (double)(P[i + 1].t - P[i].t);
            if (h0 <= 0.0 || h1 <= 0.0) continue;
            const double w0 = 2.0 * h1 + h0, w1 = h1 + 2.0 * h0;
            P[i].m = (float)((w0 + w1) / (w0 / s0 + w1 / s1));
        }
        for (size_t i = 0; i + 1 < m; ++i) {
            if (P[i].linear) P[i].m = P[i + 1].m = (float)sec[i];
        }
    }
    for (int b = 0; b < studio::keys::BrickKeyCount; ++b) g_brick_held[b] = false;
}

// 安排一次自动发键（布谷接盘）：按下时刻取 max(当前, 音符 at)；松开按音符时长。
void brick_schedule_inject(size_t i, i64 t_now) {
    g_brick_s.q.schedule(i, brick_inject_armed(), t_now);
}

// 按计划发送 / 松开原始音级键（布谷接盘；状态机与布谷传说共用 InjectQueue）。
void brick_tick_inject(i64 tj) {
    g_brick_s.q.tick(brick_inject_armed() && game_in_foreground(), tj);
}

// 自动弹奏盘子位置：在轨迹锚点间插值（tj 为曲子时刻，含音乐提前 / 偏移后的判定时基）。
//   非长条段用三次 Hermite（端点位置 + 预计算斜率）：过点精确、锚点处速度连续（C1），
//   不会在音符处停顿再猛冲（smoothstep 两端速度归零会逐音一顿一顿）；单调段不过冲。
//   ～同一条长条的头→尾段用线性（与 brick_note_x 判定位置完全一致），全程贴合盘口。
float brick_auto_x(i64 tj) {
    const auto& P = g_brick_s.path;
    if (P.empty()) return 500.0f;
    if (tj <= P.front().t) return P.front().x;
    if (tj >= P.back().t) return P.back().x;
    size_t lo = 0, hi = P.size();                 // 二分找 tj 所在段 [lo, lo+1]
    while (lo + 1 < hi) {
        const size_t mid = (lo + hi) >> 1;
        if (P[mid].t <= tj) lo = mid; else hi = mid;
    }
    const BrickPathPt& a = P[lo];
    const BrickPathPt& b = P[lo + 1];
    const double h = (double)(b.t - a.t);
    double x;
    if (a.linear) {
        const double u = h > 0.0 ? (double)(tj - a.t) / h : 1.0;
        x = (double)a.x + ((double)b.x - (double)a.x) * std::max(0.0, std::min(1.0, u));
    } else if (h <= 0.0) {
        x = (double)b.x;
    } else {
        const double u = std::max(0.0, std::min(1.0, (double)(tj - a.t) / h));
        const double u2 = u * u, u3 = u2 * u;
        const double h00 = 2.0 * u3 - 3.0 * u2 + 1.0;
        const double h10 = u3 - 2.0 * u2 + u;
        const double h01 = -2.0 * u3 + 3.0 * u2;
        const double h11 = u3 - u2;
        x = h00 * a.x + h10 * h * (double)a.m + h01 * (double)b.x + h11 * h * (double)b.m;
    }
    return (float)std::max(0.0, std::min(1000.0, x));
}

void brick_tick(i64 now, i64 tj) {
    const size_t n = g_app.chart.notes.size();
    g_brick_s.q.ensure_size(n);
    if (g_brick_s.tap_hit.size() != n) g_brick_s.tap_hit.resize(n, 0);
    const BrickGeom bg = brick_geom();

    // 1) 盘子移动：
    //    - 自动弹奏：不看物理移动键，盘子自动追向当前待接音符（长条接住后跟随其横移位置）。
    //      提前按 2 倍速靠近下一落点，到触线时刻（tj ≥ at）直接对齐，保证进入窗口时必定重叠。
    //    - 手动：无惯性恒速（[L,R] 单程约 0.7s，加速键 2 倍）；左右同按抵消；仅滚动/判定阶段响应。
    //      按住态优先取钩子维护的物理按住态（被钩子吞掉的键 GetAsyncKeyState 读不到），
    //      异步键态只作兜底，且该键当前若处于“本软件自动注入的按下态”则不采信——
    //      否则移动键与注入键重合（移动键 = A/D，游戏原键也是 A/D）时盘子会被自动发键带着走。
    const i64 dt_us = std::max<i64>(0, std::min<i64>(100000, now - g_brick_s.last_us));
    g_brick_s.last_us = now;
    const float prev_x = g_brick_s.x;
    bool boost_now = false;
    if (auto_play_armed()) {
        // 自动弹奏：直接按预生成轨迹求位置（在锚点处精确落在音符 / 长条当前位置，
        // 段内三次 Hermite 速度连续过渡）—— 换位、长条跟随都连续平滑，无顿挫、无瞬移。
        g_brick_s.x = brick_auto_x(tj);
    } else if (g_brick_mouse) {
        // 鼠标模式（设置 → 玩法与判定「无轨玩法切换」= 鼠标）：盘子中心跟随鼠标光标的
        // 横向位置（相对叠层客户区，与布谷御环读鼠标同口径），夹在活动区 [L, R]；
        // 暂停 / 曲终 / 窗口不在前台时不读取，盘子停在原处。键盘移动键在此模式下不驱动盘子。
        const bool focus_ok = g_app.running && !g_app.paused && !g_app.finished && input_target_active();
        if (focus_ok) {
            POINT mp{};
            if (::GetCursorPos(&mp)) {
                POINT org{0, 0};
                if (g_overlay_hwnd) ::ClientToScreen(g_overlay_hwnd, &org);
                const float mx = (float)(mp.x - org.x);
                const float px = std::max(bg.L, std::min(bg.R, mx));
                const float span = std::max(1.0f, bg.R - bg.L);
                g_brick_s.x = std::max(0.0f, std::min(1000.0f, (px - bg.L) * 1000.0f / span));
            }
        }
    } else {
        const bool focus_ok = g_app.running && !g_app.paused && !g_app.finished && input_target_active();
        const int kl = g_keys.brick_get(studio::keys::BrickLeft);
        const int kr = g_keys.brick_get(studio::keys::BrickRight);
        const int kb = g_keys.brick_get(studio::keys::BrickBoost);
        auto async_down = [](int vk) {
            if (vk <= 0 || vk >= 256 || g_inj_key_down[vk]) return false;
            return (GetAsyncKeyState(vk) & 0x8000) != 0;
        };
        const bool l = focus_ok && xg::brick_move_key_down(g_brick_held[studio::keys::BrickLeft],
                                                           kl > 0 && kl < 256 && g_inj_key_down[kl], async_down(kl));
        const bool r = focus_ok && xg::brick_move_key_down(g_brick_held[studio::keys::BrickRight],
                                                           kr > 0 && kr < 256 && g_inj_key_down[kr], async_down(kr));
        const bool b = focus_ok && xg::brick_move_key_down(g_brick_held[studio::keys::BrickBoost],
                                                           kb > 0 && kb < 256 && g_inj_key_down[kb], async_down(kb));
        if (l != r) {
            const double v = 1000.0 / xg::kBrickTraverseSec;   // 归一化 / 秒
            const double dt = (double)dt_us / 1000000.0;
            g_brick_s.x += (float)((r ? 1.0 : -1.0) * v * (b ? 2.0 : 1.0) * dt);
            boost_now = b;                                     // 按住加速：拖尾更长更明显
        }
        g_brick_s.x = std::max(0.0f, std::min(1000.0f, g_brick_s.x));
    }
    // 图标拖尾状态：由本帧位移换算屏幕速度，按时间常数平滑（松手 / 停下后拖尾自然收短）
    {
        const float span_px = std::max(1.0f, bg.R - bg.L);
        const float dx_px = (g_brick_s.x - prev_x) * span_px / 1000.0f;
        if (dt_us > 0) {
            const float dt_s = (float)dt_us / 1000000.0f;
            const float inst = dx_px / dt_s;
            // 拖尾长度跟随“平滑后的实际速度”：时间常数取 0.18s，常速→加速时长度随图标
            // 实际移动逐渐拉长（约 0.3~0.4s 过渡），不会在按下 Shift 的瞬间跳到 2 倍。
            const float av = std::min(1.0f, dt_s / 0.18f);
            g_brick_s.vx += (inst - g_brick_s.vx) * av;
            // 加速亮化系数单独平滑且更慢（0.22s），只影响浓度与轻微加长，不做突兀倍乘
            const float ab = std::min(1.0f, dt_s / 0.22f);
            g_brick_s.boost += ((boost_now ? 1.0f : 0.0f) - g_brick_s.boost) * ab;
        }
    }
    const float plate_px = brick_px(bg, g_brick_s.x);

    // 2) 判定：音符白色圆圈下缘接触判定线（tj ≥ at）后才可能接到；早于 at 不判。
    //    短音：at..at+good 内首次落入盘口即锁定命中；长条：接住后每帧须与当前位置同落盘口。
    //    游标跳过已判定前缀（音符按 at 升序）；只需扫 at ≤ tj 的区间
    //    （原循环里的 tj < at 分支等价于这个上界）。
    const i64 good = jw().good;
    const size_t scan0 = note_cursor_advance(g_brick_scan, g_app.judged);
    const size_t scan_end = note_scan_upper(g_app.chart.notes, scan0, note_scan_time_hi(tj));
    for (size_t i = scan0; i < scan_end; ++i) {
        if (g_app.judged[i]) continue;
        const Note& nt = g_app.chart.notes[i];
        const bool longn = is_long_note(nt);
        const float xh = (float)(nt.x_head < 0 ? 500 : nt.x_head);
        if (!g_app.holding[i]) {
            if (tj < nt.at) continue;         // 圆圈尚未触及判定线：不提前判
            if (tj > nt.at + good) {
                // 接触后整个窗口内从未落入盘口：miss
                g_app.judged[i] = 1;
                g_brick_s.miss_t0 = qpc_us();       // 图标 MISS 红闪 + 抖动
                award(nt.lane, kMiss);
                continue;
            }
            const float npx = brick_px(bg, xh);
            if (std::fabs(plate_px - npx) <= bg.plate_w * 0.5f) {
                g_brick_s.hit_t0 = qpc_us();     // 接到：图标脉冲提亮（长条只在头部响应一次，与其它玩法一致）
                if (longn) {
                    hold_begin(i);               // 接住长条，开始跟随判定
                    brick_schedule_inject(i, tj);
                    g_brick_s.snd.begin(i, nt.at + nt.hold);   // 未对齐：长条按住期间持续发声
                } else {
                    g_app.judged[i] = 1;
                    if (i < g_brick_s.tap_hit.size()) g_brick_s.tap_hit[i] = 1;   // 判分即时生效，视觉继续沉到盘底再消失
                    award(nt.lane, kPerfect);
                    brick_schedule_inject(i, tj);
                    g_brick_s.snd.begin(i, tj + 60000);        // 未对齐：短音按 60ms 起音后松开（与轨道自动弹奏一致）
                }
            }
        } else {
            // 长条跟随中：与长条当前横移位置比较
            const i64 end = nt.at + nt.hold;
            if (tj >= end) {
                // 长条走完：只在头部响应过图标脉冲，尾部不补
                hold_end(i);
                g_app.judged[i] = 1;
                award(nt.lane, kPerfect);
                g_brick_s.snd.end(i);
                continue;
            }
            const float cur = brick_note_x(nt, tj);
            const float npx = brick_px(bg, cur);
            if (std::fabs(plate_px - npx) > bg.plate_w * 0.5f) {
                // 中途失去重叠：立即 miss，不可恢复；立即隐藏（judged=1）并松开注入键
                hold_end(i);
                g_app.judged[i] = 1;
                g_brick_s.miss_t0 = qpc_us();       // 图标 MISS 红闪 + 抖动
                award(nt.lane, kMiss);
                g_brick_s.q.release_note(i);
                g_brick_s.snd.end(i);
                continue;
            }
            brick_schedule_inject(i, tj);   // 暂停恢复后按住中的长条补发原键
        }
    }
    g_brick_scan = note_cursor_advance(g_brick_scan, g_app.judged);

    // 4) 未对齐独立演奏的发声同步：按当前发声音符更新采样输出。每帧按状态收敛，
    //    暂停被 lane_sound_stop_all 清空后，恢复时接住中的长条会自动重建起音。
    sync_solo_note_sound(g_brick_s.snd, n, tj);

    // 5) 自动发键（原始音级键发 / 松）
    brick_tick_inject(tj);
}

void draw_brick_plate(Graphics& g, float cx, float jy, float w, float h) {
    // 倒梯形盘子：上沿（盘口）宽 w、贴判定线；下底较窄；整体在判定线下方
    const float hw = w * 0.5f;
    const float bh = w * 0.30f;    // 下底半宽（下底宽 = 盘口宽 × 0.6）
    const PointF pts[4] = {PointF(cx - hw, jy), PointF(cx + hw, jy),
                           PointF(cx + bh, jy + h), PointF(cx - bh, jy + h)};
    GraphicsPath p;
    p.AddPolygon(pts, 4);
    SolidBrush br(rgba(247, 232, 202, 242));
    g.FillPath(&br, &p);
    Pen pen(rgba(255, 186, 120, 215), std::max(1.6f, 2.0f * g_L.k));
    pen.SetLineJoin(LineJoinRound);
    g.DrawPath(&pen, &p);
    // 上沿高亮（贴判定线）
    fill_round(g, RectF(cx - hw, jy - 1.0f, w, std::max(2.2f, 3.0f * g_L.k)), 1.2f,
               rgba(255, 248, 228, 240));
}

// 音符圆圈：对齐后外侧暗描边 + 半透明外圈光晕 + 内芯 + 奶白圆环 + 编号文本。
// k 为尺寸缩放；inner_extra 控制内芯额外内缩（布谷接盘用 2k 露出更多光晕）；
// text_scale 为编号文本框缩放（与半径 / 字号体系对应）。
void draw_note_circle(Graphics& g, float cx, float cy, float r, float k, float inner_extra,
                      int colorIdx, Font* fnum, int num, float text_scale) {
    if (g_L.aligned) stroke_circle(g, cx, cy, r + 3.0f * k, 2.0f * k, rgba(90, 34, 14, 120));
    fill_circle(g, cx, cy, r + 5.0f * k, lane_color(colorIdx, 40));
    fill_circle(g, cx, cy, r - 1.0f - inner_extra * k, lane_color(colorIdx, 80));
    stroke_circle(g, cx, cy, r - 2.4f * k, 3.6f * k, rgba(245, 252, 248, 238));
    wchar_t buf[4];
    swprintf(buf, 4, L"%d", num);
    const float th = 28.0f * text_scale;
    put_text(g, buf, RectF(cx - r, cy - th * 0.5f, r * 2.0f, th), *fnum,
             rgba(255, 255, 252, 244), StringAlignmentCenter, StringAlignmentCenter);
}

// 统一长条音符：与 7k/NK 下落同款圆角条（外圈轨道色 + 内层亮芯；按住时尾端亮帽）。
// (hx, hy) 音头，(tx, ty) 尾端；r = 音符半径；q = 该玩法音符相对 7k 音符的等比缩放
// （7k / 折叠 1–6k、布谷接盘、布谷传说、布谷快跑（含对齐后的浮动面板）= 1）。
// 条宽 / 圆角 / 内芯内缩 / 亮帽全部随 q 等比，任意走向（含斜向）都绘制成同一种胶囊。
// flat_cap = true：按住时的尾端白色亮帽按参考样式绘制 —— 长条尾部为圆形端头，取圆形端头
//   的圆心（尾端锚点沿条身向音头方向偏移 hw，即圆端半径）：亮帽为水平圆角胶囊，与其余
//   玩法的尾端亮帽同规格（宽 = 条身宽 2hw、厚 6q、圆角 3q），置于实色内芯正上方、下沿
//   与内芯圆头外切（紧贴实色条身顶部，与其余玩法观感一致），以过圆心的竖直垂线为中轴
//   左右对称。亮帽始终按屏幕水平绘制，斜向长条也不随条身倾斜。（布谷接盘用）
void draw_note_bar(Graphics& g, float hx, float hy, float tx, float ty, float r, float q,
                   int colorIdx, bool holding, bool flat_cap = false) {
    const float hw = r - 6.0f * g_L.k * q;
    if (hw <= 1.0f) return;
    const float dx = hx - tx, dy = hy - ty;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len <= 1.0f) return;
    const float inset = 5.0f * q;
    const GraphicsState st = g.Save();
    g.TranslateTransform(tx, ty);
    g.RotateTransform((float)(std::atan2((double)dy, (double)dx) * 180.0 / 3.14159265358979));
    fill_round(g, RectF(0.0f, -hw, len, hw * 2.0f), hw,
               lane_color(colorIdx, holding ? 165 : 135));
    if (len > inset * 2.0f + 1.0f && hw > inset + 0.5f) {
        fill_round(g, RectF(inset, -hw + inset, len - inset * 2.0f, (hw - inset) * 2.0f),
                   hw - inset, lane_color(colorIdx, holding ? 105 : 85));
    }
    if (holding && !flat_cap) {
        // 尾端亮帽：贴在尾端、横跨条宽的圆角小条（厚 6q、圆角 3q）
        fill_round(g, RectF(0.0f, -hw, 6.0f * q, hw * 2.0f), 3.0f * q, rgba(240, 252, 255, 225));
    }
    g.Restore(st);
    if (holding && flat_cap) {
        // 尾端亮帽（屏幕坐标，始终水平）：圆心 cc = 尾端锚点沿条身向音头方向偏移 hw；
        // 亮帽规格与其余玩法一致（宽 2hw = 条身宽、厚 6q、圆角 3q），放在实色内芯正上方、
        // 下沿与内芯圆头外切（内芯圆头与外壳同心、半径 hw − inset，故下沿位于 ccy − (hw − inset)，
        // 即紧贴实色条身顶部，与其余玩法观感一致），以过圆心的竖直垂线为中轴左右对称。
        const float ux = dx / len, uy = dy / len;         // 尾端 → 音头 单位方向
        const float ccx = tx + ux * hw, ccy = ty + uy * hw;
        const float cap_l = hw;                           // 半长（= 条身半宽，与条身同宽）
        const float cap_t = 6.0f * q;                     // 厚度（与其余玩法尾端亮帽同规格）
        const bool has_inner = len > inset * 2.0f + 1.0f && hw > inset + 0.5f;
        const float cap_bot = ccy - (has_inner ? (hw - inset) : hw);   // 实色内芯圆头顶部
        fill_round(g, RectF(ccx - cap_l, cap_bot - cap_t, cap_l * 2.0f, cap_t),
                   3.0f * q, rgba(240, 252, 255, 225));
    }
}

void draw_brick_circle(Graphics& g, float cx, float cy, float r, int colorIdx, int num) {
    // 与 7k/NK 下落完全同款：k = 1（描边 / 光晕不额外放大）、内芯不额外内缩
    draw_note_circle(g, cx, cy, r, 1.0f, 0.0f, colorIdx, g_app.f_note, num, g_L.k);
}

// ---------------------------------------------------------------- 判定矩形可视化
//
// 除布谷传说（舞台判定区由 draw_stage_playfield 自带）外，各玩法的判定点都画一块“判定矩形”：
//   - 宽度（垂直于行进方向）= 识别到的游戏按键直径（2 × key_r，夹到轨距 − 2）；
//   - 沿行进方向以判定点为轴：提前侧（来音方向）镜像 PERFECT / GREAT / GOOD 三色带
//     （靠判定点最近为 PERFECT，向外依次 GREAT / GOOD；提前超窗不产生 MISS，故无 MISS 段）；
//     迟到侧同样三色带，GOOD 末端线（即 MISS 判定线）之外到可用行程末端为淡红 MISS 段；
//   - 色带长度 = 固定速度 × 判定窗口时刻（速度 = g_L.ppu，与 7k/NK 下落速度、布谷传说同口径，
//     不随判定难度变速度，只随「音符流速」与判定难度改变）；超出可用行程时夹到行程末端。
//   - 纵向（7k / 折叠 1–6k）：行进轴向下，提前侧朝上、迟到侧朝下；
//     横向（布谷快跑）：行进轴向左，提前侧朝右、迟到侧朝左。
//   - 布谷接盘：只在音符触线后（at..at+good）可判且命中档位恒为 PERFECT，因此只画
//     迟到侧单色命中带（0..good）+ MISS 段（GOOD 之外），不画提前侧；宽度 = 盘口宽。
// axis = 0：纵向行进（向下）；axis = 1：横向行进（向左）。
void draw_judge_rect_bands(Graphics& g, int axis, float ax, float ay, float width,
                           double speed, float early_cap, float late_cap,
                           bool single_perfect_late) {
    const float k = std::max(0.4f, g_L.k);
    const JudgeWindow& w = jw();
    const float ecap = std::max(0.0f, early_cap);
    const float lcap = std::max(0.0f, late_cap);
    const float hw = width * 0.5f;
    if (hw <= 0.5f || lcap + ecap <= 0.5f) return;

    // 迟到侧（沿行进方向正半轴）[a, b] 区间；提前侧（负半轴）[a, b] 区间
    auto rect_late = [&](float a, float b) {
        return axis == 0 ? RectF(ax - hw, ay + a, width, b - a)
                         : RectF(ax - b, ay - hw, b - a, width);
    };
    auto rect_early = [&](float a, float b) {
        return axis == 0 ? RectF(ax - hw, ay - b, width, b - a)
                         : RectF(ax + a, ay - hw, b - a, width);
    };
    const Color c_perf  = rgba(118, 214, 244, 255);
    const Color c_great = rgba(86, 128, 220, 246);
    const Color c_good  = rgba(62, 92, 156, 206);
    const Color c_miss  = rgba(42, 204, 96, 104);

    // 提前侧：三色带，靠判定点 PERFECT，向外 GREAT / GOOD（无 MISS 段）
    float early_outer = 0.0f;
    if (!single_perfect_late) {
        const xg::JudgeBandLen eb =
            xg::judge_band_len(speed, w.perfect, w.great, w.good, (double)ecap);
        if (eb.perfect > 0.5) {
            fill_rect(g, rect_early(0.0f, (float)eb.perfect), c_perf);
            early_outer = (float)eb.perfect;
        }
        if (eb.great > eb.perfect + 0.5) {
            fill_rect(g, rect_early((float)eb.perfect, (float)eb.great), c_great);
            early_outer = (float)eb.great;
        }
        if (eb.good > eb.great + 0.5) {
            fill_rect(g, rect_early((float)eb.great, (float)eb.good), c_good);
            early_outer = (float)eb.good;
        }
    }

    // 迟到侧：三色带（布谷接盘为单色命中带），GOOD 之外为 MISS 段
    const xg::JudgeBandLen lb =
        xg::judge_band_len(speed, w.perfect, w.great, w.good, (double)lcap);
    if (single_perfect_late) {
        if (lb.good > 0.5) fill_rect(g, rect_late(0.0f, (float)lb.good), c_perf);
    } else {
        if (lb.perfect > 0.5) fill_rect(g, rect_late(0.0f, (float)lb.perfect), c_perf);
        if (lb.great > lb.perfect + 0.5)
            fill_rect(g, rect_late((float)lb.perfect, (float)lb.great), c_great);
        if (lb.good > lb.great + 0.5)
            fill_rect(g, rect_late((float)lb.great, (float)lb.good), c_good);
    }
    if (lcap > (float)lb.good + 0.5f) {
        fill_rect(g, rect_late((float)lb.good, lcap), c_miss);
        const float lw = std::max(1.2f, 2.0f * k);
        Pen line(rgba(225, 255, 196, 120), lw);
        if (axis == 0)
            g.DrawLine(&line, ax - hw, ay + (float)lb.good, ax + hw, ay + (float)lb.good);
        else
            g.DrawLine(&line, ax - (float)lb.good, ay - hw, ax - (float)lb.good, ay + hw);
    }

    // 外框：提前侧判定带外沿 → 迟到侧行程末端
    const RectF frame = axis == 0
                            ? RectF(ax - hw, ay - early_outer, width, early_outer + lcap)
                            : RectF(ax - lcap, ay - hw, early_outer + lcap, width);
    if (frame.Width > 0.5f && frame.Height > 0.5f) {
        Pen outline(rgba(170, 190, 236, 230), std::max(1.0f, 1.5f * k));
        g.DrawRectangle(&outline, frame.X, frame.Y, frame.Width, frame.Height);
    }
}

// 纵向（7k / 折叠 1–6k）每显示轨一块判定矩形：判定点 = (display_cx, cy)，
// 提前侧行程到进场顶端，迟到侧行程到窗口底部（底部提示条烘焙在其上层，不糊字）。
void draw_judge_rects_vertical(Graphics& g) {
    const float w = xg::judge_rect_width(g_L.key_r, g_L.spacing);
    const float early_cap = std::max(0.0f, g_L.cy - g_L.top_y);
    const float late_cap  = std::max(0.0f, (float)g_L.win_h - g_L.cy - 2.0f);
    for (int i = 0; i < display_keys(); ++i)
        draw_judge_rect_bands(g, 0, display_cx(i), g_L.cy, w, (double)g_L.ppu,
                              early_cap, late_cap, false);
}

// 横向（布谷快跑）两行各一块判定矩形：判定点 = (key_x, row_y)，提前侧朝右到面板右缘，
// 迟到侧朝左到面板左缘。
void draw_judge_rects_horizontal(Graphics& g, const HGeom& hg) {
    const float w = xg::judge_rect_width(hg.key_r, hg.row_gap);
    const float early_cap = std::max(0.0f, hg.panel_r - hg.key_x);
    const float late_cap  = std::max(0.0f, hg.key_x - hg.panel_l);
    for (int r = 0; r < 2; ++r)
        draw_judge_rect_bands(g, 1, hg.key_x, hg.row_y[r], w, hg.ppu, early_cap, late_cap,
                              false);
}

void draw_brick_playfield(Graphics& g, i64 now, i64 s_draw) {
    const Chart& c = g_app.chart;
    const BrickGeom bg = brick_geom();
    const float jy = bg.judge_y;
    const float r  = bg.note_r;      // 音符半径 = 下落式音符同款尺寸
    // 判定点（盘子上沿）：圆圈下缘接触判定线时的圆心 y；随后允许继续下落沉入盘内，
    // 最低到盘内底部（sink_y）。盘子在本函数末尾绘制，图层在音符之上，遮住盘内部分。
    // 底部判定（可达最低点）从“圆圈下缘贴盘底”上移一个外圈光晕厚度（draw_brick_circle
    // 最外圈为 r + 5k，另加 1px 余量），否则最外圈光晕会从盘底下方露出（轻微穿模）。
    const float contact_y = jy - r;
    const float k  = g_L.k;
    const float sink_margin = 5.0f * k + 1.0f;
    const float sink_y = std::max(contact_y, jy + bg.plate_h - r - sink_margin);
    const double ppu = g_L.ppu;
    // 短音命中后沉到底所需的时间：圆心从盘口上沿（contact_y）到沉底位（sink_y）的距离
    // 为 plate_h − sink_margin，故到达盘底的时刻 = at + (plate_h − sink_margin) / ppu
    // （与命中发生在窗口内哪一帧无关）。
    const i64 sink_us = ppu > 0.0
                            ? (i64)std::ceil((double)std::max(0.0f, sink_y - contact_y) / ppu)
                            : 0;

    // 判定矩形（随盘口移动）：宽 = 盘口宽（判定宽度），只在触线后判，故只画迟到侧
    // 0..good 的 PERFECT 命中带 + GOOD 之外的 MISS 段（行程到提示条顶端为止）。
    if (g_app.judge_rect)
        draw_judge_rect_bands(g, 0, brick_px(bg, g_brick_s.x), jy, bg.plate_w, (double)ppu,
                              0.0f, std::max(0.0f, g_L.bottom_y - jy), true);

    // 音符按 at 升序：头部/尾部都落到顶边以下的音符才可见，at 晚于「绘制时刻 + 进场下落时间」
    // 的音符尚未进场，提前停扫，不再每帧遍历全谱。
    size_t draw_end = c.notes.size();
    if (ppu > 0.0) {
        const double fall_us = (double)(contact_y + r - g_L.top_y) / ppu;
        draw_end = note_scan_upper(c.notes, 0, s_draw + (i64)fall_us + 2000);
    }
    for (size_t i = 0; i < draw_end; ++i) {
        const Note& n = c.notes[i];
        const bool longn = is_long_note(n);
        if (g_app.judged[i]) {
            // 短音命中：判分已在触线/落入盘口时生效，但视觉上继续下沉，直到圆圈下缘抵住
            // 盘底（s_draw ≥ at + plate_h/ppu）才消失；MISS 与长条结束/中断仍立即消失。
            const bool tap_sinking = !longn && i < g_brick_s.tap_hit.size() && g_brick_s.tap_hit[i] &&
                                     s_draw < n.at + sink_us;
            if (!tap_sinking) continue;
        }
        const int colorIdx = (n.lane >= 0 && n.lane < kLanes) ? n.lane : 0;
        const float xh = (float)(n.x_head < 0 ? 500 : n.x_head);
        const float xt = (float)(n.x_tail < 0 ? n.x_head : n.x_tail);
        if (!longn) {
            const double y_raw = (double)contact_y - (double)(n.at - s_draw) * ppu;
            const float cy = (float)std::min(y_raw, (double)sink_y);
            if (cy + r < g_L.top_y) continue;
            draw_brick_circle(g, brick_px(bg, xh), cy, r, colorIdx, n.lane + 1);
            continue;
        }
        const i64 end = n.at + n.hold;
        // 头部：到达 at（下缘触线）后继续沉入盘内至盘底，并取该时刻的横移位置
        float hx = brick_px(bg, xh);
        float hy = 0.0f;
        if (s_draw <= n.at) {
            hy = (float)std::min((double)contact_y - (double)(n.at - s_draw) * ppu, (double)sink_y);
        } else {
            const i64 tp = std::min<i64>(s_draw, end);
            hx = brick_px(bg, brick_note_x(n, tp));
            hy = (float)std::min((double)contact_y + (double)(s_draw - n.at) * ppu, (double)sink_y);
        }
        const float tx = brick_px(bg, xt);
        const float ty = (float)std::min((double)contact_y - (double)(end - s_draw) * ppu, (double)sink_y);
        if (hy + r < g_L.top_y && ty + r < g_L.top_y) continue;
        // 斜向长条：与 7k/NK 下落同款圆角条（外圈轨道色 + 内层亮芯；按住时尾端亮帽保持水平）
        if (std::fabs(hy - ty) > 1.0f || std::fabs(hx - tx) > 1.0f)
            draw_note_bar(g, hx, hy, tx, ty, r, 1.0f, colorIdx, g_app.holding[i] != 0, true);
        if (hy + r >= g_L.top_y) draw_brick_circle(g, hx, hy, r, colorIdx, n.lane + 1);
    }

    // 盘子
    draw_brick_plate(g, brick_px(bg, g_brick_s.x), jy, bg.plate_w, bg.plate_h);

    // 判定特效：档位文字从盘子上方浮起
    for (auto& e : g_app.fx) {
        if (g_app.finished) continue;
        const double age = (double)(now - e.t0) / 1000.0;
        if (age > 460.0) continue;
        const double kk = 1.0 - age / 460.0;
        const float px = brick_px(bg, g_brick_s.x);
        const float ty2 = jy - bg.note_d - 14.0f - (float)(age * 0.03);
        put_text(g, kGradeText[e.grade], RectF(px - 70.0f, ty2, 140.0f, 18.0f * k), *g_app.f_grade,
                 Color((BYTE)(255 * kk), kGradeColor[e.grade].GetR(), kGradeColor[e.grade].GetG(),
                       kGradeColor[e.grade].GetB()),
                 StringAlignmentCenter, StringAlignmentCenter);
    }
}

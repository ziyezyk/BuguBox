// app_defense.inl —— app_main.cpp 节段实现：布谷御环玩法逻辑与绘制
// 由 app_main.cpp 在匿名命名空间内 #include；与本编译单元共享全部内部状态，不单独编译。

// ---------------------------------------------------------------- 布谷御环
//
// 布谷接盘 × 布谷传说的圆环变体（fold: 4 + fold_style: defense）：
// - 布局：沿用布谷传说 stage_geom() 同口径（舞台矩形 / 中央图标 / 固定速度 g_L.ppu / note_r）；
//   图标外接圆半径 icon_r，盾牌在半径 R 的圆环上绕图标转动（判定线到图标的距离：
//   对齐游戏时与布谷传说挡位 → 图标边缘的行程一致，即 R = stage_geom().gate_d；
//   未对齐时按原 554×780 设计尺寸取 stage gate_outer 的一半）；
//   四向来音，中央图标取黑底面板正中（四向到边界等距）；
//   音符沿方向射线从黑底矩形边缘（内缩 note_r + 8k）即入场，走到圆环止为提前侧飞行段，
//   圆环内到图标边缘（icon_half）为迟到侧滑行段。
// - 方向：x (0..1000) 为圆周角度，0 / 1000 = 12 点、顺时针递增、500 = 6 点。
//   键鼠二选一（设置 → 玩法与判定「无轨玩法切换」，默认键盘，与布谷接盘共用）：
//   · 键盘（默认 W / S / A / D，可改键）：四键组合出 8 方向——上 0°、右上 45°、右 90°、
//     右下 135°、下 180°、左下 225°、左 270°、左上 315°；同轴相反键（W/S、A/D）同时按住时
//     后按下者胜出，两键时间完全相同则该轴抵消（A+W+D 同刻 → W 向上；W+S 同刻 / 四键同刻 /
//     无键 → 保持之前角度）；松开冲突中的后按键回落到仍按住的另一键。
//   · 鼠标：相对图标中心的方向角映射到盾牌中心角（GetCursorPos → 叠层客户区坐标）；
//     落在图标外接圆内（死区）保持上次角度。
//   暂停 / 曲终 / 未开播 / 窗口不在前台时冻结键鼠影响；自动弹奏时盾牌不读真实键鼠，
//   由虚拟盾牌自动转向当前待接音符方向（长音跟随推进中的弧尾）。
// - 盾牌：以盾牌中心角为中点的圆弧，弧长固定 = 布谷接盘盘子上沿 = 2 个识别按键宽（4×key_r），
//   换算半角 arc_half = 弧长 / R / 2（夹在合理区间）。判定时基 tj 上，音符所需方向落在盾牌弧内即覆盖。
// - 定档（方案 A，沿用布谷传说判定窗口）：转入时刻取「盾牌弧前沿刚覆盖音符方向的瞬间」。
//   到达时已被覆盖（提前覆盖不罚，按到位计）→ PERFECT；到达后在窗口内刚转入 → 按入弧时刻
//   相对 at 的迟到量分档（≤perfect / ≤great / ≤good）；超过 good 仍未覆盖 → MISS。
// - 长音（圆弧长音）：头部方向 x_head；保持期间所需方向（弧尾）以固定角速度沿最短弧
//   （|Δx| ≤ 500，跨 0/1000 接缝）从 x_head 推进到 x_tail；玩家需让盾牌弧持续覆盖推进中的弧尾。
//   中途离开（弧尾移出盾牌弧）与布谷传说「切走」一致：按阶段余量规则立即结算（断连，每音一次）；
//   走完按头部档位结算。极短长音 x_tail == x_head 与短音同方向。
// - 判定窗口：以圆环为界画同心环带，全周统一着色——提前侧向外三色、迟到侧向内三色 + 淡红 MISS 段；
//   当前盾牌所在扇区高亮。设置页关闭「显示判定窗口」时整块跳过（只保留圆环 / 盾牌 / 音符 / 图标）。
// - 计分 / 注入（原音级固定键）/ 未对齐独立发声 / 暂停冻结 / 重开 / 连击光环均沿用布谷传说与布谷接盘。

constexpr float kDefTau = 6.28318530718f;
constexpr float kDefPi  = 3.14159265359f;

// 把角度归一到 (-π, π]：a 相对基准的最短有向差
inline float def_wrap_pi(float a) {
    a = std::fmod(a + kDefPi, kDefTau);
    if (a <= 0.0f) a += kDefTau;
    return a - kDefPi;
}

// 圆周坐标 x (0..1000) → 弧度（0 / 1000 = 12 点、顺时针、500 = 6 点；环形取模）
inline float defense_x_angle(int x) {
    int m = x % 1000;
    if (m < 0) m += 1000;
    return (float)m * (kDefTau / 1000.0f);
}

// 长音沿最短弧的方向差（弧度，(-π, π]）
inline float defense_hold_sweep(const Note& nt) {
    return def_wrap_pi(defense_x_angle(nt.x_tail) - defense_x_angle(nt.x_head));
}

struct DefenseGeom {
    float l = 0, r = 0, t = 0, b = 0;   // 黑底面板边界（叠层客户区坐标）
    float cx = 0, cy = 0;      // 中央图标中心
    float R = 60;              // 盾牌轨道圆环半径（挡位圈）
    float icon_r = 22;         // 中央图标外接圆半径
    float icon_half = 15.5f;   // 图标沿轴半边（= icon_r / √2；圆环内滑行终点）
    float note_r = 17;         // 音符半径
    float inset = 30;          // 音符圆心距黑底边缘的内缩（note_r + 8k）
    float rect_len = 34;       // 圆环 → 图标边缘 的径向滑行长度
    float edge_r = 150;        // 可见边界半径（四边最近距离 − inset；判定窗口外带用）
    float entry_r = 210;       // 入场半径（可见边界 + 外延：音符在底板外即预渲染，由裁剪裁掉）
    float flight = 80;         // 入口 → 圆环 的径向飞行距离（可见边界口径）
    float arc_px = 128;        // 盾牌弧长（= 布谷接盘盘子上沿 = 4 × 识别按键半径）
    float arc_half = 0.8f;     // 盾牌弧半角（弧度）
    float shield_th = 6;       // 盾牌厚度
    float k = 1.0f;
    double speed = 0.00063;    // 固定速度（px/us）= 7k/NK 下落速度 g_L.ppu
};

// 某方向射线从圆心到黑底矩形边界外的入场半径（边界距离 + inset）：
// 音符 / 长音在底板外就已按原弧算好（预渲染），进入底板部分才可见（绘制层裁剪），
// 视觉上从黑底边缘完整滑出，不会在边缘处被压平贴边。
float defense_entry_r(const DefenseGeom& dg, float ang) {
    const double ux = std::sin((double)ang);
    const double uy = -std::cos((double)ang);
    double dist = 1e9;
    if (ux > 1e-6) dist = std::min(dist, ((double)dg.r - (double)dg.cx) / ux);
    else if (ux < -1e-6) dist = std::min(dist, ((double)dg.l - (double)dg.cx) / ux);
    if (uy > 1e-6) dist = std::min(dist, ((double)dg.b - (double)dg.cy) / uy);
    else if (uy < -1e-6) dist = std::min(dist, ((double)dg.t - (double)dg.cy) / uy);
    if (!(dist < 1e8)) return dg.R + 8.0f + (float)dg.inset;
    return (float)dist + dg.inset;
}

DefenseGeom defense_geom() {
    const StageGeom sg = stage_geom();
    DefenseGeom d;
    d.l = sg.l; d.r = sg.r; d.t = sg.t; d.b = sg.b;
    d.cx = sg.cx;
    // 布谷御环四向来音，图标取面板正中（布谷传说无下方来音才下移）；四向到边界等距，窗口一致
    d.cy = (sg.t + sg.b) * 0.5f;
    d.k = std::max(0.4f, g_L.k);
    d.icon_r = sg.icon_r;
    d.icon_half = sg.icon_r * 0.70710678f;
    d.note_r = sg.note_r;
    d.shield_th = sg.shield_th;
    d.speed = sg.speed;
    // 圆环（判定线）半径：
    // - 对齐游戏：与布谷传说同口径，判定线到图标的距离沿用舞台挡位 → 图标边缘的行程
    //   （stage_geom() 的 gate_d = icon_half + rect_len，rect_len = 余量 × 0.25）；
    //   盾牌弧沿该半径绕图标转动，滑行段长度与布谷传说完全一致。
    // - 未对齐（独立演奏）：窗口加大到 700×700 后，圆环 / 图标 / 滑行段仍按原 554×780 设计
    //   尺寸计算（不随窗口放大，R 取 gate_outer 的一半），多出的空间全部加到入口 → 圆环的
    //   飞行段上（反应窗口更长）。
    const float min_r = d.icon_half + 3.0f * d.k;
    if (g_L.aligned) {
        d.R = std::max(min_r, sg.gate_d);
    } else {
        const float gw = std::min(sg.r - sg.l, 554.0f);
        const float gh = std::min(sg.b - sg.t, 780.0f);
        const float gate_outer =
            std::max(30.0f, std::min(gw * 0.5f - 14.0f * d.k, gh * 0.5f - 14.0f * d.k)) * 0.56f;
        d.R = std::max(min_r, gate_outer * 0.5f);
    }
    d.rect_len = std::max(2.0f, d.R - d.icon_half);
    // 可见边界半径（面板四边到圆心最近距离 − 内缩）；入场半径在其外再延 inset，
    // 保证音符整个圆在底板外时即开始按原弧预渲染（绘制时裁掉底板外部分）
    d.inset = d.note_r + 8.0f * d.k;
    const float edge = std::min(std::min(d.cx - sg.l, sg.r - d.cx),
                                std::min(d.cy - sg.t, sg.b - d.cy));
    d.edge_r = std::max(d.R + 8.0f, edge - d.inset);
    d.entry_r = edge + d.inset;
    d.flight = std::max(0.0f, d.edge_r - d.R);
    // 盾牌弧长 = 布谷接盘盘子上沿 = 2 个识别按键宽 = 4 × key_r（未对齐取设计键帽半径）
    d.arc_px = std::max(8.0f, g_L.key_r * 4.0f);
    // 弧长 → 半角；夹在 [0.10, 1.25] 弧度，防止极端比例下整圈覆盖
    d.arc_half = std::max(0.10f, std::min(1.25f, (d.arc_px / std::max(1.0f, d.R)) * 0.5f));
    return d;
}

struct DefenseState : PlayModeState {
    float ang = 0.0f;            // 当前盾牌弧中心角（弧度，逻辑态：鼠标 / 自动即时目标）
    float sw_from = 0.0f;        // 视觉缓动起点角（自动弹奏转向 80ms 缓动）
    i64   sw_t0 = 0;             // 缓动起点时刻（本机 us；0 = 不缓动，直接取 ang）
    i64   last_tj = 0;           // 上一帧判定时基（覆盖转入时刻插值用）
    bool  have_last = false;
    std::vector<unsigned char> covered;  // 上一帧盾牌弧是否覆盖该音符当前所需方向
    std::vector<i64> cover_jt;           // 弧前沿刚覆盖该音符方向的时刻（判定时基）
};
DefenseState g_defense_s;

// 当前视觉盾牌角（自动弹奏转向缓动；鼠标直接即时）
float defense_vis_angle(i64 now) {
    const DefenseState& st = g_defense_s;
    if (st.sw_t0 <= 0) return st.ang;
    const double age = (double)(now - st.sw_t0);
    if (age <= 0.0) return st.sw_from;
    if (age >= (double)kStageSwitchVisUs) return st.ang;
    double u = age / (double)kStageSwitchVisUs;
    u = 1.0 - (1.0 - u) * (1.0 - u);   // ease-out
    return st.sw_from + def_wrap_pi(st.ang - st.sw_from) * (float)u;
}

// 音符在某时刻所需的盾牌方向角（判定用）：
// 短音恒为 x_head；长音在到达前为 x_head（头部），到达后沿最短弧从 x_head 匀速推进到 x_tail。
float defense_note_need_angle(const Note& nt, i64 tj) {
    const float a0 = defense_x_angle(nt.x_head);
    if (!is_long_note(nt) || tj <= nt.at) return a0;
    if (tj >= nt.at + nt.hold) return defense_x_angle(nt.x_tail);
    const float u = (float)((double)(tj - nt.at) / (double)nt.hold);
    return a0 + defense_hold_sweep(nt) * u;
}

// 弧前沿刚覆盖音符方向的时刻：上一帧未覆盖、本帧覆盖时，用相对角线性插值求穿越边界的时间。
i64 defense_cover_time(i64 prev_tj, i64 tj, float prev_ang, float ang, float need, float half) {
    if (prev_tj >= tj || tj - prev_tj > 60000) return tj;
    const float rel0 = def_wrap_pi(need - prev_ang);
    const float rel1 = def_wrap_pi(need - ang);
    if (std::fabs(rel0) <= half || std::fabs(rel1) > half) return tj;
    const float b = rel0 > 0.0f ? half : -half;   // 穿越的弧边界（+half = 顺时针前沿）
    const float dr = rel1 - rel0;
    if (std::fabs(dr) < 1e-6f) return tj;
    float u = (b - rel0) / dr;
    u = std::max(0.0f, std::min(1.0f, u));
    return prev_tj + (i64)std::llround((double)u * (double)(tj - prev_tj));
}

void defense_release_all_injected() { g_defense_s.q.release_all(); }

void defense_reset() {
    defense_release_all_injected();
    defense_clear_keys();            // 重开一局：清空方向键按住态与按下时刻
    DefenseState& st = g_defense_s;
    const size_t n = g_app.chart.notes.size();
    st.reset_common(n);
    st.covered.assign(n, 0);
    st.cover_jt.assign(n, 0);
    st.last_tj = 0;
    st.have_last = false;
    st.sw_t0 = 0;
    // 开局盾牌自动朝第一个来音方向
    st.ang = 0.0f;
    if (n > 0) st.ang = defense_x_angle(g_app.chart.notes[0].x_head);
    st.sw_from = st.ang;
}

// 安排一次自动发键（布谷御环）：按下时刻取 max(当前, 音符 at)；松开按音符时长。
void defense_schedule_inject(size_t i, i64 t_now) {
    g_defense_s.q.schedule(i, defense_inject_armed(), t_now);
}

// 键盘方向键事件（兼容 --key-at 合成事件）：钩子已实时维护 g_defense_keys，
// 这里对真实按键事件重复调用是幂等的（按下只认 up→down 边沿，自动重复不刷新时刻）。
void defense_key_event(int vk, bool down, i64 ts) {
    if (g_defense_mouse) return;
    for (int b = 0; b < studio::keys::DefenseKeyCount; ++b) {
        if (vk != g_keys.defense_get(b)) continue;
        if (down) {
            if (!g_defense_keys.down[b]) {
                g_defense_keys.down[b] = true;
                g_defense_keys.down_at[b] = ts;
            }
        } else {
            g_defense_keys.down[b] = false;
            g_defense_keys.down_at[b] = 0;
        }
        return;
    }
}

// 鼠标相对图标中心的方向角 → 盾牌中心角；落在图标外接圆（死区）内保持上次角度。
void defense_follow_mouse(const DefenseGeom& dg) {
    POINT mp{};
    if (!::GetCursorPos(&mp)) return;
    POINT org{0, 0};
    if (g_overlay_hwnd) ::ClientToScreen(g_overlay_hwnd, &org);
    const float dx = (float)(mp.x - org.x) - dg.cx;
    const float dy = (float)(mp.y - org.y) - dg.cy;
    if (dx * dx + dy * dy < dg.icon_r * dg.icon_r) return;   // 圆心死区：保持上次角度
    float na = std::atan2(dx, -dy);   // 0 = 12 点、顺时针、屏幕 y 向下
    if (na < 0.0f) na += kDefTau;
    DefenseState& st = g_defense_s;
    if (std::fabs(def_wrap_pi(na - st.ang)) > 0.0008f) {
        st.ang = na;
        st.sw_from = na;
        st.sw_t0 = 0;   // 鼠标即时跟随，不做缓动
    }
}

// GOOD 末端线判 MISS：未到图标边缘则继续匀速滑到图标边缘再反馈（与布谷传说一致）。
void defense_mark_timeout_miss(size_t i, i64 now, const DefenseGeom& dg) {
    if (i >= g_app.chart.notes.size() || i >= g_defense_s.slam.size()) {
        g_defense_s.miss_t0 = now;
        return;
    }
    const Note& nt = g_app.chart.notes[i];
    const i64 transit = xg::stage_transit_us(dg.speed, (double)dg.rect_len);
    if (transit <= 0) {
        g_defense_s.miss_t0 = now;
        return;
    }
    if (!g_defense_s.slam[i]) g_defense_slam_pending.push_back(i);   // 2.5 段只扫待撞击表
    g_defense_s.slam[i] = 1;
    const i64 off_us = (i64)std::llround((g_app.judge_ms + g_app.visual_ms) * 1000.0);
    const i64 hit_jt = nt.at + transit - off_us;
    g_defense_s.slam_hit_jt[i] = hit_jt > 1 ? hit_jt : 1;
}

void defense_tick(i64 now, i64 tj) {
    const size_t n = g_app.chart.notes.size();
    DefenseState& st = g_defense_s;
    st.q.ensure_size(n);
    if (st.slam.size() != n) {
        st.slam.resize(n, 0);
        st.slam_hit_jt.resize(n, 0);
    }
    if (st.covered.size() != n) {
        st.covered.assign(n, 0);
        st.cover_jt.assign(n, 0);
    }
    const JudgeWindow& w = jw();
    const i64 good = w.good;
    const bool auto_play = auto_play_armed();
    const DefenseGeom dg = defense_geom();
    const float prev_ang = st.ang;
    const i64 prev_tj = st.last_tj;
    const bool can_interp = st.have_last && tj > prev_tj && (tj - prev_tj) <= 60000;
    // 游标跳过已判定前缀（音符按 at 升序）；只扫 at ≤ tj + 提前量的区间：
    // 覆盖状态的维护只需在音符到达前建立（提前 1s 足以覆盖任意帧间隔与 GOOD 窗口），
    // 更晚的音符尚未进场，进入本区间时再从当帧开始记录覆盖时刻，判定档位完全一致。
    constexpr i64 kCoverLeadUs = 1000000;
    const size_t scan0 = note_cursor_advance(g_defense_scan, g_app.judged);

    // 1) 盾牌目标角度：自动弹奏 → 虚拟盾牌自动转向当前待接音符所需方向（80ms 视觉缓动）；
    //    手动（暂停 / 曲终冻结，不读输入）→
    //      鼠标模式：相对图标中心的方向角；
    //      键盘模式：四键组合出的 8 方向（结果中立则保持之前角度；窗口不在前台时不更新）。
    if (auto_play) {
        for (size_t i = scan0; i < n; ++i) {
            if (g_app.judged[i] && !g_app.holding[i]) continue;
            const float need = defense_note_need_angle(g_app.chart.notes[i], tj);
            if (std::fabs(def_wrap_pi(need - st.ang)) > 0.0006f) {
                st.sw_from = defense_vis_angle(now);
                st.sw_t0 = now;
                st.ang = need;
            }
            break;
        }
    } else if (!g_app.paused && !g_app.finished) {
        if (g_defense_mouse) {
            defense_follow_mouse(dg);
        } else if (input_target_active()) {
            float ka = 0.0f;
            if (xg::defense_key_angle(g_defense_keys, &ka) &&
                std::fabs(def_wrap_pi(ka - st.ang)) > 0.0008f) {
                st.ang = ka;
                st.sw_from = ka;
                st.sw_t0 = 0;   // 键盘即时转向（与鼠标同口径，不做缓动）
            }
        }
    }

    // 2) 逐音维护覆盖状态并结算：
    //    - 未到达：只记录「弧前沿刚覆盖」的时刻；
    //    - 到达且当前覆盖：按入弧时刻相对 at 的迟到量定档（提前覆盖 / 自动弹奏 → PERFECT）；
    //    - 到达且未覆盖：在判定带内等待鼠标转入，超过 good 窗口判 MISS；
    //    - 长音保持中：弧尾推出的所需方向移出盾牌弧 → 按余量立即结算（与布谷传说切走一致）。
    const size_t scan_end = note_scan_upper(g_app.chart.notes, scan0, note_scan_time_hi(tj + kCoverLeadUs));
    for (size_t i = scan0; i < scan_end; ++i) {
        if (g_app.judged[i]) continue;
        const Note& nt = g_app.chart.notes[i];
        const bool longn = is_long_note(nt);
        const float need = defense_note_need_angle(nt, tj);
        const bool cov = std::fabs(def_wrap_pi(need - st.ang)) <= dg.arc_half;

        if (g_app.holding[i]) {
            if (!cov) {
                const i64 remain = (nt.at + nt.hold) - tj;
                const int grade = xg::stage_hold_release_grade(
                    (int)g_app.head_grade[i], remain, nt.hold, w.hold_miss_cap, w.hold_miss_pct,
                    w.hold_great);
                hold_end(i);
                g_app.judged[i] = 1;
                st.q.release_note(i);
                st.snd.end(i);
                if (remain > 0) g_app.hold_cut++;
                else g_app.hold_full++;
                if (grade == kMiss) st.miss_t0 = now;   // 长音只在头部响应，中途离开不补脉冲
                award(nt.lane, grade);
            } else if (tj >= nt.at + nt.hold) {
                hold_end(i);
                g_app.judged[i] = 1;
                g_app.hold_full++;
                st.q.release_note(i);
                st.snd.end(i);
                const int hg = (g_app.head_grade[i] >= kPerfect && g_app.head_grade[i] <= kGood)
                                   ? (int)g_app.head_grade[i] : kPerfect;
                award(nt.lane, hg);
            } else {
                defense_schedule_inject(i, tj);   // 暂停恢复后按住中的长音补发原键
            }
            st.covered[i] = cov ? 1 : 0;
            continue;
        }

        const bool was_cov = st.covered[i] != 0;
        if (cov && !was_cov) {
            st.cover_jt[i] = can_interp
                ? defense_cover_time(prev_tj, tj, prev_ang, st.ang, need, dg.arc_half)
                : tj;
        }
        st.covered[i] = cov ? 1 : 0;

        if (tj < nt.at) continue;   // 尚未到达圆环：不提前判
        if (cov) {
            int grade = kPerfect;
            if (!auto_play) {
                // 入弧时刻 − at：≤ 0 = 到达前已覆盖（提前放好不罚）→ PERFECT；
                // > 0 = 迟到量，按窗口分档（超过 good 由下方超时 MISS 兜底）
                const i64 off = st.cover_jt[i] - nt.at;
                if (off > 0) grade = stage_grade_for_offset(off, w);
            }
            if (grade == kMiss) {
                g_app.judged[i] = 1;
                defense_mark_timeout_miss(i, now, dg);
                award(nt.lane, kMiss);
                continue;
            }
            st.pulse_t0 = now;
            if (longn) {
                hold_begin(i);
                g_app.head_grade[i] = (signed char)grade;
                defense_schedule_inject(i, tj);
                st.snd.begin(i, nt.at + nt.hold);   // 未对齐：长音按住期间持续发声
            } else {
                g_app.judged[i] = 1;
                award(nt.lane, grade);
                defense_schedule_inject(i, tj);
                st.snd.begin(i, tj + 60000);
            }
            continue;
        }
        if (tj > nt.at + good) {
            g_app.judged[i] = 1;
            defense_mark_timeout_miss(i, now, dg);
            award(nt.lane, kMiss);
            continue;
        }
        // 判定带内（尚未覆盖）：等待鼠标转入，不罚、不重置
    }
    g_defense_scan = note_cursor_advance(g_defense_scan, g_app.judged);
    st.last_tj = tj;
    st.have_last = true;

    // 2.5) MISS 后匀速滑到图标边缘：此刻才触发图标红闪 / 抖动，与音符贴上图标同帧
    //      只扫判 MISS 时登记的待撞击表，不再逐帧遍历全谱
    for (size_t k = 0; k < g_defense_slam_pending.size();) {
        const size_t i = g_defense_slam_pending[k];
        const i64 hit = i < st.slam_hit_jt.size() ? st.slam_hit_jt[i] : 0;
        if (hit > 0 && tj < hit) {
            ++k;
            continue;
        }
        if (hit > 0) {
            st.slam_hit_jt[i] = 0;
            st.miss_t0 = now;
        }
        g_defense_slam_pending[k] = g_defense_slam_pending.back();
        g_defense_slam_pending.pop_back();
    }

    // 3) 连击光环：达到 25 的整数倍时加强一次（曲终按最高连击定格）
    if (g_app.combo >= kComboAuraStep) {
        const int step = g_app.combo / kComboAuraStep;
        if (step > st.aura_step) {
            st.aura_step = step;
            st.aura_t0 = now;
        }
    }

    // 4) 未对齐独立演奏的发声同步（每帧按状态收敛；暂停被停声后恢复自动重建起音）
    sync_solo_note_sound(st.snd, n, tj);

    // 5) 自动发键（原始音级键发 / 松）
    st.q.tick(defense_inject_armed() && game_in_foreground(), tj);
}

// 音符位置（判定时基 t）：全程固定速度（dg.speed）沿半径向图标飞行；
// 到达圆环（at）后继续向图标边缘滑行 rect_len 即停住（不再前进）。
// pinned = 长音保持中钉在圆环上。返回 false 表示尚未进场。
bool defense_note_point(const DefenseGeom& dg, float ang, i64 at, i64 t, bool pinned, PointF* out) {
    const double ux = (double)std::sin((double)ang);
    const double uy = -(double)std::cos((double)ang);
    if (pinned) {
        out->X = (float)((double)dg.cx + ux * (double)dg.R);
        out->Y = (float)((double)dg.cy + uy * (double)dg.R);
        return true;
    }
    const double v = dg.speed;
    double r = 0.0;
    if (!(v > 0.0)) {
        r = (t >= at) ? (double)dg.R : (double)dg.edge_r;
    } else if (t <= at) {
        const double d = (double)(at - t) * v;
        const double er = (double)defense_entry_r(dg, ang) - (double)dg.R;
        if (d > er) return false;   // 尚未进场（该方向到黑底边缘为止）
        r = (double)dg.R + d;
    } else {
        const double q = std::min((double)(t - at) * v, (double)dg.rect_len);
        r = (double)dg.R - q;
    }
    if (r < (double)dg.icon_half) r = (double)dg.icon_half;
    out->X = (float)((double)dg.cx + ux * r);
    out->Y = (float)((double)dg.cy + uy * r);
    return true;
}

// 应用图标特效（布谷御环中央图标：与布谷传说共用同一套计时 / 组装逻辑）
void draw_defense_icon(Graphics& g, const DefenseGeom& dg, i64 now) {
    const AppIconFx fx = app_icon_fx(now, g_defense_s.pulse_t0, g_defense_s.miss_t0,
                                     g_defense_s.aura_t0, kComboAuraStep,
                                     !g_holding_all.empty(), dg.k);
    draw_app_icon(g, dg.cx, dg.cy, dg.icon_r, dg.k, fx);
}

// 整圆环带（r0..r1 之间的同心环）：GDI+ 路径填充，全周统一
void def_fill_annulus(Graphics& g, float cx, float cy, float r0, float r1, Color col) {
    if (!(r1 > r0 + 0.05f) || r1 <= 0.05f) return;
    if (r0 < 0.0f) r0 = 0.0f;
    GraphicsPath p;
    p.AddArc(cx - r1, cy - r1, 2.0f * r1, 2.0f * r1, 0.0f, 180.0f);
    p.AddArc(cx - r1, cy - r1, 2.0f * r1, 2.0f * r1, 180.0f, 180.0f);
    p.AddArc(cx - r0, cy - r0, 2.0f * r0, 2.0f * r0, 0.0f, -180.0f);
    p.AddArc(cx - r0, cy - r0, 2.0f * r0, 2.0f * r0, -180.0f, -180.0f);
    p.CloseFigure();
    SolidBrush b(col);
    g.FillPath(&b, &p);
}

// 环形扇区（r0..r1，角 a_start 起顺时针扫 sweep_rad）：角度为「0=12 点顺时针」体系
void def_fill_sector(Graphics& g, float cx, float cy, float r0, float r1,
                     float a_start, float sweep_rad, Color col) {
    if (!(r1 > r0 + 0.05f) || std::fabs(sweep_rad) < 1e-4f) return;
    const float a0 = a_start * 57.2957795f - 90.0f;   // 转 GDI+ 角度（0=3 点、顺时针）
    const float sw = sweep_rad * 57.2957795f;
    GraphicsPath p;
    p.AddArc(cx - r1, cy - r1, 2.0f * r1, 2.0f * r1, a0, sw);
    p.AddArc(cx - r0, cy - r0, 2.0f * r0, 2.0f * r0, a0 + sw, -sw);
    p.CloseFigure();
    SolidBrush b(col);
    g.FillPath(&b, &p);
}

// 圆弧长条（粗圆角折线：外层轨道色 + 内层亮芯）：布谷御环长音沿圆环 / 径向推进共用
void def_draw_arc_bar(Graphics& g, const PointF* pts, int count, float nr, int colorIdx,
                      bool holding) {
    if (count <= 0) return;
    const float k = std::max(0.4f, g_L.k);
    const float hw = std::max(2.0f, nr - 6.0f * k);
    const float inset = 5.0f;
    auto stroke = [&](Color col, float w) {
        if (count == 1) {
            fill_circle(g, pts[0].X, pts[0].Y, w * 0.5f, col);
            return;
        }
        Pen pen(col, w);
        pen.SetLineJoin(LineJoinRound);
        pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
        g.DrawLines(&pen, pts, count);
    };
    stroke(lane_color(colorIdx, holding ? 165 : 135), hw * 2.0f);
    if (hw > inset + 0.5f)
        stroke(lane_color(colorIdx, holding ? 105 : 85), (hw - inset) * 2.0f);
}

void draw_defense_playfield(Graphics& g, i64 now, i64 s_draw) {
    const Chart& c = g_app.chart;
    const DefenseGeom dg = defense_geom();
    const float k = dg.k;
    const JudgeWindow& w = jw();
    const i64 good = w.good;
    const float nr = dg.note_r;
    const float cx = dg.cx, cy = dg.cy;
    const float R = dg.R;
    const float arc_half = dg.arc_half;
    const float vis = defense_vis_angle(now);
    const i64 transit = xg::stage_transit_us(dg.speed, (double)dg.rect_len);

    // 全部动态绘制裁在底板内（圆角矩形，与底板圆角一致）：音符 / 圆弧长音按原有弧度
    // 在底板外预渲染，进入底板部分才可见，绝不真的画到底板外面。
    // GPU 路径改用轴对齐矩形裁剪（PushAxisAlignedClip，零离屏层）：音符的入场半径 edge + inset
    // 只会在四边中点附近越界（斜向入场时起点已在底板内），距四角 ≥ 0.3 × 半宽，14/18 px 的
    // 圆角区域与裁剪区永不重叠，视觉与圆角裁剪一致；圆角路径裁剪在 D2D 下要 PushLayer（整窗
    // 离屏层 + 遮罩），仅 GDI+ 路径保留。
    {
        const float w2 = dg.r - dg.l, h2 = dg.b - dg.t;
        if (g_gfx_gpu) {
            g.SetClip(RectF(dg.l, dg.t, w2, h2));
        } else {
            float d2 = (g_L.aligned ? 14.0f : 18.0f) * 2.0f;
            if (d2 > w2) d2 = w2;
            if (d2 > h2) d2 = h2;
            GraphicsPath clip;
            clip.AddArc(dg.l, dg.t, d2, d2, 180.0f, 90.0f);
            clip.AddArc(dg.r - d2, dg.t, d2, d2, 270.0f, 90.0f);
            clip.AddArc(dg.r - d2, dg.b - d2, d2, d2, 0.0f, 90.0f);
            clip.AddArc(dg.l, dg.b - d2, d2, d2, 90.0f, 90.0f);
            clip.CloseFigure();
            g.SetClip(&clip, CombineModeIntersect);
        }
    }

    // 1) 判定窗口同心环带（全周统一）+ 当前盾牌所在扇区高亮：
    //    以圆环为界：向外（提前侧）PERFECT / GREAT / GOOD 三色带，长度 = 速度 × 窗口，夹到飞行段；
    //    向内（迟到侧）靠环 PERFECT → GREAT → GOOD → 淡红 MISS 段（至图标边缘）。
    if (g_app.judge_rect) {
        const float out_cap = std::max(0.0f, dg.edge_r - R);
        const float in_cap = dg.rect_len;
        const float ep = (float)xg::judge_mark_len_px(dg.speed, w.perfect, (double)out_cap);
        const float eg = (float)xg::judge_mark_len_px(dg.speed, w.great, (double)out_cap);
        const float ed = (float)xg::judge_mark_len_px(dg.speed, good, (double)out_cap);
        def_fill_annulus(g, cx, cy, R, R + ep, Color(118, 255, 214, 244));
        if (eg > ep) def_fill_annulus(g, cx, cy, R + ep, R + eg, Color(86, 128, 220, 246));
        if (ed > eg) def_fill_annulus(g, cx, cy, R + eg, R + ed, Color(62, 92, 156, 206));

        const float ip = (float)xg::judge_mark_len_px(dg.speed, w.perfect, (double)in_cap);
        const float ig = (float)xg::judge_mark_len_px(dg.speed, w.great, (double)in_cap);
        const float id = (float)xg::judge_mark_len_px(dg.speed, good, (double)in_cap);
        if (ip > 0.0f) def_fill_annulus(g, cx, cy, R - ip, R, Color(118, 255, 214, 244));
        if (ig > ip) def_fill_annulus(g, cx, cy, R - ig, R - ip, Color(86, 128, 220, 246));
        if (id > ig) def_fill_annulus(g, cx, cy, R - id, R - ig, Color(62, 92, 156, 206));
        const float miss_hi = R - id;
        const float miss_lo = dg.icon_half;
        if (miss_hi > miss_lo + 0.5f)
            def_fill_annulus(g, cx, cy, miss_lo, miss_hi, Color(42, 204, 96, 104));
        // GOOD 末端线（MISS 判定线）
        if (in_cap > id + 0.5f) {
            const float mr = R - id;
            Pen ml(rgba(130, 255, 196, 120), std::max(1.2f, 1.6f * k));
            g.DrawEllipse(&ml, cx - mr, cy - mr, 2.0f * mr, 2.0f * mr);
        }
        // 当前盾牌所在扇区高亮（覆盖提前判定带外沿 → 图标边缘）
        def_fill_sector(g, cx, cy, dg.icon_half, R + ed, vis - arc_half, 2.0f * arc_half,
                        Color(26, 255, 255, 255));
    }

    // 2) 盾牌轨道圆环（淡黄色细环，与布谷传说挡位判定线同色）
    {
        Pen ring(rgba(210, 255, 250, 235), std::max(1.2f, 1.8f * k));
        g.DrawEllipse(&ring, cx - R, cy - R, 2.0f * R, 2.0f * R);
    }

    // 3) 音符（颜色 / 编号一律取原始 lane；短音圆点，长音圆弧长条）
    // 音符按 at 升序：at 晚于「当前绘制时刻 + 最远入场飞行时间」的音符尚未进场（底板对角线作
    // 上界，宽松但安全），提前停扫，不再每帧遍历全谱。
    size_t draw_end = c.notes.size();
    if (dg.speed > 0.0) {
        const double bw = (double)(dg.r - dg.l), bh = (double)(dg.b - dg.t);
        const double max_er = std::max(0.0, std::sqrt(bw * bw + bh * bh) + (double)dg.inset - (double)R);
        const i64 flight_us = (i64)(max_er / dg.speed) + 2000;
        draw_end = note_scan_upper(c.notes, 0, s_draw + flight_us);
    }
    for (size_t i = 0; i < draw_end; ++i) {
        const Note& nt = c.notes[i];
        const int colorIdx = (nt.lane >= 0 && nt.lane < kLanes) ? nt.lane : 0;
        const int num = nt.lane + 1;
        const bool longn = is_long_note(nt);
        const bool judged = g_app.judged[i] != 0;
        const bool slam_vis = judged && i < g_defense_s.slam.size() && g_defense_s.slam[i] != 0;
        const float a0 = defense_x_angle(nt.x_head);
        const float a1 = defense_x_angle(nt.x_tail);
        if (judged) {
            // 已判 MISS 且仍在滑向图标边缘：只画音符圆，到达图标边缘即消失
            if (!slam_vis || s_draw >= nt.at + transit) continue;
            PointF p;
            if (!defense_note_point(dg, a0, nt.at, s_draw, false, &p)) continue;
            draw_stage_note_circle(g, p.X, p.Y, nr, colorIdx, num);
            continue;
        }
        if (!longn) {
            PointF p;
            if (!defense_note_point(dg, a0, nt.at, s_draw, false, &p)) continue;
            draw_stage_note_circle(g, p.X, p.Y, nr, colorIdx, num);
            continue;
        }
        // 圆弧长音：与布谷接盘同口径——头球不固定在 x_head，而是画在长条当前推进到
        // （与盾牌接触）的位置：沿最短弧由 x_head 匀速推进到 x_tail，当前时刻之前的弧段
        // （已过期）不再绘制；弧尾按剩余时间沿原弧向圆环外（提前侧）排布，底板外部分由
        // 上方圆角裁剪遮掉，保持中整段剩余弧度仍完整可见、不会压在盾牌上或突然消失。
        const float sweep_total = def_wrap_pi(a1 - a0);
        const bool pinned = g_app.holding[i] != 0;
        float u_now = 0.0f;
        if (nt.hold > 0) {
            const double un = (double)(s_draw - nt.at) / (double)nt.hold;
            u_now = (float)std::max(0.0, std::min(1.0, un));
        }
        const float a_head = a0 + sweep_total * u_now;
        const i64 ts0 = nt.at + (i64)std::llround((double)nt.hold * (double)u_now);
        const double d0 = (double)(ts0 - s_draw) * dg.speed;
        if (d0 > (double)defense_entry_r(dg, a_head) - (double)R) continue;   // 尚未进场
        const int seg = 12;
        PointF pts[seg + 1];
        for (int q2 = 0; q2 <= seg; ++q2) {
            const float u = u_now + (1.0f - u_now) * ((float)q2 / (float)seg);
            const float aa = a0 + sweep_total * u;
            const i64 ts = nt.at + (i64)std::llround((double)nt.hold * (double)u);
            const double er = (double)defense_entry_r(dg, aa);
            double r = (double)R + std::max(0.0, (double)(ts - s_draw) * dg.speed);
            if (r > er) r = er;   // 弧段各点在底板外继续预渲染（绘制层裁剪到底板内）
            pts[q2] = PointF((float)((double)cx + std::sin((double)aa) * r),
                             (float)((double)cy - std::cos((double)aa) * r));
        }
        def_draw_arc_bar(g, pts, seg + 1, nr, colorIdx, pinned);
        draw_stage_note_circle(g, pts[0].X, pts[0].Y, nr, colorIdx, num);
    }

    // 4) 盾牌弧（蓝色，以盾牌中心角为中点；命中 / 长音保持时提亮加厚）
    const float glow = app_icon_pulse(now, g_defense_s.pulse_t0);
    const float breathe = g_holding_all.empty() ? 0.0f : app_icon_breathe(now);
    {
        const float a0 = vis - arc_half;
        const float sweep_deg = 2.0f * arc_half * 57.2957795f;
        const float start_deg = a0 * 57.2957795f - 90.0f;
        auto arc = [&](Color col, float th) {
            Pen pen(col, th);
            pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
            g.DrawArc(&pen, cx - R, cy - R, 2.0f * R, 2.0f * R, start_deg, sweep_deg);
        };
        arc(rgba((int)std::min(220.0f, 56.0f + 110.0f * glow + 60.0f * breathe), 150, 232, 255),
            dg.shield_th + (10.0f + 10.0f * glow + 7.0f * breathe) * k);
        arc(rgba((int)std::min(255.0f, 200.0f + 55.0f * glow + 30.0f * breathe), 240, 252, 255),
            dg.shield_th + (2.0f * glow + 1.0f * breathe) * k);
    }

    // 5) 中央图标（最上层：MISS 的音符会贴上图标边缘）
    draw_defense_icon(g, dg, now);

    // 6) 档位文字：最近结算的 PERFECT / GREAT / GOOD / MISS 从图标上方浮起淡出
    if (!g_app.finished) {
        for (auto& e : g_app.fx) {
            const double age = (double)(now - e.t0) / 1000.0;
            if (age > 460.0) continue;
            const double kk = 1.0 - age / 460.0;
            const float th = 18.0f * k;
            const float ty = cy - dg.icon_r - 10.0f * k - th - (float)(age * 0.03);
            put_text(g, kGradeText[e.grade],
                     RectF(cx - 70.0f * k, ty, 140.0f * k, th), *g_app.f_grade,
                     Color((BYTE)(255 * kk), kGradeColor[e.grade].GetR(), kGradeColor[e.grade].GetG(),
                           kGradeColor[e.grade].GetB()),
                     StringAlignmentCenter, StringAlignmentCenter);
        }
    }
    g.ResetClip();
}

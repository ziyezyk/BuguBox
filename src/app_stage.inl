// app_stage.inl —— app_main.cpp 节段实现：布谷传说玩法逻辑与绘制
// 由 app_main.cpp 在匿名命名空间内 #include；与本编译单元共享全部内部状态，不单独编译。

// ---------------------------------------------------------------- 布谷传说
//
// 仿《传说之下》战斗框：舞台矩形沿用 7K 黑底范围，中央放扁平 BuguBox 图标；
// 三个来向轨：view 0 左→右、view 1 上→下、view 2 右→左；盾牌只在左 / 上 / 右三侧挡位之间切换。
// 判定：挡位 → GOOD 末端线为判定带（沿来向按窗口比例分 PERFECT / GREAT / GOOD 三色）。
// 速度模型：固定速度 —— 取普通 7k / NK 的下落速度（g_L.ppu，由设置里的音符流速决定，单位 px/us），
// 三条来音轨与各阶段共用同一速度，不随判定难度窗口变化。
// 判定带长度 = 速度 × good 窗口（超出挡位→图标总长时夹到总长）；越过 GOOD 末端线（MISS 线）
// 仍未挡住记为 MISS，音符继续以同一速度滑到图标边缘（不加速）。
// 沿用设置里的判定窗口（普通 / 简单）：音符到达挡位（判定时基 tj ≥ at）时盾已在正确侧 → PERFECT；
// 错侧时，盾切入正确侧相对到达时刻的滞后 ≤ perfect → PERFECT、≤ great → GREAT、≤ good → GOOD，
// 超过 good 窗口 → MISS（在 GOOD 末端线判定，滑到图标边缘时图标闪红抖动。
// 若窗口长于挡位→图标行程，音符会先到图标边缘停住等待，仍按 at + good 判 MISS）。
// 提前放好盾不罚（按滞后 0 计）。
// 长音整段须保持同侧，中途切走即断连 MISS，完整按住到结束按头部档位结算。无血量，不中断。
// 计分统一走 award(原始音级, 档位)；已对齐游戏时按原始音级注入按键（同布谷接盘）。

constexpr i64 kStageSwitchVisUs  = 80000;    // 盾牌换侧视觉过渡（逻辑瞬切）
constexpr i64 kStagePulseUs      = 150000;   // 命中脉冲时长
constexpr i64 kStageMissUs       = 200000;   // MISS 红闪时长
constexpr i64 kStageShakeUs      = 150000;   // MISS 水平抖动时长
constexpr int kStageAuraStep     = kComboAuraStep;   // 连击光环里程碑间隔
constexpr double kStageBreathSec = 1.5;      // 长音保持呼吸周期（秒）

// 档位：沿用设置里的判定窗口（普通 ±45/85/135ms、简单 ±90/160/240ms；提前 / 迟到同用）
inline int stage_grade_for_offset(i64 offset, const JudgeWindow& w) {
    return xg::stage_grade_from_offset(offset, w.perfect, w.great, w.good);
}

struct StageGeom {
    float l = 0, t = 0, r = 0, b = 0;   // 舞台矩形（= 7K 黑底区域）
    float cx = 0, cy = 0;               // 中央图标中心
    float half = 100;                   // 半边长基准（短边之半）
    float icon_r = 22;                  // 中央图标外接圆半径（= 识别到的游戏按键半径；统一口径）
    float gate_d = 56;                  // 中央到挡位的距离
    float rect_len = 34;                // 挡位 → 图标边缘的总长
    float note_r = 17;                  // 音符半径
    float shield_len = 24;              // 盾牌半长
    float shield_th = 6;                // 盾牌厚度
    double speed = 0.00063;             // 固定速度（px/us）= 7k/NK 下落速度 g_L.ppu（由音符流速设置决定）
    PointF entry[3];                    // 入口：左 / 上 / 右
    PointF gate[3];                     // 挡位：左 / 上 / 右
    float flight_dist[3] = {0, 0, 0};   // 入口 → 挡位的飞行距离（像素）
};

StageGeom stage_geom() {
    StageGeom s;
    s.l = g_L.aligned ? g_L.panel_l : 0.0f;
    s.r = g_L.aligned ? g_L.panel_r : (float)g_L.win_w;
    s.t = g_L.aligned ? g_L.panel_t : 0.0f;
    s.b = g_L.aligned ? g_L.panel_b : (float)g_L.win_h;
    s.cx = (s.l + s.r) * 0.5f;
    const float k = std::max(0.4f, g_L.k);
    const float hw = (s.r - s.l) * 0.5f - 14.0f * k;
    const float hh = (s.b - s.t) * 0.5f - 14.0f * k;
    s.half = std::max(30.0f, std::min(hw, hh));
    // 挡位基准距离（图标中心 → 挡位）：外框取 0.56×half。盾牌与判定窗口在图标与外框之间
    // 的余量上取 0.25（内收至原本的一半，贴近中央图标；图标尺寸与形状不变）。
    // 图标按外接圆设置——外接圆与按键圆等大（方图标完全落在按键圆内，比原内切圆口径小）；
    // 布谷传说与布谷快跑键帽图标统一使用这一外接圆口径。按键越大图标越大；夹在合理区间内。
    const float gate_outer = s.half * 0.56f;
    s.icon_r = std::max(8.0f, std::min(g_L.key_r, gate_outer - 6.0f));
    // rect_len 为挡位到图标可见边缘（方图标沿轴半边 = 外接圆半径 / √2）的距离，
    // MISS 音符仍滑到贴上图标边缘。
    const float icon_half = s.icon_r * 0.70710678f;
    s.rect_len = std::max(6.0f, (gate_outer - s.icon_r) * 0.25f);
    s.gate_d = icon_half + s.rect_len;
    // 图标在舞台中轴线上，纵向下移使上方来音与左右来音的入口→挡位距离相等
    // （反应窗口一致）：取“面板顶 + 面板半宽”，夹在面板内（上下各留 icon_r + 8k）。
    // 对齐游戏与未对齐（横向设计窗口）都使用这一规则。
    s.cy = xg::stage_icon_cy_aligned(s.t, s.b, s.l, s.r, s.icon_r, 8.0f * k);
    // 音符半径与 7k/NK 下落式一致（key_r × 22/32），不再单独缩小
    s.note_r = std::max(6.0f, g_L.note_r);
    // 盾牌半长 = 识别到的游戏按键半径（未对齐取设计键帽半径）：盾牌全长与判定矩形宽度
    // 都等于按键直径，随游戏按键大小缩放。
    s.shield_len = std::max(6.0f, std::min(g_L.key_r, s.half));
    s.shield_th = std::max(3.0f, 6.0f * k);
    s.speed = (double)g_L.ppu;
    if (!(s.speed > 0.0)) s.speed = 0.00063;   // 兜底（finish() 正常已算出 ppu）
    const float inset = s.note_r + 8.0f * k;
    s.entry[0] = PointF(s.l + inset, s.cy);
    s.entry[1] = PointF(s.cx, s.t + inset);
    s.entry[2] = PointF(s.r - inset, s.cy);
    s.gate[0] = PointF(s.cx - s.gate_d, s.cy);
    s.gate[1] = PointF(s.cx, s.cy - s.gate_d);
    s.gate[2] = PointF(s.cx + s.gate_d, s.cy);
    for (int d = 0; d < 3; ++d) {
        const float dx = s.entry[d].X - s.gate[d].X;
        const float dy = s.entry[d].Y - s.gate[d].Y;
        s.flight_dist[d] = std::sqrt(dx * dx + dy * dy);
    }
    return s;
}

// 判定线位置（滞后 t_us 对应距挡位的长度 px）：固定速度 × t_us，夹到 rect_len（挡位→图标边缘）。
// 三侧共用同一速度，因此三侧判定带与三色分段长度一致，只随流速设置与判定难度窗口变化。
inline float stage_mark_len(const StageGeom& sg, i64 t_us) {
    return (float)xg::judge_mark_len_px(sg.speed, t_us, (double)sg.rect_len);
}

// 挡位 → 图标边缘的匀速走完时长（us）。
inline i64 stage_arrive_us(const StageGeom& sg) {
    return xg::stage_transit_us(sg.speed, (double)sg.rect_len);
}

// 布谷传说 / 布谷御环共用的玩法状态（自动发键队列、MISS 滑行、独立演奏发声、图标与光环反馈）
struct PlayModeState {
    InjectQueue q;                       // 自动发原始键队列
    std::vector<unsigned char> slam;     // 1 = 判 MISS 后仍在滑向图标（匀速，贴上图标即消失）
    std::vector<i64> slam_hit_jt;        // 撞击图标时刻（判定时基；0 = 已触发 / 无需触发）
    SoloNoteSound snd;                   // 未对齐独立演奏：当前发声音符
    i64   pulse_t0 = 0;                  // 最近一次命中（图标脉冲 / 盾面亮起）
    i64   miss_t0 = 0;                   // 最近一次 MISS（图标红闪 + 抖动）
    int   aura_step = 0;                 // 已触发的连击光环里程碑（combo / 25）
    i64   aura_t0 = 0;                   // 光环加强时刻
    // 重开一局：清空共用反馈并按谱长重建滑行数组（发键队列须先 release_all）
    void reset_common(size_t n) {
        q.reset(n);
        slam.assign(n, 0);
        slam_hit_jt.assign(n, 0);
        snd = SoloNoteSound{};
        pulse_t0 = 0;
        miss_t0 = 0;
        aura_step = 0;
        aura_t0 = 0;
    }
};

struct StageState : PlayModeState {
    int   dir = 0;               // 当前盾向 0 左 / 1 上 / 2 右（逻辑态，按下即切）
    int   sw_from = 0;           // 换侧前的盾向（视觉 80ms 缓动起点）
    i64   sw_t0 = 0;             // 换侧时刻（本机 us）
    i64   dir_jt = 0;            // 当前盾向在判定时基上的生效时刻（提前 / 迟到都按它定档）
    bool  sw_pending = false;    // 本次手动切盾尚未被判定消费（0=初始/已消费的同侧保持 → 视为到位）
};
StageState g_stage_s;

inline int stage_note_dir(const Note& n) {
    const int d = note_view(n);
    return (d >= 0 && d < 3) ? d : 0;
}

void stage_release_all_injected() { g_stage_s.q.release_all(); }

void stage_reset() {
    stage_release_all_injected();
    const size_t n = g_app.chart.notes.size();
    g_stage_s.reset_common(n);
    g_stage_s.sw_from = 0;
    g_stage_s.sw_t0 = 0;
    g_stage_s.dir_jt = 0;
    g_stage_s.sw_pending = false;
    g_stage_s.dir = 0;
    // 开局盾牌自动朝第一个音符来的方向
    if (n > 0) {
        const int d = stage_note_dir(g_app.chart.notes[0]);
        g_stage_s.dir = d;
        g_stage_s.sw_from = d;
    }
}

// 安排一次自动发键（布谷传说）：按下时刻取 max(当前, 音符 at)；松开按音符时长。
void stage_schedule_inject(size_t i, i64 t_now) {
    g_stage_s.q.schedule(i, stage_inject_armed(), t_now);
}

// 按计划发送 / 松开原始音级键（布谷传说；状态机与布谷接盘共用 InjectQueue）。
void stage_tick_inject(i64 tj) {
    g_stage_s.q.tick(stage_inject_armed() && game_in_foreground(), tj);
}

// 切换盾牌方向（按下即生效，逻辑瞬切；视觉由 sw_from → dir 在 80ms 内缓动）。
// t_judge = 该按键在判定时基上的时刻，记入 dir_jt：越晚于音符到达时刻，档位越低。
// 长音进行中切到别侧 → 立即断连 MISS（每音只结算一次）；短音的漏接判定由 stage_tick 按帧结算。
// 自动弹奏期间手动切盾无效（盾牌由自动弹奏接管）。
void stage_switch_dir(int d, i64 now, i64 t_judge) {
    if (!stage_active() || auto_play_armed()) return;
    if (g_app.paused || g_app.finished) return;   // 暂停 / 曲终：盾牌固定不可切侧（也不触发长音结算）
    if (d < 0 || d >= 3) return;
    if (g_stage_s.dir == d) return;
    g_stage_s.sw_from = g_stage_s.dir;
    g_stage_s.dir = d;
    g_stage_s.sw_t0 = now;
    g_stage_s.dir_jt = t_judge;
    g_stage_s.sw_pending = true;     // 本次切盾的时机待下一个该侧音符判定时消费
    const JudgeWindow& w = jw();
    // 只遍历当前按住中的长音（判 MISS 后可能移出表，先拷贝一份），不再每帧全谱扫描
    const std::vector<size_t> active = g_holding_all;
    for (size_t i : active) {
        if (i >= g_app.chart.notes.size() || !g_app.holding[i] || g_app.judged[i]) continue;
        const Note& nt = g_app.chart.notes[i];
        if (stage_note_dir(nt) == d) continue;
        // 长音保持中切走：余量 = (at + hold) − 切走时刻；按当前判定难度的长按余量结算，
        // 超过余量硬顶才 MISS，余量内保留头部档位 / 降为 GREAT。
        const i64 remain = (nt.at + nt.hold) - t_judge;
        const int grade = xg::stage_hold_release_grade((int)g_app.head_grade[i], remain, nt.hold,
                                                       w.hold_miss_cap, w.hold_miss_pct,
                                                       w.hold_great);
        hold_end(i);
        g_app.judged[i] = 1;
        g_stage_s.q.release_note(i);
        g_stage_s.snd.end(i);
        if (remain > 0) g_app.hold_cut++;
        else g_app.hold_full++;
        if (grade == kMiss) g_stage_s.miss_t0 = now;   // 长音只在头部响应，中途切走不补脉冲
        award(nt.lane, grade);
    }
}

// GOOD 末端线（MISS 判定线）判 MISS：若音符还没滑到图标边缘，继续以同一固定速度滑过去，
// 图标受击反馈推迟到音符抵达图标边缘的那一帧；已在图标边缘（窗口长于行程）则立即反馈。
void stage_mark_timeout_miss(size_t i, i64 now, const StageGeom& sg) {
    if (i >= g_app.chart.notes.size() || i >= g_stage_s.slam.size()) {
        g_stage_s.miss_t0 = now;
        return;
    }
    const Note& nt = g_app.chart.notes[i];
    const i64 transit = stage_arrive_us(sg);
    if (transit <= 0) {
        g_stage_s.miss_t0 = now;
        return;
    }
    if (!g_stage_s.slam[i]) g_stage_slam_pending.push_back(i);   // 2.5 段只扫待撞击表
    g_stage_s.slam[i] = 1;
    // 抵达图标边缘发生在 s_draw = at + transit；而 s_draw = tj + (judge_ms + visual_ms) * 1000。
    // slam_hit_jt 以 0 作“已触发 / 无需触发”的哨兵，负值 / 0 夹到 1（下一帧立即触发）。
    const i64 off_us = (i64)std::llround((g_app.judge_ms + g_app.visual_ms) * 1000.0);
    const i64 hit_jt = nt.at + transit - off_us;
    g_stage_s.slam_hit_jt[i] = hit_jt > 1 ? hit_jt : 1;
}

void stage_tick(i64 now, i64 tj) {
    const size_t n = g_app.chart.notes.size();
    g_stage_s.q.ensure_size(n);
    if (g_stage_s.slam.size() != n) {
        g_stage_s.slam.resize(n, 0);
        g_stage_s.slam_hit_jt.resize(n, 0);
    }
    const JudgeWindow& w = jw();
    const i64 good = w.good;
    const bool auto_play = auto_play_armed();
    const StageGeom sg = stage_geom();
    // 游标跳过已判定前缀（音符按 at 升序）：后续每帧只扫未判定区间
    const size_t scan0 = note_cursor_advance(g_stage_scan, g_app.judged);

    // 1) 自动弹奏：盾牌自动切到当前待接音符的来向（长音全程保持），必然全连（恒 PERFECT）
    if (auto_play) {
        for (size_t i = scan0; i < n; ++i) {
            if (g_app.judged[i] && !g_app.holding[i]) continue;
            const int d = stage_note_dir(g_app.chart.notes[i]);
            if (d != g_stage_s.dir) {
                g_stage_s.sw_from = g_stage_s.dir;
                g_stage_s.dir = d;
                g_stage_s.sw_t0 = now;
            }
            break;
        }
    }

    // 2) 判定：挡位 → GOOD 末端线为判定带（固定速度走完，各色段与滞后一一对应），
    //    沿来向按滞后分档（窗口取自设置里的判定难度）；越过 GOOD 末端线即 MISS。
    //    - 到达挡位（tj ≥ at）时盾已在正确侧：lag = 0 → PERFECT；
    //    - 错侧时，盾在 [at, at + good] 内切入正确侧：lag = dir_jt - at，
    //      ≤ perfect → PERFECT、≤ great → GREAT、≤ good → GOOD；超过 good → MISS；
    //    - 长音：头部按上述档位进入 holding，整段保持同侧（中途切走由 stage_switch_dir 立即 MISS），
    //      保持到 at + hold 按头部档位结算。
    // 只需扫 at ≤ tj 的区间：更晚的音符尚未到达挡位（原循环的 tj < at 分支等价于这里的上界）。
    const size_t scan_end = note_scan_upper(g_app.chart.notes, scan0, note_scan_time_hi(tj));
    for (size_t i = scan0; i < scan_end; ++i) {
        if (g_app.judged[i]) continue;
        const Note& nt = g_app.chart.notes[i];
        const int dir = stage_note_dir(nt);
        const bool on_side = (g_stage_s.dir == dir);
        if (g_app.holding[i]) {
            if (!on_side) {   // 兜底：长音进行中不在正确侧 → 断连 MISS
                hold_end(i);
                g_app.judged[i] = 1;
                g_stage_s.q.release_note(i);
                g_stage_s.snd.end(i);
                g_stage_s.miss_t0 = now;
                award(nt.lane, kMiss);
                continue;
            }
            if (tj >= nt.at + nt.hold) {
                hold_end(i);
                g_app.judged[i] = 1;
                g_app.hold_full++;
                g_stage_s.q.release_note(i);
                g_stage_s.snd.end(i);
                // 长音只在头部响应（头部进入 holding 时已脉冲），走完尾部不再补脉冲
                const int hg = (g_app.head_grade[i] >= kPerfect && g_app.head_grade[i] <= kGood)
                                   ? (int)g_app.head_grade[i] : kPerfect;
                award(nt.lane, hg);
                continue;
            }
            stage_schedule_inject(i, tj);   // 暂停恢复后按住中的长音补发原键
            continue;
        }
        if (tj < nt.at) continue;           // 尚未到达挡位：不提前判
        if (on_side) {
            // 带提前判定的档位：offset = 切盾时刻 − at（负 = 提前，正 = 迟到）。
            // 仅本次切盾（sw_pending）计时机；盾牌本来就在该侧（同向连音 / 开局）视为到位 PERFECT；
            // 自动弹奏恒 PERFECT。提前超过 GOOD 窗口夹为 GOOD（不 MISS），迟到超窗才 MISS。
            int grade = kPerfect;
            if (!auto_play && g_stage_s.sw_pending) {
                const i64 off = g_stage_s.dir_jt - nt.at;
                grade = stage_grade_for_offset(off, w);
                g_stage_s.sw_pending = false;
            }
            if (grade == kMiss) {           // 迟到超出 GOOD 窗口：按 MISS 结算
                g_app.judged[i] = 1;
                stage_mark_timeout_miss(i, now, sg);
                award(nt.lane, kMiss);
                continue;
            }
            g_stage_s.pulse_t0 = now;
            if (is_long_note(nt)) {
                hold_begin(i);
                g_app.head_grade[i] = (signed char)grade;
                stage_schedule_inject(i, tj);
                g_stage_s.snd.begin(i, nt.at + nt.hold);   // 未对齐：长音按住期间持续发声
            } else {
                g_app.judged[i] = 1;
                award(nt.lane, grade);
                stage_schedule_inject(i, tj);
                g_stage_s.snd.begin(i, tj + 60000);
            }
            continue;
        }
        if (tj > nt.at + good) {
            g_app.judged[i] = 1;
            stage_mark_timeout_miss(i, now, sg);
            award(nt.lane, kMiss);
            continue;
        }
        // 判定带内（错侧未切对）：等待切对，不罚、不重置滞后
    }
    g_stage_scan = note_cursor_advance(g_stage_scan, g_app.judged);

    // 2.5) MISS 后匀速滑到图标边缘：此刻才触发图标红闪 / 抖动，与音符贴上图标同帧
    //      只扫判 MISS 时登记的待撞击表，不再逐帧遍历全谱
    for (size_t k = 0; k < g_stage_slam_pending.size();) {
        const size_t i = g_stage_slam_pending[k];
        const i64 hit = i < g_stage_s.slam_hit_jt.size() ? g_stage_s.slam_hit_jt[i] : 0;
        if (hit > 0 && tj < hit) {
            ++k;
            continue;
        }
        if (hit > 0) {
            g_stage_s.slam_hit_jt[i] = 0;
            g_stage_s.miss_t0 = now;
        }
        g_stage_slam_pending[k] = g_stage_slam_pending.back();
        g_stage_slam_pending.pop_back();
    }

    // 3) 连击光环：达到 25 的整数倍时加强一次（曲终按最高连击定格）
    if (g_app.combo >= kStageAuraStep) {
        const int step = g_app.combo / kStageAuraStep;
        if (step > g_stage_s.aura_step) {
            g_stage_s.aura_step = step;
            g_stage_s.aura_t0 = now;
        }
    }

    // 4) 未对齐独立演奏的发声同步（每帧按状态收敛；暂停被停声后恢复自动重建起音）
    sync_solo_note_sound(g_stage_s.snd, n, tj);

    // 5) 自动发键（原始音级键发 / 松）
    stage_tick_inject(tj);
}

// 音符位置（判定时基 t）：全程固定速度（sg.speed，= 7k/NK 下落速度），无加速段。
//   - 飞行段：入口 → 挡位，耗时 = flight_dist[d] / speed（三侧距离不同，因此进场时刻不同，但速度一致）；
//   - 过挡位后：沿挡位 → 图标方向继续以同一速度前进，走到图标边缘（rect_len）即停住（不再前进）；
//     判定仍按时间窗口（MISS 在 at + good），已判 MISS 的音符由绘制层在到达图标边缘后隐藏。
// pinned = 长音保持中钉在挡位。返回 false 表示当前不在舞台内（还没进场）。
bool stage_note_point(const StageGeom& sg, int dir, i64 at, i64 t, bool pinned, PointF* out) {
    if (dir < 0 || dir >= 3) return false;
    const PointF& e = sg.entry[dir];
    const PointF& gpoint = sg.gate[dir];
    if (pinned) { *out = gpoint; return true; }
    const double v = sg.speed;
    if (!(v > 0.0)) { *out = gpoint; return t >= at; }
    if (t <= at) {
        const double fd = (double)sg.flight_dist[dir];
        if (!(fd > 0.0)) { *out = gpoint; return true; }
        const double d = (double)(at - t) * v;
        if (d > fd) return false;              // 尚未进场
        const double u = d / fd;
        out->X = (float)((double)gpoint.X + ((double)e.X - (double)gpoint.X) * u);
        out->Y = (float)((double)gpoint.Y + ((double)e.Y - (double)gpoint.Y) * u);
        return true;
    }
    // 挡位 → 图标中心 的单位方向（gate_d 为挡位到中心的距离）
    const double ux = sg.gate_d > 0.0f ? ((double)sg.cx - (double)gpoint.X) / (double)sg.gate_d : 1.0;
    const double uy = sg.gate_d > 0.0f ? ((double)sg.cy - (double)gpoint.Y) / (double)sg.gate_d : 0.0;
    const double q = std::min((double)(t - at) * v, (double)sg.rect_len);
    out->X = (float)((double)gpoint.X + ux * q);
    out->Y = (float)((double)gpoint.Y + uy * q);
    return true;
}

// 长音尾部位置：把「尾端到达挡位的时刻 at + hold」按同一固定速度映射回来（剩余时间越多越靠入口）
PointF stage_tail_point(const StageGeom& sg, int dir, i64 end_at, i64 t) {
    const PointF& e = sg.entry[dir];
    const PointF& gpoint = sg.gate[dir];
    if (t >= end_at) return gpoint;
    const double fd = (double)sg.flight_dist[dir];
    const double d = (double)(end_at - t) * sg.speed;
    const double u = (fd > 0.0 && sg.speed > 0.0) ? std::min(1.0, d / fd) : 1.0;
    return PointF((float)((double)gpoint.X + ((double)e.X - (double)gpoint.X) * u),
                  (float)((double)gpoint.Y + ((double)e.Y - (double)gpoint.Y) * u));
}

// 应用图标特效参数（布谷传说中央图标与布谷快跑键帽图标共用）
struct AppIconFx {
    float pulse = 0.0f;    // 命中脉冲（0..1）
    float miss = 0.0f;     // MISS 红闪（0..1）
    float breathe = 0.0f;  // 长音保持呼吸（0..1）
    float aura = 0.0f;     // 连击光环（0..1）
    float shake_x = 0.0f;  // MISS 水平抖动（像素）
    float scale = 1.0f;    // 额外缩放（布谷快跑图标滑动途中轻微放大）
    float tilt = 0.0f;     // 图标本体倾斜角（度）：负 = 向左倾斜，正 = 向右倾斜
    bool glow = true;      // 是否绘制图标外发光 / 连击光环（布谷快跑关闭，只保留图标本体动画）
};

// 应用图标本体（扁平 BuguBox 圆角蓝底 + 白色音符，沿用软件图标主形，便于整块发光 / 变红）。
// R = 图标外接圆半径（统一口径：布谷传说中央图标与布谷快跑键帽图标都按外接圆大小对齐，
// 方图标沿轴半边 = R / √2）；命中脉冲 / MISS 红闪+抖动 / 长音呼吸 / 连击光环由 fx 驱动。
void draw_app_icon(Graphics& g, float cx, float cy, float R, float k, const AppIconFx& fx) {
    const float pulse = fx.pulse, miss = fx.miss, breathe = fx.breathe, aura = fx.aura;
    const float s = (R * 0.70710678f) * (1.0f + 0.10f * pulse) * fx.scale;
    cx += fx.shake_x;

    // 倾斜：绕图标中心旋转（MISS 水平抖动不参与旋转中心偏移，图标本体整体倾斜）
    const GraphicsState saved = g.Save();
    if (fx.tilt != 0.0f) {
        g.TranslateTransform(cx, cy);
        g.RotateTransform(fx.tilt);
        g.TranslateTransform(-cx, -cy);
    }

    // 外发光：常态微光 + 命中脉冲 + 长音呼吸 + 连击光环（glow=false 时整体不画）
    if (fx.glow) {
        fill_circle(g, cx, cy, s * (1.34f + 0.12f * pulse + 0.05f * breathe + 0.10f * aura),
                    rgba((int)std::min(210.0f, 34.0f + 96.0f * pulse + 46.0f * breathe + 70.0f * aura),
                         126, 196, 255));
        fill_circle(g, cx, cy, s * (1.15f + 0.05f * pulse),
                    rgba((int)std::min(235.0f, 46.0f + 120.0f * pulse + 54.0f * breathe), 172, 220, 255));
        if (aura > 0.0f) {
            stroke_circle(g, cx, cy, s * 1.46f + 2.0f * k, std::max(1.6f, 2.6f * k),
                          rgba((int)(215.0f * aura), 255, 236, 172));
        }
    }

    // 本体：圆角蓝底（命中时提亮，MISS 时闪红）
    int br = 61, bg = 111, bb = 232;
    if (pulse > 0.0f) {
        br = (int)(61 + (126 - 61) * 0.55f * pulse);
        bg = (int)(111 + (176 - 111) * 0.55f * pulse);
        bb = (int)(232 + (255 - 232) * 0.55f * pulse);
    }
    if (miss > 0.0f) {
        br = (int)(br + (240 - br) * miss);
        bg = (int)(bg + (70 - bg) * miss);
        bb = (int)(bb + (70 - bb) * miss);
    }
    const RectF rc(cx - s, cy - s, s * 2.0f, s * 2.0f);
    fill_round(g, rc, s * 0.42f, rgba(255, br, bg, bb));
    fill_round(g, RectF(cx - s, cy + s * 0.32f, s * 2.0f, s * 0.68f), s * 0.30f, rgba(26, 44, 62, 96));
    fill_round(g, RectF(cx - s, cy - s, s * 2.0f, s * 0.44f), s * 0.42f, rgba(26, 96, 150, 255));

    // 白色音符（由 32×32 软件图标等比映射：符头椭圆、符杆、符旗）
    {
        const float u = (s * 2.0f) / 32.0f;
        const float ox = cx - s, oy = cy - s;
        SolidBrush white(rgba(250, 252, 255, 255));
        g.FillEllipse(&white, ox + 8.0f * u, oy + 19.0f * u, 10.0f * u, 7.0f * u);
        g.FillRectangle(&white, ox + 16.0f * u, oy + 7.0f * u, 3.0f * u, 14.0f * u);
        PointF flag[4] = {PointF(ox + 19.0f * u, oy + 7.0f * u), PointF(ox + 27.0f * u, oy + 10.0f * u),
                          PointF(ox + 27.0f * u, oy + 14.0f * u), PointF(ox + 19.0f * u, oy + 11.0f * u)};
        GraphicsPath fp;
        fp.AddPolygon(flag, 4);
        g.FillPath(&white, &fp);
    }
    g.Restore(saved);
}

// 通用图标反馈：命中脉冲衰减（0..1）与长音保持呼吸（0..1）；布谷传说 / 布谷御环 / 布谷快跑共用
inline float app_icon_pulse(i64 now, i64 pulse_t0) {
    const double age = (double)(now - pulse_t0);
    if (pulse_t0 > 0 && age >= 0.0 && age < (double)kStagePulseUs)
        return (float)(1.0 - age / (double)kStagePulseUs);
    return 0.0f;
}

inline float app_icon_breathe(i64 now) {
    return 0.5f + 0.5f * (float)std::sin((double)now / 1000000.0 *
                                         (2.0 * 3.14159265358979 / kStageBreathSec));
}

// 由共用计时状态组装图标特效参数：命中脉冲、MISS 红闪 + 水平抖动、长音呼吸、连击光环。
// aura_step <= 0 时不算连击光环（布谷快跑不绘发光 / 光环）；k 为抖动幅度缩放。
inline AppIconFx app_icon_fx(i64 now, i64 pulse_t0, i64 miss_t0, i64 aura_t0,
                             int aura_step, bool holding, float k) {
    AppIconFx fx;
    fx.pulse = app_icon_pulse(now, pulse_t0);
    double miss_age = -1.0;
    {
        const double age = (double)(now - miss_t0);
        if (miss_t0 > 0 && age >= 0.0 && age < (double)kStageMissUs) {
            fx.miss = (float)(1.0 - age / (double)kStageMissUs);
            miss_age = age;
        }
    }
    if (holding) fx.breathe = app_icon_breathe(now);
    if (aura_step > 0) {
        const int combo = g_app.finished ? g_app.max_combo : g_app.combo;
        if (combo >= aura_step) fx.aura = std::min(1.0f, 0.35f + 0.65f * (float)(combo / 100));
        const double age = (double)(now - aura_t0);
        if (g_app.combo >= aura_step && age >= 0.0 && age < 450000.0)
            fx.aura = std::max(fx.aura, (float)(1.0 - age / 450000.0));
    }
    if (miss_age >= 0.0 && miss_age < (double)kStageShakeUs) {
        const float damp = (float)(1.0 - miss_age / (double)kStageShakeUs);
        fx.shake_x = (float)std::sin((float)(miss_age / 1000.0) * 0.08f) * 6.0f * k * damp;
    }
    return fx;
}

// 布谷传说中央图标：外接圆半径 = sg.icon_r（与按键圆等大）。
// 状态：常态、命中脉冲、MISS 红闪 + 水平抖动、长音保持呼吸、连击 / 曲终光环。
void draw_stage_icon(Graphics& g, const StageGeom& sg, i64 now) {
    const float k = std::max(0.4f, g_L.k);
    const AppIconFx fx = app_icon_fx(now, g_stage_s.pulse_t0, g_stage_s.miss_t0, g_stage_s.aura_t0,
                                     kStageAuraStep, !g_holding_all.empty(), k);
    draw_app_icon(g, sg.cx, sg.cy, sg.icon_r, k, fx);
}

// 布谷传说音符圆：与 7k/NK 下落同款（半径 g_L.note_r、相同描边 / 光晕 / 内芯 / 字号缩放）。
inline void draw_stage_note_circle(Graphics& g, float cx, float cy, float nr, int colorIdx, int num) {
    draw_note_circle(g, cx, cy, nr, 1.0f, 0.0f, colorIdx, g_app.f_note, num, g_L.k);
}

// 布谷传说长音长条：直接复用统一长条绘制（与 7k/NK 下落同款圆角条 + 内芯 + 亮帽）。
void draw_stage_note_bar(Graphics& g, const PointF& head, const PointF& tail, float nr,
                         int colorIdx, bool holding) {
    draw_note_bar(g, head.X, head.Y, tail.X, tail.Y, nr, 1.0f, colorIdx, holding);
}

void draw_stage_playfield(Graphics& g, i64 now, i64 s_draw) {
    const Chart& c = g_app.chart;
    const StageGeom sg = stage_geom();
    const float k = std::max(0.4f, g_L.k);
    const JudgeWindow& w = jw();
    const i64 good = w.good;
    const float nr = sg.note_r;

    // 1) 来音轨引导线已移除（入口 → 挡位不再画蓝色虚线 / 当前侧实线）。
    //    挡位 → 图标为判定区引导线，随「显示判定窗口」开关一起显示 / 隐藏。
    if (g_app.judge_rect) {
        for (int d = 0; d < 3; ++d) {
            const bool cur = (g_stage_s.dir == d);
            Pen leak(rgba(cur ? 90 : 42, 255, 170, 150), std::max(1.0f, 1.4f * k));
            leak.SetDashStyle(DashStyleDot);
            g.DrawLine(&leak, sg.gate[d], PointF(sg.cx, sg.cy));
        }
    }

    // 1.5) 判定区：挡位两侧对称绘制——
    //      - 迟到侧（挡位 → 图标）：挡位 → GOOD 末端线为判定带，色段边界取“固定速度 × 窗口时刻”的
    //        落点；GOOD 末端线即 MISS 判定线，线后到图标边缘为 MISS 滑行段；
    //      - 提前侧（挡位 → 来音入口）：同样按窗口时刻镜像出 PERFECT / GREAT / GOOD 三色带
    //        （靠挡位最近的一段为 PERFECT，向外依次 GREAT / GOOD），长度 = 速度 × 窗口，夹到入口距离；
    //        提前超过 GOOD 仍记 GOOD（不 MISS），因此该侧没有 MISS 段与分界线。
    //      三侧各一块，当前盾位一侧高亮；外框覆盖提前侧判定带外沿 → 迟到侧图标边缘（对称）。
    //      设置页关闭「显示判定窗口」时整块跳过，只保留下方 3) 的黄色挡位判定线（PERFECT 位置）。
    if (g_app.judge_rect) {
        const float L = sg.rect_len;
        const float hw = sg.shield_len;
        const float lp = stage_mark_len(sg, w.perfect);
        const float lg = stage_mark_len(sg, w.great);
        const float ld = stage_mark_len(sg, good);
        for (int d = 0; d < 3; ++d) {
            const bool cur = (g_stage_s.dir == d);
            const PointF& gt = sg.gate[d];
            const float baseA = cur ? 1.0f : 0.62f;
            // 迟到侧（朝图标方向，a/b 为距挡位的长度）
            auto span = [&](float a, float b) {
                RectF r;
                if (d == 0)      r = RectF(gt.X + a, gt.Y - hw, b - a, hw * 2.0f);
                else if (d == 2) r = RectF(gt.X - b, gt.Y - hw, b - a, hw * 2.0f);
                else             r = RectF(gt.X - hw, gt.Y + a, hw * 2.0f, b - a);
                return r;
            };
            // 提前侧（朝来音入口方向，与 span 镜像）
            auto span_out = [&](float a, float b) {
                RectF r;
                if (d == 0)      r = RectF(gt.X - b, gt.Y - hw, b - a, hw * 2.0f);
                else if (d == 2) r = RectF(gt.X + a, gt.Y - hw, b - a, hw * 2.0f);
                else             r = RectF(gt.X - hw, gt.Y - b, hw * 2.0f, b - a);
                return r;
            };
            auto fill = [&](const RectF& r, Color col, int al) {
                fill_rect(g, r, Color((BYTE)std::min(255, (int)(al * baseA)), col.GetR(),
                                      col.GetG(), col.GetB()));
            };
            auto band = [&](float a, float b, Color col, int al) {
                if (b <= a) return;
                fill(span(a, b), col, al);
            };
            // 提前侧长度：速度 × 窗口时刻，夹到该侧入口距离（不占用 rect_len 上限）
            const float fd = std::max(0.0f, sg.flight_dist[d]);
            const float ep = (float)xg::judge_mark_len_px(sg.speed, w.perfect, (double)fd);
            const float eg = (float)xg::judge_mark_len_px(sg.speed, w.great, (double)fd);
            const float ed = (float)xg::judge_mark_len_px(sg.speed, good, (double)fd);
            auto band_out = [&](float a, float b, Color col, int al) {
                if (b <= a) return;
                fill(span_out(a, b), col, al);
            };

            // 提前侧三色带（镜像：PERFECT 靠挡位，向外 GREAT / GOOD）
            band_out(0.0f, ep, Color(255, 214, 244, 255), 118);
            band_out(ep, eg, Color(255, 128, 220, 246), 86);
            band_out(eg, ed, Color(255, 92, 156, 206), 62);

            // 迟到侧三色带
            band(0.0f, lp, Color(255, 214, 244, 255), 118);         // PERFECT（靠挡位）
            band(lp, lg, Color(255, 128, 220, 246), 86);            // GREAT
            band(lg, ld, Color(255, 92, 156, 206), 62);             // GOOD（到 GOOD 末端线）
            if (L > ld + 0.5f) {
                // MISS 滑行段（GOOD 末端线 → 图标边缘）：淡红底 + GOOD 末端 / MISS 前端分界线
                fill(span(ld, L), Color(255, 204, 96, 104), 42);
                const float lw = std::max(1.2f, (cur ? 2.2f : 1.4f) * k);
                Pen line(rgba(cur ? 235 : 130, 255, 196, 120), lw);
                if (d == 0)      g.DrawLine(&line, gt.X + ld, gt.Y - hw, gt.X + ld, gt.Y + hw);
                else if (d == 2) g.DrawLine(&line, gt.X - ld, gt.Y - hw, gt.X - ld, gt.Y + hw);
                else             g.DrawLine(&line, gt.X - hw, gt.Y + ld, gt.X + hw, gt.Y + ld);
            }
            // 外框：提前侧判定带外沿（ed）→ 迟到侧图标边缘（L），以挡位为轴对称
            RectF r;
            const float eo = ed;
            if (d == 0)      r = RectF(gt.X - eo, gt.Y - hw, eo + L, hw * 2.0f);
            else if (d == 2) r = RectF(gt.X - L, gt.Y - hw, eo + L, hw * 2.0f);
            else             r = RectF(gt.X - hw, gt.Y - eo, hw * 2.0f, eo + L);
            Pen outline(cur ? rgba(170, 190, 236, 255) : rgba(84, 150, 205, 255),
                        std::max(1.0f, (cur ? 1.8f : 1.2f) * k));
            g.DrawRectangle(&outline, r.X, r.Y, r.Width, r.Height);
        }
    }

    // 2) 音符（颜色 / 编号一律取原始 lane；来向取 view）
    // 音符按 at 升序：at 晚于「当前绘制时刻 + 最远来向的进场飞行时间」的音符尚未进场
    // （stage_note_point 必然返回 false），提前停扫，不再每帧遍历全谱。
    size_t draw_end = c.notes.size();
    if (sg.speed > 0.0) {
        double max_fd = 0.0;
        for (int d2 = 0; d2 < 3; ++d2) max_fd = std::max(max_fd, (double)sg.flight_dist[d2]);
        const i64 flight_us = (i64)(max_fd / sg.speed) + 2000;   // +2ms 余量防浮点边界
        draw_end = note_scan_upper(c.notes, 0, s_draw + flight_us);
    }
    for (size_t i = 0; i < draw_end; ++i) {
        const Note& nt = c.notes[i];
        const int colorIdx = (nt.lane >= 0 && nt.lane < kLanes) ? nt.lane : 0;
        const int d = stage_note_dir(nt);
        const bool longn = is_long_note(nt);
        const bool judged = g_app.judged[i] != 0;
        const bool slam_vis = judged && i < g_stage_s.slam.size() && g_stage_s.slam[i] != 0;
        const i64 arrive = nt.at + stage_arrive_us(sg);
        if (judged) {
            // 已判 MISS 且仍在滑向图标边缘：只画音符圆（长音长条已丢弃）；到达图标边缘即消失
            if (!slam_vis || s_draw >= arrive) continue;
            PointF head;
            if (!stage_note_point(sg, d, nt.at, s_draw, false, &head)) continue;
            draw_stage_note_circle(g, head.X, head.Y, nr, colorIdx, nt.lane + 1);
            continue;
        }
        if (!longn) {
            PointF head;
            if (!stage_note_point(sg, d, nt.at, s_draw, false, &head)) continue;
            draw_stage_note_circle(g, head.X, head.Y, nr, colorIdx, nt.lane + 1);
            continue;
        }
        const bool pinned = g_app.holding[i] != 0;
        PointF head;
        if (pinned) {
            head = sg.gate[d];
        } else if (!stage_note_point(sg, d, nt.at, s_draw, false, &head)) {
            continue;                            // 头部尚未进场
        }
        const PointF tail = stage_tail_point(sg, d, nt.at + nt.hold, s_draw);
        // 长条：与 7k/NK 下落同款圆角条（外圈轨道色 + 内层亮芯；按住时尾端亮帽）
        draw_stage_note_bar(g, head, tail, nr, colorIdx, pinned);
        draw_stage_note_circle(g, head.X, head.Y, nr, colorIdx, nt.lane + 1);
    }

    // 3) 三侧挡位刻度（当前盾位高亮）
    for (int d = 0; d < 3; ++d) {
        const bool cur = (g_stage_s.dir == d);
        const PointF pnt = sg.gate[d];
        const float tx = (d == 1) ? 1.0f : 0.0f;
        const float ty = (d == 1) ? 0.0f : 1.0f;
        const float hl = sg.shield_len * (cur ? 1.08f : 0.72f);
        Pen gp(cur ? rgba(220, 255, 250, 235) : rgba(96, 255, 246, 170),
               std::max(1.4f, (cur ? 2.8f : 1.8f) * k));
        gp.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
        g.DrawLine(&gp, pnt.X - tx * hl, pnt.Y - ty * hl, pnt.X + tx * hl, pnt.Y + ty * hl);
    }

    // 4) 盾牌：逻辑瞬切、视觉 80ms 缓动；盾面始终垂直于「盾位 → 图标」方向
    PointF sp;
    {
        const PointF& to = sg.gate[g_stage_s.dir];
        const PointF& from = sg.gate[g_stage_s.sw_from];
        const double age = (double)(now - g_stage_s.sw_t0);
        if (g_stage_s.sw_from == g_stage_s.dir || g_stage_s.sw_t0 <= 0 ||
            age >= (double)kStageSwitchVisUs) {
            sp = to;
        } else {
            double u = std::max(0.0, age / (double)kStageSwitchVisUs);
            u = 1.0 - (1.0 - u) * (1.0 - u);   // ease-out
            sp.X = (float)((double)from.X + ((double)to.X - (double)from.X) * u);
            sp.Y = (float)((double)from.Y + ((double)to.Y - (double)from.Y) * u);
        }
    }
    const float glow = app_icon_pulse(now, g_stage_s.pulse_t0);
    const float breathe = g_holding_all.empty() ? 0.0f : app_icon_breathe(now);
    {
        const float nx = sg.cx - sp.X, ny = sg.cy - sp.Y;
        const float nl = std::sqrt(nx * nx + ny * ny);
        const float ux = nl > 0.0001f ? nx / nl : 1.0f;
        const float uy = nl > 0.0001f ? ny / nl : 0.0f;
        const float tx = -uy, ty = ux;
        const float hl = sg.shield_len;
        const float x0 = sp.X - tx * hl, y0 = sp.Y - ty * hl;
        const float x1 = sp.X + tx * hl, y1 = sp.Y + ty * hl;
        // 外发光
        {
            Pen halo(rgba((int)std::min(220.0f, 56.0f + 110.0f * glow + 60.0f * breathe), 150, 232, 255),
                     sg.shield_th + (10.0f + 10.0f * glow + 7.0f * breathe) * k);
            halo.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
            g.DrawLine(&halo, x0, y0, x1, y1);
        }
        // 盾体（命中 / 长音保持时提亮）
        {
            const int a = (int)std::min(255.0f, 200.0f + 55.0f * glow + 30.0f * breathe);
            Pen body(rgba(a, 240, 252, 255), sg.shield_th + (2.0f * glow + 1.0f * breathe) * k);
            body.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
            g.DrawLine(&body, x0, y0, x1, y1);
        }
    }

    // 5) 中央图标（最上层：MISS 的音符会贴上图标边缘）
    draw_stage_icon(g, sg, now);

    // 6) 档位文字：最近结算的 PERFECT / GREAT / GOOD / MISS 从图标上方浮起淡出
    if (!g_app.finished) {
        for (auto& e : g_app.fx) {
            const double age = (double)(now - e.t0) / 1000.0;
            if (age > 460.0) continue;
            const double kk = 1.0 - age / 460.0;
            const float th = 18.0f * k;
            const float ty = sg.cy - sg.icon_r - 10.0f * k - th - (float)(age * 0.03);
            put_text(g, kGradeText[e.grade],
                     RectF(sg.cx - 70.0f * k, ty, 140.0f * k, th), *g_app.f_grade,
                     Color((BYTE)(255 * kk), kGradeColor[e.grade].GetR(), kGradeColor[e.grade].GetG(),
                           kGradeColor[e.grade].GetB()),
                     StringAlignmentCenter, StringAlignmentCenter);
        }
    }
}

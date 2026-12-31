// app_inject.inl —— app_main.cpp 节段实现：自动弹奏按键注入（含竖笛式提前抬键与多键折叠注入）
// 由 app_main.cpp 在匿名命名空间内 #include；与本编译单元共享全部内部状态，不单独编译。

// ---------------------------------------------------------------- 自动弹奏注入
// 注入的唯一入口，两道闸任一不满足直接返回:
//   闸一 g_auto_play（功能开关）；闸二 consent_valid（留痕 + 文案哈希 + 版本 + 未撤销）。
// 判定走 demo 路径按谱面时刻喂入，这里只把对应轨道键发给游戏窗口（SendInput）。
bool auto_play_armed() {
    return g_auto_play && studio::consent_valid(g_consent);
}

// 注入总闸：自动弹奏 或 多键折叠映射等任一注入途径已授权，且目标游戏窗口确实在前台。
// 前者不满足时 inject_key 直接返回——这是双闸之外的统一兜底；后者防止 SendInput 打到
// 当前前台的其他程序（浏览器 / 聊天窗口等）。松键走 inject_key_raw，不受本闸限制。
inline bool injection_allowed() {
    if (!(auto_play_armed() || fold_inject_armed() || brick_inject_armed() || stage_inject_armed() ||
          defense_inject_armed()))
        return false;
    return game_in_foreground();
}

extern FILE* g_log;   // 运行日志（定义在下方；注入失败时写入）

// 需要 KEYEVENTF_EXTENDEDKEY 的扩展键：方向键 / Home/End/PgUp/PgDn/Insert/Delete
constexpr int kExtendedKeys[] = {VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT, VK_HOME,
                                 VK_END, VK_PRIOR, VK_NEXT, VK_INSERT, VK_DELETE};
bool is_extended_key(int vk) {
    for (int k : kExtendedKeys)
        if (vk == k) return true;
    return false;
}

// 注入出口的同键最小抬起间隙（Bugu Tunes 竖笛规则在注入层的统一兜底）：
// 任何注入途径请求按下某个键时，若该键距上次真正发出的松开不足 kInjMinUpGapUs
// （同帧抬按 / 极短间隙，如手动折叠跨显示轨接力、键组同组换键、合并长条逐键切换），
// 把这次按下推迟到松开满该间隔再发，保证游戏按帧采样时确实看到一次抬起。
// 定时释放的注入（自动弹奏 / 布谷接盘 / 布谷传说）已在音符结束前提前 gap 抬键，
// 正常不会触发这里的推迟；这里兜住的是由玩家按键事件驱动的注入路径。
constexpr i64 kInjMinUpGapUs = 20000;
i64 g_inj_up_us[256] = {};        // 该键最近一次真正发出松开的时刻（0 = 无）
struct InjPendDown {
    int vk;
    i64 due;
};
constexpr int kInjPendMax = 16;
InjPendDown g_inj_pend[kInjPendMax];
int g_inj_pend_n = 0;

// 真正把一次 KEYDOWN/KEYUP 交给 SendInput（不经过间隙推迟逻辑）。
void inject_send_now(int vk, bool down) {
    const UINT scan = MapVirtualKeyW((UINT)vk, MAPVK_VK_TO_VSC);
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = (WORD)vk;
    in.ki.wScan = (WORD)scan;
    in.ki.dwFlags = (down ? 0 : KEYEVENTF_KEYUP);
    if (is_extended_key(vk)) in.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    if (SendInput(1, &in, sizeof(INPUT)) == 0) {
        // 目标进程完整性级别更高（管理员权限）时会被系统静默拦截：记录日志并限流，避免刷屏
        static int warned = 0;
        if (g_log && warned < 20) {
            ++warned;
            fprintf(g_log, "inject: SendInput failed vk=0x%02X down=%d err=%lu%s\n",
                    (unsigned)vk, (int)down, (unsigned long)GetLastError(),
                    warned == 20 ? " (further failures suppressed)" : "");
            fflush(g_log);
        }
        return;
    }
    // 记录本软件注入造成的按键按下态：移动键与注入键重合（如移动键 = A/D、游戏原键也是 A/D）时，
    // 该键的 GetAsyncKeyState 会因注入而为“按下”，不能当成玩家在按移动键。
    if (vk > 0 && vk < 256) {
        g_inj_key_down[vk] = down;
        g_inj_up_us[vk] = down ? 0 : qpc_us();
    }
}

// 每帧把到期的推迟按下真正发出。授权已失效或目标窗口已不在前台则直接丢弃
// （injection_allowed() 已含前台校验）：不向当时前台的其他程序补按，避免误输入。
void inject_tick_pending() {
    if (g_inj_pend_n <= 0) return;
    const i64 now = qpc_us();
    const bool ok = injection_allowed();
    for (int i = 0; i < g_inj_pend_n;) {
        if (now < g_inj_pend[i].due) {
            ++i;
            continue;
        }
        const int vk = g_inj_pend[i].vk;
        g_inj_pend[i] = g_inj_pend[--g_inj_pend_n];
        if (ok) inject_send_now(vk, true);
    }
}

// 真正的 SendInput 出口。按下必须过闸；松开绕过闸，避免授权中途失效时卡键。
void inject_key_raw(int vk, bool down) {
    if (vk <= 0 || vk >= 256) return;
    if (!down) {
        // 该键的按下还在推迟队列里（尚未真正发出）：撤销按下即可，不必再补一次抬起；
        // 最近一次真实松开时刻保持原值，紧接着的再按下仍按它算间隙。
        bool pending = false;
        for (int i = 0; i < g_inj_pend_n;) {
            if (g_inj_pend[i].vk == vk) {
                g_inj_pend[i] = g_inj_pend[--g_inj_pend_n];
                pending = true;
            } else {
                ++i;
            }
        }
        if (pending) return;
        inject_send_now(vk, false);
        return;
    }
    for (int i = 0; i < g_inj_pend_n; ++i)
        if (g_inj_pend[i].vk == vk) return;          // 已有一个待发的按下
    const i64 now = qpc_us();
    const i64 up = g_inj_up_us[vk];
    if (up != 0 && now - up < kInjMinUpGapUs && g_inj_pend_n < kInjPendMax) {
        g_inj_pend[g_inj_pend_n++] = InjPendDown{vk, up + kInjMinUpGapUs};
        return;
    }
    inject_send_now(vk, true);
}

void inject_key(int vk, bool down) {
    if (!injection_allowed()) return;
    inject_key_raw(vk, down);
}

// ---- 注入按键时值：Bugu Tunes 竖笛式提前抬键（全局注入途径统一使用）----------
// 游戏按帧采样键盘：同一个键在前一音松开后若没有真实抬起间隙，下一音的 KEYDOWN 会
// 被吞掉 / 不重新起音（听感上就是「长按只按了一半」）。统一规则：每个注入音都在
// 自然结束前提前 gap = min(30ms, ceil(时值 / 4)) 抬起注入键（参考 Bugu Tunes
// Windows 端 windows_auto_player.cpp 的竖笛规则：音符结束前留最多 30ms 让同键重复音
// 干净注册）。同键紧接时两音之间自然留出 gap 的真实间隙；不同键 / 后无同键时只是
// 尾音略短。判定与计分仍按音符自然结束时刻结算，不受提前抬键影响。
constexpr i64 kInjMaxRegapUs = 30000;
i64 inject_regap_us(i64 dur_us) {
    if (dur_us <= 0) return 0;
    return std::min(kInjMaxRegapUs, (dur_us + 3) / 4);
}
// 按下时刻 press_us 起、原本按到 end_us 的注入键，实际抬起时刻（不早于按下后 1ms）。
i64 inject_release_us(i64 press_us, i64 end_us) {
    const i64 dur = end_us - press_us;
    if (dur <= 0) return press_us + 1000;
    return std::max(press_us + 1000, end_us - inject_regap_us(dur));
}

bool g_auto_injected[kLanes] = {};   // 每条轨道注入按下态，防止重复投递
void auto_press(int lane) {
    if (!auto_play_armed() || lane < 0 || lane >= kLanes) return;
    if (g_auto_injected[lane]) return;
    // 未对齐游戏时不注入：此时由叠加层按谱面音色采样发声，注入既无法保证命中
    // 正确键位，也会与叠加层采样叠成双声。
    if (!g_L.aligned) return;
    // 目标不在前台时不注入：SendInput 会打到当前前台窗口（浏览器/聊天框等）。
    // 主循环检测到前台切走会自动暂停自动弹奏并松开已按键；这里再兜一道。
    if (!game_in_foreground()) return;
    g_auto_injected[lane] = true;
    // 游戏内轨道键固定为 A S D F J K L；自定义键位只影响玩家按什么键，注入始终发固定键
    inject_key(studio::keys::kGameLaneKeys[lane], true);
}
void auto_release(int lane) {
    // 松开不做授权判断：授权撤销 / 曲终时也必须把已按下的键放掉。
    if (lane < 0 || lane >= kLanes) return;
    if (!g_auto_injected[lane]) return;
    g_auto_injected[lane] = false;
    inject_key_raw(studio::keys::kGameLaneKeys[lane], false);
}

void remap_release_all() {
    for (int l = 0; l < kLanes; ++l) {
        if (!g_remap_down[l]) continue;
        g_remap_down[l] = false;
        inject_key_raw(studio::keys::kGameLaneKeys[l], false);
    }
}
void fold_release_injected(int disp);   // 多键折叠：松开某显示轨已注入的键（下方定义）
void fold_lifts_clear();                // 多键折叠：清空手动跟弹的提前抬键计划（下方定义）
void brick_reset();                     // 布谷接盘：重开一局（下方定义）
void brick_release_all_injected();      // 布谷接盘：松开全部已注入原键（下方定义）
void stage_reset();                     // 布谷传说：重开一局（下方定义）
void stage_release_all_injected();      // 布谷传说：松开全部已注入原键（下方定义）
void defense_reset();                   // 布谷御环：重开一局（下方定义）
void defense_release_all_injected();    // 布谷御环：松开全部已注入原键（下方定义）
// 多键折叠注入状态定义在下方折叠注入区；auto_release_all 兜底清空时也要用到。
extern unsigned int g_fold_injected_mask[kLanes];  // 每显示轨实际注入的原始音级掩码
extern bool g_lane_injected[kLanes];               // 原始音级当前是否处于按下态
extern int  g_lane_owner[kLanes];                  // 当前按下态归属的显示轨
void auto_release_all() {
    for (int l = 0; l < kLanes; ++l) auto_release(l);
    remap_release_all();             // 普通 7 轨改键映射注入的固定键也一并松开
    brick_release_all_injected();    // 布谷接盘自动发键残留也一并松开
    stage_release_all_injected();    // 布谷传说自动发键残留也一并松开
    defense_release_all_injected();  // 布谷御环自动发键残留也一并松开
    for (int d = 0; d < kLanes; ++d) {
        fold_release_injected(d);
        g_unit_idx[d] = -1;
        g_unit_step[d] = 0;
    }
    for (int l = 0; l < kLanes; ++l) {
        g_fold_injected_mask[l] = 0;
        g_lane_injected[l] = false;
        g_lane_owner[l] = -1;
    }
    fold_lifts_clear();
}

// ---- 多键折叠注入（按命中音级）-----------------------------
// 玩家按显示轨 d 的物理键，命中该轨上的音符后：
//   1) 吞掉物理键（key_proc 里 return 1，不让它到达游戏）
//   2) 只按命中的原始音级注入游戏键（"按 D 发 A"，不是"按 D 发 A+S"）
// 同一显示轨上同刻有多个原始音时才一起发；松开只释放实际发出的键。
constexpr i64 kFoldChordUs = 15000;              // 与编译期同刻归并阈值一致
unsigned int g_fold_injected_mask[kLanes] = {};  // 每显示轨实际注入的原始音级掩码
// 原始音级注入状态跨显示轨协调：折叠后相邻显示轨可能命中同一个原始音
//（2k 只有两条显示轨交替，同音连按尤其常见）。若该键仍处于按下态就直接再
// KEYDOWN，游戏会把这次按下吞掉，随后旧显示轨松手又把键放掉，表现为漏音。
bool g_lane_injected[kLanes] = {};
int  g_lane_owner[kLanes] = {-1, -1, -1, -1, -1, -1, -1};   // 当前按下态归属的显示轨
// 手动折叠跟弹的注入键提前抬起计划（Bugu Tunes 竖笛规则的手动版，与自动弹奏的尾部间隙一致）：
// 玩家按住某显示轨时，对每个已注入的原始音级记录「下一同音级音符到达前 kInjMaxRegapUs」
// 作为提前抬键时刻；到点只松开注入键（显示轨 held / 长音判定 / 计分都不动），
// 让下一个同键音（通常是另一条显示轨）按下时有真实抬起间隙，不再同帧抬按。
// 仅手动跟弹（非演示 / 非自动弹奏）使用；自动弹奏由主循环按音符自然结束定时抬键。
i64 g_fold_lift_at[kLanes] = {};
int g_fold_lift_owner[kLanes] = {-1, -1, -1, -1, -1, -1, -1};

void fold_inject_lanes(int disp, const int* lanes, int cnt, bool down) {
    if (disp < 0 || disp >= kLanes) return;
    unsigned int& mask = g_fold_injected_mask[disp];

    if (!down) {
        for (int lane = 0; lane < kLanes; ++lane) {
            const unsigned int bit = 1u << lane;
            if (!(mask & bit)) continue;
            inject_key_raw(studio::keys::kGameLaneKeys[lane], false);  // 游戏固定键，授权失效也必须松开
            g_lane_injected[lane] = false;
            if (g_lane_owner[lane] == disp) g_lane_owner[lane] = -1;
            mask &= ~bit;
        }
        return;
    }

    if (!fold_inject_armed() || mask != 0) return;
    if (!game_in_foreground()) return;   // 目标不在前台：不注入，避免打到别的窗口
    for (int i = 0; i < cnt; ++i) {
        const int lane = lanes[i];
        if (lane < 0 || lane >= kLanes) continue;
        const unsigned int bit = 1u << lane;
        if (mask & bit) continue;
        if (g_lane_injected[lane]) {
            // 该原始键还被另一条显示轨按着（长按未到提前抬键时刻 / 玩家提前按下下一键）：
            // 先松开旧键并把所有权转给本显示轨（旧显示轨之后松手不会再误放这个键）；
            // 紧接着的按下若距这次松开不足同键间隙，由注入出口（inject_key_raw）推迟到
            // 满间隙再发，避免同帧抬按被游戏吞掉。
            const int old = g_lane_owner[lane];
            if (old >= 0 && old < kLanes) {
                g_fold_injected_mask[old] &= ~bit;
                g_press_lanes_mask[old] &= ~bit;   // 旧显示轨不再持有该音，暂停恢复时不会抢回
            }
            inject_key_raw(studio::keys::kGameLaneKeys[lane], false);
        }
        // 游戏固定轨道键（A S D F J K L）：改绑只影响玩家按键，不改游戏键位
        inject_key(studio::keys::kGameLaneKeys[lane], true);
        g_lane_injected[lane] = true;
        g_lane_owner[lane] = disp;
        mask |= bit;
    }
}

void fold_release_injected(int disp) {
    if (disp < 0 || disp >= kLanes) return;
    if (g_fold_injected_mask[disp]) fold_inject_lanes(disp, nullptr, 0, false);
}

// 并轨内部自动切换到下一个原始音：先放旧键，再按新键。
void fold_switch_lanes(int disp, const int* lanes, int cnt) {
    fold_release_injected(disp);
    fold_inject_lanes(disp, lanes, cnt, true);
}

// 提前松开某原始音级的注入键（只松注入键：显示轨按住态 / 长音 holding / 判定都不动）。
void fold_lift_release(int lane) {
    if (lane < 0 || lane >= kLanes) return;
    const int owner = g_fold_lift_owner[lane];
    g_fold_lift_owner[lane] = -1;
    g_fold_lift_at[lane] = 0;
    const unsigned int bit = 1u << lane;
    if (owner < 0 || owner >= kLanes) return;
    if (!(g_fold_injected_mask[owner] & bit)) return;   // 已松开 / 已易主
    if (g_lane_owner[lane] != owner) return;
    inject_key_raw(studio::keys::kGameLaneKeys[lane], false);
    g_fold_injected_mask[owner] &= ~bit;
    g_press_lanes_mask[owner] &= ~bit;   // 暂停恢复时不再把已抬起的尾音重新按下
    g_lane_injected[lane] = false;
    g_lane_owner[lane] = -1;
}

// 每帧处理到期的手动折叠提前抬键。
void tick_fold_lifts(i64 tj) {
    for (int lane = 0; lane < kLanes; ++lane) {
        if (g_fold_lift_owner[lane] < 0) continue;
        if (tj >= g_fold_lift_at[lane]) fold_lift_release(lane);
    }
}
void fold_lifts_clear() {
    for (int lane = 0; lane < kLanes; ++lane) {
        g_fold_lift_at[lane] = 0;
        g_fold_lift_owner[lane] = -1;
    }
}

// 取合并单元中从 step 开始、同一原始时刻（±15ms）的全部音级。
int fold_unit_group_lanes(const FoldUnit& u, size_t step, int* out) {
    if (step >= u.ats.size()) return 0;
    const i64 at0 = u.ats[step];
    int cnt = 0;
    for (size_t k = step; k < u.ats.size() && u.ats[k] <= at0 + kFoldChordUs; ++k) {
        const int lane = u.lanes[k];
        bool seen = false;
        for (int j = 0; j < cnt; ++j) if (out[j] == lane) { seen = true; break; }
        if (!seen) out[cnt++] = lane;
    }
    return cnt;
}

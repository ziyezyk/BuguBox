// app_input.inl —— app_main.cpp 节段实现：只读键盘钩子与输入事件入队
// 由 app_main.cpp 在匿名命名空间内 #include；与本编译单元共享全部内部状态，不单独编译。

// ---------------------------------------------------------------- 键盘（只读）

// 钩子只读：把按下与抬起都记下来（长按判定必须知道松手时刻）。
// 自动重复的 keydown 由 press_lane 里的 held 位挡掉。
struct KeyEv { int vk; i64 ts; bool down; };
constexpr int kKeyQueueCap = 256;   // 一次消息泵可能回灌大量事件（主线程卡顿后），留足余量
KeyEv g_q[kKeyQueueCap];
int   g_qn = 0;
int   g_q_dropped = 0;              // 队列满时丢弃的最旧事件数：处理完按物理键状态重同步按住态
inline void keyq_push(int vk, i64 ts, bool down) {
    if (g_qn >= kKeyQueueCap) {
        std::memmove(g_q, g_q + 1, sizeof(KeyEv) * (size_t)(kKeyQueueCap - 1));
        g_qn = kKeyQueueCap - 1;
        ++g_q_dropped;
    }
    g_q[g_qn].vk = vk;
    g_q[g_qn].ts = ts;
    g_q[g_qn].down = down;
    ++g_qn;
}

// 前台是否属于本会话：游戏窗口或叠加层自己（未对齐时的独立打谱窗口）。
// 轨道键只在会话窗口位于前台时记录，避免在浏览器、聊天框打字时误触发判定。
// 操作热键（退出 / 播放暂停 / 重新对齐 / 手动对齐 / 对齐前 Esc）则始终全局监听：
// 用户切到别的窗口回消息时也能按 F9 直接关掉叠加层。
bool input_target_active() {
    const HWND fg = GetForegroundWindow();
    if (!fg) return false;
    if (g_game_hwnd && IsWindow(g_game_hwnd) && fg == g_game_hwnd) return true;
    if (g_overlay_hwnd && IsWindow(g_overlay_hwnd) && fg == g_overlay_hwnd) return true;
    return false;
}

// 注入目标（游戏窗口）是否存在且仍有效。游戏未运行时（桌面独立显示层）没有目标窗口，
// 自动弹奏只走判定/画面、不注入按键，也不应因为“目标不在前台”被暂停。
bool game_window_present() {
    return g_game_hwnd != nullptr && IsWindow(g_game_hwnd) != 0;
}

// 注入目标（游戏窗口）是否在前台：SendInput 会发给当前前台窗口，
// 只有游戏真正在前台时才允许按下注入，避免把按键打进别的程序。
bool game_in_foreground() {
    return game_window_present() && GetForegroundWindow() == g_game_hwnd;
}

inline bool horizontal_active();
// 键组激活：2K 谱面（横向 / 竖向）用 2K 两组（F / J 轨），1K 谱面用 1K 组（单轨）。
inline bool key_groups_active();
// 键组查询：在激活的键组里查 vk；返回组下标（0/1/2），*disp_out 写显示轨，*slot_out 写槽位；
// 不属于激活键组返回 -1。
inline int key_group_lookup(int vk, int* disp_out = nullptr, int* slot_out = nullptr);

// 普通 7 轨改键映射（按 Z 发 A）：返回 true 表示该键已由映射处理并需吞掉物理键
// （事件已入队叠层判定）；返回 false 走原有透传入队。实现在 g_app 之后。
bool remap_key_filter(int vk, bool down);
// 未对齐独立演奏（桌面叠层自己当界面）：手动对齐 / 演示 / 已对齐游戏不适用。
bool standalone_play_mode();
// 未对齐独立演奏且叠层当前位于前台（拥有键盘焦点）。
bool standalone_overlay_focused();
// 是否为本局绑定的轨道键（含 2K/1K 键组、折叠谱显示轨键）。
bool is_bound_lane_key(int vk);
// 释放所有由改键映射注入的固定游戏键（退出 / 曲终 / 暂停 / 暂停切出前台时调用）。
void remap_release_all();

LRESULT CALLBACK key_proc(int code, WPARAM wp, LPARAM lp) {
    const bool down = (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN);
    const bool up   = (wp == WM_KEYUP || wp == WM_SYSKEYUP);
    if (code == HC_ACTION && (down || up)) {
        auto* k = reinterpret_cast<KBDLLHOOKSTRUCT*>(lp);
        // 自动弹奏自己 SendInput 注入的键带 LLKHF_INJECTED：不进判定队列，避免自注入回路
        // （判定由 demo 路径按谱面精确时刻喂入；注入的键只发给游戏窗口）。
        if (k->flags & LLKHF_INJECTED) return CallNextHookEx(nullptr, code, wp, lp);
        const int vk = (int)k->vkCode;
        // 钩子给的是物理键码：左右 Shift 分别是 VK_LSHIFT / VK_RSHIFT，
        // 而绑定表里的 Shift 统一归一化为 VK_SHIFT。布谷接盘按键比较前先归一化，
        // 否则默认「Shift 加速」永远匹配不上钩子键码（未对齐独立演奏会吞掉物理键，
        // 异步键态兜底也读不到，表现为 Shift 加速失效、改绑普通键才生效）。
        const int nvk = studio::normalize_key_vk(vk);
        // 布谷御环（键盘模式）：在钩子层维护四键按住态与按下时刻（qpc us，仅在 up→down 边沿记录，
        // 系统自动重复不刷新时间，避免长按的旧键被自动重复“顶成”后按）。全局记录，这样暂停 /
        // 失焦 / 切到别的窗口时松键也能及时清掉，不会卡在旧方向；是否真正驱动盾牌由主循环
        // 按 defense_active / !g_defense_mouse / 暂停冻结 / 前台判断。
        if (defense_active() && !g_defense_mouse) {
            const i64 t_down = qpc_us();
            for (int b = 0; b < studio::keys::DefenseKeyCount; ++b) {
                if (nvk == g_keys.defense_get(b)) {
                    if (down) {
                        if (!g_defense_keys.down[b]) {
                            g_defense_keys.down[b] = true;
                            g_defense_keys.down_at[b] = t_down;
                        }
                    } else {
                        g_defense_keys.down[b] = false;
                        g_defense_keys.down_at[b] = 0;
                    }
                    break;
                }
            }
        }
        // 布谷接盘：在钩子层记录移动键按住态。钩子对物理键会返回 1 吞掉（既不传给游戏、
        // 在未对齐独立演奏里也不传给后方程序），被吞掉的键 GetAsyncKeyState 读不到按下态，
        // 所以按住态必须由钩子自己维护，主循环轮询这份状态（改键即时生效：每次都按当前绑定比较）。
        if (g_brick && !g_brick_mouse) {
            for (int b = 0; b < studio::keys::BrickKeyCount; ++b) {
                if (nvk == g_keys.brick_get(b)) {
                    g_brick_held[b] = down;
                    break;
                }
            }
        }
        // 未对齐独立演奏：叠层有焦点时拦截全部按键（不让任何键漏到后方程序），
        // 其中轨道键与操作热键入队参与判定/控制；失焦后主循环会自动暂停，
        // 按键交还后方程序，只保留退出 / 重新对齐 / 手动对齐三个全局热键。
        if (standalone_play_mode()) {
            if (standalone_overlay_focused()) {
                const bool hotkey = vk == g_keys.exit || vk == g_keys.play_pause ||
                                    vk == g_keys.restart || vk == g_keys.realign ||
                                    vk == g_keys.manual_align || vk == VK_ESCAPE;
                if (is_bound_lane_key(vk) ||
                    (defense_active() && !g_defense_mouse && is_defense_key(nvk)) || hotkey)
                    keyq_push(vk, qpc_us(), down);
                return 1;   // 吞掉全部按键：有焦点时键盘只属于叠层
            }
            const bool hotkey = vk == g_keys.exit || vk == g_keys.realign ||
                                vk == g_keys.manual_align;
            if (hotkey) keyq_push(vk, qpc_us(), down);
            return CallNextHookEx(nullptr, code, wp, lp);
        }
        // 手动对齐时叠加层不抢焦点（通常还开着点击穿透），焦点可能停在别的窗口，
        // 因此调参按键（方向键 / Enter / Esc）必须全局记录；退出键始终全局生效。
        // 普通演奏时：操作热键仍全局入队（在聊天窗口里也能按 F9 关掉叠加层），
        // 轨道键不入队，避免在其它程序打字时触发判定。
        if (!input_target_active() && !g_manual_mode) {
            const bool hotkey = vk == g_keys.exit || vk == g_keys.play_pause ||
                                vk == g_keys.restart || vk == g_keys.realign ||
                                vk == g_keys.manual_align || (vk == VK_ESCAPE && !g_L.aligned);
            if (hotkey) keyq_push(vk, qpc_us(), down);
            return CallNextHookEx(nullptr, code, wp, lp);
        }
        // 布谷接盘：盘子移动键（左/右/加速）由主循环轮询按住态读取，物理键吞掉不传给游戏
        // （游戏收到的是软件按谱面自动注入的原始音级键）；仅在游戏前台时吞，避免影响别的程序。
        if (brick_active() && !g_brick_mouse && !g_manual_mode && game_in_foreground() &&
            (nvk == g_keys.brick_get(studio::keys::BrickLeft) ||
             nvk == g_keys.brick_get(studio::keys::BrickRight) ||
             nvk == g_keys.brick_get(studio::keys::BrickBoost))) {
            return 1;
        }
        // 布谷御环（键盘模式）：四键改动已由钩子在全局维护，游戏前台时吞掉物理键（命中后由
        // 软件按原音级注入游戏键），事件照常入队走统一分发（兼容 --key-at 合成事件）。
        if (defense_active() && !g_defense_mouse && !g_manual_mode && game_in_foreground() &&
            is_defense_key(nvk)) {
            keyq_push(vk, qpc_us(), down);
            return 1;
        }
        // 布谷传说：盾牌键（左 / 上 / 右）在游戏前台时吞掉不传给游戏，事件照常入队由主循环切盾；
        // 命中后由软件按该音原始音级注入游戏键。
        if (stage_active() && !g_manual_mode && game_in_foreground() && is_stage_key(nvk)) {
            keyq_push(vk, qpc_us(), down);
            return 1;
        }
        // 折叠映射注入时，玩家按的物理键要吞掉：判定照记（下面入队），但不让它
        // 到达游戏，否则游戏同时收到物理键 + 注入的原始键。只在游戏前台时吞，
        // 免得影响用户在别的程序里打字。
        if (fold_inject_armed() && !g_manual_mode && game_in_foreground()) {
            bool is_fold_key = false;
            if (key_groups_active()) {
                // 2K / 1K 键组：组内全部物理键都算轨道键（如 2K 的 D/S/A、K/L/;，1K 的 8 个键）
                is_fold_key = key_group_lookup(vk) >= 0;
            } else {
                for (int d = 0; d < g_fold_keys && !is_fold_key; ++d)
                    if (vk == g_keys.lane[fold_key_index(d)]) is_fold_key = true;
            }
            if (is_fold_key) {
                keyq_push(vk, qpc_us(), down);
                return 1;   // 吞掉：游戏不会收到玩家物理键，只收到注入的原始键
            }
        }
        // 普通 7 轨谱改键映射：游戏内 A S D F J K L 固定不可改；玩家按自定义轨道键时
        // 吞掉物理键，向游戏注入该轨对应的固定键（按 Z 发 A），事件照常入队给叠层判定。
        if (!g_manual_mode && remap_key_filter(vk, down)) return 1;
        keyq_push(vk, qpc_us(), down);
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

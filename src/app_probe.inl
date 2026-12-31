// app_probe.inl —— app_main.cpp 节段实现：画质探针（--selftest 离屏绘制与渲染耗时测试）
// 由 app_main.cpp 在匿名命名空间内 #include；与本编译单元共享全部内部状态，不单独编译。

// ---------------------------------------------------------------- 画质探针
// 分层窗口 + GDI+ 有个老坑：往 32 位 DIB 里画半透明时，写进去的是
// 预乘 alpha 还是直通 alpha，实测不一致。这里画两个已知像素、读回来判定，
// 结果写到 render-probe.txt，用来决定 present 前要不要做一次预乘修正。

// 仅调试构建（BUGUBOX_DEV_TOOLS）保留 --selftest；发布版不编入探针与其产物写出代码。
#ifdef BUGUBOX_DEV_TOOLS
int run_probe() {
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return 1;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = 64;
    bi.bmiHeader.biHeight = -64;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib) {
        DeleteDC(dc);
        return 1;
    }
    HGDIOBJ old = SelectObject(dc, dib);
    std::memset(bits, 0, 64 * 64 * 4);

    {
        Graphics g(dc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintAntiAlias);
        SolidBrush a(rgba(128, 255, 255, 255));
        g.FillRectangle(&a, RectF(0.0f, 0.0f, 8.0f, 8.0f));
        SolidBrush b(rgba(128, 255, 0, 0));
        g.FillRectangle(&b, RectF(16.0f, 0.0f, 8.0f, 8.0f));
        SolidBrush c(rgba(255, 0, 255, 0));
        g.FillRectangle(&c, RectF(32.0f, 0.0f, 8.0f, 8.0f));
    }

    auto* px = (const BYTE*)bits;
    auto at = [&](int x, int y, int ch) { return (int)px[((size_t)y * 64 + x) * 4 + ch]; };
    FILE* f = _wfopen((module_dir() + L"\\render-probe.txt").c_str(), L"wb");
    if (f) {
        fprintf(f, "white a=128 -> b=%d g=%d r=%d a=%d\n", at(4, 4, 0), at(4, 4, 1), at(4, 4, 2),
                at(4, 4, 3));
        fprintf(f, "red   a=128 -> b=%d g=%d r=%d a=%d\n", at(20, 4, 0), at(20, 4, 1),
                at(20, 4, 2), at(20, 4, 3));
        fprintf(f, "green a=255 -> b=%d g=%d r=%d a=%d\n", at(36, 4, 0), at(36, 4, 1),
                at(36, 4, 2), at(36, 4, 3));
        const char* verdict = (at(20, 4, 2) > 100) ? "PREMULTIPLIED" : "STRAIGHT";
        fprintf(f, "verdict: %s\n", verdict);
        fclose(f);
    }

    SelectObject(dc, old);
    DeleteObject(dib);
    DeleteDC(dc);
    return 0;
}
#endif   // BUGUBOX_DEV_TOOLS

int run_gui(const std::wstring& chart_path) {
    // 加载谱面
    std::string text;
    if (!file_read_all(chart_path, text)) {
        MessageBoxW(nullptr, (L"读不到谱面：\n" + chart_path).c_str(), L"布谷音盒", MB_ICONERROR);
        return 2;
    }
    ParseResult pr = chart_parse(text, g_app.chart);
    if (!pr.ok) {
        wchar_t msg[512];
        swprintf(msg, 512, L"谱面解析失败（第 %d 行）：%ls", pr.line,
                 from_u8(pr.msg).c_str());
        MessageBoxW(nullptr, msg, L"布谷音盒", MB_ICONERROR);
        return 3;
    }
    if (g_app.chart.notes.empty()) {
        MessageBoxW(nullptr, L"谱面里没有音符。", L"布谷音盒", MB_ICONERROR);
        return 4;
    }
    g_app.rating_key = chart_rating::key_from_path(chart_path);   // 曲终评分写到该键
    g_app.chart.sort_notes();
    sync_fold_from_chart();   // 同步谱面折叠信息；合并单元压缩成运行时长按视图，不写盘

    // 窗口
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"BuguBoxOverlay";
    if (!RegisterClassExW(&wc)) return 5;

    // 对齐游戏：先找窗口、抓一帧认键帽，再按实测几何建窗口。
    // 此刻自己的窗口还没建，抓不到自己画的轨道。
    GameGeom gg;
    if (g_app.want_align) {
        std::string why;
        if (align_to_game(gg, &why)) {
            apply_game_layout(gg);
            g_game = gg;
            g_aligned_by_manual = false;
        } else {
            // 自动识别失败：如果保存过手动对齐档案，按当前客户区换算直接兜底
            GameGeom frame, mg;
            if (studio::manual_align_valid(g_manual) && find_game(frame) &&
                make_manual_geom(frame, g_manual, &mg)) {
                gg = mg;
                apply_game_layout(gg);
                g_game = gg;
                g_aligned_by_manual = true;
                g_align_why.clear();
                if (g_log) {
                    fprintf(g_log, "manual-align: auto-align failed (%s), fallback to [align]\n",
                            why.c_str());
                    fflush(g_log);
                }
            } else {
                design_layout();
                g_align_why = why;
            }
        }
    } else {
        design_layout();
    }

    // 渲染后端：默认优先 GPU（D3D11 + Direct2D + DirectComposition 透明交换链）；
    // 初始化失败自动回退 GDI+ 分层窗口（调试构建可用 --render=gdi 强制旧路径 / --render=gpu 强制 GPU）。
    auto create_overlay = [&](DWORD extra_ex) -> HWND {
        return CreateWindowExW(extra_ex | WS_EX_TOPMOST | WS_EX_TOOLWINDOW, wc.lpszClassName,
                               L"布谷音盒 · 跟弹层", WS_POPUP, 0, 0, g_L.win_w, g_L.win_h,
                               nullptr, nullptr, wc.hInstance, nullptr);
    };
    bool gpu_on = false;
    HWND hwnd = nullptr;
    if (g_render_mode != 2 && gfx_init_device()) {
        // NOREDIRECTIONBITMAP 负责 DirectComposition 的无重定向表面透明合成；
        // 同时加 WS_EX_LAYERED：仅 WS_EX_TRANSPARENT 对无重定向表面的窗口不生效鼠标穿透，
        // 分层窗口才会在命中测试时让 WS_EX_TRANSPARENT 的点击落到下层游戏窗口。
        hwnd = create_overlay(WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED);
        if (hwnd) SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
        if (hwnd && gfx_attach(hwnd, g_L.win_w, g_L.win_h)) {
            gpu_on = true;
        } else {
            if (hwnd) {
                DestroyWindow(hwnd);
                hwnd = nullptr;
            }
            gfx_shutdown_device();
            if (g_render_mode == 1)
                cli_warn(L"布谷音盒: GPU 渲染初始化失败，已回退 GDI+ 渲染\n");
        }
    } else if (g_render_mode == 1) {
        cli_warn(L"布谷音盒: GPU 渲染不可用，已回退 GDI+ 渲染\n");
    }
    g_gfx_gpu = gpu_on;
    if (!hwnd) {
        hwnd = create_overlay(WS_EX_LAYERED);
        if (!hwnd) return 6;
    }
    g_overlay_hwnd = hwnd;

    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    int x = 0, y = 0;
    if (g_L.aligned) {
        x = gg.x;
        y = gg.y;
    } else {
        x = (sw - g_L.win_w) / 2;
        y = sh > g_L.win_h + 80 ? 40 : 0;
    }
    // 未对齐独立演奏：显示时直接激活并取得键盘焦点（已对齐时仍不抢游戏焦点）
    SetWindowPos(hwnd, HWND_TOPMOST, x, y, g_L.win_w, g_L.win_h,
                 SWP_SHOWWINDOW | (g_L.aligned ? SWP_NOACTIVATE : 0u));
    focus_overlay_if_standalone();

    if (!g_app.sf.create(hwnd, g_L.win_w, g_L.win_h)) {
        DestroyWindow(hwnd);
        g_overlay_hwnd = nullptr;
        gfx_shutdown_device();
        return 7;
    }
    build_fonts();

    // 对齐游戏后窗口盖满整个客户区：默认穿透，否则玩家点不到游戏里的按钮。
    // 设置页把「演奏时点击穿透」关掉时不加 WS_EX_TRANSPARENT（悬浮层自己接收鼠标）。
    if (g_L.aligned && g_click_through_pref) {
        g_app.click_through = true;
        LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex | WS_EX_TRANSPARENT);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    }

    // 键盘只读钩子（不注入、不拦截）
    HHOOK hook = SetWindowsHookExW(WH_KEYBOARD_LL, key_proc, GetModuleHandleW(nullptr), 0);
    const DWORD hook_err = hook ? 0 : GetLastError();
    if (!hook && !g_app.demo && !auto_play_armed() && g_app.test_keys.empty()) {
        // 没有钩子就收不到任何物理按键，手动跟弹判定完全不可用：明确提示并退出，
        // 不能静默显示一个"看似能用但按键无反应"的悬浮层。
        wchar_t msg[320];
        swprintf(msg, 320,
                 L"键盘钩子安装失败（错误码 %lu）：无法接收按键，跟弹判定不可用。\n\n"
                 L"请关闭可能拦截键盘钩子的安全软件后重试，或以管理员身份运行。",
                 (unsigned long)hook_err);
        MessageBoxW(hwnd, msg, L"布谷音盒", MB_ICONERROR | MB_OK);
        g_app.sf.destroy_all();
        DestroyWindow(hwnd);
        free_fonts();
        gfx_shutdown_device();
        return 8;
    }

    timeBeginPeriod(1);
    gfx_init_clock();
    gfx_init_wait_timer();
    g_app.start = qpc_us();   // 墙钟起点：--exit-after / --key-at 按它计时（重开不重置）
    reset_session();

    FILE* log = _wfopen((module_dir() + L"\\app-run.log").c_str(), L"wb");
    g_log = log;
    // 主界面启动的跟弹层会带 --parent-pid=：拿到父进程句柄后每帧轮询，
    // 父进程一旦退出（无论正常关闭还是被强制结束）就退出本层，避免残留副进程。
    HANDLE parent_proc = nullptr;
    if (g_parent_pid != 0) parent_proc = OpenProcess(SYNCHRONIZE, FALSE, g_parent_pid);
    if (log && g_parent_pid != 0)
        fprintf(log, "parent: pid=%lu watch=%s\n", (unsigned long)g_parent_pid,
                parent_proc ? "on" : "unavailable");
    if (log) {
        write_cli_warnings(log);
        if (!hook)
            fprintf(log, "hook: install failed err=%lu (demo/auto continues without keyboard input)\n",
                    (unsigned long)hook_err);
        // 日志脱敏：只记谱面文件名（不写本机绝对路径），钩子只记是否安装成功（不写地址）
        fprintf(log,
                "chart=%s notes=%d fold=%d units=%d brick=%d stage=%d defense=%d dur_ms=%lld bpm=%g step=%d demo=%d speed=%.2f hook=%d\n",
                to_u8(log_basename(chart_path)).c_str(), (int)g_app.chart.notes.size(), g_fold_keys,
                (int)g_fold_units.size(), (int)g_brick, (int)g_stage, (int)g_defense,
                (long long)(g_app.chart.end_us() / 1000),
                g_app.chart.bpm, g_app.chart.step, (int)g_app.demo, g_app.speed,
                (int)(hook != nullptr));
        fprintf(log, "judge=%s win_ms=%lld/%lld/%lld hold_ms=%lld@%d%%+%lld demo_off_us=%lld\n",
                jw().key, (long long)(jw().perfect / 1000), (long long)(jw().great / 1000),
                (long long)(jw().good / 1000), (long long)(jw().hold_miss_cap / 1000),
                jw().hold_miss_pct, (long long)(jw().hold_great / 1000),
                (long long)g_app.demo_off_us);
        if (g_log_verbose) {
            fprintf(log,
                    "align=%d win=%dx%d@(%d,%d) key_cx0=%.1f spacing=%.1f key_r=%.1f cy=%.1f "
                    "panel=%.0f..%.0f glyphs=%d\n",
                    (int)g_L.aligned, g_L.win_w, g_L.win_h, g_game.x, g_game.y, g_L.cx0,
                    g_L.spacing, g_L.key_r, g_L.cy, g_L.panel_l, g_L.panel_r, (int)g_L.glyphs);
            if (g_aligned_by_manual)
                fprintf(log,
                        "manual-align: applied from settings.ini cx0=%.1f cy=%.1f spacing=%.1f "
                        "key_r=%.1f client=%dx%d\n",
                        g_L.cx0, g_L.cy, g_L.spacing, g_L.key_r, g_manual.client_w,
                        g_manual.client_h);
        } else {
            // 默认只记录对齐结果，不写窗口尺寸 / 坐标 / 键帽几何（需要排查时加 --log-verbose）
            fprintf(log, "align=%d glyphs=%d manual_align=%d\n", (int)g_L.aligned,
                    (int)g_L.glyphs, (int)g_aligned_by_manual);
        }
        fprintf(log, "env: elevated=%d raise_ok=%d\n", (int)g_was_elevated, (int)g_raise_ok);
        fprintf(log, "clock: refresh_hz=%d compositor_wait=%d highres_timer=%d\n", g_gfx_refresh_hz,
                gfx_wait_clock ? 1 : 0, g_gfx_wait_timer_highres ? 1 : 0);
        fprintf(log, "prefs: hud=%d panel=%d click_through=%d auto_align=%d visual_ms=%.0f "
                     "judge_ms=%.0f note_speed=%.1f travel_ms=%.0f brick_mouse=%d defense_mouse=%d "
                     "fps_limit=%d render=%s\n",
                (int)g_app.hud, (int)g_app.panel, (int)g_click_through_pref,
                (int)g_app.want_align, g_app.visual_ms, g_app.judge_ms,
                studio::note_speed_seconds(g_note_speed), g_travel_ms, (int)g_brick_mouse,
                (int)g_defense_mouse, g_fps_limit, g_gfx_gpu ? "gpu" : "gdi");
        {
            std::string lanes;
            for (int i = 0; i < kLanes; ++i) {
                if (i) lanes += ",";
                lanes += to_u8(studio::key_token(g_keys.lane[i]));
            }
            fprintf(log, "keys: lane=%s play_pause=%s restart=%s realign=%s manual_align=%s exit=%s "
                         "brick_left=%s brick_right=%s brick_boost=%s "
                         "stage_left=%s stage_up=%s stage_right=%s "
                         "defense_up=%s defense_down=%s defense_left=%s defense_right=%s\n",
                    lanes.c_str(),
                    to_u8(studio::key_token(g_keys.play_pause)).c_str(),
                    to_u8(studio::key_token(g_keys.restart)).c_str(),
                    to_u8(studio::key_token(g_keys.realign)).c_str(),
                    to_u8(studio::key_token(g_keys.manual_align)).c_str(),
                    to_u8(studio::key_token(g_keys.exit)).c_str(),
                    to_u8(studio::key_token(g_keys.brick_get(studio::keys::BrickLeft))).c_str(),
                    to_u8(studio::key_token(g_keys.brick_get(studio::keys::BrickRight))).c_str(),
                    to_u8(studio::key_token(g_keys.brick_get(studio::keys::BrickBoost))).c_str(),
                    to_u8(studio::key_token(g_keys.stage_get(studio::keys::StageLeft))).c_str(),
                    to_u8(studio::key_token(g_keys.stage_get(studio::keys::StageUp))).c_str(),
                    to_u8(studio::key_token(g_keys.stage_get(studio::keys::StageRight))).c_str(),
                    to_u8(studio::key_token(g_keys.defense_get(studio::keys::DefenseUp))).c_str(),
                    to_u8(studio::key_token(g_keys.defense_get(studio::keys::DefenseDown))).c_str(),
                    to_u8(studio::key_token(g_keys.defense_get(studio::keys::DefenseLeft))).c_str(),
                    to_u8(studio::key_token(g_keys.defense_get(studio::keys::DefenseRight))).c_str());
        }
        if (!g_align_why.empty()) fprintf(log, "align_fail=%s\n", g_align_why.c_str());
        if (!g_app.running)
            fprintf(log, "play: waiting for start (key=%s)\n",
                    to_u8(studio::key_token(g_keys.play_pause)).c_str());
        fflush(log);
    }

    i64 next = qpc_us();
    i64 fps_t0 = next;
    int fps_n = 0;
    g_app.fps_t0 = fps_t0;
    i64 prev_t0 = 0;
    i64 prev_t3 = 0;
    i64 slow_n = 0;
    double max_dt = 0.0, max_work = 0.0;
    int work_tick = 0;   // 帧统计采样节拍：每 20 帧重算一次 p50 / p99

    while (true) {
        MSG msg;
        bool quit = false;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                quit = true;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!quit && parent_proc &&
            WaitForSingleObject(parent_proc, 0) == WAIT_OBJECT_0) {
            quit = true;   // 主界面进程已退出：跟着退出（下方统一松键）
            if (log) {
                fprintf(log, "parent: main window process exited, overlay closing\n");
                fflush(log);
            }
        }
        if (quit) { auto_release_all(); break; }   // 退出前松开所有注入键，避免游戏里卡键

        i64 now = qpc_us();
        if (g_app.exit_after_ms > 0 &&
            now - g_app.start > g_app.exit_after_ms * 1000) {
            PostQuitMessage(0);
        }

        // 跟着游戏窗口走：改分辨率 / 挪位置 / 迟到的对齐机会
        poll_game_window(now);

        // 自动弹奏前台保护：只在「已对齐游戏」且游戏窗口存在、未处于手动对齐时，
        // 离开前台才暂停并松开已注入键（不向别的窗口打字），回到游戏后续播。
        // 未对齐时叠加层是桌面独立显示层（没有可注入的对齐目标），即便后台仍开着
        // 游戏窗口也不该因为“游戏不在前台”一直自动暂停；注入出口 auto_press 自身
        // 仍要求 game_in_foreground，不会把按键打进其它窗口。
        if (!g_app.demo && !g_manual_mode && auto_play_armed() &&
            g_L.aligned && game_window_present()) {
            if (!game_in_foreground()) {
                if (g_app.running) {
                    pause_playing(now);
                    auto_release_all();
                    g_focus_paused = true;
                    if (log) {
                        fprintf(log, "focus: target left foreground, auto-play paused\n");
                        fflush(log);
                    }
                }
            } else if (g_focus_paused) {
                g_focus_paused = false;
                if (g_app.paused && !g_app.finished) {
                    start_playing(now);
                    if (log) {
                        fprintf(log, "focus: target back in foreground, auto-play resumed\n");
                        fflush(log);
                    }
                }
            }
        } else if (g_focus_paused) {
            g_focus_paused = false;
        }

        // 未对齐独立演奏：叠层失去键盘焦点（鼠标点了别的应用 / 切到后台）时自动暂停，
        // 并松开仍按住的轨道（失焦后钩子不再拦截，抬起事件可能收不到）。
        // 不自动续播：点回叠层后按播放/暂停键继续。
        if (standalone_play_mode() && !standalone_overlay_focused() && g_app.running) {
            pause_playing(now);
            const i64 t_lost = song_us(now) - (i64)(g_app.judge_ms * 1000.0);
            const int nkeys = display_keys();
            for (int l = 0; l < nkeys; ++l)
                if (g_app.held[l]) release_lane(l, t_lost);
            if (log) {
                fprintf(log, "focus: standalone overlay lost foreground, paused\n");
                fflush(log);
            }
        }

        // 手动跟弹时前台切到别的程序：把仍按住的轨道按松手结算，避免 keyup 未入队
        // 导致长按卡住 / 被误算按满（自动弹奏与演示不走物理键盘按住态，不处理）。
        // 未对齐独立演奏已由上方失焦自动暂停处理，不在这里重复。
        if (!g_manual_mode && g_app.running && !g_app.demo && !auto_play_armed() &&
            !standalone_play_mode() && !input_target_active()) {
            const i64 t_lost = song_us(now) - (i64)(g_app.judge_ms * 1000.0);
            const int nkeys = display_keys();
            for (int l = 0; l < nkeys; ++l)
                if (g_app.held[l]) release_lane(l, t_lost);
            remap_release_all();   // 已注入游戏的固定键也松开，避免切走期间游戏卡键
        }

        // --key-at=：到点把合成按下/抬起写进同一个按键队列（调试开关；
        // 判定仍用事件时刻，和真实钩子事件走完全相同的分支）
        if (!g_app.test_keys.empty()) {
            const i64 elapsed_ms = (now - g_app.start) / 1000;
            for (auto& tk : g_app.test_keys) {
                if (!tk.down_sent && elapsed_ms >= tk.at_ms) {
                    tk.down_sent = true;
                    tk.up_at_ms = tk.at_ms + tk.hold_ms;
                    keyq_push(tk.vk, qpc_us(), true);
                    if (log) {
                        fprintf(log, "key-at: down vk=%d at %lldms\n", tk.vk,
                                (long long)elapsed_ms);
                        fflush(log);
                    }
                }
                if (tk.down_sent && !tk.up_sent && elapsed_ms >= tk.up_at_ms) {
                    tk.up_sent = true;
                    keyq_push(tk.vk, qpc_us(), false);
                }
            }
        }

        // 按键处理（钩子给的是事件时刻，判定用事件时刻而不是帧时刻）
        for (int i = 0; i < g_qn; ++i) {
            int vk = g_q[i].vk;
            if (g_manual_mode) {       // 手动对齐时按键全部交给面板，不判轨道、不触发操作键
                if (g_q[i].down) {
                    handle_key(vk);
                } else {
                    // 抬起不判定，但要清掉按住态：否则恢复演奏后会误以为仍按着长条。
                    // 键组（2K / 1K）的多键映射优先：非默认键抬起也要清按住态。
                    if (!group_key_event(vk, false, 0)) {
                        const int nkeys = display_keys();
                        for (int l = 0; l < nkeys; ++l) {
                            const int physIdx = display_folded() ? fold_key_index(l) : l;
                            if (vk == g_keys.lane[physIdx]) { release_lane(l, 0); break; }
                        }
                    }
                }
                continue;
            }
            bool lane_key = false;
            const i64 te = song_us_at(g_q[i].ts) - (i64)(g_app.judge_ms * 1000.0);
            if (stage_active()) {
                // 布谷传说：盾牌键只切盾（按下即切并保持），不参与轨道判定；其它键交给操作键
                for (int b = 0; b < studio::keys::StageKeyCount; ++b) {
                    if (vk == g_keys.stage_get(b)) {
                        if (g_q[i].down) stage_switch_dir(b, qpc_us(), te);
                        lane_key = true;
                        break;
                    }
                }
            } else if (defense_active()) {
                // 布谷御环：键盘方向键在钩子层维护按住态（这里兼容 --key-at 合成事件），
                // 盾牌角度由主循环按四键组合 / 鼠标方向角计算；不参与轨道判定。
                defense_key_event(vk, g_q[i].down, g_q[i].ts);
                lane_key = is_defense_key(vk);
            } else if (brick_active()) {
                // 布谷接盘：判定由盘子接触驱动；轨道键不参与判定（移动键由钩子吞掉并轮询读取）
                lane_key = false;
            } else if (key_groups_active()) {
                // 2K（横向 / 竖向）：F 轨组任意键 → 显示轨 0，J 轨组任意键 → 显示轨 1；
                // 1K：单组任意键 → 显示轨 0。
                lane_key = group_key_event(vk, g_q[i].down, te);
            } else {
                const int nkeys = display_keys();
                for (int l = 0; l < nkeys; ++l) {
                    // 折叠时玩家按的是显示轨对应的物理键（4k = D F J K），
                    // 非折叠时就是原始轨道键。
                    const int physIdx = display_folded() ? fold_key_index(l) : l;
                    if (vk == g_keys.lane[physIdx]) {
                        if (g_q[i].down) {
                            // 发声在 press_lane 内按命中原始音级处理；
                            // 已对齐游戏时 lane_sound_on() 为假，叠加层绝不发声。
                            press_lane(l, te);
                        } else {
                            release_lane(l, te);
                        }
                        lane_key = true;
                        break;
                    }
                }
            }
            // 操作键只在按下时处理：钩子现在也收 keyup，抬起再触发一次会让
            // 播放/暂停触发两遍、退出键重复投递。
            if (!lane_key && g_q[i].down) handle_key(vk);
        }
        g_qn = 0;
        if (g_q_dropped > 0) {
            const int lost = g_q_dropped;
            g_q_dropped = 0;
            if (log) {
                fprintf(log, "keyq: overflow dropped %d event(s), resync held keys\n", lost);
                fflush(log);
            }
            resync_held_keys();
        }
        inject_tick_pending();   // 同键抬起满间隙后发出被推迟的注入按下

        // 时间推进
        i64 s = song_us(now);
        i64 tj = s - (i64)(g_app.judge_ms * 1000.0);
        if (g_app.running) {
            if (stage_active()) {
                // 布谷传说：独立判定状态机（盾牌切侧、到达判定、漏接容错、长音保持、自动发原始键）
                stage_tick(now, tj);
            } else if (defense_active()) {
                // 布谷御环：独立判定状态机（鼠标转向、弧覆盖判定、长音弧尾保持、自动发原始键）
                defense_tick(now, tj);
            } else if (brick_active()) {
                // 布谷接盘：独立判定状态机（盘子移动、短音/长条接取、自动发原始键）
                brick_tick(now, tj);
            } else {
            // 演示与自动弹奏共用"按谱面时刻喂判定"这条路径：
            // 演示(g_app.demo)只喂判定；自动弹奏(auto_play_armed)额外把对应按键注入游戏窗口。
            // 折叠谱的自动弹奏与手动跟弹一样按显示轨喂判定，注入交给折叠映射路径
            // （press_lane → judge_at → fold_inject_lanes / tick_fold_units）；普通 7 键谱
            // 仍由 auto_press 按原始轨道直接注入。注入键带 LLKHF_INJECTED，被 key_proc 过滤，
            // 不会再次进判定队列造成重复。
            if (g_app.demo || auto_play_armed()) {
                // 显示轨 l 当前按住的音符对应的结算时刻（多条时取最早结束的那条）；
                // 只遍历该轨的 holding 缓存，不再全谱扫描。
                auto holding_end = [](int l, i64* rel_out) -> bool {
                    bool found = false;
                    i64 best = 0;
                    for (size_t j : g_holding_idx[l]) {
                        const Note& hn = g_app.chart.notes[j];
                        const i64 rel = hn.at + hn.hold - g_app.demo_cut_us;
                        if (!found || rel < best) {
                            best = rel;
                            found = true;
                        }
                    }
                    if (found && rel_out) *rel_out = best;
                    return found;
                };
                // notes 按 at 升序且 demo_off_us 为常量：游标只推进到 t_press <= tj 的新音符，
                // 每帧不再从 0 遍历全谱（长谱 / 自动弹奏帧率不再随谱面长度退化）。
                while (g_demo_scan < g_app.chart.notes.size()) {
                    const size_t i = g_demo_scan;
                    const Note& n = g_app.chart.notes[i];
                    const i64 t_press = n.at + g_app.demo_off_us;
                    if (t_press > tj) break;
                    ++g_demo_scan;
                    if (g_app.judged[i] || g_app.holding[i]) continue;
                    const int l = note_display_lane(n);
                    if (g_app.held[l]) {
                        // 该显示轨上一音还没抬起（帧延迟积压 / 同轨快速连续音）：先按上一音自己的
                        // 结束时刻结算并抬起，否则 press_lane 会被 held 挡掉，本音随后被误判 MISS。
                        if (g_app.press_t[l] == t_press) continue;   // 本音已按过但没接住判定，别重发
                        i64 rel = 0;
                        if (holding_end(l, &rel))
                            release_lane(l, std::min(rel, t_press));
                        else
                            release_lane(l, std::min(g_app.press_t[l] + 60000, t_press));
                        if (!display_folded()) auto_release(l);
                    }
                    press_lane(l, t_press);
                    if (!display_folded()) auto_press(l);   // 自动弹奏：同一时刻把键注入游戏
                }
                const int nkeys = display_keys();
                const bool folded = display_folded();
                for (int l = 0; l < nkeys; ++l) {
                    if (!g_app.held[l]) continue;
                    // 注入键在自然结束前 gap 提前抬起（Bugu Tunes 竖笛时值规则，见
                    // inject_release_us）：判定仍按自然结束时刻结算。折叠谱只松注入键，
                    // 合并长条的逐键切换由 tick_fold_units 按步提前抬。
                    auto lift_inject = [&]() {
                        if (folded) fold_release_injected(l);
                        else auto_release(l);
                    };
                    i64 rel = 0;
                    if (holding_end(l, &rel)) {
                        if (tj >= rel) {
                            release_lane(l, rel);
                            if (!folded) auto_release(l);
                        } else if (g_unit_idx[l] < 0 && tj >= auto_inj_lift_at(l, rel)) {
                            lift_inject();   // 提前抬注入键，给同键下一音留真实间隙
                        }
                    } else {
                        const i64 end_t = g_app.press_t[l] + 60000;
                        if (tj >= end_t) {
                            release_lane(l, tj);   // 单音：按 60ms 就抬，别挡住同轨下一个音
                            if (!folded) auto_release(l);
                        } else if (tj >= auto_inj_lift_at(l, end_t)) {
                            lift_inject();
                        }
                    }
                }
            }
            tick_fold_units(tj);
            tick_fold_lifts(tj);
            tick_merge_bar_fx(s + (i64)(g_app.visual_ms * 1000.0));
            tick_merge_bars(tj);
            tick_holds(tj);
            sweep_miss(tj);
            }
            if (s > g_app.chart.end_us() + 1200000) {
                g_app.running = false;
                g_app.finished = true;
                g_app.paused = false;
                auto_release_all();   // 曲终松开所有注入键
                lane_sound_stop_all();   // 曲终停止按键发声音
                // 曲终按本局判定结算评分并写 ratings.txt（演示 / 自动弹奏不计入玩家成绩）。
                chart_rating::Grade rg = chart_rating::Grade::None;
                bool rating_saved = false;
                if (!g_app.demo && !auto_play_armed() && !g_app.rating_key.empty()) {
                    rg = chart_rating::grade_from_counts(
                        g_app.count[kPerfect], g_app.count[kGreat], g_app.count[kGood],
                        g_app.count[kMiss]);
                    if (rg != chart_rating::Grade::None)
                        rating_saved = chart_rating::record(module_dir(), g_app.rating_key, rg);
                }
                if (log) {
                    fprintf(log, "finish: score=%d combo_max=%d perfect=%d great=%d good=%d "
                                 "miss=%d\n",
                            g_app.score, g_app.max_combo, g_app.count[kPerfect],
                            g_app.count[kGreat], g_app.count[kGood], g_app.count[kMiss]);
                    if (rg != chart_rating::Grade::None)
                        fprintf(log, "rating: key=%s grade=%s acc=%.1f%% saved=%d\n",
                                to_u8(g_app.rating_key).c_str(),
                                to_u8(chart_rating::label(rg)).c_str(), accuracy(),
                                (int)rating_saved);
                    fflush(log);
                }
            }
        }
        g_app.fx.erase(std::remove_if(g_app.fx.begin(), g_app.fx.end(),
                                      [&](const Fx& e) { return now - e.t0 > 600000; }),
                       g_app.fx.end());

        // 绘制：静态层要重烘就先烘（换谱/开关底板才会发生）
        if (g_app.dirty_bg) bake_static();

        i64 t0 = qpc_us();
        i64 tc = t0;
        i64 t1 = t0;
        i64 t2 = t0;
        if (g_gfx_gpu) {
            // GPU 路径：D2D 画进交换链后台缓冲（先贴离屏静态位图，再画动态层），Present 由合成器呈现
            gfx_begin_frame();
            tc = qpc_us();
            {
                Graphics g(GfxTarget::Frame);
                g.SetSmoothingMode(SmoothingModeAntiAlias);
                g.SetTextRenderingHint(TextRenderingHintAntiAlias);
                g.SetPixelOffsetMode(PixelOffsetModeHalf);
                draw_dynamic(g, now);
            }
            t1 = qpc_us();
            t2 = gfx_end_frame();
        } else {
            g_app.sf.copy_bg();
            tc = qpc_us();
            {
                Graphics g(g_app.sf.dc);
                g.SetSmoothingMode(SmoothingModeAntiAlias);
                g.SetTextRenderingHint(TextRenderingHintAntiAlias);
                g.SetPixelOffsetMode(PixelOffsetModeHalf);
                draw_dynamic(g, now);
            }
            t1 = qpc_us();
            t2 = g_app.sf.present();
        }
        i64 t3 = qpc_us();

        g_app.sec_us[0] += (double)(tc - t0);
        g_app.draw_ms = (double)(t1 - t0) / 1000.0;
        g_app.ulw_ms = (double)t2 / 1000.0;

        // 统计
        double work = (double)(t3 - t0) / 1000.0;
        {
            const double dt_ms = prev_t0 ? (double)(t0 - prev_t0) / 1000.0 : 0.0;
            if (dt_ms > max_dt) max_dt = dt_ms;
            if (work > max_work) max_work = work;
            const bool clock_sync = g_gfx_gpu && gfx_wait_clock && g_gfx_refresh_hz > 0 &&
                                    g_fps_limit >= g_gfx_refresh_hz;
            const i64 budget_us =
                clock_sync ? std::max(g_frame_us, (i64)(1000000 / g_gfx_refresh_hz)) : g_frame_us;
            if (prev_t0 && (t0 - prev_t0) > budget_us * 3 / 2) {
                ++slow_n;
                if (g_trace_slow && log) {
                    fprintf(log,
                            "slow: n=%lld t=%.2fs dt=%.2fms gap=%.2fms draw=%.2fms present=%.2fms "
                            "run=%d\n",
                            (long long)slow_n, (double)(t0 - g_app.start) / 1e6, dt_ms,
                            prev_t3 ? (double)(t0 - prev_t3) / 1000.0 : 0.0,
                            (double)(t1 - t0) / 1000.0, (double)t2 / 1000.0,
                            (int)g_app.running);
                    fflush(log);
                }
            }
            prev_t0 = t0;
            prev_t3 = t3;
        }
        g_app.work_ms[g_app.work_i] = work;
        g_app.work_i = (g_app.work_i + 1) % 240;
        if (g_app.work_n < 240) g_app.work_n++;
        // 每 20 帧统计一次（不能按 work_n % 20 判断：work_n 饱和到 240 后恒为 20 的倍数，会退化成每帧排序）
        if (++work_tick >= 20) {
            work_tick = 0;
            double tmp[240];
            std::memcpy(tmp, g_app.work_ms, sizeof(double) * (size_t)g_app.work_n);
            std::sort(tmp, tmp + g_app.work_n);
            g_app.p50 = tmp[std::min(g_app.work_n - 1, (int)(g_app.work_n * 0.50))];
            g_app.p99 = tmp[std::min(g_app.work_n - 1, (int)(g_app.work_n * 0.99))];
        }

        ++fps_n;
        if (now - fps_t0 >= 500000) {
            g_app.fps = (int)(fps_n * 1000000LL / (now - fps_t0));
            fps_t0 = now;
            fps_n = 0;
        }

        // 帧节拍（g_frame_us 由设置「帧率上限」换算；GPU 路径 Present 还会受显示器刷新率约束）
        next += g_frame_us;
        if (g_gfx_gpu && gfx_wait_clock && g_gfx_refresh_hz > 0 &&
            g_fps_limit >= g_gfx_refresh_hz) {
            // 刷新率跟随：按合成器时钟（每个刷新周期一次）出帧，避免定时器抖动错过合成周期
            gfx_wait_clock(1, nullptr, 100);
            next = qpc_us();
        } else {
            // 低于刷新率（或 GDI+ 路径）：高分辨率定时器粗等 + 短自旋精等到目标时刻
            gfx_wait_until(next);
            if (next - qpc_us() < -g_frame_us) next = qpc_us();
        }
    }

    if (log) {
        const i64 t_exit = qpc_us();
        double played_ms = g_app.played_us / 1000.0;
        if (g_app.running)
            played_ms += (double)(t_exit - g_app.run_t0) * g_app.speed / 1000.0;
        fprintf(log, "clock: played_ms=%.0f song_ms=%lld running=%d finished=%d\n", played_ms,
                (long long)(song_us(t_exit) / 1000), (int)g_app.running, (int)g_app.finished);
        fprintf(log,
                "exit: fps=%d draw=%.2fms ulw=%.2fms p50=%.2fms p99=%.2fms maxdt=%.1fms "
                "maxwork=%.1fms slow=%lld frames=%d\n",
                g_app.fps, g_app.draw_ms, g_app.ulw_ms, g_app.p50, g_app.p99, max_dt, max_work,
                (long long)slow_n, g_app.frames);
        const char* name[5] = {"copy ", "notes", "fx   ", "text ", "end  "};
        double sum = 0;
        for (int i = 0; i < 5; ++i) {
            double ms = g_app.frames ? g_app.sec_us[i] / 1000.0 / g_app.frames : 0.0;
            sum += ms;
            fprintf(log, "  %s %.3f ms\n", name[i], ms);
        }
        fprintf(log, "  sum   %.3f ms\n", sum);
        fprintf(log, "bake: first=%.3f ms avg=%.3f ms n=%d\n",
                g_app.bake_us[0] / 1000.0,
                g_app.bakes ? g_app.bake_us[1] / 1000.0 / g_app.bakes : 0.0, g_app.bakes);
        fprintf(log,
                "judge[%s]: perfect=%d great=%d good=%d miss=%d combo_max=%d score=%d acc=%.1f%% "
                "long=%d full=%d cut=%d\n",
                jw().key, g_app.count[kPerfect], g_app.count[kGreat], g_app.count[kGood],
                g_app.count[kMiss], g_app.max_combo, g_app.score, accuracy(), g_app.long_n,
                g_app.hold_full, g_app.hold_cut);
        fclose(log);
        g_log = nullptr;
    }

    g_lane_sound.close();            // 退出：松开所有按键音并释放采样音频设备
    if (parent_proc) CloseHandle(parent_proc);
    timeEndPeriod(1);
    if (hook) UnhookWindowsHookEx(hook);
    g_app.sf.destroy();
    free_fonts();                    // 退出：释放字体对象（须在 GdiplusShutdown / GPU 设备释放之前）
    gfx_shutdown_wait_timer();
    gfx_shutdown_device();
    DestroyWindow(hwnd);
    return 0;
}

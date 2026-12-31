// app_loop.inl —— app_main.cpp 节段实现：主循环（消息泵、计时与帧调度）
// 由 app_main.cpp 在匿名命名空间内 #include；与本编译单元共享全部内部状态，不单独编译。

// ---------------------------------------------------------------- 主循环

// 演奏层只响应绑定键：播放/暂停 / 重新对齐 / 手动对齐 / 退出（+ 7 个轨道键在旁路处理）。
// 难度、HUD、底板、穿透、偏移以前是 F1–F4 / ←→ / [ ] 的运行时开关，现在全部
// 挪到主界面设置页，经命令行（或 settings.ini）在启动时决定，避免和游戏抢键。
// 启动后先对齐并停在起点，按播放/暂停键才开始滚动；再按暂停/继续；结束后同一键再来一次。
void handle_key(int vk) {
    // 退出键任何状态下都全局生效：手动对齐中、失焦在聊天窗口时都能按 F9 关掉叠加层
    if (vk == g_keys.exit) {
        if (g_log) {
            fprintf(g_log, "key-action: exit vk=%d (manual=%d)\n", vk, (int)g_manual_mode);
            fflush(g_log);
        }
        PostQuitMessage(0);
        return;
    }
    if (g_manual_mode) {               // 手动对齐中：其余按键交给调参面板
        handle_manual_key(vk);
        return;
    }
    if (vk == VK_ESCAPE) {
        // 对齐游戏后 Esc 是游戏自己的菜单键，不能拿来退我们的层；Esc 不可改绑。
        if (!g_L.aligned) PostQuitMessage(0);
        return;
    }
    if (vk == g_keys.play_pause) {
        const i64 now = qpc_us();
        const char* act = "play";
        if (g_app.finished) {
            reset_session();
            if (!g_app.running) start_playing(now);
            act = "replay";
        } else if (g_app.running) {
            pause_playing(now);
            act = "pause";
        } else {
            act = g_app.played_us > 0.0 ? "resume" : "play";
            start_playing(now);
        }
        if (g_log) {
            fprintf(g_log, "key-action: %s vk=%d\n", act, vk);
            fflush(g_log);
        }
        return;
    }
    if (vk == g_keys.restart) {
        // 重开本局：仅在暂停 / 待开始 / 曲终时响应；演奏滚动中忽略（先暂停再重开，防误触）
        if (g_app.demo || g_app.running) return;
        const i64 now = qpc_us();
        reset_session();
        if (!g_app.running) start_playing(now);   // 清空判定与连击后从头开始滚动
        if (g_log) {
            fprintf(g_log, "key-action: restart vk=%d\n", vk);
            fflush(g_log);
        }
        return;
    }
    if (vk == g_keys.realign) {
        if (g_log) {
            fprintf(g_log, "key-action: realign vk=%d\n", vk);
            fflush(g_log);
        }
        g_align_retry_n = 0;               // 手动对齐成功会清零；失败也给下一次 5 次重试预算
        g_align_gave_up = false;
        g_next_align_try_us = qpc_us() + 1500000;
        realign_now(&g_game);
        return;
    }
    if (vk == g_keys.manual_align) {
        if (g_log) {
            fprintf(g_log, "key-action: manual-align vk=%d\n", vk);
            fflush(g_log);
        }
        enter_manual_adjust();
        return;
    }
}

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        if (g_manual_mode) {
            const int mx = (int)(short)LOWORD(lp);
            const int my = (int)(short)HIWORD(lp);
            const int row = manual_row_at(mx, my);
            if (row >= 0) {
                g_manual_sel = row;
                const ManualRowGeom rg = manual_row_geom(row);
                if ((float)mx >= rg.trackL - 12.0f && (float)mx <= rg.trackR + 12.0f) {
                    g_manual_drag = row;
                    SetCapture(hwnd);
                    manual_drag_to_x(mx);   // 点击轨道任意位置直接跳到该值
                }
            }
            return 0;   // 手动对齐时不拖动窗口，避免窗口离开游戏客户区
        }
        if (!g_app.click_through) {
            ReleaseCapture();
            SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
        }
        return 0;
    }
    case WM_MOUSEMOVE:
        if (g_manual_mode && g_manual_drag >= 0) {
            manual_drag_to_x((int)(short)LOWORD(lp));
            return 0;
        }
        break;
    case WM_LBUTTONUP:
        if (g_manual_mode && g_manual_drag >= 0) {
            g_manual_drag = -1;
            ReleaseCapture();
            return 0;
        }
        break;
    case WM_CAPTURECHANGED:
        if (g_manual_drag >= 0) g_manual_drag = -1;
        break;
    case WM_SETCURSOR:
        if (g_manual_mode && LOWORD(lp) == HTCLIENT) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            if (g_manual_drag >= 0 || manual_slider_hover(pt.x, pt.y)) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
        }
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

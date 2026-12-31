// studio_shell_window.inl —— studio_shell.cpp 节段实现：窗口过程与原生输入框子类化（field_edit_proc / wnd_proc）
// 由 studio_shell.cpp 就地 #include（共享同一匿名命名空间状态），不单独编译。

// 原生输入框子类化：系统负责光标 / 选区 / 鼠标拖动 / 剪贴板快捷键 / 右键菜单；
// 这里只补三件事：单行 EDIT 缺失的 Ctrl+A、Enter/Esc 的提交与取消、空框占位提示。
LRESULT CALLBACK field_edit_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    const bool is_title = (h == g_title_edit);
    Shell* sh = is_title ? g_title_edit_owner : g_search_edit_owner;
    WNDPROC orig = is_title ? g_title_edit_orig : g_search_edit_orig;
    if (!sh || !orig) return DefWindowProcW(h, msg, wp, lp);
    switch (msg) {
    case WM_SETFOCUS:
        if (is_title) {
            sh->begin_title_edit();
            sh->invalidate();
        } else {
            sh->search_focus = true;
            sh->invalidate();
        }
        break;
    case WM_KILLFOCUS: {
        const LRESULT r = CallWindowProcW(orig, h, msg, wp, lp);
        if (is_title) {
            if (sh->model.meta_edit.active && sh->model.meta_edit_field == 2)
                sh->commit_native_title();
        } else if (sh->search_focus) {
            sh->search_focus = false;
            sh->invalidate();
        }
        return r;
    }
    case WM_KEYDOWN: {
        if (wp == VK_RETURN) {
            if (is_title) sh->commit_native_title();
            SetFocus(sh->hwnd);   // 失焦同时触发标题提交 / 搜索框退出焦点态
            return 0;
        }
        if (wp == VK_ESCAPE) {
            if (is_title) sh->cancel_native_title();   // 内部已收回焦点
            else SetFocus(sh->hwnd);
            return 0;
        }
        if (wp == 'A' && (GetKeyState(VK_CONTROL) & 0x8000) != 0) {
            // 单行 EDIT 默认不响应 Ctrl+A，补发系统全选；其余编辑快捷键系统原生支持
            SendMessageW(h, EM_SETSEL, 0, -1);
            return 0;
        }
        break;
    }
    case WM_CHAR:
        // 避免 Enter/Esc 提示音与 Ctrl+A 产生的控制字符插入
        if (wp == VK_RETURN || wp == VK_ESCAPE || wp == 1) return 0;
        break;
    case WM_MOUSEWHEEL:
        // 滚轮交给主界面按原逻辑处理：先结束当前输入会话并把焦点还给主窗口
        if (is_title) {
            sh->commit_native_title();
            SetFocus(sh->hwnd);
        } else if (GetFocus() == h) {
            SetFocus(sh->hwnd);
        }
        SendMessageW(sh->hwnd, WM_MOUSEWHEEL, wp, lp);
        return 0;
    case WM_PAINT: {
        // 单行 EDIT 没有原生 placeholder：空框时自绘占位提示，其余情况走系统绘制
        if (GetWindowTextLengthW(h) == 0 && sh->field_font_title && sh->field_font_search) {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            RECT rc;
            GetClientRect(h, &rc);
            FillRect(dc, &rc, is_title ? sh->brush_title : sh->brush_search);
            wchar_t empty[4] = {};
            if (GetWindowTextW(h, empty, 4) == 0) {
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, RGB(139, 149, 167));
                HGDIOBJ old = SelectObject(dc, is_title ? sh->field_font_title
                                                        : sh->field_font_search);
                RECT tr = rc;
                tr.left += 2;
                DrawTextW(dc, is_title ? L"未命名" : L"搜索标题或拼音首字母…", -1, &tr,
                          DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                SelectObject(dc, old);
            }
            EndPaint(h, &ps);
            return 0;
        }
        break;
    }
    default:
        break;
    }
    return CallWindowProcW(orig, h, msg, wp, lp);
}

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    Shell* sh = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        sh = reinterpret_cast<Shell*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)sh);
        sh->hwnd = hwnd;
    } else {
        sh = reinterpret_cast<Shell*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!sh) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_CREATE:
        g_live_main_hwnd.store(hwnd, std::memory_order_release);
        SetTimer(hwnd, kTimerId, kTimerMs, nullptr);
        DragAcceptFiles(hwnd, TRUE);
        sh->create_field_edits();
        return 0;
    case WM_COMMAND: {
        const HWND ctl = reinterpret_cast<HWND>(lp);
        const int code = HIWORD(wp);
        if (ctl && sh->edit_search && ctl == sh->edit_search && code == EN_CHANGE &&
            !sh->syncing_edit) {
            const std::wstring text = sh->control_text(ctl);
            if (sh->model.search() != text) sh->model.set_search(text);
            sh->invalidate();
            return 0;
        }
        if (ctl && sh->edit_title && ctl == sh->edit_title && code == EN_CHANGE &&
            !sh->syncing_edit) {
            if (sh->model.meta_edit.active && sh->model.meta_edit_field == 2) {
                sh->model.meta_edit.buf = sh->control_text(ctl);
                sh->invalidate();
            }
            return 0;
        }
        break;
    }
    case WM_CTLCOLOREDIT: {
        const HDC dc = reinterpret_cast<HDC>(wp);
        const HWND ctl = reinterpret_cast<HWND>(lp);
        if (ctl && ctl == sh->edit_search && sh->brush_search) {
            SetTextColor(dc, RGB(31, 38, 51));
            SetBkColor(dc, RGB(255, 255, 255));
            return reinterpret_cast<LRESULT>(sh->brush_search);
        }
        if (ctl && ctl == sh->edit_title && sh->brush_title) {
            SetTextColor(dc, RGB(31, 38, 51));
            SetBkColor(dc, RGB(247, 249, 252));
            return reinterpret_cast<LRESULT>(sh->brush_title);
        }
        break;
    }
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
        mmi->ptMinTrackSize.x = 1080;
        mmi->ptMinTrackSize.y = 720;
        return 0;
    }
    case WM_SIZE:
        sh->model.settings_scroll = 0.0f;   // 尺寸变化后正文回到顶部，避免沿用旧滚动偏移
        sh->invalidate();
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        sh->paint(dc, rc.right - rc.left, rc.bottom - rc.top);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!sh->tracking_mouse) {
            TRACKMOUSEEVENT tme{};
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            TrackMouseEvent(&tme);
            sh->tracking_mouse = true;
        }
        if (sh->library_sb_drag) {
            sh->library_scroll_to_y(GET_Y_LPARAM(lp));
            return 0;
        }
        if (sh->editor_sb_drag) {
            sh->editor_scroll_to_y(GET_Y_LPARAM(lp));
            return 0;
        }
        if (sh->drag_mode == 4) {
            sh->preview_x_drag_to(GET_X_LPARAM(lp));
            return 0;
        }
        if (sh->drag_mode == 1) {
            sh->preview_seek_to_x(GET_X_LPARAM(lp));
            return 0;
        }
        if (sh->drag_mode == 3) {
            sh->split_apply(GET_Y_LPARAM(lp));
            return 0;
        }
        if (sh->risk_drag) {
            sh->risk_scroll_to_y(GET_Y_LPARAM(lp));
            return 0;
        }
        if (sh->pick_sb_drag) {
            sh->pick_scroll_to_y(GET_Y_LPARAM(lp));
            return 0;
        }
        if (sh->settings_sb_drag) {
            sh->settings_scroll_to_y(GET_Y_LPARAM(lp));
            return 0;
        }
        const std::wstring id = sh->hit_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (id != sh->hover) {
            sh->hover = id;
            SetCursor(LoadCursorW(nullptr, sh->cursor_for_id(id)));
            sh->invalidate();
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        sh->tracking_mouse = false;
        if (sh->drag_mode == 0 && !sh->hover.empty()) {
            sh->hover.clear();
            sh->invalidate();
        }
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            SetCursor(LoadCursorW(nullptr, sh->cursor_for_id(sh->hover)));
            return TRUE;
        }
        break;
    case WM_LBUTTONDOWN: {
        SetFocus(hwnd);
        const int mx = GET_X_LPARAM(lp), my = GET_Y_LPARAM(lp);
        const std::wstring id = sh->hit_at(mx, my);
        if (id == ui::ids::kLibScroll) {
            sh->library_sb_drag = true;       // hit_at 已登记 library_sb_track_rect
            sh->library_scroll_to_y(my);
            SetCapture(hwnd);
            return 0;
        }
        if (id == ui::ids::kEditorScroll) {
            sh->editor_sb_drag = true;        // hit_at 已登记 editor_sb_track_rect
            sh->editor_scroll_to_y(my);
            SetCapture(hwnd);
            return 0;
        }
        if (id == ui::ids::kRiskScroll) {
            sh->risk_drag = true;             // hit_at 已登记 risk_track_rect
            sh->risk_scroll_to_y(my);
            SetCapture(hwnd);
            return 0;
        }
        if (id == ui::ids::kPickScroll) {
            sh->pick_sb_drag = true;          // hit_at 已登记 pick_track_rect
            sh->pick_scroll_to_y(my);
            SetCapture(hwnd);
            return 0;
        }
        if (id == ui::ids::kSetScroll) {
            sh->settings_sb_drag = true;      // hit_at 已登记 settings_track_rect
            sh->settings_scroll_to_y(my);
            SetCapture(hwnd);
            return 0;
        }
        if (id == ui::ids::kEditorSeek) {
            sh->preview_begin_seek(mx);
            SetCapture(hwnd);
            return 0;
        }
        // 轨道预览：按住已选中音符 → 开始横向拖动（布谷接盘改 x / 普通谱改键位 / 折叠谱改显示轨；
        // 未换轨则松手按纯点击处理，不写谱面）
        if (starts_with(id, ui::ids::kEditorNotePrefix) &&
            sh->preview_x_drag_begin_at(id_number(id, ui::ids::kEditorNotePrefix), mx)) {
            SetCapture(hwnd);
            return 0;
        }
        if (id == ui::ids::kEditorTrack) return 0;   // 判定线固定，轨道区响应滚轮滚动谱面 / Ctrl+滚轮缩放
        if (id == ui::ids::kEditorSplit) {
            sh->split_begin(my);
            SetCapture(hwnd);
            return 0;
        }
        if (!id.empty()) {
            if (id != ui::ids::kLibSearch) sh->search_focus = false;
            sh->on_click(id);
        } else {
            if (sh->model.editor_edit_active) {
                const std::wstring commit_msg = sh->model.editor_input_commit(sh->rows_visible());
                if (!commit_msg.empty()) sh->notify(commit_msg);
            }
            if (sh->model.meta_edit.active) {
                const std::wstring commit_msg = sh->commit_meta_input();
                if (!commit_msg.empty()) sh->notify(commit_msg);
            }
            if (sh->model.speed_edit.active) sh->commit_speed_edit();
            if (sh->search_focus) {
                sh->search_focus = false;
                sh->invalidate();
            }
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (sh->library_sb_drag) {
            sh->library_sb_drag = false;
            ReleaseCapture();
            return 0;
        }
        if (sh->editor_sb_drag) {
            sh->editor_sb_drag = false;
            ReleaseCapture();
            return 0;
        }
        if (sh->risk_drag) {
            sh->risk_drag = false;
            ReleaseCapture();
            return 0;
        }
        if (sh->pick_sb_drag) {
            sh->pick_sb_drag = false;
            ReleaseCapture();
            return 0;
        }
        if (sh->settings_sb_drag) {
            sh->settings_sb_drag = false;
            ReleaseCapture();
            return 0;
        }
        if (sh->drag_mode == 4) {
            sh->preview_x_drag_finish(true);
            ReleaseCapture();
            return 0;
        }
        if (sh->drag_mode != 0) {
            const bool seek = (sh->drag_mode == 1);
            sh->end_preview_drag(seek);
            ReleaseCapture();
            return 0;
        }
        return 0;
    case WM_CAPTURECHANGED:
        sh->library_sb_drag = false;
        sh->editor_sb_drag = false;
        sh->settings_sb_drag = false;
        sh->risk_drag = false;
        sh->pick_sb_drag = false;
        if (sh->drag_mode != 0) sh->end_preview_drag(false);
        return 0;
    case WM_DROPFILES:
        sh->on_drop_files(reinterpret_cast<HDROP>(wp));
        return 0;
    case WM_CHAR: {
        if (sh->model.welcome_visible) return 0;
        if (sh->model.import_report.visible || sh->model.quantize_panel_visible ||
            sh->model.fold_panel_visible || sh->model.target_picker_visible ||
            sh->model.risk_dialog_visible) return 0;
        // 设置页「音符流速」（软件输入，只收数字与最多一位小数）
        if (sh->model.speed_edit.active && sh->model.page == Page::Settings) {
            const wchar_t ch = (wchar_t)wp;
            if (ch == 8) sh->model.speed_edit.backspace();
            else sh->model.speed_input_char(ch);
            sh->invalidate();
            return 0;
        }
        // BPM / 步进（软件输入，需要按数字过滤）：标题与搜索框已改用原生 EDIT，不会走到这里
        if (sh->model.meta_edit.active && sh->model.page == Page::Editor &&
            sh->model.meta_edit_field != 2) {
            const wchar_t ch = (wchar_t)wp;
            if (ch == 8) sh->model.meta_edit.backspace();
            else sh->model.meta_input_char(ch);
            sh->invalidate();
            return 0;
        }
        if (sh->model.editor_edit_active) {
            const wchar_t ch = (wchar_t)wp;
            if (ch == 8) sh->model.editor_input_backspace();
            else sh->model.editor_input_digit(ch);
            sh->invalidate();
            return 0;
        }
        return 0;
    }
    case WM_KEYDOWN: {
        const int vk = (int)wp;
        if (sh->model.welcome_visible) {
            if (vk == VK_RETURN || vk == VK_SPACE || vk == VK_ESCAPE) sh->model.close_welcome();
            sh->invalidate();
            return 0;
        }
        if (sh->model.import_report.visible) {
            if (vk == VK_ESCAPE || vk == VK_RETURN) sh->dismiss_import_report();
            else if (vk == 'C' && sh->ctrl_down) sh->copy_import_report();
            return 0;
        }
        if (sh->model.quantize_panel_visible) {
            if (vk == VK_ESCAPE) sh->model.quantize_panel_visible = false;
            else if (vk == VK_RETURN) sh->apply_quantize();
            sh->invalidate();
            return 0;
        }
        if (sh->model.fold_panel_visible) {
            if (vk == VK_ESCAPE) sh->model.fold_panel_visible = false;
            sh->invalidate();
            return 0;
        }
        if (sh->model.target_picker_visible) {
            if (vk == VK_ESCAPE) {
                sh->model.target_picker_visible = false;
            } else if (vk == VK_DOWN) {
                sh->pick_scroll_by(40.0f);
            } else if (vk == VK_UP) {
                sh->pick_scroll_by(-40.0f);
            } else if (vk == VK_NEXT) {
                sh->pick_scroll_by(240.0f);
            } else if (vk == VK_PRIOR) {
                sh->pick_scroll_by(-240.0f);
            } else if (vk == VK_HOME) {
                sh->model.target_pick_scroll = 0.0f;
                sh->invalidate();
            } else if (vk == VK_END) {
                sh->model.target_pick_scroll = sh->model.target_pick_scroll_max;
                sh->invalidate();
            }
            sh->invalidate();
            return 0;
        }
        if (sh->model.risk_dialog_visible) {
            if (vk == VK_ESCAPE) {
                sh->model.risk_dialog_visible = false;
                sh->pending_keys_detail = false;
            } else if (vk == VK_END || vk == VK_DOWN || vk == VK_NEXT) {
                sh->model.risk_scroll = sh->model.risk_scroll_max;  // End / ↓ / PgDn 到底
            } else if (vk == VK_HOME || vk == VK_PRIOR) {
                sh->model.risk_scroll = 0.0f;
            } else if (vk == VK_RETURN) {
                const unsigned long long now = GetTickCount64();
                if (now >= sh->model.risk_open_ms + 3000ULL && sh->model.risk_at_bottom()) {
                    sh->grant_consent();
                    sh->model.risk_dialog_visible = false;
                }
            }
            sh->invalidate();
            return 0;
        }
        if (sh->capture_idx >= 0) {
            sh->on_capture_key(vk);
            return 0;
        }
        // 设置页「音符流速」输入：Enter 提交，Esc 取消，方向键 / Home / End 移动光标，
        // Delete 删光标处字符，Ctrl+A 全选、Ctrl+C 复制（与 BPM / 步进一致）
        if (sh->model.speed_edit.active && sh->model.page == Page::Settings) {
            sh->handle_text_edit_key(vk, {
                [sh]() { sh->commit_speed_edit(); },
                [sh]() { sh->model.speed_edit.cancel(); },
                [sh]() { sh->model.speed_edit.caret_left(); },
                [sh]() { sh->model.speed_edit.caret_right(); },
                [sh]() { sh->model.speed_edit.caret_home(); },
                [sh]() { sh->model.speed_edit.caret_end(); },
                [sh]() { sh->model.speed_edit.delete_forward(); },
                [sh]() { sh->model.speed_edit.select_all(); },
                [sh]() { return sh->model.speed_edit.selection(); },
            });
            sh->invalidate();
            return 0;
        }
        // 谱面信息卡 BPM / 步进（软件输入）：Enter 确认，Esc 取消，
        // 方向键 / Home / End 移动光标，Delete 删光标处字符，Ctrl+A 全选、Ctrl+C 复制
        if (sh->model.meta_edit.active && sh->model.page == Page::Editor &&
            sh->model.meta_edit_field != 2) {
            sh->handle_text_edit_key(vk, {
                [sh]() {
                    const std::wstring commit_msg = sh->commit_meta_input();
                    if (!commit_msg.empty()) sh->notify(commit_msg);
                },
                [sh]() { sh->model.meta_edit.cancel(); },
                [sh]() { sh->model.meta_edit.caret_left(); },
                [sh]() { sh->model.meta_edit.caret_right(); },
                [sh]() { sh->model.meta_edit.caret_home(); },
                [sh]() { sh->model.meta_edit.caret_end(); },
                [sh]() { sh->model.meta_edit.delete_forward(); },
                [sh]() { sh->model.meta_edit.select_all(); },
                [sh]() { return sh->model.meta_edit.selection(); },
            });
            sh->invalidate();
            return 0;
        }
        // 事件表行内输入：数字交给 WM_CHAR；这里处理确认 / 取消与 +/− 微调
        if (sh->model.editor_edit_active) {
            const int rows = sh->rows_visible();
            if (vk == VK_RETURN) {
                const std::wstring commit_msg = sh->model.editor_input_commit(rows);
                if (!commit_msg.empty()) sh->notify(commit_msg);
            } else if (vk == VK_ESCAPE) {
                sh->model.editor_input_cancel();
            } else if (vk == VK_OEM_PLUS || vk == VK_ADD) {
                const std::wstring adjust_msg = sh->model.editor_adjust(1, rows);
                if (!adjust_msg.empty()) sh->notify(adjust_msg);
            } else if (vk == VK_OEM_MINUS || vk == VK_SUBTRACT) {
                const std::wstring adjust_msg = sh->model.editor_adjust(-1, rows);
                if (!adjust_msg.empty()) sh->notify(adjust_msg);
            }
            sh->invalidate();
            return 0;
        }
        if (wp == VK_CONTROL || wp == VK_LCONTROL || wp == VK_RCONTROL) {
            sh->ctrl_down = true;
            return 0;
        }
        if (wp == VK_SHIFT || wp == VK_LSHIFT || wp == VK_RSHIFT) {
            sh->shift_down = true;
            return 0;
        }
        if (sh->model.recording && sh->rec_key_down(vk)) return 0;
        if (vk == VK_ESCAPE) {
            if (sh->model.page == Page::Settings &&
                (sh->model.settings_keys_detail || sh->model.settings_more_keys_detail)) {
                // 按键绑定二级页（游戏键位设置 / 更多玩法键位设置）：Esc 返回按键绑定主页
                sh->model.settings_keys_detail = false;
                sh->model.settings_more_keys_detail = false;
                sh->model.settings_scroll = 0.0f;
                sh->capture_idx = -1;
            } else if (sh->model.page == Page::Editor) {
                if (sh->maybe_leave_editor()) sh->model.back_to_library();
            }
            sh->invalidate();
            return 0;
        }
        if (sh->model.page == Page::Library) {
            if (vk == VK_UP) {
                sh->model.select_next(-1);
                sh->library_ensure_selected_visible();
            } else if (vk == VK_DOWN) {
                sh->model.select_next(1);
                sh->library_ensure_selected_visible();
            } else if (vk == VK_RETURN && sh->model.selected_chart() >= 0) {
                sh->model.open_editor(sh->model.selected_chart());
            } else if (vk == VK_DELETE) {
                // 选中谱面后按 Delete 等同点击「删除」：弹出同样的删除确认框
                sh->delete_selected_chart();
            } else {
                return 0;
            }
            sh->invalidate();
            return 0;
        }
        if (sh->model.page == Page::Editor) {
            if (!sh->model.editor_loaded()) return 0;
            const bool ctrl = sh->ctrl_down;
            const int rows = sh->rows_visible();
            // 改动谱面的按键先停预览与声音，避免声音继续按旧时间轴播放
            const bool mutating =
                (ctrl && (vk == 'Z' || vk == 'Y')) ||
                (!ctrl && (studio::editor_key_lane(vk) >= 0 ||
                           vk == VK_DELETE ||
                           ((vk == VK_OEM_PLUS || vk == VK_ADD || vk == VK_OEM_MINUS ||
                             vk == VK_SUBTRACT) && sh->model.editor_edit_active)));
            if (mutating) sh->reset_preview();
            std::wstring edit_msg;
            if (ctrl && vk == 'Z') {
                edit_msg = sh->model.editor_undo(rows);
            } else if (ctrl && vk == 'Y') {
                edit_msg = sh->model.editor_redo(rows);
            } else if (ctrl && vk == 'S') {
                sh->save_editor();
            } else if (!ctrl && studio::editor_key_lane(vk) >= 0) {
                // 数字 1–7、小键盘 1–7 与字母 A S D F J K L 都按对应轨道插入音符
                edit_msg = sh->model.editor_insert_lane(studio::editor_key_lane(vk), rows);
            } else if ((vk == VK_OEM_PLUS || vk == VK_ADD || vk == VK_OEM_MINUS ||
                        vk == VK_SUBTRACT) && sh->model.editor_edit_active) {
                // 仅明确点中数值格（输入框打开）时 +/− 才调整该格数值 1ms
                const int delta = (vk == VK_OEM_PLUS || vk == VK_ADD) ? 1 : -1;
                edit_msg = sh->model.editor_adjust(delta, rows);
            } else if (vk == VK_DELETE) {
                edit_msg = sh->model.editor_delete(rows);
            } else if (vk == VK_SPACE) {
                sh->toggle_preview();
            }
            if (!edit_msg.empty()) sh->notify(edit_msg);
            sh->invalidate();
            return 0;
        }
        return 0;
    }
    case WM_APP + 1: {
        // 跟弹层退出：它在曲终可能已写入新评分（ratings.txt），重读后刷新曲库图标。
        sh->model.refresh_ratings();
        const DWORD done_pid = (DWORD)wp;
        bool any_left = false;
        if (done_pid != 0) {
            auto& v = sh->overlay_pids;
            v.erase(std::remove(v.begin(), v.end(), done_pid), v.end());
            any_left = !v.empty();
        }
        if (!any_left && IsIconic(hwnd)) {
            ShowWindow(hwnd, SW_RESTORE);
            SetForegroundWindow(hwnd);
        }
        sh->invalidate();
        return 0;
    }
    case WM_APP + 2: {
        // 后台版本检查结果：0 = 已是最新，1 = 发现新版本，2 = 检查失败
        const bool manual = sh->manual_update_check;
        sh->manual_update_check = false;
        if (wp == 1) sh->model.update_state = UpdateState::Available;
        else if (wp == 0) sh->model.update_state = UpdateState::Latest;
        else sh->model.update_state = UpdateState::Failed;
        if (manual) {
            if (wp == 1) sh->notify(L"发现新版本，点击版本卡前往下载");
            else if (wp == 0) sh->notify(L"当前已是最新版本");
            else sh->notify(L"检查更新失败，请检查网络后重试");
        }
        sh->invalidate();
        return 0;
    }
    case WM_TIMER:
        if (wp == kTimerId) sh->on_tick();
        return 0;
    case WM_MOUSEWHEEL: {
        if (sh->model.risk_dialog_visible) {
            const int d = GET_WHEEL_DELTA_WPARAM(wp);
            sh->model.risk_scroll -= (float)d * 0.6f;   // 向下滚(d<0) → scroll 增大
            if (sh->model.risk_scroll < 0.0f) sh->model.risk_scroll = 0.0f;
            if (sh->model.risk_scroll > sh->model.risk_scroll_max)
                sh->model.risk_scroll = sh->model.risk_scroll_max;
            sh->invalidate();
            return 0;
        }
        if (sh->model.target_picker_visible) {
            const int d = GET_WHEEL_DELTA_WPARAM(wp);
            sh->pick_scroll_by(-((float)d / 120.0f) * 120.0f);   // 向下滚(d<0) → scroll 增大
            return 0;
        }
        // 任何模态面板打开时，滚轮都不穿透到下层页面（风险告知自行滚动，其余忽略）
        if (sh->model.welcome_visible || sh->model.import_report.visible ||
            sh->model.quantize_panel_visible || sh->model.fold_panel_visible ||
            sh->model.target_picker_visible) return 0;
        // 曲库页：滚轮在谱面列表上滚动（每格 2 行），其它区域忽略
        if (sh->model.page == Page::Library) {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &pt);
            const std::wstring id = sh->hit_at(pt.x, pt.y);
            if (id == ui::ids::kLibList || id == ui::ids::kLibScroll || starts_with(id, ui::ids::kChartPrefix)) {
                const int d = GET_WHEEL_DELTA_WPARAM(wp);
                if (d != 0) sh->library_scroll_by(-((double)d / 120.0) * 2.0 * 70.0);
                return 0;
            }
            break;
        }
        if (sh->model.page == Page::Editor) {
            if (sh->model.editor_edit_active) {
                const std::wstring commit_msg = sh->model.editor_input_commit(sh->rows_visible());
                if (!commit_msg.empty()) sh->notify(commit_msg);
            }
            if (sh->model.meta_edit.active) {
                const std::wstring commit_msg = sh->commit_meta_input();
                if (!commit_msg.empty()) sh->notify(commit_msg);
            }
            const int d = GET_WHEEL_DELTA_WPARAM(wp);
            if (d == 0) return 0;
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &pt);
            const std::wstring hover_id = sh->hit_at(pt.x, pt.y);
            const bool ctrlWheel = sh->ctrl_down || (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool onPreview = hover_id == ui::ids::kEditorTrack || hover_id == ui::ids::kEditorSeek ||
                                   starts_with(hover_id, ui::ids::kEditorNotePrefix) ||
                                   starts_with(hover_id, ui::ids::kEditorZoomPrefix);
            // Ctrl+滚轮：缩放轨道预览（判定线上方可视窗口）
            if (ctrlWheel) {
                if (d > 0) sh->model.preview_zoom_in();
                else sh->model.preview_zoom_out();
                sh->invalidate();
                return 0;
            }
            // 普通滚轮：预览区上下滚动谱面（与左侧事件表滚轮翻行一致），其它区域滚事件表
            if (onPreview) {
                if (sh->model.editor_loaded() && !sh->model.editor_chart().notes.empty()) {
                    sh->pause_preview_for_seek();   // 滚动定位时暂停，避免画面与声音时间轴脱节
                    const double notches = (double)d / 120.0;
                    sh->model.preview_scroll_win(-notches * 0.08);
                }
                sh->invalidate();
                return 0;
            }
            sh->model.editor_scroll_by(d > 0 ? -3 : 3, sh->rows_visible());
            sh->invalidate();
            return 0;
        }
        // 设置页：鼠标滚轮纵向滚动正文（小窗口下内容超出卡片时可查看全部设置）
        if (sh->model.page == Page::Settings) {
            const int d = GET_WHEEL_DELTA_WPARAM(wp);
            if (d != 0) sh->settings_scroll_by(-((float)d / 120.0f) * 84.0f);
            return 0;
        }
        break;
    }
    case WM_KILLFOCUS:
        if (sh->model.recording) sh->rec_finish();   // 失焦时把按住的音收尾，不留悬空按键
        sh->ctrl_down = false;
        sh->shift_down = false;
        break;
    case WM_KEYUP: {
        if (sh->model.recording) sh->rec_key_up((int)wp);
        if (wp == VK_CONTROL || wp == VK_LCONTROL || wp == VK_RCONTROL) sh->ctrl_down = false;
        if (wp == VK_SHIFT || wp == VK_LSHIFT || wp == VK_RSHIFT) sh->shift_down = false;
        return 0;
    }
    case WM_CLOSE:
        if (!sh->maybe_leave_editor()) return 0;
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        g_live_main_hwnd.store(nullptr, std::memory_order_release);
        KillTimer(hwnd, kTimerId);
        sh->terminate_overlays();   // 关闭主界面时一并清理仍在运行的跟弹层子进程
        sh->preview_audio.stop();
        sh->destroy_field_edits();
        sh->release_surface();
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

std::unique_ptr<FontFamily> pick_font_family() {
    static const wchar_t* names[] = {
        L"Microsoft YaHei UI", L"Microsoft YaHei", L"Segoe UI", L"SimSun",
    };
    for (const wchar_t* n : names) {
        auto* f = new FontFamily(n);
        if (f->GetLastStatus() == Ok && f->IsAvailable()) return std::unique_ptr<FontFamily>(f);
        delete f;
    }
    return std::unique_ptr<FontFamily>(new FontFamily(L"Microsoft Sans Serif"));
}

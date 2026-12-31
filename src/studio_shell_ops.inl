// studio_shell_ops.inl —— studio_shell.cpp 节段实现：Shell 成员：曲库装载、预览播放 / 录制、原生输入框与列表面板
// 由 studio_shell.cpp 就地 #include（共享同一匿名命名空间状态），不单独编译。

    // ---- 曲库与编辑页 ----
    void load_library() {
        base_dir = module_dir();
        xg::ensure_directory(base_dir + L"\\charts");   // 仅拷贝 exe 到空目录时自动补建 charts
        model.set_base_dir(base_dir);
        model.clear_library();
        std::vector<std::wstring> names;
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW((base_dir + L"\\charts\\*.xbgd").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) names.push_back(fd.cFileName);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        std::sort(names.begin(), names.end());
        for (const std::wstring& n : names) {
            const std::wstring rel = L"charts\\" + n;
            std::string text;
            if (xg::file_read_all(base_dir + L"\\" + rel, text))
                model.add_chart_from_text(rel, text);
        }
    }

    int rows_visible() const {
        RECT rc{};
        if (!hwnd || !GetClientRect(hwnd, &rc)) return 8;
        return ui::editor_rows_visible(rc.bottom - rc.top);
    }

    // 软件输入框共用的编辑键分派：Enter 提交 / Esc 取消 / 方向键与 Home/End 移光标 /
    // Delete 删字符 / Ctrl+A 全选 / Ctrl+C 复制。调用方负责 invalidate 与返回 0。
    void handle_text_edit_key(int vk, const TextEditOps& ops) {
        const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        switch (vk) {
        case VK_RETURN: ops.commit(); break;
        case VK_ESCAPE: ops.cancel(); break;
        case VK_LEFT:   ops.caret_left(); break;
        case VK_RIGHT:  ops.caret_right(); break;
        case VK_HOME:   ops.caret_home(); break;
        case VK_END:    ops.caret_end(); break;
        case VK_DELETE: ops.erase(); break;
        case 'A':
            if (ctrl) ops.select_all();
            break;
        case 'C':
            if (ctrl) {
                const std::wstring sel = ops.selection();
                if (!sel.empty()) copy_text_to_clipboard(sel);
            }
            break;
        default: break;
        }
    }

    bool save_editor() {
        std::wstring msg, err;
        if (model.editor_save(&msg, &err)) {
            model.editor_ensure_visible(rows_visible());
            notify(msg);
            return true;
        }
        model.editor_ensure_visible(rows_visible());
        notify(err);
        return false;
    }

    // 编辑页未保存拦截的共用骨架：是=保存，否=放弃修改并重载磁盘版本，取消=留下。
    // 调用方只提供提示文案与标题（离开页 / 折叠转换等不同场景）。
    bool confirm_unsaved_editor(const wchar_t* prompt, const wchar_t* title) {
        if (model.recording) rec_finish();   // 录制先落盘，再走未保存拦截
        if (model.page != Page::Editor || !model.editor_dirty()) return true;
        if (model.preview_playing) stop_preview_audio();   // 模态框期间不让声音继续跑
        const int r = MessageBoxW(hwnd, prompt, title, MB_YESNOCANCEL | MB_ICONQUESTION);
        if (r == IDYES) return save_editor();
        if (r == IDNO) {
            model.editor_reload();
            return true;
        }
        return false;
    }

    // 离开编辑页 / 关闭窗口前的未保存拦截：是=保存并离开，否=放弃修改，取消=留下
    bool maybe_leave_editor() {
        return confirm_unsaved_editor(
            L"当前谱面有未保存的修改。\n\n是：保存并离开\n否：放弃修改离开\n取消：继续编辑",
            L"谱面编辑");
    }

    // 折叠转换前处理未保存修改：转换会复制内存谱面并切到新副本，不能让原谱的
    // 未保存修改被静默搁置。是=保存原谱后转换；否=放弃修改重载磁盘版本再转换；
    // 取消=留在编辑器继续编辑。
    bool confirm_fold_convert() {
        return confirm_unsaved_editor(
            L"当前谱面有未保存的修改。\n\n是：保存原谱后再转换\n否：放弃修改并转换\n取消：继续编辑",
            L"折叠转换");
    }

    // 未授权提示文案模板：场景说明 + 未授权后果 + 前往设置页引导（所有授权闸门共用）。
    static std::wstring consent_prompt(const std::wstring& lead, const std::wstring& unauth) {
        return lead + L"\n\n尚未完成风险告知授权：" + unauth +
               L"\n\n是否前往「设置 → 玩法与判定」阅读风险告知并授权？";
    }

    // 风险告知授权闸门统一入口：已授权返回 true；未授权时按模板提示并弹窗
    // （确认后跳设置页），返回 false 由调用方中止。
    bool require_consent_or_prompt(const std::wstring& lead, const std::wstring& unauth,
                                   const wchar_t* title) {
        if (studio::consent_valid(model.settings.consent)) return true;
        require_consent(consent_prompt(lead, unauth), title);
        return false;
    }

    // 谱面玩法授权闸门（布谷传说 / 布谷御环 / 折叠谱 / 布谷接盘共用同一模板）。
    bool require_chart_consent(const std::wstring& play, const std::wstring& unauth,
                               const wchar_t* title) {
        return require_consent_or_prompt(L"这条谱面是 " + play + L"。", unauth, title);
    }

    // 未授权提示的统一出口：弹出风险提示，确认后跳到「设置 → 玩法与判定」。
    // 返回 true 表示已提示并中断当前启动流程。
    bool require_consent(const std::wstring& msg, const wchar_t* title) {
        const int r = MessageBoxW(hwnd, msg.c_str(), title, MB_YESNO | MB_ICONWARNING);
        if (r == IDYES) {
            search_focus = false;
            model.settings_tab = SettingsTab::Gameplay;
            model.go(Page::Settings);
            invalidate();
        }
        return true;
    }

    // 停止预览与声音（保留播放头位置；手动停止 / 离开页面 / 改谱前调用）
    void stop_preview_audio() {
        preview_audio.stop();
        model.preview_playing = false;
    }

    // 停预览并把播放头复位到开头（改谱 / 撤销重做 / 切换音色等会改时间轴的操作）
    void reset_preview() {
        if (model.preview_playing) stop_preview_audio();
        model.preview_pos = 0.0;
    }

    // 选中行 / 滚轮定位等会改 preview_pos 的操作：正在播时先暂停，避免画面与声音脱节
    void pause_preview_for_seek() {
        if (model.preview_playing || preview_audio.playing()) stop_preview_audio();
    }

    // 应用量化选项：改谱前先停声，面板关闭，结果走 toast
    void apply_quantize() {
        model.quantize_panel_visible = false;
        reset_preview();
        const std::wstring msg =
            model.editor_quantize_ex(model.quantize_grid, model.quantize_strength, rows_visible());
        if (!msg.empty()) notify(msg);
    }

    // 从谱面比例 pos 开始（或继续）预览：音频同步从同一时刻起播
    bool start_preview_at(double pos) {
        if (!model.editor_loaded() || model.editor_chart().notes.empty()) {
            notify(L"还没有音符可预览");
            return false;
        }
        const xg::Chart& ch = model.editor_chart();
        const int64_t total_us = xg::effective_lead_us(ch) + ch.end_us();
        if (total_us <= 50000) {
            notify(L"还没有音符可预览");
            return false;
        }
        if (pos < 0.0) pos = 0.0;
        if (pos >= 1.0) pos = 0.0;   // 已播完后再按播放：从头开始
        int64_t start_us = (int64_t)std::llround(pos * (double)total_us);
        if (start_us >= total_us) {
            pos = 0.0;
            start_us = 0;
        }
        std::wstring err;
        if (!preview_audio.start(xg::preview_audio_notes(ch), &err,
                                 xg::PreviewAudioBackend::Auto, start_us, ch.instrument)) {
            notify(L"预览音频不可用：" + err + L"（本次仅显示播放头）");
        }
        model.preview_playing = true;
        model.preview_pos = pos;
        last_tick = GetTickCount64();
        invalidate();
        return true;
    }

    // 播放 / 暂停 / 继续：暂停保留位置；中途再按从暂停处继续，已到结尾则从头
    void toggle_preview() {
        if (!model.editor_loaded() || model.editor_chart().notes.empty()) {
            notify(L"还没有音符可预览");
            return;
        }
        if (model.preview_playing) {
            preview_audio.stop();
            model.preview_playing = false;
            invalidate();
            return;
        }
        double pos = model.preview_pos;
        if (!(pos > 0.0 && pos < 1.0)) pos = 0.0;
        start_preview_at(pos);
    }

    // ---- 按键记录（F2 / 工具栏按钮）：录下按键与真实时长、间隔 ----
    static int lane_for_rec_key(int vk) {
        return studio::editor_key_lane(vk);   // 1–7 / 小键盘 1–7 / A S D F J K L
    }

    int64_t rec_now_us() const {
        if (!rec_anchor || rec_freq.QuadPart <= 0) return 0;
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        const double us = (double)(now.QuadPart - rec_t0.QuadPart) * 1000000.0 /
                          (double)rec_freq.QuadPart;
        return us > 0.0 ? (int64_t)us : 0;
    }

    void rec_clear_runtime() {
        rec_raw.clear();
        for (auto& l : rec_lanes) l = RecLane{};
        rec_anchor = false;
        rec_seq = 0;
        model.recording = false;
        model.record_notes = 0;
        model.record_held = 0;
        model.record_elapsed_ms = 0;
    }

    bool rec_begin() {
        if (!model.editor_loaded()) {
            notify(L"请先打开或新建谱面，再开始按键记录");
            return false;
        }
        if (model.editor_is_folded()) {
            notify(L"折叠谱不提供按键记录；录入音符请到 7 键谱面，折叠谱只调整显示轨与合并组");
            return false;
        }
        if (model.editor_is_brick() || model.editor_is_defense()) {
            notify(L"布谷接盘 / 布谷御环谱不提供按键记录；录入音符请到 7 键谱面");
            return false;
        }
        if (model.recording) return false;
        model.editor_input_cancel();
        if (model.preview_playing || preview_audio.playing()) {
            preview_audio.stop();
            model.preview_playing = false;
        }
        rec_clear_runtime();
        QueryPerformanceFrequency(&rec_freq);
        model.recording = true;
        notify(L"按键记录开始（写入到选中音符之后）：按 1–7 或 A S D F J K L，Esc / F2 结束");
        invalidate();
        return true;
    }

    bool rec_key_down(int vk) {
        if (!model.recording) return false;
        if (vk == VK_ESCAPE || vk == keys::kF2) {
            rec_finish();
            return true;
        }
        if (ctrl_down || shift_down) return true;   // 组合键不录入
        const int lane = lane_for_rec_key(vk);
        if (lane < 0) return true;                   // 记录期间吞掉其余键，避免误改谱
        RecLane& l = rec_lanes[lane];
        if (l.down) return true;                     // Windows 长按自动重复，不算新音
        if (!rec_anchor) {
            QueryPerformanceCounter(&rec_t0);
            rec_anchor = true;
        }
        l.down = true;
        l.down_us = rec_now_us();
        l.seq = ++rec_seq;
        model.record_held |= (1 << lane);
        invalidate();
        return true;
    }

    bool rec_key_up(int vk) {
        if (!model.recording) return false;
        const int lane = lane_for_rec_key(vk);
        if (lane < 0) return true;
        RecLane& l = rec_lanes[lane];
        if (!l.down) return true;
        const int64_t off = rec_now_us();
        rec_raw.push_back({lane, l.down_us, std::max(l.down_us, off), l.seq});
        l.down = false;
        model.record_held &= ~(1 << lane);
        model.record_notes = (int)rec_raw.size();
        invalidate();
        return true;
    }

    void rec_tick() {
        if (!model.recording) return;
        model.record_elapsed_ms = (int)std::max<int64_t>(0, rec_now_us() / 1000);
        model.record_notes = (int)rec_raw.size();
    }

    void rec_finish() {
        if (!model.recording) return;
        if (rec_anchor) {
            const int64_t end_us = rec_now_us();
            for (int lane = 0; lane < 7; ++lane) {
                RecLane& l = rec_lanes[lane];
                if (!l.down) continue;
                rec_raw.push_back({lane, l.down_us, std::max(l.down_us, end_us), l.seq});
                l.down = false;
            }
        }
        std::stable_sort(rec_raw.begin(), rec_raw.end(), [](const RecNote& a, const RecNote& b) {
            if (a.at_us != b.at_us) return a.at_us < b.at_us;
            return a.seq < b.seq;
        });
        std::vector<xg::Note> notes;
        notes.reserve(rec_raw.size());
        for (const RecNote& r : rec_raw) {
            xg::Note n;
            n.lane = r.lane;
            n.at = std::max<int64_t>(0, r.at_us);
            n.hold = std::max<int64_t>(20000, r.off_us - r.at_us);
            notes.push_back(n);
        }
        // .xbgd 事件序列是单线的：同时 / 重叠按住要截到下一音前，保证保存通过校验
        int trimmed = 0;
        constexpr int64_t kMinStepUs = 20000;
        // 先全量右推 at，保证所有相邻间隔都 >= kMinStepUs，再统一截断 hold；
        // 否则先推后的 at 仍用未推后的下一音 at 计算 room，密集输入会产生负时值。
        for (size_t i = 0; i < notes.size(); ++i) {
            if (i > 0 && notes[i].at < notes[i - 1].at + kMinStepUs)
                notes[i].at = notes[i - 1].at + kMinStepUs;
        }
        for (size_t i = 0; i + 1 < notes.size(); ++i) {
            const int64_t room = notes[i + 1].at - notes[i].at;
            if (notes[i].hold > room) {
                notes[i].hold = room;
                ++trimmed;
            }
        }
        rec_clear_runtime();
        const std::wstring msg = model.editor_apply_recording(notes, trimmed, rows_visible());
        if (!msg.empty()) notify(msg);
        invalidate();
    }

    // ---- 预览交互：拖动进度条 / 平移缩放后的轨道 / 拖动右侧分隔条 ----
    RectF find_hit_rect(const std::wstring& id) const {
        for (const Hit& h : hits) {
            if (h.id == id) return h.rect;
        }
        return RectF(0.0f, 0.0f, 0.0f, 0.0f);
    }

    void editor_work_area(float& y, float& h) const {
        RECT rc{};
        if (!hwnd || !GetClientRect(hwnd, &rc)) {
            y = 0.0f;
            h = 1.0f;
            return;
        }
        const RectF area = ui::content_rect(rc.right, rc.bottom);
        y = area.Y + 62.0f;
        h = std::max(120.0f, area.GetBottom() - y - ui::kEditorFooterH);
    }

    void preview_begin_seek(int mx) {
        const RectF r = find_hit_rect(ui::ids::kEditorSeek);
        if (r.Width <= 0.0f) return;
        seek_rect = r;
        drag_mode = 1;
        seek_resume_play = model.preview_playing;
        if (model.preview_playing || preview_audio.playing()) {
            preview_audio.stop();   // 拖动过程中先停声（含刚播完的释放尾音），松手后按新位置续播
        }
        model.preview_playing = false;
        preview_seek_to_x(mx);
    }

    void preview_seek_to_x(int mx) {
        if (seek_rect.Width <= 0.0f) return;
        double frac = ((double)mx - (double)seek_rect.X) / (double)seek_rect.Width;
        frac = std::max(0.0, std::min(1.0, frac));
        model.preview_pos = frac;
        invalidate();
    }

    void split_begin(int my) {
        editor_work_area(split_work_y, split_work_h);
        drag_mode = 3;
        split_apply(my);
    }

    void split_apply(int my) {
        if (split_work_h <= 1.0f) return;
        double ratio = ((double)my - (double)split_work_y) / (double)split_work_h;
        const double min_r = (double)ui::kEditorMinPrevH / (double)split_work_h;
        const double max_r =
            1.0 - (double)(ui::kEditorRightGap + ui::kEditorMinInfoH) / (double)split_work_h;
        if (max_r >= min_r) ratio = std::max(min_r, std::min(max_r, ratio));
        else ratio = 0.5;
        model.preview_panel_ratio = ratio;
        invalidate();
    }

    // ---- 轨道预览：选中音符横向拖动（布谷接盘改 x；普通谱改键位 lane；折叠谱改显示轨 view）
    // 拖动中只改预览，松手才写回左侧事件表 ----
    bool preview_x_drag_begin_at(int note_idx, int mx) {
        const RectF tr = find_hit_rect(ui::ids::kEditorTrack);
        preview_x_drag_mx = mx;
        if (model.editor_is_xmode()) {
            if (!model.preview_x_drag_begin(note_idx)) return false;
            if (tr.Width <= 14.0f) {
                model.preview_x_drag_cancel();
                return false;
            }
            preview_x_drag_span = tr.Width - 14.0f;   // 去掉预览画布左右各 7px 留边
        } else {
            if (!model.preview_track_drag_begin(note_idx)) return false;
            const int cols = model.preview_track_drag_cols;
            if (tr.Width <= 1.0f || cols <= 0) {
                model.preview_track_drag_cancel();
                return false;
            }
            preview_track_x0 = tr.X;
            preview_track_w = tr.Width;
            preview_track_cols = cols;
        }
        drag_mode = 4;
        hover.clear();
        SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
        invalidate();
        return true;
    }

    void preview_x_drag_to(int mx) {
        if (drag_mode != 4) return;
        if (model.preview_x_drag) {
            if (preview_x_drag_span <= 0.0f) return;
            const double delta = ((double)mx - (double)preview_x_drag_mx) * 1000.0 /
                                 (double)preview_x_drag_span;
            model.preview_x_drag_set(delta);
        } else if (model.preview_track_drag) {
            if (preview_track_cols <= 0 || preview_track_w <= 1.0f) return;
            // 音符直接跳到鼠标所在轨道列（按列宽取整，夹到首尾列）
            const double u = ((double)mx - (double)preview_track_x0) / (double)preview_track_w;
            int col = (int)std::floor(u * (double)preview_track_cols);
            col = std::max(0, std::min(preview_track_cols - 1, col));
            model.preview_track_drag_set_col(col);
        } else {
            return;
        }
        invalidate();
    }

    void preview_x_drag_finish(bool commit) {
        if (drag_mode != 4) return;
        drag_mode = 0;
        if (commit) {
            const std::wstring msg = model.preview_x_drag
                                         ? model.preview_x_drag_commit(rows_visible())
                                         : model.preview_track_drag_commit(rows_visible());
            if (!msg.empty()) notify(msg);
        } else {
            model.preview_x_drag_cancel();
            model.preview_track_drag_cancel();
        }
        invalidate();
    }

    void end_preview_drag(bool resume_seek) {
        const int mode = drag_mode;
        drag_mode = 0;
        if (mode == 4) {
            model.preview_x_drag_cancel();
            model.preview_track_drag_cancel();
        }
        if (mode == 1) {
            const bool was = seek_resume_play;
            seek_resume_play = false;
            if (resume_seek && was) {
                if (model.preview_pos >= 0.9995) model.preview_pos = 1.0;
                else start_preview_at(model.preview_pos);
            }
        }
        invalidate();
    }

    const wchar_t* cursor_for_id(const std::wstring& id) const {
        if (drag_mode == 1) return IDC_HAND;
        if (drag_mode == 3) return IDC_SIZENS;
        if (drag_mode == 4) return IDC_SIZEWE;
        if (id == ui::ids::kEditorSplit || id == ui::ids::kEditorScroll ||
            id == ui::ids::kLibScroll || id == ui::ids::kSetScroll) return IDC_SIZENS;
        // 轨道预览：悬停已选中音符提示可横向拖动（布谷接盘改 x / 普通谱改键位 / 折叠谱改显示轨）
        if (starts_with(id, ui::ids::kEditorNotePrefix)) {
            const int note = id_number(id, ui::ids::kEditorNotePrefix);
            const int row = model.editor_view_row_of_note(note);
            if (row >= 0 && model.editor_preview_selected(row)) return IDC_SIZEWE;
        }
        return id.empty() ? IDC_ARROW : IDC_HAND;
    }

    // ---- 导入谱面（.xbgd / .mid / .midi / .json） ----
    bool copy_text_to_clipboard(const std::wstring& text) {
        if (!OpenClipboard(hwnd)) return false;
        EmptyClipboard();
        const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
        HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
        bool ok = false;
        if (mem) {
            void* p = GlobalLock(mem);
            if (p) {
                std::memcpy(p, text.c_str(), bytes);
                GlobalUnlock(mem);
                if (SetClipboardData(CF_UNICODETEXT, mem)) {
                    mem = nullptr;          // 所有权交给剪贴板
                    ok = true;
                }
            }
            if (mem) GlobalFree(mem);
        }
        CloseClipboard();
        return ok;
    }

    bool clipboard_text(std::wstring* out) const {
        if (!out || !OpenClipboard(hwnd)) return false;
        bool ok = false;
        if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
            if (const wchar_t* p = static_cast<const wchar_t*>(GlobalLock(h))) {
                *out = p;
                GlobalUnlock(h);
                ok = true;
            }
        }
        CloseClipboard();
        return ok;
    }

    // ---- 原生输入框（搜索 / 标题）：创建、同步、会话控制 ----
    std::wstring control_text(HWND h) const {
        if (!h) return std::wstring();
        const int n = GetWindowTextLengthW(h);
        if (n <= 0) return std::wstring();
        std::wstring s((size_t)n, L'\0');
        const int got = GetWindowTextW(h, &s[0], n + 1);
        s.resize((size_t)(got > 0 ? got : 0));
        return s;
    }

    void set_control_text(HWND h, const std::wstring& text) {
        if (!h) return;
        syncing_edit = true;
        SetWindowTextW(h, text.c_str());
        syncing_edit = false;
    }

    void create_field_edits() {
        auto make_font = [](int px, int weight) -> HFONT {
            return CreateFontW(-px, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                               DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
        };
        field_font_search = make_font(13, FW_MEDIUM);   // 约 12.5px 字号
        field_font_title = make_font(12, FW_MEDIUM);    // 12px 字号
        brush_search = CreateSolidBrush(RGB(255, 255, 255));
        brush_title = CreateSolidBrush(RGB(247, 249, 252));

        HINSTANCE inst = GetModuleHandleW(nullptr);
        auto make_edit = [&](int id, HFONT font, int limit) -> HWND {
            HWND h = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_LEFT | ES_AUTOHSCROLL,
                                     0, 0, 10, 10, hwnd,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), inst, nullptr);
            if (!h) return nullptr;
            SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
            SendMessageW(h, EM_SETLIMITTEXT, (WPARAM)limit, 0);
            SendMessageW(h, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(2, 2));
            return h;
        };
        edit_search = make_edit(4201, field_font_search, 32);
        edit_title = make_edit(4202, field_font_title, 64);
        if (edit_search) {
            g_search_edit_owner = this;
            g_search_edit_orig = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
                edit_search, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(field_edit_proc)));
        }
        if (edit_title) {
            g_title_edit = edit_title;
            g_title_edit_owner = this;
            g_title_edit_orig = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
                edit_title, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(field_edit_proc)));
        }
    }

    void destroy_field_edits() {
        if (edit_search) { DestroyWindow(edit_search); edit_search = nullptr; }
        if (edit_title) { DestroyWindow(edit_title); edit_title = nullptr; }
        g_title_edit = nullptr;
        g_search_edit_owner = nullptr;
        g_title_edit_owner = nullptr;
        if (field_font_search) { DeleteObject(field_font_search); field_font_search = nullptr; }
        if (field_font_title) { DeleteObject(field_font_title); field_font_title = nullptr; }
        if (brush_search) { DeleteObject(brush_search); brush_search = nullptr; }
        if (brush_title) { DeleteObject(brush_title); brush_title = nullptr; }
    }

    bool search_focused() const { return edit_search && GetFocus() == edit_search; }
    bool title_focused() const { return edit_title && GetFocus() == edit_title; }

    void focus_search_edit() {
        if (!edit_search || !IsWindowVisible(edit_search)) return;
        const bool already = search_focused();
        if (!already) {
            SetFocus(edit_search);      // WM_SETFOCUS 会置 search_focus 并重绘
            const int n = GetWindowTextLengthW(edit_search);
            SendMessageW(edit_search, EM_SETSEL, (WPARAM)n, (LPARAM)n);
        }
        invalidate();
    }

    // 开始（或继续）标题原生输入会话：模型里仍是 meta_edit.active / meta_edit_field == 2，
    // 但文字、光标、选区都保存在系统 EDIT 控件内，提交时再写回模型。
    void begin_title_edit() {
        if (model.page != Page::Editor || !model.editor_loaded()) return;
        if (model.meta_edit.active && model.meta_edit_field == 2) return;
        // 点击子控件不会经过 on_click 的提交逻辑：先把其它行内输入收尾
        if (model.editor_edit_active) {
            const std::wstring msg = model.editor_input_commit(rows_visible());
            if (!msg.empty()) notify(msg);
        }
        if (model.meta_edit.active) {
            const std::wstring msg = model.meta_input_commit(rows_visible());
            if (!msg.empty()) notify(msg);
        }
        const std::wstring msg = model.meta_input_begin(2);
        if (!msg.empty()) {
            notify(msg);
            return;
        }
        if (edit_title && control_text(edit_title) != model.meta_edit.buf)
            set_control_text(edit_title, model.meta_edit.buf);
        invalidate();
    }

    void pull_title_text() {
        if (edit_title && model.meta_edit.active && model.meta_edit_field == 2)
            model.meta_edit.buf = control_text(edit_title);
    }

    void refresh_title_edit_text() {
        if (!edit_title) return;
        const std::wstring now = model.editor_loaded() ? xg::from_u8(model.editor_chart().title)
                                                       : std::wstring();
        if (control_text(edit_title) != now) set_control_text(edit_title, now);
    }

    // 提交标题编辑（失焦 / Enter / 点击别处 / 滚轮触发），并刷新子控件为规范化后的标题
    void commit_native_title() {
        if (!model.meta_edit.active || model.meta_edit_field != 2) return;
        pull_title_text();
        const std::wstring msg = model.meta_input_commit(rows_visible());
        if (!msg.empty()) notify(msg);
        refresh_title_edit_text();
        invalidate();
    }

    void cancel_native_title() {
        if (model.meta_edit.active && model.meta_edit_field == 2) model.meta_edit.cancel();
        refresh_title_edit_text();
        if (title_focused()) SetFocus(hwnd);
        invalidate();
    }

    // 设置页「音符流速」输入提交：合法则落盘并提示，非法只提示原因不修改
    void commit_speed_edit() {
        if (!model.speed_edit.active) return;
        bool applied = false;
        const std::wstring err = model.speed_input_commit(&applied);
        if (applied) {
            commit(L"音符流速：" + ui::note_speed_text(model.settings.note_speed) +
                   L" · 下次开始跟弹生效");
        } else if (!err.empty()) {
            notify(err);
        }
        invalidate();
    }

    // 统一的谱面信息卡提交入口：标题提交原生 EDIT 内容，BPM / 步进保持软件输入
    std::wstring commit_meta_input() {
        if (!model.meta_edit.active) return std::wstring();
        if (model.meta_edit_field == 2) {
            pull_title_text();
            const bool had_focus = title_focused();
            const std::wstring msg = model.meta_input_commit(rows_visible());
            refresh_title_edit_text();
            if (had_focus) SetFocus(hwnd);   // 会触发 WM_KILLFOCUS；此时模型已退出标题态
            return msg;
        }
        return model.meta_input_commit(rows_visible());
    }

    void place_edit(HWND h, bool show, const RectF& r) {
        if (!h) return;
        const bool was_visible = IsWindowVisible(h) != 0;
        if (!show) {
            if (was_visible) ShowWindow(h, SW_HIDE);
            return;
        }
        RECT cur{};
        GetWindowRect(h, &cur);
        POINT tl{cur.left, cur.top};
        ScreenToClient(hwnd, &tl);
        const int x = (int)std::lround(r.X);
        const int y = (int)std::lround(r.Y);
        const int w = std::max(16, (int)std::lround(r.Width));
        const int hh = std::max(12, (int)std::lround(r.Height));
        if (!was_visible || tl.x != x || tl.y != y || (cur.right - cur.left) != w ||
            (cur.bottom - cur.top) != hh) {
            SetWindowPos(h, nullptr, x, y, w, hh, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (!was_visible) ShowWindow(h, SW_SHOWNA);
    }

    // 每次绘制后同步：按登记的矩形摆放/显隐原生输入框，并在模型与控件之间对齐文字
    void sync_field_edits() {
        const bool modal = model.welcome_visible || model.import_report.visible ||
                           model.quantize_panel_visible || model.fold_panel_visible ||
                           model.target_picker_visible || model.risk_dialog_visible;
        // 换页 / 重载 / 撤销等导致模型侧退出标题态：结束会话并收回子控件焦点
        if (!(model.meta_edit.active && model.meta_edit_field == 2) ||
            model.page != Page::Editor) {
            if (title_focused()) SetFocus(hwnd);
        }
        const bool show_search = !modal && model.page == Page::Library && has_search_rect;
        const bool show_title =
            !modal && model.page == Page::Editor && has_title_rect && model.editor_loaded();
        if (show_search) {
            place_edit(edit_search, true, search_edit_rect);
            if (edit_search) {
                const std::wstring want = model.search();
                if (control_text(edit_search) != want) {
                    const bool had_focus = search_focused();
                    set_control_text(edit_search, want);
                    if (had_focus) {
                        const int n = (int)want.size();
                        SendMessageW(edit_search, EM_SETSEL, (WPARAM)n, (LPARAM)n);
                    }
                }
            }
        } else {
            place_edit(edit_search, false, search_edit_rect);
        }
        if (show_title) {
            place_edit(edit_title, true, title_edit_rect);
            if (edit_title) {
                const bool editing = model.meta_edit.active && model.meta_edit_field == 2;
                const std::wstring want =
                    editing ? model.meta_edit.buf
                            : (model.editor_loaded() ? xg::from_u8(model.editor_chart().title)
                                                     : std::wstring());
                // 正在用原生控件编辑时不覆盖文字，避免重置光标与选区
                if (control_text(edit_title) != want && !(editing && title_focused()))
                    set_control_text(edit_title, want);
            }
        } else {
            place_edit(edit_title, false, title_edit_rect);
        }
    }

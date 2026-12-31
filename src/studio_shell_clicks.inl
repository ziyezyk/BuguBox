// studio_shell_clicks.inl —— studio_shell.cpp 节段实现：Shell 成员：点击动作分发与各页面 / 模态处理函数（表驱动）
// 由 studio_shell.cpp 就地 #include（共享同一匿名命名空间状态），不单独编译。

    // ---- 动作分发 ----
    // 分层：模态面板拦截 → 固定全局卡 → 输入态收尾 → 前缀 ID 注册表 → 固定 ID 分派（曲库 / 编辑 / 设置）。
    void open_url(const wchar_t* url) {
        if ((INT_PTR)ShellExecuteW(nullptr, L"open", url, nullptr, nullptr,
                                   SW_SHOWNORMAL) <= 32)
            notify(L"打开网页失败，请手动复制网址");
    }

    // 固定 ID 点击分派：查表命中即调用对应成员函数并返回 true；未命中返回 false
    using ClickFn = void (Shell::*)();
    struct ClickEntry {
        const wchar_t* id;
        ClickFn fn;
    };
    template <size_t N>
    bool dispatch_click(const ClickEntry (&table)[N], const std::wstring& id) {
        for (const ClickEntry& e : table) {
            if (id == e.id) {
                (this->*e.fn)();
                return true;
            }
        }
        return false;
    }
    void notify_if(const std::wstring& msg) {
        if (!msg.empty()) notify(msg);
    }

    // ---- 模态面板固定 ID 处理函数 ----
    void click_welcome_ok() { model.close_welcome(); }
    void click_welcome_home() { open_url(kUrlBilibili); }
    void click_welcome_sponsor() { open_url(kUrlAfdian); }
    void click_welcome_download() { open_url(kUrlReleases); }
    void click_risk_cancel() {
        model.risk_dialog_visible = false;
        pending_keys_detail = false;   // 取消授权：放弃自动进入键位详情
    }
    void click_risk_ack() {
        const unsigned long long now = GetTickCount64();
        if (now >= model.risk_open_ms + 3000ULL && model.risk_at_bottom()) {
            grant_consent();
            model.risk_dialog_visible = false;
        }
    }
    void click_risk_scroll() {}   // 点滚动条轨道：具体位移在 WM_LBUTTONDOWN 按 y 精确处理
    void click_import_copy() { copy_import_report(); }
    void click_import_close() { dismiss_import_report(); }
    void click_quant_cancel() { model.quantize_panel_visible = false; }
    void click_quant_apply() { apply_quantize(); }
    void click_fold_horiz2k() { select_fold_panel(0, 2); }
    void click_fold_apply() {
        if (!confirm_fold_convert()) {
            invalidate();
            return;
        }
        const std::wstring msg = model.fold_panel_brick
            ? model.editor_convert_brick()
            : (model.fold_panel_stage
                   ? model.editor_convert_stage()
                   : (model.fold_panel_defense
                          ? model.editor_convert_defense()
                          : model.editor_convert_fold(model.fold_panel_keys,
                                                      model.fold_panel_horiz)));
        notify_if(msg);
        // 转换成功（已复制并保存）才关闭面板；失败保留面板，便于查看原因并调整目标重试
        if (starts_with(msg, L"已复制")) model.fold_panel_visible = false;
    }
    void click_fold_unfold() { notify_if(model.editor_unfold()); }
    void click_fold_close() { model.fold_panel_visible = false; }

    // 折叠面板目标选择：mode 0 = 折叠键数（固定调用方传入的 keys 并回到普通折叠），
    // 1 = 布谷接盘（不并入折叠键数，沿用当前键数 / 横向），2 = 布谷快跑（2 键横向），
    // 3 = 布谷传说（固定 3 轨），4 = 布谷御环（固定 4 轨）。表驱动统一清零其它玩法标志。
    void select_fold_panel(int keys, int mode) {
        struct Preset {
            int keys;    // 0 = 沿用调用方传入的 keys
            int horiz;   // -1 = 沿用当前横向选择；0 = 关；1 = 开
            bool brick;
            bool stage;
            bool defense;
        };
        static constexpr Preset kPresets[5] = {
            {0, 0, false, false, false},   // 0：折叠键数
            {0, -1, true, false, false},   // 1：布谷接盘
            {2, 1, false, false, false},   // 2：布谷快跑
            {3, 0, false, true, false},    // 3：布谷传说
            {4, 0, false, false, true},    // 4：布谷御环
        };
        const int idx = (mode >= 0 && mode <= 4) ? mode : 0;
        const Preset& p = kPresets[idx];
        if (p.keys > 0) model.fold_panel_keys = p.keys;
        else if (keys >= 1 && keys <= 6) model.fold_panel_keys = keys;
        if (p.horiz >= 0) model.fold_panel_horiz = p.horiz != 0;
        model.fold_panel_brick = p.brick;
        model.fold_panel_stage = p.stage;
        model.fold_panel_defense = p.defense;
    }

    // 模态面板：命中任一可见面板即消费本次点击（面板外点击不落到下层页面）
    bool on_click_modal(const std::wstring& id) {
        // 启动欢迎弹窗是模态面板：三个外链按钮 +「知道了」
        if (model.welcome_visible) {
            static constexpr ClickEntry kClicks[] = {
                {ui::ids::kWelcomeOk, &Shell::click_welcome_ok},
                {ui::ids::kWelcomeHome, &Shell::click_welcome_home},
                {ui::ids::kWelcomeSponsor, &Shell::click_welcome_sponsor},
                {ui::ids::kWelcomeDownload, &Shell::click_welcome_download},
            };
            dispatch_click(kClicks, id);
            invalidate();
            return true;
        }
        // 风险告知是模态面板：滚动条 / 取消 / 确认（确认需划到底且满 3s）
        if (model.risk_dialog_visible) {
            static constexpr ClickEntry kClicks[] = {
                {ui::ids::kRiskCancel, &Shell::click_risk_cancel},
                {ui::ids::kRiskAck, &Shell::click_risk_ack},
                {ui::ids::kRiskScroll, &Shell::click_risk_scroll},
            };
            dispatch_click(kClicks, id);
            invalidate();
            return true;
        }
        // 导入失败清单是模态面板：只响应「复制清单 / 关闭」
        if (model.import_report.visible) {
            static constexpr ClickEntry kClicks[] = {
                {ui::ids::kImportCopy, &Shell::click_import_copy},
                {ui::ids::kImportClose, &Shell::click_import_close},
            };
            dispatch_click(kClicks, id);
            return true;
        }
        if (model.quantize_panel_visible) {
            // 前缀 ID（网格 / 强度选项）单独判断，固定 ID 查表
            if (starts_with(id, ui::ids::kQuantGridPrefix)) {
                const int g = id_number(id, ui::ids::kQuantGridPrefix);
                if (g == 4 || g == 8 || g == 16 || g == 32) model.quantize_grid = g;
            } else if (starts_with(id, ui::ids::kQuantStrengthPrefix)) {
                const int s = id_number(id, ui::ids::kQuantStrengthPrefix);
                if (s == 25 || s == 50 || s == 75 || s == 100) model.quantize_strength = s;
            } else {
                static constexpr ClickEntry kClicks[] = {
                    {ui::ids::kQuantCancel, &Shell::click_quant_cancel},
                    {ui::ids::kQuantApply, &Shell::click_quant_apply},
                };
                dispatch_click(kClicks, id);
            }
            return true;
        }
        // 多键折叠面板是模态的：只响应面板内的选择 / 操作。
        if (model.fold_panel_visible) {
            if (starts_with(id, ui::ids::kFoldKeysPrefix)) {
                const int n = id_number(id, ui::ids::kFoldKeysPrefix);
                if (n >= 1 && n <= 6) select_fold_panel(n, 0);
            } else if (starts_with(id, ui::ids::kFoldModePrefix)) {
                // 独立玩法：1 布谷接盘 / 3 布谷传说 / 4 布谷御环（快跑走专属 2K 横向按钮）
                const int n = id_number(id, ui::ids::kFoldModePrefix);
                if (n == 1 || n == 3 || n == 4) select_fold_panel(0, n);
            } else {
                static constexpr ClickEntry kClicks[] = {
                    {ui::ids::kFoldHoriz2K, &Shell::click_fold_horiz2k},
                    {ui::ids::kFoldApply, &Shell::click_fold_apply},
                    {ui::ids::kFoldUnfold, &Shell::click_fold_unfold},
                    {ui::ids::kFoldClose, &Shell::click_fold_close},
                    {ui::ids::kFoldCancel, &Shell::click_fold_close},
                };
                dispatch_click(kClicks, id);
            }
            return true;
        }
        return false;
    }

    // ---- 前缀 ID 处理函数（每个函数自行解析 id 尾部下标） ----
    bool click_lib_filter(const std::wstring& id) {
        const int f = id_number(id, ui::ids::kLibFilterPrefix);
        model.set_filter(f <= 0 ? Filter::All : (f == 1 ? Filter::Folded : Filter::Favorite));
        search_focus = false;
        return true;
    }
    bool click_lib_foldtype(const std::wstring& id) {
        const int n = id_number(id, ui::ids::kLibFoldtypePrefix);
        // 再次点击已选中的类型：取消类型筛选（回到全部折叠谱）
        if (n >= 1 && n <= 6) model.set_fold_type(model.fold_type() == n ? 0 : n);
        search_focus = false;
        return true;
    }
    bool click_lib_mode(const std::wstring& id) {
        // 折叠库玩法模式按钮：1 = 布谷接盘（8）；2 = 布谷快跑（7）；3 = 布谷传说（9）；4 = 布谷御环（10）。
        // 再次点击已选中的玩法：取消筛选（回到全部折叠谱）。
        static constexpr int kModeToFoldType[5] = {0, 8, 7, 9, 10};
        const int n = id_number(id, ui::ids::kLibModePrefix);
        search_focus = false;
        if (n >= 1 && n <= 4) {
            const int t = kModeToFoldType[n];
            model.set_fold_type(model.fold_type() == t ? 0 : t);
        }
        return true;
    }
    bool click_chart(const std::wstring& id) {
        search_focus = false;
        model.select_chart(id_number(id, ui::ids::kChartPrefix));
        return true;
    }
    bool click_editor_time(const std::wstring& id, const wchar_t* prefix, int field) {
        const int idx = id_number(id, prefix);
        pause_preview_for_seek();
        const std::wstring msg = model.editor_input_begin(idx, field, rows_visible());
        if (!msg.empty()) notify(msg);
        return true;
    }
    bool click_editor_at(const std::wstring& id) {
        return click_editor_time(id, ui::ids::kEditorAtPrefix, 0);
    }
    bool click_editor_hold(const std::wstring& id) {
        return click_editor_time(id, ui::ids::kEditorHoldPrefix, 1);
    }
    bool click_editor_gap(const std::wstring& id) {
        return click_editor_time(id, ui::ids::kEditorGapPrefix, 2);
    }
    bool click_editor_x(const std::wstring& id, const wchar_t* prefix, int which) {
        const int idx = id_number(id, prefix);
        pause_preview_for_seek();
        const std::wstring msg = model.editor_input_begin_x(idx, which, rows_visible());
        if (!msg.empty()) notify(msg);
        return true;
    }
    bool click_editor_xhead(const std::wstring& id) {
        return click_editor_x(id, ui::ids::kEditorXHeadPrefix, 0);
    }
    bool click_editor_xtail(const std::wstring& id) {
        return click_editor_x(id, ui::ids::kEditorXTailPrefix, 1);
    }
    bool click_editor_view(const std::wstring& id) {
        const int idx = id_number(id, ui::ids::kEditorViewPrefix);
        const std::wstring msg = model.editor_cycle_view(idx);
        if (!msg.empty()) notify(msg);
        return true;
    }
    bool click_editor_lane(const std::wstring& id) {
        const int idx = id_number(id, ui::ids::kEditorLanePrefix);
        const std::wstring msg = model.editor_cycle_lane(idx);
        if (!msg.empty()) notify(msg);
        return true;
    }
    bool click_editor_multi(const std::wstring& id) {
        // 折叠谱：仅「间隔 ms」列及右侧区域切换多选（加入 / 取消该行）
        const int idx = id_number(id, ui::ids::kEditorMultiPrefix);
        pause_preview_for_seek();
        const std::wstring msg = model.editor_toggle_select(idx);
        if (!msg.empty()) notify(msg);
        return true;
    }
    bool click_editor_note(const std::wstring& id) {
        // 轨道预览里点音符：事件表跳到对应行（该行滚到顶部并选中），预览时间轴保持不动
        const int note = id_number(id, ui::ids::kEditorNotePrefix);
        const int row = model.editor_view_row_of_note(note);
        if (row >= 0) model.editor_reveal_row(row, rows_visible());
        return true;
    }
    bool click_editor_row(const std::wstring& id) {
        // 整行其它区域：普通谱单选该行；折叠谱移动选择框并清空多选集合
        const int idx = id_number(id, ui::ids::kEditorRowPrefix);
        pause_preview_for_seek();
        if (model.editor_is_folded()) model.editor_focus_row(idx);
        else model.editor_select_row(idx);
        return true;
    }
    bool click_set_tab(const std::wstring& id) {
        const int t = id_number(id, ui::ids::kSetTabPrefix);
        model.settings_tab =
            (SettingsTab)std::max(0, std::min(kSettingsTabCount - 1, t));
        model.settings_keys_detail = false;
        model.settings_more_keys_detail = false;
        model.settings_scroll = 0.0f;
        model.settings_scroll_max = 0.0f;
        capture_idx = -1;
        pending_keys_detail = false;
        return true;
    }
    bool click_pick_row(const std::wstring& id) {
        const int slot = id_number(id, ui::ids::kPickRowPrefix);
        if (slot >= 0 && slot < (int)model.window_picks.size()) {
            const WindowPickItem& it = model.window_picks[(size_t)slot];
            studio::TargetEntry t;
            t.name = it.exe.empty() ? it.title : it.exe;
            t.exe = it.exe;
            t.title = it.title;
            t.cls = it.cls;
            add_target(t);
        }
        return true;
    }
    bool click_set_target_del(const std::wstring& id) {
        const int idx = id_number(id, ui::ids::kSetTargetDelPrefix);
        if (idx >= 0 && idx < (int)model.settings.targets.size()) {
            const std::wstring nm = model.settings.targets[(size_t)idx].name;
            model.settings.targets.erase(model.settings.targets.begin() + idx);
            commit(L"已删除目标：" + (nm.empty() ? L"（未命名）" : nm));
        }
        return true;
    }
    bool click_key_bind(const std::wstring& id) {
        const int idx = id_number(id, ui::ids::kKeyBindPrefix);
        if (idx >= 0 && idx < keys::Count) {
            capture_idx = idx;
            model.toast.clear();
        }
        return true;
    }
    bool click_horiz_key(const std::wstring& id) {
        // 键组：点已有键块 → 该槽位改绑
        const int flat = id_number(id, ui::ids::kHorizKeyPrefix);
        const int g = flat / keys::MaxGroupKeys;
        const int slot = flat % keys::MaxGroupKeys;
        if (flat >= 0 && g >= 0 && g < keys::GroupCount && slot >= 0 &&
            slot < model.keys.group_count(g)) {
            capture_idx = ui::kKeyCaptureHorizBase + flat;
            model.toast.clear();
        }
        return true;
    }
    bool click_brick_key(const std::wstring& id) {
        // 布谷接盘键组：点键块 → 捕获新按键
        const int b = id_number(id, ui::ids::kBrickKeyPrefix);
        if (b >= 0 && b < keys::BrickKeyCount) {
            capture_idx = ui::kKeyCaptureBrickBase + b;
            model.toast.clear();
        }
        return true;
    }
    bool click_stage_key(const std::wstring& id) {
        // 布谷传说键组：点键块 → 捕获新按键
        const int b = id_number(id, ui::ids::kStageKeyPrefix);
        if (b >= 0 && b < keys::StageKeyCount) {
            capture_idx = ui::kKeyCaptureStageBase + b;
            model.toast.clear();
        }
        return true;
    }
    bool click_defense_key(const std::wstring& id) {
        // 布谷御环方向键组：点键块 → 捕获新按键
        const int b = id_number(id, ui::ids::kDefenseKeyPrefix);
        if (b >= 0 && b < keys::DefenseKeyCount) {
            capture_idx = ui::kKeyCaptureDefenseBase + b;
            model.toast.clear();
        }
        return true;
    }
    bool click_horiz_add(const std::wstring& id) {
        // 键组：「＋ 添加」→ 追加槽位（满员不可再加）
        const int g = id_number(id, ui::ids::kHorizAddPrefix);
        if (g >= 0 && g < keys::GroupCount) {
            const int n = model.keys.group_count(g);
            const int maxK = model.keys.group_max_keys(g);
            if (n >= maxK) {
                notify(L"「" + group_binding_name(g) + L"」最多绑定 " +
                       std::to_wstring(maxK) + L" 个按键");
            } else {
                capture_idx = ui::kKeyCaptureHorizBase + g * keys::MaxGroupKeys + n;
                model.toast.clear();
            }
        }
        return true;
    }
    bool click_horiz_del(const std::wstring& id) {
        // 键组：键块右侧 × 移除该键（每组至少保留 1 个）
        const int flat = id_number(id, ui::ids::kHorizDelPrefix);
        const int g = flat / keys::MaxGroupKeys;
        const int slot = flat % keys::MaxGroupKeys;
        capture_idx = -1;
        // 先校验动态 ID 范围再访问键组，避免异常 ID 造成数组越界读
        const int n = (flat >= 0 && g >= 0 && g < keys::GroupCount) ? model.keys.group_count(g) : 0;
        if (flat >= 0 && g >= 0 && g < keys::GroupCount && slot >= 0 && slot < n) {
            const std::wstring oldKey = key_label(model.keys.group_key(g, slot));
            std::wstring err;
            if (!model.group_remove_key(g, slot, &err)) {
                notify(err);
            } else {
                const std::wstring msg = L"「" + group_binding_name(g) + L"」已移除按键 " +
                                         oldKey + L" · 已保存，下次开始跟弹生效";
                if (save_settings()) notify(msg);
                else notify(L"已移除按键，但保存 settings.ini 失败（仅本次运行有效）");
            }
        }
        return true;
    }

    // 前缀 ID 注册表：prefix → 处理函数
    bool on_click_prefix(const std::wstring& id) {
        using PrefixFn = bool (Shell::*)(const std::wstring&);
        struct PrefixEntry {
            const wchar_t* prefix;
            PrefixFn fn;
        };
        static constexpr PrefixEntry kTable[] = {
            {ui::ids::kLibFilterPrefix, &Shell::click_lib_filter},
            {ui::ids::kLibFoldtypePrefix, &Shell::click_lib_foldtype},
            {ui::ids::kLibModePrefix, &Shell::click_lib_mode},
            {ui::ids::kChartPrefix, &Shell::click_chart},
            {ui::ids::kEditorAtPrefix, &Shell::click_editor_at},
            {ui::ids::kEditorHoldPrefix, &Shell::click_editor_hold},
            {ui::ids::kEditorGapPrefix, &Shell::click_editor_gap},
            {ui::ids::kEditorViewPrefix, &Shell::click_editor_view},
            {ui::ids::kEditorLanePrefix, &Shell::click_editor_lane},
            {ui::ids::kEditorMultiPrefix, &Shell::click_editor_multi},
            {ui::ids::kEditorNotePrefix, &Shell::click_editor_note},
            {ui::ids::kEditorRowPrefix, &Shell::click_editor_row},
            {ui::ids::kSetTabPrefix, &Shell::click_set_tab},
            {ui::ids::kPickRowPrefix, &Shell::click_pick_row},
            {ui::ids::kSetTargetDelPrefix, &Shell::click_set_target_del},
            {ui::ids::kKeyBindPrefix, &Shell::click_key_bind},
            {ui::ids::kHorizKeyPrefix, &Shell::click_horiz_key},
            {ui::ids::kHorizAddPrefix, &Shell::click_horiz_add},
            {ui::ids::kHorizDelPrefix, &Shell::click_horiz_del},
            {ui::ids::kBrickKeyPrefix, &Shell::click_brick_key},
            {ui::ids::kStageKeyPrefix, &Shell::click_stage_key},
            {ui::ids::kDefenseKeyPrefix, &Shell::click_defense_key},
            {ui::ids::kEditorXHeadPrefix, &Shell::click_editor_xhead},
            {ui::ids::kEditorXTailPrefix, &Shell::click_editor_xtail},
        };
        for (const PrefixEntry& e : kTable)
            if (starts_with(id, e.prefix)) return (this->*e.fn)(id);
        return false;
    }

    // ---- 固定 ID：全局导航与曲库页 ----
    void click_nav_library() {
        search_focus = false;
        pending_keys_detail = false;
        model.go(Page::Library);
    }
    void click_nav_editor() {
        search_focus = false;
        pending_keys_detail = false;
        model.go(Page::Editor);
    }
    void click_nav_settings() {
        search_focus = false;
        model.go(Page::Settings);
    }
    void click_lib_search() { focus_search_edit(); }
    void click_lib_favorite() {
        search_focus = false;
        const int idx = model.selected_chart();
        const ChartSummary* sm = model.selected_summary();
        if (!sm || idx < 0) {
            notify(L"没有选中的谱面");
        } else {
            const std::wstring title = sm->title;
            const bool was = sm->favorite;
            const bool now = model.toggle_favorite(idx);
            if (now != was)
                notify(now ? L"已收藏「" + title + L"」" : L"已取消收藏「" + title + L"」");
            else
                notify(L"收藏状态未变化");
        }
    }
    void click_lib_new() {
        search_focus = false;
        if (model.new_chart())
            notify(L"新建谱面：按 1–7 或 A S D F J K L 录入音符，Ctrl+S 保存到 charts 目录");
        else
            notify(model.last_error().empty() ? L"新建谱面失败" : model.last_error());
    }
    void click_lib_import() { open_import_dialog(); }
    void click_lib_convert_midi() { export_selected_chart(false); }
    void click_lib_convert_json() { export_selected_chart(true); }
    void click_lib_delete() {
        delete_selected_chart();
        invalidate();
    }
    void click_lib_play() {
        search_focus = false;
        launch_overlay();
    }
    void click_lib_edit() {
        search_focus = false;
        const int idx = model.selected_chart();
        if (idx < 0 || !model.open_editor(idx))
            notify(model.last_error().empty() ? L"没有可编辑的谱面" : model.last_error());
    }

    // 固定 ID：全局导航与曲库页
    bool on_click_library(const std::wstring& id) {
        static constexpr ClickEntry kTable[] = {
            {ui::ids::kNavLibrary, &Shell::click_nav_library},
            {ui::ids::kNavEditor, &Shell::click_nav_editor},
            {ui::ids::kNavSettings, &Shell::click_nav_settings},
            {ui::ids::kLibSearch, &Shell::click_lib_search},
            {ui::ids::kLibFavorite, &Shell::click_lib_favorite},
            {ui::ids::kLibNew, &Shell::click_lib_new},
            {ui::ids::kLibImport, &Shell::click_lib_import},
            {ui::ids::kLibConvertMidi, &Shell::click_lib_convert_midi},
            {ui::ids::kLibConvertJson, &Shell::click_lib_convert_json},
            {ui::ids::kLibDelete, &Shell::click_lib_delete},
            {ui::ids::kLibPlay, &Shell::click_lib_play},
            {ui::ids::kLibEdit, &Shell::click_lib_edit},
        };
        return dispatch_click(kTable, id);
    }

    // ---- 固定 ID：编辑页 ----
    void click_editor_back() { model.back_to_library(); }
    void click_editor_preview() { toggle_preview(); }
    void click_editor_record() { rec_begin(); }
    void click_editor_fold() {
        if (!model.editor_loaded() || model.editor_chart().notes.empty()) {
            notify(L"请先打开有音符的谱面");
            return;
        }
        if (model.editor_is_folded()) {
            model.fold_panel_keys = model.editor_fold_keys();
            model.fold_panel_horiz = model.editor_fold_horizontal();
        } else {
            // 非折叠 / 非传说谱（普通谱、布谷接盘、布谷御环）：重置上次打开的键数与横向选择，
            // 避免残留「布谷快跑」等旧选项把默认目标带偏。
            model.fold_panel_keys = 4;
            model.fold_panel_horiz = false;
        }
        model.fold_panel_brick = model.editor_is_brick();
        model.fold_panel_stage = model.editor_is_stage();
        model.fold_panel_defense = model.editor_is_defense();
        if (model.editor_is_defense()) model.fold_panel_keys = 4;
        model.fold_panel_visible = true;
    }
    void click_editor_fold_action() {
        const auto op = model.editor_fold_op_state();
        notify_if(op.split ? model.editor_unmerge_selected(rows_visible())
                           : model.editor_merge_selected(rows_visible()));
    }
    void click_editor_quantize() {
        // 玩法限制沿用模型层统一守卫（与 editor_quantize 的拒绝文案同一真源）
        if (const wchar_t* deny = model.editor_plain_edit_denied(); deny && *deny) {
            notify(deny);
        } else if (model.editor_chart().multi_tempo) {
            notify(L"多段变速谱的 BPM 只记录首段，不支持网格量化");
        } else if (!model.editor_loaded() || model.editor_chart().notes.empty()) {
            notify(L"还没有音符可量化");
        } else {
            model.quantize_grid = model.editor_chart().step;
            model.quantize_panel_visible = true;
        }
    }
    void click_editor_meta_title() {
        // 标题是系统原生 EDIT 子控件：聚焦它即可开始编辑（WM_SETFOCUS → begin_title_edit）
        if (edit_title && IsWindowVisible(edit_title)) {
            if (!title_focused()) SetFocus(edit_title);
            invalidate();
        }
    }
    void click_editor_meta_bpm() { notify_if(model.meta_input_begin(0)); }
    void click_editor_meta_step() { notify_if(model.meta_input_begin(1)); }
    void click_editor_meta_difficulty() { notify_if(model.meta_input_begin(3)); }
    void click_editor_instrument(xg::Instrument inst) {
        if (!model.editor_loaded()) return;
        reset_preview();
        notify_if(model.editor_set_instrument(inst));
    }
    void click_editor_inst_recorder() { click_editor_instrument(xg::Instrument::Recorder); }
    void click_editor_inst_guitar() { click_editor_instrument(xg::Instrument::Guitar); }
    void click_editor_zoom_in() { model.preview_zoom_in(); }
    void click_editor_zoom_out() { model.preview_zoom_out(); }
    void click_editor_zoom_fit() { model.preview_zoom_fit(); }
    void click_editor_clear() {
        // 玩法限制沿用模型层统一守卫（与 editor_clear_all 的拒绝文案同一真源）
        if (const wchar_t* deny = model.editor_plain_edit_denied(); deny && *deny) {
            notify(deny);
        } else if (model.recording) {
            notify(L"正在按键记录，请先按 Esc / F2 结束记录");
        } else {
            reset_preview();
            notify_if(model.editor_clear_all(rows_visible()));
        }
    }
    void click_editor_undo() {
        reset_preview();
        notify_if(model.editor_undo(rows_visible()));
    }
    void click_editor_redo() {
        reset_preview();
        notify_if(model.editor_redo(rows_visible()));
    }
    void click_editor_save() { save_editor(); }

    // 固定 ID：编辑页
    bool on_click_editor(const std::wstring& id) {
        static constexpr ClickEntry kTable[] = {
            {ui::ids::kEditorBack, &Shell::click_editor_back},
            {ui::ids::kEditorPreview, &Shell::click_editor_preview},
            {ui::ids::kEditorRecord, &Shell::click_editor_record},
            {ui::ids::kEditorFold, &Shell::click_editor_fold},
            {ui::ids::kEditorFoldAction, &Shell::click_editor_fold_action},
            {ui::ids::kEditorQuantize, &Shell::click_editor_quantize},
            {ui::ids::kEditorMetaTitle, &Shell::click_editor_meta_title},
            {ui::ids::kEditorMetaBpm, &Shell::click_editor_meta_bpm},
            {ui::ids::kEditorMetaStep, &Shell::click_editor_meta_step},
            {ui::ids::kEditorMetaDifficulty, &Shell::click_editor_meta_difficulty},
            {ui::ids::kEditorMetaInstrumentRecorder, &Shell::click_editor_inst_recorder},
            {ui::ids::kEditorMetaInstrumentGuitar, &Shell::click_editor_inst_guitar},
            {ui::ids::kEditorZoomIn, &Shell::click_editor_zoom_in},
            {ui::ids::kEditorZoomOut, &Shell::click_editor_zoom_out},
            {ui::ids::kEditorZoomFit, &Shell::click_editor_zoom_fit},
            {ui::ids::kEditorClear, &Shell::click_editor_clear},
            {ui::ids::kEditorUndo, &Shell::click_editor_undo},
            {ui::ids::kEditorRedo, &Shell::click_editor_redo},
            {ui::ids::kEditorSave, &Shell::click_editor_save},
        };
        return dispatch_click(kTable, id);
    }

    // ---- 固定 ID：设置页与目标窗口 / 授权 / 改键 ----
    void click_set_judge(int mode) {
        model.settings.judge_mode = mode;
        commit(mode ? L"判定难度：简单档 · 下次开始跟弹生效"
                    : L"判定难度：普通档 · 下次开始跟弹生效");
    }
    void click_set_judge_normal() { click_set_judge(0); }
    void click_set_judge_easy() { click_set_judge(1); }
    void click_set_brick_ctrl(int mode) {
        // 无轨玩法切换：布谷接盘与布谷御环共用键盘 / 鼠标模式（互斥单选，两项同步）
        model.settings.brick_mouse = (mode == 1);
        model.settings.defense_mouse = (mode == 1);
        commit(mode == 1 ? L"无轨玩法切换：鼠标 · 下次开始跟弹生效"
                         : L"无轨玩法切换：键盘 · 下次开始跟弹生效");
    }
    void click_set_brick_kbd() { click_set_brick_ctrl(0); }
    void click_set_brick_mouse() { click_set_brick_ctrl(1); }
    void click_set_speed_step(int delta) {
        model.settings.note_speed = studio::clamp_note_speed(model.settings.note_speed + delta);
        commit(L"音符流速：" + ui::note_speed_text(model.settings.note_speed) +
               L" · 下次开始跟弹生效");
    }
    void click_set_speed_minus() { click_set_speed_step(-1); }
    void click_set_speed_plus() { click_set_speed_step(1); }
    void click_set_speed_value() {
        if (!model.speed_edit.active) model.speed_input_begin();
        invalidate();
    }
    void click_set_judge_rect_toggle() {
        model.settings.show_judge_rect = !model.settings.show_judge_rect;
        commit(model.settings.show_judge_rect
                   ? L"显示判定窗口：显示 · 下次开始跟弹生效"
                   : L"显示判定窗口：隐藏 · 下次开始跟弹生效");
    }
    void click_set_hud_toggle() {
        model.settings.show_hud = !model.settings.show_hud;
        commit(model.settings.show_hud ? L"演奏 HUD：显示 · 下次开始跟弹生效"
                                       : L"演奏 HUD：隐藏 · 下次开始跟弹生效");
    }
    void click_set_panel_toggle() {
        model.settings.show_panel = !model.settings.show_panel;
        commit(model.settings.show_panel ? L"轨道底板（黑底）：显示 · 下次开始跟弹生效"
                                         : L"轨道底板（黑底）：隐藏 · 下次开始跟弹生效");
    }
    void click_set_offset_step(int which, int delta) {   // 0=视觉偏移, 1=判定偏移
        int& v = which == 0 ? model.settings.visual_offset_ms : model.settings.judge_offset_ms;
        v = std::max(-100, std::min(100, v + delta));
        commit((which == 0 ? L"视觉偏移 " : L"判定偏移 ") + ui::offset_text(v) + L" · 已保存");
    }
    void click_set_visual_minus() { click_set_offset_step(0, -5); }
    void click_set_visual_plus() { click_set_offset_step(0, 5); }
    void click_set_judge_minus() { click_set_offset_step(1, -5); }
    void click_set_judge_plus() { click_set_offset_step(1, 5); }
    void click_set_fps_step(int delta) {
        model.settings.fps_limit = studio::clamp_fps_limit(model.settings.fps_limit + delta);
        commit(L"帧率上限：" + std::to_wstring(model.settings.fps_limit) +
               L" FPS · 下次开始跟弹生效");
    }
    void click_set_fps_minus() { click_set_fps_step(-studio::kFpsLimitStep); }
    void click_set_fps_plus() { click_set_fps_step(studio::kFpsLimitStep); }
    void click_set_auth_open() {
        // 独立授权入口：与「自动弹奏」开关分开，未授权用户也能直接找到风险告知
        model.open_risk_dialog(GetTickCount64());
        invalidate();
    }
    void click_set_autoplay_toggle() {
        if (model.settings.auto_play) {
            // 开启态：点一下先关闭功能（留痕保留，方便再次开启）
            model.settings.auto_play = false;
            commit(L"自动弹奏已关闭（授权留痕保留，可再次开启）");
        } else if (studio::consent_valid(model.settings.consent)) {
            model.settings.auto_play = true;
            commit(L"自动弹奏已开启 · 下次开始跟弹生效");
        } else {
            notify(L"请先点击上方「风险告知授权」完成阅读并授权，再开启自动弹奏");
        }
    }
    void click_set_autoplay_revoke() { revoke_auto_play(); }
    void click_pick_cancel() {
        model.target_picker_visible = false;
        invalidate();
    }
    void click_pick_foreground() {
        studio::TargetEntry t;
        std::wstring why;
        if (tf::foreground_to_entry(&t, &why, hwnd)) add_target(t);
        else notify(L"拾取失败：" + why);
    }
    void click_set_target_add() { open_target_picker(); }
    void click_set_autocal_toggle() {
        model.settings.auto_calibrate = !model.settings.auto_calibrate;
        commit(model.settings.auto_calibrate
                   ? L"自动对齐：开 · 窗口尺寸变化时自动重测键帽"
                   : L"自动对齐：关 · 跟弹层按设计尺寸启动（下次开始跟弹生效）");
    }
    void click_set_clickthrough_toggle() {
        model.settings.click_through = !model.settings.click_through;
        commit(model.settings.click_through
                   ? L"演奏时点击穿透：开 · 下次开始跟弹生效"
                   : L"演奏时点击穿透：关 · 悬浮层会接收鼠标（下次开始跟弹生效）");
    }
    void click_set_keys_card() {
        // 改绑轨道键 = 截获按键输入（默认键位直接透传不拦截），须先完成风险告知授权
        if (!studio::consent_valid(model.settings.consent)) {
            const std::wstring msg = consent_prompt(
                L"「游戏键位设置」内改 7 个轨道键属于截获按键输入：\n"
                L"游戏内轨道键固定为 A S D F J K L，改绑后按自定义键时由本软件拦截，"
                L"并向游戏发送该轨固定键（如轨道 1 改 Z → 按 Z 游戏收到 A）。\n"
                L"默认键位不拦截，直接使用键盘原生输入。",
                L"需先阅读风险告知并授权，才能进入详情更改游戏键位。");
            const int r = MessageBoxW(hwnd, msg.c_str(), L"更改游戏键位需要授权",
                                      MB_YESNO | MB_ICONWARNING);
            if (r == IDYES) {
                pending_keys_detail = true;
                model.settings_keys_detail = false;
                model.settings_scroll = 0.0f;
                capture_idx = -1;
                search_focus = false;
                model.settings_tab = SettingsTab::Gameplay;
                model.go(Page::Settings);
                invalidate();
            }
        } else {
            model.settings_keys_detail = true;
            model.settings_scroll = 0.0f;
            capture_idx = -1;
            model.toast.clear();
        }
    }
    void click_set_keys_back() {
        model.settings_keys_detail = false;
        model.settings_scroll = 0.0f;
        capture_idx = -1;
    }
    void click_set_more_keys_card() {
        model.settings_more_keys_detail = true;
        model.settings_scroll = 0.0f;
        capture_idx = -1;
        model.toast.clear();
    }
    void click_set_more_keys_back() {
        model.settings_more_keys_detail = false;
        model.settings_scroll = 0.0f;
        capture_idx = -1;
    }
    void click_set_keys_reset() {
        model.reset_keys();
        capture_idx = -1;
        commit(L"键位已恢复默认（含 2K 键组：F D S A / J K L ;；1K 键组：F D S A J K L ;；"
               L"布谷接盘：左移 ← / 右移 → / 加速 Shift；布谷传说：左 A / 上 W / 右 D）");
    }
    void click_set_realign() { do_measure(); }
    void click_set_measure_save() { save_measure(); }
    void click_set_sponsor_page() { open_url(kUrlAfdian); }
    void click_set_sponsor_home() { open_url(kUrlBilibili); }
    void click_set_sponsor_github() { open_url(kUrlHome); }
    void open_settings_path(int which) {   // 0=程序目录, 1=settings.ini, 2=charts 目录
        std::wstring p = base_dir;
        if (which == 1) p = ini_path;
        else if (which == 2) {
            p += L"\\charts";
            if (!path_exists(p)) CreateDirectoryW(p.c_str(), nullptr);
        }
        if (!path_exists(p)) notify(L"路径不存在：" + p);
        else if ((INT_PTR)ShellExecuteW(nullptr, L"open", p.c_str(), nullptr, nullptr,
                                        SW_SHOWNORMAL) <= 32)
            notify(L"打开失败：" + p);
    }
    void click_set_open_dir() { open_settings_path(0); }
    void click_set_open_ini() { open_settings_path(1); }
    void click_set_open_charts() { open_settings_path(2); }
    void click_set_open_log() {
        const std::wstring p = base_dir + L"\\app-run.log";
        if (!path_exists(p)) notify(L"日志尚未生成：app-run.log（开始一次跟弹后会出现）");
        else if ((INT_PTR)ShellExecuteW(nullptr, L"open", L"notepad.exe", p.c_str(), nullptr,
                                        SW_SHOWNORMAL) <= 32)
            notify(L"打开日志失败：" + p);
    }
    void click_set_convert_midi() { open_convert_dialog(false); }
    void click_set_convert_json() { open_convert_dialog(true); }
    void click_set_reset() {
        model.reset_settings();
        manual_align = studio::ManualAlign{};        // [align] 手动对齐档案一并恢复
        model.align_profile = studio::ManualAlign{}; // 设置页展示同步清空
        capture_idx = -1;
        commit(L"已恢复默认设置、键位与手动对齐（含 settings.ini）");
    }

    // 固定 ID：设置页与目标窗口 / 授权 / 改键
    bool on_click_settings(const std::wstring& id) {
        static constexpr ClickEntry kTable[] = {
            {ui::ids::kSetJudge0, &Shell::click_set_judge_normal},
            {ui::ids::kSetJudge1, &Shell::click_set_judge_easy},
            {ui::ids::kSetBrickKbd, &Shell::click_set_brick_kbd},
            {ui::ids::kSetBrickMouse, &Shell::click_set_brick_mouse},
            {ui::ids::kSetSpeedMinus, &Shell::click_set_speed_minus},
            {ui::ids::kSetSpeedPlus, &Shell::click_set_speed_plus},
            {ui::ids::kSetSpeedValue, &Shell::click_set_speed_value},
            {ui::ids::kSetJudgeRectToggle, &Shell::click_set_judge_rect_toggle},
            {ui::ids::kSetHudToggle, &Shell::click_set_hud_toggle},
            {ui::ids::kSetPanelToggle, &Shell::click_set_panel_toggle},
            {ui::ids::kSetVisualMinus, &Shell::click_set_visual_minus},
            {ui::ids::kSetVisualPlus, &Shell::click_set_visual_plus},
            {ui::ids::kSetJudgeMinus, &Shell::click_set_judge_minus},
            {ui::ids::kSetJudgePlus, &Shell::click_set_judge_plus},
            {ui::ids::kSetAuthOpen, &Shell::click_set_auth_open},
            {ui::ids::kSetAutoplayToggle, &Shell::click_set_autoplay_toggle},
            {ui::ids::kSetAutoplayRevoke, &Shell::click_set_autoplay_revoke},
            {ui::ids::kPickCancel, &Shell::click_pick_cancel},
            {ui::ids::kPickForeground, &Shell::click_pick_foreground},
            {ui::ids::kSetTargetAdd, &Shell::click_set_target_add},
            {ui::ids::kSetAutocalToggle, &Shell::click_set_autocal_toggle},
            {ui::ids::kSetClickthroughToggle, &Shell::click_set_clickthrough_toggle},
            {ui::ids::kSetFpsMinus, &Shell::click_set_fps_minus},
            {ui::ids::kSetFpsPlus, &Shell::click_set_fps_plus},
            {ui::ids::kSetKeysCard, &Shell::click_set_keys_card},
            {ui::ids::kSetKeysBack, &Shell::click_set_keys_back},
            {ui::ids::kSetMoreKeysCard, &Shell::click_set_more_keys_card},
            {ui::ids::kSetMoreKeysBack, &Shell::click_set_more_keys_back},
            {ui::ids::kSetKeysReset, &Shell::click_set_keys_reset},
            {ui::ids::kSetRealign, &Shell::click_set_realign},
            {ui::ids::kSetMeasureSave, &Shell::click_set_measure_save},
            {ui::ids::kSetSponsorPage, &Shell::click_set_sponsor_page},
            {ui::ids::kSetSponsorHome, &Shell::click_set_sponsor_home},
            {ui::ids::kSetSponsorGithub, &Shell::click_set_sponsor_github},
            {ui::ids::kSetOpenDir, &Shell::click_set_open_dir},
            {ui::ids::kSetOpenIni, &Shell::click_set_open_ini},
            {ui::ids::kSetOpenCharts, &Shell::click_set_open_charts},
            {ui::ids::kSetOpenLog, &Shell::click_set_open_log},
            {ui::ids::kSetConvertMidi, &Shell::click_set_convert_midi},
            {ui::ids::kSetConvertJson, &Shell::click_set_convert_json},
            {ui::ids::kSetReset, &Shell::click_set_reset},
        };
        return dispatch_click(kTable, id);
    }

    void on_click(const std::wstring& id) {
        // 模态面板点击处理完统一重绘：选择项高亮 / 关闭面板 / toast 提示都要立刻反映到画面，
        // 不能等鼠标移动到下一个命中区或 toast 到期清除时才刷新（否则成功/失败提示会完全看不到）。
        if (on_click_modal(id)) {
            invalidate();
            return;
        }
        // 左下角版本状态卡 / 设置-高级「版本与状态」卡：功能一致——
        // 有新版本时点击跳转下载页；其余状态（已是最新 / 失败 / 未检查）点击只触发一次手动检查
        if (id == ui::ids::kSideUpdate || id == ui::ids::kSetUpdateCard) {
            if (model.update_state == UpdateState::Available) {
                open_url(kUrlReleases);
            } else {
                start_update_check(true);
            }
            return;
        }
        // 正在改键时点了别处：取消改键，再照常处理这次点击
        // （点另一条改键项 / 布谷快跑键块 / ＋ 添加 时由各自分支重新设定捕获目标）
        if (capture_idx >= 0 && !starts_with(id, ui::ids::kKeyBindPrefix) &&
            !starts_with(id, ui::ids::kHorizKeyPrefix) && !starts_with(id, ui::ids::kHorizAddPrefix) &&
            !starts_with(id, ui::ids::kBrickKeyPrefix) && !starts_with(id, ui::ids::kStageKeyPrefix) &&
            !starts_with(id, ui::ids::kDefenseKeyPrefix))
            capture_idx = -1;
        // 按键记录中：再点记录按钮=结束；点别处先落盘这次录制，再照常分发
        if (model.recording) {
            rec_finish();
            if (id == ui::ids::kEditorRecord) return;
        }
        // 行内输入中：先提交旧值（空输入视为放弃），再执行点击
        if (model.editor_edit_active) {
            const std::wstring msg = model.editor_input_commit(rows_visible());
            if (!msg.empty()) notify(msg);
        }
        if (model.meta_edit.active) {
            const std::wstring msg = commit_meta_input();
            if (!msg.empty()) notify(msg);
        }
        if (model.speed_edit.active && id != ui::ids::kSetSpeedValue) commit_speed_edit();
        // 离开编辑页前先处理未保存修改（保存 / 放弃 / 取消）
        if (model.page == Page::Editor &&
            (id == ui::ids::kNavLibrary || id == ui::ids::kNavSettings || id == ui::ids::kEditorBack)) {
            if (!maybe_leave_editor()) return;
            if (model.preview_playing) stop_preview_audio();
        }
        if (on_click_prefix(id)) {
            invalidate();
            return;
        }
        if (!on_click_library(id) && !on_click_editor(id)) on_click_settings(id);
        invalidate();
    }

    // 改键捕获：把这次按下的键绑给 capture_idx 指向的动作（或键组槽位）
    void on_capture_key(int vk) {
        const int idx = capture_idx;
        capture_idx = -1;
        vk = normalize_key_vk(vk);
        if (vk == keys::kEsc) {
            notify(L"已取消改键");
            invalidate();
            return;
        }
        // 三套无轨玩法（布谷御环 / 布谷传说 / 布谷接盘）的改键收尾流程一致：
        // 失败提示 → 同键提示 → 「已保存，下次开始跟弹生效」文案 → 存盘并刷新
        auto finish_mode_key = [&](int before, const std::wstring& nm, bool ok,
                                   const std::wstring& err) {
            if (!ok) {
                notify(err);
                invalidate();
                return;
            }
            const std::wstring keyTxt = key_label(vk);
            if (before == vk) {
                notify(L"「" + nm + L"」保持 " + keyTxt);
                invalidate();
                return;
            }
            const std::wstring msg =
                L"「" + nm + L"」" + key_label(before) + L" → " + keyTxt +
                L" · 已保存，下次开始跟弹生效";
            if (save_settings()) notify(msg);
            else notify(L"已改键，但保存 settings.ini 失败（仅本次运行有效）");
            invalidate();
        };
        if (idx >= ui::kKeyCaptureDefenseBase) {
            // 布谷御环四键（上 / 下 / 左 / 右 八方向转向）
            const int b = idx - ui::kKeyCaptureDefenseBase;
            if (b < 0 || b >= keys::DefenseKeyCount) { invalidate(); return; }
            const int before = model.keys.defense_get(b);
            std::wstring err;
            const bool ok = model.defense_bind_key(b, vk, &err);
            finish_mode_key(before, defense_binding_name(b), ok, err);
            return;
        }
        if (idx >= ui::kKeyCaptureStageBase) {
            // 布谷传说三键（左 / 上 / 右 切盾）
            const int b = idx - ui::kKeyCaptureStageBase;
            if (b < 0 || b >= keys::StageKeyCount) { invalidate(); return; }
            const int before = model.keys.stage_get(b);
            std::wstring err;
            const bool ok = model.stage_bind_key(b, vk, &err);
            finish_mode_key(before, stage_binding_name(b), ok, err);
            return;
        }
        if (idx >= ui::kKeyCaptureBrickBase) {
            // 布谷接盘三键（左移 / 右移 / 加速）
            const int b = idx - ui::kKeyCaptureBrickBase;
            if (b < 0 || b >= keys::BrickKeyCount) { invalidate(); return; }
            const int before = model.keys.brick_get(b);
            std::wstring err;
            const bool ok = model.brick_bind_key(b, vk, &err);
            finish_mode_key(before, brick_binding_name(b), ok, err);
            return;
        }
        if (idx >= ui::kKeyCaptureHorizBase) {
            // 键组：slot == count 为追加新键，否则改绑该槽位
            const int flat = idx - ui::kKeyCaptureHorizBase;
            const int g = flat / keys::MaxGroupKeys;
            const int slot = flat % keys::MaxGroupKeys;
            if (g < 0 || g >= keys::GroupCount) { invalidate(); return; }
            const int n = model.keys.group_count(g);
            const bool appending = (slot >= n);
            const int before = appending ? 0 : model.keys.group_key(g, slot);
            std::wstring err;
            if (!model.group_bind_key(g, slot, vk, &err)) {
                notify(err);
                invalidate();
                return;
            }
            const std::wstring nm = group_binding_name(g);
            const std::wstring keyTxt = key_label(vk);
            if (!appending && before == vk) {
                notify(L"「" + nm + L"」保持 " + keyTxt);
                invalidate();
                return;
            }
            const std::wstring msg =
                appending ? L"「" + nm + L"」已添加按键 " + keyTxt + L" · 已保存，下次开始跟弹生效"
                          : L"「" + nm + L"」" + key_label(before) + L" → " + keyTxt +
                                L" · 已保存，下次开始跟弹生效";
            if (save_settings()) notify(msg);
            else notify(L"已改键，但保存 settings.ini 失败（仅本次运行有效）");
            invalidate();
            return;
        }
        const int before = model.keys.get(idx);
        std::wstring err;
        if (!model.bind_key(idx, vk, &err)) {
            notify(err);
            invalidate();
            return;
        }
        if (model.keys.get(idx) == before) {
            notify(L"「" + binding_name(idx) + L"」保持 " + key_label(vk));
            invalidate();
            return;
        }
        const std::wstring msg =
            L"「" + binding_name(idx) + L"」→ " + key_label(vk) + L" · 已保存，下次开始跟弹生效";
        if (save_settings()) notify(msg);
        else notify(L"已改键，但保存 settings.ini 失败（仅本次运行有效）");
        invalidate();
    }

    void on_tick() {
        const ULONGLONG now = GetTickCount64();
        bool dirty = false;
        if (model.recording) {
            rec_tick();
            dirty = true;   // 录制计时与按键状态实时刷新
        }
        if (!model.toast.empty() && toast_until && now >= toast_until) {
            model.toast.clear();
            toast_until = 0;
            dirty = true;
        }
        if (model.preview_playing && model.page == Page::Editor) {
            double dt = (double)(now - last_tick) / 1000.0;
            last_tick = now;
            if (dt > 0.25) dt = 0.25;
            const xg::Chart& ch = model.editor_chart();
            const double total_s =
                (double)(xg::effective_lead_us(ch) + ch.end_us()) / 1000000.0;
            if (!model.editor_loaded() || total_s <= 0.05) {
                preview_audio.stop();
                model.preview_playing = false;
            } else {
                model.preview_pos += dt / total_s;
                if (model.preview_pos >= 1.0) {
                    model.preview_pos = 1.0;
                    // 到结尾：采样引擎让最后的释放尾音自然播完（自行停下）；stop() 再释放设备
                    preview_audio.release_keys();
                    model.preview_playing = false;
                } else {
                    // 判定线固定在底部、谱面下落，无需跟随滚动
                }
            }
            dirty = true;
        } else if (preview_audio.playing()) {
            // 离开编辑页等未显式停声的兜底；编辑页内的自然尾音留给引擎播完
            if (model.page != Page::Editor) preview_audio.stop();
        } else if (!model.preview_playing) {
            preview_audio.stop();   // 幂等：音频已自然播完时释放设备（含 waveOut 句柄）
        }
        if (model.risk_dialog_visible) {
            // 3s 冷却倒计时：按秒推进刷新一次，让按钮从灰变红
            const int sec = (int)((now - model.risk_open_ms) / 1000);
            if (sec != risk_last_sec) { risk_last_sec = sec; dirty = true; }
            if (sec >= 3 && !risk_was_ready) { risk_was_ready = true; dirty = true; }
        } else {
            risk_last_sec = -1;
            risk_was_ready = false;
        }
        if (dirty || model.speed_edit.active) invalidate();   // 流速输入光标闪烁
    }

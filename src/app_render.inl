// app_render.inl —— app_main.cpp 节段实现：绘制：静态层、手动对齐面板与逐帧绘制
// 由 app_main.cpp 在匿名命名空间内 #include；与本编译单元共享全部内部状态，不单独编译。

// ---------------------------------------------------------------- 绘制：静态层
//
// 实测结论：每帧开销由"涂了多少像素"决定（GDI+ 约 2–3.4ns/px），不是绘制调用数。
// 底板 + 轨道 + 键帽这几个大色块占了 2/3 的帧成本，而它们根本不随时间变。
// 所以只在换谱 / 开关底板时烘一次，每帧只做一次整块 memcpy。

// 圆形键帽：奶白键面 + 大号数字 + 唱名，字母压在一个深色小胶囊里（对齐参考样式）。
// 对齐游戏后（glyphs=false）不画键面与文字——游戏自己已经画了同样的圆和数字，
// 再叠一层只会双影；只留一圈极淡的描边，峰值时由动态层的判定环负责反馈。
void draw_keycap(Graphics& g, int disp, float cx, float cy, bool force_glyphs = false,
                 float radius = -1.0f, float kscale = -1.0f,
                 Font* f_num = nullptr, Font* f_badge = nullptr, Font* f_sol = nullptr) {
    const float r  = radius > 0.0f ? radius : g_L.key_r;
    const float k  = kscale > 0.0f ? kscale : g_L.k;
    Font* const nf = f_num ? f_num : g_app.f_num;
    Font* const bf = f_badge ? f_badge : g_app.f_badge;
    Font* const sf = f_sol ? f_sol : g_app.f_tiny;
    const int physIdx = display_folded() ? fold_key_index(disp) : disp;

    if (!g_L.glyphs && !force_glyphs) {
        stroke_circle(g, cx, cy, r + 1.5f, 1.6f, rgba(110, 58, 236, 226));   // (a,r,g,b)
        return;
    }

    soft_shadow(g, cx, cy, r, 130);

    {
        GraphicsPath p;
        p.AddEllipse(cx - r, cy - r, r * 2.0f, r * 2.0f);
        LinearGradientBrush br(PointF(cx, cy - r), PointF(cx, cy + r),
                               rgba(252, 255, 253, 247), rgba(252, 238, 225, 197));
        g.FillPath(&br, &p);
    }
    stroke_circle(g, cx, cy, r - 0.8f, 1.8f, rgba(195, 176, 154, 114));

    {
        wchar_t num[4];
        swprintf(num, 4, L"%d", disp + 1);
        put_text(g, num, RectF(cx - r, cy - 23.0f * k, r * 2.0f, 27.0f * k), *nf,
                 rgba(255, 76, 60, 44), StringAlignmentCenter, StringAlignmentCenter);
    }
    {
        // 唱名取物理键在 7 键序列中的位置；折叠后显示轨不再固定对应某个原始音级。
        const int src = physIdx;
        wchar_t sol[8];
        ::MultiByteToWideChar(CP_UTF8, 0, lane_solfege(src), -1, sol, 8);
        put_text(g, sol, RectF(cx - r, cy + 3.0f * k, r * 2.0f, 13.0f * k), *sf,
                 rgba(215, 122, 97, 72), StringAlignmentCenter, StringAlignmentCenter);
    }
    {
        const float pw = 25.0f * k, ph = 17.0f * k;
        const float px = cx - pw * 0.5f, py = cy + r + 2.0f;
        fill_round(g, RectF(px, py, pw, ph), ph * 0.5f, rgba(235, 74, 58, 44));
        // 设计尺寸才画键帽；键名取玩家实际要按的物理键（折叠后是映射键）。
        // 1K / 2K 折叠谱下显示该显示轨所在「键组」的主键（组内第 1 个键），与实际判定键一致。
        const int badgeGroup = group_for_disp(disp);
        const int badgeVk =
            (badgeGroup >= 0 && g_keys.group_count(badgeGroup) > 0)
                ? g_keys.group_key(badgeGroup, 0)
                : g_keys.lane[physIdx];
        const std::wstring kname = studio::key_label(badgeVk);
        put_text(g, kname.c_str(), RectF(px, py + 1.0f, pw, ph - 2.0f), *bf,
                 rgba(250, 255, 248, 236), StringAlignmentCenter, StringAlignmentCenter);
    }
}

// 合并长条（糖葫芦）里的小一号原音符：同款半透明内芯 + 奶白圆环，
// 颜色与数字取该成员被合并前的原始轨道（原 7 键配色 + 1..7 编号）。
// base_r = 该玩法音头半径（纵向 g_L.note_r / 横向 hg.note_r）；k = 对应字号缩放。
void draw_merge_inner_note(Graphics& g, float cx, float cy, float base_r, float k,
                           int lane, Font* fnum) {
    const float r = base_r * kMergeInnerScale;
    const int colorIdx = lane;
    if (g_L.aligned)
        stroke_circle(g, cx, cy, r + 2.0f * k, 1.5f * k, rgba(90, 34, 14, 110));
    fill_circle(g, cx, cy, r + 3.4f * k, lane_color(colorIdx, 40));
    fill_circle(g, cx, cy, r - 0.8f * k, lane_color(colorIdx, 80));
    stroke_circle(g, cx, cy, r - 1.8f * k, 2.8f * k, rgba(245, 252, 248, 238));
    wchar_t num[4];
    swprintf(num, 4, L"%d", lane + 1);
    put_text(g, num, RectF(cx - r, cy - r * 0.66f, r * 2.0f, r * 1.32f), *fnum,
             rgba(255, 255, 252, 244), StringAlignmentCenter, StringAlignmentCenter);
}

// ---------------------------------------------------------------- 手动对齐绘制

void draw_manual_notice(Graphics& g, i64 now) {
    if (g_manual_msg.empty() || now >= g_manual_msg_until) return;
    const float tw = std::min(560.0f, (float)g_L.win_w - 40.0f);
    const float bx = ((float)g_L.win_w - tw) * 0.5f;
    fill_round(g, RectF(bx, 16.0f, tw, 40.0f), 12.0f, rgba(236, 24, 18, 26));
    put_text(g, g_manual_msg.c_str(), RectF(bx + 12.0f, 16.0f, tw - 24.0f, 40.0f), *g_app.f_sub,
             rgba(255, 248, 226, 222),
             StringAlignmentCenter, StringAlignmentCenter);
}

// 手动对齐预览：不铺底/不画音符，只画 7 个高亮圆环 + 中心十字 + 轨道中心线，
// 玩家能透过叠加层看到游戏里的真实键帽，直接把圆环套上去。
void draw_manual_preview(Graphics& g) {
    const float r = g_L.key_r;
    const float cy = g_L.cy;
    for (int i = 0; i < kLanes; ++i) {
        const float cx = lane_cx(i);
        fill_rect(g, RectF(cx - 0.5f, 0.0f, 1.0f, (float)g_L.win_h),
                  rgba(48, 110, 210, 255));
        stroke_circle(g, cx, cy, r, 4.0f, rgba(170, 34, 10, 8));
        stroke_circle(g, cx, cy, r, 2.2f, rgba(250, 255, 80, 60));
        fill_rect(g, RectF(cx - 9.0f, cy - 0.9f, 18.0f, 1.8f), rgba(235, 255, 80, 60));
        fill_rect(g, RectF(cx - 0.9f, cy - 9.0f, 1.8f, 18.0f), rgba(235, 255, 80, 60));
    }
    fill_rect(g, RectF(0.0f, cy - 0.75f, (float)g_L.win_w, 1.5f), rgba(150, 255, 90, 70));
}

// ---- 手动对齐滑块几何（绘制与鼠标命中共用同一套计算）----
struct ManualRowGeom {
    float ty;         // 行顶部（行高 32）
    float centerY;    // 轨道/滑块圆心 y
    float labelX, labelW;
    float trackL, trackR;
    float valueX, valueW;
};

float manual_panel_w() {
    return std::min(680.0f, std::max(360.0f, (float)g_L.win_w - 32.0f));
}

ManualRowGeom manual_row_geom(int row) {
    const float px = 24.0f, py = 24.0f;
    const float pw = manual_panel_w();
    ManualRowGeom g{};
    g.ty = py + 66.0f + (float)row * 35.0f;
    g.centerY = g.ty + 16.0f;
    const float innerL = px + 30.0f;
    const float innerR = px + pw - 28.0f;
    g.labelX = innerL;
    g.labelW = std::max(88.0f, std::min(120.0f, pw * 0.21f));
    g.valueW = std::max(114.0f, std::min(176.0f, pw * 0.28f));
    g.valueX = innerR - g.valueW;
    const float gap = 12.0f;
    g.trackL = innerL + g.labelW + gap;
    g.trackR = g.valueX - gap;
    if (g.trackR < g.trackL + 48.0f) g.trackR = g.trackL + 48.0f;
    return g;
}

struct ManualValues { float cx0, cy, spacing, key_r; };

// 手动对齐 4 行的单表定义：范围 / 刻度 / 步进 / 取值与写回集中在一处，
// 行号 0=大小(key_r) 1=X(cx0) 2=Y(cy) 3=间距(spacing)。
struct ManualRowSpec {
    float lo, hi;         // 固定上限；dim != 0 时上限取 g_manual_frame 的对应尺寸
    int dim;              // 0 = 固定；1 = 客户区宽；2 = 客户区高
    bool logScale;
    float stepFine, stepCoarse;
    float (*get)(const ManualValues&);
    void (*set)(ManualValues&, float);
};

const ManualRowSpec& manual_row_spec(int row) {
    static const ManualRowSpec kRows[4] = {
        {4.0f, 800.0f, 0, true, 0.5f, 5.0f,
         [](const ManualValues& v) { return v.key_r; },
         [](ManualValues& v, float x) { v.key_r = x; }},
        {0.0f, 0.0f, 1, false, 1.0f, 10.0f,
         [](const ManualValues& v) { return v.cx0; },
         [](ManualValues& v, float x) { v.cx0 = x; }},
        {0.0f, 0.0f, 2, false, 1.0f, 10.0f,
         [](const ManualValues& v) { return v.cy; },
         [](ManualValues& v, float x) { v.cy = x; }},
        {8.0f, 1600.0f, 0, true, 0.5f, 5.0f,
         [](const ManualValues& v) { return v.spacing; },
         [](ManualValues& v, float x) { v.spacing = x; }},
    };
    return kRows[(row < 0) ? 0 : (row > 3 ? 3 : row)];
}

float manual_row_hi(const ManualRowSpec& s) {
    if (s.dim == 1) return (float)g_manual_frame.w;
    if (s.dim == 2) return (float)g_manual_frame.h;
    return s.hi;
}

void manual_row_range(int row, float* lo, float* hi, bool* logScale) {
    const ManualRowSpec& s = manual_row_spec(row);
    *lo = s.lo;
    *hi = manual_row_hi(s);
    *logScale = s.logScale;
}

float manual_row_cur(int row) {
    return manual_row_spec(row).get(ManualValues{g_L.cx0, g_L.cy, g_L.spacing, g_L.key_r});
}

// 大小 / 间距按对数刻度映射：常见的小数值段占据更多滑块行程，拖动手感更细；
// 位置两项保持线性，滑块位置与像素位置一一对应。
float manual_row_frac(int row, float v) {
    float lo = 0.0f, hi = 1.0f;
    bool logScale = false;
    manual_row_range(row, &lo, &hi, &logScale);
    if (v <= lo) return 0.0f;
    if (v >= hi) return 1.0f;
    if (logScale) return std::log(v / lo) / std::log(hi / lo);
    return (v - lo) / (hi - lo);
}

float manual_row_value(int row, float frac) {
    if (frac < 0.0f) frac = 0.0f;
    if (frac > 1.0f) frac = 1.0f;
    float lo = 0.0f, hi = 1.0f;
    bool logScale = false;
    manual_row_range(row, &lo, &hi, &logScale);
    return logScale ? lo * std::pow(hi / lo, frac) : lo + (hi - lo) * frac;
}

// 手动对齐面板：左上角固定卡片，列出 4 个可调项（大小 / X / Y / 间距）与当前像素值。
void draw_manual_panel(Graphics& g, i64 now) {
    const float pw = manual_panel_w();
    const float px = 24.0f, py = 24.0f;
    const float ph = g_manual_save_err.empty() ? 284.0f : 306.0f;
    fill_round(g, RectF(px, py, pw, ph), 16.0f, rgba(232, 24, 18, 26));
    fill_round(g, RectF(px, py, pw, 5.0f), 2.5f, rgba(255, 255, 196, 110));

    float ty = py + 16.0f;
    put_text(g, L"手动对齐（兜底）", RectF(px + 22.0f, ty, pw - 44.0f, 26.0f), *g_app.f_title,
             rgba(255, 246, 232, 238), StringAlignmentNear, StringAlignmentCenter);
    ty += 26.0f;
    put_text(g, L"对照游戏画面里的键帽，把 7 个圆环套上去；Esc 放弃、Enter 保存",
             RectF(px + 22.0f, ty, pw - 44.0f, 20.0f), *g_app.f_tiny,
             rgba(210, 186, 178, 190), StringAlignmentNear, StringAlignmentCenter);
    ty += 24.0f;

    const wchar_t* names[4] = {L"按键大小", L"按键 X 位置", L"按键 Y 位置", L"按键间距"};
    wchar_t vals[4][64] = {};
    swprintf(vals[0], 64, L"半径 %.1f px", g_L.key_r);
    swprintf(vals[1], 64, L"首键圆心 %.1f px", g_L.cx0);
    swprintf(vals[2], 64, L"判定点 %.1f px", g_L.cy);
    swprintf(vals[3], 64, L"相邻圆心距 %.1f px", g_L.spacing);
    for (int i = 0; i < 4; ++i) {
        const ManualRowGeom rg = manual_row_geom(i);
        const bool sel = (i == g_manual_sel);
        const bool dragging = (i == g_manual_drag);
        const RectF rr(px + 14.0f, rg.ty, pw - 28.0f, 32.0f);
        if (sel) fill_round(g, rr, 8.0f, rgba(205, 74, 100, 215));
        put_text(g, names[i], RectF(rg.labelX, rg.ty, rg.labelW, 32.0f), *g_app.f_sub,
                 sel ? rgba(255, 250, 245, 255) : rgba(236, 206, 214, 230),
                 StringAlignmentNear, StringAlignmentCenter);

        // 滑块：浅色底轨 + 蓝色已填充段 + 白心蓝环圆钮（只画滑块本身，不铺白底）
        const float th = 6.0f;
        const float cy = rg.centerY;
        const float w = rg.trackR - rg.trackL;
        fill_round(g, RectF(rg.trackL, cy - th * 0.5f, w, th), th * 0.5f,
                   rgba(56, 232, 238, 250));
        const float frac = manual_row_frac(i, manual_row_cur(i));
        const float tx = rg.trackL + w * frac;
        const float fw = std::max(th, tx - rg.trackL);
        fill_round(g, RectF(rg.trackL, cy - th * 0.5f, fw, th), th * 0.5f,
                   rgba(238, 74, 156, 250));
        if (sel || dragging) fill_circle(g, tx, cy, 13.5f, rgba(74, 74, 156, 250));
        fill_circle(g, tx, cy + 1.4f, 9.4f, rgba(26, 110, 0, 10));
        fill_circle(g, tx, cy, 8.8f, rgba(248, 255, 255, 255));
        stroke_circle(g, tx, cy, 8.8f, 2.2f, rgba(255, 58, 142, 250));

        put_text(g, vals[i], RectF(rg.valueX, rg.ty, rg.valueW, 32.0f), *g_app.f_sub,
                 sel ? rgba(255, 250, 214, 170) : rgba(226, 198, 188, 215),
                 StringAlignmentFar, StringAlignmentCenter);
    }
    ty = py + 66.0f + 4.0f * 35.0f;
    ty += 4.0f;
    put_text(g, L"↑↓ 选项 · ←→ 微调（Shift 粗调）· 拖动滑块",
             RectF(px + 22.0f, ty, pw - 44.0f, 18.0f), *g_app.f_tiny,
             rgba(210, 186, 178, 190), StringAlignmentNear, StringAlignmentCenter);
    ty += 19.0f;
    const std::wstring exit_key = studio::key_label(g_keys.exit);
    const std::wstring save_hint = L"Enter 保存并应用 · Esc 放弃并返回 · " + exit_key + L" 退出";
    put_text(g, save_hint.c_str(),
             RectF(px + 22.0f, ty, pw - 44.0f, 18.0f), *g_app.f_tiny,
             rgba(255, 244, 200, 160), StringAlignmentNear, StringAlignmentCenter);
    ty += 19.0f;
    if (!g_manual_save_err.empty()) {
        put_text(g, g_manual_save_err.c_str(), RectF(px + 22.0f, ty, pw - 44.0f, 18.0f),
                 *g_app.f_tiny, rgba(255, 150, 140, 120));
    }
    draw_manual_notice(g, now);
}

void draw_static(Graphics& g) {
    if (g_manual_mode) {                 // 手动对照预览：只画圆环，不铺底板/轨道/键帽
        draw_manual_preview(g);
        return;
    }
    const Chart& c = g_app.chart;
    const float k = g_L.k;
    const bool horiz = horizontal_active();
    HGeom hg;
    if (horiz) hg = horiz_geom();

    // 底板：对齐游戏时只压住轨道带，不糊住整个画面
    if (g_app.panel) {
        if (stage_active() || defense_active()) {
            // 布谷传说 / 布谷御环：半透明限定区域，尺寸与位置沿用现 7K 黑底（不画外围边框线）
            const StageGeom sg = stage_geom();
            fill_round(g, RectF(sg.l, sg.t, sg.r - sg.l, sg.b - sg.t),
                       g_L.aligned ? 14.0f : 18.0f, rgba(150, 14, 16, 22));
        } else if (horiz) {
            // 布谷快跑：对齐游戏后底板改用 7k 大小的整块底板（与 7k 对齐态同一矩形 / 圆角），
            // 其上一条更深的轨道带左对齐底板、右沿铺到 7k 底板右沿（右侧整段留给音符进场）；
            // 标题 / 帧数 / 得分仍由窗口左上、右上、底部的 HUD 负责；未对齐时活动显示带
            // 仍用 150，另加整窗 100 的半透明背景底板（原为全透明）
            if (g_L.aligned) {
                fill_round(g, RectF(hg.base_l, hg.base_t, hg.base_r - hg.base_l,
                                    hg.base_b - hg.base_t),
                           14.0f, rgba(100, 14, 16, 22));
                fill_rect(g, RectF(hg.panel_l, hg.panel_t, hg.panel_r - hg.panel_l,
                                   hg.panel_b - hg.panel_t),
                          rgba(150, 14, 16, 22));
            } else {
                fill_round(g, RectF(0.0f, 0.0f, (float)g_L.win_w, (float)g_L.win_h), 18.0f,
                           rgba(100, 14, 16, 22));
                fill_round(g, RectF(hg.panel_l, hg.panel_t, hg.panel_r - hg.panel_l,
                                    hg.panel_b - hg.panel_t), 14.0f,
                           rgba(150, 14, 16, 22));
            }
        } else {
            const float pt = g_L.aligned ? g_L.panel_t : 0.0f;
            const float pb = g_L.aligned ? g_L.panel_b : (float)g_L.win_h;
            const float pl = g_L.aligned ? g_L.panel_l : 0.0f;
            const float pr = g_L.aligned ? g_L.panel_r : (float)g_L.win_w;
            if (g_L.aligned && display_folded()) {
                // 已对齐折叠谱：完整 7 轨底板用更浅半透明（未使用轨），
                // 活动 n 轨再叠一层现有深色底板并轻微圆角。
                fill_round(g, RectF(pl, pt, pr - pl, pb - pt), 14.0f,
                           rgba(100, 14, 16, 22));
                float al = 0.0f, ar = 0.0f;
                active_panel_bounds(&al, &ar);
                fill_round(g, RectF(al, pt, ar - al, pb - pt), 10.0f,
                           rgba(150, 14, 16, 22));
            } else {
                fill_round(g, RectF(pl, pt, pr - pl, pb - pt), g_L.aligned ? 14.0f : 18.0f,
                           rgba(150, 14, 16, 22));
            }
        }
    }

    const int nkeys = display_keys();
    if (stage_active() || defense_active()) {
        // 布谷传说 / 布谷御环：静态层不再画来向引导线（入口 → 挡位 / 挡位 → 图标均移除），
        // 音符 / 判定区 / 盾牌 / 图标全部由动态层绘制
    } else if (brick_active()) {
        // 布谷接盘：不画轨道条 / 分隔线 / 键帽 / 五线谱，只保留一条判定线
        const BrickGeom bg = brick_geom();
        const float pl = g_L.aligned ? g_L.panel_l : 0.0f;
        const float pr = g_L.aligned ? g_L.panel_r : (float)g_L.win_w;
        fill_rect(g, RectF(pl, bg.judge_y - 1.2f, pr - pl, 2.4f), rgba(236, 248, 252, 236));
    } else if (horiz) {
        // 布谷快跑：两条横向轨道 + 左侧竖排两键（各自画完整键帽，对齐游戏时也保留）
        const float x0 = std::max(0.0f, hg.key_x - hg.key_r - 10.0f * hg.k);
        const float lw = std::max(1.0f, hg.panel_r - x0);
        for (int i = 0; i < 2; ++i) {
            const float y = hg.row_y[i];
            fill_rect(g, RectF(x0 + 1.0f, y - hg.row_gap * 0.5f + 1.0f, std::max(0.0f, lw - 2.0f),
                               std::max(0.0f, hg.row_gap - 2.0f)),
                      rgba(i % 2 ? 10 : 5, 255, 255, 255));
            fill_rect(g, RectF(x0, y - hg.row_gap * 0.5f, lw, 1.0f), rgba(20, 255, 255, 255));
        }
        fill_rect(g, RectF(x0, hg.row_y[1] + hg.row_gap * 0.5f, lw, 1.0f), rgba(20, 255, 255, 255));
        for (int i = 0; i < 2; ++i)
            draw_keycap(g, i, hg.key_x, hg.row_y[i], true, hg.key_r, hg.k,
                        g_app.f_num_h, g_app.f_badge_h, g_app.f_tiny_h);
        if (g_app.judge_rect) draw_judge_rects_horizontal(g, hg);   // 判定矩形（两行各一块）
    } else {
        // 轨道（到键帽上沿为止）与分隔线
        const float laneH = g_L.cy - g_L.key_r - g_L.top_y;
        for (int i = 0; i < nkeys; ++i) {
            float cxPos = display_cx(i);
            float x = cxPos - g_L.spacing * 0.5f;
            fill_rect(g, RectF(x + 1.0f, g_L.top_y, g_L.spacing - 2.0f, laneH),
                      rgba(i % 2 ? 10 : 5, 255, 255, 255));
            fill_rect(g, RectF(x, g_L.top_y, 1.0f, laneH), rgba(20, 255, 255, 255));
        }
        fill_rect(g, RectF(display_cx(nkeys - 1) + g_L.spacing * 0.5f, g_L.top_y, 1.0f, laneH),
                  rgba(20, 255, 255, 255));

        // 五线谱：穿过键帽圆心的细横线，键帽是不透明的，线只在圆之间的缝里露出来
        for (int i = -2; i <= 2; ++i) {
            fill_rect(g, RectF(g_L.panel_l, g_L.cy + (float)i * 7.0f * k,
                               g_L.panel_r - g_L.panel_l, 1.0f),
                      rgba(52, 252, 246, 230));
        }

        // 键帽
        for (int i = 0; i < nkeys; ++i) draw_keycap(g, i, display_cx(i), g_L.cy);
        if (g_app.judge_rect) draw_judge_rects_vertical(g);   // 判定矩形（每显示轨一块）
    }

    if (!g_app.hud) return;          // 对齐游戏时通常要把 HUD 关掉，别压住游戏自己的按钮

    // 标题块（自带的底，不然压在花的桌面上读不出来）；固定在窗口左缘，不随底板收窄移动
    const float hud_l = 12.0f;
    fill_round(g, RectF(hud_l + 8.0f, 6.0f, 246.0f, 54.0f), 10.0f, rgba(140, 6, 8, 12));
    put_text(g, from_u8(c.title).c_str(), RectF(hud_l + 18.0f, 12.0f, 226.0f, 24.0f),
             *g_app.f_title, rgba(240, 245, 255, 255), StringAlignmentNear,
             StringAlignmentCenter);
    {
        wchar_t sub[128];
        swprintf(sub, 128, L"bpm %g · step %d · %d 音 · 下落 %.1fs%s%s%s%s", c.bpm, c.step,
                 total_judge_units(), g_travel_ms / 1000.0,
                 brick_active() ? (g_brick_mouse ? L" · 布谷接盘（鼠标）" : L" · 布谷接盘（键盘）") : L"",
                 stage_active() ? L" · 布谷传说" : L"",
                 defense_active() ? (g_defense_mouse ? L" · 布谷御环（鼠标）" : L" · 布谷御环（键盘）")
                                  : L"",
                 g_L.aligned ? L" · 已对齐游戏" : L"");
        put_text(g, sub, RectF(hud_l + 18.0f, 36.0f, 246.0f, 16.0f), *g_app.f_tiny,
                 g_L.aligned ? rgba(130, 226, 255, 255) : rgba(158, 168, 188, 255));
    }

    // 性能块只烘底，数字每帧画
    fill_round(g, RectF((float)g_L.win_w - 200.0f, 6.0f, 192.0f, 80.0f), 10.0f,
               rgba(140, 6, 8, 12));

    // 底部条与固定提示（只列当前绑定键；难度/HUD/底板/偏移都在主界面设置页）
    fill_rect(g, RectF(0.0f, g_L.bottom_y, (float)g_L.win_w, (float)g_L.win_h - g_L.bottom_y),
              rgba(110, 10, 12, 17));
    {
        wchar_t hint[200];
        swprintf(hint, 200,
                 L"%ls 播放/暂停 · %ls 对齐 · %ls 手动对齐 · %ls 退出 · 其余在设置页",
                 studio::key_label(g_keys.play_pause).c_str(),
                 studio::key_label(g_keys.realign).c_str(),
                 studio::key_label(g_keys.manual_align).c_str(),
                 studio::key_label(g_keys.exit).c_str());
        put_text(g, hint, RectF(16.0f, g_L.bottom_y + 21.0f, (float)g_L.win_w - 32.0f, 16.0f),
                 *g_app.f_tiny, rgba(150, 160, 178, 220));
    }
    if (stage_active() && !auto_play_armed()) {
        wchar_t sh[200];
        swprintf(sh, 200, L"%ls 左 / %ls 上 / %ls 右 切盾 · 音符到达时盾在对应侧即命中",
                 studio::key_label(g_keys.stage_get(studio::keys::StageLeft)).c_str(),
                 studio::key_label(g_keys.stage_get(studio::keys::StageUp)).c_str(),
                 studio::key_label(g_keys.stage_get(studio::keys::StageRight)).c_str());
        put_text(g, sh, RectF(16.0f, g_L.bottom_y + 41.0f, (float)g_L.win_w - 32.0f, 14.0f),
                 *g_app.f_tiny, rgba(146, 206, 244, 230));
    }
    if (defense_active() && !auto_play_armed()) {
        if (g_defense_mouse) {
            put_text(g, L"移动鼠标转动盾牌 · 让盾牌弧覆盖来音方向 · 长音沿圆弧保持",
                     RectF(16.0f, g_L.bottom_y + 41.0f, (float)g_L.win_w - 32.0f, 14.0f),
                     *g_app.f_tiny, rgba(146, 206, 244, 230));
        } else {
            wchar_t dh[220];
            swprintf(dh, 220,
                     L"%ls 上 / %ls 下 / %ls 左 / %ls 右 转盾（相邻两键为斜向，共 8 方向）· 盾弧盖住来向即命中",
                     studio::key_label(g_keys.defense_get(studio::keys::DefenseUp)).c_str(),
                     studio::key_label(g_keys.defense_get(studio::keys::DefenseDown)).c_str(),
                     studio::key_label(g_keys.defense_get(studio::keys::DefenseLeft)).c_str(),
                     studio::key_label(g_keys.defense_get(studio::keys::DefenseRight)).c_str());
            put_text(g, dh, RectF(16.0f, g_L.bottom_y + 41.0f, (float)g_L.win_w - 32.0f, 14.0f),
                     *g_app.f_tiny, rgba(146, 206, 244, 230));
        }
    }
    if (brick_active() && !auto_play_armed()) {
        if (g_brick_mouse) {
            put_text(g, L"移动鼠标让盘子跟随光标 · 接住落下的音符与长条",
                     RectF(16.0f, g_L.bottom_y + 41.0f, (float)g_L.win_w - 32.0f, 14.0f),
                     *g_app.f_tiny, rgba(146, 206, 244, 230));
        } else {
            wchar_t bh[180];
            swprintf(bh, 180, L"%ls / %ls 移动盘子 · 按住 %ls 加速 ×2",
                     studio::key_label(g_keys.brick_get(studio::keys::BrickLeft)).c_str(),
                     studio::key_label(g_keys.brick_get(studio::keys::BrickRight)).c_str(),
                     studio::key_label(g_keys.brick_get(studio::keys::BrickBoost)).c_str());
            put_text(g, bh, RectF(16.0f, g_L.bottom_y + 41.0f, (float)g_L.win_w - 32.0f, 14.0f),
                     *g_app.f_tiny, rgba(146, 196, 244, 230));
        }
    }
    if (g_app.demo) {
        put_text(g, L"演示模式（内部判定，不注入输入）",
                 RectF(16.0f, g_L.bottom_y + 41.0f, (float)g_L.win_w - 32.0f, 14.0f),
                 *g_app.f_tiny, rgba(120, 200, 255, 220));
    }
    if (auto_play_armed()) {
        // 常驻标识：自动弹奏生效期间始终显示
        put_text(g, L"● 自动弹奏已开启 · 风险自担",
                 RectF(16.0f, g_L.bottom_y + 41.0f, (float)g_L.win_w - 32.0f, 14.0f),
                 *g_app.f_tiny, rgba(232, 86, 82, 235));
    }
}

// ---------------------------------------------------------------- 绘制：每帧

void draw_dynamic(Graphics& g, i64 now) {
    if (g_manual_mode) {                 // 手动对齐：暂停演奏画面，只画面板与提示
        draw_manual_panel(g, now);
        return;
    }
    const Chart& c = g_app.chart;

    const i64 s_draw = song_us(now) + (i64)(g_app.visual_ms * 1000.0);

    const double ppu = g_L.ppu;
    const float  cy0 = g_L.cy;
    const float  nr  = g_L.note_r;
    const bool   horiz = horizontal_active();
    HGeom hg;
    if (horiz) hg = horiz_geom();
    i64 tp = qpc_us();
    auto lap = [&](int slot) {
        i64 t = qpc_us();
        g_app.sec_us[slot] += (double)(t - tp);
        tp = t;
    };

    // 音符：奶白圆环 + 轨道色半透明内芯，环里是轨道号；长条是同宽胶囊。
    // 圆心一到判定点就钉住——判定点就是键帽圆心，所以视觉上是"落到键上"。
    // 注意顺序：先按真实圆心算长条尾，再截圆心；否则长条会整体下移一个"越线量"。
    if (stage_active()) {
        // 布谷传说：三向来音 + 盾牌 + 中央扁平图标（独立绘制）
        draw_stage_playfield(g, now, s_draw);
        lap(1);
        lap(2);
    } else if (defense_active()) {
        // 布谷御环：环绕圆环的来音 + 圆弧盾牌 + 同心判定环带 + 中央图标（独立绘制）
        draw_defense_playfield(g, now, s_draw);
        lap(1);
        lap(2);
    } else if (brick_active()) {
        // 布谷接盘：盘子在判定线下方，音符按 x 坐标下落、长条可斜向横移
        draw_brick_playfield(g, now, s_draw);
        // 应用图标：始终在盘子正下方、图标上沿贴着盘子下沿（像图标举着盘子），随盘子一起横移；
        // 外接圆半径 = 识别按键半径，复用接到 / MISS 本体动画（不画外发光与连击光环、无倾斜）
        {
            const BrickGeom bg = brick_geom();
            AppIconFx fx = app_icon_fx(now, g_brick_s.hit_t0, g_brick_s.miss_t0, 0,
                                       0, false, g_L.k);
            fx.glow = false;
            const float pcx = brick_px(bg, g_brick_s.x);
            const float kk = std::max(0.4f, g_L.k);
            const float s_eff = (g_L.key_r * 0.70710678f) * (1.0f + 0.10f * fx.pulse) * fx.scale;
            const float icon_cy = bg.judge_y + bg.plate_h + s_eff;   // 上沿 = 盘子下沿
            // 蓝色拖尾：沿运动反方向拖出，长度 / 浓度随速度增加，按住 Shift 加速时更长更亮
            {
                const float v = g_brick_s.vx;
                const float spd = std::fabs(v);
                const float bf = std::max(0.0f, std::min(1.0f, g_brick_s.boost));
                if (spd > 24.0f) {
                    const float spd_n = std::min(1.0f, spd / (620.0f * std::max(0.6f, kk)));
                    // 长度由平滑速度决定（速度翻倍则渐近拉长约 2 倍），boost 只额外 +45%
                    const float len = std::min(185.0f * kk, spd * 0.13f * (1.0f + 0.45f * bf));
                    if (len > 2.0f) {
                        const float dir = (v > 0.0f) ? -1.0f : 1.0f;   // 拖尾朝运动反方向
                        const float x0 = pcx + fx.shake_x;
                        const float xa = dir < 0.0f ? x0 - len : x0;
                        const float th = s_eff * 2.0f * 0.94f;
                        auto trail_pass = [&](float w, float alpha) {
                            const float hy = w * 0.5f;
                            const float xl = xa;
                            const float r = std::max(1.0f, hy);
                            const Color c_tail = rgba(0, 150, 255, 0);
                            const Color c_head = rgba(110, 196, 255, (int)alpha);
                            const Color c1 = dir < 0.0f ? c_tail : c_head;   // 角度 0 = 从左到右
                            const Color c2 = dir < 0.0f ? c_head : c_tail;
                            const RectF box(xl, icon_cy - hy, std::max(1.0f, len), std::max(1.0f, w));
                            LinearGradientBrush br(box, c1, c2, 0.0f);
                            GraphicsPath p;
                            const float d = std::min(r * 2.0f, std::min(box.Width, box.Height));
                            p.AddArc(box.X, box.Y, d, d, 180.0f, 90.0f);
                            p.AddArc(box.GetRight() - d, box.Y, d, d, 270.0f, 90.0f);
                            p.AddArc(box.GetRight() - d, box.GetBottom() - d, d, d, 0.0f, 90.0f);
                            p.AddArc(box.X, box.GetBottom() - d, d, d, 90.0f, 90.0f);
                            p.CloseFigure();
                            g.FillPath(&br, &p);
                        };
                        // 外层宽淡蓝 + 内层窄亮蓝（加速时两层都更亮更宽）
                        trail_pass(th, (int)((60.0f + 70.0f * spd_n + 55.0f * bf) * spd_n));
                        trail_pass(th * (0.62f + 0.12f * bf), (int)((70.0f + 60.0f * spd_n + 70.0f * bf) * spd_n));
                    }
                }
            }
            draw_app_icon(g, pcx, icon_cy, g_L.key_r, kk, fx);
        }
        lap(1);
        lap(2);
    } else if (horiz) {
        // 布谷快跑：两键在左侧竖排，音符自右向左滑向键帽（x 越小越接近判定点）
        if (hg.card) {
            // 对齐后底板 = 7k 大小的整块底板（轨道带铺满底板左右沿、左对齐）：音符与长条
            // 都裁在轨道带内，从 7k 底板右缘进场（右侧整段宽度都是反应窗口）
            g.SetClip(RectF(hg.panel_l, hg.panel_t, hg.panel_r - hg.panel_l,
                            hg.panel_b - hg.panel_t));
        }
        const float hnr = hg.note_r;
        // 音符样式统一：布谷快跑（含对齐后的浮动面板）与 7k / NK 绝对同尺寸，
        // hq = 1，整套圆 / 长条参数与 7k / NK 完全相同。
        const float hq = hnr / std::max(1.0f, g_L.note_r);
        for (size_t i = 0; i < c.notes.size(); ++i) {
            if (g_app.judged[i]) continue;
            const Note& n = c.notes[i];
            const int   disp = note_display_lane(n);
            const int   colorIdx = display_color_index(disp);
            const float ky = hg.row_y[(disp & 1)];
            const FoldUnit* mu = merge_bar_unit(i);
            const double x_raw = (double)hg.key_x + (double)(n.at - s_draw) * hg.ppu;
            // 只给真正要按住的长音画尾巴；单音（按下即判定）画成圆点，不带小尾巴
            const double hold_len = is_long_note(n) ? (double)n.hold * hg.ppu : 0.0;
            const double x_tail = x_raw + hold_len;
            if (g_app.holding[i]) {
                if (x_tail > (double)hg.key_x + 1.0) {
                    // 长条：与 7k/NK 下落同款圆角条（尾端亮帽贴在外侧尾端）
                    draw_note_bar(g, hg.key_x, ky, (float)x_tail, ky, hnr, hq, colorIdx, true);
                    // 合并长条：只画尚未结算的单位（已吃掉 / 已 MISS 的小圆不再绘制），
                    // 跟着条从右向左滑到判定点（键帽处）逐个消掉；小圆颜色/数字用原始轨道。
                    if (mu) {
                        const int M = merge_unit_count(*mu);
                        const int next = g_app.merge_next[i];
                        if (next < M) {
                            const double rightEdge = std::min(x_tail, (double)hg.panel_r);
                            const size_t k0 = merge_unit_member_start(*mu, next < 1 ? 1 : next);
                            for (size_t k = k0; k < mu->ats.size(); ++k) {
                                const double xk =
                                    (double)hg.key_x + (double)(mu->ats[k] - s_draw) * hg.ppu;
                                if (xk < (double)hg.key_x || xk > rightEdge) continue;
                                const int dk = merge_member_view(*mu, k);
                                const int lk = merge_member_lane(*mu, k);
                                draw_merge_inner_note(g, (float)xk, hg.row_y[dk & 1], hnr, hg.k, lk,
                                                      g_app.f_note_s_h);
                            }
                        }
                    }
                }
                continue;
            }
            if (mu) {
                // 合并长条（未按住）：只绘制“尚未结算的单位 → 条尾”这一段（过去的部分裁掉）；
                // 已 MISS / 已过期单位的圆不再绘制；头部大圆仅在头部尚未结算时绘制（钉在键帽处直到过期）。
                const int M = merge_unit_count(*mu);
                const int next = g_app.merge_next[i];
                if (next >= M) continue;
                const double x_front_raw =
                    (double)hg.key_x + (double)(merge_unit_time(*mu, next) - s_draw) * hg.ppu;
                const double x_front = std::max(x_front_raw, (double)hg.key_x);
                if (x_front - hnr > (double)hg.panel_r) continue;
                if (x_tail - x_front > 2.0)
                    draw_note_bar(g, (float)x_front, ky, (float)x_tail, ky, hnr, hq, colorIdx, false);
                const size_t k0 = (next == 0) ? merge_unit_next_member(*mu, 0)
                                              : merge_unit_member_start(*mu, next);
                const double rightEdge =
                    std::min(std::max(x_tail, (double)hg.key_x), (double)hg.panel_r);
                for (size_t k = k0; k < mu->ats.size(); ++k) {
                    double xk = (double)hg.key_x + (double)(mu->ats[k] - s_draw) * hg.ppu;
                    xk = std::max(xk, (double)hg.key_x);   // 跨过判定点仍未过期的单位钉在键帽处
                    if (xk < x_front - 0.5 || xk > rightEdge) continue;
                    const int dk = merge_member_view(*mu, k);
                    const int lk = merge_member_lane(*mu, k);
                    draw_merge_inner_note(g, (float)xk, hg.row_y[dk & 1], hnr, hg.k, lk,
                                          g_app.f_note_s_h);
                }
                if (next == 0) {
                    const double xc = std::max(x_raw, (double)hg.key_x);
                    draw_note_circle(g, (float)xc, ky, hnr, hq, 0.0f, colorIdx, g_app.f_note_h,
                                     disp + 1, hg.k);
                }
                continue;
            }
            // 过了判定点的音头钉在键帽圆心（与纵向 yc 截在 cy0 对应），而不是滑到左边屏幕外
            const double xc = std::max(x_raw, (double)hg.key_x);
            if (xc - hnr > (double)hg.panel_r) continue;   // 音头还在面板右缘之外
            if (hold_len > 2.0 && x_tail - xc > 2.0)
                draw_note_bar(g, (float)xc, ky, (float)x_tail, ky, hnr, hq, colorIdx, false);
            // 音符圆：与 7k/NK 同款，按 hq 等比（描边 / 光晕 / 内芯 / 编号字号比例一致）
            draw_note_circle(g, (float)xc, ky, hnr, hq, 0.0f, colorIdx, g_app.f_note_h,
                             disp + 1, hg.k);
        }

        // 单个应用图标在上下两个键帽之间移动（不是每行各一个）：跟随键盘按下——
        // 按上键（F 轨）上移、按下键（J 轨）下移，180ms ease-out 滑动（先快后慢），途中轻微放大再回弹；
        // 特效与布谷传说中央图标同款
        // （命中脉冲 / MISS 红闪 + 水平抖动 / 长音呼吸 / 连击光环）。图标按外接圆定尺寸，
        // 外接圆半径 = 键帽半径，方图标完全落在键帽圆内。
        {
            AppIconFx fx;
            fx.glow = false;                  // 布谷快跑图标不画外发光 / 连击光环，只保留图标本体动画
            const int row = g_key_icon.row & 1;
            float icon_y = hg.row_y[row];
            {
                const double mage = (double)(now - g_key_icon.move_t0);
                if (g_key_icon.move_t0 > 0 && g_key_icon.from != row &&
                    mage >= 0.0 && mage < (double)kKeyIconMoveUs) {
                    const double u = mage / (double)kKeyIconMoveUs;
                    // 先快后慢：ease-out cubic（u=0 时速度为 3，u=1 时速度为 0，不是线性移动）
                    const double e = 1.0 - (1.0 - u) * (1.0 - u) * (1.0 - u);
                    const float y0 = hg.row_y[g_key_icon.from & 1];
                    icon_y = (float)((double)y0 + ((double)hg.row_y[row] - (double)y0) * e);
                    fx.scale = 1.0f + 0.10f * (float)std::sin(u * 3.14159265358979);
                    // 倾斜：上移（row < from）向左倾（负角 = 逆时针），下移向右倾（正角 = 顺时针），
                    // 中段最大、落位回正（与缩放同一条 sin(u·π) 包络）
                    const float dir = (row < (g_key_icon.from & 1)) ? -1.0f : 1.0f;
                    fx.tilt = dir * 14.0f * (float)std::sin(u * 3.14159265358979);
                }
            }
            {
                const double age = (double)(now - g_key_icon.pulse_t0);
                if (g_key_icon.pulse_t0 > 0 && age >= 0.0 && age < (double)kStagePulseUs)
                    fx.pulse = (float)(1.0 - age / (double)kStagePulseUs);
            }
            {
                // 按键轻响应：空按（没有音符命中）时也有一记短促的轻微缩放 + 微光，
                // 衰减先快后慢；命中脉冲更强，取较大者，不叠加放大
                const double age = (double)(now - g_key_icon.tap_t0);
                if (g_key_icon.tap_t0 > 0 && age >= 0.0 && age < (double)kKeyIconTapUs) {
                    const float u = (float)(1.0 - age / (double)kKeyIconTapUs);
                    const float damp = u * u;                      // 先快后慢衰减
                    fx.pulse = std::max(fx.pulse, 0.38f * damp);
                    fx.scale = std::max(fx.scale, 1.0f + 0.05f * u);
                }
            }
            double miss_age = -1.0;
            {
                const double age = (double)(now - g_key_icon.miss_t0);
                if (g_key_icon.miss_t0 > 0 && age >= 0.0 && age < (double)kStageMissUs) {
                    fx.miss = (float)(1.0 - age / (double)kStageMissUs);
                    miss_age = age;
                }
            }
            if (!g_holding_idx[row].empty())
                fx.breathe = 0.5f + 0.5f * (float)std::sin((double)now / 1000000.0 *
                                                           (2.0 * 3.14159265358979 / kStageBreathSec));
            {
                const int combo = g_app.finished ? g_app.max_combo : g_app.combo;
                if (combo >= kComboAuraStep)
                    fx.aura = std::min(1.0f, 0.35f + 0.65f * (float)(combo / 100));
                const double age = (double)(now - g_key_icon.aura_t0);
                if (g_key_icon.aura_t0 > 0 && age >= 0.0 && age < 450000.0)
                    fx.aura = std::max(fx.aura, (float)(1.0 - age / 450000.0));
            }
            if (miss_age >= 0.0 && miss_age < (double)kStageShakeUs) {
                const float damp = (float)(1.0 - miss_age / (double)kStageShakeUs);
                fx.shake_x = (float)std::sin((float)(miss_age / 1000.0) * 0.08f) * 6.0f * hg.k * damp;
            }
            draw_app_icon(g, hg.key_x, icon_y, hg.key_r, std::max(0.4f, hg.k), fx);
        }

        for (int l = 0; l < display_keys(); ++l) {
            if (!g_app.held[l]) continue;
            stroke_circle(g, hg.key_x, hg.row_y[(l & 1)], hg.key_r + 2.0f * hg.k,
                          2.5f * hg.k, lane_color(display_color_index(l), 120));
        }
        lap(1);

        for (auto& e : g_app.fx) {
            double age = (double)(now - e.t0) / 1000.0;
            if (age > 460.0) continue;
            if (g_app.finished) continue;
            double k = 1.0 - age / 460.0;
            const int ld = ((e.lane % 2) + 2) % 2;
            const float ky = hg.row_y[ld];
            if (e.grade != kMiss) {
                stroke_circle(g, hg.key_x, ky,
                              hg.key_r + 3.0f * hg.k +
                                  (float)((1.0 - k) * 7.0 * hg.k),
                              3.0f * hg.k,
                              Color((BYTE)(235 * k), kGradeColor[e.grade].GetR(),
                                    kGradeColor[e.grade].GetG(), kGradeColor[e.grade].GetB()));
            }
            const float tx = hg.key_x + hg.key_r + 12.0f * hg.k + (float)(age * 0.03);
            put_text(g, kGradeText[e.grade],
                     RectF(tx, ky - 12.0f * hg.k, 140.0f, 24.0f * hg.k), *g_app.f_grade_h,
                     Color((BYTE)(255 * k), kGradeColor[e.grade].GetR(),
                           kGradeColor[e.grade].GetG(), kGradeColor[e.grade].GetB()),
                     StringAlignmentNear, StringAlignmentCenter);
        }
        lap(2);
        if (hg.card) g.ResetClip();
    } else {
    for (size_t i = 0; i < c.notes.size(); ++i) {
        if (g_app.judged[i]) continue;
        const FoldUnit* mu = merge_bar_unit(i);
        if (g_app.holding[i]) {
            // 已按住：头部被判定吃掉，剩下一截在收缩；顶端一顶亮帽表示"还要按到这里"。
            const Note& n = c.notes[i];
            const int   disp = note_display_lane(n);
            const int   colorIdx = display_color_index(disp);
            const float cx = display_cx(disp);
            const double y_tail = (double)cy0 - (double)((n.at + n.hold) - s_draw) * ppu;
            if (y_tail < (double)cy0 - 1.0) {
                // 长条：与 7k/NK 下落同款圆角条（尾端 = 顶端亮帽）
                draw_note_bar(g, cx, (float)cy0, cx, (float)y_tail, nr, 1.0f, colorIdx, true);
                // 合并长条：只画尚未结算的原音符小圆（已吃掉 / 已 MISS 的不再绘制），
                // 按住期间随条下移、过判定线即被“吃掉”；小圆颜色/数字用原始轨道。
                if (mu) {
                    const int M = merge_unit_count(*mu);
                    const int next = g_app.merge_next[i];
                    if (next < M) {
                        const size_t k0 = merge_unit_member_start(*mu, next < 1 ? 1 : next);
                        for (size_t k = k0; k < mu->ats.size(); ++k) {
                            const double yk = (double)cy0 - (double)(mu->ats[k] - s_draw) * ppu;
                            if (yk < y_tail || yk > (double)cy0) continue;
                            if (yk < (double)g_L.top_y) continue;
                            const int lk = merge_member_lane(*mu, k);
                            draw_merge_inner_note(g, cx, (float)yk, nr, g_L.k, lk, g_app.f_note_s);
                        }
                    }
                }
            }
            continue;
        }
        const Note& n = c.notes[i];
        const int   disp = note_display_lane(n);
        const int   colorIdx = display_color_index(disp);
        const float  cx     = display_cx(disp);
        const double yc_raw = (double)cy0 - (double)(n.at - s_draw) * ppu;
        // 只给真正要按住的长音（hold > kLongHoldUs）画尾巴；单音按下即判定，只画圆点
        const double hgt    = is_long_note(n) ? (double)n.hold * ppu : 0.0;
        const double y_tail = yc_raw - hgt;
        const double yc     = std::min(yc_raw, (double)cy0);
        if (mu) {
            // 合并长条（未按住）：只绘制“尚未结算的单位 → 条尾”这一段（过去的部分裁掉）；
            // 已 MISS / 已过期的小圆不再绘制；头部大圆仅在头部尚未结算时绘制，钉在判定线直到过期。
            const int M = merge_unit_count(*mu);
            const int next = g_app.merge_next[i];
            if (next >= M) continue;
            const double y_front_raw =
                (double)cy0 - (double)(merge_unit_time(*mu, next) - s_draw) * ppu;
            const double y_front = std::min(y_front_raw, (double)cy0);
            if (y_front + nr < (double)g_L.top_y) continue;
            if (y_tail < (double)cy0 - 1.0 && y_front - y_tail > 2.0)
                draw_note_bar(g, cx, (float)y_front, cx, (float)y_tail, nr, 1.0f, colorIdx, false);
            const size_t k0 = (next == 0) ? merge_unit_next_member(*mu, 0)
                                          : merge_unit_member_start(*mu, next);
            const double y_lo = std::min(y_tail, (double)cy0);
            for (size_t k = k0; k < mu->ats.size(); ++k) {
                double yk = (double)cy0 - (double)(mu->ats[k] - s_draw) * ppu;
                yk = std::min(yk, (double)cy0);   // 跨过判定线仍未过期的单位钉在判定线上
                if (yk < y_lo - 0.5 || yk > y_front + 0.5) continue;
                if (yk < (double)g_L.top_y) continue;   // 还在进场顶端之上
                const int lk = merge_member_lane(*mu, k);
                draw_merge_inner_note(g, cx, (float)yk, nr, g_L.k, lk, g_app.f_note_s);
            }
            if (next == 0)
                draw_note_circle(g, cx, (float)yc, nr, 1.0f, 0.0f, colorIdx, g_app.f_note, disp + 1,
                                 g_L.k);
            continue;
        }
        if (yc + nr < (double)g_L.top_y) continue;
        if (y_tail - nr > (double)cy0) continue;

        if (hgt > 2.0 && yc - y_tail > 2.0)
            draw_note_bar(g, cx, (float)yc, cx, (float)y_tail, nr, 1.0f, colorIdx, false);

        // 对齐游戏后键帽是奶白的，音符环也是奶白的——加一层暗描边，
        // 让环在键面上仍然有边界（否则落到键上就"消失"了），统一由 draw_note_circle 处理。
        draw_note_circle(g, cx, (float)yc, nr, 1.0f, 0.0f, colorIdx, g_app.f_note, disp + 1,
                         g_L.k);
    }

    // 正在按住的轨道：键帽外圈常亮一圈（判定环是闪的，这个是"按着呢"的持续状态）
    for (int l = 0; l < display_keys(); ++l) {
        if (!g_app.held[l]) continue;
        stroke_circle(g, display_cx(l), cy0, g_L.key_r + 2.0f, 2.5f,
                      lane_color(display_color_index(l), 120));
    }
    lap(1);

    // 判定特效：键帽外圈亮一下 + 档位文字
    for (auto& e : g_app.fx) {
        double age = (double)(now - e.t0) / 1000.0;
        if (age > 460.0) continue;
        if (g_app.finished) continue;
        double k = 1.0 - age / 460.0;
        float  cx = display_cx(e.lane);
        if (e.grade != kMiss) {
            stroke_circle(g, cx, cy0, g_L.key_r + 3.0f + (float)((1.0 - k) * 7.0 * g_L.k), 3.0f,
                          Color((BYTE)(235 * k), kGradeColor[e.grade].GetR(),
                                kGradeColor[e.grade].GetG(), kGradeColor[e.grade].GetB()));
        }
        float ty = cy0 - g_L.key_r - 36.0f * g_L.k - (float)(age * 0.03);
        put_text(g, kGradeText[e.grade],
                 RectF(cx - g_L.spacing * 0.5f, ty, g_L.spacing, 18.0f * g_L.k), *g_app.f_grade,
                 Color((BYTE)(255 * k), kGradeColor[e.grade].GetR(), kGradeColor[e.grade].GetG(),
                       kGradeColor[e.grade].GetB()),
                 StringAlignmentCenter, StringAlignmentCenter);
    }
    lap(2);
    }

    // 起始等待 / 暂停 / 未对齐提示：独立于 HUD 显示，关掉 HUD 也能看到当前状态与按键
    if (!g_app.running && !g_app.finished && !g_app.demo) {
        const bool need_align = !g_L.aligned && g_align_gave_up;
        const std::wstring align_key = studio::key_label(g_keys.realign);
        const std::wstring manual_key = studio::key_label(g_keys.manual_align);
        const bool resume = g_app.played_us > 0.0;
        const std::wstring key = studio::key_label(g_keys.play_pause);
        const std::wstring restart_key = studio::key_label(g_keys.restart);
        const std::wstring exit_key = studio::key_label(g_keys.exit);
        std::wstring main, main2, sub;
        if (need_align) {
            main = L"未对齐游戏 · " + align_key + L" 重新对齐 · " + manual_key + L" 手动";
            sub = L"自动对齐已尝试 " + std::to_wstring(kAutoAlignRetryMax) +
                  L" 次未成功；请保证目标窗口在前台且无遮挡；也可手动对齐并保存";
        } else if (resume) {
            main = L"已暂停 · 按 " + key + L" 继续";
            main2 = L"按 " + restart_key + L" 重开 · 按 " + exit_key + L" 退出";
            sub = L"音符停在暂停处；再次按下继续游玩";
        } else {
            main = L"按 " + key + L" 开始";
            sub = g_L.aligned ? L"已对齐游戏，音符停在起点等待开始"
                              : L"音符停在起点等待开始";
        }
        const bool paused = resume && !need_align;
        const float card_h = paused ? 84.0f : 64.0f;
        float bw = need_align ? 540.0f : 392.0f;
        if (paused && g_app.f_title) {
            // 暂停卡片为两行操作提示：按实际文字宽度撑开卡片，改绑成长键名也不会溢出
            const std::wstring* lines[2] = {&main, &main2};
            for (int li = 0; li < 2; ++li) {
                RectF lay;
                if (g.MeasureString(lines[li]->c_str(), -1, g_app.f_title,
                                    RectF(0.0f, 0.0f, 2000.0f, 40.0f), &lay) == Ok)
                    bw = std::max(bw, lay.Width + 64.0f);
            }
        }
        if (horiz && hg.card) bw = std::max(160.0f, std::min(bw, (hg.panel_r - hg.panel_l) - 32.0f * hg.k));
        const float bx = (horiz && hg.card)
                             ? hg.panel_l + ((hg.panel_r - hg.panel_l) - bw) * 0.5f
                             : ((float)g_L.win_w - bw) * 0.5f;
        const float by = horiz
                             ? (hg.card ? hg.panel_t + ((hg.panel_b - hg.panel_t) - card_h) * 0.5f
                                        : ((float)g_L.win_h * 0.5f - card_h * 0.5f))
                             : ((g_L.top_y + cy0) * 0.5f - card_h * 0.5f);   // 放在轨道中段：不挡住停在顶端的起始音符
        fill_round(g, RectF(bx, by, bw, card_h), 16.0f, rgba(120, 8, 10, 24));
        if (paused) {
            put_text(g, main.c_str(), RectF(bx, by + 7.0f, bw, 22.0f), *g_app.f_title,
                     rgba(244, 248, 255, 250), StringAlignmentCenter, StringAlignmentCenter);
            put_text(g, main2.c_str(), RectF(bx, by + 29.0f, bw, 22.0f), *g_app.f_title,
                     rgba(244, 248, 255, 250), StringAlignmentCenter, StringAlignmentCenter);
            put_text(g, sub.c_str(), RectF(bx, by + 55.0f, bw, 18.0f), *g_app.f_tiny,
                     rgba(176, 196, 225, 235), StringAlignmentCenter, StringAlignmentCenter);
        } else {
            put_text(g, main.c_str(), RectF(bx, by + 9.0f, bw, 24.0f), *g_app.f_title,
                     need_align ? rgba(250, 255, 228, 142) : rgba(244, 248, 255, 250),
                     StringAlignmentCenter, StringAlignmentCenter);
            put_text(g, sub.c_str(), RectF(bx, by + 35.0f, bw, 18.0f), *g_app.f_tiny,
                     rgba(176, 196, 225, 235), StringAlignmentCenter, StringAlignmentCenter);
        }
    }

    // 连击（结算框盖住这一带，结束后就别再画了，否则会从框下沿露出来）
    if (g_app.combo >= 2 && !g_app.finished) {
        const float combo_y = (stage_active() || defense_active())
                                  ? (stage_geom().b - 112.0f * std::max(0.4f, g_L.k))
                                  : (horiz
                                  ? (hg.card ? std::max(6.0f, hg.panel_t - 92.0f)
                                             : (g_L.top_y + 22.0f))
                                  : (cy0 - 214.0f));
        const float combo_x = (horiz && hg.card) ? hg.panel_l : 0.0f;
        const float combo_w = (horiz && hg.card) ? (hg.panel_r - hg.panel_l)
                                                 : (float)g_L.win_w;
        wchar_t buf[32];
        swprintf(buf, 32, L"%d", g_app.combo);
        put_text(g, buf, RectF(combo_x, combo_y, combo_w, 52.0f), *g_app.f_combo,
                 rgba(250, 252, 255, 235), StringAlignmentCenter, StringAlignmentCenter);
        put_text(g, L"COMBO", RectF(combo_x, combo_y + 54.0f, combo_w, 16.0f), *g_app.f_tiny,
                 rgba(170, 180, 200, 200), StringAlignmentCenter);
    }

    // 性能数字
    if (g_app.hud) {
        wchar_t buf[128];
        swprintf(buf, 128, L"%d fps", g_app.fps);
        put_text(g, buf, RectF((float)g_L.win_w - 192.0f, 10.0f, 176.0f, 18.0f), *g_app.f_sub,
                 rgba(225, 232, 245, 255), StringAlignmentFar);
        swprintf(buf, 128, L"draw %.2f · ulw %.2f ms", g_app.draw_ms, g_app.ulw_ms);
        put_text(g, buf, RectF((float)g_L.win_w - 192.0f, 28.0f, 176.0f, 14.0f), *g_app.f_tiny,
                 rgba(160, 170, 190, 255), StringAlignmentFar);
        swprintf(buf, 128, L"P50 %.2f · P99 %.2f ms", g_app.p50, g_app.p99);
        put_text(g, buf, RectF((float)g_L.win_w - 192.0f, 43.0f, 176.0f, 14.0f), *g_app.f_tiny,
                 rgba(140, 150, 170, 255), StringAlignmentFar);
    }

    // 进度
    {
        i64 s = song_us(now);
        if (s < 0) s = 0;
        const i64 total = c.end_us();
        if (s > total) s = total;
        wchar_t buf[64];
        auto mmss = [](i64 us, wchar_t* out) {
            int ms = (int)((us % 1000000) / 1000);
            int sec = (int)(us / 1000000);
            swprintf(out, 16, L"%02d:%02d.%03d", sec / 60, sec % 60, ms);
        };
        wchar_t a[16], b[16];
        mmss(s, a);
        mmss(total, b);
        swprintf(buf, 64, L"%ls / %ls", a, b);
        put_text(g, buf, RectF((float)g_L.win_w - 192.0f, 60.0f, 176.0f, 14.0f), *g_app.f_tiny,
                 rgba(150, 160, 180, 255), StringAlignmentFar);
    }

    // 得分、当前难度与窗口、两路偏移
    if (g_app.hud) {
        wchar_t buf[200];
        swprintf(buf, 200, L"得分 %d · 难度 %ls ±%.0f/%.0f/%.0fms · 判定 %+.0f · 视觉 %+.0f",
                 g_app.score, jw().name, jw().perfect / 1000.0, jw().great / 1000.0,
                 jw().good / 1000.0, g_app.judge_ms, g_app.visual_ms);
        put_text(g, buf, RectF(16.0f, g_L.bottom_y + 3.0f, (float)g_L.win_w - 32.0f, 16.0f),
                 *g_app.f_tiny, rgba(200, 210, 225, 240));
    }
    lap(3);

    // 结算
    if (g_app.finished) {
        // 居中定宽卡片：窗口可能很大（贴游戏时等于整个客户区），
        // 用窗口宽减边距会拉成一条横幅。
        const float bw = std::min((float)g_L.win_w - 80.0f, 560.0f);
        const float bh = 200.0f;
        const float bx = ((float)g_L.win_w - bw) * 0.5f;
        const float by = (float)g_L.win_h * 0.5f - bh * 0.5f;
        fill_round(g, RectF(bx, by, bw, bh), 16.0f, rgba(246, 10, 12, 18));
        put_text(g, L"演奏结束", RectF(bx, by + 16.0f, bw, 30.0f), *g_app.f_title,
                 rgba(245, 248, 255, 255), StringAlignmentCenter);
        wchar_t buf[192];
        swprintf(buf, 192, L"PERFECT %d   GREAT %d   GOOD %d   MISS %d", g_app.count[kPerfect],
                 g_app.count[kGreat], g_app.count[kGood], g_app.count[kMiss]);
        put_text(g, buf, RectF(bx, by + 68.0f, bw, 20.0f), *g_app.f_sub,
                 rgba(210, 220, 238, 255), StringAlignmentCenter);
        swprintf(buf, 192, L"难度 %ls  ·  准确率 %.1f%%  ·  最大连击 %d  ·  得分 %d", jw().name,
                 accuracy(), g_app.max_combo, g_app.score);
        put_text(g, buf, RectF(bx, by + 96.0f, bw, 20.0f), *g_app.f_sub,
                 rgba(210, 220, 238, 255), StringAlignmentCenter);
        const std::wstring again = studio::key_label(g_keys.play_pause) + L" 再来一次";
        put_text(g, again.c_str(), RectF(bx, by + 150.0f, bw, 18.0f), *g_app.f_tiny,
                 rgba(160, 170, 188, 255), StringAlignmentCenter);
    }
    draw_manual_notice(g, now);
    lap(4);
    g_app.frames++;
}

// 静态层重烘：换谱 / 开关底板时调用
void bake_static() {
    i64 t0 = qpc_us();
    if (g_gfx_gpu) {
        gfx_begin_static();
        {
            Graphics g(GfxTarget::Static);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            g.SetTextRenderingHint(TextRenderingHintAntiAlias);
            g.SetPixelOffsetMode(PixelOffsetModeHalf);
            draw_static(g);
        }
        gfx_end_static();
    } else {
        g_app.sf.clear_bg();
        {
            Graphics g(g_app.sf.bg_dc);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            g.SetTextRenderingHint(TextRenderingHintAntiAlias);
            g.SetPixelOffsetMode(PixelOffsetModeHalf);
            draw_static(g);
        }
    }
    const double dt = (double)(qpc_us() - t0);
    if (g_app.bakes == 0) g_app.bake_us[0] = dt;
    g_app.bake_us[1] += dt;
    ++g_app.bakes;
    g_app.dirty_bg = false;
}

// ---------------------------------------------------------------- 手动对齐（兜底）

// 只改预览布局并重烘静态层（窗口尺寸不变，调参时走这条）
void apply_manual_preview(const ManualValues& v) {
    const bool r_changed = (v.key_r != g_L.key_r);
    GameGeom gg = g_manual_frame;
    gg.cx0     = v.cx0;
    gg.cy      = v.cy;
    gg.spacing = v.spacing;
    gg.key_r   = v.key_r;
    gg.ok      = true;
    apply_game_layout(gg);
    // 字号只随 key_r 缩放：拖动其它滑块（或键盘微调）不需要反复重建字体
    if (r_changed) build_fonts();
    g_app.dirty_bg = true;
}

// 把手动档写回 settings.ini [align]；其余设置/键位先读进来再原样写回，避免覆盖主界面改过的项
bool save_manual_alignment(const studio::ManualAlign& ma) {
    studio::SettingsState s;
    s.judge_mode         = g_judge_mode;
    s.note_speed         = g_note_speed;
    s.fps_limit          = g_fps_limit;
    s.visual_offset_ms   = (int)std::lround(g_app.visual_ms);
    s.judge_offset_ms    = (int)std::lround(g_app.judge_ms);
    s.show_judge_rect     = g_app.judge_rect;
    s.brick_mouse         = g_brick_mouse;
    s.defense_mouse       = g_defense_mouse;
    s.show_hud           = g_app.hud;
    s.show_panel         = g_app.panel;
    s.click_through      = g_click_through_pref;
    s.auto_calibrate     = g_app.want_align;
    studio::KeyBindings kb = g_keys;
    studio::ManualAlign old;
    const std::wstring path = studio::default_settings_path();
    studio::load_settings_ini(path, s, kb, old);
    return studio::save_settings_ini(path, s, kb, ma);
}

bool enter_manual_adjust() {
    if (g_manual_mode) return true;
    if (!g_overlay_hwnd) return false;
    GameGeom frame;
    if (!find_game(frame)) {
        if (g_log) {
            fprintf(g_log, "manual-align: no game window\n");
            fflush(g_log);
        }
        set_manual_notice(L"没找到游戏窗口，无法进入手动对齐");
        return false;
    }
    const i64 now = qpc_us();
    if (g_app.running) {
        pause_playing(now);
        if (g_log) {
            fprintf(g_log, "manual-align: paused song on enter\n");
            fflush(g_log);
        }
    }

    g_manual_prev_L = g_L;
    g_manual_prev_game = g_game;
    RECT wr{};
    GetWindowRect(g_overlay_hwnd, &wr);
    g_manual_prev_rect = wr;
    g_manual_prev_transparent = g_app.click_through;

    // 初始预览：已对齐用当前几何；否则有保存手动档就加载；都没有按客户区给一个近似初值
    ManualValues v{};
    if (g_L.aligned && g_L.win_w > 0 && g_L.win_h > 0) {
        const float s = (float)frame.h / (float)g_L.win_h;
        v.cx0 = (float)frame.w * 0.5f + (g_L.cx0 - (float)g_L.win_w * 0.5f) * s;
        v.cy = g_L.cy * s;
        v.spacing = g_L.spacing * s;
        v.key_r = g_L.key_r * s;
    } else if (studio::manual_align_valid(g_manual)) {
        const float s = (float)frame.h / (float)g_manual.client_h;
        v.cx0 = (float)frame.w * 0.5f + (g_manual.cx0 - (float)g_manual.client_w * 0.5f) * s;
        v.cy = g_manual.cy * s;
        v.spacing = g_manual.spacing * s;
        v.key_r = g_manual.key_r * s;
    } else {
        v.spacing = (float)frame.w / 11.27f;
        v.key_r = v.spacing * 0.378f;
        v.cy = (float)frame.h * 0.87f;
        v.cx0 = (float)frame.w * 0.5f - 3.0f * v.spacing;
    }
    v.key_r = std::max(4.0f, std::min(800.0f, v.key_r));
    v.spacing = std::max(8.0f, std::min(1600.0f, v.spacing));
    v.cx0 = std::max(0.0f, std::min((float)frame.w, v.cx0));
    v.cy = std::max(0.0f, std::min((float)frame.h, v.cy));

    HWND hwnd = g_app.sf.hwnd;
    // 原子重建为游戏客户区大小的表面：失败时旧表面与窗口位置保持不变，直接放弃进入
    if (!replace_surface(hwnd, frame.w, frame.h)) {
        if (g_log) {
            fprintf(g_log, "manual-align: enter failed (surface)\n");
            fflush(g_log);
        }
        set_manual_notice(L"进入手动对齐失败：无法重建绘制表面");
        return false;
    }
    SetWindowPos(hwnd, HWND_TOPMOST, frame.x, frame.y, frame.w, frame.h, SWP_NOACTIVATE);

    g_manual_frame = frame;
    g_manual_mode = true;
    lane_sound_stop_all();          // 进入手动对齐：任何按键音立刻停
    g_manual_sel = 0;
    g_manual_drag = -1;
    g_manual_save_err.clear();
    // 手动对齐面板要接收鼠标拖动滑块：暂关点击穿透，退出时再按原设置恢复
    set_overlay_click_through(false);
    apply_manual_preview(v);
    if (g_log) {
        if (g_log_verbose)
            fprintf(g_log,
                    "manual-align: enter frame=%dx%d@(%d,%d) cx0=%.1f cy=%.1f spacing=%.1f key_r=%.1f\n",
                    frame.w, frame.h, frame.x, frame.y, v.cx0, v.cy, v.spacing, v.key_r);
        else
            fprintf(g_log, "manual-align: enter\n");
        fflush(g_log);
    }
    return true;
}

// Esc：放弃本次调整，还原进入前的布局、窗口位置与点击穿透
void cancel_manual_adjust() {
    if (!g_manual_mode) return;
    if (g_manual_drag >= 0) {
        g_manual_drag = -1;
        ReleaseCapture();
    }
    const Layout prev_L = g_L;
    const GameGeom prev_game = g_game;
    g_L = g_manual_prev_L;
    g_game = g_manual_prev_game;
    const RECT wr = g_manual_prev_rect;
    const bool prev_trans = g_manual_prev_transparent;
    HWND hwnd = g_app.sf.hwnd;
    if (!replace_surface(hwnd, g_L.win_w, g_L.win_h)) {
        // 还原失败：保留手动调整期间的布局与表面，停留在手动模式（仍可按 Esc 重试）
        g_L = prev_L;
        g_game = prev_game;
        if (g_log) {
            fprintf(g_log, "manual-align: cancel failed (surface)\n");
            fflush(g_log);
        }
        set_manual_notice(L"放弃失败：无法重建绘制表面，请重试 Esc 或 Enter 保存");
        return;
    }
    g_manual_mode = false;
    lane_sound_stop_all();
    SetWindowPos(hwnd, HWND_TOPMOST, wr.left, wr.top, g_L.win_w, g_L.win_h, SWP_NOACTIVATE);
    build_fonts();
    set_overlay_click_through(prev_trans);
    focus_overlay_if_standalone();   // 回到未对齐独立演奏：重新取得键盘焦点
    g_app.dirty_bg = true;
    if (g_log) {
        fprintf(g_log, "manual-align: cancelled\n");
        fflush(g_log);
    }
    set_manual_notice(L"已放弃手动对齐");
}

// Enter：保存到 settings.ini [align]，之后启动识别失败会直接沿用它兜底
void commit_manual_adjust() {
    if (!g_manual_mode) return;
    if (g_manual_drag >= 0) {
        g_manual_drag = -1;
        ReleaseCapture();
    }
    studio::ManualAlign ma;
    ma.valid = true;
    ma.client_w = g_manual_frame.w;
    ma.client_h = g_manual_frame.h;
    ma.cx0 = g_L.cx0;
    ma.cy = g_L.cy;
    ma.spacing = g_L.spacing;
    ma.key_r = g_L.key_r;
    if (!studio::manual_align_valid(ma)) {
        g_manual_save_err = L"数值超出允许范围，无法保存";
        return;
    }
    if (!save_manual_alignment(ma)) {
        g_manual_save_err = L"保存失败：无法写入 settings.ini（可重试 Enter 或 Esc 放弃）";
        if (g_log) {
            if (g_log_verbose)
                fprintf(g_log, "manual-align: save failed cx0=%.1f cy=%.1f spacing=%.1f key_r=%.1f\n",
                        ma.cx0, ma.cy, ma.spacing, ma.key_r);
            else
                fprintf(g_log, "manual-align: save failed\n");
            fflush(g_log);
        }
        return;
    }
    g_manual = ma;
    g_aligned_by_manual = true;
    g_align_retry_n = 0;
    g_align_gave_up = false;
    g_manual_mode = false;
    lane_sound_stop_all();          // 已贴合游戏（手动档）：叠加层静音
    g_game = g_manual_frame;
    g_L.aligned = true;
    g_L.glyphs = false;
    set_overlay_click_through(g_click_through_pref);
    g_app.dirty_bg = true;
    g_manual_save_err.clear();
    set_manual_notice(L"手动对齐已保存到 settings.ini");
    if (g_log) {
        if (g_log_verbose)
            fprintf(g_log,
                    "manual-align: saved cx0=%.1f cy=%.1f spacing=%.1f key_r=%.1f client=%dx%d\n",
                    ma.cx0, ma.cy, ma.spacing, ma.key_r, ma.client_w, ma.client_h);
        else
            fprintf(g_log, "manual-align: saved\n");
        fflush(g_log);
    }
}

// 手动模式按键：↑↓ 选项，←→ 微调（Shift 粗调），Enter 保存，Esc 放弃
void handle_manual_key(int vk) {
    if (vk == VK_ESCAPE) {
        cancel_manual_adjust();
        return;
    }
    if (vk == VK_RETURN) {
        commit_manual_adjust();
        return;
    }
    if (vk == VK_UP) {
        g_manual_sel = (g_manual_sel + 3) % 4;
        return;
    }
    if (vk == VK_DOWN) {
        g_manual_sel = (g_manual_sel + 1) % 4;
        return;
    }
    if (vk != VK_LEFT && vk != VK_RIGHT) return;
    const float dir = (vk == VK_RIGHT) ? 1.0f : -1.0f;
    const bool coarse = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    ManualValues v{g_L.cx0, g_L.cy, g_L.spacing, g_L.key_r};
    const ManualRowSpec& spec = manual_row_spec(g_manual_sel);
    const float next = spec.get(v) + dir * (coarse ? spec.stepCoarse : spec.stepFine);
    spec.set(v, std::max(spec.lo, std::min(manual_row_hi(spec), next)));
    if (v.cx0 == g_L.cx0 && v.cy == g_L.cy && v.spacing == g_L.spacing && v.key_r == g_L.key_r)
        return;
    apply_manual_preview(v);
}

// ---- 手动对齐滑块：命中判定与拖动 ----
int manual_row_at(int x, int y) {
    const float px = 24.0f;
    const float pw = manual_panel_w();
    if ((float)x < px + 14.0f || (float)x > px + pw - 14.0f) return -1;
    for (int i = 0; i < 4; ++i) {
        const ManualRowGeom rg = manual_row_geom(i);
        if ((float)y >= rg.ty && (float)y <= rg.ty + 32.0f) return i;
    }
    return -1;
}

bool manual_slider_hover(int x, int y) {
    const int row = manual_row_at(x, y);
    if (row < 0) return false;
    const ManualRowGeom rg = manual_row_geom(row);
    return (float)x >= rg.trackL - 12.0f && (float)x <= rg.trackR + 12.0f;
}

void manual_apply_row_value(int row, float v) {
    ManualValues mv{g_L.cx0, g_L.cy, g_L.spacing, g_L.key_r};
    const ManualRowSpec& spec = manual_row_spec(row);
    spec.set(mv, std::max(spec.lo, std::min(manual_row_hi(spec), v)));
    // 统一取到 0.1 px，避免浮点噪声让显示值抖动
    mv.key_r   = std::round(mv.key_r * 10.0f) / 10.0f;
    mv.cx0     = std::round(mv.cx0 * 10.0f) / 10.0f;
    mv.cy      = std::round(mv.cy * 10.0f) / 10.0f;
    mv.spacing = std::round(mv.spacing * 10.0f) / 10.0f;
    if (mv.cx0 == g_L.cx0 && mv.cy == g_L.cy && mv.spacing == g_L.spacing && mv.key_r == g_L.key_r)
        return;
    apply_manual_preview(mv);
}

void manual_drag_to_x(int x) {
    if (g_manual_drag < 0 || g_manual_drag > 3) return;
    const ManualRowGeom rg = manual_row_geom(g_manual_drag);
    const float w = rg.trackR - rg.trackL;
    if (w <= 0.0f) return;
    const float frac = ((float)x - rg.trackL) / w;
    manual_apply_row_value(g_manual_drag, manual_row_value(g_manual_drag, frac));
}

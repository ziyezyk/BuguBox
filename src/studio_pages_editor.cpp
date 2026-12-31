// studio_pages_editor.cpp —— 谱面编辑页绘制（记录面板 / 事件表 / 轨道预览 / 信息卡）
// 由 studio_pages_common.h 提供共享绘制工具；页面入口声明见 studio_ui_internal.h。
#include "studio_pages_common.h"
#include "key_fold.h"
#include "score.h"
#include "auto_play_notice.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <functional>
#include <unordered_map>

using namespace Gdiplus;

namespace studio {
namespace ui {

// ---------------------------------------------------------------- 谱面编辑
// 按键记录中：事件表换成实时状态面板（首次按键才起表，记录真实按下/松开时刻）
void draw_recording_panel(Ctx& c, const RectF& card) {
    Graphics& g = c.g;
    const float ix = card.X + 22.0f;
    const float iw = card.Width - 44.0f;
    const bool blink = ((int)(c.now_ms / 600.0) % 2) == 0;

    const RectF banner(ix, card.Y + 18.0f, iw, 54.0f);
    round_fill(g, banner, 12.0f, pal::dangerSoft);
    round_stroke(g, banner, 12.0f, pal::danger, 1.0f);
    if (blink) fill_circle(g, banner.X + 26.0f, banner.Y + 27.0f, 9.0f, pal::danger);
    draw_text(g, c.family, L"按键记录中", RectF(banner.X + 46.0f, banner.Y + 8.0f, 170.0f, 22.0f),
              16.0f, 700, pal::danger, 0);
    draw_text(g, c.family,
              c.m.record_notes == 0 && c.m.record_held == 0
                  ? L"等待第一次按键…（此时刻记为 0 ms）"
                  : L"1–7 或 A S D F J K L 按键 · 松开记时长 · 间隔按真实时间",
              RectF(banner.X + 46.0f, banner.Y + 30.0f, iw - 70.0f, 18.0f),
              11.0f, 400, pal::inkSecond, 0, true);

    const RectF stats(ix, card.Y + 88.0f, iw, 96.0f);
    round_fill(g, stats, 12.0f, pal::softBg);
    const float cw = iw / 3.0f;
    int held_count = 0;
    for (int lane = 0; lane < 7; ++lane)
        if (c.m.record_held & (1 << lane)) ++held_count;
    const std::wstring vals[3] = {
        clock_tenths_us((int64_t)c.m.record_elapsed_ms * 1000),
        std::to_wstring(c.m.record_notes),
        std::to_wstring(held_count),
    };
    const wchar_t* labs[3] = {L"已录时长", L"完成音符", L"正按住"};
    for (int i = 0; i < 3; ++i) {
        const float x = stats.X + cw * i;
        if (i) {
            Pen pen(pal::border, 1.0f);
            g.DrawLine(&pen, x, stats.Y + 20.0f, x, stats.GetBottom() - 20.0f);
        }
        draw_text(g, c.family, labs[i], RectF(x + 12.0f, stats.Y + 12.0f, cw - 20.0f, 16.0f),
                  10.5f, 400, pal::inkDim, 0);
        draw_text(g, c.family, vals[i], RectF(x + 12.0f, stats.Y + 34.0f, cw - 20.0f, 34.0f),
                  22.0f, 600, pal::ink, 0, true);
    }

    draw_text(g, c.family, L"当前按住的轨道", RectF(ix, stats.GetBottom() + 22.0f, iw, 20.0f),
              11.0f, 600, pal::inkSecond, 0);
    float lx = ix;
    for (int lane = 0; lane < 7; ++lane) {
        const std::wstring label = std::to_wstring(lane + 1) + L" · " + lane_key_w(lane);
        const float pw = pill_w(g, c.family, label, 11.0f, 600) + 14.0f;
        if (lx + pw > ix + iw) break;
        const bool down = (c.m.record_held & (1 << lane)) != 0;
        const Color lc = pal::lane[lane];
        draw_pill(g, c.family, RectF(lx, stats.GetBottom() + 48.0f, pw, 28.0f), label,
                  down ? lc : mixc(lc, pal::white, 0.86f),
                  down ? pal::white : mixc(lc, pal::ink, 0.62f), 11.0f, 600);
        lx += pw + 8.0f;
    }
    draw_text(g, c.family,
              L"结束记录会把这次录制插入到选中音符之后（可 Ctrl+Z 撤销）；重叠按住会截到下一音前，保证可保存。",
              RectF(ix, card.GetBottom() - 58.0f, iw, 36.0f), 11.0f, 400, pal::inkDim, 0, true);
}

void draw_editor_table(Ctx& c, const RectF& card) {
    Graphics& g = c.g;
    round_fill(g, card, 14.0f, pal::card);
    round_stroke(g, card, 14.0f, pal::border, 1.0f);
    if (c.m.recording) {
        draw_recording_panel(c, card);
        return;
    }
    const float ix = card.X + 18.0f;
    const float iw = card.Width - 36.0f;
    draw_text(g, c.family, L"事件表", RectF(ix, card.Y + 14.0f, 160.0f, 24.0f), 14.0f, 600,
              pal::ink, 0);

    const xg::Chart& ch = c.m.editor_chart();
    const bool loaded = c.m.editor_loaded();
    const int noteTotal = loaded ? (int)ch.notes.size() : 0;
    static const std::vector<StudioModel::EditorViewRow> kNoRows;
    const std::vector<StudioModel::EditorViewRow>& vrows =
        loaded ? c.m.editor_view_rows() : kNoRows;
    const int total = (int)vrows.size();
    const std::wstring meta = loaded
        ? (L"事件模型 · 共 " + std::to_wstring(noteTotal) + L" 个音符" +
           (total != noteTotal ? L" · " + std::to_wstring(total) + L" 行" : std::wstring()))
        : L"事件模型 · 未打开谱面";
    draw_text(g, c.family, meta, RectF(card.GetRight() - 230.0f, card.Y + 14.0f, 212.0f, 24.0f),
              11.0f, 400, pal::inkDim, 2, true);

    const bool folded = c.m.editor_is_folded();
    const bool brick = c.m.editor_is_xmode();
    const bool stageEdit = c.m.editor_is_stage();
    const bool canMulti = folded && !stageEdit;   // 仅普通折叠谱支持右侧多选与合并长按（舞台谱不支持合并）
    if (!loaded || total == 0) {
        draw_text(g, c.family, loaded ? L"还没有音符" : L"未打开谱面",
                  RectF(card.X, card.Y + card.Height * 0.42f, card.Width, 24.0f), 14.0f, 600,
                  pal::inkSecond, 1);
        draw_text(g, c.family,
                  folded ? (stageEdit
                                ? L"布谷传说谱不增删音符；节奏 / 原始音级锁定，仅来向（左 / 上 / 右）可改"
                                : L"折叠谱不增删音符；先「还原普通谱」或在 7 键谱面录入后再折叠")
                  : (brick ? L"布谷接盘谱不增删音符；节奏 / 音级 / 时值锁定，仅横向坐标 x 可在表格中调整"
                           : L"按 1–7 或 A S D F J K L 在选中位置之后插入音符（1 / A = do … 7 / L = ti）"),
                  RectF(card.X + 20.0f, card.Y + card.Height * 0.42f + 28.0f, card.Width - 40.0f,
                        20.0f), 11.5f, 400, pal::inkDim, 1, true);
        return;
    }

    // 表头：布谷接盘谱为 6 列（# / 键位 / 起始 / 按下 / x头 / x尾），时值列只读，x 列可编辑；
    // 其余谱面保持 5 列（间隔列折叠谱可多选）。
    const float headY = card.Y + 50.0f;
    round_fill(g, RectF(ix, headY, iw, 30.0f), 8.0f, pal::tableHead);
    std::wstring heads[6] = {
        L"#", L"键位", L"起始 ms", L"按下 ms",
        canMulti ? std::wstring(L"间隔 ms（点此多选）") : std::wstring(L"间隔 ms"), L""};
    if (brick) {
        heads[4] = L"x头";
        heads[5] = L"x尾（长条）";
    }
    const int ncols = brick ? 6 : 5;

    // 时间值输入框固定按 8 个数字的宽度（绘制与点击判定共用，不随窗口 / 列宽拉伸）
    const float editBoxW8 = text_w(g, c.family, L"00000000", 12.0f, 600) + 18.0f;
    const float editBoxW4 = text_w(g, c.family, L"0000", 12.0f, 600) + 18.0f;

    // 自适应列宽：窗口够宽时保持原固定列位；变窄时按优先级腾出空间：
    //   1) 先压缩列间距（大间距先压，下限 8px / 6px）；
    //   2) 折叠谱再压缩「按下 ms」列，其次「起始 ms」列（只读列，下限为 6 位数字宽度）；
    //   3) 仍不足时压缩「键位」列；「间隔 ms（点此多选）」与多选框始终完整留在卡片内。
    const float preW = text_w(g, c.family, L"间隔 ms", 11.0f, 600);
    const float tailW = canMulti ? text_w(g, c.family, L"（点此多选）", 11.0f, 600) : 0.0f;
    const float numMin = std::max(text_w(g, c.family, L"000000", 12.0f, 500),
                                  text_w(g, c.family, L"按下 ms", 11.0f, 600)) + 6.0f;
    const float keyMin = 58.0f + 6.0f +
                         (folded ? text_w(g, c.family, L"原7", 10.0f, 500)
                                 : std::max(text_w(g, c.family, L"A", 11.5f, 600),
                                            text_w(g, c.family, L"F#", 11.5f, 600))) + 6.0f;
    const int last = ncols - 1;
    float colW[6] = {0}, minW[6] = {0}, gaps[6] = {0}, gapMin[6] = {0};
    int order[6] = {3, 2, 1, 4, 5, 0};   // 列压缩优先级：按下 → 起始 → 键位（末列自动伸缩不参与）
    if (brick) {
        colW[0] = minW[0] = 28.0f;
        colW[1] = 88.0f;   minW[1] = keyMin;
        colW[2] = 70.0f;   minW[2] = numMin;
        colW[3] = 70.0f;   minW[3] = numMin;
        colW[4] = std::max(70.0f, editBoxW4 + 10.0f); minW[4] = editBoxW4 + 8.0f;
        minW[5] = editBoxW4 + 8.0f;
        const float gn[5] = {4.0f, 36.0f, 24.0f, 14.0f, 14.0f};
        const float gm[5] = {4.0f, 8.0f, 8.0f, 8.0f, 8.0f};
        for (int i = 0; i < 5; ++i) { gaps[i] = gn[i]; gapMin[i] = gm[i]; }
    } else {
        colW[0] = minW[0] = 28.0f;
        colW[1] = 90.0f;   minW[1] = keyMin;
        colW[2] = 78.0f;   minW[2] = folded ? numMin : std::max(numMin, editBoxW8);
        colW[3] = 78.0f;   minW[3] = folded ? numMin : std::max(numMin, editBoxW8);
        minW[4] = preW + tailW + 6.0f;
        const float gn[4] = {4.0f, 44.0f, 26.0f, 8.0f};
        const float gm[4] = {4.0f, 8.0f, 8.0f, 6.0f};
        for (int i = 0; i < 4; ++i) { gaps[i] = gn[i]; gapMin[i] = gm[i]; }
    }
    colW[last] = minW[last];
    const float padL = 12.0f, padR = 4.0f;
    auto layoutTotal = [&]() {
        float s = padL + padR + colW[last];
        for (int i = 0; i < last; ++i) s += colW[i] + gaps[i];
        return s;
    };
    // 1) 先压缩列间距（每次压可压缩量最大的间距）
    while (layoutTotal() > iw) {
        int best = -1;
        float bestRoom = 0.0f;
        for (int i = 0; i < last; ++i) {
            const float room = gaps[i] - gapMin[i];
            if (room > bestRoom) { bestRoom = room; best = i; }
        }
        if (best < 0) break;
        gaps[best] -= std::min(bestRoom, layoutTotal() - iw);
    }
    // 2) 再按优先级压缩列宽（折叠谱：按下 → 起始 → 键位）
    for (int k = 0; k < ncols && layoutTotal() > iw; ++k) {
        const int i = order[k];
        if (i == last) continue;
        const float room = colW[i] - minW[i];
        if (room <= 0.0f) continue;
        colW[i] -= std::min(room, layoutTotal() - iw);
    }
    // 3) 余量全部给末列（间隔 ms / x尾 自适应）
    colW[last] += std::max(0.0f, iw - layoutTotal());
    float colX[6] = {0};
    colX[0] = ix + padL;
    for (int i = 1; i < ncols; ++i) colX[i] = colX[i - 1] + colW[i - 1] + gaps[i - 1];
    for (int i = 0; i < ncols; ++i) {
        const float w = (i + 1 < ncols ? colW[i] + gaps[i] - 6.0f : colW[i]);
        draw_text(g, c.family, heads[i], RectF(colX[i], headY, std::max(10.0f, w), 30.0f), 11.0f,
                  600, pal::inkDim, 0, i == ncols - 1);
    }

    const float rowStart = headY + 36.0f;
    const float rowH = 32.0f;
    // 多选框列（仅折叠谱）：固定在「（点此多选）」表头正下方（由固定字号文本宽度推算，不随卡片宽度/界面缩放漂移）
    const float cbS = 20.0f;
    float multiCbX = 0.0f;
    if (canMulti) multiCbX = colX[4] + preW + (tailW - cbS) * 0.5f - 2.0f;
    // 布谷接盘 x 头 / x 尾单元格几何：绘制与命中注册共用（w: 0 = x头，1 = x尾）
    struct XCellGeom {
        RectF box;     // 单元格矩形（点击区 / 编辑高亮框）
        float textX;   // 数值文本左缘
        float textW;   // 数值文本宽度
    };
    auto x_cell = [&](int w, float rowY) -> XCellGeom {
        const float cx = colX[4 + w] - 6.0f;
        const float cw2 = (w == 0 ? colX[5] - 6.0f : ix + iw) - cx - 2.0f;
        XCellGeom cell;
        cell.box = RectF(cx, rowY + 4.0f, std::min(cw2, editBoxW4), rowH - 8.0f);
        cell.textX = cx + 6.0f;
        cell.textW = std::max(10.0f, cw2 - 8.0f);
        return cell;
    };
    const int maxRows = std::max(1, (int)((card.GetBottom() - 14.0f - rowStart) / rowH));
    const int selRow = std::max(0, std::min(total - 1, c.m.editor_row));
    int first = std::max(0, c.m.editor_scroll);
    if (first > total - 1) first = std::max(0, total - 1);

    for (int r = 0; r < maxRows; ++r) {
        const int i = first + r;
        if (i >= total) break;
        const StudioModel::EditorViewRow& vr = vrows[(size_t)i];
        const RectF rr(ix, rowStart + r * rowH, iw, rowH);
        const std::wstring rid = ids::kEditorRowPrefix + std::to_wstring(i);
        const std::wstring multiId =
            canMulti ? (ids::kEditorMultiPrefix + std::to_wstring(i)) : std::wstring();
        const bool selected = c.m.editor_is_selected(i);
        const bool active = (i == selRow);
        const bool hov = hovered(c, rid);
        if (selected) {
            round_fill(g, rr, 8.0f, pal::accentSoft);
            round_fill(g, RectF(rr.X, rr.Y + 7.0f, 3.0f, 18.0f), 1.5f, pal::accent);
        } else if (hov) {
            round_fill(g, rr, 8.0f, pal::rowHover);
        }
        // 选择框（当前行）独立于多选选中集合：折叠谱下两者可以不在同一行。
        if (active) round_stroke(g, rr, 8.0f, pal::accent, 1.0f);

        const Color ink = active ? pal::ink : pal::inkSecond;
        draw_text(g, c.family, std::to_wstring(i + 1), RectF(colX[0], rr.Y, 28.0f, rowH),
                  11.5f, 500, pal::inkDim, 0);

        // 键位胶囊：折叠谱点击循环改显示轨（合并行整组），普通谱点击循环改键位。
        // 折叠谱点击「间隔 ms」列及其右侧区域切换多选，点其余区域移动选择框并清空多选；合并行显示「合N」。
        const int lane = std::max(0, std::min(6, vr.lane));   // 原始音级
        const int viewLane = folded ? std::max(0, std::min(6, vr.view)) : lane;
        const std::wstring keyLabel = folded
            ? (stageEdit
                   ? (viewLane <= 0 ? std::wstring(L"左")
                                    : (viewLane == 1 ? std::wstring(L"上") : std::wstring(L"右")))
                   : (vr.group >= 0 ? (L"合" + std::to_wstring(viewLane + 1))
                                    : (L"轨 " + std::to_wstring(viewLane + 1))))
            : (std::to_wstring(lane + 1) + L"  " + lane_solfege_w(lane));
        const RectF kp(colX[1], rr.Y + 5.0f, 58.0f, 22.0f);
        const std::wstring pillId =
            brick ? std::wstring()
                  : (folded ? (ids::kEditorViewPrefix + std::to_wstring(i))
                            : (ids::kEditorLanePrefix + std::to_wstring(i)));
        const bool pillHov = !pillId.empty() && hovered(c, pillId);
        const Color lc = folded ? (stageEdit ? pal::lane[std::max(0, std::min(2, viewLane))]
                                             : pal::lane[xg::fold_view_color(viewLane, c.m.editor_fold_keys())])
                                : pal::lane[lane];   // 折叠谱按显示轨（对应按键色）统一着色
        draw_pill(g, c.family, kp, keyLabel, mixc(lc, pal::white, 0.15f),
                  mixc(lc, pal::ink, 0.72f), 11.0f, 600);
        if (pillHov) round_stroke(g, kp, 11.0f, pal::accent, 1.6f);
        else if (folded && selected) round_stroke(g, kp, 11.0f, pal::accent, 1.2f);
        if (folded) {
            draw_text(g, c.family, L"原" + std::to_wstring(lane + 1),
                      RectF(kp.GetRight() + 6.0f, rr.Y, 32.0f, rowH), 10.0f, 500, pal::inkDim, 0);
        } else {
            draw_text(g, c.family, lane_key_w(lane), RectF(kp.GetRight() + 8.0f, rr.Y, 36.0f, rowH),
                      11.5f, 600, pal::inkDim, 0);
        }

        // 起始 / 按下 / 间隔：按显示行计（合并行按下=末音结束−首音起始）
        const RectF cells[3] = {
            RectF(colX[2] - 6.0f, rr.Y + 4.0f, colX[3] - colX[2], rowH - 8.0f),
            RectF(colX[3] - 6.0f, rr.Y + 4.0f, colX[4] - colX[3], rowH - 8.0f),
            RectF(colX[4] - 6.0f, rr.Y + 4.0f, ix + iw - colX[4] + 4.0f, rowH - 8.0f),
        };
        const RectF texts[3] = {
            RectF(colX[2], rr.Y, colX[3] - colX[2] - 6.0f, rowH),
            RectF(colX[3], rr.Y, colX[4] - colX[3] - 6.0f, rowH),
            RectF(colX[4], rr.Y, ix + iw - colX[4] - 4.0f, rowH),
        };
        const int64_t gap = (brick || i + 1 >= total)
                                ? -1
                                : (vrows[(size_t)i + 1].at - vrows[(size_t)i].end);
        std::wstring vals[3] = {ms_text_us(vrows[(size_t)i].at), ms_text_us(vrows[(size_t)i].hold),
                                gap == -1 ? std::wstring(L"—") : ms_text_us(gap)};
        if (!brick && gap != -1 && gap < 0) vals[2] = L"重叠";
        const bool editing = c.m.editor_edit_active && active && vrows[(size_t)i].group < 0;
        const int editField = editing ? c.m.editor_field : -1;
        if (editing && editField < 3) vals[editField] = c.m.editor_edit_buf;

        for (int f = 0; f < (brick ? 2 : 3); ++f) {
            // 仅明确点中数值格进入行内输入时才显示输入框；点行其它区域只选中事件
            if (editing && editField == f && !(f == 2 && gap == -1)) {
                const RectF box(cells[f].X, cells[f].Y, std::min(cells[f].Width, editBoxW8),
                                cells[f].Height);
                round_fill(g, box, 6.0f, pal::white);
                round_stroke(g, box, 6.0f, pal::accent, 1.4f);
            }
            const Color col = (f == 2 && gap != -1 && gap < 0) ? pal::danger : ink;
            draw_text(g, c.family, vals[f], texts[f], 12.0f, f == editField ? 600 : 500,
                      col, 0);
            if (f == editField && ((int)(c.now_ms / 530.0) % 2 == 0)) {
                const float cx = texts[f].X + text_w(g, c.family, vals[f], 12.0f, 600) + 2.0f;
                Pen pen(pal::accent, 1.5f);
                g.DrawLine(&pen, cx, rr.Y + 8.0f, cx, rr.GetBottom() - 8.0f);
            }
        }

        // 布谷接盘：x头 / x尾（长条显示两列，短音只有 x头）；点格进入行内输入
        if (brick) {
            const bool longNote = vr.hold > xg::kLongHoldUs;
            const int xv[2] = {vr.x_head, vr.x_tail};
            for (int w = 0; w < (longNote ? 2 : 1); ++w) {
                const XCellGeom cell = x_cell(w, rr.Y);
                const bool xediting = editing && editField == 3 + w;
                std::wstring txt = std::to_wstring(xv[w] < 0 ? 0 : xv[w]);
                if (xediting) txt = c.m.editor_edit_buf;
                if (xediting) {
                    round_fill(g, cell.box, 6.0f, pal::white);
                    round_stroke(g, cell.box, 6.0f, pal::accent, 1.4f);
                }
                draw_text(g, c.family, txt,
                          RectF(cell.textX, rr.Y, cell.textW, rowH), 12.0f,
                          xediting ? 600 : 500, xediting ? pal::ink : ink, 0);
                if (xediting && ((int)(c.now_ms / 530.0) % 2 == 0)) {
                    const float ccx = cell.textX + text_w(g, c.family, txt, 12.0f, 600) + 2.0f;
                    Pen pen(pal::accent, 1.5f);
                    g.DrawLine(&pen, ccx, rr.Y + 8.0f, ccx, rr.GetBottom() - 8.0f);
                }
            }
        }

        // 折叠谱：右侧多选框（选中 = 蓝底白勾；未选 = 白底浅蓝描边；悬停高亮）
        if (canMulti) {
            const RectF cb(multiCbX, rr.Y + (rowH - cbS) * 0.5f, cbS, cbS);
            const bool multiHov = hovered(c, multiId);
            if (selected) {
                round_fill(g, cb, 5.0f, multiHov ? pal::accentHover : pal::accent);
                draw_icon(g, Icon::Check, cb, pal::white, 2.4f);
            } else {
                round_fill(g, cb, 5.0f, multiHov ? pal::accentSoft : pal::white);
                round_stroke(g, cb, 5.0f, multiHov ? pal::accent : pal::accentSoftB, 1.6f);
            }
        }

        c.hits.push_back({rid, rr});   // 整行：普通谱单选该行；折叠谱移动选择框并清空多选
        // 命中后进先出：数值格 / 多选区与键位胶囊优先于整行。
        // 布谷接盘：起始 / 按下只读不注册命中；仅 x头（所有行）与 x尾（长条）可点格输入。
        // 折叠谱的时值列只读供参考，不注册数值格命中；仅「间隔 ms」列及右侧区域
        // 切换多选，点其余区域（序号 / 键位 / 起始 / 按下）移动选择框并清空多选。
        if (brick) {
            const bool longNote = vr.hold > xg::kLongHoldUs;
            for (int w = 0; w < (longNote ? 2 : 1); ++w) {
                const XCellGeom cell = x_cell(w, rr.Y);
                const std::wstring xid =
                    (w == 0 ? std::wstring(ids::kEditorXHeadPrefix)
                            : std::wstring(ids::kEditorXTailPrefix)) + std::to_wstring(i);
                c.hits.push_back({xid, cell.box});
            }
        } else {
            if (!folded) {
                // 普通谱：起始 / 按下 / 间隔数值格可点击进入行内输入；无多选框
                const wchar_t* cell_ids[3] = {ids::kEditorAtPrefix, ids::kEditorHoldPrefix, ids::kEditorGapPrefix};
                for (int f = 0; f < 3; ++f)
                    c.hits.push_back({std::wstring(cell_ids[f]) + std::to_wstring(i),
                                      RectF(cells[f].X, cells[f].Y, std::min(cells[f].Width, editBoxW8),
                                            cells[f].Height)});
            } else {
                // 折叠谱多选区：覆盖「间隔 ms」列及右侧多选框，整块均可切换该行多选
                c.hits.push_back({multiId, RectF(colX[4] - 6.0f, rr.Y, ix + iw - colX[4] + 6.0f, rowH)});
            }
        }
        if (!pillId.empty())
            c.hits.push_back({pillId, kp});   // 折叠谱=循环改显示轨；普通谱=循环改键位
    }

    // 滚动条：行数超出可视区时显示，可拖动滑块 / 点击轨道快速滑动
    if (total > maxRows) {
        const float trackX = card.GetRight() - 11.0f;
        const float trackTop = rowStart + 2.0f;
        const float trackH = std::max(1.0f, (float)maxRows * rowH - 4.0f);
        const float maxScroll = (float)std::max(1, total - maxRows);
        draw_scrollbar(c, ids::kEditorScroll, trackX, trackTop, trackH, (float)maxRows,
                       (float)total, (float)first, maxScroll);
    }
}

void draw_editor_preview(Ctx& c, const RectF& card) {
    Graphics& g = c.g;
    round_fill(g, card, 14.0f, pal::card);
    round_stroke(g, card, 14.0f, pal::border, 1.0f);
    draw_text(g, c.family, L"轨道预览", RectF(card.X + 18.0f, card.Y + 10.0f, 90.0f, 24.0f),
              14.0f, 600, pal::ink, 0);

    // 头部右侧：− [缩放倍率] + [适应]
    const float hy = card.Y + 10.0f;
    const RectF fitR(card.GetRight() - 16.0f - 46.0f, hy, 46.0f, 24.0f);
    const RectF plusR(fitR.X - 4.0f - 24.0f, hy, 24.0f, 24.0f);
    const float zr = plusR.X - 4.0f;
    const float zl = zr - 40.0f;
    const RectF minusR(zl - 4.0f - 24.0f, hy, 24.0f, 24.0f);
    auto mini_btn = [&](const std::wstring& id, const RectF& r, const std::wstring& label,
                        bool enabled) {
        const bool hov = enabled && hovered(c, id);
        round_fill(g, r, 7.0f, hov ? pal::softHover : pal::softBg);
        round_stroke(g, r, 7.0f, hov ? pal::borderStrong : pal::border, 1.0f);
        draw_text(g, c.family, label, r, 12.0f, 600, enabled ? pal::inkSecond : pal::inkDim, 1);
        if (enabled) c.hits.push_back({id, r});
    };
    const double zoom = std::max(1.0, std::min(20.0, c.m.preview_zoom));
    mini_btn(ids::kEditorZoomOut, minusR, L"−", zoom > 1.001);
    mini_btn(ids::kEditorZoomIn, plusR, L"+", zoom < 19.999);
    mini_btn(ids::kEditorZoomFit, fitR, L"适应", std::fabs(zoom - 2.0) > 0.001);
    {
        wchar_t zbuf[24];
        swprintf(zbuf, 24, L"%.1f×", zoom);
        draw_text(g, c.family, zbuf, RectF(zl, hy, 40.0f, 24.0f), 10.5f, 600, pal::accentText, 1);
    }

    const xg::Chart& ch = c.m.editor_chart();
    const bool loaded = c.m.editor_loaded();
    const int64_t lead_us = xg::effective_lead_us(ch);
    const double total_us = (double)(lead_us + ch.end_us());
    const double win = 1.0 / zoom;   // 判定线上方可视时长占比：1× = 整曲铺满
    const double pos = std::max(0.0, std::min(1.0, c.m.preview_pos));
    const double now_us = pos * total_us;

    // 头部副标题：缩放时显示判定线上方的可见时间窗，否则显示说明
    {
        std::wstring sub = c.m.editor_is_brick()
                           ? std::wstring(L"布谷接盘 · 落点按横向 x 显示")
                           : (c.m.editor_is_defense()
                                  ? std::wstring(L"布谷御环 · 来音按圆周角度 x 显示")
                                  : (c.m.editor_is_stage() ? std::wstring(L"布谷传说 · 编辑来向（左 / 上 / 右）")
                           : (!c.m.editor_is_folded() ? std::wstring(L"7 键 · 垂直时间轴")
                           : (c.m.editor_fold_horizontal() ? std::wstring(L"折叠谱 · 布谷快跑 · 编辑时间轴")
                                                           : std::wstring(L"折叠谱 · 垂直时间轴")))));
        if (zoom > 1.001 && total_us > 1.0) {
            const int64_t t0 = (int64_t)std::llround(std::min(total_us, now_us));
            const int64_t t1 = (int64_t)std::llround(std::min(total_us, now_us + win * total_us));
            sub = clock_min_us(t0) + L"–" + clock_min_us(t1) + L" / " +
                  clock_min_us((int64_t)total_us);
        }
        const float sx = card.X + 82.0f;
        const float sw = std::max(0.0f, minusR.X - 8.0f - sx);
        if (sw > 30.0f)
            draw_text(g, c.family, sub, RectF(sx, card.Y + 11.0f, sw, 22.0f), 10.5f, 400,
                      pal::inkDim, 0, true);
    }

    const float seekH = 34.0f;
    const RectF cv(card.X + 16.0f, card.Y + 44.0f, card.Width - 32.0f,
                   std::max(1.0f, card.Height - 44.0f - seekH));
    if (cv.Height <= 40.0f) return;
    round_fill(g, cv, 10.0f, pal::softBg);

    const bool foldedView = c.m.editor_is_folded();
    const bool brickView = c.m.editor_is_xmode();
    const bool stageView = c.m.editor_is_stage();
    const int nkeys = foldedView ? c.m.editor_fold_keys() : 7;
    const float laneW = cv.Width / (float)nkeys;
    // 布谷接盘预览：横轴是归一化 x（0..1000）而非按键列，改为 0 / 250 / 500 / 750 / 1000 刻度。
    const float brickPadX = 7.0f;                      // 与音符横向映射共用的左右留边
    const float brickX0 = cv.X + brickPadX;
    const float brickX1 = cv.GetRight() - brickPadX;
    auto brickX = [&](float xv) {
        const float u = std::max(0.0f, std::min(1000.0f, xv)) / 1000.0f;
        return brickX0 + (brickX1 - brickX0) * u;
    };
    if (brickView) {
        for (int i = 1; i < 4; ++i) {
            const float gx = brickX0 + (brickX1 - brickX0) * (float)i / 4.0f;
            Pen pen(rgb(233, 237, 246), 1.0f);
            g.DrawLine(&pen, gx, cv.Y + 8.0f, gx, cv.GetBottom() - 8.0f);
        }
        static const wchar_t* const kXTicks[5] = {L"0", L"250", L"500", L"750", L"1000"};
        for (int i = 0; i < 5; ++i) {
            const float tx = brickX0 + (brickX1 - brickX0) * (float)i / 4.0f;
            const int al = i == 0 ? 0 : (i == 4 ? 2 : 1);
            draw_text(g, c.family, kXTicks[i], RectF(tx - 24.0f, cv.Y + 4.0f, 48.0f, 14.0f),
                      8.5f, 600, rgb(176, 184, 198), al);
        }
    } else {
        for (int i = 1; i < nkeys; ++i) {
            Pen pen(rgb(233, 237, 246), 1.0f);
            g.DrawLine(&pen, cv.X + laneW * i, cv.Y + 8.0f, cv.X + laneW * i, cv.GetBottom() - 8.0f);
        }
        for (int i = 0; i < nkeys; ++i) {
            const std::wstring lbl = foldedView
                ? (stageView ? (i == 0 ? std::wstring(L"左") : (i == 1 ? std::wstring(L"上") : std::wstring(L"右")))
                             : (L"轨" + std::to_wstring(i + 1)))
                : lane_key_w(i);
            draw_text(g, c.family, lbl,
                      RectF(cv.X + laneW * i, cv.Y + 4.0f, laneW, 14.0f), 8.5f, 600,
                      rgb(176, 184, 198), 1);
        }
    }

    const float topY = cv.Y + 22.0f;
    const float judgeY = cv.GetBottom() - 20.0f;
    const float span = std::max(1.0f, judgeY - topY);
    if (!loaded || ch.notes.empty() || judgeY - topY < 8.0f) {
        draw_text(g, c.family, loaded ? L"暂无音符" : L"未打开谱面",
                  RectF(cv.X, cv.Y + cv.Height * 0.42f, cv.Width, 22.0f), 13.0f, 600,
                  pal::inkSecond, 1);
        draw_text(g, c.family, foldedView ? L"方块位置=操作轨，颜色=对应按键色；点「转换谱面」可改轨 / 合并"
                                          : (brickView ? (c.m.editor_is_defense()
                                                              ? L"圆点=短音、线条=长音；横向=x 圆周角度 / 1000（0=12 点、顺时针），颜色=原始音级色；点「转换谱面」可查看玩法选项"
                                                              : L"圆点=短音、线条=长音；横向=x 坐标 / 1000，颜色=原始音级色；点「转换谱面」可查看玩法选项")
                                                       : L"按 1–7 或 A S D F J K L 录入后这里会显示轨道分布"),
                  RectF(cv.X + 10.0f, cv.Y + cv.Height * 0.42f + 24.0f, cv.Width - 20.0f, 18.0f),
                  10.5f, 400, pal::inkDim, 1);
        return;
    }
    c.hits.push_back({ids::kEditorTrack, RectF(cv.X, topY, cv.Width, span)});

    // 下落式预览：判定线（底部蓝线）固定为当前时刻 now，整张谱面随时间从上往下平移。
    // 音符时刻 t 的底边落在 judgeY - (t - now) * ppu；未来的音在上方，越过的音沉到线下被裁剪。
    const double window_us = std::max(1000.0, win * total_us);
    const double ppu = (double)span / window_us;   // 像素 / 微秒

    Region clip(Rect((INT)cv.X, (INT)topY, (INT)std::ceil(cv.Width), (INT)std::ceil(span)));
    g.SetClip(&clip);
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < (int)ch.notes.size(); ++i) {
            const int rowOfNote = c.m.editor_view_row_of_note(i);
            const bool sel = rowOfNote >= 0 && c.m.editor_preview_selected(rowOfNote);
            if ((pass == 1) != sel) continue;
            const xg::Note& n = ch.notes[i];
            if (n.lane < 0 || n.lane >= 7) continue;
            int posLane = foldedView ? std::max(0, std::min(nkeys - 1, xg::note_view(n)))
                                     : n.lane;
            // 普通谱 / 折叠谱轨道拖动：拖动中的音符（折叠谱合并组整组）预览移向鼠标所在列
            bool trackDragging = false;
            if (c.m.preview_track_drag && !brickView &&
                c.m.preview_track_drag_view == foldedView) {
                const int dragNote = c.m.preview_track_drag_note;
                trackDragging = (dragNote == i);
                if (!trackDragging && dragNote >= 0 && dragNote < (int)ch.notes.size()) {
                    const int group = ch.notes[(size_t)dragNote].merge_group;
                    trackDragging = (group >= 0 && n.merge_group == group);
                }
                if (trackDragging)
                    posLane = std::max(0, std::min(c.m.preview_track_drag_cols - 1,
                                                   c.m.preview_track_drag_col));
            }
            const double t0 = (double)lead_us + (double)n.at;
            const double t1 = t0 + (double)std::max<int64_t>(0, n.hold);
            const float bottomY = judgeY - (float)((t0 - now_us) * ppu);
            const std::wstring noteId = ids::kEditorNotePrefix + std::to_wstring(i);
            if (brickView) {
                // 布谷接盘：横向=x 坐标（0..1000），纵向=时间（上远下近）。
                // 短音只画一个圆点；长音由头部 (x头, at) 到尾端 (x尾, at+hold) 连成一条线。
                const Color col = pal::lane[n.lane % 7];
                const bool dragging = c.m.preview_x_drag && c.m.preview_x_drag_note == i;
                const float xhRaw = dragging
                                        ? (float)std::llround(c.m.preview_x_drag_head)
                                        : (n.x_head < 0 ? (n.x_tail < 0 ? 500 : n.x_tail) : n.x_head);
                const float xh = std::max(0.0f, std::min(1000.0f, xhRaw));
                const float hx = brickX(xh);
                if (!(n.hold > xg::kLongHoldUs)) {
                    const float cy = bottomY;
                    const float r = 4.2f;
                    if (cy + r < topY || cy - r > judgeY) continue;
                    if (sel) {
                        Pen ring(pal::ink, 1.6f);
                        g.DrawEllipse(&ring, hx - r - 2.8f, cy - r - 2.8f,
                                      (r + 2.8f) * 2.0f, (r + 2.8f) * 2.0f);
                    } else if (hovered(c, noteId)) {
                        Pen ring(rgb(31, 38, 51, 90), 1.2f);
                        g.DrawEllipse(&ring, hx - r - 2.4f, cy - r - 2.4f,
                                      (r + 2.4f) * 2.0f, (r + 2.4f) * 2.0f);
                    }
                    fill_circle(g, hx, cy, r, col);
                    // 点击热区：圆点外扩几像素，夹到画布可见区（点圆点可反查事件表）
                    const float hp = r + 5.0f;
                    const float hitTop = std::max(cy - hp, topY);
                    const float hitBottom = std::min(cy + hp, judgeY);
                    if (hitBottom > hitTop)
                        c.hits.push_back({noteId, RectF(hx - hp, hitTop, hp * 2.0f, hitBottom - hitTop)});
                    continue;
                }
                const float xtRaw = dragging ? (float)std::llround(c.m.preview_x_drag_tail)
                                             : (n.x_tail < 0 ? xhRaw : (float)n.x_tail);
                const float xt = std::max(0.0f, std::min(1000.0f, xtRaw));
                const float tx = brickX(xt);
                const float headY = bottomY;                             // 头部时刻 at
                const float tailY = bottomY - (float)((t1 - t0) * ppu);  // 尾部时刻 at + hold
                const float lw = 3.2f;
                if (tailY > judgeY + lw || headY < topY - lw) continue;  // 整条线在可见区之外
                auto seg = [&](const Color& cc, float w) {
                    Pen pen(cc, w);
                    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
                    g.DrawLine(&pen, hx, headY, tx, tailY);
                };
                if (sel) seg(rgb(31, 38, 51, 64), lw + 5.0f);
                else if (hovered(c, noteId)) seg(rgb(31, 38, 51, 36), lw + 4.0f);
                seg(col, lw);
                // 点击热区：包围线段的矩形（外扩几像素），夹到画布可见区
                const float hp = lw * 0.5f + 5.0f;
                const float hx0 = std::min(hx, tx) - hp;
                const float hx1 = std::max(hx, tx) + hp;
                const float hitTop = std::max(std::min(headY, tailY) - hp, topY);
                const float hitBottom = std::min(std::max(headY, tailY) + hp, judgeY);
                if (hitBottom > hitTop && hx1 > hx0)
                    c.hits.push_back({noteId, RectF(hx0, hitTop, hx1 - hx0, hitBottom - hitTop)});
                continue;
            }
            const float bh = std::max(5.0f, (float)((t1 - t0) * ppu));
            const float by = bottomY - bh;
            if (by >= judgeY || bottomY <= topY) continue;   // 已越过判定线或仍在画布上方
            const float bw = std::min(laneW * 0.54f, 26.0f);
            const float bx = cv.X + (posLane + 0.5f) * laneW - bw * 0.5f;
            const RectF blk(bx, by, bw, bh);
            round_fill(g, blk, 5.0f,
                       pal::lane[(foldedView ? xg::fold_view_color(posLane, nkeys) : posLane) % 7]);
            if (sel) round_stroke(g, blk, 5.0f, pal::ink, 1.8f);
            if (foldedView && xg::note_merged(n)) round_stroke(g, blk, 5.0f, pal::accent, 1.2f);
            if (!sel && hovered(c, noteId)) round_stroke(g, blk, 5.0f, pal::ink, 1.2f);
            // 点击音符可反查左侧事件表；命中矩形裁到画布内，避免压到顶部轨名区域
            const float hitTop = std::max(by, topY);
            const float hitBottom = std::min(bottomY, judgeY);
            if (hitBottom > hitTop)
                c.hits.push_back({noteId, RectF(bx, hitTop, bw, hitBottom - hitTop)});
        }
    }
    g.ResetClip();

    // 固定判定线（底部蓝线）：即当前播放时刻，不移动
    round_fill(g, RectF(cv.X + 8.0f, judgeY - 1.0f, cv.Width - 16.0f, 2.0f), 1.0f,
               rgb(118, 154, 240));

    // 底部进度条：可拖动定位，松手后按需续播
    {
        const float rowY = card.GetBottom() - 26.0f;
        const int64_t total_i = (int64_t)std::llround(total_us);
        const std::wstring cur = clock_tenths_us((int64_t)std::llround(pos * (double)total_i));
        const std::wstring tot = clock_tenths_us(total_i);
        draw_text(g, c.family, cur, RectF(card.X + 16.0f, rowY - 2.0f, 58.0f, 22.0f),
                  10.5f, 600, pal::inkSecond, 0);
        draw_text(g, c.family, tot,
                  RectF(card.GetRight() - 16.0f - 58.0f, rowY - 2.0f, 58.0f, 22.0f),
                  10.5f, 600, pal::inkDim, 2);
        const float lx = card.X + 16.0f + 58.0f + 6.0f;
        const float rx = card.GetRight() - 16.0f - 58.0f - 6.0f;
        const float trackW = std::max(40.0f, rx - lx);
        const float barY = rowY + 10.0f;
        round_fill(g, RectF(lx, barY - 3.0f, trackW, 6.0f), 3.0f, pal::softHover);
        const float fillW = trackW * (float)pos;
        if (fillW > 0.5f)
            round_fill(g, RectF(lx, barY - 3.0f, std::max(6.0f, fillW), 6.0f), 3.0f,
                       pal::accent);
        const float tx = lx + trackW * (float)pos;
        const bool seekHov = hovered(c, ids::kEditorSeek);
        const float rad = seekHov ? 7.0f : 6.0f;
        fill_circle(g, tx, barY, rad, pal::white);
        Pen tp(pal::accent, 1.6f);
        g.DrawEllipse(&tp, tx - rad - 0.8f, barY - rad - 0.8f, rad * 2.0f + 1.6f,
                      rad * 2.0f + 1.6f);
        c.hits.push_back({ids::kEditorSeek, RectF(lx, barY - 12.0f, trackW, 24.0f)});
    }
}

void draw_editor_info(Ctx& c, const RectF& card) {
    Graphics& g = c.g;
    round_fill(g, card, 14.0f, pal::card);
    round_stroke(g, card, 14.0f, pal::border, 1.0f);
    // 标题独占第一行；字段名移到第二行上方，避免与「谱面信息」标题重叠
    draw_text(g, c.family, L"谱面信息", RectF(card.X + 18.0f, card.Y + 8.0f, 140.0f, 20.0f),
              13.0f, 600, pal::ink, 0);

    const ChartSummary* ed = c.m.editing_summary();
    const bool loaded = c.m.editor_loaded();
    const xg::Chart& ch = c.m.editor_chart();
    const std::wstring tag = !loaded ? L"未打开"
                              : (c.m.editor_dirty() ? L"未保存修改"
                                                    : (ed && ed->draft ? L"草稿" : L"已保存"));
    draw_text(g, c.family, tag, RectF(card.GetRight() - 100.0f, card.Y + 9.0f, 82.0f, 20.0f),
              10.5f, 500, c.m.editor_dirty() ? pal::warning : pal::inkDim, 2, true);

    const float ix = card.X + 18.0f;
    const float iw = card.Width - 36.0f;
    const float gap = 7.0f;
    const float smallW = 58.0f;
    const float titleW = std::max(48.0f, iw - smallW * 3.0f - gap * 3.0f);
    const float fy = card.Y + 54.0f;
    const RectF boxes[4] = {
        RectF(ix, fy, titleW, 32.0f),
        RectF(ix + titleW + gap, fy, smallW, 32.0f),
        RectF(ix + titleW + gap + smallW + gap, fy, smallW, 32.0f),
        RectF(ix + titleW + gap + smallW + gap + smallW + gap, fy, smallW, 32.0f),
    };
    const wchar_t* labels[4] = {L"标题", L"BPM", L"步进", L"难度"};
    const wchar_t* hit_ids[4] = {ids::kEditorMetaTitle, ids::kEditorMetaBpm, ids::kEditorMetaStep,
                                 ids::kEditorMetaDifficulty};
    const int hit_fields[4] = {2, 0, 1, 3};   // 字段编号：标题 2，BPM 0，步进 1，难度 3
    // 折叠谱：标题与 BPM 仍可改（BPM 等比缩放整曲快慢）；步进只读，与原 7 键谱保持一致
    const bool metaFolded = c.m.editor_is_folded();
    std::wstring values[4] = {L"—", L"—", L"—", L"—"};
    if (loaded) {
        values[0] = xg::from_u8(ch.title);
        if (values[0].empty()) values[0] = L"未命名";
        wchar_t bbuf[32];
        if (std::fabs(ch.bpm - std::floor(ch.bpm + 0.5)) < 0.05) swprintf(bbuf, 32, L"%.0f", ch.bpm);
        else swprintf(bbuf, 32, L"%.1f", ch.bpm);
        values[1] = bbuf;
        values[2] = L"1/" + std::to_wstring(ch.step);
        int diff = ch.difficulty;
        if (diff < 0 && ed) diff = ed->difficulty;   // 内置 / 未写 difficulty 头的谱面沿用摘要难度
        values[3] = std::to_wstring(std::max(0, std::min(5, diff)));
    }
    for (int i = 0; i < 4; ++i) {
        draw_text(g, c.family, labels[i], RectF(boxes[i].X, fy - 15.0f, boxes[i].Width, 13.0f),
                  10.0f, 500, pal::inkDim, 0);
        round_fill(g, boxes[i], 8.0f, pal::fieldBg);
        round_stroke(g, boxes[i], 8.0f, pal::border, 1.0f);
        const bool metaHere = loaded && c.m.meta_edit.active && c.m.meta_edit_field == hit_fields[i];
        const bool metaLocked = loaded && metaFolded && hit_fields[i] == 1;
        // 标题：用系统原生 EDIT 子控件覆盖文字区（外壳按登记矩形摆放），
        // 光标 / 选区 / 鼠标拖动 / 系统快捷键都由子控件原生处理；BPM / 步进仍走软件输入。
        const bool nativeTitle = loaded && hit_fields[i] == 2;
        if (nativeTitle) {
            c.has_title_edit = true;
            c.title_edit_rect = RectF(boxes[i].X + 4.0f, boxes[i].Y + 4.0f,
                                      boxes[i].Width - 8.0f, boxes[i].Height - 8.0f);
        }
        if (!nativeTitle) {
            if (metaHere) values[i] = c.m.meta_edit.buf;
            if (metaHere) {
                int sel_lo = 0, sel_hi = 0;
                if (c.m.meta_edit.sel_range(&sel_lo, &sel_hi)) {
                    // Ctrl+A 选区高亮（绘制在文字下方）
                    const float tx = boxes[i].X + 9.0f;
                    const float x0 = tx + text_w(g, c.family, values[i].substr(0, (size_t)sel_lo), 12.0f, 500);
                    const float x1 = tx + text_w(g, c.family, values[i].substr(0, (size_t)sel_hi), 12.0f, 500);
                    SolidBrush sb(rgb(61, 111, 232, 70));
                    g.FillRectangle(&sb, RectF(x0, boxes[i].Y + 5.0f, std::max(1.0f, x1 - x0),
                                               boxes[i].Height - 10.0f));
                }
            }
            draw_text(g, c.family, values[i],
                      RectF(boxes[i].X + 9.0f, boxes[i].Y, boxes[i].Width - 16.0f, boxes[i].Height),
                      12.0f, 500, metaHere ? pal::ink : (metaLocked ? pal::inkDim : pal::ink), 0, true);
            if (metaHere && ((int)(c.now_ms / 530.0) % 2 == 0)) {
                int caret = std::max(0, std::min((int)values[i].size(), c.m.meta_edit.caret));
                const std::wstring prefix = values[i].substr(0, (size_t)caret);
                float cx = boxes[i].X + 9.0f +
                           text_w(g, c.family, prefix, 12.0f, 500) + 1.0f;
                cx = std::max(boxes[i].X + 9.0f, std::min(cx, boxes[i].GetRight() - 8.0f));
                Pen pen(pal::accent, 1.4f);
                g.DrawLine(&pen, cx, boxes[i].Y + 7.0f, cx, boxes[i].GetBottom() - 7.0f);
            }
        }
        if (nativeTitle && !metaHere) {
            // 原生标题框未聚焦时，下层照常绘制标题作兜底（被不透明子控件覆盖时不可见）
            draw_text(g, c.family, values[i],
                      RectF(boxes[i].X + 9.0f, boxes[i].Y, boxes[i].Width - 16.0f, boxes[i].Height),
                      12.0f, 500, pal::ink, 0, true);
        }
        if (metaHere && nativeTitle) {
            round_stroke(g, boxes[i], 8.0f, pal::accent, 1.5f);   // 原生输入框聚焦描边
        } else if (!metaLocked && hovered(c, hit_ids[i])) {
            round_stroke(g, boxes[i], 8.0f, pal::accent, 1.2f);
        }
        if (!metaLocked) {
            c.hits.push_back({hit_ids[i], boxes[i]});
        }
    }

    // 第二行：音色（竖笛 / 吉他，随谱面写入 .xbgd 的 instrument:）
    const float row2Y = fy + 44.0f;
    draw_text(g, c.family, L"音色", RectF(ix, row2Y - 15.0f, 80.0f, 13.0f), 10.0f, 500,
              pal::inkDim, 0);
    const int instSel = (loaded && ch.instrument == xg::Instrument::Guitar) ? 1 : 0;
    segmented2(c, ids::kEditorMetaInstrumentRecorder, ids::kEditorMetaInstrumentGuitar,
               RectF(ix, row2Y, iw, 32.0f), L"竖笛", L"吉他", instSel, 11.5f);

    std::wstring foot;
    if (loaded) {
        if (ed && !ed->chart_file.empty()) {
            foot = L"文件：" + ed->chart_file +
                   (c.m.editor_dirty() ? L" · 有未保存修改" : L" · 已写入磁盘");
        } else {
            foot = c.m.editor_dirty()
                       ? L"新谱面尚未保存 · Ctrl+S 写入 charts 目录"
                       : L"新谱面 · 按 1–7 或 A S D F J K L 录入音符，Ctrl+S 保存到 charts 目录";
        }
    } else {
        foot = L"从谱面库打开一首谱面，或在谱面选择页点「新建谱面」";
    }
    draw_text(g, c.family, foot, RectF(ix, row2Y + 42.0f, iw, 18.0f), 10.5f, 400, pal::inkDim, 0,
              true);
}

// 编辑页快捷键提示（显示在页头副标题下方一行）：按玩法查文案表，记录中优先。
std::wstring editor_hint_text(const Ctx& c) {
    static const wchar_t* const kRecordingHint =
        L"按键记录中：按 1–7 或 A S D F J K L 录入（结束插入到选中音符之后） · Esc / F2 结束 · Ctrl+Z 撤销";
    enum HintMode { Stage = 0, Folded, Defense, Brick, Plain, Count };
    static const wchar_t* const kHints[Count] = {
        // Stage（布谷传说）
        L"布谷传说谱只调整来向（左 / 上 / 右，点胶囊切换或横向拖动） · 节奏 / 原始音级不变 · "
        L"Ctrl+Z/Y 撤销重做 · Ctrl+S 保存",
        // Folded（多键折叠 / 布谷快跑）
        L"折叠谱只调整显示轨与合并组（节奏 / 原始音级不变） · 点胶囊改显示轨 · 点间隔列及右侧多选 · "
        L"点行移动选择框并清空多选 · 工具栏合并/拆分 · Ctrl+Z/Y 撤销重做 · Ctrl+S 保存",
        // Defense（布谷御环）
        L"布谷御环谱只调整圆周角度 x（0–1000，0=12 点、顺时针、500=6 点） · 点 x头 / x尾 格输入（Enter 确认 / Esc 取消） · "
        L"输入框内 +/− 调整 x（±10，长音沿最短弧） · 节奏 / 音级 / 时值锁定 · "
        L"Ctrl+Z/Y 撤销重做 · Ctrl+S 保存",
        // Brick（布谷接盘）
        L"布谷接盘谱只调整横向坐标 x（0–1000） · 点 x头 / x尾 格输入（Enter 确认 / Esc 取消） · "
        L"输入框内 +/− 调整 x（±10） · 长条分别改头尾，短音只有一个 x · 节奏 / 音级 / 时值锁定 · "
        L"Ctrl+Z/Y 撤销重做 · Ctrl+S 保存",
        // Plain（普通 7 键谱）
        L"1–7 / ASDFJKL 插入 · 点数值格输入（Enter 确认 / Esc 取消） · "
        L"输入框内 +/− 调整 1ms · Del 删除 · "
        L"Ctrl+Z/Y 撤销重做 · Ctrl+S 保存 · F2 按键记录",
    };
    if (c.m.recording) return kRecordingHint;
    int mode = Plain;
    if (c.m.editor_is_stage()) mode = Stage;
    else if (c.m.editor_is_folded()) mode = Folded;
    else if (c.m.editor_is_defense()) mode = Defense;
    else if (c.m.editor_is_brick()) mode = Brick;
    return kHints[mode];
}

// 编辑页状态胶囊文案与配色（绘制在页头右上角，取代旧「编谱器 · 事件表」角标）。
// 返回 true 表示有状态可显示；记录中 / 已保存 / 未保存修改 / 草稿。
bool editor_status_pill(const Ctx& c, std::wstring& pill, Color& bg, Color& fg) {
    bg = pal::accentSoft;
    fg = pal::accentText;
    if (c.m.recording) {
        pill = L"记录中 " + std::to_wstring(c.m.record_notes) + L" 音 · " +
               clock_tenths_us((int64_t)c.m.record_elapsed_ms * 1000);
        bg = pal::dangerSoft;
        fg = pal::danger;
        return true;
    }
    if (!c.m.editor_loaded()) return false;
    const ChartSummary* ed = c.m.editing_summary();
    if (c.m.editor_dirty()) {
        pill = L"未保存修改";
        bg = pal::warningSoft;
        fg = pal::warning;
    } else if (ed && ed->draft) {
        pill = L"草稿";
    } else {
        pill = L"已保存";
        bg = pal::successSoft;
        fg = pal::success;
    }
    return true;
}

void draw_editor(Ctx& c, const RectF& a) {
    Graphics& g = c.g;
    const float ty = a.Y;

    // 工具栏左侧：返回谱面库（原位置）；右侧操作：从右往左依次排布按钮
    const RectF backR(a.X, ty + 4.0f, 128.0f, 38.0f);
    icon_button(c, ids::kEditorBack, backR, Icon::Back, L"返回谱面库", style_secondary(), 12.0f);
    float rx = a.GetRight();
    const RectF saveR(rx - 84.0f, ty + 5.0f, 84.0f, 36.0f);
    rx = saveR.X - 8.0f;
    const bool can_prev = c.m.editor_loaded() && !c.m.editor_chart().notes.empty();
    const bool prev_paused = !c.m.preview_playing && c.m.preview_pos > 0.0 && c.m.preview_pos < 1.0;
    const std::wstring prevLabel = c.m.preview_playing ? L"暂停" : (prev_paused ? L"继续" : L"预览播放");
    // 折叠谱只做折叠布局微调：不提供按键记录 / 量化 / 清空，只留折叠、撤销重做、保存与预览
    // 布谷接盘谱沿用该形态：只改 x 头/尾，同样不提供记录 / 量化 / 清空与合并长按
    const bool foldedEdit = c.m.editor_is_folded();
    const bool brickEdit = c.m.editor_is_xmode();
    const bool stageEdit = c.m.editor_is_stage();
    const bool readonlyTiming = foldedEdit || brickEdit;
    const float prevW = std::max(104.0f, text_w(g, c.family, prevLabel, 12.0f, 600) + 46.0f);
    const RectF prevR(rx - prevW, ty + 5.0f, prevW, 36.0f);
    rx = prevR.X - 8.0f;
    std::wstring recLabel;
    float recW = 0.0f;
    RectF recR(0.0f, 0.0f, 0.0f, 0.0f);
    if (!readonlyTiming) {
        recLabel = c.m.recording ? L"停止记录" : L"按键记录";
        recW = std::max(112.0f, text_w(g, c.family, recLabel, 12.0f, 600) + 46.0f);
        recR = RectF(rx - recW, ty + 5.0f, recW, 36.0f);
        rx = recR.X - 8.0f;
    }
    RectF quantR(0.0f, 0.0f, 0.0f, 0.0f);
    if (!readonlyTiming) {
        quantR = RectF(rx - 54.0f, ty + 6.0f, 54.0f, 34.0f);
        rx = quantR.X - 2.0f;
    }
    const RectF redoR(rx - 54.0f, ty + 6.0f, 54.0f, 34.0f);
    rx = redoR.X - 2.0f;
    const RectF undoR(rx - 54.0f, ty + 6.0f, 54.0f, 34.0f);
    rx = undoR.X - 2.0f;
    // 「撤销」左侧：折叠谱放单按钮「合并长按 / 拆分单元」，普通 7 键谱放「清空」；布谷接盘都不放
    RectF clearR(0.0f, 0.0f, 0.0f, 0.0f);
    RectF foldOpR(0.0f, 0.0f, 0.0f, 0.0f);
    const float foldOpW = std::max(84.0f, text_w(g, c.family, L"合并长按", 12.0f, 600) + 28.0f);
    if (foldedEdit && !stageEdit) {
        foldOpR = RectF(rx - foldOpW, ty + 6.0f, foldOpW, 34.0f);
        rx = foldOpR.X - 2.0f;
    } else if (!brickEdit && !stageEdit) {
        clearR = RectF(rx - 54.0f, ty + 6.0f, 54.0f, 34.0f);
        rx = clearR.X - 2.0f;
    }
    // 「转换谱面」放在工具栏最左侧（「清空 / 合并长按」左边），所有玩法通用
    const float foldW = std::max(84.0f, text_w(g, c.family, L"转换谱面", 12.0f, 600) + 28.0f);
    const RectF foldR(rx - foldW, ty + 6.0f, foldW, 34.0f);
    rx = foldR.X - 2.0f;

    // 工具栏按钮：仅「转换谱面」为蓝色版（浅蓝底 + 浅蓝描边）；其余按钮为白底 + 描边；
    // 「保存」为主按钮（实心蓝）不加描边。
    auto tool_white = []() {
        ButtonStyle s = style_secondary();
        s.has_border = true;
        return s;
    };
    auto tool_blue = []() {
        ButtonStyle s = style_soft();
        s.border = pal::accentSoftB;
        s.has_border = true;
        return s;
    };
    button(c, ids::kEditorSave, saveR, L"保存", style_primary(), 12.5f, 9.0f);
    ButtonStyle prevStyle = tool_white();
    if (!can_prev && !c.m.preview_playing) prevStyle.text = pal::inkDim;
    icon_button(c, ids::kEditorPreview, prevR, c.m.preview_playing ? Icon::Pause : Icon::Play,
                prevLabel, prevStyle, 12.0f);
    if (!readonlyTiming) {
        ButtonStyle recStyle = c.m.recording ? style_danger() : tool_white();
        if (!c.m.editor_loaded()) recStyle.text = pal::inkDim;
        icon_button(c, ids::kEditorRecord, recR, c.m.recording ? Icon::Close : Icon::Dot,
                    recLabel, recStyle, 12.0f);
    }
    ButtonStyle foldStyle = tool_blue();
    if (!c.m.editor_loaded()) foldStyle.text = pal::inkDim;
    button(c, ids::kEditorFold, foldR, L"转换谱面", foldStyle, 12.0f, 8.0f);
    if (!readonlyTiming) {
        ButtonStyle quantStyle = tool_white();
        if (!can_prev) quantStyle.text = pal::inkDim;
        button(c, ids::kEditorQuantize, quantR, L"量化", quantStyle, 12.0f, 8.0f);
    }
    ButtonStyle redoStyle = tool_white();
    if (!c.m.editor_can_redo()) redoStyle.text = pal::inkDim;
    button(c, ids::kEditorRedo, redoR, L"重做", redoStyle, 12.0f, 8.0f);
    ButtonStyle undoStyle = tool_white();
    if (!c.m.editor_can_undo()) undoStyle.text = pal::inkDim;
    button(c, ids::kEditorUndo, undoR, L"撤销", undoStyle, 12.0f, 8.0f);
    if (!readonlyTiming) {
        ButtonStyle clearStyle = tool_white();
        if (!can_prev) clearStyle.text = pal::inkDim;
        button(c, ids::kEditorClear, clearR, L"清空", clearStyle, 12.0f, 8.0f);
    }
    if (foldedEdit && !stageEdit) {
        const auto op = c.m.editor_fold_op_state();
        const wchar_t* opLabel = op.split ? L"拆分单元" : L"合并长按";
        ButtonStyle opStyle = tool_white();
        if (!op.usable) opStyle.text = pal::inkDim;
        button(c, ids::kEditorFoldAction, foldOpR, opLabel, opStyle, 12.0f, 8.0f);
    }

    // 工作区
    const float workY = a.Y + 62.0f;
    const float footerH = kEditorFooterH;   // 与 studio_ui_internal.h 的 editor_rows_visible 保持一致
    const float workH = std::max(120.0f, a.GetBottom() - workY - footerH);
    const float gap = 18.0f;
    const float leftW = std::floor((a.Width - gap) * 0.575f);
    // 折叠谱的合并/拆分已收进工具栏，左栏事件表不再预留底部操作区
    const RectF leftR(a.X, workY, leftW, workH);
    const RectF rightR(a.X + leftW + gap, workY, a.Width - leftW - gap, workH);

    draw_editor_table(c, leftR);
    // 右侧：轨道预览（高度可拖分隔条调节）+ 谱面信息卡
    float prevH = (float)(workH * c.m.preview_panel_ratio);
    if (prevH < kEditorMinPrevH) prevH = kEditorMinPrevH;
    const float maxPrevH = workH - kEditorRightGap - kEditorMinInfoH;
    if (maxPrevH >= kEditorMinPrevH && prevH > maxPrevH) prevH = maxPrevH;
    const float infoH = std::max(60.0f, workH - prevH - kEditorRightGap);
    draw_editor_preview(c, RectF(rightR.X, rightR.Y, rightR.Width, prevH));
    c.hits.push_back({ids::kEditorSplit, RectF(rightR.X, rightR.Y + prevH - 3.0f, rightR.Width, 16.0f)});
    round_fill(g, RectF(rightR.X + rightR.Width * 0.5f - 20.0f, rightR.Y + prevH + 4.0f, 40.0f, 4.0f),
               2.0f, hovered(c, ids::kEditorSplit) ? pal::accent : pal::borderStrong);
    draw_editor_info(c, RectF(rightR.X, rightR.Y + prevH + kEditorRightGap, rightR.Width, infoH));

    // 底部仅保留小字说明（快捷键提示已移至页头副标题下方）
    const std::wstring midiTip =
        L"相较于软件自带的谱面编辑，我们更推荐您使用其他软件制作 MIDI 文件然后进行一键导入，"
        L"MIDI 文件内需只有 C4 或 C5 其中一个区域的白键才可进行导入。";
    draw_text(g, c.family, midiTip, RectF(a.X + 2.0f, a.GetBottom() - 16.0f, a.Width - 4.0f, 16.0f),
              10.0f, 400, pal::inkDim, 0, true);
}


} // namespace ui
} // namespace studio

// studio_pages_modals.cpp —— 弹窗绘制（导入报告 / 量化 / 折叠 / 目标选择 / 风险告知 / 欢迎）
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

// ---------------------------------------------------------------- 导入失败清单

// 按字符折行（只折行不绘制），返回各行文本（与详情卡说明共用 wrap_text_cached）
std::vector<std::wstring> wrap_lines(Graphics& g, FontFamily& fam, const std::wstring& s, float px,
                                     int weight, float w, int max_lines) {
    return wrap_text_cached(g, fam, s, px, weight, w, max_lines);
}

void draw_import_report(Ctx& c) {
    const ImportOutcome::Report& rep = c.m.import_report;
    if (!rep.visible) return;
    Graphics& g = c.g;

    const float w = std::min(720.0f, (float)c.W - 64.0f);
    const float innerW = w - 52.0f;
    const std::vector<std::wstring> headLines =
        wrap_lines(g, c.family, rep.head, 14.0f, 600, innerW, 3);
    const int rows = (int)rep.rows.size();
    const float listH = rows > 0 ? rows * 30.0f + 14.0f : 0.0f;
    const bool more = rep.total > rows;
    const float moreH = more ? 24.0f : 0.0f;
    const float headH = (float)headLines.size() * 21.0f;
    const float cardH = 22.0f + 26.0f + 22.0f + headH + 12.0f + listH + moreH + 58.0f;
    const RectF card = modal_card(c, w, cardH);
    const float x = card.X;
    const float y = card.Y;

    const float ix = x + 26.0f;
    // 标题行
    draw_icon(g, Icon::Warning, RectF(ix, y + 22.0f, 20.0f, 20.0f), pal::danger, 1.9f);
    draw_text(g, c.family, rep.title.empty() ? std::wstring(L"导入失败") : rep.title,
              RectF(ix + 30.0f, y + 20.0f, innerW - 140.0f, 26.0f), 16.0f, 600, pal::ink, 0, true);
    if (!rep.code.empty()) {
        const float pw = std::max(64.0f, pill_w(g, c.family, rep.code, 10.5f, 600));
        draw_pill(g, c.family, RectF(x + w - 26.0f - pw, y + 21.0f, pw, 22.0f), rep.code,
                  pal::dangerSoft, pal::danger, 10.5f, 600);
    }
    float cy = y + 54.0f;
    if (!rep.source.empty()) {
        draw_text(g, c.family, L"文件：" + rep.source, RectF(ix, cy, innerW, 20.0f), 11.5f, 400,
                  pal::inkDim, 0, true);
    }
    cy += 24.0f;

    // 首条原因（含音符序号与时刻）
    for (size_t i = 0; i < headLines.size(); ++i) {
        draw_text(g, c.family, headLines[i], RectF(ix, cy + (float)i * 21.0f, innerW, 21.0f),
                  14.0f, 600, pal::danger, 0, false);
    }
    cy += headH + 12.0f;

    // 违规音符清单（最多 10 行）
    if (rows > 0) {
        const RectF box(ix, cy, innerW, listH);
        round_fill(g, box, 10.0f, pal::softBg);
        round_stroke(g, box, 10.0f, pal::border, 1.0f);
        for (int i = 0; i < rows; ++i) {
            const float ry = cy + 7.0f + (float)i * 30.0f;
            if (i > 0) divider(c, ix + 12.0f, ix + innerW - 12.0f, ry);
            draw_text(g, c.family, rep.rows[i], RectF(ix + 14.0f, ry, innerW - 28.0f, 30.0f),
                      12.0f, 500, pal::inkSecond, 0, true);
        }
        cy += listH;
    }
    if (more) {
        draw_text(g, c.family,
                  L"共 " + std::to_wstring(rep.total) + L" 个违规音符，此处列出前 " +
                      std::to_wstring(rows) + L" 个；点「复制清单」获取完整清单",
                  RectF(ix, cy + 4.0f, innerW, 20.0f), 11.0f, 400, pal::inkDim, 0, true);
    }

    // 底部按钮
    const float by = y + cardH - 22.0f - 38.0f;
    const RectF closeR(x + w - 26.0f - 96.0f, by, 96.0f, 38.0f);
    button(c, ids::kImportClose, closeR, L"关闭", style_primary(), 12.5f, 10.0f);
    const std::wstring copyLabel = rep.copied ? L"已复制" : L"复制清单";
    const float cw = std::max(104.0f, text_w(g, c.family, copyLabel, 12.5f, 600) + 44.0f);
    const RectF copyR(closeR.X - 10.0f - cw, by, cw, 38.0f);
    button(c, ids::kImportCopy, copyR, copyLabel, style_secondary(), 12.5f, 10.0f);
    const float hintW = copyR.X - 12.0f - ix;
    if (hintW > 170.0f) {
        draw_text(g, c.family, L"Esc 关闭 · Ctrl+C 复制清单", RectF(ix, by, hintW, 38.0f), 11.0f,
                  400, pal::inkDim, 0, true);
    }
}

void draw_quantize_panel(Ctx& c) {
    if (!c.m.quantize_panel_visible || c.m.page != Page::Editor || c.m.editor_is_folded()) return;
    Graphics& g = c.g;
    const float w = std::min(560.0f, (float)c.W - 64.0f);
    const float cardH = 316.0f;
    const RectF card = modal_card(c, w, cardH);
    const float x = card.X;
    const float y = card.Y;

    const float ix = x + 26.0f;
    const float iw = w - 52.0f;
    draw_text(g, c.family, L"量化谱面", RectF(ix, y + 20.0f, iw - 80.0f, 28.0f), 16.0f, 600,
              pal::ink, 0);
    draw_text(g, c.family, L"Esc 取消", RectF(x + w - 26.0f - 80.0f, y + 24.0f, 80.0f, 22.0f),
              10.5f, 400, pal::inkDim, 2);

    draw_text(g, c.family, L"把音符起始向网格靠拢，强度越低改动越轻；不会制造重叠，可撤销。",
              RectF(ix, y + 56.0f, iw, 20.0f), 11.5f, 400, pal::inkSecond, 0, true);

    draw_text(g, c.family, L"网格", RectF(ix, y + 92.0f, 120.0f, 20.0f), 12.0f, 600, pal::ink, 0);
    const int grids[4] = {4, 8, 16, 32};
    const float gw = (iw - 3.0f * 8.0f) / 4.0f;
    for (int i = 0; i < 4; ++i) {
        const RectF r(ix + i * (gw + 8.0f), y + 118.0f, gw, 36.0f);
        const std::wstring id = ids::kQuantGridPrefix + std::to_wstring(grids[i]);
        const bool sel = c.m.quantize_grid == grids[i];
        if (sel) {
            round_fill(g, r, 8.0f, pal::accentSoft);
            round_stroke(g, r, 8.0f, pal::accent, 1.4f);
        } else {
            round_fill(g, r, 8.0f, hovered(c, id) ? pal::softHover : pal::fieldBg);
            round_stroke(g, r, 8.0f, pal::border, 1.0f);
        }
        draw_text(g, c.family, L"1/" + std::to_wstring(grids[i]), r, 12.5f, sel ? 600 : 500,
                  sel ? pal::accentText : pal::inkSecond, 1);
        c.hits.push_back({id, r});
    }

    draw_text(g, c.family, L"强度", RectF(ix, y + 174.0f, 120.0f, 20.0f), 12.0f, 600, pal::ink, 0);
    const int strengths[4] = {25, 50, 75, 100};
    for (int i = 0; i < 4; ++i) {
        const RectF r(ix + i * (gw + 8.0f), y + 200.0f, gw, 36.0f);
        const std::wstring id = ids::kQuantStrengthPrefix + std::to_wstring(strengths[i]);
        const bool sel = c.m.quantize_strength == strengths[i];
        if (sel) {
            round_fill(g, r, 8.0f, pal::accentSoft);
            round_stroke(g, r, 8.0f, pal::accent, 1.4f);
        } else {
            round_fill(g, r, 8.0f, hovered(c, id) ? pal::softHover : pal::fieldBg);
            round_stroke(g, r, 8.0f, pal::border, 1.0f);
        }
        draw_text(g, c.family, std::to_wstring(strengths[i]) + L"%", r, 12.5f, sel ? 600 : 500,
                  sel ? pal::accentText : pal::inkSecond, 1);
        c.hits.push_back({id, r});
    }

    const RectF note(ix, y + 252.0f, iw, 20.0f);
    draw_text(g, c.family,
              L"当前：1/" + std::to_wstring(c.m.quantize_grid) + L" 网格 · " +
                  std::to_wstring(c.m.quantize_strength) + L"% 强度" +
                  (c.m.quantize_strength < 100 ? L"（保留真实时值，以事件行保存）"
                                               : L"（可写回网格谱）"),
              note, 11.0f, 400, pal::inkDim, 0, true);

    const RectF cancelR(x + w - 26.0f - 88.0f, y + cardH - 52.0f, 88.0f, 34.0f);
    button(c, ids::kQuantCancel, cancelR, L"取消", style_ghost(), 12.0f, 8.0f);
    const RectF applyR(cancelR.X - 10.0f - 96.0f, cancelR.Y, 96.0f, 34.0f);
    button(c, ids::kQuantApply, applyR, L"应用量化", style_primary(), 12.0f, 8.0f);
}

void draw_fold_panel(Ctx& c) {
    if (!c.m.fold_panel_visible || c.m.page != Page::Editor) return;
    Graphics& g = c.g;
    const float w = std::min(620.0f, (float)c.W - 64.0f);
    const float cardH = 292.0f;
    const RectF card = modal_card(c, w, cardH);
    const float x = card.X;
    const float y = card.Y;

    const float ix = x + 26.0f;
    const float iw = w - 52.0f;
    draw_text(g, c.family, L"转换谱面", RectF(ix, y + 18.0f, iw - 80.0f, 28.0f), 16.0f, 600,
              pal::ink, 0);
    draw_text(g, c.family, L"Esc 关闭", RectF(x + w - 26.0f - 80.0f, y + 22.0f, 80.0f, 22.0f),
              10.5f, 400, pal::inkDim, 2);

    const bool folded = c.m.editor_is_folded();
    const bool brick = c.m.editor_is_brick();
    const bool stage = c.m.editor_is_stage();
    const bool defense = c.m.editor_is_defense();
    const bool horiz = c.m.editor_fold_horizontal();
    const std::wstring status = brick
        ? std::wstring(L"当前：布谷接盘谱")
        : (stage
            ? std::wstring(L"当前：布谷传说谱（fold: 3 + stage）")
            : (defense
                ? std::wstring(L"当前：布谷御环谱（fold: 4 + defense）")
                : (folded
                    ? (horiz ? std::wstring(L"当前：折叠谱 · 布谷快跑")
                             : L"当前：折叠谱 · " + std::to_wstring(c.m.editor_fold_keys()) + L" 键")
                    : L"当前：普通 7 键谱")));
    draw_text(g, c.family, status, RectF(ix, y + 50.0f, iw, 20.0f), 12.0f, 600,
              (folded || brick || defense) ? pal::accentText : pal::inkSecond, 0, true);
    draw_text(g, c.family,
              brick ? L"布谷接盘：盘子接住下落音符，软件自动按原音级发键；副本可改 x 头 / 尾，节奏与原始音级不变。"
                    : (stage
                        ? L"布谷传说：三向来音 + 盾牌防御；可改来向（左 / 上 / 右），节奏与原始音级不变，不支持合并长按。"
                        : (defense
                            ? L"布谷御环：圆环四周来音 + 鼠标移动盾牌防御；可改圆周角度 x（0=12 点、顺时针），节奏与原始音级不变。"
                            : (folded ? (horiz ? L"布谷快跑：左侧两键竖排、音符从右向左横向滚动；可改显示轨 / 合并长按，节奏与原始音级不变。"
                                               : L"折叠谱只微调折叠布局：改显示轨 / 合并长按，节奏与原始音级不变；改节奏请到 7 键原谱。")
                                      : L"复制新谱（原名-Nk / 原名-玩法名）并保存，原谱不动；四种玩法与折叠谱可互相转换（以当前谱的 7 键原始数据重新生成，手工调整的显示轨 / 来向 / x 会重置）；布谷传说 / 布谷御环仅接受单声部不重叠谱面。"))),
              RectF(ix, y + 72.0f, iw, 20.0f), 11.0f, 400, pal::inkSecond, 0, true);

    // 键数行：1 键 ~ 6 键（2 键 = 竖向 2K，保持不变）
    draw_text(g, c.family, L"转换为折叠谱（选键数）", RectF(ix, y + 100.0f, iw, 20.0f),
              12.0f, 600, pal::ink, 0);
    const float kw = (iw - 5.0f * 6.0f) / 6.0f;
    for (int i = 0; i < 6; ++i) {
        const RectF r(ix + i * (kw + 6.0f), y + 124.0f, kw, 36.0f);
        const std::wstring id = ids::kFoldKeysPrefix + std::to_wstring(i + 1);
        const bool sel = !c.m.fold_panel_brick && !c.m.fold_panel_stage && !c.m.fold_panel_defense &&
                         !c.m.fold_panel_horiz && c.m.fold_panel_keys == i + 1;
        if (sel) {
            round_fill(g, r, 8.0f, pal::accentSoft);
            round_stroke(g, r, 8.0f, pal::accent, 1.4f);
        } else {
            round_fill(g, r, 8.0f, hovered(c, id) ? pal::softHover : pal::fieldBg);
            round_stroke(g, r, 8.0f, pal::border, 1.0f);
        }
        draw_text(g, c.family, std::to_wstring(i + 1) + L" 键", r, 12.0f, sel ? 600 : 500,
                  sel ? pal::accentText : pal::inkSecond, 1);
        c.hits.push_back({id, r});
    }

    // 玩法模式行：布谷接盘 / 布谷快跑（2 键横移折叠）/ 布谷传说（三向来音 + 盾牌）/ 布谷御环（圆环盾牌）
    draw_text(g, c.family, L"玩法模式（布谷接盘 / 布谷快跑 / 布谷传说 / 布谷御环）",
              RectF(ix, y + 172.0f, iw, 20.0f), 12.0f, 600, pal::ink, 0);
    const wchar_t* modeLabels[4] = {L"布谷接盘", L"布谷快跑", L"布谷传说", L"布谷御环"};
    const float mw = (iw - 3.0f * 6.0f) / 4.0f;
    for (int i = 0; i < 4; ++i) {
        const RectF r(ix + i * (mw + 6.0f), y + 196.0f, mw, 36.0f);
        const int n = i + 1;
        const bool muse = (n == 2);
        const bool brickBtn = (n == 1);
        const bool stageBtn = (n == 3);
        const bool defenseBtn = (n == 4);
        const std::wstring id = muse ? ids::kFoldHoriz2K
                                     : ids::kFoldModePrefix + std::to_wstring(n);
        const bool sel = brickBtn
            ? c.m.fold_panel_brick
            : (muse ? (c.m.fold_panel_horiz && !c.m.fold_panel_brick && !c.m.fold_panel_stage &&
                       !c.m.fold_panel_defense)
                    : ((stageBtn && c.m.fold_panel_stage) || (defenseBtn && c.m.fold_panel_defense)));
        if (sel) {
            round_fill(g, r, 8.0f, pal::accentSoft);
            round_stroke(g, r, 8.0f, pal::accent, 1.4f);
        } else {
            round_fill(g, r, 8.0f, hovered(c, id) ? pal::softHover : pal::fieldBg);
            round_stroke(g, r, 8.0f, pal::border, 1.0f);
        }
        draw_text(g, c.family, modeLabels[i], r, 12.0f, sel ? 600 : 500,
                  sel ? pal::accentText : pal::inkSecond, 1);
        c.hits.push_back({id, r});
    }

    const RectF closeR(x + w - 26.0f - 88.0f, y + cardH - 46.0f, 88.0f, 32.0f);
    button(c, ids::kFoldClose, closeR, L"关闭", style_ghost(), 12.0f, 8.0f);
    const RectF convertR(closeR.X - 10.0f - 128.0f, closeR.Y, 128.0f, 32.0f);
    button(c, ids::kFoldApply, convertR, L"复制并转换", style_primary(), 12.0f, 8.0f);
    const RectF unfoldR(convertR.X - 10.0f - 88.0f, convertR.Y, 88.0f, 32.0f);
    const bool canUnfold = folded || brick || defense;   // 折叠谱 / 布谷快跑 / 布谷传说 / 布谷接盘 / 布谷御环
    ButtonStyle unStyle = canUnfold ? style_secondary() : style_ghost();
    if (!canUnfold) unStyle.text = pal::inkDim;
    button(c, ids::kFoldUnfold, unfoldR, L"还原普通谱", unStyle, 11.5f, 6.0f);
}

void draw_target_picker(Ctx& c) {
    if (!c.m.target_picker_visible || c.m.page != Page::Settings) return;
    Graphics& g = c.g;
    const float w = std::min(660.0f, (float)c.W - 64.0f);
    const float cardH = std::min(560.0f, (float)c.H - 80.0f);
    const RectF card = modal_card(c, w, cardH);
    const float x = card.X;
    const float y = card.Y;

    const float ix = x + 24.0f;
    const float iw = w - 48.0f;
    draw_text(g, c.family, L"选择目标窗口", RectF(ix, y + 18.0f, iw - 90.0f, 26.0f),
              16.0f, 600, pal::ink, 0);
    draw_text(g, c.family, L"Esc 取消", RectF(x + w - 24.0f - 80.0f, y + 22.0f, 80.0f, 22.0f),
              10.5f, 400, pal::inkDim, 2);
    draw_text(g, c.family,
              L"列出当前可见窗口（前台 / 大面积优先）。点一行即加入目标列表，写进 settings.ini。",
              RectF(ix, y + 52.0f, iw, 20.0f), 11.0f, 400, pal::inkDim, 0, true);

    const float listY = y + 82.0f;
    const float listH = cardH - 82.0f - 58.0f;
    const RectF listR(ix, listY, iw, listH);
    round_fill(g, listR, 8.0f, pal::fieldBg);
    const float rowH = 40.0f;
    const int count = (int)c.m.window_picks.size();
    // 底部预留 18px 给「共 N 个窗口」提示，滚到底时最后一行不被提示压住
    const float contentH = 8.0f + count * rowH + (count > 0 ? 18.0f : 0.0f);
    const float maxScroll = std::max(0.0f, contentH - listH);
    c.m.target_pick_scroll_max = maxScroll;
    const float scroll = std::max(0.0f, std::min(c.m.target_pick_scroll, maxScroll));
    // 列表可滚动：只绘制与可视区相交的行，行命中矩形按可视区裁剪；行 ID 保留真实索引，
    // 滚动后点击仍对应原窗口。
    const int firstRow = (int)std::floor(scroll / rowH);
    const int lastRow = std::min(count - 1, (int)std::floor((scroll + listH) / rowH));
    Region listClip(Rect((INT)ix, (INT)listY, (INT)std::ceil(iw), (INT)std::ceil(listH)));
    g.SetClip(&listClip);
    for (int i = std::max(0, firstRow); i <= lastRow; ++i) {
        const WindowPickItem& it = c.m.window_picks[(size_t)i];
        const RectF rr(ix + 4.0f, listY + 4.0f + i * rowH - scroll, iw - 24.0f, rowH - 3.0f);
        const std::wstring id = ids::kPickRowPrefix + std::to_wstring(i);
        if (hovered(c, id)) {
            round_fill(g, rr, 6.0f, pal::accentSoft);
            round_stroke(g, rr, 6.0f, pal::accent, 1.2f);
        }
        std::wstring label = it.exe.empty() ? it.title : (it.exe + L" · " + it.title);
        if (label.empty()) label = it.cls;
        if (label.size() > 46) label = label.substr(0, 46) + L"…";
        draw_text(g, c.family, label, RectF(rr.X + 10.0f, rr.Y + 2.0f, rr.Width - 90.0f, 20.0f),
                  11.5f, 500, pal::ink, 0, true);
        draw_text(g, c.family,
                  std::to_wstring(it.w) + L"×" + std::to_wstring(it.h) +
                      (it.foreground ? L" · 前台" : L"") + (it.cls.empty() ? L"" : L" · " + it.cls),
                  RectF(rr.X + 10.0f, rr.Y + 20.0f, rr.Width - 20.0f, 16.0f),
                  10.0f, 400, pal::inkDim, 0, true);
        const float visTop = std::max(rr.Y, listY);
        const float visBot = std::min(rr.Y + rr.Height, listY + listH);
        if (visBot > visTop)
            c.hits.push_back({id, RectF(rr.X, visTop, rr.Width, visBot - visTop)});
    }
    g.ResetClip();

    // 滚动条（列表右侧）：轨道 + 滑块，可滚轮或拖动查看全部窗口
    draw_scrollbar(c, ids::kPickScroll, listR.GetRight() - 10.0f, listY + 4.0f,
                   listH - 8.0f, listH, contentH, scroll, maxScroll);

    if (count == 0) {
        draw_text(g, c.family, L"没有可选择的窗口（最小化 / 不可见 / 过小的窗口已排除）。",
                  RectF(ix + 12.0f, listY + 12.0f, iw - 24.0f, 30.0f),
                  11.0f, 400, pal::inkDim, 0, true);
    } else if (maxScroll > 0.5f) {
        draw_text(g, c.family,
                  L"共 " + std::to_wstring(count) + L" 个窗口 · 滚轮或拖动右侧滚动条查看全部",
                  RectF(ix, listY + listH - 20.0f, iw - 4.0f, 18.0f), 10.0f, 400, pal::inkDim, 2, true);
    }

    const RectF cancelR(x + w - 24.0f - 88.0f, y + cardH - 48.0f, 88.0f, 34.0f);
    button(c, ids::kPickCancel, cancelR, L"取消", style_ghost(), 12.0f);
    draw_text(g, c.family, L"取前台窗口另存为自定义目标：",
              RectF(ix, y + cardH - 44.0f, 220.0f, 30.0f), 10.5f, 400, pal::inkDim, 0, true);
    button(c, ids::kPickForeground, RectF(ix + 224.0f, y + cardH - 48.0f, 132.0f, 34.0f),
           L"拾取当前前台", style_secondary(), 11.5f);
}

// ---------------------------------------------------------------- 自动弹奏风险告知弹窗
namespace {
struct NoticeStyle {
    float px;
    int weight;
    float lh;
    Color col;
};

NoticeStyle risk_notice_style(int kind) {
    switch (kind) {
    case 1: return {15.0f, 700, 30.0f, pal::danger};
    case 2: return {13.5f, 700, 27.0f, pal::ink};
    case 3: return {12.5f, 500, 22.0f, pal::inkSecond};
    case 4: return {11.5f, 400, 24.0f, pal::inkDim};
    default: return {12.5f, 400, 22.0f, pal::inkSecond};
    }
}

struct RiskLine {
    std::wstring text;
    int kind;
    float h;
};

// 正文区矩形（绘制与滚动上限共用同一套卡片几何）
RectF risk_body_rect(int W, int H) {
    const float w = std::min(760.0f, (float)W - 56.0f);
    const float cardH = std::min(588.0f, (float)H - 56.0f);
    const float x = ((float)W - w) * 0.5f;
    const float y = ((float)H - cardH) * 0.5f;
    const float ix = x + 28.0f;
    const float iw = w - 56.0f;
    return RectF(ix, y + 70.0f, iw - 18.0f, cardH - 70.0f - 92.0f);
}

// 每段折行并记录样式高度（绘制与滚动范围共用同一份排版）
std::vector<RiskLine> risk_layout_lines(Ctx& c, const RectF& body) {
    std::vector<RiskLine> laid;
    const float bodyW = body.Width - 28.0f;
    for (const studio::NoticeLine& nl : studio::risk_notice_lines()) {
        const NoticeStyle st = risk_notice_style(nl.kind);
        const float indent = (nl.kind == 3) ? 16.0f : 0.0f;
        const std::vector<std::wstring> rows =
            wrap_lines(c.g, c.family, nl.text, st.px, st.weight, bodyW - indent, 64);
        for (size_t r = 0; r < rows.size(); ++r) {
            const std::wstring txt = (nl.kind == 3 && r == 0) ? L"• " + rows[r] : rows[r];
            laid.push_back({txt, nl.kind, st.lh});
        }
        laid.push_back({L"", 0, nl.kind == 1 ? 6.0f : 10.0f});   // 段间距
    }
    return laid;
}

float risk_max_scroll(const std::vector<RiskLine>& laid, const RectF& body) {
    float totalH = 14.0f;
    for (const RiskLine& ln : laid) totalH += ln.h;
    return std::max(0.0f, totalH - body.Height);
}
} // namespace

// 外壳在绘制前调用：按当前字号/宽度同步滚动上限并夹紧当前滚动量，
// draw_risk_dialog 本身只读模型状态。
void sync_risk_scroll(Ctx& c) {
    if (!c.m.risk_dialog_visible) return;
    const RectF body = risk_body_rect(c.W, c.H);
    const float maxScroll = risk_max_scroll(risk_layout_lines(c, body), body);
    c.m.risk_scroll_max = maxScroll;
    if (c.m.risk_scroll < 0.0f) c.m.risk_scroll = 0.0f;
    if (c.m.risk_scroll > maxScroll) c.m.risk_scroll = maxScroll;
}

void draw_risk_dialog(Ctx& c) {
    if (!c.m.risk_dialog_visible) return;
    Graphics& g = c.g;
    const float w = std::min(760.0f, (float)c.W - 56.0f);
    const float cardH = std::min(588.0f, (float)c.H - 56.0f);
    ModalCardStyle cardStyle;
    cardStyle.dim = Color(150, 12, 18, 32);
    cardStyle.shadow_dx = 5.0f;
    cardStyle.shadow_dy = 7.0f;
    cardStyle.shadow = Color(60, 10, 15, 26);
    const RectF card = modal_card(c, w, cardH, cardStyle);
    const float x = card.X;
    const float y = card.Y;

    const float ix = x + 28.0f;
    const float iw = w - 56.0f;

    // 红色警示标题
    draw_icon(g, Icon::Warning, RectF(ix, y + 24.0f, 22.0f, 22.0f), pal::danger, 2.0f);
    draw_text(g, c.family, L"自动弹奏 · 风险告知",
              RectF(ix + 32.0f, y + 21.0f, iw - 140.0f, 28.0f), 17.0f, 700, pal::danger, 0, true);
    const std::wstring ver = L"v" + studio::kAppVersion;
    draw_text(g, c.family, ver, RectF(x + w - 28.0f - 72.0f, y + 24.0f, 72.0f, 22.0f),
              10.5f, 500, pal::inkDim, 2);
    divider(c, ix, ix + iw, y + 58.0f);

    // ---- 正文区（裁剪 + 滚动）----
    const RectF body = risk_body_rect(c.W, c.H);
    const float bodyH = body.Height;
    round_fill(g, body, 8.0f, pal::fieldBg);

    // 折行与滚动上限由共享布局函数生成（外壳已先 sync_risk_scroll 同步模型，绘制保持只读）
    const std::vector<RiskLine> laid = risk_layout_lines(c, body);
    const float maxScroll = risk_max_scroll(laid, body);
    const float scroll = std::max(0.0f, std::min(c.m.risk_scroll, maxScroll));

    // 裁剪到正文区绘制可见行
    Region clip(Rect((INT)body.X, (INT)body.Y, (INT)body.Width, (INT)body.Height));
    g.SetClip(&clip);
    float cy = body.Y + 12.0f - scroll;
    for (const RiskLine& ln : laid) {
        if (cy + ln.h >= body.Y && cy <= body.Y + body.Height && !ln.text.empty()) {
            const NoticeStyle st = risk_notice_style(ln.kind);
            draw_text(g, c.family, ln.text, RectF(body.X + 14.0f, cy, body.Width - 28.0f, ln.h),
                      st.px, st.weight, st.col, 0, false);
        }
        cy += ln.h;
    }
    g.ResetClip();

    // 滚动条（右侧）：轨道 + 滑块
    draw_scrollbar(c, ids::kRiskScroll, body.GetRight() - 10.0f, body.Y + 4.0f,
                   body.Height - 8.0f, bodyH, maxScroll + bodyH, scroll, maxScroll);

    // ---- 底部：条件提示 + 按钮 ----
    const float by = y + cardH - 74.0f;
    divider(c, ix, ix + iw, by - 12.0f);
    const unsigned long long elapsed = c.now_ms > (double)c.m.risk_open_ms
                                           ? (unsigned long long)(c.now_ms - (double)c.m.risk_open_ms)
                                           : 0ULL;
    const bool timeOk = elapsed >= 3000ULL;
    const bool atBottom = c.m.risk_at_bottom();
    const bool canAck = timeOk && atBottom;

    std::wstring hint;
    if (!atBottom && !timeOk)
        hint = L"请向下阅读至底部，并等待 3 秒后方可确认";
    else if (!atBottom)
        hint = L"请向下滚动阅读至底部后再确认";
    else if (!timeOk)
        hint = L"请稍候 " + std::to_wstring((3000ULL - elapsed + 999ULL) / 1000ULL) + L" 秒";
    else
        hint = L"你已阅读全部内容，可自行决定是否授权";
    draw_text(g, c.family, hint, RectF(ix, by, iw - 220.0f, 40.0f), 11.5f, 500,
              canAck ? pal::success : pal::warning, 0, true);

    const RectF cancelR(x + w - 28.0f - 96.0f, by, 96.0f, 40.0f);
    button(c, ids::kRiskCancel, cancelR, L"取消", style_ghost(), 12.5f, 9.0f);
    const RectF ackR(cancelR.X - 12.0f - 152.0f, by, 152.0f, 40.0f);
    if (canAck) {
        button(c, ids::kRiskAck, ackR, L"我已知晓 · 授权", style_danger(), 12.5f, 9.0f);
    } else {
        round_fill(g, ackR, 9.0f, pal::softBg);
        round_stroke(g, ackR, 9.0f, pal::border, 1.0f);
        draw_text(g, c.family, L"我已知晓 · 授权", ackR, 12.5f, 600, pal::inkDim, 1);
    }
}

// ---------------------------------------------------------------- 启动欢迎弹窗
void draw_welcome(Ctx& c) {
    if (!c.m.welcome_visible) return;
    Graphics& g = c.g;
    const float w = std::min(560.0f, (float)c.W - 56.0f);
    const float h = std::min(396.0f, (float)c.H - 56.0f);
    ModalCardStyle cardStyle;
    cardStyle.dim = Color(170, 18, 24, 36);
    cardStyle.shadow_dx = 5.0f;
    cardStyle.shadow_dy = 7.0f;
    cardStyle.shadow = Color(60, 10, 15, 26);
    const RectF card = modal_card(c, w, h, cardStyle);
    const float x = card.X;
    const float y = card.Y;

    const float ix = x + 30.0f;
    const float iw = w - 60.0f;

    round_fill(g, RectF(ix, y + 24.0f, 40.0f, 40.0f), 12.0f, pal::accentSoft);
    draw_icon(g, Icon::Music, RectF(ix + 10.0f, y + 34.0f, 20.0f, 20.0f), pal::accentText, 2.0f);
    draw_text(g, c.family, L"布谷音盒",
              RectF(ix + 52.0f, y + 22.0f, iw - 52.0f, 28.0f), 19.0f, 700, pal::ink, 0, true);
    draw_text(g, c.family, L"BuguBox v" + studio::kAppVersion + L" · 非官方粉丝工具",
              RectF(ix + 52.0f, y + 50.0f, iw - 52.0f, 18.0f), 11.5f, 400, pal::inkDim, 0, true);
    divider(c, ix, ix + iw, y + 78.0f);

    const RectF notice(ix, y + 94.0f, iw, 64.0f);
    round_fill(g, notice, 10.0f, pal::warningSoft);
    round_stroke(g, notice, 10.0f, rgb(240, 214, 166), 1.0f);
    draw_text(g, c.family, L"本软件免费开源，没有付费版本，作者从未销售本软件。",
              RectF(ix + 14.0f, y + 103.0f, iw - 28.0f, 22.0f), 11.5f, 600, pal::ink, 0, true);
    draw_text(g, c.family, L"若为付费购买，请立即申请退款并举报卖家。",
              RectF(ix + 14.0f, y + 128.0f, iw - 28.0f, 22.0f), 11.5f, 600, pal::ink, 0, true);

    draw_text(g, c.family, L"三步上手", RectF(ix, y + 176.0f, iw, 22.0f), 13.0f, 700, pal::ink, 0);
    const wchar_t* steps[3] = {
        L"1. 在谱面库导入 .xbgd / MIDI / JSON，或选择已有谱面。",
        L"2. 进入编辑器改键位、整理音符；多键折叠会生成副本。",
        L"3. 点「开始跟弹」先对齐，再按播放键；自动弹奏需授权。",
    };
    for (int i = 0; i < 3; ++i)
        draw_text(g, c.family, steps[i], RectF(ix, y + 206.0f + i * 30.0f, iw, 24.0f),
                  12.0f, 400, pal::inkSecond, 0, true);
    draw_text(g, c.family, L"自动弹奏需先在[设置-玩法与判定]中阅读风险告知并授权",
              RectF(ix, y + 302.0f, iw, 18.0f), 10.5f, 400, pal::inkDim, 0, true);

    divider(c, ix, ix + iw, y + h - 66.0f);
    const float linkW = std::min(96.0f, (iw - 112.0f - 3.0f * 8.0f) / 3.0f);
    const float linkY = y + h - 52.0f;
    const ButtonStyle linkStyle = style_secondary();
    button(c, ids::kWelcomeHome, RectF(ix, linkY, linkW, 36.0f),
           L"B站主页", linkStyle, 13.0f, 9.0f);
    button(c, ids::kWelcomeSponsor, RectF(ix + linkW + 8.0f, linkY, linkW, 36.0f),
           L"爱发电", linkStyle, 13.0f, 9.0f);
    button(c, ids::kWelcomeDownload, RectF(ix + 2.0f * (linkW + 8.0f), linkY, linkW, 36.0f),
           L"下载页", linkStyle, 13.0f, 9.0f);
    ButtonStyle okStyle = style_primary();
    okStyle.bg = pal::success;
    okStyle.hover_bg = rgb(38, 140, 90);
    okStyle.border = pal::success;
    okStyle.text = pal::white;
    button(c, ids::kWelcomeOk, RectF(x + w - 30.0f - 112.0f, y + h - 52.0f, 112.0f, 36.0f),
           L"知道了", okStyle, 12.5f, 9.0f);
}


} // namespace ui
} // namespace studio

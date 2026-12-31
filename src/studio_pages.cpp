// studio_pages.cpp —— Studio 主界面外壳（侧栏 / 页头 / toast）与谱面选择页
//
// 页面层只负责"按当前模型状态把界面画出来，并把可点击区域登记到 c.hits"；
// 点击后的状态迁移由 studio_shell.cpp 统一分发。
// 编辑页 / 设置页 / 弹窗绘制分别见 studio_pages_editor.cpp、studio_pages_settings.cpp、
// studio_pages_modals.cpp；共享工具见 studio_pages_common.h。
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
namespace {
// ---------------------------------------------------------------- 外壳
void nav_item(Ctx& c, const std::wstring& id, const std::wstring& label, Icon ic,
              float y, bool active) {
    const RectF r(16.0f, y, (float)kSidebarW - 32.0f, 46.0f);
    const bool hov = hovered(c, id);
    if (active) round_fill(c.g, r, 10.0f, pal::sidebarAct);
    else if (hov) round_fill(c.g, r, 10.0f, pal::sidebarHov);
    if (active) round_fill(c.g, RectF(16.0f, y + 13.0f, 3.0f, 20.0f), 1.5f, pal::sidebarIconAct);
    const Color ic_col = active ? pal::sidebarIconAct
                                : (hov ? rgb(214, 223, 238) : pal::sidebarText);
    draw_icon(c.g, ic, RectF(16.0f + 17.0f, y + 14.0f, 18.0f, 18.0f), ic_col, 1.7f);
    draw_text(c.g, c.family, label, RectF(16.0f + 46.0f, y, 140.0f, 46.0f),
              active ? 13.5f : 13.0f, active ? 600 : 500,
              active ? pal::white : (hov ? rgb(228, 234, 245) : pal::sidebarText), 0, false);
    c.hits.push_back({id, r});
}

void draw_sidebar(Ctx& c) {
    Graphics& g = c.g;
    SolidBrush sidebarBrush(pal::sidebarBg);
    g.FillRectangle(&sidebarBrush, 0.0f, 0.0f, (float)kSidebarW, (float)c.H);

    // 品牌区
    gray_mix(g, RectF(24.0f, 26.0f, 36.0f, 36.0f), 10.0f,
             rgb(90, 140, 250), rgb(52, 98, 224));
    draw_icon(g, Icon::Music, RectF(32.0f, 34.0f, 20.0f, 20.0f), pal::white, 1.9f);
    draw_text(g, c.family, L"布谷音盒", RectF(70.0f, 22.0f, 140.0f, 22.0f), 15.5f, 600, pal::white, 0);
    draw_text(g, c.family, L"B U G U B O X", RectF(71.0f, 45.0f, 140.0f, 14.0f), 9.0f, 600,
              pal::sidebarDim, 0);

    // 导航
    draw_text(g, c.family, L"工作台", RectF(28.0f, 108.0f, 140.0f, 16.0f), 10.5f, 600,
              pal::sidebarDim, 0);
    nav_item(c, ids::kNavLibrary, L"谱面选择", Icon::Library, 134.0f, c.m.page == Page::Library);
    nav_item(c, ids::kNavEditor, L"谱面编辑", Icon::Editor, 188.0f, c.m.page == Page::Editor);
    nav_item(c, ids::kNavSettings, L"设置", Icon::Settings, 242.0f, c.m.page == Page::Settings);

    // 底部状态卡：与设置「版本与状态」卡一致——有新版本时点击跳转 Releases；
    // 其余状态（已是最新 / 检查失败 / 未检查）点击只触发一次手动检查
    const float cy = (float)c.H - 128.0f;
    const RectF card(16.0f, cy, 196.0f, 96.0f);
    const bool cardHov = hovered(c, ids::kSideUpdate);
    round_fill(g, card, 12.0f, cardHov ? pal::sidebarAct : pal::sidebarItem);
    fill_circle(g, 34.0f, cy + 24.0f, 4.0f, pal::success);
    draw_text(g, c.family, L"跟弹 · 编谱", RectF(46.0f, cy + 10.0f, 150.0f, 28.0f),
              12.0f, 600, rgb(233, 238, 247), 0);
    const UpdateStatusView uv = update_status_view(c.m.update_state);
    const Color status_col = update_status_color(uv.tone, true, cardHov);
    draw_text(g, c.family, uv.text, RectF(28.0f, cy + 42.0f, 180.0f, 18.0f),
              10.5f, uv.weight, status_col, 0);
    divider(c, 28.0f, 200.0f, cy + 66.0f);
    draw_text(g, c.family, L"v" + studio::kAppVersion + L" · 简体中文", RectF(28.0f, cy + 70.0f, 170.0f, 16.0f),
              10.0f, 400, rgb(96, 110, 134), 0);
    c.hits.push_back({ids::kSideUpdate, card});
}

void draw_toast(Ctx& c) {
    if (c.m.toast.empty()) return;
    const float px = 12.5f;
    const float tw = text_w(c.g, c.family, c.m.toast, px, 500);
    const float maxw = (float)c.W - (float)kSidebarW - 72.0f;
    const float w = std::min(tw + 48.0f, maxw);
    const float x = (float)kSidebarW + ((float)(c.W - kSidebarW) - w) * 0.5f;
    const RectF r(x, (float)c.H - 64.0f, w, 38.0f);
    round_fill(c.g, r, 19.0f, rgb(31, 38, 51));
    fill_circle(c.g, r.X + 18.0f, r.Y + 19.0f, 3.0f, rgb(122, 160, 255));
    draw_text(c.g, c.family, c.m.toast, RectF(r.X + 29.0f, r.Y, w - 42.0f, 38.0f),
              px, 500, pal::white, 0, true);
}

} // namespace

namespace {
// ---------------------------------------------------------------- 谱面选择
// 评分徽标颜色：金色 S / 银色 S / A 绿 / B 蓝 / C 灰。
Color rating_ink(chart_rating::Grade g) {
    switch (g) {
    case chart_rating::Grade::SGold:   return rgb(196, 139, 10);
    case chart_rating::Grade::SSilver: return rgb(112, 124, 145);
    case chart_rating::Grade::A:       return rgb(42, 148, 97);
    case chart_rating::Grade::B:       return rgb(61, 111, 232);
    case chart_rating::Grade::C:       return rgb(120, 130, 148);
    default:                           return pal::inkSecond;
    }
}

// 缩略图内容：已评分谱面把音符换成评分字母（S 金/银、A/B/C），
// 未评分保持音符图标，草稿保持加号。图标尺寸 / 描边由两处调用各自给出。
void draw_chart_thumb_art(Ctx& c, const RectF& th, const ChartSummary& ch,
                          float icon_size, float stroke, const Color& icon_color) {
    if (!ch.draft && chart_rating::rated(ch.rating)) {
        draw_text(c.g, c.family, chart_rating::label(ch.rating),
                  RectF(th.X, th.Y - 0.5f, th.Width, th.Height), th.Height * 0.54f, 700,
                  rating_ink(ch.rating), 1, false);
        return;
    }
    draw_icon(c.g, ch.draft ? Icon::Plus : Icon::Music,
              RectF(th.X + (th.Width - icon_size) * 0.5f,
                    th.Y + (th.Height - icon_size) * 0.5f, icon_size, icon_size),
              icon_color, stroke);
}

// 乐器胶囊配色：竖笛蓝色 / 吉他橙色（列表行与详情卡共用）
void instrument_pill_style(const std::wstring& raw, Color& bg, Color& fg) {
    const std::wstring low = xg::w_lower(raw);
    if (low == L"guitar") {
        bg = rgb(255, 239, 214);
        fg = rgb(155, 85, 24);
    } else if (low == L"recorder" || low.empty()) {
        bg = rgb(227, 242, 255);
        fg = rgb(40, 99, 153);
    } else {
        bg = pal::softBg;
        fg = pal::inkSecond;
    }
}

void draw_chart_row(Ctx& c, const RectF& row, int global_idx, const ChartSummary& ch) {
    const std::wstring id = ids::kChartPrefix + std::to_wstring(global_idx);
    const bool selected = c.m.selected_chart() == global_idx;
    const bool hov = hovered(c, id);
    if (selected) {
        round_fill(c.g, row, 10.0f, pal::accentSoft);
        round_stroke(c.g, row, 10.0f, pal::accentSoftB, 1.0f);
        round_fill(c.g, RectF(row.X, row.Y + 16.0f, 3.0f, row.Height - 32.0f), 1.5f, pal::accent);
    } else if (hov) {
        round_fill(c.g, row, 10.0f, pal::rowHover);
    }

    // 缩略图
    const RectF th(row.X + 14.0f, row.Y + 11.0f, 42.0f, 42.0f);
    const Color lc = ch.draft ? pal::inkDim : pal::lane[ch.accent % 7];
    round_fill(c.g, th, 11.0f, mixc(lc, pal::white, 0.16f));
    draw_chart_thumb_art(c, th, ch, 20.0f, 1.8f,
                         ch.draft ? pal::inkSecond : mixc(lc, pal::ink, 0.72f));

    // 右侧标签与箭头
    const float chx = row.X + row.Width - 28.0f;
    draw_icon(c.g, Icon::ChevronRight, RectF(chx, row.Y + 24.0f, 16.0f, 16.0f), pal::inkDim, 1.6f);
    float tag_left = chx - 8.0f;
    // 右侧改为乐器胶囊（竖笛 / 吉他）：内置曲目均为竖笛，导入谱按识别出的音色显示；
    // 草稿未入库，仍保留「草稿」标注。
    if (ch.draft && !ch.tags.empty()) {
        const std::wstring& tag = ch.tags.front();
        const float pw = pill_w(c.g, c.family, tag, 10.5f, 500);
        const RectF pr(tag_left - pw, row.Y + (row.Height - 22.0f) * 0.5f, pw, 22.0f);
        draw_pill(c.g, c.family, pr, tag, pal::softBg, pal::inkSecond, 10.5f, 500);
        tag_left = pr.X - 8.0f;
    } else if (!ch.draft) {
        const bool guitar = xg::w_lower(ch.instrument) == L"guitar";
        const std::wstring label = guitar ? L"吉他" : L"竖笛";
        Color bg = pal::softBg, fg = pal::inkSecond;
        instrument_pill_style(guitar ? L"guitar" : L"recorder", bg, fg);
        const float pw = pill_w(c.g, c.family, label, 10.5f, 600);
        const RectF pr(tag_left - pw, row.Y + (row.Height - 22.0f) * 0.5f, pw, 22.0f);
        draw_pill(c.g, c.family, pr, label, bg, fg, 10.5f, 600);
        tag_left = pr.X - 8.0f;
    }

    // 标题与元数据
    const float tx = row.X + 70.0f;
    const float tw = std::max(40.0f, tag_left - tx);
    draw_text(c.g, c.family, ch.title, RectF(tx, row.Y + 9.0f, tw, 22.0f), 13.5f, 600,
              pal::ink, 0, true);
    draw_text(c.g, c.family, meta_line(ch), RectF(tx, row.Y + 32.0f, tw, 18.0f), 11.5f, 400,
              pal::inkDim, 0, true);

    c.hits.push_back({id, row});
}

void draw_library_detail(Ctx& c, const RectF& card) {
    round_fill(c.g, card, 14.0f, pal::card);
    round_stroke(c.g, card, 14.0f, pal::border, 1.0f);
    const float dx = card.X + 22.0f;
    const float dw = card.Width - 44.0f;
    const ChartSummary* sel = c.m.selected_summary();
    if (!sel) {
        draw_text(c.g, c.family, L"没有选中的谱面", RectF(card.X, card.Y + card.Height * 0.42f,
                  card.Width, 24.0f), 14.0f, 600, pal::inkSecond, 1);
        draw_text(c.g, c.family, L"清空搜索词或切换筛选条件后再试",
                  RectF(card.X + 20.0f, card.Y + card.Height * 0.42f + 28.0f, card.Width - 40.0f, 20.0f),
                  11.5f, 400, pal::inkDim, 1);
        return;
    }
    const ChartSummary& ch = *sel;

    // 标题区：右侧两列操作（2×2）——右列「删除」「收藏」，左列「转为 MIDI」「转为 JSON」快捷导出；
    // 内置谱面同样可删，标签在来源行照常显示。
    const float actW = 58.0f;
    const float convGap = 8.0f;
    const float convW = 96.0f;
    const RectF actR(card.GetRight() - 22.0f - actW, card.Y + 22.0f, actW, 28.0f);
    button(c, ids::kLibDelete, actR, L"删除", style_danger(), 11.5f, 8.0f);
    // 收藏按钮：放在删除正下方，与删除同宽；普通谱与折叠谱都可收藏。
    const RectF favR(actR.X, actR.GetBottom() + 8.0f, actW, 26.0f);
    button(c, ids::kLibFavorite, favR, ch.favorite ? L"已收藏" : L"收藏",
           ch.favorite ? style_soft() : style_secondary(), 11.5f, 8.0f);
    // 快捷导出：直接使用当前选中谱面，省去设置页里再选 .xbgd 的步骤。
    const RectF midiR(actR.X - convGap - convW, actR.Y, convW, actR.Height);
    button(c, ids::kLibConvertMidi, midiR, L"转为 MIDI", style_secondary(), 11.5f, 8.0f);
    const RectF jsonR(midiR.X, favR.Y, convW, favR.Height);
    button(c, ids::kLibConvertJson, jsonR, L"转为 JSON", style_secondary(), 11.5f, 8.0f);
    const float reserveW = actW + convGap + convW + 10.0f;

    const RectF th(dx, card.Y + 22.0f, 54.0f, 54.0f);
    const Color lc = ch.draft ? pal::inkDim : pal::lane[ch.accent % 7];
    round_fill(c.g, th, 14.0f, mixc(lc, pal::white, 0.16f));
    draw_chart_thumb_art(c, th, ch, 24.0f, 1.9f,
                         ch.draft ? pal::inkSecond : mixc(lc, pal::ink, 0.72f));
    const float textW = std::max(40.0f, dw - 68.0f - reserveW);
    draw_text(c.g, c.family, ch.title, RectF(dx + 68.0f, card.Y + 20.0f, textW, 28.0f),
              18.0f, 600, pal::ink, 0, true);
    draw_text(c.g, c.family, ch.source, RectF(dx + 68.0f, card.Y + 50.0f, textW, 18.0f),
              11.5f, 400, pal::inkDim, 0, true);

    // 内容区按可用高度自上而下排布（底部提示 / 按钮固定贴底）。
    // 所有已入库谱面（非草稿）依次显示：乐器胶囊 + 五颗难度星（点亮数 = 难度，0 = 五颗空白星）、
    // 谱面作者行（MIDI 导入没有元信息时在该位置提示「※ mid导入没有有效信息」）、
    // 歌曲出处行、统计、标签、说明。草稿保持仅统计 / 标签 / 简介。
    const bool midi_meta = ch.midi_import;
    const float hintTop = card.GetBottom() - 132.0f;   // 说明区底部边界（按钮上方留白）
    float y = card.Y + 84.0f;
    // 所有谱面（含草稿）都显示乐器 / 草稿胶囊与难度星行
    {
        {
            // 第一行：乐器胶囊（吉他橙色 / 竖笛蓝色；MIDI、本地谱默认竖笛；草稿显示灰色「草稿」）
            // + 五颗五角星（点亮数 = 难度 0..5，未标注 / MIDI / 草稿默认五颗空白星）
            float x = dx;
            const bool guitar = xg::w_lower(ch.instrument) == L"guitar";
            const std::wstring label = ch.draft ? L"草稿" : (guitar ? L"吉他" : L"竖笛");
            Color bg = pal::softBg, fg = pal::inkSecond;
            if (!ch.draft)
                instrument_pill_style(guitar ? L"guitar" : L"recorder", bg, fg);
            const float pw = pill_w(c.g, c.family, label, 11.0f, 600);
            draw_pill(c.g, c.family, RectF(x, y, pw, 24.0f), label, bg, fg, 11.0f, 600);
            x += pw + 10.0f;
            const int lit = ch.draft ? 0 : std::max(0, std::min(5, ch.difficulty));
            for (int i = 0; i < 5; ++i) {
                const Color col = i < lit ? rgb(255, 210, 94) : rgb(226, 232, 240);
                PointF pts[10];
                const float cx = x + 7.0f + (float)i * 16.0f;
                const float cy = y + 12.0f;
                for (int k = 0; k < 10; ++k) {
                    const float rad = (k % 2 == 0) ? 6.5f : 2.7f;
                    const float a = -3.14159265f / 2.0f + (float)k * 3.14159265f / 5.0f;
                    pts[k] = PointF(cx + std::cos(a) * rad, cy + std::sin(a) * rad);
                }
                SolidBrush sb(col);
                c.g.FillPolygon(&sb, pts, 10);
            }
            y += 24.0f + 8.0f;
        }
        if (!ch.author.empty()) {
            draw_text(c.g, c.family, L"谱面作者：" + ch.author, RectF(dx, y, dw, 18.0f), 11.5f, 400,
                      pal::inkSecond, 0, true);
            y += 19.0f;
        } else if (midi_meta) {
            // MIDI 导入没有作者 / 难度 / 出处等元信息：在谱面作者所在行给出提示
            draw_text(c.g, c.family, L"※ mid导入没有有效信息", RectF(dx, y, dw, 18.0f),
                      11.5f, 400, pal::inkSecond, 0, true);
            y += 19.0f;
        }
        if (!ch.subtitle.empty()) {
            const std::vector<std::wstring> sub =
                wrap_text_cached(c.g, c.family, L"歌曲出处：" + ch.subtitle, 11.5f, 400, dw, 2);
            for (size_t i = 0; i < sub.size(); ++i)
                draw_text(c.g, c.family, sub[i], RectF(dx, y + (float)i * 17.0f, dw, 17.0f), 11.5f,
                          400, pal::inkSecond, 0, false);
            y += (float)sub.size() * 17.0f;
        }
        y += 10.0f;
    }

    // 统计块
    const float statsH = 78.0f, tagH = 24.0f, gapS = 10.0f, gapT = 12.0f;
    const RectF st(dx, y, dw, statsH);
    round_fill(c.g, st, 12.0f, pal::softBg);
    const float colW = dw / 3.0f;
    const std::wstring vals[3] = {
        std::to_wstring(ch.note_count),
        ch.draft ? L"—" : std::to_wstring(ch.bpm),
        format_duration(ch.duration_sec),
    };
    const wchar_t* labs[3] = {L"音符数", L"BPM", L"时长"};
    for (int i = 0; i < 3; ++i) {
        const float cx = dx + colW * i + 14.0f;
        if (i > 0) {
            Pen pen(pal::border, 1.0f);
            c.g.DrawLine(&pen, dx + colW * i, st.Y + 18.0f, dx + colW * i, st.GetBottom() - 18.0f);
        }
        draw_text(c.g, c.family, labs[i], RectF(cx, st.Y + 11.0f, colW - 20.0f, 16.0f),
                  10.5f, 400, pal::inkDim, 0);
        draw_text(c.g, c.family, vals[i], RectF(cx, st.Y + 30.0f, colW - 20.0f, 30.0f),
                  17.0f, 600, pal::ink, 0);
    }
    y += statsH + gapS;

    // 标签（最多排满一行；JSON 导入为「导入」+ 自带标签）
    float tagX = dx;
    bool drew_tag = false;
    for (size_t i = 0; i < ch.tags.size(); ++i) {
        if (ch.draft && ch.tags[i] == L"草稿") continue;   // 草稿胶囊已在首行显示，避免重复
        const float pw = pill_w(c.g, c.family, ch.tags[i], 11.0f, 500);
        if (tagX + pw > dx + dw) break;
        draw_pill(c.g, c.family, RectF(tagX, y, pw, tagH), ch.tags[i],
                  pal::softBg, pal::inkSecond, 11.0f, 500);
        tagX += pw + 8.0f;
        drew_tag = true;
    }
    if (drew_tag) y += tagH + gapT;

    // 说明 / 简介：移至标签下方；普通谱最多两行，JSON 说明按剩余高度折行（最多 6 行，超出以 … 截断）
    {
        const bool labeled = !ch.notes_text.empty();
        const std::wstring& desc = labeled ? ch.notes_text : ch.description;
        const float avail = std::max(19.0f, hintTop - 8.0f - y);
        const int room = std::max(1, (int)std::floor(avail / 19.0f));
        const int max_lines = labeled ? std::min(6, room) : std::min(2, room);
        const std::wstring text = labeled ? L"说明：" + desc : desc;
        const std::vector<std::wstring> lines =
            wrap_text_cached(c.g, c.family, text, 12.0f, 400, dw, max_lines);
        for (size_t i = 0; i < lines.size(); ++i)
            draw_text(c.g, c.family, lines[i], RectF(dx, y + (float)i * 19.0f, dw, 21.0f), 12.0f,
                      400, pal::inkSecond, 0, false);
    }

    // 底部操作区（固定贴底）
    const float btnX = dx;
    const float btnW = dw;
    const RectF editR(btnX, card.GetBottom() - 22.0f - 42.0f, btnW, 42.0f);
    icon_button(c, ids::kLibEdit, editR, Icon::Editor, L"进入编辑器", style_primary(), 13.0f);
    const RectF playR(btnX, editR.Y - 10.0f - 40.0f, btnW, 40.0f);
    icon_button(c, ids::kLibPlay, playR, Icon::Play, L"开始跟弹", style_secondary(), 12.5f);
}

} // namespace

// 偏移量的统一显示格式（设置页步进器与外壳 toast 共用）
std::wstring offset_text(int ms) {
    if (ms == 0) return L"0 ms";
    wchar_t buf[32];
    swprintf(buf, 32, L"%+d ms", ms);
    return buf;
}

std::wstring note_speed_text(int tenths) {
    wchar_t buf[32];
    swprintf(buf, 32, L"%.1f 秒", studio::note_speed_seconds(tenths));
    return buf;
}

void draw_library(Ctx& c, const RectF& a) {
    Graphics& g = c.g;
    const float tbY = a.Y;

    // 搜索框
    const RectF sr(a.X, tbY, 260.0f, 40.0f);
    const bool sf = c.search_focus;
    round_fill(g, sr, 10.0f, pal::white);
    round_stroke(g, sr, 10.0f, (sf || hovered(c, ids::kLibSearch)) ? pal::accent : pal::border,
                 sf ? 1.5f : 1.0f);
    draw_icon(g, Icon::Search, RectF(sr.X + 12.0f, sr.Y + 11.0f, 18.0f, 18.0f),
              sf ? pal::accent : pal::inkDim, 1.7f);
    // 搜索框文字区由系统原生 EDIT 子控件覆盖（外壳按此处登记的矩形摆放）：
    // 输入、光标、选区、Ctrl+A/C/V 都由系统处理；下层仍绘制占位/当前词作兜底。
    const RectF txtR(sr.X + 38.0f, sr.Y, sr.Width - 52.0f, sr.Height);
    const std::wstring& query = c.m.search();
    if (query.empty()) {
        draw_text(g, c.family, L"搜索标题或拼音首字母…", txtR, 12.5f, 400, pal::inkDim, 0, true);
    } else {
        draw_text(g, c.family, query, txtR, 12.5f, 500, pal::ink, 0, true);
    }
    c.has_search_edit = true;
    // 内嵌矩形避开圆角与描边，底色与搜索框同为白色，视觉上连成一体
    c.search_edit_rect = RectF(sr.X + 36.0f, sr.Y + 8.0f, sr.Width - 48.0f, sr.Height - 16.0f);
    c.hits.push_back({ids::kLibSearch, sr});

    // 筛选
    const wchar_t* filterLabels[3] = {L"全部", L"多键折叠库", L"收藏"};
    const int curFilter = (int)c.m.filter();
    float fx = sr.GetRight() + 14.0f;
    for (int i = 0; i < 3; ++i) {
        const float w = std::max(54.0f, text_w(g, c.family, filterLabels[i], 12.0f, 500) + 26.0f);
        const RectF fr(fx, tbY + 4.0f, w, 32.0f);
        const std::wstring id = ids::kLibFilterPrefix + std::to_wstring(i);
        const bool sel = (i == curFilter);
        if (sel) {
            round_fill(g, fr, 16.0f, pal::accent);
            draw_text(g, c.family, filterLabels[i], fr, 12.0f, 600, pal::white, 1);
        } else {
            round_fill(g, fr, 16.0f, hovered(c, id) ? pal::softHover : pal::white);
            round_stroke(g, fr, 16.0f, pal::border, 1.0f);
            draw_text(g, c.family, filterLabels[i], fr, 12.0f, 500, pal::inkSecond, 1);
        }
        c.hits.push_back({id, fr});
        fx += w + 8.0f;
    }

    // 右侧按钮
    const RectF newR(a.GetRight() - 116.0f, tbY, 116.0f, 40.0f);
    icon_button(c, ids::kLibNew, newR, Icon::Plus, L"新建谱面", style_primary(), 12.5f);
    const RectF impR(newR.X - 8.0f - 112.0f, tbY, 112.0f, 40.0f);
    icon_button(c, ids::kLibImport, impR, Icon::Import, L"导入谱面", style_secondary(), 12.5f);

    // 列表 + 详情
    const float listY = a.Y + 56.0f;
    const float gap = 18.0f;
    const float listW = std::floor((a.Width - gap) * 0.585f);
    const RectF listR(a.X, listY, listW, a.GetBottom() - listY);
    const RectF detR(a.X + listW + gap, listY, a.Width - listW - gap, a.GetBottom() - listY);

    round_fill(g, listR, 14.0f, pal::card);
    round_stroke(g, listR, 14.0f, pal::border, 1.0f);
    draw_text(g, c.family, L"谱面列表", RectF(listR.X + 20.0f, listR.Y + 14.0f, 180.0f, 24.0f),
              14.0f, 600, pal::ink, 0);
    const std::wstring cnt = std::to_wstring(c.m.visible().size()) + L" 首";
    draw_text(g, c.family, cnt, RectF(listR.GetRight() - 100.0f, listR.Y + 14.0f, 80.0f, 24.0f),
              11.5f, 400, pal::inkDim, 2);
    divider(c, listR.X + 18.0f, listR.GetRight() - 18.0f, listR.Y + 50.0f);

    // 多键折叠库：按折叠类型（键数 1..6）分类筛选；不选任何类型 = 全部折叠谱。
    // 类型互斥，再次点击已选中的类型取消筛选。
    float rowsTop = listR.Y + 58.0f;
    if (c.m.filter() == Filter::Folded) {
        const float padX = 16.0f;
        const float gapT = 8.0f;
        const float ty = listR.Y + 60.0f;
        const float th = 32.0f;
        const float bw = (listR.Width - padX * 2.0f - gapT * 5.0f) / 6.0f;
        for (int n = 1; n <= 6; ++n) {
            const RectF r(listR.X + padX + (bw + gapT) * (float)(n - 1), ty, bw, th);
            const std::wstring id = ids::kLibFoldtypePrefix + std::to_wstring(n);
            const bool sel = c.m.fold_type() == n;
            const bool hov = hovered(c, id);
            if (sel) {
                round_fill(g, r, 9.0f, pal::accentSoft);
                round_stroke(g, r, 9.0f, pal::accent, 1.4f);
            } else {
                round_fill(g, r, 9.0f, hov ? pal::rowHover : pal::softBg);
                round_stroke(g, r, 9.0f, hov ? pal::borderStrong : pal::border, 1.0f);
            }
            draw_text(g, c.family, std::to_wstring(n) + L" 键", r, 12.0f, sel ? 600 : 500,
                      sel ? pal::accentText : pal::inkSecond, 1);
            c.hits.push_back({id, r});
        }

        // 玩法模式行：布谷接盘（筛选 play: brick）/ 布谷快跑（筛选 fold: 2 + horizontal）/
        // 布谷传说（筛选 fold: 3 + stage）/ 布谷御环（筛选 fold: 4 + defense）。
        const wchar_t* modeLabels[4] = {L"布谷接盘", L"布谷快跑", L"布谷传说", L"布谷御环"};
        const float my = ty + th + 8.0f;
        const float mw = (listR.Width - padX * 2.0f - gapT * 3.0f) / 4.0f;
        for (int i = 0; i < 4; ++i) {
            const int n = i + 1;
            const RectF r(listR.X + padX + (mw + gapT) * (float)i, my, mw, th);
            const std::wstring id = ids::kLibModePrefix + std::to_wstring(n);
            const bool brickBtn = (n == 1);
            const bool muse = (n == 2);
            const bool sel = (brickBtn && c.m.fold_type() == 8) || (muse && c.m.fold_type() == 7) ||
                             (n == 3 && c.m.fold_type() == 9) || (n == 4 && c.m.fold_type() == 10);
            const bool hov = hovered(c, id);
            if (sel) {
                round_fill(g, r, 9.0f, pal::accentSoft);
                round_stroke(g, r, 9.0f, pal::accent, 1.4f);
            } else {
                round_fill(g, r, 9.0f, hov ? pal::rowHover : pal::softBg);
                round_stroke(g, r, 9.0f, hov ? pal::borderStrong : pal::border, 1.0f);
            }
            draw_text(g, c.family, modeLabels[i], r, 11.5f, sel ? 600 : 500,
                      sel ? pal::accentText : pal::inkSecond, 1);
            c.hits.push_back({id, r});
        }
        rowsTop = my + th + 12.0f;
    }

    if (c.m.visible().empty()) {
        draw_text(g, c.family, L"没有匹配的谱面", RectF(listR.X, listR.Y + listR.Height * 0.42f,
                  listR.Width, 24.0f), 14.0f, 600, pal::inkSecond, 1);
        draw_text(g, c.family,
                  c.m.filter() == Filter::Folded && c.m.fold_type() != 0
                      ? L"试试切换其它键数类型、再点已选类型看全部，或清空搜索词"
                      : L"试试清空搜索词或切换筛选条件",
                  RectF(listR.X + 20.0f, listR.Y + listR.Height * 0.42f + 28.0f,
                        listR.Width - 40.0f, 20.0f), 11.5f, 400, pal::inkDim, 1);
    } else {
        const float rowX = listR.X + 10.0f;
        const float rowW = listR.Width - 34.0f;   // 右侧留出滚动条
        const float rowH = 64.0f;
        const float rowStep = 70.0f;
        const float viewH = std::max(1.0f, listR.GetBottom() - 34.0f - rowsTop);
        const int total = (int)c.m.visible().size();
        const float contentH = (float)(total - 1) * rowStep + rowH;
        const float maxScroll = std::max(0.0f, contentH - viewH);
        double& scrollRef = c.m.library_scroll;
        if (scrollRef < 0.0) scrollRef = 0.0;
        if (scrollRef > (double)maxScroll) scrollRef = (double)maxScroll;
        const float scroll = (float)scrollRef;

        // 列表可视区登记（滚轮滚动与滚动条拖动换算用）
        c.hits.push_back({ids::kLibList, RectF(rowX, rowsTop, rowW, viewH)});

        // 只画/命中可视区内的行；越界部分裁剪，滚动后不会盖住标题区与底部提示
        Region clip(Rect((INT)listR.X, (INT)rowsTop, (INT)std::ceil(listR.Width),
                         (INT)std::ceil(viewH)));
        g.SetClip(&clip);
        for (size_t vi = 0; vi < c.m.visible().size(); ++vi) {
            const float ry = rowsTop + (float)vi * rowStep - scroll;
            if (ry + rowH <= rowsTop || ry >= rowsTop + viewH) continue;
            const int idx = c.m.visible()[vi];
            const RectF rr(rowX, ry, rowW, rowH);
            draw_chart_row(c, rr, idx, c.m.charts()[idx]);
            // draw_chart_row 最后压入的就是整行命中矩形：裁剪到可视区，避免点到被裁掉的部分
            const float hx0 = std::max(rr.X, listR.X);
            const float hy0 = std::max(ry, rowsTop);
            const float hx1 = std::min(rr.X + rr.Width, listR.X + listR.Width);
            const float hy1 = std::min(ry + rowH, rowsTop + viewH);
            if (hx1 <= hx0 || hy1 <= hy0) c.hits.pop_back();
            else c.hits.back().rect = RectF(hx0, hy0, hx1 - hx0, hy1 - hy0);
        }
        g.ResetClip();

        // 滚动条：内容超出可视区时显示，可拖动滑块 / 点击轨道快速滑动
        if (maxScroll > 0.5f) {
            const float trackX = listR.GetRight() - 14.0f;
            const float trackTop = rowsTop + 2.0f;
            const float trackH = std::max(1.0f, viewH - 4.0f);
            draw_scrollbar(c, ids::kLibScroll, trackX, trackTop, trackH, viewH, contentH,
                           scroll, maxScroll);
        }
    }

    draw_library_detail(c, detR);
}


// ---------------------------------------------------------------- 外壳入口
void draw_shell(Ctx& c) {
    Graphics& g = c.g;
    SolidBrush mainBrush(pal::mainBg);
    g.FillRectangle(&mainBrush, 0.0f, 0.0f, (float)c.W, (float)c.H);
    draw_sidebar(c);

    const RectF area = content_rect(c.W, c.H);
    const wchar_t* title = L"";
    std::wstring sub;
    switch (c.m.page) {
    case Page::Library:
        title = L"谱面选择";
        sub = L"挑选一首谱面开始练习，或进入编辑继续打磨。";
        break;
    case Page::Editor: {
        // 编辑页页头为复合布局：左上角标题行「正在编辑：<谱名>（与返回键同字号）+ 目录（小字）」，
        // 右上角状态胶囊；副标题行留空，快捷键提示行紧随标题行；返回键在工具栏左侧原位置。
        title = L"";
        sub.clear();
        break;
    }
    case Page::Settings:
        title = L"设置";
        sub = L"玩法判定、按键绑定、目标窗口与高级选项；改动即时写入 settings.ini，下次开始跟弹生效。";
        break;
    }
    if (title && title[0])
        draw_text(g, c.family, title, RectF(area.X, 22.0f, 420.0f, 30.0f), 22.0f, 600,
                  pal::ink, 0);
    draw_text(g, c.family, sub, RectF(area.X, 57.0f, area.Width - 210.0f, 20.0f), 12.0f, 400,
              pal::inkSecond, 0, true);
    if (c.m.page == Page::Editor)
        // 快捷键提示行紧随标题行（原副标题位），可使用整行宽度
        draw_text(g, c.family, editor_hint_text(c), RectF(area.X, 56.0f, area.Width - 4.0f, 18.0f),
                  10.5f, 400, pal::inkDim, 0, true);

    if (c.m.page == Page::Editor) {
        // 页头右上角（原「编谱器 · 事件表」角标位）：已保存 / 未保存修改 / 草稿 / 记录中
        std::wstring spin;
        Color sbg = pal::accentSoft, sfg = pal::accentText;
        const bool hasPill = editor_status_pill(c, spin, sbg, sfg);
        float spw = 0.0f;
        if (hasPill) {
            spw = pill_w(g, c.family, spin, 10.5f, 500);
            draw_pill(g, c.family, RectF(area.GetRight() - spw, 22.0f, spw, 26.0f), spin,
                      sbg, sfg, 10.5f, 500);
        }
        // 页头左上角（原「谱面编辑」大标题位）：正在编辑 + 谱名（与「返回谱面库」同字号 12px / 600），
        // 其后跟随目录位置（10.5px 小字，灰色）；空间不足时标题截断、目录以省略号截断。
        const ChartSummary* ed = c.m.editing_summary();
        const std::wstring editTitle =
            L"正在编辑：" + (ed ? ed->title : std::wstring(L"未选择谱面"));
        const std::wstring editPath = ed ? ed->chart_file : L"";
        const float avail = area.Width - (hasPill ? spw + 16.0f : 0.0f);
        const float tw = text_w(g, c.family, editTitle, 12.0f, 600);
        const float pathW = editPath.empty() ? 0.0f : text_w(g, c.family, editPath, 10.5f, 400);
        float titleBoxW = std::min(tw, avail);
        if (pathW > 0.0f && titleBoxW + 8.0f + pathW > avail) {
            const float pathRoom = std::min(pathW, std::max(80.0f, (avail - 8.0f) * 0.5f));
            titleBoxW = std::min(tw, std::max(60.0f, avail - 8.0f - pathRoom));
        }
        const float drawnTitleW = std::min(tw, titleBoxW);
        // 截断时为省略号留 6px 余量，避免文字贴边
        draw_text(g, c.family, editTitle,
                  RectF(area.X, 22.0f, titleBoxW + (titleBoxW < tw ? 6.0f : 0.0f), 30.0f),
                  12.0f, 600, pal::ink, 0, true);
        if (pathW > 0.0f) {
            const float pathX = area.X + drawnTitleW + 8.0f;
            const float pathRoom = avail - drawnTitleW - 8.0f;
            if (pathRoom >= 40.0f)
                draw_text(g, c.family, editPath, RectF(pathX, 22.0f, pathRoom, 30.0f),
                          10.5f, 400, pal::inkSecond, 0, true);
        }
    } else {
        // 右上角角标（谱面库 / 设置页）
        std::wstring pill = L"charts 目录 · " + std::to_wstring(c.m.charts().size()) + L" 首谱面";
        if (c.m.page == Page::Settings) pill = L"设置即时保存";
        const float pw = text_w(g, c.family, pill, 11.0f, 500) + 36.0f;
        const RectF pr(area.GetRight() - pw, 32.0f, pw, 28.0f);
        round_fill(g, pr, 14.0f, pal::card);
        round_stroke(g, pr, 14.0f, pal::border, 1.0f);
        fill_circle(g, pr.X + 13.0f, pr.Y + 14.0f, 3.0f, pal::accent);
        draw_text(g, c.family, pill, RectF(pr.X + 22.0f, pr.Y, pw - 26.0f, 28.0f), 11.0f, 500,
                  pal::inkSecond, 0, false);
    }

    switch (c.m.page) {
    case Page::Library:  draw_library(c, area); break;
    case Page::Editor:   draw_editor(c, area); break;
    case Page::Settings: draw_settings(c, area); break;
    }

    draw_import_report(c);
    draw_quantize_panel(c);
    draw_fold_panel(c);
    draw_target_picker(c);
    draw_risk_dialog(c);
    draw_welcome(c);
    draw_toast(c);
}


} // namespace ui
} // namespace studio

// studio_pages.cpp —— Studio 主界面外壳与三个页面（谱面选择 / 谱面编辑 / 设置）
//
// 页面层只负责"按当前模型状态把界面画出来，并把可点击区域登记到 c.hits"；
// 点击后的状态迁移由 studio_shell.cpp 统一分发。
#include "studio_ui_internal.h"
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

// ---------------------------------------------------------------- 小工具
Color mixc(const Color& a, const Color& b, float t) {
    return rgb((int)std::lround(a.GetR() * t + b.GetR() * (1.0f - t)),
               (int)std::lround(a.GetG() * t + b.GetG() * (1.0f - t)),
               (int)std::lround(a.GetB() * t + b.GetB() * (1.0f - t)));
}

std::wstring ms_text_us(int64_t us) {
    // 事件表统一显示整毫秒（四舍五入），不再出现 235.4 这类小数
    return std::to_wstring((long long)std::llround(static_cast<double>(us) / 1000.0));
}

std::wstring format_duration(int sec) {
    if (sec <= 0) return L"—";
    wchar_t buf[32];
    swprintf(buf, 32, L"%d:%02d", sec / 60, sec % 60);
    return buf;
}

// 预览进度条时间：m:ss.t（十分之一秒）
std::wstring clock_tenths_us(int64_t us) {
    if (us < 0) us = 0;
    const int64_t ds = us / 100000;
    const int64_t m = ds / 600;
    const int s = (int)((ds / 10) % 60);
    const int t = (int)(ds % 10);
    wchar_t buf[32];
    swprintf(buf, 32, L"%lld:%02d.%d", (long long)m, s, t);
    return buf;
}

// 缩放窗口范围标题：m:ss（不足一分钟也显示 0:ss）
std::wstring clock_min_us(int64_t us) {
    if (us < 0) us = 0;
    const int64_t sec = us / 1000000;
    wchar_t buf[32];
    swprintf(buf, 32, L"%lld:%02d", (long long)(sec / 60), (int)(sec % 60));
    return buf;
}

std::wstring meta_line(const ChartSummary& ch) {
    if (ch.draft) return L"0 音符 · 等待录入";
    return std::to_wstring(ch.note_count) + L" 音符 · " + std::to_wstring(ch.bpm) +
           L" BPM · " + format_duration(ch.duration_sec);
}

void divider(Ctx& c, float x1, float x2, float y) {
    Pen pen(pal::border, 1.0f);
    c.g.DrawLine(&pen, x1, y, x2, y);
}

// 带图标的按钮（主按钮/次按钮），内部自算图标+文字整体居中
void icon_button(Ctx& c, const std::wstring& id, const RectF& r, Icon ic,
                 const std::wstring& label, const ButtonStyle& st, float px = 12.5f) {
    const bool hov = hovered(c, id);
    round_fill(c.g, r, 10.0f, hov ? st.hover_bg : st.bg);
    if (st.has_border) round_stroke(c.g, r, 10.0f, st.border, 1.0f);
    const float tw = text_w(c.g, c.family, label, px, 600);
    const float total = 16.0f + 7.0f + tw;
    const float sx = r.X + (r.Width - total) * 0.5f;
    draw_icon(c.g, ic, RectF(sx, r.Y + (r.Height - 16.0f) * 0.5f, 16.0f, 16.0f), st.text, 1.7f);
    draw_text(c.g, c.family, label, RectF(sx + 23.0f, r.Y, tw + 8.0f, r.Height),
              px, 600, st.text, 0, false);
    c.hits.push_back({id, r});
}

// 按字符折行（中文没有空格，GDI+ 默认换行不靠谱，这里自己量宽度）。
// 逐字测量是 O(n²)，而界面每帧都会重画同一段文案，因此按（字体/字号/粗细/宽度/行数/文本）缓存折行结果。
struct WrapCacheKey {
    const void* fam = nullptr;
    float px = 0.0f;
    float w = 0.0f;
    int weight = 0;
    int max_lines = 0;
    std::wstring text;
    bool operator==(const WrapCacheKey& o) const {
        return fam == o.fam && px == o.px && w == o.w && weight == o.weight &&
               max_lines == o.max_lines && text == o.text;
    }
};
struct WrapCacheHash {
    size_t operator()(const WrapCacheKey& k) const {
        size_t h = std::hash<const void*>{}(k.fam);
        h = h * 131u + std::hash<float>{}(k.px);
        h = h * 131u + std::hash<float>{}(k.w);
        h = h * 131u + std::hash<int>{}(k.weight);
        h = h * 131u + std::hash<int>{}(k.max_lines);
        h = h * 131u + std::hash<std::wstring>{}(k.text);
        return h;
    }
};

std::vector<std::wstring> wrap_text_cached(Graphics& g, FontFamily& fam, const std::wstring& s,
                                           float px, int weight, float w, int max_lines) {
    if (s.empty() || w <= 0 || max_lines <= 0) return {};
    static std::unordered_map<WrapCacheKey, std::vector<std::wstring>, WrapCacheHash> cache;
    WrapCacheKey key{&fam, px, w, weight, max_lines, s};
    const auto it = cache.find(key);
    if (it != cache.end()) return it->second;

    std::vector<std::wstring> out;
    std::wstring rest = s;
    for (int line = 0; line < max_lines && !rest.empty(); ++line) {
        size_t cut = rest.size();
        const bool last = (line == max_lines - 1);
        if (text_w(g, fam, rest, px, weight) > w) {
            cut = 1;
            while (cut < rest.size() && text_w(g, fam, rest.substr(0, cut + 1), px, weight) <= w)
                ++cut;
            if (last) {
                std::wstring shown = rest.substr(0, cut);
                while (!shown.empty() && text_w(g, fam, shown + L"…", px, weight) > w)
                    shown.pop_back();
                out.push_back(shown + L"…");
                break;
            }
        }
        out.push_back(rest.substr(0, cut));
        if (cut >= rest.size()) break;
        rest = rest.substr(cut);
    }
    if (cache.size() >= 256) cache.clear();   // 简单上限：面板文案数量有限，满了整体重建
    const auto ins = cache.emplace(std::move(key), out);
    return ins.first->second;
}

void segmented2(Ctx& c, const std::wstring& id0, const std::wstring& id1,
                const RectF& box, const std::wstring& l0, const std::wstring& l1,
                int selected, float px = 12.5f) {
    round_fill(c.g, box, 9.0f, pal::segBg);
    const float pad = 3.0f;
    const float w = (box.Width - pad * 2.0f) * 0.5f;
    RectF r0(box.X + pad, box.Y + pad, w, box.Height - pad * 2.0f);
    RectF r1(r0.X + w, r0.Y, w, r0.Height);
    seg_button(c, id0, r0, l0, selected == 0, px);
    seg_button(c, id1, r1, l1, selected == 1, px);
}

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
    std::wstring status;
    Color status_col = cardHov ? rgb(190, 201, 220) : pal::sidebarDim;
    int status_weight = 400;
    switch (c.m.update_state) {
    case UpdateState::Checking:
        status = L"正在检查版本状态…";
        status_col = cardHov ? rgb(214, 224, 240) : pal::sidebarText;
        break;
    case UpdateState::Available:
        status = L"有新版本更新（点此跳转）";
        status_col = cardHov ? rgb(198, 214, 255) : pal::sidebarIconAct;
        status_weight = 600;
        break;
    case UpdateState::Latest:
        status = L"当前已是最新版（点此重新检查）";
        status_col = cardHov ? rgb(170, 224, 199) : rgb(124, 208, 166);
        break;
    case UpdateState::Failed:
        status = L"检查更新失败（点此重试）";
        status_col = cardHov ? rgb(246, 190, 120) : rgb(226, 160, 82);
        break;
    default:
        status = L"点击检查版本状态";
        break;
    }
    draw_text(g, c.family, status, RectF(28.0f, cy + 42.0f, 180.0f, 18.0f),
              10.5f, status_weight, status_col, 0);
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
    const bool has_meta = true;   // 所有谱面（含草稿）都显示乐器/草稿胶囊与难度星行
    const float hintTop = card.GetBottom() - 132.0f;   // 说明区底部边界（按钮上方留白）
    float y = card.Y + 84.0f;
    if (has_meta) {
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

        // 玩法模式行：无轨接取（筛选 play: brick）/ 布谷快跑（筛选 fold: 2 + horizontal）/ 3k舞台、4k防御（占位）。
        const wchar_t* modeLabels[4] = {L"无轨接取", L"布谷快跑", L"3k舞台", L"4k防御"};
        const float my = ty + th + 8.0f;
        const float mw = (listR.Width - padX * 2.0f - gapT * 3.0f) / 4.0f;
        for (int i = 0; i < 4; ++i) {
            const int n = i + 1;
            const RectF r(listR.X + padX + (mw + gapT) * (float)i, my, mw, th);
            const std::wstring id = ids::kLibModePrefix + std::to_wstring(n);
            const bool brickBtn = (n == 1);
            const bool muse = (n == 2);
            const bool sel = (brickBtn && c.m.fold_type() == 8) || (muse && c.m.fold_type() == 7);
            const bool hov = hovered(c, id);
            if (sel) {
                round_fill(g, r, 9.0f, pal::accentSoft);
                round_stroke(g, r, 9.0f, pal::accent, 1.4f);
            } else {
                round_fill(g, r, 9.0f, hov ? pal::rowHover : pal::softBg);
                round_stroke(g, r, 9.0f, hov ? pal::borderStrong : pal::border, 1.0f);
            }
            draw_text(g, c.family, modeLabels[i], r, 11.5f, sel ? 600 : 500,
                      sel ? pal::accentText : ((muse || brickBtn) ? pal::inkSecond : pal::inkDim), 1);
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
        if (maxScroll > 0.0f) {
            const float trackX = listR.GetRight() - 14.0f;
            const float trackTop = rowsTop + 2.0f;
            const float trackH = std::max(1.0f, viewH - 4.0f);
            round_fill(g, RectF(trackX, trackTop, 4.0f, trackH), 2.0f, pal::softBg);
            const float thumbH = std::min(trackH, std::max(24.0f, trackH * viewH / contentH));
            const float ratio = scroll / maxScroll;
            const float thumbY = trackTop + (trackH - thumbH) * ratio;
            const bool sbHov = hovered(c, ids::kLibScroll);
            round_fill(g, RectF(trackX, thumbY, 4.0f, thumbH), 2.0f,
                       sbHov ? pal::accent : pal::borderStrong);
            c.hits.push_back({ids::kLibScroll, RectF(trackX - 7.0f, trackTop, 18.0f, trackH)});
        }
    }

    draw_library_detail(c, detR);
}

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
    const std::vector<StudioModel::EditorViewRow> vrows =
        loaded ? c.m.editor_view_rows() : std::vector<StudioModel::EditorViewRow>();
    const int total = (int)vrows.size();
    const std::wstring meta = loaded
        ? (L"事件模型 · 共 " + std::to_wstring(noteTotal) + L" 个音符" +
           (total != noteTotal ? L" · " + std::to_wstring(total) + L" 行" : std::wstring()))
        : L"事件模型 · 未打开谱面";
    draw_text(g, c.family, meta, RectF(card.GetRight() - 230.0f, card.Y + 14.0f, 212.0f, 24.0f),
              11.0f, 400, pal::inkDim, 2, true);

    const bool folded = c.m.editor_is_folded();
    const bool brick = c.m.editor_is_brick();
    const bool canMulti = folded;   // 仅折叠谱支持右侧多选与合并长按（普通 7 键谱单选）
    if (!loaded || total == 0) {
        draw_text(g, c.family, loaded ? L"还没有音符" : L"未打开谱面",
                  RectF(card.X, card.Y + card.Height * 0.42f, card.Width, 24.0f), 14.0f, 600,
                  pal::inkSecond, 1);
        draw_text(g, c.family,
                  folded ? L"折叠谱不增删音符；先「还原普通谱」或在 7 键谱面录入后再折叠"
                  : (brick ? L"无轨接取谱不增删音符；节奏 / 音级 / 时值锁定，仅横向坐标 x 可在表格中调整"
                           : L"按 1–7 或 A S D F J K L 在选中位置之后插入音符（1 / A = do … 7 / L = ti）"),
                  RectF(card.X + 20.0f, card.Y + card.Height * 0.42f + 28.0f, card.Width - 40.0f,
                        20.0f), 11.5f, 400, pal::inkDim, 1, true);
        return;
    }

    // 表头：无轨接取谱为 6 列（# / 键位 / 起始 / 按下 / x头 / x尾），时值列只读，x 列可编辑；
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
            ? (vr.group >= 0 ? (L"合" + std::to_wstring(viewLane + 1))
                             : (L"轨 " + std::to_wstring(viewLane + 1)))
            : (std::to_wstring(lane + 1) + L"  " + lane_solfege_w(lane));
        const RectF kp(colX[1], rr.Y + 5.0f, 58.0f, 22.0f);
        const std::wstring pillId =
            brick ? std::wstring()
                  : (folded ? (ids::kEditorViewPrefix + std::to_wstring(i))
                            : (ids::kEditorLanePrefix + std::to_wstring(i)));
        const bool pillHov = !pillId.empty() && hovered(c, pillId);
        const Color lc = folded ? pal::lane[xg::fold_view_color(viewLane, c.m.editor_fold_keys())]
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

        // 无轨接取：x头 / x尾（长条显示两列，短音只有 x头）；点格进入行内输入
        if (brick) {
            const bool longNote = vr.hold > xg::kLongHoldUs;
            const int xv[2] = {vr.x_head, vr.x_tail};
            for (int w = 0; w < (longNote ? 2 : 1); ++w) {
                const float cx = colX[4 + w] - 6.0f;
                const float cw2 = (w == 0 ? colX[5] - 6.0f : ix + iw) - cx - 2.0f;
                const bool xediting = editing && editField == 3 + w;
                std::wstring txt = std::to_wstring(xv[w] < 0 ? 0 : xv[w]);
                if (xediting) txt = c.m.editor_edit_buf;
                const RectF box(cx, rr.Y + 4.0f, std::min(cw2, editBoxW4), rowH - 8.0f);
                if (xediting) {
                    round_fill(g, box, 6.0f, pal::white);
                    round_stroke(g, box, 6.0f, pal::accent, 1.4f);
                }
                draw_text(g, c.family, txt,
                          RectF(cx + 6.0f, rr.Y, std::max(10.0f, cw2 - 8.0f), rowH), 12.0f,
                          xediting ? 600 : 500, xediting ? pal::ink : ink, 0);
                if (xediting && ((int)(c.now_ms / 530.0) % 2 == 0)) {
                    const float ccx = cx + 6.0f + text_w(g, c.family, txt, 12.0f, 600) + 2.0f;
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
        // 无轨接取：起始 / 按下只读不注册命中；仅 x头（所有行）与 x尾（长条）可点格输入。
        // 折叠谱的时值列只读供参考，不注册数值格命中；仅「间隔 ms」列及右侧区域
        // 切换多选，点其余区域（序号 / 键位 / 起始 / 按下）移动选择框并清空多选。
        if (brick) {
            const bool longNote = vr.hold > xg::kLongHoldUs;
            for (int w = 0; w < (longNote ? 2 : 1); ++w) {
                const float cx = colX[4 + w] - 6.0f;
                const float cw2 = (w == 0 ? colX[5] - 6.0f : ix + iw) - cx - 2.0f;
                const std::wstring xid =
                    (w == 0 ? std::wstring(ids::kEditorXHeadPrefix)
                            : std::wstring(ids::kEditorXTailPrefix)) + std::to_wstring(i);
                c.hits.push_back({xid, RectF(cx, rr.Y + 4.0f, std::min(cw2, editBoxW4),
                                             rowH - 8.0f)});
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
        round_fill(g, RectF(trackX, trackTop, 4.0f, trackH), 2.0f, pal::softBg);
        const float thumbH = std::min(trackH, std::max(24.0f, trackH * (float)maxRows / (float)total));
        const float ratio = (float)first / maxScroll;
        const float thumbY = trackTop + (trackH - thumbH) * ratio;
        const bool sbHov = hovered(c, ids::kEditorScroll);
        round_fill(g, RectF(trackX, thumbY, 4.0f, thumbH), 2.0f,
                   sbHov ? pal::accent : pal::borderStrong);
        c.hits.push_back({ids::kEditorScroll, RectF(trackX - 7.0f, trackTop, 18.0f, trackH)});
    }
}

void draw_editor_preview(Ctx& c, const RectF& card) {
    Graphics& g = c.g;
    round_fill(g, card, 14.0f, pal::card);
    round_stroke(g, card, 14.0f, pal::border, 1.0f);
    draw_text(g, c.family, L"轨道预览", RectF(card.X + 18.0f, card.Y + 10.0f, 90.0f, 24.0f),
              14.0f, 600, pal::ink, 0);

    if (!c.m.settings.show_track_preview) {
        draw_text(g, c.family, L"轨道预览已关闭", RectF(card.X, card.Y + card.Height * 0.45f,
                  card.Width, 24.0f), 13.5f, 600, pal::inkSecond, 1);
        draw_text(g, c.family, L"可在 设置 → 高级 中重新开启",
                  RectF(card.X + 16.0f, card.Y + card.Height * 0.45f + 28.0f, card.Width - 32.0f, 20.0f),
                  11.0f, 400, pal::inkDim, 1, true);
        return;
    }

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
                           ? std::wstring(L"无轨接取 · 落点按横向 x 显示")
                           : (!c.m.editor_is_folded() ? std::wstring(L"7 键 · 垂直时间轴")
                           : (c.m.editor_fold_horizontal() ? std::wstring(L"折叠谱 · 布谷快跑 · 编辑时间轴")
                                                           : std::wstring(L"折叠谱 · 垂直时间轴")));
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
    const bool brickView = c.m.editor_is_brick();
    const int nkeys = foldedView ? c.m.editor_fold_keys() : 7;
    const float laneW = cv.Width / (float)nkeys;
    // 无轨接取预览：横轴是归一化 x（0..1000）而非按键列，改为 0 / 250 / 500 / 750 / 1000 刻度。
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
            draw_text(g, c.family, foldedView ? (L"轨" + std::to_wstring(i + 1)) : lane_key_w(i),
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
        draw_text(g, c.family, foldedView ? L"方块位置=操作轨，颜色=对应按键色；点「折叠」面板可改轨 / 合并"
                                          : (brickView ? L"圆点=短音、线条=长音；横向=x 坐标 / 1000，颜色=原始音级色；点「折叠」面板可查看玩法选项"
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
                    const int g = ch.notes[(size_t)dragNote].merge_group;
                    trackDragging = (g >= 0 && n.merge_group == g);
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
                // 无轨接取：横向=x 坐标（0..1000），纵向=时间（上远下近）。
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
        const bool metaHere = loaded && c.m.meta_edit_active && c.m.meta_edit_field == hit_fields[i];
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
            if (metaHere) values[i] = c.m.meta_edit_buf;
            if (metaHere) {
                int sel_lo = 0, sel_hi = 0;
                if (c.m.meta_input_sel_range(&sel_lo, &sel_hi)) {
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
                int caret = std::max(0, std::min((int)values[i].size(), c.m.meta_edit_caret));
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

// 编辑页快捷键提示（显示在页头副标题下方一行）
std::wstring editor_hint_text(const Ctx& c) {
    const bool foldedEdit = c.m.editor_is_folded();
    if (c.m.recording)
        return L"按键记录中：按 1–7 或 A S D F J K L 录入（结束插入到选中音符之后） · Esc / F2 结束 · Ctrl+Z 撤销";
    if (foldedEdit)
        return L"折叠谱只调整显示轨与合并组（节奏 / 原始音级不变） · 点胶囊改显示轨 · 点间隔列及右侧多选 · "
               L"点行移动选择框并清空多选 · 工具栏合并/拆分 · Ctrl+Z/Y 撤销重做 · Ctrl+S 保存";
    if (c.m.editor_is_brick())
        return L"无轨接取谱只调整横向坐标 x（0–1000） · 点 x头 / x尾 格输入（Enter 确认 / Esc 取消） · "
               L"输入框内 +/− 调整 x（±10） · 长条分别改头尾，短音只有一个 x · 节奏 / 音级 / 时值锁定 · "
               L"Ctrl+Z/Y 撤销重做 · Ctrl+S 保存";
    return L"1–7 / ASDFJKL 插入 · 点数值格输入（Enter 确认 / Esc 取消） · "
           L"输入框内 +/− 调整 1ms · Del 删除 · "
           L"Ctrl+Z/Y 撤销重做 · Ctrl+S 保存 · F2 按键记录";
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
    // 无轨接取谱沿用该形态：只改 x 头/尾，同样不提供记录 / 量化 / 清空与合并长按
    const bool foldedEdit = c.m.editor_is_folded();
    const bool brickEdit = c.m.editor_is_brick();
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
    const RectF foldR(rx - 54.0f, ty + 6.0f, 54.0f, 34.0f);
    rx = foldR.X - 2.0f;
    RectF quantR(0.0f, 0.0f, 0.0f, 0.0f);
    if (!readonlyTiming) {
        quantR = RectF(rx - 54.0f, ty + 6.0f, 54.0f, 34.0f);
        rx = quantR.X - 2.0f;
    }
    const RectF redoR(rx - 54.0f, ty + 6.0f, 54.0f, 34.0f);
    rx = redoR.X - 2.0f;
    const RectF undoR(rx - 54.0f, ty + 6.0f, 54.0f, 34.0f);
    rx = undoR.X - 2.0f;
    // 「撤销」左侧：折叠谱放单按钮「合并长按 / 拆分单元」，普通 7 键谱放「清空」；无轨接取都不放
    RectF clearR(0.0f, 0.0f, 0.0f, 0.0f);
    RectF foldOpR(0.0f, 0.0f, 0.0f, 0.0f);
    const float foldOpW = std::max(84.0f, text_w(g, c.family, L"合并长按", 12.0f, 600) + 28.0f);
    if (foldedEdit) {
        foldOpR = RectF(rx - foldOpW, ty + 6.0f, foldOpW, 34.0f);
    } else if (!brickEdit) {
        clearR = RectF(rx - 54.0f, ty + 6.0f, 54.0f, 34.0f);
    }

    button(c, ids::kEditorSave, saveR, L"保存", style_primary(), 12.5f, 9.0f);
    ButtonStyle prevStyle = c.m.preview_playing ? style_soft() : style_secondary();
    if (!can_prev && !c.m.preview_playing) prevStyle.text = pal::inkDim;
    icon_button(c, ids::kEditorPreview, prevR, c.m.preview_playing ? Icon::Pause : Icon::Play,
                prevLabel, prevStyle, 12.0f);
    if (!readonlyTiming) {
        ButtonStyle recStyle = c.m.recording ? style_danger() : style_secondary();
        if (!c.m.editor_loaded()) recStyle.text = pal::inkDim;
        icon_button(c, ids::kEditorRecord, recR, c.m.recording ? Icon::Close : Icon::Dot,
                    recLabel, recStyle, 12.0f);
    }
    ButtonStyle foldStyle = (c.m.editor_is_folded() || brickEdit) ? style_soft() : style_ghost();
    if (!c.m.editor_loaded()) foldStyle.text = pal::inkDim;
    button(c, ids::kEditorFold, foldR, L"折叠", foldStyle, 12.0f, 8.0f);
    if (!readonlyTiming) {
        ButtonStyle quantStyle = style_ghost();
        if (!can_prev) quantStyle.text = pal::inkDim;
        button(c, ids::kEditorQuantize, quantR, L"量化", quantStyle, 12.0f, 8.0f);
    }
    ButtonStyle redoStyle = style_ghost();
    if (!c.m.editor_can_redo()) redoStyle.text = pal::inkDim;
    button(c, ids::kEditorRedo, redoR, L"重做", redoStyle, 12.0f, 8.0f);
    ButtonStyle undoStyle = style_ghost();
    if (!c.m.editor_can_undo()) undoStyle.text = pal::inkDim;
    button(c, ids::kEditorUndo, undoR, L"撤销", undoStyle, 12.0f, 8.0f);
    if (!readonlyTiming) {
        ButtonStyle clearStyle = style_ghost();
        if (!can_prev) clearStyle.text = pal::inkDim;
        button(c, ids::kEditorClear, clearR, L"清空", clearStyle, 12.0f, 8.0f);
    }
    if (foldedEdit) {
        const auto op = c.m.editor_fold_op_state();
        const wchar_t* opLabel = op.split ? L"拆分单元" : L"合并长按";
        ButtonStyle opStyle = op.usable ? style_secondary() : style_ghost();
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

// ---------------------------------------------------------------- 设置
void setting_row(Ctx& c, float ix, float iw, float y, float h,
                 const std::wstring& title, const std::wstring& sub,
                 float reserve, bool warn = false) {
    const float twLimit = iw - reserve - 24.0f;
    const float realTw = std::min(text_w(c.g, c.family, title, 13.5f, 600), twLimit);
    draw_text(c.g, c.family, title, RectF(ix, y + 8.0f, twLimit + 4.0f, 22.0f), 13.5f, 600,
              pal::ink, 0, true);
    if (warn) {
        const float pw = pill_w(c.g, c.family, L"高风险", 10.0f, 600);
        draw_pill(c.g, c.family, RectF(ix + realTw + 8.0f, y + 11.0f, pw, 18.0f), L"高风险",
                  pal::warningSoft, pal::warning, 10.0f, 600);
    }
    draw_text(c.g, c.family, sub, RectF(ix, y + 31.0f, iw - reserve - 8.0f, 18.0f), 11.5f, 400,
              pal::inkDim, 0, true);
    divider(c, ix, ix + iw, y + h - 1.0f);
}

// 设置-高级「版本与状态」卡：整卡可点击（登记 kSetUpdateCard）。
// 有新版时整卡跳转下载页；其余状态点击由外壳触发一次后台检查。
void draw_about_box(Ctx& c, float ix, float y, float iw, const std::wstring& heading,
                    const std::wstring& status, const Color& status_col, int status_weight,
                    const std::wstring& line1, const std::wstring& line2, const std::wstring& line3) {
    const RectF r(ix, y, iw, 122.0f);
    const bool hov = hovered(c, ids::kSetUpdateCard);
    round_fill(c.g, r, 12.0f, hov ? pal::accentSoft : pal::softBg);
    round_stroke(c.g, r, 12.0f, hov ? pal::accent : pal::border, 1.0f);
    draw_text(c.g, c.family, heading, RectF(ix + 16.0f, y + 10.0f, iw - 32.0f, 20.0f),
              12.0f, 600, pal::ink, 0);
    draw_text(c.g, c.family, status, RectF(ix + 16.0f, y + 32.0f, iw - 32.0f, 20.0f),
              11.5f, status_weight, status_col, 0, true);
    draw_text(c.g, c.family, line1, RectF(ix + 16.0f, y + 56.0f, iw - 32.0f, 18.0f),
              11.5f, 400, pal::inkSecond, 0, true);
    draw_text(c.g, c.family, line2, RectF(ix + 16.0f, y + 76.0f, iw - 32.0f, 18.0f),
              11.5f, 400, pal::inkSecond, 0, true);
    draw_text(c.g, c.family, line3, RectF(ix + 16.0f, y + 96.0f, iw - 32.0f, 18.0f),
              11.5f, 400, pal::inkDim, 0, true);
    c.hits.push_back({ids::kSetUpdateCard, r});
}

float draw_settings_gameplay(Ctx& c, float ix, float iw, float y) {
    Graphics& g = c.g;
    const SettingsState& s = c.m.settings;
    setting_row(c, ix, iw, y, 70.0f, L"判定难度",
                L"两档只改容差，档位语义与计分权重一致，ACC 可直接对比。", 190.0f);
    segmented2(c, ids::kSetJudge0, ids::kSetJudge1, RectF(ix + iw - 156.0f, y + 16.0f, 156.0f, 34.0f),
               L"普通", L"简单", s.judge_mode, 12.0f);
    y += 70.0f;

    const std::wstring winText = (s.judge_mode == 0)
        ? L"普通档　PERFECT ±45ms　·　GREAT ±85ms　·　GOOD ±135ms　·　长按余量 min(200ms, 40%)"
        : L"简单档　PERFECT ±90ms　·　GREAT ±160ms　·　GOOD ±240ms　·　长按余量 min(300ms, 55%)";
    round_fill(c.g, RectF(ix, y, iw, 44.0f), 10.0f, pal::accentSoft);
    draw_text(c.g, c.family, winText, RectF(ix + 16.0f, y, iw - 32.0f, 44.0f), 11.5f, 500,
              pal::accentText, 0, true);
    y += 44.0f + 12.0f;

    setting_row(c, ix, iw, y, 56.0f, L"音符流速",
                L"0.1–5.0 秒（精确到 0.1 秒）：数值越大下落越慢、间距越大；点数值可直接输入，± 每次 0.1 秒。", 190.0f);
    {
        // 自绘步进器：中间数值区可点击直接输入（只收最多一位小数，见 speed_input_*）
        const RectF sr(ix + iw - 170.0f, y + 11.0f, 170.0f, 34.0f);
        const bool editing = c.m.speed_edit_active;
        const bool hovVal = hovered(c, ids::kSetSpeedValue);
        round_fill(g, sr, 9.0f, pal::white);
        round_stroke(g, sr, 9.0f, editing ? pal::accent : (hovVal ? pal::accent : pal::border),
                     editing ? 1.5f : (hovVal ? 1.2f : 1.0f));
        const float bw = 32.0f;
        const RectF lm(sr.X, sr.Y + 2.0f, bw, sr.Height - 4.0f);
        const RectF rm(sr.X + sr.Width - bw, sr.Y + 2.0f, bw, sr.Height - 4.0f);
        if (hovered(c, ids::kSetSpeedMinus)) round_fill(g, lm, 7.0f, pal::softHover);
        if (hovered(c, ids::kSetSpeedPlus)) round_fill(g, rm, 7.0f, pal::softHover);
        draw_text(g, c.family, L"-", lm, 15.0f, 600, pal::inkSecond, 1, false);
        draw_text(g, c.family, L"+", rm, 15.0f, 600, pal::inkSecond, 1, false);
        const RectF sv(sr.X + bw, sr.Y, sr.Width - bw * 2.0f, sr.Height);
        if (editing) {
            const std::wstring& buf = c.m.speed_edit_buf;
            const float tx = sv.X + 10.0f;
            int sel_lo = 0, sel_hi = 0;
            if (c.m.speed_input_sel_range(&sel_lo, &sel_hi)) {
                const float x0 = tx + text_w(g, c.family, buf.substr(0, (size_t)sel_lo), 12.5f, 600);
                const float x1 = tx + text_w(g, c.family, buf.substr(0, (size_t)sel_hi), 12.5f, 600);
                SolidBrush sb(rgb(61, 111, 232, 70));
                g.FillRectangle(&sb, RectF(x0, sv.Y + 5.0f, std::max(1.0f, x1 - x0),
                                           sv.Height - 10.0f));
            }
            draw_text(g, c.family, buf, RectF(tx, sv.Y, sv.Width - 14.0f, sv.Height),
                      12.5f, 600, pal::ink, 0, true);
            if ((int)(c.now_ms / 530.0) % 2 == 0) {
                const int caret = std::max(0, std::min((int)buf.size(), c.m.speed_edit_caret));
                float cx = tx + text_w(g, c.family, buf.substr(0, (size_t)caret), 12.5f, 600) + 1.0f;
                cx = std::max(tx, std::min(cx, sv.GetRight() - 4.0f));
                Pen pen(pal::accent, 1.4f);
                g.DrawLine(&pen, cx, sv.Y + 7.0f, cx, sv.GetBottom() - 7.0f);
            }
        } else {
            draw_text(g, c.family, note_speed_text(s.note_speed), sv, 12.5f, 600,
                      hovVal ? pal::accentText : pal::ink, 1, false);
        }
        c.hits.push_back({ids::kSetSpeedMinus, lm});
        c.hits.push_back({ids::kSetSpeedPlus, rm});
        c.hits.push_back({ids::kSetSpeedValue, sv});
    }
    y += 56.0f;

    setting_row(c, ix, iw, y, 56.0f, L"演奏 HUD",
                L"演奏时显示标题、性能、得分与难度信息；关闭后只留音符与判定环。", 80.0f);
    toggle_switch(c, ids::kSetHudToggle, ix + iw - 42.0f, y + 16.0f, s.show_hud);
    y += 56.0f;

    setting_row(c, ix, iw, y, 56.0f, L"轨道底板（黑底）",
                L"轨道区的半透明深色底板；关闭后底板不画，音符直接落在游戏画面上。", 80.0f);
    toggle_switch(c, ids::kSetPanelToggle, ix + iw - 42.0f, y + 16.0f, s.show_panel);
    y += 56.0f;

    setting_row(c, ix, iw, y, 56.0f, L"视觉偏移",
                L"只改变音符落点（t_draw），不影响判定时刻。", 170.0f);
    stepper(c, ids::kSetVisualMinus, ids::kSetVisualPlus,
            RectF(ix + iw - 142.0f, y + 11.0f, 142.0f, 34.0f), offset_text(s.visual_offset_ms));
    y += 56.0f;

    setting_row(c, ix, iw, y, 56.0f, L"判定偏移",
                L"只改变按键判定时刻（Δ 与档位），不影响音符落点。", 170.0f);
    stepper(c, ids::kSetJudgeMinus, ids::kSetJudgePlus,
            RectF(ix + iw - 142.0f, y + 11.0f, 142.0f, 34.0f), offset_text(s.judge_offset_ms));
    y += 56.0f;

    // 多键折叠已改为在「谱面编辑」里一次性转换为折叠谱，不再有全局运行时键数设置。

    const bool ackValid = studio::consent_valid(s.consent);

    // 授权与自动弹奏分成两个独立入口：折叠谱按键映射和自动弹奏都需要授权，
    // 玩家不必先打开「自动弹奏」开关才能找到风险告知入口。
    std::wstring authSub;
    if (ackValid) {
        authSub = L"已授权（" + s.consent.date + L" · v" + s.consent.version +
                  L"）；折叠谱、自定义键位与自动弹奏均已解锁。";
    } else if (s.consent.granted) {
        authSub = L"授权已失效（版本或告知文案已更新），需重新阅读告知并授权。";
    } else {
        authSub = L"自动弹奏、折叠谱或改键位前必须授权；未授权时折叠键与自定义键不拦截转发。";
    }
    setting_row(c, ix, iw, y, 56.0f, L"风险告知授权", authSub, 150.0f);
    if (ackValid) {
        const float pw = pill_w(c.g, c.family, L"已授权", 11.0f, 600) + 12.0f;
        draw_pill(c.g, c.family, RectF(ix + iw - pw, y + 14.0f, pw, 26.0f), L"已授权",
                  pal::successSoft, pal::success, 11.0f, 600);
    } else {
        button(c, ids::kSetAuthOpen, RectF(ix + iw - 132.0f, y + 11.0f, 132.0f, 34.0f),
               s.consent.granted ? L"重新授权" : L"阅读并授权", style_primary(), 12.0f, 8.0f);
    }
    y += 56.0f;

    // 授权留痕行：有效授权或仍有旧开关时显示日期/版本/文案哈希与「撤销授权」
    if (s.consent.granted || s.auto_play) {
        std::wstring ack = L"留痕：" + (s.consent.date.empty() ? L"—" : s.consent.date) +
                           L" · " + (s.consent.version.empty() ? L"—" : s.consent.version) +
                           L" · " + (s.consent.doc_hash.empty() ? L"—" : s.consent.doc_hash) +
                           (!ackValid ? L"  （已失效）" : L"");
        draw_text(c.g, c.family, ack, RectF(ix, y, iw - 116.0f, 30.0f), 10.5f, 400,
                  ackValid ? pal::inkDim : pal::warning, 0, true);
        button(c, ids::kSetAutoplayRevoke, RectF(ix + iw - 108.0f, y, 108.0f, 30.0f),
               L"撤销授权", style_ghost(), 11.0f, 7.0f);
        y += 36.0f;
    }

    std::wstring apSub;
    if (!ackValid) {
        apSub = s.auto_play ? L"授权已失效，当前不会注入按键；请先完成上方「风险告知授权」。"
                            : L"需先完成上方「风险告知授权」后才能开启。";
    } else {
        apSub = L"按谱面自动注入按键；开启后下次跟弹生效。";
    }
    setting_row(c, ix, iw, y, 56.0f, L"自动弹奏", apSub, 80.0f, true);
    toggle_switch(c, ids::kSetAutoplayToggle, ix + iw - 42.0f, y + 16.0f, s.auto_play);
    y += 56.0f;

    draw_text(c.g, c.family,
              L"改动即时写入 settings.ini，下次「开始跟弹」生效；演奏中只响应「按键绑定」里绑定的按键。",
              RectF(ix, y, iw, 18.0f), 11.0f, 400, pal::inkDim, 0, true);
    return y + 18.0f;
}

void draw_archive_row(Ctx& c, float ix, float iw, float y, const std::wstring& name,
                      const std::wstring& status, const Color& bg, const Color& fg) {
    const RectF r(ix, y, iw, 46.0f);
    round_fill(c.g, r, 9.0f, pal::softBg);
    fill_circle(c.g, ix + 20.0f, y + 23.0f, 4.0f, fg);
    draw_text(c.g, c.family, name, RectF(ix + 34.0f, y, iw - 150.0f, 46.0f), 12.5f, 500,
              pal::ink, 0, true);
    const float pw = pill_w(c.g, c.family, status, 10.5f, 600);
    draw_pill(c.g, c.family, RectF(ix + iw - pw - 12.0f, y + 12.0f, pw, 22.0f), status, bg, fg,
              10.5f, 600);
}

float draw_settings_target(Ctx& c, float ix, float iw, float y) {
    Graphics& g = c.g;
    const SettingsState& s = c.m.settings;

    // ---- 目标窗口（单目标绑定） ----
    draw_text(g, c.family, L"目标窗口", RectF(ix, y, iw - 112.0f, 22.0f), 12.5f, 600,
              pal::ink, 0);
    draw_text(g, c.family,
              s.targets.empty() ? L"未配置（将回退自动识别 UnityWndClass）"
                                : L"已绑定 1 个 · 重新选择将替换旧目标",
              RectF(ix, y, iw - 112.0f, 22.0f), 10.5f, 400, pal::inkDim, 2, true);
    button(c, ids::kSetTargetAdd, RectF(ix + iw - 104.0f, y - 6.0f, 104.0f, 32.0f),
           L"选择窗口…", style_secondary(), 11.5f);
    y += 28.0f;

    const float rowH = 30.0f;
    if (s.targets.empty()) {
        round_fill(g, RectF(ix, y, iw, rowH), 7.0f, pal::fieldBg);
        draw_text(g, c.family, L"没有目标：跟弹层会尝试自动识别游戏窗口（UnityWndClass）。",
                  RectF(ix + 10.0f, y, iw - 20.0f, rowH), 11.0f, 400, pal::inkDim, 0, true);
        y += rowH + 6.0f;
    } else {
        for (size_t i = 0; i < s.targets.size(); ++i) {
            const TargetEntry& t = s.targets[i];
            const RectF rr(ix, y, iw, rowH);
            round_fill(g, rr, 7.0f, hovered(c, ids::kSetTargetRowPrefix + std::to_wstring(i))
                                       ? pal::softHover : pal::fieldBg);
            round_stroke(g, rr, 7.0f, pal::border, 1.0f);
            std::wstring label = t.name.empty() ? (t.exe.empty() ? t.title : t.exe) : t.name;
            if (!t.exe.empty() && label != t.exe) label += L" · " + t.exe;
            if (!t.title.empty()) {
                const std::wstring ttl = t.title.size() > 22 ? t.title.substr(0, 22) + L"…" : t.title;
                label += L" · “" + ttl + L"”";
            }
            if (!t.cls.empty()) label += L" · [" + t.cls + L"]";
            draw_text(g, c.family, label, RectF(ix + 10.0f, y, iw - 60.0f, rowH),
                      11.0f, 500, pal::ink, 0, true);
            button(c, ids::kSetTargetDelPrefix + std::to_wstring(i),
                   RectF(ix + iw - 48.0f, y + 3.0f, 42.0f, 24.0f), L"删除", style_ghost(), 10.5f);
            y += rowH + 4.0f;
        }
        y += 6.0f;
    }

    // ---- 自动校准 / 点击穿透 ----
    setting_row(c, ix, iw, y, 54.0f, L"自动校准",
                L"窗口尺寸变化时重抓键帽几何；关则不抓屏、按设计尺寸启动。识别失败可回退手动档。", 84.0f);
    toggle_switch(c, ids::kSetAutocalToggle, ix + iw - 42.0f, y + 17.0f, s.auto_calibrate);
    y += 54.0f;

    setting_row(c, ix, iw, y, 54.0f, L"演奏时点击穿透",
                L"悬浮层覆盖游戏时鼠标仍落到游戏窗口；关则悬浮层接收鼠标。", 84.0f);
    toggle_switch(c, ids::kSetClickthroughToggle, ix + iw - 42.0f, y + 17.0f, s.click_through);
    y += 54.0f + 8.0f;

    // ---- 对齐档案（真实 [align] 数据） ----
    draw_text(g, c.family, L"对齐档案 [align]", RectF(ix, y, iw, 18.0f), 11.5f, 600,
              pal::inkDim, 0);
    y += 22.0f;
    const ManualAlign& ma = c.m.align_profile;
    if (ma.valid) {
        wchar_t buf[200] = {};
        swprintf(buf, 200, L"客户区 %d×%d · 起点 x=%.0f · 判定 y=%.0f · 间距 %.0f · 半径 %.0f",
                 ma.client_w, ma.client_h, ma.cx0, ma.cy, ma.spacing, ma.key_r);
        draw_archive_row(c, ix, iw, y, buf, L"已校准", pal::successSoft, pal::success);
    } else {
        draw_archive_row(c, ix, iw, y, L"尚无手动对齐档案（自动识别优先，失败可用 F6 微调保存）",
                         L"未保存", pal::softBg, pal::inkDim);
    }
    y += 50.0f + 10.0f;

    // ---- 立即重新对齐（抓屏实测） ----
    button(c, ids::kSetRealign, RectF(ix, y, 148.0f, 36.0f), L"立即重新对齐", style_secondary(), 12.0f);
    const MeasureResult& mr = c.m.measure_result;
    if (!mr.done) {
        draw_text(g, c.family, L"点一下：最小化本界面 → 抓目标窗口一帧 → 实测 7 个键帽几何并展示。",
                  RectF(ix + 158.0f, y - 2.0f, iw - 158.0f, 40.0f), 11.0f, 400, pal::inkDim, 0, true);
    } else if (!mr.ok) {
        draw_text(g, c.family, L"实测失败：" + mr.message,
                  RectF(ix + 158.0f, y - 2.0f, iw - 158.0f, 40.0f), 11.0f, 400, pal::warning, 0, true);
    } else {
        const std::wstring line =
            std::wstring(L"实测 ") + (mr.client_w ? L"成功" : L"完成") + L"：x=" +
            std::to_wstring((long long)std::llround(mr.cx0)) + L" · y=" +
            std::to_wstring((long long)std::llround(mr.cy)) + L" · 间距 " +
            std::to_wstring((long long)std::llround(mr.spacing)) + L" · 半径 " +
            std::to_wstring((long long)std::llround(mr.key_r)) + L"（" +
            (mr.by_config ? L"目标命中" : L"自动识别") + L"）";
        // 与上方灰色提示文字一致：垂直居中于「立即重新对齐」按钮
        draw_text(g, c.family, line,
                  RectF(ix + 158.0f, y - 2.0f, iw - 158.0f, 40.0f), 11.0f, 500, pal::success, 0, true);
        // 保存为对齐档：放在「立即重新对齐」正下方，按钮尺寸与其一致
        button(c, ids::kSetMeasureSave,
               RectF(ix, y + 44.0f, 148.0f, 36.0f), L"保存为对齐档", style_primary(), 12.0f);
    }
    return y + ((mr.done && mr.ok) ? 92.0f : 56.0f);
}

float draw_settings_advanced(Ctx& c, float ix, float iw, float y) {
    const SettingsState& s = c.m.settings;
    const std::wstring iniPath = c.m.base_dir() + L"\\settings.ini";
    const std::wstring chartDir = c.m.base_dir() + L"\\charts";
    const std::wstring logPath = c.m.base_dir() + L"\\app-run.log";

    setting_row(c, ix, iw, y, 56.0f, L"显示轨道预览",
                L"编辑页右侧的 7 轨轨道预览（可播放、缩放与拖动定位）；关闭后立即生效，写入 [editor] show_track_preview。",
                80.0f);
    toggle_switch(c, ids::kSetPreviewToggle, ix + iw - 42.0f, y + 17.0f, s.show_track_preview);
    y += 56.0f;

    setting_row(c, ix, iw, y, 74.0f, L"配置存储",
                L"生效的设置与键位即时写入 settings.ini（.tmp 原子替换）：" + iniPath, 150.0f);
    button(c, ids::kSetOpenDir, RectF(ix + iw - 96.0f, y + 7.0f, 96.0f, 28.0f),
           L"打开目录", style_secondary(), 11.5f);
    button(c, ids::kSetOpenIni, RectF(ix + iw - 96.0f, y + 39.0f, 96.0f, 28.0f),
           L"打开 ini", style_secondary(), 11.5f);
    y += 74.0f;

    setting_row(c, ix, iw, y, 62.0f, L"谱面目录",
                L"charts\\*.xbgd · 当前 " + std::to_wstring(c.m.charts().size()) + L" 首：" + chartDir,
                122.0f);
    button(c, ids::kSetOpenCharts, RectF(ix + iw - 96.0f, y + 14.0f, 96.0f, 34.0f),
           L"打开目录", style_secondary(), 12.0f);
    y += 62.0f;

    setting_row(c, ix, iw, y, 74.0f, L"格式转换",
                L"把 .xbgd 逆向导出为 MIDI（C4 白键 · 单轨 SMF）或 JSON（bugu-tunes 兼容 sheet）；只读谱面，不改动原谱。",
                150.0f);
    button(c, ids::kSetConvertMidi, RectF(ix + iw - 116.0f, y + 7.0f, 116.0f, 28.0f),
           L"转为 MIDI", style_secondary(), 11.5f);
    button(c, ids::kSetConvertJson, RectF(ix + iw - 116.0f, y + 39.0f, 116.0f, 28.0f),
           L"转为 JSON", style_secondary(), 11.5f);
    y += 74.0f;

    setting_row(c, ix, iw, y, 62.0f, L"运行日志",
                L"校准与跟弹运行记录：" + logPath + L"；尚未生成时会提示。", 122.0f);
    button(c, ids::kSetOpenLog, RectF(ix + iw - 96.0f, y + 14.0f, 96.0f, 34.0f),
           L"查看日志", style_secondary(), 12.0f);
    y += 62.0f;

    setting_row(c, ix, iw, y, 66.0f, L"恢复默认设置",
                L"把玩法判定、显示开关、偏移、目标窗口、对齐、自动弹奏授权与键位恢复为初始值，并写回 settings.ini。",
                122.0f);
    button(c, ids::kSetReset, RectF(ix + iw - 96.0f, y + 16.0f, 96.0f, 34.0f),
           L"恢复默认", style_danger(), 12.0f);
    y += 66.0f + 14.0f;

    const bool ackValid = studio::consent_valid(s.consent);
    const std::wstring ack = !s.consent.granted ? L"未授权"
                             : (ackValid ? L"有效（" + s.consent.date + L"）" : L"已失效（需重读告知）");
    std::wstring status;
    Color status_col = pal::inkDim;
    int status_weight = 500;
    switch (c.m.update_state) {
    case UpdateState::Checking:
        status = L"正在检查版本状态…";
        status_col = pal::inkSecond;
        break;
    case UpdateState::Available:
        status = L"有新版本更新（点此跳转）";
        status_col = pal::accentText;
        status_weight = 600;
        break;
    case UpdateState::Latest:
        status = L"当前已是最新版（点此重新检查）";
        status_col = pal::success;
        break;
    case UpdateState::Failed:
        status = L"检查更新失败（点此重试）";
        status_col = pal::warning;
        break;
    default:
        status = L"点击检查版本状态";
        break;
    }
    draw_about_box(c, ix, y, iw, L"版本与状态", status, status_col, status_weight,
                   L"布谷音盒（BuguBox）v" + studio::kAppVersion + L" · 告知文案 " + studio::kRiskDocHash,
                   L"自动弹奏授权：" + ack + L" · 跟弹层从 settings.ini 读取同一套设置与键位。",
                   L"配置：" + iniPath);
    return y + 122.0f;
}

// ---------------------------------------------------------------- 设置：赞助与鸣谢
float draw_settings_sponsor(Ctx& c, float ix, float iw, float y) {
    Graphics& g = c.g;

    const RectF sponsor(ix, y, iw, 150.0f);
    round_fill(g, sponsor, 12.0f, pal::warningSoft);
    round_stroke(g, sponsor, 12.0f, rgb(240, 214, 166), 1.0f);
    draw_text(g, c.family, L"赞助与支持", RectF(ix + 18.0f, y + 14.0f, iw - 36.0f, 24.0f),
              14.0f, 700, pal::ink, 0);
    draw_text(g, c.family, L"赞助完全自愿，不影响任何功能。",
              RectF(ix + 18.0f, y + 44.0f, iw - 36.0f, 20.0f), 12.0f, 400, pal::inkSecond, 0, true);
    draw_text(g, c.family, L"afdian.com/a/ziyezyk",
              RectF(ix + 18.0f, y + 68.0f, iw - 36.0f, 20.0f), 11.5f, 400, pal::inkDim, 0, true);
    ButtonStyle green = style_primary();
    green.bg = pal::success;
    green.hover_bg = rgb(38, 140, 90);
    green.border = pal::success;
    green.text = pal::white;
    button(c, ids::kSetSponsorPage, RectF(ix + 18.0f, y + 96.0f, 180.0f, 36.0f),
           L"打开爱发电赞助页", green, 12.5f, 9.0f);
    y += 150.0f + 16.0f;

    const RectF others(ix, y, iw, 120.0f);
    round_fill(g, others, 12.0f, pal::softBg);
    round_stroke(g, others, 12.0f, pal::border, 1.0f);
    draw_text(g, c.family, L"作者的其它地方", RectF(ix + 18.0f, y + 14.0f, iw - 36.0f, 24.0f),
              14.0f, 700, pal::ink, 0);
    draw_text(g, c.family, L"GitHub 主页与源码发布都在这里。",
              RectF(ix + 18.0f, y + 44.0f, iw - 36.0f, 20.0f), 12.0f, 400, pal::inkSecond, 0, true);
    button(c, ids::kSetSponsorHome, RectF(ix + 18.0f, y + 72.0f, 106.0f, 34.0f),
           L"B站主页", style_secondary(), 12.5f, 8.0f);
    button(c, ids::kSetSponsorGithub, RectF(ix + 132.0f, y + 72.0f, 118.0f, 34.0f),
           L"GitHub主页", style_secondary(), 12.5f, 8.0f);
    y += 120.0f + 18.0f;

    // 鸣谢
    draw_text(g, c.family,
              L"在此感谢《布谷小调》的开发者@B站翊小久，以及所有的谱面创作者们",
              RectF(ix + 4.0f, y, iw - 8.0f, 24.0f), 12.5f, 600, pal::ink, 0, true);
    return y + 24.0f;
}

// 改键捕获目标显示名：普通绑定项用 binding_name，键组槽位（编码 >= kKeyCaptureHorizBase）用组名
std::wstring key_capture_name(int cap) {
    if (cap >= kKeyCaptureBrickBase) return brick_binding_name(cap - kKeyCaptureBrickBase);
    if (cap >= kKeyCaptureHorizBase) {
        const int flat = cap - kKeyCaptureHorizBase;
        return group_binding_name(flat / keys::MaxGroupKeys);
    }
    return binding_name(cap);
}

// ---------------------------------------------------------------- 设置：按键绑定
// 所有跟弹层会监听的按键都在这里改：7 个轨道键合并为一张「游戏键位设置」入口卡，
// 点开进入详情（7 条轨道键逐个改绑）；其余动作键（播放/暂停 / 重新对齐 / 手动对齐 / 退出）
// 留在列表里。下方「2K / 1K 按键绑定」为折叠谱的显示轨配键组：2K（横向与竖向通用）F 轨 / J 轨
// 各 1–4 键（默认 F D S A / J K L ;），1K 单轨 1–8 键（默认 F D S A J K L ;）；
// 折叠谱面下按组内任意键都判定为该轨。点击键块进入捕获态（外壳把下一次
// WM_KEYDOWN 交给 bind_key / group_bind_key 校验），键块右侧 × 移除，满员后不可再添加。
float draw_settings_keys(Ctx& c, float ix, float iw, float y) {
    auto draw_row = [&](int i, float ry) {
        const float rh = 44.0f;
        const bool cap = (c.capturing == i);
        if (cap)
            round_fill(c.g, RectF(ix - 10.0f, ry + 2.0f, iw + 20.0f, rh - 4.0f), 9.0f,
                       pal::accentSoft);
        draw_text(c.g, c.family, binding_name(i), RectF(ix + (cap ? 6.0f : 0.0f), ry, iw - 150.0f, rh),
                  13.0f, cap ? 600 : 500, cap ? pal::accentText : pal::ink, 0, true);
        const std::wstring id = ids::kKeyBindPrefix + std::to_wstring(i);
        const RectF br(ix + iw - 112.0f, ry + 6.0f, 112.0f, 32.0f);
        button(c, id, br, cap ? L"按下新按键…" : key_label(c.m.keys.get(i)),
               cap ? style_soft() : style_secondary(), 12.5f, 8.0f);
        divider(c, ix, ix + iw, ry + rh - 1.0f);
    };

    auto draw_group_row = [&](int g, float ry) {
        const float rh = 46.0f;
        const int n = c.m.keys.group_count(g);
        const int maxK = c.m.keys.group_max_keys(g);
        const float chipH = 30.0f, chipGap = 6.0f, delW = 20.0f, addW = 78.0f;
        float widths[keys::MaxGroupKeys] = {};
        float total = 0.0f;
        for (int s = 0; s < n; ++s) {
            const std::wstring lbl = key_label(c.m.keys.group_key(g, s));
            widths[s] = std::max(44.0f, text_w(c.g, c.family, lbl, 12.5f, 600) + 20.0f +
                                           (n > 1 ? delW : 0.0f));
            total += widths[s] + (s ? chipGap : 0.0f);
        }
        const bool canAdd = n < maxK;
        total += chipGap + addW;   // 未满显示「＋ 添加」，已满用同宽占位提示，列对齐不跳
        float x = ix + iw - total;
        const float cy = ry + rh * 0.5f;
        draw_text(c.g, c.family, group_binding_name(g),
                  RectF(ix, ry, std::max(40.0f, x - ix - 10.0f), rh), 12.5f, 500, pal::ink, 0, true);
        for (int s = 0; s < n; ++s) {
            const int flat = g * keys::MaxGroupKeys + s;
            const bool capNow = (c.capturing == kKeyCaptureHorizBase + flat);
            const std::wstring kid = ids::kHorizKeyPrefix + std::to_wstring(flat);
            const RectF r(x, cy - chipH * 0.5f, widths[s], chipH);
            const bool hov = hovered(c, kid);
            round_fill(c.g, r, 8.0f, capNow ? pal::accentSoft : (hov ? pal::softHover : pal::white));
            round_stroke(c.g, r, 8.0f, capNow ? pal::accent : pal::border, 1.0f);
            draw_text(c.g, c.family, capNow ? L"…" : key_label(c.m.keys.group_key(g, s)),
                      RectF(x, r.Y, widths[s] - (n > 1 ? delW : 0.0f), chipH), 12.5f, 600,
                      capNow ? pal::accentText : pal::ink, 1, false);
            c.hits.push_back({kid, r});
            if (n > 1) {
                // 右侧 × 移除区（比键块后登记，命中时优先于改键）
                const std::wstring did = ids::kHorizDelPrefix + std::to_wstring(flat);
                const RectF dr(x + widths[s] - delW, r.Y, delW, chipH);
                const bool dhov = hovered(c, did);
                draw_icon(c.g, Icon::Close,
                          RectF(dr.X + 4.0f, dr.Y + (chipH - 12.0f) * 0.5f, 12.0f, 12.0f),
                          dhov ? pal::danger : pal::inkDim, 1.5f);
                c.hits.push_back({did, dr});
            }
            x += widths[s] + chipGap;
        }
        if (canAdd) {
            const bool capNow = (c.capturing == kKeyCaptureHorizBase + g * keys::MaxGroupKeys + n);
            const std::wstring aid = ids::kHorizAddPrefix + std::to_wstring(g);
            const RectF ar(x, cy - chipH * 0.5f, addW, chipH);
            const bool hov = hovered(c, aid);
            round_fill(c.g, ar, 8.0f, capNow ? pal::accentSoft : (hov ? pal::softHover : pal::softBg));
            round_stroke(c.g, ar, 8.0f, capNow ? pal::accent : pal::border, 1.0f);
            draw_text(c.g, c.family, capNow ? L"请按键…" : L"＋ 添加",
                      RectF(ar.X, ar.Y, ar.Width, ar.Height), 11.5f, 600,
                      capNow ? pal::accentText : pal::inkSecond, 1, true);
            c.hits.push_back({aid, ar});
        } else {
            draw_text(c.g, c.family, L"已满 " + std::to_wstring(maxK) + L" 键",
                      RectF(x, cy - 12.0f, addW, 24.0f), 10.5f, 500, pal::inkDim, 1, false);
        }
        divider(c, ix, ix + iw, ry + rh - 1.0f);
    };

    auto draw_brick_row = [&](int b, float ry) {
        const float rh = 44.0f;
        const bool cap = (c.capturing == kKeyCaptureBrickBase + b);
        if (cap)
            round_fill(c.g, RectF(ix - 10.0f, ry + 2.0f, iw + 20.0f, rh - 4.0f), 9.0f,
                       pal::accentSoft);
        draw_text(c.g, c.family, brick_binding_name(b),
                  RectF(ix + (cap ? 6.0f : 0.0f), ry, iw - 150.0f, rh),
                  13.0f, cap ? 600 : 500, cap ? pal::accentText : pal::ink, 0, true);
        const std::wstring id = ids::kBrickKeyPrefix + std::to_wstring(b);
        const RectF br(ix + iw - 112.0f, ry + 6.0f, 112.0f, 32.0f);
        button(c, id, br, cap ? L"按下新按键…" : key_label(c.m.keys.brick_get(b)),
               cap ? style_soft() : style_secondary(), 12.5f, 8.0f);
        divider(c, ix, ix + iw, ry + rh - 1.0f);
    };

    if (c.m.settings_keys_detail) {
        // 详情页：返回按钮 + 7 条轨道键
        button(c, ids::kSetKeysBack, RectF(ix, y, 96.0f, 32.0f), L"← 返回",
               style_secondary(), 12.0f, 8.0f);
        draw_text(c.g, c.family, L"游戏键位设置",
                  RectF(ix + 112.0f, y + 2.0f, iw - 112.0f, 28.0f), 13.5f, 600, pal::ink, 0, true);
        y += 42.0f;
        for (int i = 0; i < keys::LaneCount; ++i) {
            draw_row(i, y);
            y += 44.0f;
        }
    } else if (c.m.settings_more_keys_detail) {
        // 二级页：更多玩法键位设置（1K 折叠键组 / 2K 键组 / 无轨接取三键 / 预留）
        button(c, ids::kSetMoreKeysBack, RectF(ix, y, 96.0f, 32.0f), L"← 返回",
               style_secondary(), 12.0f, 8.0f);
        draw_text(c.g, c.family, L"更多玩法键位设置",
                  RectF(ix + 112.0f, y + 2.0f, iw - 112.0f, 28.0f), 13.5f, 600, pal::ink, 0, true);
        y += 44.0f;
        auto section = [&](const wchar_t* head, const wchar_t* tip) {
            draw_text(c.g, c.family, head, RectF(ix, y, 200.0f, 24.0f), 12.5f, 600, pal::ink, 0, true);
            if (tip && tip[0]) {
                const float tw = text_w(c.g, c.family, head, 12.5f, 600);
                draw_text(c.g, c.family, tip,
                          RectF(ix + tw + 12.0f, y, std::max(0.0f, iw - tw - 12.0f), 24.0f),
                          10.5f, 400, pal::inkDim, 0, true);
            }
            y += 26.0f;
        };
        section(L"① 1K 折叠谱键组", L"1K 折叠谱面下组内任意键都判定为该轨 · 1–8 键");
        draw_group_row(keys::Group1K, y);
        y += 46.0f;
        y += 6.0f;
        section(L"② 2K 键组（F 轨 / J 轨）", L"2K（横向 / 竖向）每组最多 4 键，两组 2K 之间不可重复");
        draw_group_row(keys::Group2KF, y);
        y += 46.0f;
        draw_group_row(keys::Group2KJ, y);
        y += 46.0f;
        y += 6.0f;
        section(L"③ 无轨接取键组", L"无轨接取玩法：左移 / 右移 / 加速（三键互不重复，按住状态轮询）");
        for (int b = 0; b < keys::BrickKeyCount; ++b) {
            draw_brick_row(b, y);
            y += 44.0f;
        }
        y += 6.0f;
        section(L"④ 后续玩法键组（预留）", L"3k舞台 / 4k防御：开发中，键组位置已预留");
        draw_text(c.g, c.family, L"3k舞台 · 待开放    4k防御 · 待开放",
                  RectF(ix, y, iw, 28.0f), 11.5f, 400, pal::inkDim, 0, true);
        y += 30.0f;
    } else {
        // 入口卡：整卡可点，显示当前 7 个轨道键
        const float rh = 60.0f;
        const RectF r(ix, y, iw, rh);
        const bool hov = hovered(c, ids::kSetKeysCard);
        round_fill(c.g, r, 12.0f, hov ? pal::accentSoft : pal::softBg);
        round_stroke(c.g, r, 12.0f, hov ? pal::accent : pal::border, 1.0f);
        draw_text(c.g, c.family, L"游戏键位设置",
                  RectF(ix + 16.0f, y + 9.0f, iw - 80.0f, 22.0f), 13.5f, 600, pal::ink, 0, true);
        std::wstring cur = L"轨道 1–7 · 当前：";
        for (int i = 0; i < keys::LaneCount; ++i) {
            if (i) cur += L" / ";
            cur += key_label(c.m.keys.get(i));
        }
        if (!studio::consent_valid(c.m.settings.consent)) cur += L" · 更改需先完成风险告知授权";
        draw_text(c.g, c.family, cur, RectF(ix + 16.0f, y + 33.0f, iw - 80.0f, 18.0f),
                  11.5f, 400, pal::inkDim, 0, true);
        draw_icon(c.g, Icon::ChevronRight, RectF(ix + iw - 34.0f, y + rh * 0.5f - 9.0f, 18.0f, 18.0f),
                  pal::inkDim, 1.8f);
        c.hits.push_back({ids::kSetKeysCard, r});
        y += rh + 10.0f;
        for (int i = keys::LaneCount; i < keys::Count; ++i) {
            draw_row(i, y);
            y += 44.0f;
        }
        // 更多玩法键位设置入口卡：1K 折叠键组 / 2K 键组 / 无轨接取三键 / 预留
        {
            const float rh2 = 60.0f;
            const RectF r2(ix, y, iw, rh2);
            const bool hov2 = hovered(c, ids::kSetMoreKeysCard);
            round_fill(c.g, r2, 12.0f, hov2 ? pal::accentSoft : pal::softBg);
            round_stroke(c.g, r2, 12.0f, hov2 ? pal::accent : pal::border, 1.0f);
            draw_text(c.g, c.family, L"更多玩法键位设置",
                      RectF(ix + 16.0f, y + 9.0f, iw - 80.0f, 22.0f), 13.5f, 600, pal::ink, 0, true);
            std::wstring cur2 = L"1K / 2K 键组 · 无轨接取：左移 " +
                                key_label(c.m.keys.brick_get(keys::BrickLeft)) + L" / 右移 " +
                                key_label(c.m.keys.brick_get(keys::BrickRight)) + L" / 加速 " +
                                key_label(c.m.keys.brick_get(keys::BrickBoost));
            draw_text(c.g, c.family, cur2, RectF(ix + 16.0f, y + 33.0f, iw - 80.0f, 18.0f),
                      11.5f, 400, pal::inkDim, 0, true);
            draw_icon(c.g, Icon::ChevronRight,
                      RectF(ix + iw - 34.0f, y + rh2 * 0.5f - 9.0f, 18.0f, 18.0f),
                      pal::inkDim, 1.8f);
            c.hits.push_back({ids::kSetMoreKeysCard, r2});
            y += rh2 + 10.0f;
        }
    }
    y += 8.0f;
    if (c.capturing >= 0) {
        draw_text(c.g, c.family,
                  L"正在为「" + key_capture_name(c.capturing) + L"」改键：按下新按键，Esc 取消",
                  RectF(ix, y + 2.0f, iw - 130.0f, 28.0f), 11.5f, 600, pal::accentText, 0, true);
    } else if (c.m.settings_keys_detail || c.m.settings_more_keys_detail) {
        draw_text(c.g, c.family,
                  L"点击按键块改绑：游戏固定 A S D F J K L，改绑后按新键即向游戏发送该轨固定键（轨道 1 改 Z → 按 Z 发 A）；改动即时保存，Esc 取消",
                  RectF(ix, y + 2.0f, iw - 130.0f, 28.0f), 11.0f, 400, pal::inkDim, 0, true);
    } else {
        draw_text(c.g, c.family,
                  L"改动即时保存到 settings.ini；启动先对齐，按「播放 / 暂停」键开始滚动；Esc 取消改键。",
                  RectF(ix, y + 2.0f, iw - 130.0f, 28.0f), 11.0f, 400, pal::inkDim, 0, true);
    }
    button(c, ids::kSetKeysReset, RectF(ix + iw - 116.0f, y, 116.0f, 32.0f), L"恢复默认按键",
           style_secondary(), 11.5f, 8.0f);
    return y + 32.0f;
}

void draw_settings(Ctx& c, const RectF& a) {
    Graphics& g = c.g;
    const float leftW = 190.0f;
    const float gap = 18.0f;
    const RectF navR(a.X, a.Y, leftW, 10.0f + (float)kSettingsTabCount * 44.0f + 8.0f);
    round_fill(g, navR, 14.0f, pal::card);
    round_stroke(g, navR, 14.0f, pal::border, 1.0f);

    const wchar_t* tabs[kSettingsTabCount] = {L"玩法与判定", L"按键绑定", L"赞助与鸣谢",
                                              L"目标窗口与对齐", L"高级"};
    for (int i = 0; i < kSettingsTabCount; ++i) {
        const std::wstring id = ids::kSetTabPrefix + std::to_wstring(i);
        const RectF r(a.X + 10.0f, a.Y + 12.0f + i * 44.0f, leftW - 20.0f, 40.0f);
        const bool sel = ((int)c.m.settings_tab == i);
        const bool hov = hovered(c, id);
        if (sel) {
            round_fill(g, r, 9.0f, pal::accentSoft);
            round_fill(g, RectF(r.X, r.Y + 10.0f, 3.0f, 20.0f), 1.5f, pal::accent);
        } else if (hov) {
            round_fill(g, r, 9.0f, pal::softHover);
        }
        draw_text(g, c.family, tabs[i], RectF(r.X + 16.0f, r.Y, r.Width - 24.0f, r.Height),
                  12.5f, sel ? 600 : 500, sel ? pal::accentText : pal::inkSecond, 0, true);
        c.hits.push_back({id, r});
    }

    const RectF card(a.X + leftW + gap, a.Y, a.Width - leftW - gap, a.Height);
    round_fill(g, card, 14.0f, pal::card);
    round_stroke(g, card, 14.0f, pal::border, 1.0f);
    const float ix = card.X + 28.0f;
    const float iw = card.Width - 56.0f;

    const wchar_t* descs[kSettingsTabCount] = {
        L"演奏悬浮层的判定档位、偏移与显示开关；改动即时保存，下次开始跟弹生效。",
        L"轨道键改绑=按新键发游戏固定键 A–L（属截获输入，须先完成风险告知授权）；另有 5 个动作键与 2K / 1K 键组。",
        L"赞助完全自愿，不影响任何功能；外链用系统默认浏览器打开。也在此鸣谢《布谷小调》与所有谱面创作者。",
        L"目标窗口不写死；自动对齐失败时回退设计尺寸，或在跟弹层按「手动对齐」微调按键大小 / 位置 / 间距并保存。",
        L"编辑页轨道预览、配置与日志入口、格式转换、恢复默认；生效项以 settings.ini 原子替换写入程序目录。",
    };
    const int tab = std::max(0, std::min(kSettingsTabCount - 1, (int)c.m.settings_tab));
    draw_text(g, c.family, tabs[tab], RectF(ix, card.Y + 20.0f, iw, 24.0f), 16.0f, 600,
              pal::ink, 0);
    draw_text(g, c.family, descs[tab], RectF(ix, card.Y + 48.0f, iw, 20.0f), 11.5f, 400,
              pal::inkDim, 0, true);
    divider(c, ix, ix + iw, card.Y + 78.0f);

    // 正文区（裁剪 + 纵向滚动）：小窗口下内容超出卡片时可用滚轮 / 拖动滚动条查看
    const float y0 = card.Y + 90.0f;
    const float viewTop = card.Y + 86.0f;
    const float viewBottom = card.GetBottom() - 12.0f;
    const float viewH = std::max(1.0f, viewBottom - viewTop);
    const float viewX = card.X + 2.0f;
    const float viewW = card.Width - 4.0f;
    float scroll = std::max(0.0f, std::min(c.m.settings_scroll, c.m.settings_scroll_max));
    if (c.m.settings_scroll_max <= 0.0f) scroll = 0.0f;

    const size_t hitStart = c.hits.size();
    GraphicsState clipState = g.Save();
    g.SetClip(RectF(viewX, viewTop, viewW, viewH), CombineModeIntersect);
    float bottom = y0;
    switch (c.m.settings_tab) {
    case SettingsTab::Gameplay:   bottom = draw_settings_gameplay(c, ix, iw, y0 - scroll); break;
    case SettingsTab::Keys:       bottom = draw_settings_keys(c, ix, iw, y0 - scroll); break;
    case SettingsTab::Sponsor:    bottom = draw_settings_sponsor(c, ix, iw, y0 - scroll); break;
    case SettingsTab::Target:     bottom = draw_settings_target(c, ix, iw, y0 - scroll); break;
    case SettingsTab::Advanced:   bottom = draw_settings_advanced(c, ix, iw, y0 - scroll); break;
    }
    g.Restore(clipState);

    // 可视区外的控件不保留命中区（否则滚动出屏的按钮仍可被点击到别处）
    for (size_t i = hitStart; i < c.hits.size();) {
        RectF& r = c.hits[i].rect;
        const float x0 = std::max(r.X, viewX);
        const float y0c = std::max(r.Y, viewTop);
        const float x1 = std::min(r.X + r.Width, viewX + viewW);
        const float y1 = std::min(r.Y + r.Height, viewBottom);
        if (x1 <= x0 + 0.5f || y1 <= y0c + 0.5f) {
            c.hits.erase(c.hits.begin() + (std::ptrdiff_t)i);
        } else {
            r = RectF(x0, y0c, x1 - x0, y1 - y0c);
            ++i;
        }
    }

    const float contentH = std::max(viewH, bottom - y0 + scroll);
    const float maxScroll = std::max(0.0f, contentH - viewH);
    c.m.settings_scroll_max = maxScroll;
    if (c.m.settings_scroll < 0.0f) c.m.settings_scroll = 0.0f;
    if (c.m.settings_scroll > maxScroll) c.m.settings_scroll = maxScroll;

    // 滚动条：仅内容超出可视区时显示，支持拖动与滚轮；样式与谱面列表滚动条一致
    if (maxScroll > 0.5f) {
        const float sbX = card.GetRight() - 14.0f;
        const float sbTop = viewTop + 2.0f;
        const float sbH = std::max(1.0f, viewH - 4.0f);
        round_fill(g, RectF(sbX, sbTop, 4.0f, sbH), 2.0f, pal::softBg);
        const float thumbH = std::min(sbH, std::max(24.0f, sbH * (viewH / contentH)));
        const float thumbY = sbTop + (sbH - thumbH) * (scroll / maxScroll);
        const bool sbHov = hovered(c, ids::kSetScroll);
        round_fill(g, RectF(sbX, thumbY, 4.0f, thumbH), 2.0f,
                   sbHov ? pal::accent : pal::borderStrong);
        c.hits.push_back({ids::kSetScroll, RectF(sbX - 7.0f, sbTop, 18.0f, sbH)});
    }
}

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

    // 压暗背景，卡片居中
    SolidBrush dim(Color(132, 15, 21, 35));
    g.FillRectangle(&dim, 0.0f, 0.0f, (float)c.W, (float)c.H);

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
    const float x = ((float)c.W - w) * 0.5f;
    const float y = ((float)c.H - cardH) * 0.5f;
    const RectF card(x, y, w, cardH);

    round_fill(g, RectF(x + 4.0f, y + 6.0f, w, cardH), 16.0f, Color(56, 10, 15, 26));
    round_fill(g, card, 16.0f, pal::card);
    round_stroke(g, card, 16.0f, pal::border, 1.0f);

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
    SolidBrush dim(Color(132, 15, 21, 35));
    g.FillRectangle(&dim, 0.0f, 0.0f, (float)c.W, (float)c.H);

    const float w = std::min(560.0f, (float)c.W - 64.0f);
    const float cardH = 316.0f;
    const float x = ((float)c.W - w) * 0.5f;
    const float y = ((float)c.H - cardH) * 0.5f;
    const RectF card(x, y, w, cardH);
    round_fill(g, RectF(x + 4.0f, y + 6.0f, w, cardH), 16.0f, Color(56, 10, 15, 26));
    round_fill(g, card, 16.0f, pal::card);
    round_stroke(g, card, 16.0f, pal::border, 1.0f);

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
    SolidBrush dim(Color(132, 15, 21, 35));
    g.FillRectangle(&dim, 0.0f, 0.0f, (float)c.W, (float)c.H);

    const float w = std::min(620.0f, (float)c.W - 64.0f);
    const float cardH = 292.0f;
    const float x = ((float)c.W - w) * 0.5f;
    const float y = ((float)c.H - cardH) * 0.5f;
    const RectF card(x, y, w, cardH);
    round_fill(g, RectF(x + 4.0f, y + 6.0f, w, cardH), 16.0f, Color(56, 10, 15, 26));
    round_fill(g, card, 16.0f, pal::card);
    round_stroke(g, card, 16.0f, pal::border, 1.0f);

    const float ix = x + 26.0f;
    const float iw = w - 52.0f;
    draw_text(g, c.family, L"多键折叠", RectF(ix, y + 18.0f, iw - 80.0f, 28.0f), 16.0f, 600,
              pal::ink, 0);
    draw_text(g, c.family, L"Esc 关闭", RectF(x + w - 26.0f - 80.0f, y + 22.0f, 80.0f, 22.0f),
              10.5f, 400, pal::inkDim, 2);

    const bool folded = c.m.editor_is_folded();
    const bool brick = c.m.editor_is_brick();
    const bool horiz = c.m.editor_fold_horizontal();
    const std::wstring status = brick
        ? std::wstring(L"当前：无轨接取谱")
        : (folded
            ? (horiz ? std::wstring(L"当前：折叠谱 · 布谷快跑")
                     : L"当前：折叠谱 · " + std::to_wstring(c.m.editor_fold_keys()) + L" 键")
            : L"当前：普通 7 键谱");
    draw_text(g, c.family, status, RectF(ix, y + 50.0f, iw, 20.0f), 12.0f, 600,
              (folded || brick) ? pal::accentText : pal::inkSecond, 0, true);
    draw_text(g, c.family,
              brick ? L"无轨接取：盘子接住下落音符，软件自动按原音级发键；副本可改 x 头 / 尾，节奏与原始音级不变。"
                    : (folded ? (horiz ? L"布谷快跑：左侧两键竖排、音符从右向左横向滚动；可改显示轨 / 合并长按，节奏与原始音级不变。"
                                       : L"折叠谱只微调折叠布局：改显示轨 / 合并长按，节奏与原始音级不变；改节奏请到 7 键原谱。")
                              : L"复制新谱（原名-Nk）并保存，原谱不动；按按键频率生成 交互 / 楼梯 / 纵连 / 散键；「布谷快跑」为横移 2 键谱；「无轨接取」为独立无轨玩法。"),
              RectF(ix, y + 72.0f, iw, 20.0f), 11.0f, 400, pal::inkSecond, 0, true);

    // 键数行：1 键 ~ 6 键（2 键 = 竖向 2K，保持不变）
    draw_text(g, c.family, L"转换为折叠谱（选键数）", RectF(ix, y + 100.0f, iw, 20.0f),
              12.0f, 600, pal::ink, 0);
    const float kw = (iw - 5.0f * 6.0f) / 6.0f;
    for (int i = 0; i < 6; ++i) {
        const RectF r(ix + i * (kw + 6.0f), y + 124.0f, kw, 36.0f);
        const std::wstring id = ids::kFoldKeysPrefix + std::to_wstring(i + 1);
        const bool sel = !c.m.fold_panel_brick && !c.m.fold_panel_horiz &&
                         c.m.fold_panel_keys == i + 1;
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

    // 玩法模式行：无轨接取独立新玩法；布谷快跑 = 2 键横移折叠；3k舞台 / 4k防御 先占位（点击提示开发中）
    draw_text(g, c.family, L"玩法模式（无轨接取 / 布谷快跑已实现；3k舞台 / 4k防御 开发中占位）",
              RectF(ix, y + 172.0f, iw, 20.0f), 12.0f, 600, pal::ink, 0);
    const wchar_t* modeLabels[4] = {L"无轨接取", L"布谷快跑", L"3k舞台", L"4k防御"};
    const float mw = (iw - 3.0f * 6.0f) / 4.0f;
    for (int i = 0; i < 4; ++i) {
        const RectF r(ix + i * (mw + 6.0f), y + 196.0f, mw, 36.0f);
        const int n = i + 1;
        const bool muse = (n == 2);
        const bool brickBtn = (n == 1);
        const std::wstring id = muse ? ids::kFoldHoriz2K
                                     : ids::kFoldModePrefix + std::to_wstring(n);
        const bool sel = brickBtn ? c.m.fold_panel_brick : (muse && c.m.fold_panel_horiz && !c.m.fold_panel_brick);
        if (sel) {
            round_fill(g, r, 8.0f, pal::accentSoft);
            round_stroke(g, r, 8.0f, pal::accent, 1.4f);
        } else {
            round_fill(g, r, 8.0f, hovered(c, id) ? pal::softHover : pal::fieldBg);
            round_stroke(g, r, 8.0f, pal::border, 1.0f);
        }
        draw_text(g, c.family, modeLabels[i], r, 12.0f, sel ? 600 : 500,
                  sel ? pal::accentText : ((muse || brickBtn) ? pal::inkSecond : pal::inkDim), 1);
        c.hits.push_back({id, r});
    }

    const RectF closeR(x + w - 26.0f - 88.0f, y + cardH - 46.0f, 88.0f, 32.0f);
    button(c, ids::kFoldClose, closeR, L"关闭", style_ghost(), 12.0f, 8.0f);
    const RectF convertR(closeR.X - 10.0f - 128.0f, closeR.Y, 128.0f, 32.0f);
    button(c, ids::kFoldApply, convertR, L"复制并转换", style_primary(), 12.0f, 8.0f);
    const RectF unfoldR(convertR.X - 10.0f - 88.0f, convertR.Y, 88.0f, 32.0f);
    ButtonStyle unStyle = folded ? style_secondary() : style_ghost();
    if (!folded) unStyle.text = pal::inkDim;
    button(c, ids::kFoldUnfold, unfoldR, L"还原普通谱", unStyle, 11.5f, 6.0f);
}

void draw_target_picker(Ctx& c) {
    if (!c.m.target_picker_visible || c.m.page != Page::Settings) return;
    Graphics& g = c.g;
    SolidBrush dim(Color(132, 15, 21, 35));
    g.FillRectangle(&dim, 0.0f, 0.0f, (float)c.W, (float)c.H);

    const float w = std::min(660.0f, (float)c.W - 64.0f);
    const float cardH = std::min(560.0f, (float)c.H - 80.0f);
    const float x = ((float)c.W - w) * 0.5f;
    const float y = ((float)c.H - cardH) * 0.5f;
    const RectF card(x, y, w, cardH);
    round_fill(g, RectF(x + 4.0f, y + 6.0f, w, cardH), 16.0f, Color(56, 10, 15, 26));
    round_fill(g, card, 16.0f, pal::card);
    round_stroke(g, card, 16.0f, pal::border, 1.0f);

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
    round_fill(g, RectF(ix, listY, iw, listH), 8.0f, pal::fieldBg);
    const float rowH = 40.0f;
    const int visibleRows = std::max(1, (int)(listH / rowH));
    const int count = (int)c.m.window_picks.size();
    for (int i = 0; i < std::min(count, visibleRows); ++i) {
        const WindowPickItem& it = c.m.window_picks[(size_t)i];
        const RectF rr(ix + 4.0f, listY + 4.0f + i * rowH, iw - 8.0f, rowH - 3.0f);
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
        c.hits.push_back({id, rr});
    }
    if (count == 0) {
        draw_text(g, c.family, L"没有可选择的窗口（最小化 / 不可见 / 过小的窗口已排除）。",
                  RectF(ix + 12.0f, listY + 12.0f, iw - 24.0f, 30.0f),
                  11.0f, 400, pal::inkDim, 0, true);
    } else if (count > visibleRows) {
        draw_text(g, c.family, L"还有 " + std::to_wstring(count - visibleRows) + L" 个窗口未显示（关掉一些窗口再试）。",
                  RectF(ix, listY + listH - 20.0f, iw, 18.0f), 10.0f, 400, pal::inkDim, 2, true);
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
    SolidBrush dim(Color(150, 12, 18, 32));
    g.FillRectangle(&dim, 0.0f, 0.0f, (float)c.W, (float)c.H);

    const float w = std::min(760.0f, (float)c.W - 56.0f);
    const float cardH = std::min(588.0f, (float)c.H - 56.0f);
    const float x = ((float)c.W - w) * 0.5f;
    const float y = ((float)c.H - cardH) * 0.5f;
    const RectF card(x, y, w, cardH);
    round_fill(g, RectF(x + 5.0f, y + 7.0f, w, cardH), 16.0f, Color(60, 10, 15, 26));
    round_fill(g, card, 16.0f, pal::card);
    round_stroke(g, card, 16.0f, pal::border, 1.0f);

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
    const float sbX = body.GetRight() - 10.0f;
    const float sbTop = body.Y + 4.0f;
    const float sbH = body.Height - 8.0f;
    round_fill(g, RectF(sbX, sbTop, 4.0f, sbH), 2.0f, pal::softBg);
    if (maxScroll > 0.5f) {
        const float totalH = maxScroll + bodyH;
        const float thumbH = std::min(sbH, std::max(24.0f, sbH * (bodyH / totalH)));
        const float thumbY = sbTop + (sbH - thumbH) * (scroll / maxScroll);
        round_fill(g, RectF(sbX, thumbY, 4.0f, thumbH), 2.0f,
                   hovered(c, ids::kRiskScroll) ? pal::accent : pal::borderStrong);
        c.hits.push_back({ids::kRiskScroll, RectF(sbX - 7.0f, sbTop, 18.0f, sbH)});
    }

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
    SolidBrush dim(Color(170, 18, 24, 36));
    g.FillRectangle(&dim, 0.0f, 0.0f, (float)c.W, (float)c.H);

    const float w = std::min(560.0f, (float)c.W - 56.0f);
    const float h = std::min(396.0f, (float)c.H - 56.0f);
    const float x = ((float)c.W - w) * 0.5f;
    const float y = ((float)c.H - h) * 0.5f;
    const RectF card(x, y, w, h);
    round_fill(g, RectF(x + 5.0f, y + 7.0f, w, h), 16.0f, Color(60, 10, 15, 26));
    round_fill(g, card, 16.0f, pal::card);
    round_stroke(g, card, 16.0f, pal::border, 1.0f);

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

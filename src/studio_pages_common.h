// studio_pages_common.h —— studio_pages 系列页面绘制文件的内部共享工具（不对外公开）
//
// studio_pages.cpp           外壳（侧栏 / 页头 / toast）与谱面选择页
// studio_pages_editor.cpp    谱面编辑页
// studio_pages_settings.cpp  设置页
// studio_pages_modals.cpp    弹窗（导入报告 / 量化 / 折叠 / 目标选择 / 风险告知 / 欢迎）
// 四者共享的折行缓存、模态骨架等以 inline 定义在此，避免多份拷贝。
#pragma once

#include "studio_ui_internal.h"
#include "common_util.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <functional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace Gdiplus;

namespace studio {
namespace ui {

// ---------------------------------------------------------------- 小工具
inline Color mixc(const Color& a, const Color& b, float t) {
    return rgb((int)std::lround(a.GetR() * t + b.GetR() * (1.0f - t)),
               (int)std::lround(a.GetG() * t + b.GetG() * (1.0f - t)),
               (int)std::lround(a.GetB() * t + b.GetB() * (1.0f - t)));
}

inline std::wstring ms_text_us(int64_t us) {
    // 事件表统一显示整毫秒（四舍五入），不再出现 235.4 这类小数
    return std::to_wstring((long long)std::llround(static_cast<double>(us) / 1000.0));
}

inline std::wstring format_duration(int sec) {
    if (sec <= 0) return L"—";
    wchar_t buf[32];
    swprintf(buf, 32, L"%d:%02d", sec / 60, sec % 60);
    return buf;
}

// 预览进度条时间：m:ss.t（十分之一秒）
inline std::wstring clock_tenths_us(int64_t us) {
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
inline std::wstring clock_min_us(int64_t us) {
    if (us < 0) us = 0;
    const int64_t sec = us / 1000000;
    wchar_t buf[32];
    swprintf(buf, 32, L"%lld:%02d", (long long)(sec / 60), (int)(sec % 60));
    return buf;
}

inline std::wstring meta_line(const ChartSummary& ch) {
    if (ch.draft) return L"0 音符 · 等待录入";
    return std::to_wstring(ch.note_count) + L" 音符 · " + std::to_wstring(ch.bpm) +
           L" BPM · " + format_duration(ch.duration_sec);
}

// 两处更新状态展示（侧栏底部卡 / 设置页「版本与状态」）共用文案、字重与颜色映射：
// 浅色主题（设置页）与深色侧栏（含卡片悬停态）各一张 tone → 颜色表，避免两处开关漂移。
enum class UpdateTone { Idle, Checking, Available, Latest, Failed };
struct UpdateStatusView {
    std::wstring text;
    int weight;
    UpdateTone tone;
};

inline UpdateStatusView update_status_view(UpdateState st) {
    switch (st) {
    case UpdateState::Checking:  return {L"正在检查版本状态…", 400, UpdateTone::Checking};
    case UpdateState::Available: return {L"有新版本更新（点此跳转）", 600, UpdateTone::Available};
    case UpdateState::Latest:    return {L"当前已是最新版（点此重新检查）", 400, UpdateTone::Latest};
    case UpdateState::Failed:    return {L"检查更新失败（点此重试）", 400, UpdateTone::Failed};
    default:                     return {L"点击检查版本状态", 400, UpdateTone::Idle};
    }
}

inline Color update_status_color(UpdateTone tone, bool sidebar, bool hover = false) {
    if (!sidebar) {
        switch (tone) {
        case UpdateTone::Checking:  return pal::inkSecond;
        case UpdateTone::Available: return pal::accentText;
        case UpdateTone::Latest:    return pal::success;
        case UpdateTone::Failed:    return pal::warning;
        default:                    return pal::inkDim;
        }
    }
    // 侧栏深色底：顺序同 UpdateTone（Idle / Checking / Available / Latest / Failed）
    static const Color kBase[5] = {
        pal::sidebarDim, pal::sidebarText, pal::sidebarIconAct, rgb(124, 208, 166), rgb(226, 160, 82)};
    static const Color kHover[5] = {
        rgb(190, 201, 220), rgb(214, 224, 240), rgb(198, 214, 255), rgb(170, 224, 199), rgb(246, 190, 120)};
    const int i = static_cast<int>(tone);
    return (hover ? kHover : kBase)[(i >= 0 && i <= 4) ? i : 0];
}

// 模态弹窗骨架：压暗背景 + 居中圆角卡片（阴影 / 描边），返回卡片矩形。
// 保留 dim / 阴影参数以便各弹窗沿用原有色调，其余布局由调用方按返回矩形展开。
struct ModalCardStyle {
    Color dim = Color(132, 15, 21, 35);
    float shadow_dx = 4.0f;
    float shadow_dy = 6.0f;
    Color shadow = Color(56, 10, 15, 26);
};

inline RectF modal_card(Ctx& c, float w, float cardH, const ModalCardStyle& st = ModalCardStyle()) {
    Graphics& g = c.g;
    SolidBrush dim(st.dim);
    g.FillRectangle(&dim, 0.0f, 0.0f, (float)c.W, (float)c.H);
    const float x = ((float)c.W - w) * 0.5f;
    const float y = ((float)c.H - cardH) * 0.5f;
    const RectF card(x, y, w, cardH);
    round_fill(g, RectF(x + st.shadow_dx, y + st.shadow_dy, w, cardH), 16.0f, st.shadow);
    round_fill(g, card, 16.0f, pal::card);
    round_stroke(g, card, 16.0f, pal::border, 1.0f);
    return card;
}

inline void divider(Ctx& c, float x1, float x2, float y) {
    Pen pen(pal::border, 1.0f);
    c.g.DrawLine(&pen, x1, y, x2, y);
}

// 带图标的按钮（主按钮/次按钮），内部自算图标+文字整体居中
inline void icon_button(Ctx& c, const std::wstring& id, const RectF& r, Icon ic,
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

inline std::vector<std::wstring> wrap_text_cached(Graphics& g, FontFamily& fam, const std::wstring& s,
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

inline void segmented2(Ctx& c, const std::wstring& id0, const std::wstring& id1,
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


// 滚动条统一绘制（谱面列表 / 事件表 / 设置页 / 窗口选择 / 风险告知共用）：
// 轨道始终绘制，maxScroll > 0.5 时按 viewH / contentH 换算滑块并登记命中区。
inline void draw_scrollbar(Ctx& c, const std::wstring& id, float trackX, float trackTop,
                           float trackH, float viewH, float contentH, float scroll,
                           float maxScroll) {
    round_fill(c.g, RectF(trackX, trackTop, 4.0f, trackH), 2.0f, pal::softBg);
    if (maxScroll <= 0.5f) return;
    const float h = std::max(1.0f, trackH);
    const float thumbH = std::min(h, std::max(24.0f, h * viewH / std::max(1.0f, contentH)));
    const float ratio = std::max(0.0f, std::min(1.0f, scroll / maxScroll));
    const float thumbY = trackTop + (h - thumbH) * ratio;
    round_fill(c.g, RectF(trackX, thumbY, 4.0f, thumbH), 2.0f,
               hovered(c, id) ? pal::accent : pal::borderStrong);
    c.hits.push_back({id, RectF(trackX - 7.0f, trackTop, 18.0f, h)});
}

// ---------------------------------------------------------------- 跨文件页面函数
std::wstring editor_hint_text(const Ctx& c);
bool editor_status_pill(const Ctx& c, std::wstring& pill, Color& bg, Color& fg);
void draw_import_report(Ctx& c);
void draw_quantize_panel(Ctx& c);
void draw_fold_panel(Ctx& c);
void draw_target_picker(Ctx& c);
void draw_risk_dialog(Ctx& c);
void draw_welcome(Ctx& c);

} // namespace ui
} // namespace studio

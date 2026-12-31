// studio_render.cpp —— GDI+ 绘制原语与通用控件
#include "studio_ui_internal.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <map>
#include <memory>

using namespace Gdiplus;

namespace studio {
namespace ui {
namespace {

// 字体缓存：按 (字体族, 字号, 粗细) 复用 GDI+ Font 对象。text_w / draw_text 每帧调用数百次，
// 原先每次调用都新建 Font。缓存由 clear_font_cache() 在 UI 退出、GDI+ 关闭前清空；
// map 本身有意不析构（静态析构发生在 GdiplusShutdown 之后，清理时机不可控），清空后只剩空表。
struct FontKey {
    const FontFamily* fam;
    int px_milli;
    bool bold;
    bool operator<(const FontKey& o) const {
        if (fam != o.fam) return fam < o.fam;
        if (px_milli != o.px_milli) return px_milli < o.px_milli;
        return bold < o.bold;
    }
};
using FontMap = std::map<FontKey, std::unique_ptr<Font>>;
FontMap& font_cache() {
    static FontMap* cache = new FontMap();
    return *cache;
}
const Font& cached_font(FontFamily& fam, float px, int weight) {
    const FontKey key{&fam, (int)std::lround(px * 1000.0f), weight >= 600};
    FontMap& cache = font_cache();
    auto it = cache.find(key);
    if (it == cache.end()) {
        const FontStyle style = key.bold ? FontStyleBold : FontStyleRegular;
        auto f = std::make_unique<Font>(&fam, px, style, UnitPixel);
        it = cache.emplace(key, std::move(f)).first;
    }
    return *it->second;
}

void round_path(GraphicsPath& p, const RectF& r, float rad) {
    if (r.Width <= 0 || r.Height <= 0) return;
    const float d = std::min(std::min(rad * 2.0f, r.Width), r.Height);
    if (d <= 0.05f) {
        p.AddRectangle(r);
        return;
    }
    const float x = r.X, y = r.Y, w = r.Width, h = r.Height;
    p.AddArc(x, y, d, d, 180, 90);
    p.AddArc(x + w - d, y, d, d, 270, 90);
    p.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    p.AddArc(x, y + h - d, d, d, 90, 90);
    p.CloseFigure();
}

} // namespace

void clear_font_cache() {
    font_cache().clear();
}

void round_fill(Graphics& g, const RectF& r, float rad, const Color& c) {
    if (r.Width <= 0 || r.Height <= 0) return;
    GraphicsPath p;
    round_path(p, r, rad);
    SolidBrush b(c);
    g.FillPath(&b, &p);
}

void round_stroke(Graphics& g, const RectF& r, float rad, const Color& c, float w) {
    if (r.Width <= w || r.Height <= w) return;
    RectF rr(r.X + w * 0.5f, r.Y + w * 0.5f, r.Width - w, r.Height - w);
    GraphicsPath p;
    round_path(p, rr, std::max(0.0f, rad - w * 0.5f));
    Pen pen(c, w);
    g.DrawPath(&pen, &p);
}

void fill_circle(Graphics& g, float cx, float cy, float r, const Color& c) {
    if (r <= 0) return;
    SolidBrush b(c);
    g.FillEllipse(&b, cx - r, cy - r, r * 2.0f, r * 2.0f);
}

void gray_mix(Graphics& g, const RectF& r, float rad, const Color& top, const Color& bottom) {
    if (r.Width <= 0 || r.Height <= 0) return;
    GraphicsPath p;
    round_path(p, r, rad);
    LinearGradientBrush br(PointF(0, r.Y), PointF(0, r.Y + r.Height), top, bottom);
    g.FillPath(&br, &p);
}

float text_w(Graphics& g, FontFamily& fam, const std::wstring& s, float px, int weight) {
    if (s.empty()) return 0.0f;
    const Font& f = cached_font(fam, px, weight);
    // 布局矩形取足够大的尺寸（NoWrap 只关心宽度）：过窄（原 4000px）会让超长文本
    // 的测量宽度被截断，进而影响胶囊宽度与省略号判断。
    RectF box(0, 0, 100000.0f, 1000.0f), bounds;
    StringFormat fmt;
    fmt.SetFormatFlags(StringFormatFlagsNoWrap);
    const INT len = static_cast<INT>(std::min<size_t>(s.size(), static_cast<size_t>(INT_MAX)));
    g.MeasureString(s.c_str(), len, &f, box, &fmt, &bounds);
    return bounds.Width;
}

void draw_text(Graphics& g, FontFamily& fam, const std::wstring& s, const RectF& r,
               float px, int weight, const Color& c, int align, bool ellipsis) {
    if (s.empty() || r.Width <= 0 || r.Height <= 0) return;
    const Font& f = cached_font(fam, px, weight);
    StringFormat fmt;
    fmt.SetFormatFlags(StringFormatFlagsNoWrap);
    fmt.SetAlignment(align == 0 ? StringAlignmentNear
                                : (align == 1 ? StringAlignmentCenter : StringAlignmentFar));
    fmt.SetLineAlignment(StringAlignmentCenter);
    if (ellipsis) fmt.SetTrimming(StringTrimmingEllipsisCharacter);
    SolidBrush b(c);
    const INT len = static_cast<INT>(std::min<size_t>(s.size(), static_cast<size_t>(INT_MAX)));
    g.DrawString(s.c_str(), len, &f, r, &fmt, &b);
}

float pill_w(Graphics& g, FontFamily& fam, const std::wstring& s, float px, int weight) {
    return text_w(g, fam, s, px, weight) + 18.0f;
}

void draw_pill(Graphics& g, FontFamily& fam, const RectF& r, const std::wstring& s,
               const Color& bg, const Color& fg, float px, int weight) {
    round_fill(g, r, r.Height * 0.5f, bg);
    draw_text(g, fam, s, r, px, weight, fg, 1, false);
}

// ---------------------------------------------------------------- 按钮样式
ButtonStyle style_primary() {
    return ButtonStyle{pal::accent, pal::accentHover, pal::accent, pal::white, false};
}
ButtonStyle style_secondary() {
    return ButtonStyle{pal::white, pal::softHover, pal::borderStrong, pal::ink, true};
}
ButtonStyle style_ghost() {
    return ButtonStyle{pal::white, pal::softHover, pal::white, pal::inkSecond, false};
}
ButtonStyle style_danger() {
    return ButtonStyle{pal::white, pal::dangerSoft, pal::danger, pal::danger, true};
}
ButtonStyle style_soft() {
    return ButtonStyle{pal::accentSoft, rgb(223, 233, 255), pal::accentSoft, pal::accentText, false};
}

void button(Ctx& c, const std::wstring& id, const RectF& r, const std::wstring& label,
            const ButtonStyle& st, float px, float radius) {
    const bool hov = hovered(c, id);
    round_fill(c.g, r, radius, hov ? st.hover_bg : st.bg);
    if (st.has_border) round_stroke(c.g, r, radius, st.border, 1.0f);
    draw_text(c.g, c.family, label, r, px, 600, st.text, 1, true);
    c.hits.push_back({id, r});
}

void seg_button(Ctx& c, const std::wstring& id, const RectF& r, const std::wstring& label,
                bool selected, float px) {
    const bool hov = hovered(c, id);
    if (selected) {
        round_fill(c.g, r, 7.0f, pal::white);
        round_stroke(c.g, r, 7.0f, pal::border, 1.0f);
        draw_text(c.g, c.family, label, r, px, 600, pal::accentText, 1, false);
    } else {
        if (hov) round_fill(c.g, r, 7.0f, pal::segHover);
        draw_text(c.g, c.family, label, r, px, 500, pal::inkSecond, 1, false);
    }
    c.hits.push_back({id, r});
}

void toggle_switch(Ctx& c, const std::wstring& id, float x, float y, bool on) {
    const RectF sw(x, y, 42.0f, 24.0f);
    round_fill(c.g, sw, 12.0f, on ? pal::accent : pal::toggleOff);
    if (hovered(c, id) && !on) round_stroke(c.g, sw, 12.0f, pal::borderStrong, 1.0f);
    const float kx = on ? (x + 42.0f - 3.0f - 9.0f) : (x + 3.0f + 9.0f);
    fill_circle(c.g, kx, y + 12.0f, 9.0f, pal::white);
    c.hits.push_back({id, RectF(x - 6.0f, y - 6.0f, 54.0f, 36.0f)});
}

void stepper(Ctx& c, const std::wstring& id_minus, const std::wstring& id_plus,
             const RectF& r, const std::wstring& value) {
    round_fill(c.g, r, 9.0f, pal::white);
    round_stroke(c.g, r, 9.0f, pal::border, 1.0f);
    const float bw = 32.0f;
    RectF lm(r.X, r.Y + 2.0f, bw, r.Height - 4.0f);
    RectF rm(r.X + r.Width - bw, r.Y + 2.0f, bw, r.Height - 4.0f);
    if (hovered(c, id_minus)) round_fill(c.g, lm, 7.0f, pal::softHover);
    if (hovered(c, id_plus)) round_fill(c.g, rm, 7.0f, pal::softHover);
    draw_text(c.g, c.family, L"-", lm, 15.0f, 600, pal::inkSecond, 1, false);
    draw_text(c.g, c.family, L"+", rm, 15.0f, 600, pal::inkSecond, 1, false);
    draw_text(c.g, c.family, value, RectF(r.X + bw, r.Y, r.Width - bw * 2.0f, r.Height),
              12.5f, 600, pal::ink, 1, false);
    c.hits.push_back({id_minus, lm});
    c.hits.push_back({id_plus, rm});
}

// ---------------------------------------------------------------- 图标
void draw_icon(Graphics& g, Icon ic, const RectF& r, const Color& c, float sw) {
    const float x = r.X, y = r.Y, w = r.Width, h = r.Height;
    Pen pen(c, sw);
    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    pen.SetLineJoin(LineJoinRound);
    SolidBrush br(c);

    switch (ic) {
    case Icon::Library: {
        const float s = w * 0.38f, gap = w * 0.10f;
        for (int ry = 0; ry < 2; ++ry)
            for (int cx = 0; cx < 2; ++cx)
                round_fill(g, RectF(x + cx * (s + gap), y + ry * (s + gap), s, s), s * 0.24f, c);
        break;
    }
    case Icon::Editor: {
        RectF doc(x + w * 0.16f, y + h * 0.10f, w * 0.68f, h * 0.80f);
        round_stroke(g, doc, w * 0.12f, c, sw);
        g.DrawLine(&pen, x + w * 0.32f, y + h * 0.36f, x + w * 0.68f, y + h * 0.36f);
        g.DrawLine(&pen, x + w * 0.32f, y + h * 0.55f, x + w * 0.58f, y + h * 0.55f);
        break;
    }
    case Icon::Settings: {
        const float cx = x + w * 0.5f, cy = y + h * 0.5f;
        const float ro = w * 0.28f, ri = w * 0.11f;
        g.DrawEllipse(&pen, cx - ro, cy - ro, ro * 2.0f, ro * 2.0f);
        g.DrawEllipse(&pen, cx - ri, cy - ri, ri * 2.0f, ri * 2.0f);
        for (int i = 0; i < 8; ++i) {
            const float a = (float)(i * 3.14159265 / 4.0);
            const float ca = std::cos(a), sa = std::sin(a);
            g.DrawLine(&pen, cx + ca * (ro + w * 0.04f), cy + sa * (ro + w * 0.04f),
                       cx + ca * (ro + w * 0.18f), cy + sa * (ro + w * 0.18f));
        }
        break;
    }
    case Icon::Play: {
        PointF pts[3] = {PointF(x + w * 0.28f, y + h * 0.16f),
                         PointF(x + w * 0.84f, y + h * 0.50f),
                         PointF(x + w * 0.28f, y + h * 0.84f)};
        g.FillPolygon(&br, pts, 3);
        break;
    }
    case Icon::Pause: {
        const float bw = w * 0.18f;
        round_fill(g, RectF(x + w * 0.26f, y + h * 0.20f, bw, h * 0.60f), bw * 0.30f, c);
        round_fill(g, RectF(x + w * 0.56f, y + h * 0.20f, bw, h * 0.60f), bw * 0.30f, c);
        break;
    }
    case Icon::Plus: {
        g.DrawLine(&pen, x + w * 0.22f, y + h * 0.5f, x + w * 0.78f, y + h * 0.5f);
        g.DrawLine(&pen, x + w * 0.5f, y + h * 0.22f, x + w * 0.5f, y + h * 0.78f);
        break;
    }
    case Icon::Search: {
        const float cx = x + w * 0.42f, cy = y + h * 0.42f, rad = w * 0.24f;
        g.DrawEllipse(&pen, cx - rad, cy - rad, rad * 2.0f, rad * 2.0f);
        g.DrawLine(&pen, cx + rad * 0.72f, cy + rad * 0.72f, x + w * 0.82f, y + h * 0.82f);
        break;
    }
    case Icon::Back: {
        g.DrawLine(&pen, x + w * 0.78f, y + h * 0.5f, x + w * 0.22f, y + h * 0.5f);
        PointF pts[3] = {PointF(x + w * 0.46f, y + h * 0.24f),
                         PointF(x + w * 0.20f, y + h * 0.50f),
                         PointF(x + w * 0.46f, y + h * 0.76f)};
        g.DrawLines(&pen, pts, 3);
        break;
    }
    case Icon::Music: {
        const float cx = x + w * 0.30f, cy = y + h * 0.72f, rad = w * 0.17f;
        g.FillEllipse(&br, cx - rad, cy - rad, rad * 2.0f, rad * 2.0f);
        g.DrawLine(&pen, x + w * 0.47f, y + h * 0.72f, x + w * 0.47f, y + h * 0.20f);
        PointF flag[3] = {PointF(x + w * 0.47f, y + h * 0.20f),
                          PointF(x + w * 0.76f, y + h * 0.30f),
                          PointF(x + w * 0.76f, y + h * 0.44f)};
        g.DrawLines(&pen, flag, 3);
        break;
    }
    case Icon::ChevronRight: {
        PointF pts[3] = {PointF(x + w * 0.36f, y + h * 0.22f),
                         PointF(x + w * 0.68f, y + h * 0.50f),
                         PointF(x + w * 0.36f, y + h * 0.78f)};
        g.DrawLines(&pen, pts, 3);
        break;
    }
    case Icon::Import: {
        g.DrawLine(&pen, x + w * 0.5f, y + h * 0.14f, x + w * 0.5f, y + h * 0.62f);
        PointF pts[3] = {PointF(x + w * 0.28f, y + h * 0.42f),
                         PointF(x + w * 0.50f, y + h * 0.66f),
                         PointF(x + w * 0.72f, y + h * 0.42f)};
        g.DrawLines(&pen, pts, 3);
        g.DrawLine(&pen, x + w * 0.18f, y + h * 0.84f, x + w * 0.82f, y + h * 0.84f);
        break;
    }
    case Icon::Warning: {
        PointF pts[4] = {PointF(x + w * 0.5f, y + h * 0.12f),
                         PointF(x + w * 0.90f, y + h * 0.84f),
                         PointF(x + w * 0.10f, y + h * 0.84f),
                         PointF(x + w * 0.5f, y + h * 0.12f)};
        g.DrawLines(&pen, pts, 4);
        g.DrawLine(&pen, x + w * 0.5f, y + h * 0.38f, x + w * 0.5f, y + h * 0.58f);
        g.FillEllipse(&br, x + w * 0.5f - 1.0f, y + h * 0.70f - 1.0f, 2.0f, 2.0f);
        break;
    }
    case Icon::Check: {
        PointF pts[3] = {PointF(x + w * 0.18f, y + h * 0.52f),
                         PointF(x + w * 0.42f, y + h * 0.76f),
                         PointF(x + w * 0.84f, y + h * 0.24f)};
        g.DrawLines(&pen, pts, 3);
        break;
    }
    case Icon::Close: {
        g.DrawLine(&pen, x + w * 0.22f, y + h * 0.22f, x + w * 0.78f, y + h * 0.78f);
        g.DrawLine(&pen, x + w * 0.78f, y + h * 0.22f, x + w * 0.22f, y + h * 0.78f);
        break;
    }
    case Icon::Dot: {
        fill_circle(g, x + w * 0.5f, y + h * 0.5f, std::min(w, h) * 0.28f, c);
        break;
    }
    }
}

} // namespace ui
} // namespace studio

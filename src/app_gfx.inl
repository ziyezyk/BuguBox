// app_gfx.inl —— app_main.cpp 节段实现：跟弹层渲染后端（GDI+ 包装 / D3D11 + D2D + DirectComposition GPU 路径）
// 由 app_main.cpp 在匿名命名空间内 #include（位于 app_core.inl 之后、app_align.inl 之前）；
// 绘制代码仍使用 Graphics / Pen / SolidBrush / LinearGradientBrush / GraphicsPath / Font / StringFormat
// 这组类型名，由本文件在运行期分派：g_gfx_gpu=true 走 Direct2D（GPU），否则走原 GDI+（CPU DIB）。
// 值类型（Color / RectF / PointF / 枚举）沿用 Gdiplus 头里的定义，几何与配色代码无需改动。

// ---------------------------------------------------------------- 渲染后端选择

int  g_render_mode = 0;    // 0 = auto（默认：优先 GPU，失败回退 GDI+）；1 = 强制 GPU；2 = 强制 GDI+（--render=）
bool g_gfx_gpu = false;    // 当前进程实际启用的后端（Surface 创建后固定）
HANDLE g_gfx_wait_timer = nullptr;   // 高分辨率等待定时器（帧节拍，低帧率档位用）
bool g_gfx_wait_timer_highres = false;   // 定时器是否为高分辨率实现（旧系统回退为 false）

// ---------------------------------------------------------------- 设备与目标

struct GfxTextEntry {
    unsigned long long hash = 0;
    const void* fmt = nullptr;   // IDWriteTextFormat*（缓存键：字体）
    float w = 0.0f, h = 0.0f;    // 布局框尺寸
    int ha = 0, va = 0;          // 当前已应用到布局上的对齐方式
    std::wstring text;
    IDWriteTextLayout* lay = nullptr;
};

struct GfxTargets {
    IDXGISwapChain1* swap = nullptr;          // 动态层交换链（每帧 Present）
    ID2D1Bitmap1* frame = nullptr;            // 动态层 D2D 目标位图（交换链后台缓冲）
    IDXGISwapChain1* static_swap = nullptr;   // 静态层交换链（仅重烘时 Present，独立 DComp visual）
    ID2D1Bitmap1* stat = nullptr;             // 静态层 D2D 目标位图（底 / 轨 / 键帽 / 固定文字）
    int w = 0, h = 0;
};

struct GfxState {
    bool device_ok = false;
    HWND hwnd = nullptr;
    ID3D11Device* d3d = nullptr;
    ID3D11DeviceContext* d3dctx = nullptr;
    IDXGIDevice* dxgi_dev = nullptr;
    IDXGIFactory2* dxgi_factory = nullptr;
    ID2D1Factory1* d2d_factory = nullptr;
    ID2D1Device* d2d_device = nullptr;
    ID2D1DeviceContext* ctx = nullptr;
    IDWriteFactory* dwrite = nullptr;
    IDCompositionDevice* dcomp = nullptr;
    IDCompositionTarget* dcomp_target = nullptr;
    IDCompositionVisual* dcomp_visual = nullptr;      // 根 visual：内容 = 静态层交换链
    IDCompositionVisual* dcomp_dyn_visual = nullptr;  // 子 visual：内容 = 动态层交换链（叠在静态层上）
    IDXGISwapChain1* swap = nullptr;
    IDXGISwapChain1* static_swap = nullptr;
    ID2D1Bitmap1* frame_bmp = nullptr;
    ID2D1Bitmap1* static_bmp = nullptr;
    int w = 0, h = 0;
    // 颜色 / 线型 / 文本布局缓存（按设备复用，避免每帧创建大量 COM 对象）
    // 颜色与线型按哈希键直接寻址；文本布局用 hash → 槽位候选表（命中后再逐字段精确比较）
    std::unordered_map<unsigned, ID2D1SolidColorBrush*> solid_cache;
    std::unordered_map<unsigned long long, ID2D1StrokeStyle*> stroke_cache;
    std::vector<GfxTextEntry> text_cache;
    std::unordered_map<unsigned long long, std::vector<size_t>> text_index;
};

GfxState g_gfx;

template <class T>
void gfx_release(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

D2D1_MATRIX_3X2_F mat_identity() {
    D2D1_MATRIX_3X2_F m = {};
    m._11 = 1.0f;
    m._22 = 1.0f;
    return m;
}
D2D1_MATRIX_3X2_F mat_translate(float x, float y) {
    D2D1_MATRIX_3X2_F m = mat_identity();
    m._31 = x;
    m._32 = y;
    return m;
}
D2D1_MATRIX_3X2_F mat_rotate(float deg) {
    const float r = deg * 3.14159265358979f / 180.0f;
    const float c = std::cos(r), s = std::sin(r);
    D2D1_MATRIX_3X2_F m = mat_identity();
    m._11 = c;
    m._12 = s;
    m._21 = -s;
    m._22 = c;
    return m;
}
// 行向量约定 p' = p * a * b：a 先作用于局部点，再经 b 映射到世界
D2D1_MATRIX_3X2_F mat_mul(const D2D1_MATRIX_3X2_F& a, const D2D1_MATRIX_3X2_F& b) {
    D2D1_MATRIX_3X2_F r{};
    r._11 = a._11 * b._11 + a._12 * b._21;
    r._12 = a._11 * b._12 + a._12 * b._22;
    r._21 = a._21 * b._11 + a._22 * b._21;
    r._22 = a._21 * b._12 + a._22 * b._22;
    r._31 = a._31 * b._11 + a._32 * b._21 + b._31;
    r._32 = a._31 * b._12 + a._32 * b._22 + b._32;
    return r;
}

D2D1_COLOR_F gfx_color(const Color& c) {
    return D2D1::ColorF((float)c.GetR() / 255.0f, (float)c.GetG() / 255.0f,
                        (float)c.GetB() / 255.0f, (float)c.GetA() / 255.0f);
}

ID2D1SolidColorBrush* gfx_solid(const Color& c) {
    if (!g_gfx.ctx) return nullptr;
    const unsigned key = ((unsigned)c.GetA() << 24) | ((unsigned)c.GetR() << 16) |
                         ((unsigned)c.GetG() << 8) | (unsigned)c.GetB();
    const auto it = g_gfx.solid_cache.find(key);
    if (it != g_gfx.solid_cache.end()) return it->second;
    ID2D1SolidColorBrush* b = nullptr;
    if (FAILED(g_gfx.ctx->CreateSolidColorBrush(gfx_color(c), &b))) return nullptr;
    g_gfx.solid_cache.emplace(key, b);
    return b;
}

// GDI+ 枚举值与 D2D 枚举值一致（Miter/Bevel/Round = 0/1/2，Flat/Square/Round = 0/1/2，Solid/Dash/Dot = 0/1/2）
ID2D1StrokeStyle* gfx_stroke(int join, int start_cap, int end_cap, int dash_cap, int dash) {
    if (!g_gfx.d2d_factory) return nullptr;
    const unsigned long long key = ((unsigned long long)(join & 0xF) << 24) |
                                   ((unsigned long long)(start_cap & 0xF) << 16) |
                                   ((unsigned long long)(end_cap & 0xF) << 8) |
                                   ((unsigned long long)(dash_cap & 0xF) << 4) |
                                   (unsigned long long)(dash & 0xF);
    const auto it = g_gfx.stroke_cache.find(key);
    if (it != g_gfx.stroke_cache.end()) return it->second;
    D2D1_STROKE_STYLE_PROPERTIES sp{};
    sp.startCap = (D2D1_CAP_STYLE)start_cap;
    sp.endCap = (D2D1_CAP_STYLE)end_cap;
    sp.dashCap = (D2D1_CAP_STYLE)dash_cap;
    sp.lineJoin = (D2D1_LINE_JOIN)join;
    sp.miterLimit = 10.0f;
    sp.dashStyle = (D2D1_DASH_STYLE)dash;
    sp.dashOffset = 0.0f;
    ID2D1StrokeStyle* ss = nullptr;
    if (FAILED(g_gfx.d2d_factory->CreateStrokeStyle(&sp, nullptr, 0, &ss))) return nullptr;
    g_gfx.stroke_cache.emplace(key, ss);
    return ss;
}

// ---------------------------------------------------------------- 画刷 / 画笔 / 字体 / 路径包装

struct Brush {
    int kind = 0;                 // 0 = 纯色，1 = 线性渐变
    Color c1, c2;
    D2D1_POINT_2F p1{0.0f, 0.0f}, p2{0.0f, 0.0f};
    Gdiplus::Brush* gdi_b = nullptr;
    virtual ~Brush() {}
};

struct SolidBrush : Brush {
    explicit SolidBrush(const Color& c) {
        kind = 0;
        c1 = c;
        if (!g_gfx_gpu) gdi_b = new Gdiplus::SolidBrush(c);
    }
    ~SolidBrush() override {
        if (gdi_b) delete static_cast<Gdiplus::SolidBrush*>(gdi_b);
        gdi_b = nullptr;
    }
};

struct LinearGradientBrush : Brush {
    LinearGradientBrush(const PointF& a, const PointF& b, const Color& ca, const Color& cb) {
        kind = 1;
        c1 = ca;
        c2 = cb;
        p1 = D2D1_POINT_2F{a.X, a.Y};
        p2 = D2D1_POINT_2F{b.X, b.Y};
        if (!g_gfx_gpu) gdi_b = new Gdiplus::LinearGradientBrush(a, b, ca, cb);
    }
    LinearGradientBrush(const RectF& rc, const Color& ca, const Color& cb, float angle) {
        kind = 1;
        c1 = ca;
        c2 = cb;
        const float rad = angle * 3.14159265358979f / 180.0f;
        const float dx = std::cos(rad), dy = std::sin(rad);
        const float half = 0.5f * (std::fabs(dx) * rc.Width + std::fabs(dy) * rc.Height);
        const float cx = rc.X + rc.Width * 0.5f, cy = rc.Y + rc.Height * 0.5f;
        p1 = D2D1_POINT_2F{cx - dx * half, cy - dy * half};
        p2 = D2D1_POINT_2F{cx + dx * half, cy + dy * half};
        if (!g_gfx_gpu) gdi_b = new Gdiplus::LinearGradientBrush(rc, ca, cb, angle);
    }
    ~LinearGradientBrush() override {
        if (gdi_b) delete static_cast<Gdiplus::LinearGradientBrush*>(gdi_b);
        gdi_b = nullptr;
    }
};

struct Pen {
    Color color;
    float width = 1.0f;
    int join = 0, start_cap = 0, end_cap = 0, dash_cap = 0, dash = 0;
    Gdiplus::Pen* gdi = nullptr;
    Pen(const Color& c, float w) : color(c), width(w) {
        if (!g_gfx_gpu) gdi = new Gdiplus::Pen(c, w);
    }
    ~Pen() { delete gdi; }
    void SetLineJoin(int j) {
        join = j;
        if (gdi) gdi->SetLineJoin((Gdiplus::LineJoin)j);
    }
    void SetLineCap(int sc, int ec, int dc) {
        start_cap = sc;
        end_cap = ec;
        dash_cap = dc;
        if (gdi) gdi->SetLineCap((Gdiplus::LineCap)sc, (Gdiplus::LineCap)ec, (Gdiplus::DashCap)dc);
    }
    void SetDashStyle(int d) {
        dash = d;
        if (gdi) gdi->SetDashStyle((Gdiplus::DashStyle)d);
    }
};

bool gfx_family_available(const std::wstring& name) {
    if (!g_gfx.dwrite) return name == L"Microsoft YaHei UI" || name == L"Microsoft Sans Serif";
    IDWriteFontCollection* coll = nullptr;
    if (FAILED(g_gfx.dwrite->GetSystemFontCollection(&coll, FALSE)) || !coll)
        return name == L"Microsoft YaHei UI";
    UINT32 idx = 0;
    BOOL exists = FALSE;
    coll->FindFamilyName(name.c_str(), &idx, &exists);
    coll->Release();
    return exists != FALSE;
}

struct FontFamily {
    Gdiplus::FontFamily* gdi = nullptr;
    std::wstring name;
    bool owned_gdi = false;
    explicit FontFamily(const wchar_t* n) : name(n ? n : L"") {
        if (name.empty()) name = L"Microsoft YaHei UI";
        if (!g_gfx_gpu) {
            gdi = new Gdiplus::FontFamily(name.c_str());
            owned_gdi = true;
        }
    }
    FontFamily() = default;
    ~FontFamily() {
        if (owned_gdi) delete gdi;
    }
    bool IsAvailable() {
        if (!g_gfx_gpu) return gdi && gdi->IsAvailable() != FALSE;
        return gfx_family_available(name);
    }
    void GetFamilyName(WCHAR* nm) const {
        if (!nm) return;
        if (!g_gfx_gpu && gdi) {
            gdi->GetFamilyName(nm);
            return;
        }
        wcsncpy_s(nm, LF_FACESIZE, name.c_str(), _TRUNCATE);
    }
    static FontFamily* GenericSansSerif() {
        static FontFamily* inst = nullptr;
        if (!inst) {
            if (g_gfx_gpu) {
                inst = new FontFamily(L"Microsoft Sans Serif");
            } else {
                inst = new FontFamily();
                inst->name = L"Microsoft Sans Serif";
                inst->gdi = const_cast<Gdiplus::FontFamily*>(Gdiplus::FontFamily::GenericSansSerif());
                inst->owned_gdi = false;
            }
        }
        return inst;
    }
};

struct Font {
    Gdiplus::Font* gdi = nullptr;
    IDWriteTextFormat* fmt = nullptr;
    float px = 12.0f;
    int weight = 400;
    Font(FontFamily* fam, float size, int style, int /*unit*/) : px(size) {
        weight = (style & Gdiplus::FontStyleBold) ? 700 : 400;
        if (!g_gfx_gpu) {
            gdi = new Gdiplus::Font(fam && fam->gdi ? fam->gdi : Gdiplus::FontFamily::GenericSansSerif(),
                                    size, style, UnitPixel);
            return;
        }
        if (g_gfx.dwrite) {
            const wchar_t* nm = (fam && !fam->name.empty()) ? fam->name.c_str() : L"Microsoft YaHei UI";
            g_gfx.dwrite->CreateTextFormat(nm, nullptr,
                                           weight >= 700 ? DWRITE_FONT_WEIGHT_BOLD
                                                         : DWRITE_FONT_WEIGHT_NORMAL,
                                           DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size,
                                           L"zh-CN", &fmt);
            if (fmt) {
                fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            }
        }
    }
    ~Font() {
        delete gdi;
        gfx_release(fmt);
    }
};

struct StringFormat {
    Gdiplus::StringFormat gdi;
    int ha = 0, va = 0;   // Gdiplus::StringAlignment：0 Near / 1 Center / 2 Far
    StringFormat() = default;
    void SetAlignment(int a) {
        ha = a;
        gdi.SetAlignment((Gdiplus::StringAlignment)a);
    }
    void SetLineAlignment(int a) {
        va = a;
        gdi.SetLineAlignment((Gdiplus::StringAlignment)a);
    }
    void SetFormatFlags(int f) { gdi.SetFormatFlags(f); }
};

// ---------------------------------------------------------------- 文本布局缓存（GPU 路径）

unsigned long long gfx_text_hash(const wchar_t* s, UINT32 n) {
    unsigned long long h = 1469598103934665603ull;   // FNV-1a
    for (UINT32 i = 0; i < n; ++i) {
        h ^= (unsigned long long)(unsigned short)s[i];
        h *= 1099511628211ull;
    }
    return h;
}

void gfx_clear_text_cache() {
    for (auto& e : g_gfx.text_cache) gfx_release(e.lay);
    g_gfx.text_cache.clear();
    g_gfx.text_index.clear();
}

// 同一（文本、字体、布局框尺寸）每帧重复 DrawString / MeasureString 时复用 IDWriteTextLayout，
// 不再每次都 CreateTextLayout；对齐方式在命中后按需就地切换（缓存项记当前状态）。
// 字体随布局重建（build_fonts / free_fonts）或设备销毁时必须先调用 gfx_clear_text_cache。
GfxTextEntry* gfx_text_layout(const wchar_t* s, int len, const Font* f, float w, float h) {
    if (!s || !f || !f->fmt || !g_gfx.dwrite || !g_gfx.ctx) return nullptr;
    const UINT32 n = (len < 0) ? (UINT32)wcslen(s) : (UINT32)len;
    w = std::max(1.0f, w);
    h = std::max(1.0f, h);
    const unsigned long long hash = gfx_text_hash(s, n);
    // 先按哈希定位候选槽位（通常 1 个），再逐字段精确比较；避免每次 DrawString 线性遍历整表
    if (const auto it = g_gfx.text_index.find(hash); it != g_gfx.text_index.end()) {
        for (const size_t idx : it->second) {
            GfxTextEntry& e = g_gfx.text_cache[idx];
            if (e.fmt == (const void*)f->fmt && e.w == w && e.h == h &&
                e.text.size() == (size_t)n &&
                (n == 0 || std::memcmp(e.text.data(), s, (size_t)n * sizeof(wchar_t)) == 0))
                return &e;
        }
    }
    if (g_gfx.text_cache.size() >= 384) gfx_clear_text_cache();
    IDWriteTextLayout* lay = nullptr;
    if (FAILED(g_gfx.dwrite->CreateTextLayout(s, n, f->fmt, w, h, &lay)) || !lay)
        return nullptr;
    lay->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    lay->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    lay->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    GfxTextEntry e;
    e.hash = hash;
    e.fmt = f->fmt;
    e.w = w;
    e.h = h;
    e.text.assign(s, n);
    e.lay = lay;
    g_gfx.text_index[hash].push_back(g_gfx.text_cache.size());
    g_gfx.text_cache.push_back(std::move(e));
    return &g_gfx.text_cache.back();
}

struct GraphicsPath {
    struct Op {
        int kind = 0;   // 0 = 圆弧，1 = 椭圆，2 = 多边形，3 = 闭合当前子路径
        float f[6] = {};
        std::vector<PointF> pts;
    };
    Gdiplus::GraphicsPath* gdi = nullptr;
    std::vector<Op> ops;
    mutable ID2D1PathGeometry* geo = nullptr;

    GraphicsPath() {
        if (!g_gfx_gpu) gdi = new Gdiplus::GraphicsPath();
    }
    ~GraphicsPath() {
        delete gdi;
        if (geo) {
            geo->Release();
            geo = nullptr;
        }
    }
    void AddArc(float x, float y, float w, float h, float start, float sweep) {
        if (gdi) {
            gdi->AddArc(x, y, w, h, start, sweep);
            return;
        }
        Op op;
        op.kind = 0;
        op.f[0] = x; op.f[1] = y; op.f[2] = w; op.f[3] = h; op.f[4] = start; op.f[5] = sweep;
        ops.push_back(op);
    }
    void AddEllipse(float x, float y, float w, float h) {
        if (gdi) {
            gdi->AddEllipse(x, y, w, h);
            return;
        }
        Op op;
        op.kind = 1;
        op.f[0] = x; op.f[1] = y; op.f[2] = w; op.f[3] = h;
        ops.push_back(op);
    }
    void AddPolygon(const PointF* pts, int count) {
        if (gdi) {
            gdi->AddPolygon(pts, count);
            return;
        }
        Op op;
        op.kind = 2;
        for (int i = 0; i < count; ++i) op.pts.push_back(pts[i]);
        ops.push_back(op);
    }
    void CloseFigure() {
        if (gdi) {
            gdi->CloseFigure();
            return;
        }
        Op op;
        op.kind = 3;
        ops.push_back(op);
    }

    ID2D1PathGeometry* build() const {
        if (geo) return geo;
        if (!g_gfx.d2d_factory) return nullptr;
        ID2D1PathGeometry* g = nullptr;
        if (FAILED(g_gfx.d2d_factory->CreatePathGeometry(&g))) return nullptr;
        ID2D1GeometrySink* sink = nullptr;
        if (FAILED(g->Open(&sink))) {
            g->Release();
            return nullptr;
        }
        sink->SetFillMode(D2D1_FILL_MODE_ALTERNATE);
        bool open = false;
        auto close_fig = [&]() {
            if (open) {
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                open = false;
            }
        };
        const float kPi = 3.14159265358979f;
        for (const Op& op : ops) {
            if (op.kind == 0) {   // AddArc：GDI+ 角度（0 = 3 点方向、顺时针为正）
                const float rx = op.f[2] * 0.5f, ry = op.f[3] * 0.5f;
                const float cx = op.f[0] + rx, cy = op.f[1] + ry;
                const float a0 = op.f[4] * kPi / 180.0f;
                const float a1 = (op.f[4] + op.f[5]) * kPi / 180.0f;
                const D2D1_POINT_2F sp{cx + rx * std::cos(a0), cy + ry * std::sin(a0)};
                const D2D1_POINT_2F ep{cx + rx * std::cos(a1), cy + ry * std::sin(a1)};
                if (!open) {
                    sink->BeginFigure(sp, D2D1_FIGURE_BEGIN_FILLED);
                    open = true;
                } else {
                    sink->AddLine(sp);
                }
                D2D1_ARC_SEGMENT seg{};
                seg.point = ep;
                seg.size = D2D1_SIZE_F{rx, ry};
                seg.rotationAngle = 0.0f;
                seg.sweepDirection = op.f[5] >= 0.0f ? D2D1_SWEEP_DIRECTION_CLOCKWISE
                                                     : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE;
                seg.arcSize = std::fabs(op.f[5]) > 180.0f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL;
                sink->AddArc(&seg);
            } else if (op.kind == 1) {   // AddEllipse：独立闭合椭圆（四段 90° 圆弧）
                close_fig();
                const float rx = op.f[2] * 0.5f, ry = op.f[3] * 0.5f;
                const float cx = op.f[0] + rx, cy = op.f[1] + ry;
                sink->BeginFigure(D2D1_POINT_2F{cx, cy - ry}, D2D1_FIGURE_BEGIN_FILLED);
                // 起点在正上方（270°），顺时针依次到右（0°）→ 下（90°）→ 左（180°）→ 回到正上方
                for (int q = 0; q < 4; ++q) {
                    const float a = (float)q * (kPi * 0.5f);
                    D2D1_ARC_SEGMENT seg{};
                    seg.point = D2D1_POINT_2F{cx + rx * std::cos(a), cy + ry * std::sin(a)};
                    seg.size = D2D1_SIZE_F{rx, ry};
                    seg.rotationAngle = 0.0f;
                    seg.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
                    seg.arcSize = D2D1_ARC_SIZE_SMALL;
                    sink->AddArc(&seg);
                }
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            } else if (op.kind == 2) {   // AddPolygon
                close_fig();
                if (op.pts.empty()) continue;
                sink->BeginFigure(D2D1_POINT_2F{op.pts[0].X, op.pts[0].Y}, D2D1_FIGURE_BEGIN_FILLED);
                for (size_t i = 1; i < op.pts.size(); ++i)
                    sink->AddLine(D2D1_POINT_2F{op.pts[i].X, op.pts[i].Y});
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            } else if (op.kind == 3) {
                close_fig();
            }
        }
        close_fig();
        sink->Close();
        sink->Release();
        geo = g;
        return geo;
    }
};

struct GraphicsState {
    Gdiplus::GraphicsState gdi = 0;
    size_t clip_n = 0;
    D2D1_MATRIX_3X2_F xf = mat_identity();
};

enum class GfxTarget { Frame, Static };

struct Graphics {
    bool gpu = false;
    Gdiplus::Graphics* gp = nullptr;
    D2D1_MATRIX_3X2_F xf = mat_identity();
    std::vector<unsigned char> clips;   // 'A' = PushAxisAlignedClip，'L' = PushLayer（几何裁剪）

    explicit Graphics(HDC dc) : gpu(false) {
        gp = new Gdiplus::Graphics(dc);
    }
    explicit Graphics(GfxTarget) : gpu(true), gp(nullptr) {
        xf = mat_identity();
        clips.clear();
        if (g_gfx.ctx) g_gfx.ctx->SetTransform(xf);
    }
    ~Graphics() { delete gp; }
    Graphics(const Graphics&) = delete;
    Graphics& operator=(const Graphics&) = delete;

    void SetSmoothingMode(int m) {
        if (!gpu && gp) gp->SetSmoothingMode((Gdiplus::SmoothingMode)m);
    }
    void SetTextRenderingHint(int h) {
        if (!gpu && gp) gp->SetTextRenderingHint((Gdiplus::TextRenderingHint)h);
    }
    void SetPixelOffsetMode(int m) {
        if (!gpu && gp) gp->SetPixelOffsetMode((Gdiplus::PixelOffsetMode)m);
    }

    void apply_xf() {
        if (g_gfx.ctx) g_gfx.ctx->SetTransform(xf);
    }

    void TranslateTransform(float x, float y) {
        if (!gpu) {
            gp->TranslateTransform(x, y);
            return;
        }
        xf = mat_mul(mat_translate(x, y), xf);
    }
    void RotateTransform(float deg) {
        if (!gpu) {
            gp->RotateTransform(deg);
            return;
        }
        xf = mat_mul(mat_rotate(deg), xf);
    }
    GraphicsState Save() {
        GraphicsState s;
        if (!gpu) {
            s.gdi = gp->Save();
            return s;
        }
        s.clip_n = clips.size();
        s.xf = xf;
        return s;
    }
    void Restore(const GraphicsState& s) {
        if (!gpu) {
            gp->Restore(s.gdi);
            return;
        }
        while (clips.size() > s.clip_n) pop_clip();
        xf = s.xf;
        apply_xf();
    }

    void pop_clip() {
        if (clips.empty() || !g_gfx.ctx) return;
        const unsigned char t = clips.back();
        clips.pop_back();
        if (t == 'A') g_gfx.ctx->PopAxisAlignedClip();
        else g_gfx.ctx->PopLayer();
    }
    void pop_all_clips() {
        while (!clips.empty()) pop_clip();
    }
    void SetClip(const RectF& rc) {
        if (!gpu) {
            gp->SetClip(rc);
            return;
        }
        pop_all_clips();
        if (!g_gfx.ctx) return;
        apply_xf();
        const D2D1_RECT_F clip_rc = D2D1::RectF(rc.X, rc.Y, rc.X + rc.Width, rc.Y + rc.Height);
        g_gfx.ctx->PushAxisAlignedClip(clip_rc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        clips.push_back('A');
    }
    void SetClip(const GraphicsPath* p, int combineMode) {
        if (!gpu) {
            if (p && p->gdi) gp->SetClip(p->gdi, (Gdiplus::CombineMode)combineMode);
            return;
        }
        pop_all_clips();
        if (!g_gfx.ctx || !p) return;
        ID2D1PathGeometry* geo = p->build();
        if (!geo) return;
        apply_xf();
        D2D1_LAYER_PARAMETERS1 lp{};
        lp.contentBounds = D2D1_RECT_F{-100000.0f, -100000.0f, 100000.0f, 100000.0f};
        lp.geometricMask = geo;
        lp.maskAntialiasMode = D2D1_ANTIALIAS_MODE_PER_PRIMITIVE;
        lp.maskTransform = mat_identity();
        lp.opacity = 1.0f;
        lp.opacityBrush = nullptr;
        lp.layerOptions = D2D1_LAYER_OPTIONS1_NONE;
        g_gfx.ctx->PushLayer(&lp, nullptr);
        clips.push_back('L');
    }
    void ResetClip() {
        if (!gpu) {
            gp->ResetClip();
            return;
        }
        pop_all_clips();
    }

    template <class Fn>
    void use_brush(const Brush* b, Fn&& fn) {
        if (!b || !g_gfx.ctx) return;
        if (b->kind == 0) {
            ID2D1SolidColorBrush* sb = gfx_solid(b->c1);
            if (sb) fn(static_cast<ID2D1Brush*>(sb));
            return;
        }
        D2D1_GRADIENT_STOP stops[2];
        stops[0].position = 0.0f;
        stops[0].color = gfx_color(b->c1);
        stops[1].position = 1.0f;
        stops[1].color = gfx_color(b->c2);
        ID2D1GradientStopCollection* coll = nullptr;
        ID2D1RenderTarget* rt = static_cast<ID2D1RenderTarget*>(g_gfx.ctx);
        if (FAILED(rt->CreateGradientStopCollection(stops, 2, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP,
                                                    &coll)) ||
            !coll)
            return;
        D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES lp{};
        lp.startPoint = b->p1;
        lp.endPoint = b->p2;
        ID2D1LinearGradientBrush* lb = nullptr;
        if (SUCCEEDED(rt->CreateLinearGradientBrush(lp, coll, &lb)) && lb) {
            fn(static_cast<ID2D1Brush*>(lb));
            lb->Release();
        }
        coll->Release();
    }

    template <class Fn>
    void use_pen(const Pen* p, Fn&& fn) {
        if (!p || !g_gfx.ctx) return;
        ID2D1SolidColorBrush* sb = gfx_solid(p->color);
        if (!sb) return;
        ID2D1StrokeStyle* ss = gfx_stroke(p->join, p->start_cap, p->end_cap, p->dash_cap, p->dash);
        fn(static_cast<ID2D1Brush*>(sb), p->width, ss);
    }

    void FillRectangle(const Brush* b, const RectF& rc) {
        FillRectangle(b, rc.X, rc.Y, rc.Width, rc.Height);
    }
    void FillRectangle(const Brush* b, float x, float y, float w, float h) {
        if (!gpu) {
            gp->FillRectangle(b->gdi_b, x, y, w, h);
            return;
        }
        if (!g_gfx.ctx || w <= 0.0f || h <= 0.0f) return;
        apply_xf();
        use_brush(b, [&](ID2D1Brush* br) {
            g_gfx.ctx->FillRectangle(D2D1::RectF(x, y, x + w, y + h), br);
        });
    }
    void FillEllipse(const Brush* b, float x, float y, float w, float h) {
        if (!gpu) {
            gp->FillEllipse(b->gdi_b, x, y, w, h);
            return;
        }
        if (!g_gfx.ctx) return;
        apply_xf();
        D2D1_ELLIPSE e{D2D1_POINT_2F{x + w * 0.5f, y + h * 0.5f}, w * 0.5f, h * 0.5f};
        use_brush(b, [&](ID2D1Brush* br) { g_gfx.ctx->FillEllipse(e, br); });
    }
    void FillPath(const Brush* b, const GraphicsPath* p) {
        if (!gpu) {
            if (p && p->gdi) gp->FillPath(b->gdi_b, p->gdi);
            return;
        }
        if (!g_gfx.ctx || !p) return;
        ID2D1PathGeometry* geo = p->build();
        if (!geo) return;
        apply_xf();
        use_brush(b, [&](ID2D1Brush* br) { g_gfx.ctx->FillGeometry(geo, br); });
    }
    void DrawRectangle(const Pen* p, float x, float y, float w, float h) {
        if (!gpu) {
            gp->DrawRectangle(p->gdi, x, y, w, h);
            return;
        }
        if (!g_gfx.ctx) return;
        apply_xf();
        use_pen(p, [&](ID2D1Brush* br, float pw, ID2D1StrokeStyle* ss) {
            g_gfx.ctx->DrawRectangle(D2D1::RectF(x, y, x + w, y + h), br, pw, ss);
        });
    }
    void DrawEllipse(const Pen* p, float x, float y, float w, float h) {
        if (!gpu) {
            gp->DrawEllipse(p->gdi, x, y, w, h);
            return;
        }
        if (!g_gfx.ctx) return;
        apply_xf();
        D2D1_ELLIPSE e{D2D1_POINT_2F{x + w * 0.5f, y + h * 0.5f}, w * 0.5f, h * 0.5f};
        use_pen(p, [&](ID2D1Brush* br, float pw, ID2D1StrokeStyle* ss) {
            g_gfx.ctx->DrawEllipse(e, br, pw, ss);
        });
    }
    void DrawLine(const Pen* p, float x1, float y1, float x2, float y2) {
        if (!gpu) {
            gp->DrawLine(p->gdi, x1, y1, x2, y2);
            return;
        }
        if (!g_gfx.ctx) return;
        apply_xf();
        use_pen(p, [&](ID2D1Brush* br, float pw, ID2D1StrokeStyle* ss) {
            g_gfx.ctx->DrawLine(D2D1_POINT_2F{x1, y1}, D2D1_POINT_2F{x2, y2}, br, pw, ss);
        });
    }
    void DrawLine(const Pen* p, const PointF& a, const PointF& b) {
        DrawLine(p, a.X, a.Y, b.X, b.Y);
    }
    void DrawLines(const Pen* p, const PointF* pts, int count) {
        if (!gpu) {
            gp->DrawLines(p->gdi, pts, count);
            return;
        }
        if (!g_gfx.ctx || !g_gfx.d2d_factory || count < 2 || !pts) return;
        // 整条折线合成一条几何一次描边：若逐段 DrawLine，半透明圆端帽在拐点互相叠加
        // 会形成一节一节的亮斑（圆弧长音的“珠串”观感）；单次描边由连接方式（圆角）连续过渡。
        ID2D1PathGeometry* g = nullptr;
        if (FAILED(g_gfx.d2d_factory->CreatePathGeometry(&g)) || !g) return;
        ID2D1GeometrySink* sink = nullptr;
        if (FAILED(g->Open(&sink))) {
            g->Release();
            return;
        }
        sink->BeginFigure(D2D1_POINT_2F{pts[0].X, pts[0].Y}, D2D1_FIGURE_BEGIN_HOLLOW);
        for (int i = 1; i < count; ++i)
            sink->AddLine(D2D1_POINT_2F{pts[i].X, pts[i].Y});
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        sink->Close();
        sink->Release();
        apply_xf();
        use_pen(p, [&](ID2D1Brush* br, float pw, ID2D1StrokeStyle* ss) {
            g_gfx.ctx->DrawGeometry(g, br, pw, ss);
        });
        g->Release();
    }
    void DrawArc(const Pen* p, float x, float y, float w, float h, float start, float sweep) {
        if (!gpu) {
            gp->DrawArc(p->gdi, x, y, w, h, start, sweep);
            return;
        }
        if (!g_gfx.ctx || !g_gfx.d2d_factory) return;
        const float kPi = 3.14159265358979f;
        const float rx = w * 0.5f, ry = h * 0.5f;
        const float cx = x + rx, cy = y + ry;
        const float a0 = start * kPi / 180.0f;
        const float a1 = (start + sweep) * kPi / 180.0f;
        ID2D1PathGeometry* g = nullptr;
        if (FAILED(g_gfx.d2d_factory->CreatePathGeometry(&g)) || !g) return;
        ID2D1GeometrySink* sink = nullptr;
        if (FAILED(g->Open(&sink))) {
            g->Release();
            return;
        }
        sink->BeginFigure(D2D1_POINT_2F{cx + rx * std::cos(a0), cy + ry * std::sin(a0)},
                          D2D1_FIGURE_BEGIN_HOLLOW);
        D2D1_ARC_SEGMENT seg{};
        seg.point = D2D1_POINT_2F{cx + rx * std::cos(a1), cy + ry * std::sin(a1)};
        seg.size = D2D1_SIZE_F{rx, ry};
        seg.rotationAngle = 0.0f;
        seg.sweepDirection = sweep >= 0.0f ? D2D1_SWEEP_DIRECTION_CLOCKWISE
                                           : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE;
        seg.arcSize = std::fabs(sweep) > 180.0f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL;
        sink->AddArc(&seg);
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        sink->Close();
        sink->Release();
        apply_xf();
        use_pen(p, [&](ID2D1Brush* br, float pw, ID2D1StrokeStyle* ss) {
            g_gfx.ctx->DrawGeometry(g, br, pw, ss);
        });
        g->Release();
    }
    void DrawPath(const Pen* p, const GraphicsPath* path) {
        if (!gpu) {
            if (path && path->gdi) gp->DrawPath(p->gdi, path->gdi);
            return;
        }
        if (!g_gfx.ctx || !path) return;
        ID2D1PathGeometry* geo = path->build();
        if (!geo) return;
        apply_xf();
        use_pen(p, [&](ID2D1Brush* br, float pw, ID2D1StrokeStyle* ss) {
            g_gfx.ctx->DrawGeometry(geo, br, pw, ss);
        });
    }

    void DrawString(const wchar_t* s, int len, const Font* f, const RectF& rc,
                    const StringFormat* fmt, const Brush* b) {
        if (!s || !f || !b) return;
        if (!gpu) {
            gp->DrawString(s, len, f->gdi, rc, fmt ? &fmt->gdi : nullptr, b->gdi_b);
            return;
        }
        if (!g_gfx.ctx) return;
        GfxTextEntry* e = gfx_text_layout(s, len, f, rc.Width, rc.Height);
        if (!e) return;
        int ha = 0, va = 0;
        if (fmt) {
            ha = fmt->ha;
            va = fmt->va;
        }
        if (e->ha != ha) {
            e->lay->SetTextAlignment(ha == 1 ? DWRITE_TEXT_ALIGNMENT_CENTER
                                             : (ha == 2 ? DWRITE_TEXT_ALIGNMENT_TRAILING
                                                        : DWRITE_TEXT_ALIGNMENT_LEADING));
            e->ha = ha;
        }
        if (e->va != va) {
            e->lay->SetParagraphAlignment(va == 1 ? DWRITE_PARAGRAPH_ALIGNMENT_CENTER
                                                  : (va == 2 ? DWRITE_PARAGRAPH_ALIGNMENT_FAR
                                                             : DWRITE_PARAGRAPH_ALIGNMENT_NEAR));
            e->va = va;
        }
        apply_xf();
        use_brush(b, [&](ID2D1Brush* br) {
            g_gfx.ctx->DrawTextLayout(D2D1::Point2F(rc.X, rc.Y), e->lay, br,
                                      D2D1_DRAW_TEXT_OPTIONS_CLIP);
        });
    }
    Status MeasureString(const wchar_t* s, int len, const Font* f, const RectF& rc, RectF* out) {
        if (!gpu) return gp->MeasureString(s, len, f->gdi, rc, out);
        if (!out) return Ok;
        *out = RectF(rc.X, rc.Y, 0.0f, 0.0f);
        if (!s || !f || !g_gfx.ctx) return Ok;
        GfxTextEntry* e = gfx_text_layout(s, len, f, rc.Width, rc.Height);
        if (!e || !e->lay) return Ok;
        DWRITE_TEXT_METRICS m{};
        e->lay->GetMetrics(&m);
        out->Width = std::min(rc.Width, m.widthIncludingTrailingWhitespace);
        out->Height = std::min(rc.Height, m.height);
        return Ok;
    }
};

// ---------------------------------------------------------------- GPU 设备 / 表面

void gfx_shutdown_device() {
    gfx_clear_text_cache();
    for (auto& kv : g_gfx.solid_cache) gfx_release(kv.second);
    g_gfx.solid_cache.clear();
    for (auto& kv : g_gfx.stroke_cache) gfx_release(kv.second);
    g_gfx.stroke_cache.clear();
    if (g_gfx.ctx) g_gfx.ctx->SetTarget(nullptr);
    gfx_release(g_gfx.static_bmp);
    gfx_release(g_gfx.frame_bmp);
    gfx_release(g_gfx.static_swap);
    gfx_release(g_gfx.swap);
    gfx_release(g_gfx.dcomp_dyn_visual);
    gfx_release(g_gfx.dcomp_visual);
    gfx_release(g_gfx.dcomp_target);
    gfx_release(g_gfx.dcomp);
    gfx_release(g_gfx.dwrite);
    gfx_release(g_gfx.ctx);
    gfx_release(g_gfx.d2d_device);
    gfx_release(g_gfx.d2d_factory);
    gfx_release(g_gfx.dxgi_factory);
    gfx_release(g_gfx.dxgi_dev);
    gfx_release(g_gfx.d3dctx);
    gfx_release(g_gfx.d3d);
    g_gfx.w = g_gfx.h = 0;
    g_gfx.hwnd = nullptr;
    g_gfx.device_ok = false;
}

bool gfx_init_device() {
    if (g_gfx.device_ok) return true;
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    const D3D_FEATURE_LEVEL fls[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
                                     D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL fl{};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, fls, 4,
                                   D3D11_SDK_VERSION, &g_gfx.d3d, &fl, &g_gfx.d3dctx);
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, fls + 1, 3,
                               D3D11_SDK_VERSION, &g_gfx.d3d, &fl, &g_gfx.d3dctx);
    }
    if (FAILED(hr) || !g_gfx.d3d) {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, fls + 1, 3,
                               D3D11_SDK_VERSION, &g_gfx.d3d, &fl, &g_gfx.d3dctx);
    }
    if (FAILED(hr) || !g_gfx.d3d) {
        gfx_shutdown_device();
        return false;
    }
    if (FAILED(g_gfx.d3d->QueryInterface(IID_PPV_ARGS(&g_gfx.dxgi_dev)))) {
        gfx_shutdown_device();
        return false;
    }
    D2D1_FACTORY_OPTIONS fo{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &fo,
                                 reinterpret_cast<void**>(&g_gfx.d2d_factory)))) {
        gfx_shutdown_device();
        return false;
    }
    if (FAILED(g_gfx.d2d_factory->CreateDevice(g_gfx.dxgi_dev, &g_gfx.d2d_device)) ||
        FAILED(g_gfx.d2d_device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &g_gfx.ctx))) {
        gfx_shutdown_device();
        return false;
    }
    g_gfx.ctx->SetDpi(96.0f, 96.0f);
    g_gfx.ctx->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    g_gfx.ctx->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    g_gfx.ctx->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(&g_gfx.dwrite)))) {
        gfx_shutdown_device();
        return false;
    }
    IDXGIFactory1* f1 = nullptr;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&f1))) || !f1 ||
        FAILED(f1->QueryInterface(IID_PPV_ARGS(&g_gfx.dxgi_factory)))) {
        gfx_release(f1);
        gfx_shutdown_device();
        return false;
    }
    f1->Release();
    if (FAILED(DCompositionCreateDevice(g_gfx.dxgi_dev, IID_PPV_ARGS(&g_gfx.dcomp)))) {
        gfx_shutdown_device();
        return false;
    }
    g_gfx.device_ok = true;
    return true;
}

void gfx_release_targets(GfxTargets& t) {
    gfx_release(t.stat);
    gfx_release(t.frame);
    gfx_release(t.static_swap);
    gfx_release(t.swap);
    t.w = t.h = 0;
}

// 合成交换链（BGRA8 预乘、Flip Sequential）：透明叠加层用
IDXGISwapChain1* gfx_make_swap(int w, int h, UINT buffers) {
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = (UINT)w;
    sd.Height = (UINT)h;
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = buffers;
    sd.Scaling = DXGI_SCALING_STRETCH;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    sd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    IDXGISwapChain1* sw = nullptr;
    if (FAILED(g_gfx.dxgi_factory->CreateSwapChainForComposition(g_gfx.d3d, &sd, nullptr, &sw)))
        return nullptr;
    return sw;
}

// 交换链后台缓冲（GetBuffer(0)）包成 D2D 目标位图：每次 Present 后同一资源继续作为绘制目标
ID2D1Bitmap1* gfx_swap_target(IDXGISwapChain1* sw) {
    if (!sw || !g_gfx.ctx) return nullptr;
    IDXGISurface* surf = nullptr;
    if (FAILED(sw->GetBuffer(0, IID_PPV_ARGS(&surf))) || !surf) return nullptr;
    D2D1_BITMAP_PROPERTIES1 fb = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
    ID2D1Bitmap1* bmp = nullptr;
    const HRESULT hr = g_gfx.ctx->CreateBitmapFromDxgiSurface(surf, &fb, &bmp);
    surf->Release();
    if (FAILED(hr)) return nullptr;
    return bmp;
}

// 动态层（3 缓冲，每帧 Present）+ 静态层（2 缓冲，仅重烘时 Present，独立 visual）两条交换链
bool gfx_create_targets(int w, int h, GfxTargets& t) {
    t = GfxTargets{};
    if (!g_gfx.device_ok || w <= 0 || h <= 0) return false;
    t.swap = gfx_make_swap(w, h, 3);
    if (!t.swap) return false;
    t.frame = gfx_swap_target(t.swap);
    if (!t.frame) {
        gfx_release_targets(t);
        return false;
    }
    t.static_swap = gfx_make_swap(w, h, 2);
    t.stat = t.static_swap ? gfx_swap_target(t.static_swap) : nullptr;
    if (!t.stat) {
        gfx_release_targets(t);
        return false;
    }
    t.w = w;
    t.h = h;
    return true;
}

// 接管新目标（交换链 / 位图句柄）：首次绑定与尺寸替换共用（替换路径已先释放旧目标）
void gfx_adopt_targets(const GfxTargets& t) {
    g_gfx.swap = t.swap;
    g_gfx.frame_bmp = t.frame;
    g_gfx.static_swap = t.static_swap;
    g_gfx.static_bmp = t.stat;
    g_gfx.w = t.w;
    g_gfx.h = t.h;
}

// 首次绑定：DComp target + 根 visual（内容 = 静态层交换链）+ 子 visual（内容 = 动态层交换链，叠在静态层上）
bool gfx_attach(HWND hwnd, int w, int h) {
    if (!g_gfx.device_ok) return false;
    GfxTargets t;
    if (!gfx_create_targets(w, h, t)) return false;
    if (!g_gfx.dcomp_target) {
        if (FAILED(g_gfx.dcomp->CreateTargetForHwnd(hwnd, TRUE, &g_gfx.dcomp_target)) ||
            FAILED(g_gfx.dcomp->CreateVisual(&g_gfx.dcomp_visual)) ||
            FAILED(g_gfx.dcomp->CreateVisual(&g_gfx.dcomp_dyn_visual)) ||
            FAILED(g_gfx.dcomp_visual->SetContent(t.static_swap)) ||
            FAILED(g_gfx.dcomp_dyn_visual->SetContent(t.swap)) ||
            FAILED(g_gfx.dcomp_visual->AddVisual(g_gfx.dcomp_dyn_visual, TRUE, nullptr)) ||
            FAILED(g_gfx.dcomp_target->SetRoot(g_gfx.dcomp_visual)) ||
            FAILED(g_gfx.dcomp->Commit())) {
            gfx_release_targets(t);
            gfx_shutdown_device();
            return false;
        }
        g_gfx.hwnd = hwnd;
    }
    gfx_adopt_targets(t);
    return true;
}

// 尺寸变化（重新对齐 / 手动对齐进出）：新交换链原子替换，失败保留旧表面
bool gfx_replace_surface(int w, int h) {
    if (!g_gfx.device_ok || !g_gfx.dcomp_visual || !g_gfx.dcomp_dyn_visual || w <= 0 || h <= 0)
        return false;
    GfxTargets t;
    if (!gfx_create_targets(w, h, t)) return false;
    if (g_gfx.ctx) g_gfx.ctx->SetTarget(nullptr);
    bool ok = SUCCEEDED(g_gfx.dcomp_visual->SetContent(t.static_swap)) &&
              SUCCEEDED(g_gfx.dcomp_dyn_visual->SetContent(t.swap)) &&
              SUCCEEDED(g_gfx.dcomp->Commit());
    if (!ok) {
        // 回滚到旧交换链（两个 visual 各自换回），释放新目标后保留旧表面
        if (g_gfx.static_swap) g_gfx.dcomp_visual->SetContent(g_gfx.static_swap);
        if (g_gfx.swap) g_gfx.dcomp_dyn_visual->SetContent(g_gfx.swap);
        g_gfx.dcomp->Commit();
        gfx_release_targets(t);
        return false;
    }
    gfx_release(g_gfx.static_bmp);
    gfx_release(g_gfx.frame_bmp);
    gfx_release(g_gfx.static_swap);
    gfx_release(g_gfx.swap);
    gfx_adopt_targets(t);
    return true;
}

// 每帧只清动态层交换链（透明黑）并画动态元素；静态层由独立 visual 直接参与合成，不再整窗贴图
void gfx_begin_frame() {
    ID2D1DeviceContext* ctx = g_gfx.ctx;
    if (!ctx || !g_gfx.frame_bmp) return;
    ctx->SetTarget(g_gfx.frame_bmp);
    ctx->BeginDraw();
    ctx->SetTransform(mat_identity());
    ctx->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
}

i64 gfx_end_frame() {
    i64 t0 = qpc_us();
    if (!g_gfx.ctx) return 0;
    g_gfx.ctx->EndDraw();
    if (g_gfx.swap) g_gfx.swap->Present(1, 0);
    return qpc_us() - t0;
}

// 合成器时钟同步：DCompositionWaitForCompositorClock 在 dcomp.dll 中按名称动态获取
// （旧版 Windows / mingw 头未声明），拿到且帧率上限 >= 刷新率时按合成器节拍走帧。
typedef HRESULT(WINAPI* DCompWaitClockFn)(UINT count, const HANDLE* handles, DWORD timeout_ms);
DCompWaitClockFn gfx_wait_clock = nullptr;
int g_gfx_refresh_hz = 0;

void gfx_init_clock() {
    HMODULE h = GetModuleHandleW(L"dcomp.dll");
    if (h)
        gfx_wait_clock =
            reinterpret_cast<DCompWaitClockFn>(reinterpret_cast<void*>(GetProcAddress(h, "DCompositionWaitForCompositorClock")));
    g_gfx_refresh_hz = xg::display_refresh_hz();
}

// 高分辨率等待定时器（Win10 1803+ 的 CREATE_WAITABLE_TIMER_HIGH_RESOLUTION，精度约 0.1–0.5ms）：
// 低帧率档位（帧率上限 < 刷新率）的节拍等待用；旧系统回退普通等待定时器（1ms 级）。
// 先睡到目标前 kGfxSpinUs，再用 qpc_us 短自旋收尾，避免 Sleep 超调 1–2ms 把该帧推过下一个
// 显示周期（表现为偶发单帧卡一下）。
bool gfx_init_wait_timer() {
    g_gfx_wait_timer =
        CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    g_gfx_wait_timer_highres = g_gfx_wait_timer != nullptr;
    if (!g_gfx_wait_timer)
        g_gfx_wait_timer = CreateWaitableTimerW(nullptr, TRUE, nullptr);
    return g_gfx_wait_timer != nullptr;
}

void gfx_shutdown_wait_timer() {
    if (g_gfx_wait_timer) {
        CloseHandle(g_gfx_wait_timer);
        g_gfx_wait_timer = nullptr;
    }
}

// 等到 qpc_us() >= target_us：定时器粗等 + 短自旋精等（目标前 500µs 内改自旋）。
void gfx_wait_until(i64 target_us) {
    const i64 kSpinUs = 500;
    const i64 wait = target_us - qpc_us();
    if (wait > kSpinUs) {
        bool waited = false;
        if (g_gfx_wait_timer) {
            LARGE_INTEGER due;
            due.QuadPart = -(wait - kSpinUs) * 10;   // 相对当前时刻，100ns 单位
            waited = SetWaitableTimer(g_gfx_wait_timer, &due, 0, nullptr, nullptr, FALSE) != FALSE;
            if (waited) WaitForSingleObject(g_gfx_wait_timer, INFINITE);
        }
        // 定时器缺失或 SetWaitableTimer 失败：退回 Sleep 粗等，避免整帧忙等
        if (!waited && wait > 1200) Sleep((DWORD)((wait - 600) / 1000));
    }
    while (qpc_us() < target_us) {
        // 短自旋收尾（≤ ~0.5ms）
    }
}

void gfx_begin_static() {
    ID2D1DeviceContext* ctx = g_gfx.ctx;
    if (!ctx || !g_gfx.static_bmp) return;
    ctx->SetTarget(g_gfx.static_bmp);
    ctx->BeginDraw();
    ctx->SetTransform(mat_identity());
    ctx->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
}

void gfx_end_static() {
    ID2D1DeviceContext* ctx = g_gfx.ctx;
    if (!ctx) return;
    ctx->EndDraw();
    ctx->SetTarget(nullptr);
    // 静态层烘完提交一次即可：DComp 根 visual 直接显示该交换链，动态层每帧不再混合静态位图
    if (g_gfx.static_swap) g_gfx.static_swap->Present(0, 0);
}

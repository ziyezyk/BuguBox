// app_align.inl —— app_main.cpp 节段实现：绘制小工具、分层表面、提权与目标窗口对齐
// 由 app_main.cpp 在匿名命名空间内 #include；与本编译单元共享全部内部状态，不单独编译。

// ---------------------------------------------------------------- 绘制小工具

Color rgba(int a, int r, int g, int b) {
    return Color((BYTE)a, (BYTE)r, (BYTE)g, (BYTE)b);
}

Color lane_color(int lane, int alpha) {
    return rgba(alpha, kLaneArgb[lane][0], kLaneArgb[lane][1], kLaneArgb[lane][2]);
}

void fill_round(Graphics& g, const RectF& rc, float rad, const Color& c) {
    if (rc.Width <= 0 || rc.Height <= 0) return;
    if (!(rad > 0.0f)) {   // 防御：半径非正（含 NaN）时退化为直角矩形，避免给 AddArc 传非法尺寸
        SolidBrush br(c);
        g.FillRectangle(&br, rc);
        return;
    }
    float d = rad * 2.0f;
    if (d > rc.Width) d = rc.Width;
    if (d > rc.Height) d = rc.Height;
    GraphicsPath p;
    p.AddArc(rc.X, rc.Y, d, d, 180.0f, 90.0f);
    p.AddArc(rc.GetRight() - d, rc.Y, d, d, 270.0f, 90.0f);
    p.AddArc(rc.GetRight() - d, rc.GetBottom() - d, d, d, 0.0f, 90.0f);
    p.AddArc(rc.X, rc.GetBottom() - d, d, d, 90.0f, 90.0f);
    p.CloseFigure();
    SolidBrush br(c);
    g.FillPath(&br, &p);
}

void fill_rect(Graphics& g, const RectF& rc, const Color& c) {
    if (rc.Width <= 0 || rc.Height <= 0) return;
    SolidBrush br(c);
    g.FillRectangle(&br, rc);
}

void fill_circle(Graphics& g, float cx, float cy, float r, const Color& c) {
    if (r <= 0.0f) return;
    SolidBrush br(c);
    g.FillEllipse(&br, cx - r, cy - r, r * 2.0f, r * 2.0f);
}

// 描边按内切画：半径里先让出半个笔宽，避免笔画溢出圆形轮廓
void stroke_circle(Graphics& g, float cx, float cy, float r, float w, const Color& c) {
    const float rr = r - w * 0.5f;
    if (rr <= 0.0f) return;
    Pen pen(c, w);
    g.DrawEllipse(&pen, cx - rr, cy - rr, rr * 2.0f, rr * 2.0f);
}

// GDI+ 没有便宜的模糊，用几层同心圆叠出软阴影。只在静态层烘一次，成本可忽略。
void soft_shadow(Graphics& g, float cx, float cy, float r, int a) {
    for (int i = 6; i >= 1; --i) {
        const float rr = r + (float)i * 2.2f;
        fill_circle(g, cx, cy + 2.0f, rr, rgba(a / (i * 3 + 1), 18, 12, 8));
    }
}

float lane_cx(int lane) {
    return g_L.cx0 + g_L.spacing * (float)lane;
}

// 显示轨 disp 的屏幕 x（定义在 g_app / 折叠辅助函数之后）。
float display_cx(int disp);
void put_text(Graphics& g, const wchar_t* s, const RectF& rc, const Font& f, const Color& c,
              StringAlignment ha = StringAlignmentNear,
              StringAlignment va = StringAlignmentCenter) {
    StringFormat fmt;
    fmt.SetAlignment(ha);
    fmt.SetLineAlignment(va);
    fmt.SetFormatFlags(StringFormatFlagsNoWrap);
    SolidBrush br(c);
    g.DrawString(s, -1, &f, rc, &fmt, &br);
}

// ---------------------------------------------------------------- 表面

struct Surface {
    HWND     hwnd = nullptr;
    HDC      dc   = nullptr;      // 每帧合成表面
    HBITMAP  dib  = nullptr;
    HGDIOBJ  old  = nullptr;
    void*    bits = nullptr;

    HDC      bg_dc   = nullptr;   // 静态层：底板/轨道/键帽/固定文字，烘一次
    HBITMAP  bg_dib  = nullptr;
    HGDIOBJ  bg_old  = nullptr;
    void*    bg_bits = nullptr;

    int      w = 0;
    int      h = 0;
    bool     gpu = false;         // true = 渲染目标由 D3D11/D2D 交换链提供（见 app_gfx.inl）

    bool make_dib(HDC& d, HBITMAP& b, HGDIOBJ& o, void*& p) {
        d = CreateCompatibleDC(nullptr);
        if (!d) return false;

        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;          // 自上而下
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;

        b = CreateDIBSection(d, &bi, DIB_RGB_COLORS, &p, nullptr, 0);
        if (!b) return false;
        o = SelectObject(d, b);
        return true;
    }

    bool create(HWND win, int cw, int ch) {
        hwnd = win;
        w = cw;
        h = ch;
        if (g_gfx_gpu) {
            // GPU 路径：交换链与 D2D 目标在 gfx_attach 中按同一尺寸创建，这里只记录句柄与尺寸
            gpu = true;
            return true;
        }
        gpu = false;
        if (!make_dib(dc, dib, old, bits) || !make_dib(bg_dc, bg_dib, bg_old, bg_bits)) {
            destroy_all();   // 第一块 DIB 建好而第二块失败时也要释放，避免泄漏
            return false;
        }
        return true;
    }

    // 释放 DIB（保留 hwnd）：重新对齐时窗口尺寸会变，要按新尺寸重建
    void destroy() {
        if (gpu) {
            // GPU 目标由 g_gfx 持有：窗口尺寸重建走 gfx_replace_surface，退出走 gfx_shutdown_device
            gpu = false;
            w = h = 0;
            return;
        }
        auto drop = [](HDC& d, HBITMAP& b, HGDIOBJ& o, void*& p) {
            if (d) {
                if (o) SelectObject(d, o);
                DeleteDC(d);
            }
            if (b) DeleteObject(b);
            d = nullptr; b = nullptr; o = nullptr; p = nullptr;
        };
        drop(dc, dib, old, bits);
        drop(bg_dc, bg_dib, bg_old, bg_bits);
        w = h = 0;
    }

    void destroy_all() {
        destroy();
        hwnd = nullptr;
    }

    void clear() {
        if (gpu) return;
        std::memset(bits, 0, (size_t)w * h * 4);
    }

    void clear_bg() {
        if (gpu) return;
        std::memset(bg_bits, 0, (size_t)w * h * 4);
    }

    // 静态层整块搬过来，省掉每帧重画大面积的 GDI+ 混合
    void copy_bg() {
        if (gpu) return;
        std::memcpy(bits, bg_bits, (size_t)w * h * 4);
    }

    // 返回 UpdateLayeredWindow 耗时（纳秒级用微秒表达）
    i64 present() {
        if (gpu) return 0;
        POINT src{0, 0};
        SIZE  sz{w, h};
        BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        i64 t0 = qpc_us();
        UpdateLayeredWindow(hwnd, nullptr, nullptr, &sz, dc, &src, 0, &bf, ULW_ALPHA);
        return qpc_us() - t0;
    }
};

// ---------------------------------------------------------------- 提权
//
// 实测：目标游戏以管理员权限运行（High 完整性）时，本程序默认 Medium。
// UIPI 会因此掐掉两件事：
//   1) SetWindowPos 抬不起游戏窗口（返回 0 / err 5），对齐时抓不到画面；
//   2) 低层键盘钩子收不到"高完整性窗口获得焦点时"的按键——跟弹判定直接失效。
// 所以启动时自己尝试提权重跑一次（只弹一次 UAC），用户取消就按普通权限继续。

bool self_elevated() {
    HANDLE tok = nullptr;
    bool res = false;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
        TOKEN_ELEVATION te{};
        DWORD n = 0;
        if (GetTokenInformation(tok, TokenElevation, &te, sizeof te, &n))
            res = te.TokenIsElevated != 0;
        CloseHandle(tok);
    }
    return res;
}

bool relaunch_elevated() {
    std::wstring exe(4096, L'\0');
    const DWORD exeLen = GetModuleFileNameW(nullptr, &exe[0], static_cast<DWORD>(exe.size()));
    if (exeLen == 0 || exeLen >= exe.size()) return false;
    exe.resize(exeLen);
    // 原样保留本进程之后的参数：引号开头按配对引号切；未加引号时优先按自身 exe 长度切
    // （兼容含空格的自身路径），再退回按首个空白切。
    const wchar_t* cmd = GetCommandLineW();
    std::wstring args;
    if (cmd && *cmd) {
        size_t i = 0;
        if (cmd[0] == L'"') {
            const wchar_t* q = wcschr(cmd + 1, L'"');
            i = q ? static_cast<size_t>(q - cmd) + 1 : wcslen(cmd);
        } else {
            const size_t n = wcslen(cmd);
            if (n >= exe.size() && _wcsnicmp(cmd, exe.c_str(), exe.size()) == 0 &&
                (n == exe.size() || cmd[exe.size()] == L' ' || cmd[exe.size()] == L'\t')) {
                i = exe.size();
            } else {
                const wchar_t* sp = cmd;
                while (*sp && *sp != L' ' && *sp != L'\t') ++sp;
                i = static_cast<size_t>(sp - cmd);
            }
        }
        while (cmd[i] == L' ' || cmd[i] == L'\t') ++i;
        args = cmd + i;
    }
    std::wstring cwd(4096, L'\0');
    const DWORD cwdLen = GetCurrentDirectoryW(static_cast<DWORD>(cwd.size()), &cwd[0]);
    cwd.resize(cwdLen > 0 && cwdLen < cwd.size() ? cwdLen : 0);
    auto r = (INT_PTR)ShellExecuteW(nullptr, L"runas", exe.c_str(), args.c_str(),
                                    cwd.empty() ? nullptr : cwd.c_str(), SW_SHOWNORMAL);
    return r > 32;
}

// ---------------------------------------------------------------- 对齐游戏
//
// 游戏只有两种窗口模式：无边框窗口（客户区铺满屏幕）和自定义分辨率窗口
// （客户区是窗口里那块画布）。两种模式用同一套代码——GetClientRect +
// ClientToScreen 拿到的都是"游戏画面"这块矩形，不需要分支。
//
// 键帽位置不写死：抓一帧客户区，找底部那一排奶白圆（亮、低饱和），
// 7 个等距圆的圆心就是判定点。UI 缩放、分辨率、两种模式都不用分别处理。
// 注意这是"读屏幕像素"的估计，不是从游戏内存里读位置。

// 游戏客户区几何 + 实测键帽参数：与设置页抓屏共用 target_finder 的同一份实现。
using GameGeom = tf::TargetGeom;

extern HWND g_overlay_hwnd;   // 定义在下方；find_game 抓屏时需排除自家叠加层
extern bool g_manual_mode;    // 定义在下方；手动对齐中按键不进折叠吞键逻辑
HWND g_game_hwnd = nullptr;   // 最近一次识别到的游戏窗口（折叠吞键时判断前台目标）

bool find_game(GameGeom& gg) {
    // 目标窗口按 settings.ini [target.*] 匹配（exe 精确 → title 包含 → cls），
    // 配置为空或未命中时回退 UnityWndClass 自动识别。
    // 抓屏时排除自家叠加层，避免抓到自己画的键帽。
    bool found = tf::find_target(g_targets, &gg, g_overlay_hwnd);
    if (!found) found = tf::find_auto(&gg, g_overlay_hwnd);
    if (!found) return false;
    g_game_hwnd = reinterpret_cast<HWND>(gg.hwnd);
    return true;
}

// 把检测结果变成布局。半径和轨距各用各的实测值：游戏的 r/间距 ≈ 0.373，
// 设计里是 0.432，只按轨距缩放会把键帽画大一圈。
void apply_game_layout(const GameGeom& gg) {
    g_L = Layout{};
    g_L.win_w   = gg.w;
    g_L.win_h   = gg.h;
    g_L.cx0     = gg.cx0;
    g_L.spacing = gg.spacing;
    g_L.cy      = gg.cy;
    g_L.key_r   = gg.key_r;
    // 进场顶端按屏幕高度的 4% 取：音符在同一流速下按屏高固定比例走完，
    // 换分辨率时观感一致（实测 900p 与 1440p 都是 3.5e-4 屏高/ms）
    g_L.top_y   = std::max(8.0f, (float)gg.h * 0.04f);
    g_L.aligned = true;
    lane_sound_stop_all();              // 已贴合游戏：游戏自己发声，叠加层立刻静音
    g_L.glyphs  = false;                 // 游戏自己画了圆和数字，再叠一层会双影
    g_L.panel_t = g_L.top_y - 6.0f;
    g_L.panel_b = gg.cy + gg.key_r + 24.0f;
    g_L.finish();
    g_L.bottom_y = std::max((float)gg.h - 80.0f, g_L.panel_b + 2.0f);
}

void design_layout() {
    g_L = Layout{};
    if (g_stage || g_fold_horiz) {
        // 布谷传说 / 布谷快跑未对齐（独立演奏）：窗口改为横向矩形（原竖版 554×780 旋转为 780×554）。
        // 布谷传说图标在 stage_geom() 中按“面板顶 + 面板半宽”下移，使左上右三侧反应窗口一致；
        // 布谷快跑本身即左侧两键竖排、音符自右向左横移，加宽窗口后横向行程更长。
        g_L.win_w = 780;
        g_L.win_h = 554;
    } else if (g_defense) {
        // 布谷御环未对齐（独立演奏）：四向来音以圆环 / 图标居中，窗口改为 700×700 方形窗口
        // （对齐游戏时仍沿用游戏客户区尺寸，不走这里）。
        g_L.win_w = 700;
        g_L.win_h = 700;
    }
    g_L.finish();
    g_L.bottom_y = (float)g_L.win_h - 80.0f;
}


// 把抓到的客户区存成 BMP，用来核对"C++ 抓到的像素"和截图工具是否一致。
// 仅调试构建（BUGUBOX_DEV_TOOLS）保留 --dump-grab 抓图落盘；发布版不编入屏幕截图写出代码。
#ifdef BUGUBOX_DEV_TOOLS
bool g_dump_grab = false;
#endif
bool g_trace_slow = false;   // --trace-slow：慢帧（两帧间隔超过 1.5 个目标帧）逐条写日志，诊断掉帧
bool g_was_elevated = false;     // 本次进程是否以管理员运行
bool g_raise_ok = true;          // 抓图前有没有成功把游戏提到最前
HWND g_overlay_hwnd = nullptr;   // 自家叠加层窗口（抓屏时临时排除自己用）

#ifdef BUGUBOX_DEV_TOOLS
bool dump_bmp(const std::wstring& path, const std::vector<unsigned>& px, int w, int h) {
    // BMP 头里的文件大小是 32 位：尺寸异常时先拒绝，避免整型溢出或写出损坏文件
    if (w <= 0 || h <= 0) return false;
    const uint64_t row64 = static_cast<uint64_t>(w) * 4u;
    const uint64_t data64 = row64 * static_cast<uint64_t>(h);
    if (data64 > 0xFFFFFFFFull - 54ull) return false;
    if (px.size() < static_cast<size_t>(w) * static_cast<size_t>(h)) return false;
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) return false;
    const unsigned data = static_cast<unsigned>(data64);
    unsigned char hdr[54] = {'B', 'M'};
    auto put32 = [&](unsigned char* p, unsigned v) {
        p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF; p[2] = (v >> 16) & 0xFF; p[3] = (v >> 24) & 0xFF;
    };
    put32(hdr + 2, 54u + data);
    put32(hdr + 10, 54);
    put32(hdr + 14, 40);
    put32(hdr + 18, (unsigned)w);
    put32(hdr + 22, (unsigned)h);          // 正高度：BMP 自下而上
    hdr[26] = 1;
    hdr[28] = 32;
    put32(hdr + 34, data);
    fwrite(hdr, 1, 54, f);
    std::vector<unsigned> line(static_cast<size_t>(w));
    for (int y = h - 1; y >= 0; --y) {
        std::memcpy(line.data(), &px[static_cast<size_t>(y) * static_cast<size_t>(w)],
                    static_cast<size_t>(row64));
        fwrite(line.data(), 4, static_cast<size_t>(w), f);
    }
    fclose(f);
    return true;
}
#endif   // BUGUBOX_DEV_TOOLS

// 找窗口 → 抓一帧 → 认键帽。调用方负责在抓图前把自己藏起来。
// PrintWindow 对 D3D 交换链窗口返回黑图（实测两种 flag 都失败），所以只能
// 抓屏幕：先把游戏临时提到最前（不抢焦点），抓完保持——玩家本来就在玩它。
bool align_to_game(GameGeom& gg, std::string* why) {
    if (!find_game(gg)) {
        if (why) *why = tf::kNoGameWindowWhy;
        return false;
    }
    // 提到最前（不抢焦点）。游戏是管理员进程时这句会被 UIPI 拒绝，
    // 那就只能靠玩家自己把游戏切到前台再按 F5。
    g_raise_ok = SetWindowPos(reinterpret_cast<HWND>(gg.hwnd), HWND_TOP, 0, 0, 0, 0,
                              SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE) != 0;
    Sleep(120);                                              // 等桌面合成一次

    // 抓屏时把自家叠加层临时设成"不参与截屏"（WDA_EXCLUDEFROMCAPTURE），而不是隐藏窗口：
    // 未对齐态重试若每次藏 ~100ms 再显示会一直闪，而且不藏又会被 BitBlt 抓到自己画的
    // 键帽（实测会误判成功）。affinity 只影响抓图，桌面上的窗口全程可见；抓完立刻恢复，
    // 用户截图/录屏仍能看到叠加层。老系统不支持该标志时返回失败，退回原本的隐藏路径。
    const HWND self = g_overlay_hwnd;
    bool excluded = false;
    if (self && IsWindowVisible(self)) {
        constexpr DWORD kExcludeFromCapture = 0x00000011;   // WDA_EXCLUDEFROMCAPTURE
        excluded = SetWindowDisplayAffinity(self, kExcludeFromCapture) != 0;
    }
    std::vector<unsigned> px;
    const bool grabbed = tf::grab_client(gg, &px);
    if (excluded) SetWindowDisplayAffinity(self, 0);       // WDA_NONE
    if (!grabbed) {
        if (why) *why = "抓游戏客户区失败";
        return false;
    }
#ifdef BUGUBOX_DEV_TOOLS
    if (g_dump_grab) dump_bmp(module_dir() + L"\\grab.bmp", px, gg.w, gg.h);
#endif
    return tf::detect_keys(px, gg, why);
}

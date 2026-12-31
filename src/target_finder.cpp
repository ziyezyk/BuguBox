// target_finder.cpp —— 目标窗口发现 / 抓屏 / 键帽几何实测实现
#include "target_finder.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace tf {
using studio::TargetEntry;
namespace {

// 取窗口进程 exe 文件名（不区分大小写匹配用）。OpenProcess 失败留空。
std::wstring exe_of(HWND h) {
    DWORD pid = 0;
    ::GetWindowThreadProcessId(h, &pid);
    if (!pid) return std::wstring();
    HANDLE p = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return std::wstring();
    std::wstring buf(32768, L'\0');
    DWORD n = static_cast<DWORD>(buf.size());
    std::wstring out;
    if (::QueryFullProcessImageNameW(p, 0, &buf[0], &n) && n > 0) {
        buf.resize(n);
        const size_t slash = buf.find_last_of(L"\\/");
        out = slash == std::wstring::npos ? buf : buf.substr(slash + 1);
    }
    ::CloseHandle(p);
    return out;
}

std::wstring title_of(HWND h) {
    int n = ::GetWindowTextLengthW(h);
    if (n <= 0) return std::wstring();
    // GetWindowTextW 最多写 n+1 个 wchar_t（含终止符）：先按 n+1 分配再缩回 n，避免写到 size() 之外
    std::wstring out(static_cast<size_t>(n) + 1, L'\0');
    const int got = ::GetWindowTextW(h, &out[0], n + 1);
    out.resize(got > 0 ? static_cast<size_t>(got) : 0);
    return out;
}

std::wstring cls_of(HWND h) {
    wchar_t buf[256] = {};
    if (!::GetClassNameW(h, buf, 256)) return std::wstring();
    return std::wstring(buf);
}

bool client_rect(HWND h, int* x, int* y, int* w, int* hh) {
    RECT cr{};
    if (!::GetClientRect(h, &cr)) return false;
    POINT pt{0, 0};
    ::ClientToScreen(h, &pt);
    *x = pt.x; *y = pt.y;
    *w = cr.right - cr.left;
    *hh = cr.bottom - cr.top;
    return *w > 320 && *hh > 240;
}

// 是否“可当目标”：可见、非最小化、面积够、不是自己。
bool eligible(HWND h, void* exclude) {
    if (!::IsWindowVisible(h)) return false;
    if (::IsIconic(h)) return false;
    if (h == reinterpret_cast<HWND>(exclude)) return false;
    int x, y, w, hh;
    if (!client_rect(h, &x, &y, &w, &hh)) return false;
    return true;
}

WindowInfo describe(HWND h, bool foreground) {
    WindowInfo info;
    info.hwnd = reinterpret_cast<void*>(h);
    info.title = title_of(h);
    info.cls = cls_of(h);
    info.exe = exe_of(h);
    client_rect(h, &info.x, &info.y, &info.w, &info.h);
    info.area = static_cast<int64_t>(info.w) * static_cast<int64_t>(info.h);
    info.foreground = foreground;
    return info;
}

struct EnumCtx {
    std::vector<WindowInfo>* out;
    HWND exclude;
    HWND fg;
};

BOOL CALLBACK enum_proc(HWND h, LPARAM lp) {
    auto* ctx = reinterpret_cast<EnumCtx*>(lp);
    if (!eligible(h, reinterpret_cast<void*>(ctx->exclude))) return TRUE;
    ctx->out->push_back(describe(h, h == ctx->fg));
    return TRUE;
}

// ---- 抓屏 + 键帽检测（从 app_main.cpp 抽取，算法保持一致） ----

bool is_cream(unsigned p) {
    const int b = (int)(p & 0xFF), g = (int)((p >> 8) & 0xFF), r = (int)((p >> 16) & 0xFF);
    const int mx = std::max(r, std::max(g, b)), mn = std::min(r, std::min(g, b));
    return r > 200 && g > 190 && b > 170 && mx - mn < 40;
}

} // namespace

std::vector<WindowInfo> enum_windows(void* exclude_hwnd) {
    std::vector<WindowInfo> out;
    EnumCtx ctx{&out, reinterpret_cast<HWND>(exclude_hwnd), ::GetForegroundWindow()};
    ::EnumWindows(enum_proc, reinterpret_cast<LPARAM>(&ctx));
    std::sort(out.begin(), out.end(),
              [](const WindowInfo& a, const WindowInfo& b) {
                  if (a.foreground != b.foreground) return a.foreground > b.foreground;
                  return a.area > b.area;
              });
    return out;
}

bool foreground_to_entry(TargetEntry* out, std::wstring* why, void* exclude_hwnd) {
    HWND h = ::GetForegroundWindow();
    if (!h || !eligible(h, exclude_hwnd)) {
        if (why) *why = L"当前前台窗口不可作为目标（最小化 / 不可见 / 太小 / 是程序自己）";
        return false;
    }
    WindowInfo info = describe(h, true);
    out->exe = info.exe;
    out->title = info.title;
    out->cls = info.cls;
    out->name = info.exe.empty() ? info.title : info.exe;
    if (!target_entry_valid(*out)) {
        if (why) *why = L"前台窗口取不到 exe / 标题 / 类名";
        return false;
    }
    return true;
}

namespace {

// 一条 target 是否命中一个窗口：exe 精确 → title 包含 → cls 精确（均忽略大小写，不分配字符串）。
int match_score(const TargetEntry& t, const WindowInfo& w) {
    if (!t.exe.empty() && xg::w_iequals(t.exe, w.exe)) return 3;
    if (!t.title.empty() && xg::w_icontains(w.title, t.title)) return 2;
    if (!t.cls.empty() && xg::w_iequals(t.cls, w.cls)) return 1;
    return 0;
}

} // namespace

bool find_target(const std::vector<TargetEntry>& targets, TargetGeom* out,
                 void* exclude_hwnd, std::wstring* why) {
    if (targets.empty()) {
        if (why) *why = L"目标列表为空";
        return false;
    }
    const std::vector<WindowInfo> wins = enum_windows(exclude_hwnd);
    const WindowInfo* best = nullptr;
    int best_score = 0;
    // 优先级：匹配分高者胜；同分先比前台（前台优先于后台），同前台再比面积。
    auto better = [](const WindowInfo& a, const WindowInfo& b) {
        if (a.foreground != b.foreground) return a.foreground;
        return a.area > b.area;
    };
    for (const WindowInfo& w : wins) {
        for (const TargetEntry& t : targets) {
            const int sc = match_score(t, w);
            if (sc == 0) continue;
            if (sc > best_score || (sc == best_score && best && better(w, *best))) {
                best_score = sc;
                best = &w;
            }
        }
    }
    if (!best) {
        if (why) *why = L"目标列表里没有窗口匹配当前打开的窗口";
        return false;
    }
    out->hwnd = best->hwnd;
    out->x = best->x; out->y = best->y;
    out->w = best->w; out->h = best->h;
    return true;
}

struct AutoCtx { HWND best; int64_t best_area; HWND exclude; };
BOOL CALLBACK auto_pick_proc(HWND h, LPARAM lp) {
    auto* c = reinterpret_cast<AutoCtx*>(lp);
    if (!eligible(h, reinterpret_cast<void*>(c->exclude))) return TRUE;
    if (!xg::w_iequals(cls_of(h), L"unitywndclass")) return TRUE;
    int x, y, w, hh;
    if (!client_rect(h, &x, &y, &w, &hh)) return TRUE;
    const int64_t area = static_cast<int64_t>(w) * static_cast<int64_t>(hh);
    if (area > c->best_area) { c->best_area = area; c->best = h; }
    return TRUE;
}

bool find_auto(TargetGeom* out, void* exclude_hwnd) {
    AutoCtx ctx{nullptr, 0, reinterpret_cast<HWND>(exclude_hwnd)};
    ::EnumWindows(auto_pick_proc, reinterpret_cast<LPARAM>(&ctx));
    HWND best = ctx.best;
    if (!best) return false;
    int x, y, w, hh;
    if (!client_rect(best, &x, &y, &w, &hh)) return false;
    out->hwnd = reinterpret_cast<void*>(best);
    out->x = x; out->y = y; out->w = w; out->h = hh;
    return true;
}

bool grab_client(const TargetGeom& gg, std::vector<uint32_t>* out) {
    // 尺寸/像素上限：异常超大窗口（或伪造几何）会申请数 GB 的 DIB，直接拒绝
    constexpr uint64_t kMaxGrabPixels = 64ull * 1024ull * 1024ull;   // 约 256MB 像素缓冲
    if (gg.w <= 0 || gg.h <= 0 || gg.w > 16384 || gg.h > 16384 ||
        static_cast<uint64_t>(gg.w) * static_cast<uint64_t>(gg.h) > kMaxGrabPixels)
        return false;
    HDC screen = ::GetDC(nullptr);
    if (!screen) return false;
    RECT work{};
    const HWND hwnd = reinterpret_cast<HWND>(gg.hwnd);
    if (HMONITOR mon = ::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST)) {
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (::GetMonitorInfoW(mon, &mi)) work = mi.rcWork;
    }
    if (work.right <= work.left || work.bottom <= work.top)
        work = {0, 0, ::GetSystemMetrics(SM_CXSCREEN), ::GetSystemMetrics(SM_CYSCREEN)};
    // 用 int64 算可见裁剪右 / 下界：x/y 在极端多显示器负坐标或接近 INT_MAX 时 int 相加会溢出
    const int64_t vx0 = std::max<int64_t>(gg.x, (int64_t)work.left);
    const int64_t vy0 = std::max<int64_t>(gg.y, (int64_t)work.top);
    const int64_t vx1 = std::min<int64_t>((int64_t)gg.x + gg.w, (int64_t)work.right);
    const int64_t vy1 = std::min<int64_t>((int64_t)gg.y + gg.h, (int64_t)work.bottom);
    if (vx1 <= vx0 || vy1 <= vy0) { ::ReleaseDC(nullptr, screen); return false; }

    bool ok = false;
    HDC mem = ::CreateCompatibleDC(screen);
    if (mem) {
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = gg.w;
        bi.bmiHeader.biHeight = -gg.h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HBITMAP bmp = ::CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (bmp && bits) {
            std::memset(bits, 0, (size_t)gg.w * (size_t)gg.h * 4);
            HGDIOBJ old = ::SelectObject(mem, bmp);
            ok = ::BitBlt(mem, (int)(vx0 - gg.x), (int)(vy0 - gg.y), (int)(vx1 - vx0),
                          (int)(vy1 - vy0), screen, (int)vx0, (int)vy0, SRCCOPY) != 0;
            ::SelectObject(mem, old);
            if (ok) {
                const uint32_t* p = reinterpret_cast<const uint32_t*>(bits);
                out->assign(p, p + (size_t)gg.w * gg.h);
            }
            ::DeleteObject(bmp);
        }
        ::DeleteDC(mem);
    }
    ::ReleaseDC(nullptr, screen);
    return ok;
}

bool detect_keys(const std::vector<uint32_t>& px, TargetGeom& gg, std::string* why) {
    const int w = gg.w, h = gg.h;
    const int lanes = xg::kLaneCount;
    if (w <= 0 || h <= 0 || px.size() < (size_t)w * (size_t)h) {
        if (why) *why = "抓到的像素比客户区小";
        return false;
    }
    const int ry0 = (int)(h * 0.45), ry1 = (int)(h * 0.99);
    const int full_row = (int)(w * 0.85f);
    int best_y = -1, best_n = 0;
    for (int y = ry0; y < ry1; ++y) {
        const uint32_t* row = &px[(size_t)y * w];
        int n = 0;
        for (int x = 0; x < w; ++x) if (is_cream(row[x])) ++n;
        if (n >= full_row) continue;
        if (n > best_n) { best_n = n; best_y = y; }
    }
    if (best_y < 0 || best_y < (int)(h * 0.5)) {
        if (why) *why = "下半屏找不到成排的奶白圆（可能处于结算/菜单界面，或被窗口挡住）";
        return false;
    }
    const int half = (int)(h * 0.10f);
    const int y0 = std::max(0, best_y - half), y1 = std::min(h, best_y + half);
    const int need = std::max(6, (y1 - y0) / 8);
    std::vector<int> col(w, 0);
    for (int y = y0; y < y1; ++y) {
        const uint32_t* row = &px[(size_t)y * w];
        for (int x = 0; x < w; ++x) if (is_cream(row[x])) col[x]++;
    }
    struct Seg { int a, b; };
    std::vector<Seg> segs;
    int s = -1;
    for (int x = 0; x < w; ++x) {
        const bool on = col[x] >= need;
        if (on && s < 0) s = x;
        if (s >= 0 && (!on || x == w - 1)) {
            const int e = on ? x : x - 1;
            if (e - s >= 24 && e - s <= (int)(w * 0.14f)) segs.push_back({s, e});
            s = -1;
        }
    }
    int pick = -1;
    float pick_err = 1e9f, pick_d = 0.0f;
    for (int i = 0; i + lanes <= (int)segs.size(); ++i) {
        float wm = 0.0f;
        for (int j = 0; j < lanes; ++j) wm += (float)(segs[i + j].b - segs[i + j].a + 1);
        wm /= lanes;
        if (wm < 24.0f) continue;
        bool same = true;
        for (int j = 0; j < lanes && same; ++j) {
            const float wj = (float)(segs[i + j].b - segs[i + j].a + 1);
            if (std::fabs(wj - wm) > wm * 0.30f) same = false;
        }
        if (!same) continue;
        std::array<float, xg::kLaneCount> cs;
        for (int j = 0; j < lanes; ++j) cs[(size_t)j] = (segs[i + j].a + segs[i + j].b) * 0.5f;
        float ds = 0.0f;
        for (int j = 1; j < lanes; ++j) ds += cs[j] - cs[j - 1];
        const float dm = ds / (lanes - 1);
        if (dm < 24.0f) continue;
        float err = 0.0f;
        for (int j = 1; j < lanes; ++j) err += std::fabs((cs[j] - cs[j - 1]) - dm);
        if (err > dm * 0.03f * (lanes - 1)) continue;
        if (err < pick_err) { pick = i; pick_err = err; pick_d = dm; }
    }
    if (pick < 0) {
        if (why) {
            char buf[160];
            snprintf(buf, sizeof buf,
                     "没有找到连续 7 个等宽等距的奶白圆（候选段 %d）："
                     "可能不在演奏界面（结算/菜单会压暗键帽），或键帽被别的窗口挡住",
                     (int)segs.size());
            *why = buf;
        }
        return false;
    }
    std::array<float, xg::kLaneCount> cxs;
    for (int j = 0; j < lanes; ++j) {
        const Seg& sg = segs[pick + j];
        cxs[(size_t)j] = (sg.a + sg.b) * 0.5f;
    }
    const float r_h = [&] {
        float wm = 0.0f;
        for (int j = 0; j < lanes; ++j) wm += (float)(segs[pick + j].b - segs[pick + j].a + 1);
        return wm / lanes * 0.5f;
    }();
    float cxm = 0.0f;
    for (int j = 0; j < lanes; ++j) cxm += cxs[j];
    cxm /= lanes;
    float num = 0.0f, den = 0.0f;
    for (int j = 0; j < lanes; ++j) {
        const float t = (float)j - (lanes - 1) * 0.5f;
        num += t * (cxs[j] - cxm);
        den += t * t;
    }
    const float spacing = den > 0.0f ? num / den : pick_d;
    const float cx0 = cxm - spacing * (lanes - 1) * 0.5f;

    std::array<float, xg::kLaneCount> key_cy, key_rr;
    for (int j = 0; j < lanes; ++j) {
        const float cx = cx0 + spacing * (float)j;
        std::vector<float> mids, radii;
        for (int side = -1; side <= 1; side += 2) {
            for (int t = 40; t <= 80; t += 4) {
                const float dx = (float)side * r_h * (float)t / 100.0f;
                const int x = (int)std::lround(cx + dx);
                if (x < 0 || x >= w) continue;
                int seed = -1;
                // 起点在 best_y 上下 0.6r 内找：best_y 只是奶白像素最多的一行，
                // 受装饰线 / 文字间隙影响可能偏离键帽圆心，不能直接拿它当圆心。
                const int span = (int)(r_h * 0.60f);
                for (int d = 0; d <= span && seed < 0; ++d) {
                    if (best_y - d >= 0 && is_cream(px[(size_t)(best_y - d) * w + x])) seed = best_y - d;
                    else if (best_y + d < h && is_cream(px[(size_t)(best_y + d) * w + x])) seed = best_y + d;
                }
                if (seed < 0) continue;
                int a = seed, b = seed;
                while (a > 0 && is_cream(px[(size_t)(a - 1) * w + x])) --a;
                while (b + 1 < h && is_cream(px[(size_t)(b + 1) * w + x])) ++b;
                const float hh = (float)(b - a + 1);
                if (hh < r_h * 0.9f || hh > r_h * 2.2f) continue;
                const float mid = (a + b) * 0.5f;
                mids.push_back(mid);
                radii.push_back(std::sqrt(hh * hh * 0.25f + dx * dx));
            }
        }
        if (mids.size() < 8) {
            if (why) *why = "键帽的纵向轮廓被挡住了（圆弦样本不足）";
            return false;
        }
        // 以本轨所有弦中点的中位数作为圆心估计，只保留贴近圆心的弦，
        // 避免某一行奶白偏多时整体误判（例如装饰线让 best_y 落在键帽上沿）。
        std::sort(mids.begin(), mids.end());
        const float med = mids[mids.size() / 2];
        std::vector<float> kept_r;
        for (size_t i = 0; i < mids.size(); ++i) {
            if (std::fabs(mids[i] - med) <= r_h * 0.30f) kept_r.push_back(radii[i]);
        }
        if (kept_r.size() < 8) {
            if (why) *why = "键帽的纵向轮廓被挡住了（圆弦样本不足）";
            return false;
        }
        std::sort(kept_r.begin(), kept_r.end());
        key_cy[j] = med;
        key_rr[j] = kept_r[kept_r.size() / 2];
    }
    float cy_min = key_cy[0], cy_max = key_cy[0], cy_sum = 0.0f, rr_sum = 0.0f;
    for (int j = 0; j < lanes; ++j) {
        cy_min = std::min(cy_min, key_cy[j]);
        cy_max = std::max(cy_max, key_cy[j]);
        cy_sum += key_cy[j];
        rr_sum += key_rr[j];
    }
    if (cy_max - cy_min > 3.0f) {
        if (why) {
            char buf[128];
            snprintf(buf, sizeof buf, "7 个键帽圆心高度不一致（上下差 %.1fpx）", cy_max - cy_min);
            *why = buf;
        }
        return false;
    }
    const float r_chord = rr_sum / lanes;
    if (r_chord < r_h * 0.88f || r_chord > r_h * 1.18f) {
        if (why) *why = "圆的横向半宽与弦长对不上（可能有遮挡）";
        return false;
    }
    gg.cx0 = cx0;
    gg.spacing = spacing;
    gg.key_r = r_chord;
    gg.cy = cy_sum / lanes;
    gg.ok = true;
    return true;
}

bool measure(TargetGeom* gg, std::string* why,
             const std::vector<TargetEntry>& targets,
             bool* by_config, void* exclude_hwnd) {
    bool found = false;
    if (!targets.empty()) {
        std::wstring wwhy;
        found = find_target(targets, gg, exclude_hwnd, &wwhy);
        if (by_config) *by_config = found;
        if (!found && why) *why = "配置的目标未命中：" + xg::to_u8(wwhy) + "；已尝试自动识别兜底";
    } else if (by_config) {
        *by_config = false;
    }
    if (!found && !find_auto(gg, exclude_hwnd)) {
        if (why) *why = kNoGameWindowWhy;
        return false;
    }
    const HWND hwnd = reinterpret_cast<HWND>(gg->hwnd);
    ::SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    ::Sleep(120);
    std::vector<uint32_t> px;
    if (!grab_client(*gg, &px)) {
        if (why) *why = "抓游戏客户区失败";
        return false;
    }
    return detect_keys(px, *gg, why);
}

} // namespace tf

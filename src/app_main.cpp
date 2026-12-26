// app_main.cpp —— 布谷音盒 跟弹层最小主程序（M0 + M1 原型）
//
// 目标：用最小代价验完这条主链路——
//   加载 .xbgd  →  分层窗口  →  预烘焙 DIB 逐帧绘制  →  键盘只读钩子判定
// 拿随包的《小星星》直接试跑，顺便把 draw / UpdateLayeredWindow 的耗时量出来
// （性能假设需要实测数，这里先给第一个数）。
//
// 刻意没做的：sprite 预烘焙表、代弹注入、配置存储、面板六页。
// 模块边界（surface / paint / keys / panel）也还没拆——M0 收口时再动。
//
// 已有：目标窗口识别（UnityWndClass）+ 从画面实测键帽几何并贴合、
// 两档判定难度、长按判定、静态层预烘焙。

#include <windows.h>
#include <objidl.h>      // GDI+ 头依赖 PROPID 等 COM 类型
#include <propidl.h>
#include <gdiplus.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>

#include "score.h"
#include "chart_rating.h"
#include "key_fold.h"
#include "lane_sound.h"
#include "studio_ui.h"
#include "studio_model.h"
#include "settings_store.h"
#include "target_finder.h"

// WIN32_LEAN_AND_MEAN 把 mmsystem 排除掉了，计时器精度这两只单独声明
extern "C" {
__declspec(dllimport) UINT WINAPI timeBeginPeriod(UINT);
__declspec(dllimport) UINT WINAPI timeEndPeriod(UINT);
}

using namespace Gdiplus;
using namespace xg;

namespace {

// 命令行参数告警：GUI 子系统下没有控制台，stderr 不可见；改为立即输出到调试器并暂存，
// 在运行日志 app-run.log 打开后写入（主界面模式追加写入同一日志）。
std::vector<std::wstring> g_cli_warnings;

void cli_warn(const wchar_t* fmt, ...) {
    wchar_t buf[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(buf, _countof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    OutputDebugStringW(buf);
    g_cli_warnings.emplace_back(buf);
}

void write_cli_warnings(FILE* f) {
    if (!f || g_cli_warnings.empty()) return;
    for (const std::wstring& w : g_cli_warnings)
        fprintf(f, "cli: %s\n", to_u8(w).c_str());
    fflush(f);
}

// ---------------------------------------------------------------- 时间

using i64 = long long;

i64 qpc_us() {
    // C++11 静态局部只初始化一次（线程安全）；频率拿不到时退化为毫秒时钟，避免除零。
    static const i64 freq = [] {
        LARGE_INTEGER f{};
        return ::QueryPerformanceFrequency(&f) && f.QuadPart > 0 ? (i64)f.QuadPart : (i64)0;
    }();
    if (freq <= 0) return (i64)::GetTickCount64() * 1000;
    LARGE_INTEGER now{};
    ::QueryPerformanceCounter(&now);
    return (i64)((long double)now.QuadPart * 1000000.0L / (long double)freq);
}

// ---------------------------------------------------------------- 布局

constexpr int kLanes   = kLaneCount;      // 7
int    g_note_speed = studio::kNoteSpeedDefault;   // 音符流速（十分之一秒，0.1–5.0 秒；--note-speed= / settings.ini）
double g_travel_ms  = studio::note_speed_travel_ms(g_note_speed);  // 音符从进场顶端走到判定点的时间

// 布局是运行期量。默认一套设计尺寸（画面居中放）；对齐游戏时换成实测的
// 键帽几何（客户区像素坐标）——键帽圆心、轨距、半径都取实测值，不再靠估算。
// 注意半径与轨距是两个独立参数：游戏的 r/间距 ≈ 0.373，设计里是 0.432，
// 只按轨距缩放会把键帽画大一圈、压到相邻圆外的边框。
struct Layout {
    int   win_w = 554, win_h = 780;
    float cx0     = 55.0f;    // 第 1 轨键帽圆心 x
    float spacing = 74.0f;    // 轨距 = 相邻键帽圆心距
    float cy      = 640.0f;   // 判定点 = 键帽圆心 y
    float top_y   = 10.0f;    // 音符进场顶端
    float key_r   = 32.0f;
    float note_r  = 22.0f;
    float ppu     = 0.0f;     // px / us，由 (cy - top_y) 与 kTravelMs 派生
    float k       = 1.0f;     // 音符/判定文字的字号缩放（相对设计值）
    float bottom_y = 700.0f;  // 底部信息条顶端
    bool  glyphs  = true;     // 键帽里画数字/唱名/字母（对齐游戏时关掉，游戏自己会画）
    bool  aligned = false;
    // 面板带（对齐游戏时只压住轨道区，不糊住整个画面）
    float panel_l = 0.0f, panel_r = 554.0f, panel_t = 0.0f, panel_b = 780.0f;

    void finish() {
        ppu      = (cy - top_y) / (g_travel_ms * 1000.0);
        note_r   = key_r * (22.0f / 32.0f);
        k        = key_r / 32.0f;
        panel_l  = cx0 - spacing * 0.5f - 6.0f;
        panel_r  = cx0 + spacing * ((float)kLanes - 0.5f) + 6.0f;
    }
};
Layout g_L;

// 识别失败（未对齐游戏）独立打谱时的按键采样发声（游戏竖笛音色）；对齐游戏后必须静音
LaneSound g_lane_sound;

// 折叠谱按键发声跟随命中原音的「原始音级」（不是玩家按的物理键音高）。
// g_sound_want[显示轨] = 该轨当前应发声的原始音级掩码（bit i = 原始音级 i）；
// 多条显示轨同时按住时取并集，再与当前实际发声集合做差异同步。
unsigned g_sound_want[kLanes] = {};
unsigned g_press_lanes_mask[kLanes] = {};   // judge_at 本次按下命中的原始音级

void lane_sound_sync() {
    unsigned want = 0;
    for (int d = 0; d < kLanes; ++d) want |= g_sound_want[d];
    g_lane_sound.set_mask(want);
}

// 去重同步后补一次「同音重新起音」：本次按键 / 切换命中的原始音级里，若该音级本来就在
// 发声（连续同音级成员 / 另一条显示轨按住同一原始键），set_mask 会视为未变化而跳过，
// 这里只对这些「本次命中且已在发声」的位显式重触发（单声部抢占下只抢占旧声部，
// 不会把另一条一直按着、但本次没按的旧音级重新拉起）。
void lane_sound_retrigger_overlap(unsigned prev_sounding, unsigned attacked) {
    const unsigned overlap = attacked & prev_sounding;
    if (overlap) g_lane_sound.retrigger_mask(overlap);
}

void lane_sound_stop_all() {
    for (int d = 0; d < kLanes; ++d) g_sound_want[d] = 0;
    g_lane_sound.all_off();
}

// 判定窗口。
// 两档只改"容差"，不改档位语义（PERFECT/GREAT/GOOD/MISS）与计分权重，
// 这样同一首歌在两档下的 ACC 是同一把尺子量出来的，可以直接对比。
struct JudgeWindow {
    const wchar_t* name;
    const char*    key;
    i64 perfect;         // |Δ| ≤ perfect → PERFECT
    i64 great;           // ≤ great     → GREAT
    i64 good;            // ≤ good      → GOOD；超过就不判，由 sweep_miss 判 MISS
    i64 hold_miss_cap;   // 长按余量硬顶
    int hold_miss_pct;   // 余量 > min(cap, hold×pct%) → MISS
    i64 hold_great;      // 余量 > hold_great → GREAT，否则取头部档位
};

const JudgeWindow kJudgeWindows[] = {
    // 普通：现役值。PERFECT ±45ms ≈ 60fps 三帧，听得见拍子就进得去。
    {L"普通", "normal", 45000, 85000, 135000, 200000, 40, 70000},
    // 简单：PERFECT 放宽一倍，接近"在拍上就给"。GOOD 上限 240ms 特意压在
    // 120BPM 八分格（250ms）以内：窗口一旦跨格，一次按键就会被算到下一个音头上。
    {L"简单", "easy", 90000, 160000, 240000, 300000, 55, 140000},
};
constexpr int kJudgeWindowCount = (int)(sizeof(kJudgeWindows) / sizeof(kJudgeWindows[0]));

int g_judge_mode = 0;                                  // 0 = 普通（默认）
inline const JudgeWindow& jw() { return kJudgeWindows[g_judge_mode]; }

// 键位与"演奏中不切换"的偏好：默认值 → settings.ini → 命令行参数（后两者都能覆盖，命令行优先）。
// 难度、HUD、底板、穿透、偏移、键位全部由主界面设置页决定；演奏层不再响应 F1–F4、
// 方向键、[ ] 这些全局开关，减少和游戏抢键。只剩绑定键本身（轨道 / 播放暂停 / 对齐 / 退出）。
// 进曲后先对齐、音符停在起点等待，按「播放 / 暂停」键才开始滚动。
studio::KeyBindings g_keys;
// 普通 7 轨谱改键映射状态：g_remap_down[lane] = 该轨自定义物理键已映射注入固定游戏键（按下态）。
// 改绑只是玩家侧映射：按自定义键时吞掉物理键，向游戏发送该轨固定键 A/S/D/F/J/K/L（按 Z 发 A）。
bool g_remap_down[kLanes] = {};
// 键组物理键按住态：[组][槽位]；组 0/1 = 2K F / J 轨，组 2 = 1K 单轨；槽位即 g_keys.group_key 组内下标。
// 这是物理键电平（用于挡掉键盘自动重复）；每组的按住态归属见 g_group_active。
bool g_horiz_down[studio::keys::GroupCount][studio::keys::MaxGroupKeys] = {};
// 键组当前「生效中」的槽位（-1 = 该组没有键在生效）：同轨多键时以最后按下的键为准。
// 旧键还按着就按下同组新键 → 断开旧键（视为抬起，长按此时结算）并立即重新按下新键，
// 让同轨连续音不用等旧键完全松开也能判定成功；旧键后来抬起不影响新键。
int g_group_active[studio::keys::GroupCount] = {-1, -1, -1};
// 组内按下顺序（末尾 = 最后按下），用于队列溢出重同步时恢复「最后按下生效」语义
int g_group_order[studio::keys::GroupCount][studio::keys::MaxGroupKeys] = {};
int g_group_order_n[studio::keys::GroupCount] = {0, 0, 0};
studio::ManualAlign g_manual;       // settings.ini [align] 手动对齐档案（识别失败兜底 / 手动键微调后保存）
std::vector<studio::TargetEntry> g_targets;  // settings.ini [target.*] 目标窗口（仅保留最后一个有效绑定）
studio::AutoPlayConsent g_consent;  // settings.ini [autoplay] 风险告知授权留痕
bool g_auto_play = false;           // 自动弹奏开关（闸一）；真正注入还需 consent_valid（闸二）
bool g_click_through_pref = true;   // 演奏时点击穿透（--no-click-through 关掉）
int  g_fold_keys = kFullKeys;       // 当前谱面的折叠键数（加载谱面时从 chart.fold_keys 同步），7 = 普通谱
bool g_fold_horiz = false;          // 布谷快跑：fold: 2 + fold_style: horizontal（左侧两键竖排、音符横移）
bool g_brick = false;               // 无轨接取（play: brick）玩法（与折叠谱互斥）
bool g_brick_held[studio::keys::BrickKeyCount] = {false, false, false};   // 无轨接取三键的钩子按住态（左/右/加速）
// 本软件最近一次注入到系统的按键状态（按 vk 下标，真 = 最后一次注入是按下）：
// 用于把“自动发键造成的全局按下态”与玩家物理按键区分开，避免移动键与注入键重合时误触发。
bool g_inj_key_down[256] = {};

// 手动合并的长按单元：来自谱面 merge_group，决定按住期间的逐键注入序列。
std::vector<FoldUnit> g_fold_units;             // 以 group id 直接下标
int    g_unit_idx[kLanes] = {};                 // 每条显示轨当前按住的 unit group（-1 = 无）
size_t g_unit_step[kLanes] = {};                // 当前注入到 unit 的第几个成员

// 演示模式标记（定义在 g_app 之后）：演示只喂判定、不注入任何输入，也不应触发折叠映射。
bool demo_active();

// 折叠是否激活（显示与判定层）：仅看键数，不需要授权。
inline bool fold_active() { return g_fold_keys < kFullKeys; }
// 映射注入是否允许（"按 D 发 A"）：需要 consent 有效，复用风险告知闸门；
// 自动弹奏开启时不走手动映射（系统已按谱面自动发全部原始键）；
// 演示模式也不走映射（演示按 7 键原轨喂判定，不向游戏注入输入）。
// 显示折叠但无授权时：玩家按显示轨只在本机判定，不往游戏注入原始键。
inline bool fold_inject_armed() {
    // 折叠映射注入由手动跟弹和折叠谱自动弹奏共用：两者都需要已对齐的目标游戏
    // 和有效的风险告知授权；未对齐时只做本机判定与叠加层采样发声，不注入；
    // 演示模式不产生任何注入。
    return fold_active() && g_L.aligned && !demo_active() && studio::consent_valid(g_consent);
}
// 显示轨 disp 对应的玩家物理键（g_keys.lane 下标）
inline int fold_key_index(int disp) { return fold_key_offset(g_fold_keys) + disp; }

// ---- 无轨接取 ---------------------------------------------------------------
// 独立于折叠/普通谱的玩法分支：无轨道键判定，玩家只移动盘子（左/右/加速）。
// brick_active() = 谱面带 play: brick 且非内部演示（演示走原始 7 轨直通）。
inline bool brick_active() { return g_brick && !demo_active(); }
// 无轨接取自动发键闸门：已对齐游戏 + 有效授权（未对齐只做本机判定与计分，不注入）。
inline bool brick_inject_armed() {
    return brick_active() && g_L.aligned && studio::consent_valid(g_consent);
}

constexpr int kFrameUs    = 6944;         // 144fps 节拍

const BYTE            kLaneArgb[kLanes][3] = {
    {76, 125, 240}, {52, 178, 123}, {232, 163, 61}, {226, 96, 79},
    {142, 107, 224}, {47, 168, 199}, {210, 84, 140},
};

// ---------------------------------------------------------------- 绘制小工具

Color rgba(int a, int r, int g, int b) {
    return Color((BYTE)a, (BYTE)r, (BYTE)g, (BYTE)b);
}

Color lane_color(int lane, int alpha) {
    return rgba(alpha, kLaneArgb[lane][0], kLaneArgb[lane][1], kLaneArgb[lane][2]);
}

void fill_round(Graphics& g, const RectF& rc, float rad, const Color& c) {
    if (rc.Width <= 0 || rc.Height <= 0) return;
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
        if (!make_dib(dc, dib, old, bits) || !make_dib(bg_dc, bg_dib, bg_old, bg_bits)) {
            destroy_all();   // 第一块 DIB 建好而第二块失败时也要释放，避免泄漏
            return false;
        }
        return true;
    }

    // 释放 DIB（保留 hwnd）：重新对齐时窗口尺寸会变，要按新尺寸重建
    void destroy() {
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
        std::memset(bits, 0, (size_t)w * h * 4);
    }

    void clear_bg() {
        std::memset(bg_bits, 0, (size_t)w * h * 4);
    }

    // 静态层整块搬过来，省掉每帧重画大面积的 GDI+ 混合
    void copy_bg() {
        std::memcpy(bits, bg_bits, (size_t)w * h * 4);
    }

    // 返回 UpdateLayeredWindow 耗时（纳秒级用微秒表达）
    i64 present() {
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
    g_L.finish();
    g_L.bottom_y = (float)g_L.win_h - 80.0f;
}

std::wstring exe_dir();

// 把抓到的客户区存成 BMP，用来核对"C++ 抓到的像素"和截图工具是否一致
bool g_dump_grab = false;
bool g_was_elevated = false;     // 本次进程是否以管理员运行
bool g_raise_ok = true;          // 抓图前有没有成功把游戏提到最前
HWND g_overlay_hwnd = nullptr;   // 自家叠加层窗口（抓屏时临时排除自己用）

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

// 找窗口 → 抓一帧 → 认键帽。调用方负责在抓图前把自己藏起来。
// PrintWindow 对 D3D 交换链窗口返回黑图（实测两种 flag 都失败），所以只能
// 抓屏幕：先把游戏临时提到最前（不抢焦点），抓完保持——玩家本来就在玩它。
bool align_to_game(GameGeom& gg, std::string* why) {
    if (!find_game(gg)) {
        if (why) *why = "没找到游戏窗口（UnityWndClass）";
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
    if (g_dump_grab) dump_bmp(exe_dir() + L"\\grab.bmp", px, gg.w, gg.h);
    return tf::detect_keys(px, gg, why);
}

// ---------------------------------------------------------------- 键盘（只读）

// 钩子只读：把按下与抬起都记下来（长按判定必须知道松手时刻）。
// 自动重复的 keydown 由 press_lane 里的 held 位挡掉。
struct KeyEv { int vk; i64 ts; bool down; };
constexpr int kKeyQueueCap = 256;   // 一次消息泵可能回灌大量事件（主线程卡顿后），留足余量
KeyEv g_q[kKeyQueueCap];
int   g_qn = 0;
int   g_q_dropped = 0;              // 队列满时丢弃的最旧事件数：处理完按物理键状态重同步按住态
inline void keyq_push(int vk, i64 ts, bool down) {
    if (g_qn >= kKeyQueueCap) {
        std::memmove(g_q, g_q + 1, sizeof(KeyEv) * (size_t)(kKeyQueueCap - 1));
        g_qn = kKeyQueueCap - 1;
        ++g_q_dropped;
    }
    g_q[g_qn].vk = vk;
    g_q[g_qn].ts = ts;
    g_q[g_qn].down = down;
    ++g_qn;
}

// 前台是否属于本会话：游戏窗口或叠加层自己（未对齐时的独立打谱窗口）。
// 轨道键只在会话窗口位于前台时记录，避免在浏览器、聊天框打字时误触发判定。
// 操作热键（退出 / 播放暂停 / 重新对齐 / 手动对齐 / 对齐前 Esc）则始终全局监听：
// 用户切到别的窗口回消息时也能按 F9 直接关掉叠加层。
bool input_target_active() {
    const HWND fg = GetForegroundWindow();
    if (!fg) return false;
    if (g_game_hwnd && IsWindow(g_game_hwnd) && fg == g_game_hwnd) return true;
    if (g_overlay_hwnd && IsWindow(g_overlay_hwnd) && fg == g_overlay_hwnd) return true;
    return false;
}

// 注入目标（游戏窗口）是否存在且仍有效。游戏未运行时（桌面独立显示层）没有目标窗口，
// 自动弹奏只走判定/画面、不注入按键，也不应因为“目标不在前台”被暂停。
bool game_window_present() {
    return g_game_hwnd != nullptr && IsWindow(g_game_hwnd) != 0;
}

// 注入目标（游戏窗口）是否在前台：SendInput 会发给当前前台窗口，
// 只有游戏真正在前台时才允许按下注入，避免把按键打进别的程序。
bool game_in_foreground() {
    return game_window_present() && GetForegroundWindow() == g_game_hwnd;
}

inline bool horizontal_active();
// 键组激活：2K 谱面（横向 / 竖向）用 2K 两组（F / J 轨），1K 谱面用 1K 组（单轨）。
inline bool key_groups_active();
// 键组查询：在激活的键组里查 vk；返回组下标（0/1/2），*disp_out 写显示轨，*slot_out 写槽位；
// 不属于激活键组返回 -1。
inline int key_group_lookup(int vk, int* disp_out = nullptr, int* slot_out = nullptr);

// 普通 7 轨改键映射（按 Z 发 A）：返回 true 表示该键已由映射处理并需吞掉物理键
// （事件已入队叠层判定）；返回 false 走原有透传入队。实现在 g_app 之后。
bool remap_key_filter(int vk, bool down);
// 未对齐独立演奏（桌面叠层自己当界面）：手动对齐 / 演示 / 已对齐游戏不适用。
bool standalone_play_mode();
// 未对齐独立演奏且叠层当前位于前台（拥有键盘焦点）。
bool standalone_overlay_focused();
// 是否为本局绑定的轨道键（含 2K/1K 键组、折叠谱显示轨键）。
bool is_bound_lane_key(int vk);
// 释放所有由改键映射注入的固定游戏键（退出 / 曲终 / 暂停 / 暂停切出前台时调用）。
void remap_release_all();

LRESULT CALLBACK key_proc(int code, WPARAM wp, LPARAM lp) {
    const bool down = (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN);
    const bool up   = (wp == WM_KEYUP || wp == WM_SYSKEYUP);
    if (code == HC_ACTION && (down || up)) {
        auto* k = reinterpret_cast<KBDLLHOOKSTRUCT*>(lp);
        // 自动弹奏自己 SendInput 注入的键带 LLKHF_INJECTED：不进判定队列，避免自注入回路
        // （判定由 demo 路径按谱面精确时刻喂入；注入的键只发给游戏窗口）。
        if (k->flags & LLKHF_INJECTED) return CallNextHookEx(nullptr, code, wp, lp);
        const int vk = (int)k->vkCode;
        // 钩子给的是物理键码：左右 Shift 分别是 VK_LSHIFT / VK_RSHIFT，
        // 而绑定表里的 Shift 统一归一化为 VK_SHIFT。无轨接取按键比较前先归一化，
        // 否则默认「Shift 加速」永远匹配不上钩子键码（未对齐独立演奏会吞掉物理键，
        // 异步键态兜底也读不到，表现为 Shift 加速失效、改绑普通键才生效）。
        const int nvk = studio::normalize_key_vk(vk);
        // 无轨接取：在钩子层记录移动键按住态。钩子对物理键会返回 1 吞掉（既不传给游戏、
        // 在未对齐独立演奏里也不传给后方程序），被吞掉的键 GetAsyncKeyState 读不到按下态，
        // 所以按住态必须由钩子自己维护，主循环轮询这份状态（改键即时生效：每次都按当前绑定比较）。
        if (g_brick) {
            for (int b = 0; b < studio::keys::BrickKeyCount; ++b) {
                if (nvk == g_keys.brick_get(b)) {
                    g_brick_held[b] = down;
                    break;
                }
            }
        }
        // 未对齐独立演奏：叠层有焦点时拦截全部按键（不让任何键漏到后方程序），
        // 其中轨道键与操作热键入队参与判定/控制；失焦后主循环会自动暂停，
        // 按键交还后方程序，只保留退出 / 重新对齐 / 手动对齐三个全局热键。
        if (standalone_play_mode()) {
            if (standalone_overlay_focused()) {
                const bool hotkey = vk == g_keys.exit || vk == g_keys.play_pause ||
                                    vk == g_keys.restart || vk == g_keys.realign ||
                                    vk == g_keys.manual_align || vk == VK_ESCAPE;
                if (is_bound_lane_key(vk) || hotkey) keyq_push(vk, qpc_us(), down);
                return 1;   // 吞掉全部按键：有焦点时键盘只属于叠层
            }
            const bool hotkey = vk == g_keys.exit || vk == g_keys.realign ||
                                vk == g_keys.manual_align;
            if (hotkey) keyq_push(vk, qpc_us(), down);
            return CallNextHookEx(nullptr, code, wp, lp);
        }
        // 手动对齐时叠加层不抢焦点（通常还开着点击穿透），焦点可能停在别的窗口，
        // 因此调参按键（方向键 / Enter / Esc）必须全局记录；退出键始终全局生效。
        // 普通演奏时：操作热键仍全局入队（在聊天窗口里也能按 F9 关掉叠加层），
        // 轨道键不入队，避免在其它程序打字时触发判定。
        if (!input_target_active() && !g_manual_mode) {
            const bool hotkey = vk == g_keys.exit || vk == g_keys.play_pause ||
                                vk == g_keys.restart || vk == g_keys.realign ||
                                vk == g_keys.manual_align || (vk == VK_ESCAPE && !g_L.aligned);
            if (hotkey) keyq_push(vk, qpc_us(), down);
            return CallNextHookEx(nullptr, code, wp, lp);
        }
        // 无轨接取：盘子移动键（左/右/加速）由主循环轮询按住态读取，物理键吞掉不传给游戏
        // （游戏收到的是软件按谱面自动注入的原始音级键）；仅在游戏前台时吞，避免影响别的程序。
        if (brick_active() && !g_manual_mode && game_in_foreground() &&
            (nvk == g_keys.brick_get(studio::keys::BrickLeft) ||
             nvk == g_keys.brick_get(studio::keys::BrickRight) ||
             nvk == g_keys.brick_get(studio::keys::BrickBoost))) {
            return 1;
        }
        // 折叠映射注入时，玩家按的物理键要吞掉：判定照记（下面入队），但不让它
        // 到达游戏，否则游戏同时收到物理键 + 注入的原始键。只在游戏前台时吞，
        // 免得影响用户在别的程序里打字。
        if (fold_inject_armed() && !g_manual_mode && game_in_foreground()) {
            bool is_fold_key = false;
            if (key_groups_active()) {
                // 2K / 1K 键组：组内全部物理键都算轨道键（如 2K 的 D/S/A、K/L/;，1K 的 8 个键）
                is_fold_key = key_group_lookup(vk) >= 0;
            } else {
                for (int d = 0; d < g_fold_keys && !is_fold_key; ++d)
                    if (vk == g_keys.lane[fold_key_index(d)]) is_fold_key = true;
            }
            if (is_fold_key) {
                keyq_push(vk, qpc_us(), down);
                return 1;   // 吞掉：游戏不会收到玩家物理键，只收到注入的原始键
            }
        }
        // 普通 7 轨谱改键映射：游戏内 A S D F J K L 固定不可改；玩家按自定义轨道键时
        // 吞掉物理键，向游戏注入该轨对应的固定键（按 Z 发 A），事件照常入队给叠层判定。
        if (!g_manual_mode && remap_key_filter(vk, down)) return 1;
        keyq_push(vk, qpc_us(), down);
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

// ---------------------------------------------------------------- 自动弹奏注入
// 注入的唯一入口，两道闸任一不满足直接返回:
//   闸一 g_auto_play（功能开关）；闸二 consent_valid（留痕 + 文案哈希 + 版本 + 未撤销）。
// 判定走 demo 路径按谱面时刻喂入，这里只把对应轨道键发给游戏窗口（SendInput）。
bool auto_play_armed() {
    return g_auto_play && studio::consent_valid(g_consent);
}

// 注入总闸：自动弹奏 或 多键折叠映射，二者都要有效授权。
// 两者都不需要时 inject_key 直接返回——这是双闸之外的统一兜底。
inline bool injection_allowed() {
    return auto_play_armed() || fold_inject_armed() || brick_inject_armed();
}

extern FILE* g_log;   // 运行日志（定义在下方；注入失败时写入）

// 需要 KEYEVENTF_EXTENDEDKEY 的扩展键：方向键 / Home/End/PgUp/PgDn/Insert/Delete
constexpr int kExtendedKeys[] = {VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT, VK_HOME,
                                 VK_END, VK_PRIOR, VK_NEXT, VK_INSERT, VK_DELETE};
bool is_extended_key(int vk) {
    for (int k : kExtendedKeys)
        if (vk == k) return true;
    return false;
}

// 真正的 SendInput 出口。按下必须过闸；松开绕过闸，避免授权中途失效时卡键。
void inject_key_raw(int vk, bool down) {
    if (vk <= 0) return;
    const UINT scan = MapVirtualKeyW((UINT)vk, MAPVK_VK_TO_VSC);
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = (WORD)vk;
    in.ki.wScan = (WORD)scan;
    in.ki.dwFlags = (down ? 0 : KEYEVENTF_KEYUP);
    if (is_extended_key(vk)) in.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    if (SendInput(1, &in, sizeof(INPUT)) == 0) {
        // 目标进程完整性级别更高（管理员权限）时会被系统静默拦截：记录日志并限流，避免刷屏
        static int warned = 0;
        if (g_log && warned < 20) {
            ++warned;
            fprintf(g_log, "inject: SendInput failed vk=0x%02X down=%d err=%lu%s\n",
                    (unsigned)vk, (int)down, (unsigned long)GetLastError(),
                    warned == 20 ? " (further failures suppressed)" : "");
            fflush(g_log);
        }
        return;
    }
    // 记录本软件注入造成的按键按下态：移动键与注入键重合（如移动键 = A/D、游戏原键也是 A/D）时，
    // 该键的 GetAsyncKeyState 会因注入而为“按下”，不能当成玩家在按移动键。
    if (vk > 0 && vk < 256) g_inj_key_down[vk] = down;
}

void inject_key(int vk, bool down) {
    if (!injection_allowed()) return;
    inject_key_raw(vk, down);
}

bool g_auto_injected[kLanes] = {};   // 每条轨道注入按下态，防止重复投递
void auto_press(int lane) {
    if (!auto_play_armed() || lane < 0 || lane >= kLanes) return;
    if (g_auto_injected[lane]) return;
    // 未对齐游戏时不注入：此时由叠加层按谱面音色采样发声，注入既无法保证命中
    // 正确键位，也会与叠加层采样叠成双声。
    if (!g_L.aligned) return;
    // 目标不在前台时不注入：SendInput 会打到当前前台窗口（浏览器/聊天框等）。
    // 主循环检测到前台切走会自动暂停自动弹奏并松开已按键；这里再兜一道。
    if (!game_in_foreground()) return;
    g_auto_injected[lane] = true;
    // 游戏内轨道键固定为 A S D F J K L；自定义键位只影响玩家按什么键，注入始终发固定键
    inject_key(studio::keys::kGameLaneKeys[lane], true);
}
void auto_release(int lane) {
    // 松开不做授权判断：授权撤销 / 曲终时也必须把已按下的键放掉。
    if (lane < 0 || lane >= kLanes) return;
    if (!g_auto_injected[lane]) return;
    g_auto_injected[lane] = false;
    inject_key_raw(studio::keys::kGameLaneKeys[lane], false);
}

void remap_release_all() {
    for (int l = 0; l < kLanes; ++l) {
        if (!g_remap_down[l]) continue;
        g_remap_down[l] = false;
        inject_key_raw(studio::keys::kGameLaneKeys[l], false);
    }
}
void fold_release_injected(int disp);   // 多键折叠：松开某显示轨已注入的键（下方定义）
void brick_reset();                     // 无轨接取：重开一局（下方定义）
void brick_release_all_injected();      // 无轨接取：松开全部已注入原键（下方定义）
// 多键折叠注入状态定义在下方折叠注入区；auto_release_all 兜底清空时也要用到。
extern unsigned int g_fold_injected_mask[kLanes];  // 每显示轨实际注入的原始音级掩码
extern bool g_lane_injected[kLanes];               // 原始音级当前是否处于按下态
extern int  g_lane_owner[kLanes];                  // 当前按下态归属的显示轨
void auto_release_all() {
    for (int l = 0; l < kLanes; ++l) auto_release(l);
    remap_release_all();             // 普通 7 轨改键映射注入的固定键也一并松开
    brick_release_all_injected();    // 无轨接取自动发键残留也一并松开
    for (int d = 0; d < kLanes; ++d) {
        fold_release_injected(d);
        g_unit_idx[d] = -1;
        g_unit_step[d] = 0;
    }
    for (int l = 0; l < kLanes; ++l) {
        g_fold_injected_mask[l] = 0;
        g_lane_injected[l] = false;
        g_lane_owner[l] = -1;
    }
}

// ---- 多键折叠注入（按命中音级）-----------------------------
// 玩家按显示轨 d 的物理键，命中该轨上的音符后：
//   1) 吞掉物理键（key_proc 里 return 1，不让它到达游戏）
//   2) 只按命中的原始音级注入游戏键（"按 D 发 A"，不是"按 D 发 A+S"）
// 同一显示轨上同刻有多个原始音时才一起发；松开只释放实际发出的键。
constexpr i64 kFoldChordUs = 15000;              // 与编译期同刻归并阈值一致
unsigned int g_fold_injected_mask[kLanes] = {};  // 每显示轨实际注入的原始音级掩码
// 原始音级注入状态跨显示轨协调：折叠后相邻显示轨可能命中同一个原始音
//（2k 只有两条显示轨交替，同音连按尤其常见）。若该键仍处于按下态就直接再
// KEYDOWN，游戏会把这次按下吞掉，随后旧显示轨松手又把键放掉，表现为漏音。
bool g_lane_injected[kLanes] = {};
int  g_lane_owner[kLanes] = {-1, -1, -1, -1, -1, -1, -1};   // 当前按下态归属的显示轨

void fold_inject_lanes(int disp, const int* lanes, int cnt, bool down) {
    if (disp < 0 || disp >= kLanes) return;
    unsigned int& mask = g_fold_injected_mask[disp];

    if (!down) {
        for (int lane = 0; lane < kLanes; ++lane) {
            const unsigned int bit = 1u << lane;
            if (!(mask & bit)) continue;
            inject_key_raw(studio::keys::kGameLaneKeys[lane], false);  // 游戏固定键，授权失效也必须松开
            g_lane_injected[lane] = false;
            if (g_lane_owner[lane] == disp) g_lane_owner[lane] = -1;
            mask &= ~bit;
        }
        return;
    }

    if (!fold_inject_armed() || mask != 0) return;
    if (!game_in_foreground()) return;   // 目标不在前台：不注入，避免打到别的窗口
    for (int i = 0; i < cnt; ++i) {
        const int lane = lanes[i];
        if (lane < 0 || lane >= kLanes) continue;
        const unsigned int bit = 1u << lane;
        if (mask & bit) continue;
        if (g_lane_injected[lane]) {
            // 该原始键还被另一条显示轨按着（长按未到松手时刻 / 同帧切换）：
            // 先补一次 KEYUP 再 KEYDOWN 形成完整的新按下，并把所有权转给本显示轨，
            // 旧显示轨之后松手不会再误放这个键。
            const int old = g_lane_owner[lane];
            if (old >= 0 && old < kLanes) {
                g_fold_injected_mask[old] &= ~bit;
                g_press_lanes_mask[old] &= ~bit;   // 旧显示轨不再持有该音，暂停恢复时不会抢回
            }
            inject_key_raw(studio::keys::kGameLaneKeys[lane], false);
        }
        // 游戏固定轨道键（A S D F J K L）：改绑只影响玩家按键，不改游戏键位
        inject_key(studio::keys::kGameLaneKeys[lane], true);
        g_lane_injected[lane] = true;
        g_lane_owner[lane] = disp;
        mask |= bit;
    }
}

void fold_release_injected(int disp) {
    if (disp < 0 || disp >= kLanes) return;
    if (g_fold_injected_mask[disp]) fold_inject_lanes(disp, nullptr, 0, false);
}

// 并轨内部自动切换到下一个原始音：先放旧键，再按新键。
void fold_switch_lanes(int disp, const int* lanes, int cnt) {
    fold_release_injected(disp);
    fold_inject_lanes(disp, lanes, cnt, true);
}

// 取合并单元中从 step 开始、同一原始时刻（±15ms）的全部音级。
int fold_unit_group_lanes(const FoldUnit& u, size_t step, int* out) {
    if (step >= u.ats.size()) return 0;
    const i64 at0 = u.ats[step];
    int cnt = 0;
    for (size_t k = step; k < u.ats.size() && u.ats[k] <= at0 + kFoldChordUs; ++k) {
        const int lane = u.lanes[k];
        bool seen = false;
        for (int j = 0; j < cnt; ++j) if (out[j] == lane) { seen = true; break; }
        if (!seen) out[cnt++] = lane;
    }
    return cnt;
}

// ---------------------------------------------------------------- 判定

enum Grade { kPerfect = 0, kGreat, kGood, kMiss, kGradeCount };
const wchar_t* const kGradeText[kGradeCount] = {L"PERFECT", L"GREAT", L"GOOD", L"MISS"};
const Color kGradeColor[kGradeCount] = {
    rgba(255, 255, 236, 150), rgba(255, 150, 240, 190),
    rgba(255, 170, 205, 255), rgba(255, 255, 120, 120),
};

struct Fx {
    int lane;
    int grade;
    i64 t0;
};

// --key-at=<ms>:<token>[:<hold_ms>],...：调试用，在会话内指定时刻向判定队列投递一次合成
// 按下 + 抬起（和钩子写入的是同一个队列、同一套分发；不验证钩子收键本身）。
// 可选的第 3 段是按住时长（默认 45ms），用于模拟「旧键还没松开就按新键」的重叠按键。
struct TestKey {
    i64 at_ms = 0;
    int vk = 0;
    i64 hold_ms = 45;
    bool down_sent = false;
    bool up_sent = false;
    i64 up_at_ms = 0;
};

struct App {
    Chart     chart;
    std::wstring rating_key;   // 当前谱面的评分键（文件主干，与曲库 / ratings.txt 一致）
    Surface   sf;
    Font*     f_title = nullptr;
    Font*     f_sub   = nullptr;
    Font*     f_key   = nullptr;
    Font*     f_combo = nullptr;
    Font*     f_tiny  = nullptr;
    Font*     f_grade = nullptr;
    Font*     f_num   = nullptr;   // 键帽大数字
    Font*     f_note  = nullptr;   // 音符里的数字
    Font*     f_note_s  = nullptr; // 合并长条内“糖葫芦”小音符的数字（纵向）
    Font*     f_badge = nullptr;   // 键帽下方字母胶囊
    // 布谷快跑对齐游戏后收起为紧凑卡片时的字号（随卡片几何一起缩，避免大圆配小字 / 小圆配大字）
    Font*     f_note_h  = nullptr;
    Font*     f_note_s_h = nullptr;   // 合并长条内小音符的数字（布谷快跑卡片）
    Font*     f_num_h   = nullptr;
    Font*     f_grade_h = nullptr;
    Font*     f_badge_h = nullptr;
    Font*     f_tiny_h  = nullptr;   // 键帽唱名

    std::vector<unsigned char> judged;
    std::vector<unsigned char> holding;      // 1 = 头部已命中、正在按住，等松手或走完
    // 与 chart.notes 等长：>=0 表示该音符是运行时压缩出来的“合并长条”，值为 g_fold_units 下标；
    // -1 = 普通音符（含未压缩的合并组成员）。绘制层据此在长条内串上原音符小圆（糖葫芦）。
    std::vector<int> merged_bar;
    std::vector<signed char>   head_grade;   // 头部档位，长按结算时"取头部档位"要用
    bool  held[kLanes] = {false, false, false, false, false, false, false};
    i64   press_t[kLanes] = {0, 0, 0, 0, 0, 0, 0};
    std::vector<Fx> fx;

    i64    start = 0;         // 会话（或再开一局）的墙钟起点：--exit-after / --key-at 用
    i64    run_t0 = 0;        // 当前这段播放开始的墙钟时刻
    double played_us = 0.0;   // 之前各段已播放的谱面时间（已乘 speed）；暂停/等待时保留
    bool   running = false;   // true = 音符正在滚动并判定；false = 等待开始 / 已暂停 / 已结束
    bool   paused = false;    // true = 由「播放 / 暂停」键暂停：保留 held/holding，恢复后续算余量
    bool   finished = false;
    bool   panel = true;
    bool   click_through = false;
    bool   demo = false;         // 内部演示：按谱面时刻喂判定，不注入任何输入
    bool   want_align = true;    // 启动时尝试对齐游戏（--no-align 关掉）
    bool   hud = true;           // 标题/性能/得分/底部提示（设置页「演奏 HUD」；--hud=0 关）
    double speed = 1.0;          // 时间倍率（只影响曲子推进，不影响下落视觉时长）
    i64    exit_after_ms = 0;    // >0 时到点自动退出，方便脚本化跑一遍再读日志
    i64    freeze_at = -1;       // >=0 时把曲子钉在此刻（逐像素核对渲染用）
    i64    demo_cut_us = 0;      // 演示里让长条提前这么多微秒松手，用来验证 GREAT/MISS 分支
    i64    demo_off_us = 0;      // 演示里统一晚这么多微秒按下，用来对比两档窗口的差别
    std::vector<TestKey> test_keys;   // --key-at= 的合成按键计划（调试）

    double judge_ms  = 0.0;
    double visual_ms = 0.0;

    int combo = 0, max_combo = 0, score = 0;
    int count[kGradeCount] = {0, 0, 0, 0};
    int long_n = 0, hold_full = 0, hold_cut = 0;   // 长按统计：总条数 / 按满 / 提前松手

    bool   dirty_bg = true;       // 静态层需要重烘（换谱 / 底板开关变化）
    double bake_us[3] = {0};      // 首次烘焙 / 每帧烘焙累计 / 次数
    int    bakes = 0;

    double sec_us[6] = {0};       // 背景拷贝/音符/特效/文字/结算 的累计耗时
    int    frames = 0;

    // 绩效
    double work_ms[240] = {0};
    int    work_n = 0;
    int    work_i = 0;
    double p50 = 0, p99 = 0;
    int    fps = 0;
    i64    fps_t0 = 0;
    int    fps_n = 0;
    double ulw_ms = 0, draw_ms = 0;
};

App g_app;
bool g_focus_paused = false;   // 自动弹奏因目标窗口失去前台而自动暂停（回到游戏后自动续播）
size_t g_miss_scan = 0;        // sweep_miss 游标：at 已越过 MISS 线的音符不再重复扫描
size_t g_demo_scan = 0;        // 演示 / 自动弹奏游标：按 at 升序只推进新到时刻的音符
std::vector<size_t> g_holding_idx[kLanes];   // 每显示轨当前 holding 的音符下标缓存（holding_end 用）

bool demo_active() { return g_app.demo; }

// 原子替换绘制表面：先在临时对象上建好新 DIB，成功后再释放旧表面并接管。
// 失败时旧表面保持可用（返回 false），避免 bits/bg_bits 为空还继续渲染导致空指针崩溃。
bool replace_surface(HWND hwnd, int w, int h) {
    Surface next;
    if (!next.create(hwnd, w, h)) {
        next.destroy_all();
        return false;
    }
    g_app.sf.destroy_all();
    g_app.sf = next;
    return true;
}

// 当前实际用于显示/判定的轨道数：跟弹界面跟随谱面折叠键数（自动弹奏折叠谱
// 同样按折叠轨下落）；只有内部演示模式按原始 7 轨直通。
inline int display_keys() {
    return g_app.demo ? kLanes : g_fold_keys;
}
inline bool display_folded() { return display_keys() < kLanes; }

// 显示轨 disp 的屏幕 x：
//   - 已对齐：落在实测 7 轨位置；折叠谱落在玩家物理键所在槽位（4K → D F J K），
//     提示条正好压在玩家要按的游戏键帽上。
//   - 未对齐：n 条显示轨以当前窗口中线水平居中（窗口尺寸不变；n=7 时与设计 cx0 重合）。
float display_cx(int disp) {
    if (!g_L.aligned) {
        const float center = (float)g_L.win_w * 0.5f;
        return center + ((float)disp - ((float)display_keys() - 1.0f) * 0.5f) * g_L.spacing;
    }
    return lane_cx(display_folded() ? fold_key_index(disp) : disp);
}

// 活动 n 轨深色底板左右边界（仅已对齐且 n<7 时使用）：
// 贴合当前 n 条活动显示轨的实测槽位（4K → D..K），左右各留半个轨距 + 6px 边距，
// 比轨格分界线多伸入相邻未使用轨 6px。g_L.panel_l/r 仍保持 7 轨完整底板范围
// （供外层浅色底板与贯穿全宽的五线谱横线使用）。
void active_panel_bounds(float* l, float* r) {
    const int n     = display_keys();
    const int first = display_folded() ? fold_key_index(0) : 0;
    const int last  = first + n - 1;
    if (l) *l = g_L.cx0 + g_L.spacing * ((float)first - 0.5f) - 6.0f;
    if (r) *r = g_L.cx0 + g_L.spacing * ((float)last + 0.5f) + 6.0f;
}

// 显示轨的轨道颜色下标：折叠后随该轨对应的物理键取 7k 按键色（4k → 黄红紫青蓝），
// 与编辑页轨道预览 / 事件表胶囊保持一致；普通谱即原始音级。
inline int display_color_index(int disp) {
    return display_folded() ? fold_view_color(disp, display_keys()) : disp;
}

// 布谷快跑（fold: 2 + fold_style: horizontal）：左侧两键竖排、音符从右向左横移。
// 仅影响绘制几何；判定、按键映射（F/J）与注入仍走折叠显示轨逻辑。
inline bool horizontal_active() {
    return !g_app.demo && g_fold_horiz && g_fold_keys == 2;
}
// 键组激活：折叠谱 1K / 2K 走设置页的键组绑定（2K 不分横向与竖向：布谷快跑与竖向2K 通用；
// 1K 用「1K 按键绑定」）。其它折叠键数（3–6）与 7 键普通谱仍走 7 轨 lane 键。
inline bool key_groups_active() {
    return !g_app.demo && (g_fold_keys == 1 || g_fold_keys == 2);
}
// 显示轨 disp 对应的激活键组下标：2K → 0/1（F 轨 / J 轨）；1K → 2（单轨）；无返回 -1。
inline int group_for_disp(int disp) {
    if (!key_groups_active() || disp < 0) return -1;
    if (g_fold_keys == 2) return disp < studio::keys::HorizLaneCount ? disp : -1;
    return disp == 0 ? studio::keys::Group1K : -1;
}
// 键组查询：只有激活键组内的键算轨道键（键组是权威键表，不回退到 7 轨 lane 键）；
// 返回组下标（0/1/2）；*disp_out 写显示轨（2K：0/1，1K：0），*slot_out 写组内槽位。
inline int key_group_lookup(int vk, int* disp_out, int* slot_out) {
    if (!key_groups_active() || vk <= 0) return -1;
    const int g_first = (g_fold_keys == 2) ? 0 : studio::keys::Group1K;
    const int g_num   = (g_fold_keys == 2) ? studio::keys::HorizLaneCount : 1;
    for (int g = g_first; g < g_first + g_num; ++g) {
        const int n = g_keys.group_count(g);
        for (int s = 0; s < n; ++s) {
            if (g_keys.group_key(g, s) == vk) {
                if (disp_out) *disp_out = (g_fold_keys == 2) ? g : 0;
                if (slot_out) *slot_out = s;
                return g;
            }
        }
    }
    return -1;
}

// 普通 7 轨改键映射（按 Z 发 A）是否可生效：跟弹滚动中、非折叠普通谱、非演示、
// 非自动弹奏、非手动对齐、已取得有效风险告知授权（改绑属于截获按键输入），
// 且目标游戏窗口确实在前台（SendInput 会发给前台窗口）。
// 未授权时自定义键一律不拦截，按键盘原生输入透传。
// 未对齐独立演奏（桌面叠层自己当界面）：手动对齐（调参按键全局记录但不吞键）、
// 演示模式（自动喂判定）与已对齐游戏不适用。
bool standalone_play_mode() {
    return !g_L.aligned && !g_manual_mode && !demo_active();
}
// 未对齐独立演奏且叠层位于前台（拥有键盘焦点）：只有此时才拦截全部按键。
bool standalone_overlay_focused() {
    if (!standalone_play_mode()) return false;
    const HWND hwnd = g_overlay_hwnd;
    return hwnd && IsWindow(hwnd) && GetForegroundWindow() == hwnd;
}

// 是否为本局绑定的轨道键：2K/1K 走激活键组；其余（含折叠 3–6K / 普通 7K）走显示轨物理键。
bool is_bound_lane_key(int vk) {
    if (key_groups_active()) return key_group_lookup(vk) >= 0;
    const int nkeys = display_keys();
    for (int l = 0; l < nkeys; ++l) {
        const int physIdx = display_folded() ? fold_key_index(l) : l;
        if (vk == g_keys.lane[physIdx]) return true;
    }
    return false;
}

// 普通 7 轨改键映射（按 Z 发 A）是否可生效：跟弹滚动中、非折叠普通谱、非演示、
// 非自动弹奏、非手动对齐、已取得有效风险告知授权（改绑属于截获按键输入），
// 且目标游戏窗口确实在前台（SendInput 会发给前台窗口）。
// 未授权时自定义键一律不拦截，按键盘原生输入透传。
bool remap_armed() {
    return !g_app.demo && !g_manual_mode && !auto_play_armed() &&
           studio::consent_valid(g_consent) &&
           g_app.running && !g_app.finished && !display_folded() && game_in_foreground();
}

// 普通 7 轨改键映射：游戏内 A S D F J K L 固定不可改，设置页改绑只是玩家按键映射。
// 玩家按自定义轨道键时：吞掉物理键并注入该轨固定游戏键（按 Z 发 A），事件照常入队判定。
// 返回 true = 已处理且物理键需吞掉；false = 不属于映射范围，交回原有透传/折叠流程。
bool remap_key_filter(int vk, bool down) {
    int fixed = 0;
    const int lane = studio::remap_lane_for_key(g_keys, vk, &fixed);
    if (lane < 0) return false;              // 非自定义轨道键（默认键 / 动作键 / 未绑定键）
    if (g_remap_down[lane]) {
        // 之前已由映射按下：自动重复的 down 只入队不重复注入；up 同步释放固定键
        if (!down) {
            g_remap_down[lane] = false;
            inject_key_raw(fixed, false);
        }
        keyq_push(vk, qpc_us(), down);
        return true;
    }
    if (!down) return false;                 // 未映射过的抬起不拦截
    if (!remap_armed()) return false;
    g_remap_down[lane] = true;
    inject_key_raw(fixed, true);
    keyq_push(vk, qpc_us(), true);
    return true;
}

struct HGeom {
    float key_x = 80.0f;       // 判定点（键帽圆心）x
    float row_y[2] = {300.0f, 420.0f};   // 上键 / 下键圆心 y
    float row_gap = 120.0f;    // 两键圆心纵向间距
    float key_r = 32.0f;
    float note_r = 22.0f;
    float scale = 1.0f;        // 相对对齐实测键帽的元素缩放
    float k = 1.0f;            // 设计单位系数：字号 / 线宽 / 内边距 / 字母胶囊
    bool  card = false;        // 对齐游戏后：收起为居中的浮动面板，不再铺满整个窗口
    float panel_l = 0.0f, panel_r = 0.0f, panel_t = 0.0f, panel_b = 0.0f;
    double ppu = 0.3;          // px / us（横向）
};
HGeom horiz_geom() {
    // 识别（对齐）游戏成功后按参考样式整体缩小：布谷快跑不再铺满窗口，
    // 而是收成一块居中的浮动面板（纵向中心 43% 窗口，宽度由竖向行程决定），
    // 键帽 / 音符 / 字号 / 两行间距按实测尺寸的一半（回到设计比例），
    // 音符只在面板内部从右向左滑。
    constexpr float kCardScale   = 0.50f;
    constexpr float kCardCenterY = 0.43f;
    HGeom h;
    if (g_L.aligned) {
        h.card   = true;
        h.scale  = kCardScale;
        h.key_r  = std::max(12.0f, g_L.key_r * h.scale);
        h.k      = std::max(0.35f, g_L.k * h.scale);
        h.note_r = std::max(8.0f, g_L.note_r * h.scale);
        // 与竖向端统一：横向进场行程 = 竖向的 (判定行 - 进场顶端)，
        // 像素/时间比例也沿用竖向的 ppu。这样同一首歌横竖两版音符间距、
        // 长按拖尾长度、提前看到的时间完全一致；面板宽度随行程收窄并居中。
        const float travel_px = std::max(g_L.cy - g_L.top_y, h.key_r * 2.0f);
        const float left_pad  = h.key_r + 10.0f * h.k;
        const float pw = std::min((float)g_L.win_w, travel_px + left_pad);
        h.panel_l = ((float)g_L.win_w - pw) * 0.5f;
        h.panel_r = h.panel_l + pw;
        h.row_gap = std::max(g_L.spacing * h.scale, h.key_r * 2.0f + 24.0f * h.k);
        const float center_y = (float)g_L.win_h * kCardCenterY;
        h.row_y[0] = center_y - h.row_gap * 0.5f;
        h.row_y[1] = center_y + h.row_gap * 0.5f;
        h.panel_t = h.row_y[0] - h.key_r - 12.0f * h.k;
        h.panel_b = h.row_y[1] + h.key_r + 22.0f * h.k;   // 含下键字母胶囊
        h.key_x   = h.panel_l + left_pad;
        h.ppu     = (double)g_L.ppu;
        return h;
    }
    // 未对齐（独立设计窗口）：沿用窗口内铺开的设计尺寸
    h.key_r = std::max(14.0f, g_L.key_r);
    h.k     = g_L.k;
    const float usable_h = std::max(h.key_r * 2.0f + 20.0f,
                                    (float)g_L.win_h - g_L.top_y - 84.0f);
    h.row_gap = std::max(g_L.spacing, h.key_r * 2.0f + 14.0f);
    if (h.row_gap > usable_h * 0.62f) h.row_gap = usable_h * 0.62f;
    if (h.row_gap < h.key_r * 2.0f + 6.0f) h.row_gap = h.key_r * 2.0f + 6.0f;
    const float center_y = g_L.top_y + usable_h * 0.5f;
    h.row_y[0] = center_y - h.row_gap * 0.5f;
    h.row_y[1] = center_y + h.row_gap * 0.5f;
    h.key_x = h.key_r + 28.0f;
    if (h.key_x > (float)g_L.win_w * 0.32f)
        h.key_x = std::max(h.key_r + 8.0f, (float)g_L.win_w * 0.32f);
    h.note_r  = std::max(10.0f, g_L.note_r);
    h.panel_l = 0.0f;
    h.panel_r = (float)g_L.win_w;
    h.panel_t = h.row_y[0] - h.row_gap * 0.5f - 12.0f;
    h.panel_b = h.row_y[1] + h.row_gap * 0.5f + 12.0f;
    h.ppu = (double)g_L.ppu;   // 与竖向端同一比例（px / µs）
    return h;
}

// 字体按布局缩放重建：对齐游戏后键帽半径变大（32 → 53 这类），
// 音符里的数字与判定文字要跟着大，HUD 的固定文字不跟着变。
// 合并长条（糖葫芦）里原音符小圆的缩放：半径 = 音头半径 × 此比例（小一号）。
constexpr float kMergeInnerScale = 0.66f;
FontFamily* g_fam = nullptr;

void build_fonts() {
    Font** all[] = {&g_app.f_title, &g_app.f_sub,   &g_app.f_key,  &g_app.f_combo,
                    &g_app.f_tiny,  &g_app.f_grade, &g_app.f_num,  &g_app.f_note,
                    &g_app.f_note_s, &g_app.f_badge, &g_app.f_note_h, &g_app.f_note_s_h,
                    &g_app.f_num_h, &g_app.f_grade_h, &g_app.f_badge_h, &g_app.f_tiny_h};
    for (Font** p : all) {
        delete *p;
        *p = nullptr;
    }
    if (!g_fam) {
        FontFamily* ff = new FontFamily(L"Microsoft YaHei UI");
        if (!ff->IsAvailable()) {
            delete ff;
            WCHAR nm[LF_FACESIZE] = {};
            FontFamily::GenericSansSerif()->GetFamilyName(nm);
            ff = new FontFamily(nm, nullptr);
        }
        g_fam = ff;
    }
    const float k = g_L.k;
    g_app.f_title = new Font(g_fam, 15.0f, FontStyleBold, UnitPixel);
    g_app.f_sub   = new Font(g_fam, 11.0f, FontStyleRegular, UnitPixel);
    g_app.f_tiny  = new Font(g_fam, 10.5f, FontStyleRegular, UnitPixel);
    g_app.f_combo = new Font(g_fam, 36.0f, FontStyleBold, UnitPixel);
    g_app.f_key   = new Font(g_fam, 16.0f * k, FontStyleBold, UnitPixel);
    g_app.f_grade = new Font(g_fam, 11.0f * k, FontStyleBold, UnitPixel);
    g_app.f_num   = new Font(g_fam, 25.0f * k, FontStyleBold, UnitPixel);
    g_app.f_note  = new Font(g_fam, 21.0f * k, FontStyleBold, UnitPixel);
    g_app.f_note_s = new Font(g_fam, 21.0f * k * kMergeInnerScale, FontStyleBold, UnitPixel);
    g_app.f_badge = new Font(g_fam, 10.0f * k, FontStyleBold, UnitPixel);
    // 布谷快跑对齐游戏后的元素基准缩放（与 horiz_geom 的 kCardScale 保持一致）
    const float kh = k * (g_L.aligned ? 0.50f : 1.0f);
    g_app.f_note_h  = new Font(g_fam, 21.0f * kh, FontStyleBold, UnitPixel);
    g_app.f_note_s_h = new Font(g_fam, 21.0f * kh * kMergeInnerScale, FontStyleBold, UnitPixel);
    g_app.f_num_h   = new Font(g_fam, 25.0f * kh, FontStyleBold, UnitPixel);
    g_app.f_grade_h = new Font(g_fam, 11.0f * kh, FontStyleBold, UnitPixel);
    g_app.f_badge_h = new Font(g_fam, 10.0f * kh, FontStyleBold, UnitPixel);
    g_app.f_tiny_h  = new Font(g_fam, 10.5f * kh, FontStyleRegular, UnitPixel);
}

void free_fonts() {
    Font** all[] = {&g_app.f_title, &g_app.f_sub,   &g_app.f_key,  &g_app.f_combo,
                    &g_app.f_tiny,  &g_app.f_grade, &g_app.f_num,  &g_app.f_note,
                    &g_app.f_note_s, &g_app.f_badge, &g_app.f_note_h, &g_app.f_note_s_h,
                    &g_app.f_num_h, &g_app.f_grade_h, &g_app.f_badge_h, &g_app.f_tiny_h};
    for (Font** p : all) {
        delete *p;
        *p = nullptr;
    }
    delete g_fam;
    g_fam = nullptr;
}

// 重新对齐（F5）：必须先把窗口藏起来再抓图，否则抓到的是自己画的轨道和键帽
GameGeom g_game;                 // 最近一次对齐结果的快照（打日志用）
std::string g_align_why;         // 对齐失败的原因（打日志用）
FILE* g_log = nullptr;           // 运行日志（对齐跟踪也用；run_gui 里打开）
i64   g_next_poll_us = 0;        // 游戏窗口几何轮询节拍
i64   g_next_align_try_us = 0;   // 自动重试对齐的节拍
constexpr int kAutoAlignRetryMax = 5;  // 未对齐时最多自动重试 5 次，之后等玩家手动对齐
int   g_align_retry_n = 0;       // 已用掉的自动重试次数（成功后清零）
bool  g_align_gave_up = false;   // 重试用尽：停止自动重试，界面提示玩家手动按对齐键
bool  g_aligned_by_manual = false;   // 当前贴合来自保存的手动档（或刚手动保存）

// ---- 手动对齐（兜底）：键帽大小 / 位置 / 间距，保存到 settings.ini [align] ----
bool  g_manual_mode = false;     // true = 正在手动微调（全屏贴游戏，按键只给调参用）
GameGeom g_manual_frame;         // 进入手动对齐时的游戏客户区
Layout   g_manual_prev_L;        // 进入前的布局/窗口位置：Esc 放弃时还原
GameGeom g_manual_prev_game;
bool   g_manual_prev_transparent = false;
RECT   g_manual_prev_rect{};
int    g_manual_sel = 0;         // 0 大小 / 1 X / 2 Y / 3 间距
int    g_manual_drag = -1;       // 正在拖动的滑块行号（-1 = 未拖动）
std::wstring g_manual_msg;       // 顶部临时提示（保存成功 / 找不到窗口等）
i64    g_manual_msg_until = 0;
std::wstring g_manual_save_err;  // 面板内保存失败原因

void set_manual_notice(const std::wstring& s) {
    g_manual_msg = s;
    g_manual_msg_until = qpc_us() + 2500000;
}

// ---- 未对齐独立打谱的按键采样发声 ----
// 仅识别失败（未对齐游戏）且真正在演奏（含未对齐时的自动弹奏）才出声；
// 已对齐游戏 / 手动对齐 / 演示一律静音，绝不与游戏声音叠加。
// 未对齐自动弹奏不向游戏注入按键，声音完全由这里播放。
inline bool lane_sound_on() {
    return lane_sound_enabled(g_L.aligned, g_manual_mode, g_app.demo);
}

// 开播前预先打开音频输出并加载采样，避免第一下按键才初始化带来起音延迟
void lane_sound_prepare() {
    if (!lane_sound_on()) {
        if (g_log) {
            fprintf(g_log, "lane-sound: silent (aligned=%d manual=%d demo=%d auto_play=%d)\n",
                    (int)g_L.aligned, (int)g_manual_mode, (int)g_app.demo,
                    (int)auto_play_armed());
            fflush(g_log);
        }
        return;
    }
    g_lane_sound.set_instrument(g_app.chart.instrument);   // 按键发声跟随谱面音色（竖笛 / 吉他）
    if (!g_app.running || g_lane_sound.ready()) return;
    if (g_lane_sound.open()) {
        if (g_log) {
            fprintf(g_log, "lane-sound: sample out ready (unaligned standalone play)\n");
            fflush(g_log);
        }
    } else if (g_log) {
        fprintf(g_log, "lane-sound: audio open failed err=%d\n", g_lane_sound.last_error());
        fflush(g_log);
    }
}

// 切换点击穿透（WS_EX_TRANSPARENT）：手动对齐进入/退出时保持一致
void set_overlay_click_through(bool on) {
    HWND hwnd = g_overlay_hwnd;
    if (!hwnd) return;
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    const bool has = (ex & WS_EX_TRANSPARENT) != 0;
    if (has == on && g_app.click_through == on) return;
    if (on) ex |= WS_EX_TRANSPARENT;
    else    ex &= ~(LONG_PTR)WS_EX_TRANSPARENT;
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex);
    g_app.click_through = on;
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
}

// 未对齐独立演奏：主动把叠层提到前台并取得键盘焦点，避免每次都要先用鼠标点一下。
// 焦点被系统拒绝或被切走时仍由钩子全局捕获绑定键，判定照常可用且不漏到后方程序。
void focus_overlay_if_standalone() {
    HWND hwnd = g_overlay_hwnd;
    if (!hwnd || g_L.aligned || g_manual_mode) return;
    if (GetForegroundWindow() == hwnd) {
        SetFocus(hwnd);
        return;
    }
    const HWND fg = GetForegroundWindow();
    const DWORD fg_tid = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    const DWORD my_tid = GetCurrentThreadId();
    const bool attached = (fg_tid && fg_tid != my_tid &&
                           AttachThreadInput(my_tid, fg_tid, TRUE) != 0);
    ShowWindow(hwnd, SW_SHOW);
    BringWindowToTop(hwnd);
    SetForegroundWindow(hwnd);
    if (GetForegroundWindow() != hwnd) SwitchToThisWindow(hwnd, TRUE);
    SetFocus(hwnd);
    if (attached) AttachThreadInput(my_tid, fg_tid, FALSE);
}

// 手动档按当前客户区尺寸换算：高度等比缩放，水平按客户端中心守恒（带鱼屏只改宽时键距不拉伸）。
bool make_manual_geom(const GameGeom& frame, const studio::ManualAlign& ma, GameGeom* out) {
    if (!studio::manual_align_valid(ma)) return false;
    GameGeom gg = frame;
    const float s = (float)frame.h / (float)ma.client_h;
    gg.cx0     = (float)frame.w * 0.5f + (ma.cx0 - (float)ma.client_w * 0.5f) * s;
    gg.cy      = ma.cy * s;
    gg.spacing = ma.spacing * s;
    gg.key_r   = ma.key_r * s;
    gg.ok      = true;
    if (out) *out = gg;
    return true;
}

// 把一份几何真正贴到游戏客户区（重建表面与字体）。
// 返回 false 时保留原布局与旧表面不变（调用方按对齐失败处理）。
bool adopt_game_layout(const GameGeom& gg) {
    HWND hwnd = g_app.sf.hwnd;
    if (!hwnd) {
        apply_game_layout(gg);
        g_game = gg;
        return true;
    }
    const Layout prev_L = g_L;
    const GameGeom prev_game = g_game;
    apply_game_layout(gg);
    if (!replace_surface(hwnd, g_L.win_w, g_L.win_h)) {
        g_L = prev_L;
        g_game = prev_game;
        if (g_log) {
            fprintf(g_log, "surface: rebuild failed for %dx%d, keeping previous surface\n",
                    gg.w, gg.h);
            fflush(g_log);
        }
        return false;
    }
    SetWindowPos(hwnd, HWND_TOPMOST, gg.x, gg.y, g_L.win_w, g_L.win_h, SWP_NOACTIVATE);
    build_fonts();
    if (g_click_through_pref) set_overlay_click_through(true);
    g_app.dirty_bg = true;
    g_game = gg;
    return true;
}

bool realign_now(GameGeom* out, bool hide_on_fail = false) {
    HWND hwnd = g_app.sf.hwnd;
    // 已对齐态才需要先藏起自己：叠加层铺满游戏客户区，不藏会抓到自己的键帽/面板。
    // 未对齐态叠加层按设计尺寸显示、抓屏排除分层窗口，重试时不必也不该隐藏，
    // 否则每 1.5s 藏 ~100ms 再显示，画面一直在闪。
    const bool hid = hwnd && g_L.aligned;
    if (hid) {
        ShowWindow(hwnd, SW_HIDE);
        Sleep(100);          // 让桌面合成一次，藏起来的窗口不再参与抓图
    }
    GameGeom gg;
    std::string why;
    bool ok = align_to_game(gg, &why);
    bool fallback = false;
    std::string auto_why = why;
    if (!ok && studio::manual_align_valid(g_manual)) {
        // 自动识别失败：有保存的手动档就直接按当前客户区换算兜底
        GameGeom frame;
        if (find_game(frame) && make_manual_geom(frame, g_manual, &gg)) {
            ok = true;
            fallback = true;
        }
    }
    if (ok && !adopt_game_layout(gg)) {
        ok = false;
        why = "对齐识别成功但无法重建绘制表面";
    }
    g_align_why = ok ? std::string() : why;
    if (ok) {
        g_align_retry_n = 0;
        g_align_gave_up = false;
        g_aligned_by_manual = fallback;
        if (fallback && g_log) {
            fprintf(g_log, "manual-align: fallback applied after auto-align fail: %s\n",
                    auto_why.c_str());
            fflush(g_log);
        }
        if (out) *out = gg;
    }
    // 尺寸变了但认不出键帽（结算/菜单/被挡）时保持隐藏：别拿旧尺寸的叠加层
    // 继续压着游戏——面板会盖暗键帽、错位的 HUD 也会让人以为"对齐失败了"。
    if (hid && (ok || !hide_on_fail)) ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    return ok;
}

// 游戏窗口会改分辨率、挪位置、最小化再恢复；玩家也可能先开程序后开游戏。
// 每 600ms 看一眼客户区几何：
//   - 只挪了位置 → 直接跟过去（不抓屏、不重烘，零闪烁）
//   - 尺寸变了（1600x900 → 1920x1080 这种）→ 重新实测键帽并重建窗口
//   - 还没对齐 → 只在游戏是前台窗口时重试，避免在别的程序上反复抓屏
void poll_game_window(i64 now) {
    // 设置页关掉「自动对齐」（--no-align）后：不抓屏、不自动重试、也不跟随窗口；
    // 启动按设计尺寸布局，想对齐仍可按绑定的「重新对齐」键手动触发一次。
    if (!g_app.want_align) return;
    if (g_manual_mode) return;       // 手动对齐中不轮询/不自动重测
    if (now < g_next_poll_us) return;
    g_next_poll_us = now + 600000;
    GameGeom cur;
    if (!find_game(cur)) return;

    if (g_L.aligned) {
        if (cur.hwnd == g_game.hwnd && cur.x == g_game.x && cur.y == g_game.y &&
            cur.w == g_game.w && cur.h == g_game.h) return;
        if (cur.w == g_game.w && cur.h == g_game.h) {
            if (g_app.sf.hwnd)
                SetWindowPos(g_app.sf.hwnd, HWND_TOPMOST, cur.x, cur.y, cur.w, cur.h,
                             SWP_NOACTIVATE);
            g_game = cur;
            if (g_log) {
                fprintf(g_log, "track: game moved to (%d,%d), overlay follows\n", cur.x, cur.y);
                fflush(g_log);
            }
            return;
        }
        if (now < g_next_align_try_us) return;
        g_next_align_try_us = now + 1500000;
        const bool ok = realign_now(&g_game, true);
        if (g_log) {
            static std::string last_why;
            static i64 last_log_us = 0;
            if (ok || g_align_why != last_why || now - last_log_us > 5000000) {
                fprintf(g_log, "track: game resized %dx%d@(%d,%d) -> realign=%d%s%s%s\n",
                        cur.w, cur.h, cur.x, cur.y, (int)ok, ok ? "" : " why=",
                        ok ? "" : g_align_why.c_str(),
                        ok ? "" : " [overlay hidden]");
                fflush(g_log);
                last_why = ok ? std::string() : g_align_why;
                last_log_us = now;
            }
        }
        return;
    }

    if (GetForegroundWindow() != reinterpret_cast<HWND>(cur.hwnd))
        return;   // 游戏不在前台，别打扰别的程序
    if (g_align_retry_n >= kAutoAlignRetryMax) return;   // 重试用尽：等玩家手动按对齐键
    if (now < g_next_align_try_us) return;
    g_next_align_try_us = now + 1500000;
    const bool ok = realign_now(&g_game);
    if (!ok) {
        ++g_align_retry_n;
        if (g_align_retry_n >= kAutoAlignRetryMax) g_align_gave_up = true;
    }
    if (g_log) {
        static std::string last_why2;
        static i64 last_log_us2 = 0;
        if (ok || g_align_why != last_why2 || now - last_log_us2 > 5000000) {
            fprintf(g_log, "track: auto-align=%d%s%s\n", (int)ok, ok ? "" : " why=",
                    ok ? "" : g_align_why.c_str());
            fflush(g_log);
            last_why2 = ok ? std::string() : g_align_why;
            last_log_us2 = now;
        }
        if (g_align_gave_up) {
            fprintf(g_log,
                    "track: auto-align gave up after %d tries; press %s to realign manually\n",
                    g_align_retry_n, to_u8(studio::key_token(g_keys.realign)).c_str());
            fflush(g_log);
        }
    }
}

i64 song_us_at(i64 ts) {
    if (g_app.freeze_at >= 0) return g_app.freeze_at;   // 定格：用于逐像素核对渲染
    double el = g_app.played_us;
    if (g_app.running) {
        const i64 dt = ts > g_app.run_t0 ? ts - g_app.run_t0 : 0;
        el += (double)dt * g_app.speed;
    }
    return (i64)el - effective_lead_us(g_app.chart);
}

i64 song_us(i64 now) { return song_us_at(now); }

double accuracy() {
    // 分母用"已判定的音数"：中途看不会因为还没弹到而显得很低；
    // 结算时两者相等，读数一致。
    const int judged_n = g_app.count[kPerfect] + g_app.count[kGreat] + g_app.count[kGood] +
                         g_app.count[kMiss];
    if (!judged_n) return 0.0;
    const double hit =
        g_app.count[kPerfect] * 1.0 + g_app.count[kGreat] * 0.7 + g_app.count[kGood] * 0.4;
    return hit / judged_n * 100.0;
}

// 加载谱面后同步折叠信息：键数来自谱面本身（不再来自设置 / 命令行）。
// 手工合并组在运行时压缩成一条长按 Note（只改内存，不写 .xbgd）：
//   - 显示/判定：一条长按，玩家按一次即可；
//   - 注入：g_fold_units 保留组内每个成员的原始音级与时刻，按住期间逐键发。
void sync_fold_from_chart() {
    g_brick = g_app.chart.play_brick;
    if (g_brick) {
        // 无轨接取与折叠谱互斥：不走任何折叠归一 / 合并组压缩（x 头尾、原始音级保持原样）
        g_fold_keys = kFullKeys;
        g_fold_horiz = false;
        g_fold_units.clear();
        g_app.merged_bar.clear();
        return;
    }
    g_fold_keys = valid_fold_keys(g_app.chart.fold_keys) ? g_app.chart.fold_keys : kFullKeys;
    g_fold_horiz = (g_fold_keys == 2 && g_app.chart.fold_horizontal);
    // 兜底：即使谱面绕过了解析层校验，越界显示轨也先归一到 0..fold_keys-1，
    // 避免跟弹层只监听 fold_keys 个物理键却存在永远按不到 / 画到轨道外的音符。
    if (g_fold_keys < kFullKeys) fold_normalize_views(g_app.chart);
    g_fold_units = fold_collect_units(g_app.chart.notes.data(), g_app.chart.notes.size());

    // 演示模式按原始 7 轨直通，不压缩合并组；折叠谱的自动弹奏与手动跟弹一样
    // 合并成单条长按视图，由折叠注入路径按原始时刻逐键切换（judge_at / tick_fold_units）。
    if (g_fold_units.empty() || g_app.demo || (auto_play_armed() && !fold_active())) {
        g_app.merged_bar.assign(g_app.chart.notes.size(), -1);
        return;
    }
    const size_t n = g_app.chart.notes.size();
    std::vector<char> consumed(n, 0);
    std::vector<Note> view;
    std::vector<int> bar;        // 与 view 对齐：合并长条音符 -> 单元号，其余 -1
    view.reserve(n);
    bar.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        if (consumed[i]) continue;
        const Note& src = g_app.chart.notes[i];
        if (!note_merged(src)) { view.push_back(src); bar.push_back(-1); continue; }
        const int g = src.merge_group;
        // 防御：非法 / 越界 / 空槽组号按普通音符处理，避免索引 g_fold_units 越界
        if (g < 0 || g >= (int)g_fold_units.size() || g_fold_units[g].empty()) {
            Note plain = src;
            plain.merge_group = -1;
            view.push_back(plain);
            bar.push_back(-1);
            continue;
        }
        const FoldUnit& u = g_fold_units[g];
        Note m;
        m.lane = src.lane;          // 原始音级（显示颜色 / 编号用首音）
        m.view = note_view(src);    // 显示轨
        m.at = u.at;
        m.hold = std::max<i64>(u.end - u.at, kLongHoldUs + 1);  // 强制识别为长按
        m.merge_group = g;          // 保留组号：判定层据此启动逐键注入
        view.push_back(m);
        bar.push_back(g);
        for (size_t j : u.indices) consumed[j] = 1;
    }
    g_app.chart.notes.swap(view);
    g_app.chart.sort_notes();       // 稳定排序：合并长条仍在其首成员的位置，bar 与 notes 并行
    g_app.merged_bar.swap(bar);
}

void reset_session() {
    lane_sound_stop_all();          // 重开一局：先松开上一局可能仍按住的按键音
    remap_release_all();            // 改键映射注入的固定键也先松开
    if (g_brick) brick_reset();     // 无轨接取：盘子回到活动区中央，清空自动发键状态
    g_app.judged.assign(g_app.chart.notes.size(), 0);
    g_app.holding.assign(g_app.chart.notes.size(), 0);
    g_app.head_grade.assign(g_app.chart.notes.size(), (signed char)kPerfect);
    g_miss_scan = 0;
    g_demo_scan = 0;
    for (int l = 0; l < kLanes; ++l) g_holding_idx[l].clear();
    for (int l = 0; l < kLanes; ++l) {
        g_app.held[l] = false;
        g_unit_idx[l] = -1;
        g_unit_step[l] = 0;
    }
    for (int g = 0; g < studio::keys::GroupCount; ++g) {
        for (int s = 0; s < studio::keys::MaxGroupKeys; ++s) g_horiz_down[g][s] = false;
        g_group_active[g] = -1;
        g_group_order_n[g] = 0;
    }
    g_app.fx.clear();
    g_app.combo = g_app.max_combo = g_app.score = 0;
    for (int i = 0; i < kGradeCount; ++i) g_app.count[i] = 0;
    g_app.long_n = g_app.hold_full = g_app.hold_cut = 0;
    for (const Note& n : g_app.chart.notes)
        if (n.hold > kLongHoldUs) g_app.long_n++;
    const i64 t_reset = qpc_us();
    g_app.run_t0 = t_reset;
    g_app.played_us = 0.0;
    g_app.running = false;      // 先对齐并停在起点等玩家按「播放 / 暂停」键
    g_app.paused = false;
    g_app.finished = false;
    if (g_app.demo || auto_play_armed()) {
        g_app.running = true;   // 演示 / 自动弹奏自动开播
        lane_sound_prepare();   // 自动开播不经 start_playing：未对齐独立演奏仍须先打开采样输出
    }
    g_app.work_n = g_app.work_i = 0;
    for (double& v : g_app.sec_us) v = 0.0;
    g_app.frames = 0;
}

bool is_long_note(const Note& n) { return n.hold > kLongHoldUs; }

inline int note_display_lane(const Note& n);   // 下方定义：音符的显示轨（折叠后归并）

// holding 下标缓存维护：仅记录 g_app.holding[i] == 1 的音符，按显示轨分桶。
void hold_index_add(size_t i) {
    const int l = note_display_lane(g_app.chart.notes[i]);
    if (l >= 0 && l < kLanes) g_holding_idx[l].push_back(i);
}
void hold_index_remove(size_t i) {
    const int l = note_display_lane(g_app.chart.notes[i]);
    if (l < 0 || l >= kLanes) return;
    auto& v = g_holding_idx[l];
    for (auto it = v.begin(); it != v.end(); ++it)
        if (*it == i) { v.erase(it); break; }
}

// 计分与连击的唯一出口：单音在按下时结算，长按在松手/走完时结算。
void award(int lane, int grade) {
    g_app.count[grade]++;
    if (grade == kMiss) {
        g_app.combo = 0;
    } else {
        g_app.combo++;
        if (g_app.combo > g_app.max_combo) g_app.max_combo = g_app.combo;
    }
    g_app.score += grade == kPerfect ? 1000 : (grade == kGreat ? 600 : (grade == kGood ? 300 : 0));
    g_app.fx.push_back(Fx{lane, grade, qpc_us()});
}

void finish_hold(int i, int grade) {
    g_app.holding[i] = 0;
    hold_index_remove((size_t)i);
    g_app.judged[i] = 1;
    award(note_display_lane(g_app.chart.notes[i]), grade);
}

// 松手：余量 = (at + hold) - now，越大说明松得越早
void release_hold(int i, i64 tj) {
    const JudgeWindow& w = jw();
    const Note& n = g_app.chart.notes[i];
    const i64 remain = (n.at + n.hold) - tj;
    int grade = g_app.head_grade[i];
    if (remain > std::min<i64>(w.hold_miss_cap, n.hold * w.hold_miss_pct / 100)) grade = kMiss;
    else if (remain > w.hold_great) grade = kGreat;
    if (remain > 0) g_app.hold_cut++;
    else g_app.hold_full++;
    finish_hold(i, grade);
}

// 显示轨：折叠谱读谱面自带的 view（编辑期转换写入、玩家可改）；普通谱 view=-1 回退到 lane。
// 折叠谱的自动弹奏与手动跟弹走同一套折叠显示与判定；仅演示模式按原始 7 轨直通。
inline bool note_on_display(const Note& n, int disp) {
    return note_display_lane(n) == disp;
}

inline int note_display_lane(const Note& n) {
    if (g_app.demo) return n.lane;
    return note_view(n);   // view>=0 用它；普通谱 view=-1 → lane
}

void judge_at(int disp, i64 tj) {
    g_press_lanes_mask[disp] = 0;      // 本次按下命中的原始音级（发声用）
    const JudgeWindow& w = jw();
    const std::vector<Note>& notes = g_app.chart.notes;
    const size_t ncount = notes.size();
    // notes 按 at 升序：只扫描 [tj-good, tj+good] 窗口内的音符（二分定位起点），
    // 长谱下判定不再每按一次就遍历全谱。
    const i64 win_lo = tj - w.good;
    const i64 win_hi = tj + w.good;
    size_t scan = 0;
    {
        size_t lo = 0, hi = ncount;
        while (lo < hi) {
            const size_t mid = lo + (hi - lo) / 2;
            if (notes[mid].at < win_lo) lo = mid + 1;
            else hi = mid;
        }
        scan = lo;
    }
    int best = -1;
    i64 bestd = 0;
    for (size_t i = scan; i < ncount; ++i) {
        const Note& n = notes[i];
        if (n.at > win_hi) break;
        if (g_app.judged[i] || g_app.holding[i]) continue;
        if (!note_on_display(n, disp)) continue;
        const i64 d = n.at >= tj ? n.at - tj : tj - n.at;
        if (best < 0 || d < bestd) { best = (int)i; bestd = d; }
    }
    if (best < 0 || bestd > w.good) return;

    const Note& hit_note = notes[best];
    const int grade = bestd <= w.perfect ? kPerfect : (bestd <= w.great ? kGreat : kGood);
    // 分组判定只在"显示折叠"时成立：非折叠显示（普通 7 键谱 / 演示）按原始 7 轨直通，
    // 不能再用 fold_active() 把原始轨上的同刻音当折叠和弦并进同一次按下。
    const bool group_chord = display_folded();

    // 折叠后一条显示轨可能承载多个原始音：只把"同刻且同轨"的音并进这次按下。
    // 单音命中绝不带出同轨另一个未命中音；非折叠模式仍只判 best 一个音。
    int hit_lanes[kLanes] = {};
    int hit_cnt = 0;
    unsigned hit_mask = 0;
    const i64 chord_lo = hit_note.at - kFoldChordUs;
    const i64 chord_hi = hit_note.at + kFoldChordUs;
    size_t chord_scan = 0;
    {
        size_t lo = 0, hi = ncount;
        while (lo < hi) {
            const size_t mid = lo + (hi - lo) / 2;
            if (notes[mid].at < chord_lo) lo = mid + 1;
            else hi = mid;
        }
        chord_scan = lo;
    }
    for (size_t i = chord_scan; i < ncount; ++i) {
        const Note& n = notes[i];
        if (n.at > chord_hi) break;
        if (g_app.judged[i] || g_app.holding[i]) continue;
        if (!note_on_display(n, disp)) continue;
        if (!group_chord && i != (size_t)best) continue;
        const i64 dt = n.at >= hit_note.at ? n.at - hit_note.at : hit_note.at - n.at;
        if (dt > kFoldChordUs) continue;

        if (is_long_note(n)) {
            // 长按头部只定"起步档位"，不立刻计分，但折叠模式仍要注入原始键。
            g_app.holding[i] = 1;
            g_app.head_grade[i] = (signed char)grade;
            hold_index_add(i);
        } else {
            g_app.judged[i] = 1;
            // 每个命中单音各记一次判定：折叠后同轨同刻的和弦按音符逐个计分
            award(disp, grade);
        }
        if (hit_cnt < kLanes) hit_lanes[hit_cnt++] = n.lane;
        hit_mask |= 1u << n.lane;
    }

    const int group = hit_note.merge_group;
    if (display_folded() && group >= 0 && group < (int)g_fold_units.size() &&
        !g_fold_units[group].empty()) {
        // 手工合并单元：按下时注入首音，之后由 tick_fold_units 按谱面原始时刻逐键切换。
        const FoldUnit& u = g_fold_units[group];
        int lanes[kLanes] = {};
        const int cnt = fold_unit_group_lanes(u, 0, lanes);
        g_unit_idx[disp] = group;
        g_unit_step[disp] = 0;
        fold_switch_lanes(disp, lanes, cnt);
        g_press_lanes_mask[disp] = 0;
        for (int j = 0; j < cnt; ++j) g_press_lanes_mask[disp] |= 1u << lanes[j];
    } else if (display_folded()) {
        int inject_lanes[kLanes] = {};
        const int inject_cnt = fold_hit_lanes(hit_lanes, hit_cnt, inject_lanes);
        fold_inject_lanes(disp, inject_lanes, inject_cnt, true);
        g_press_lanes_mask[disp] = hit_mask;
    } else {
        // 非折叠显示（普通 7 键谱 / 演示）：只记录命中原始音级供发声用，不做折叠映射注入
        g_press_lanes_mask[disp] = hit_mask;
    }
}

void press_lane(int disp, i64 tj) {
    if (!g_app.running) {
        // 等待开始 / 已结束：不判定也不记按住。
        // 暂停中：只给"仍处于 holding 的显示轨"同步重新按住态（不判定、不注入），
        // 恢复后按剩余时长续算；没有长条在按住时不接受新按键，避免暂停中误触卡住。
        if (g_app.paused && !g_app.finished && !g_app.held[disp]) {
            bool has_hold = false;
            for (size_t i = 0; i < g_app.chart.notes.size(); ++i)
                if (g_app.holding[i] && note_on_display(g_app.chart.notes[i], disp)) {
                    has_hold = true;
                    break;
                }
            if (has_hold) {
                g_app.held[disp] = true;
                g_app.press_t[disp] = tj;
            }
        }
        return;
    }
    if (g_app.held[disp]) return;          // 自动重复的 keydown 不算新按下
    g_app.held[disp] = true;
    g_app.press_t[disp] = tj;
    judge_at(disp, tj);
    // 未对齐独立打谱时按键发声。折叠谱按命中原音的原始音级发声
    // （与轨道数字/颜色对应的原轨道音）；空按回退到物理键本身音高。
    if (lane_sound_on()) {
        const unsigned prev_sounding = g_lane_sound.sounding_mask();
        const int phys = display_folded() ? fold_key_index(disp) : disp;
        const unsigned pressed = lane_sound_press_mask(g_press_lanes_mask[disp], phys);
        g_sound_want[disp] = pressed;
        lane_sound_sync();
        // 同一原始音级若已被别的显示轨按着，新按下仍应重新起音（并抢占其余键位声部）
        lane_sound_retrigger_overlap(prev_sounding, pressed);
    }
}

void release_lane(int disp, i64 tj) {
    if (g_sound_want[disp]) {           // 松开显示轨：停掉该轨当前发声音
        g_sound_want[disp] = 0;
        lane_sound_sync();
    }
    if (!g_app.held[disp]) return;
    g_app.held[disp] = false;
    fold_release_injected(disp);           // 松开显示轨：释放折叠注入的原始键
    g_unit_idx[disp] = -1;                 // 合并单元提前松手：停止内部逐键切换
    g_unit_step[disp] = 0;
    if (!g_app.running) return;
    for (size_t i = 0; i < g_app.chart.notes.size(); ++i) {
        if (!g_app.holding[i]) continue;
        if (!note_on_display(g_app.chart.notes[i], disp)) continue;
        release_hold((int)i, tj);
    }
}

// 组内按下顺序维护：touch 把槽位移到末尾（最后按下），remove 移除槽位
void group_order_touch(int g, int slot) {
    int* ord = g_group_order[g];
    int& n = g_group_order_n[g];
    for (int i = 0; i < n; ++i) {
        if (ord[i] != slot) continue;
        for (int j = i; j + 1 < n; ++j) ord[j] = ord[j + 1];
        --n;
        break;
    }
    if (n < studio::keys::MaxGroupKeys) ord[n++] = slot;
}
void group_order_remove(int g, int slot) {
    int* ord = g_group_order[g];
    int& n = g_group_order_n[g];
    for (int i = 0; i < n; ++i) {
        if (ord[i] != slot) continue;
        for (int j = i; j + 1 < n; ++j) ord[j] = ord[j + 1];
        --n;
        break;
    }
}

// 键组物理键事件：按显示轨归并组内多键（2K：F 轨组 / J 轨组；1K：单组最多 8 键）。
// 每组同一时刻只有一个「生效键」：
//   · 按下：同轨旧键还按着就按同组新键 → 先断开旧键（释放显示轨，长按在此结算），
//     再立刻重新按下新键 —— 同轨连续音不必等旧键完全松开，按 J 还没抬就按 K 也算 K 按下。
//   · 抬起：只有生效键抬起才释放显示轨；已被新键断开的旧键抬起不再影响显示轨。
//   · 键盘自动重复（同一物理键重复 down）忽略。返回 true 表示 vk 已归属激活键组（调用方不再走普通轨道匹配）。
bool group_key_event(int vk, bool down, i64 te) {
    int lane = -1, slot = -1;
    const int g = key_group_lookup(vk, &lane, &slot);
    if (g < 0 || lane < 0 || slot < 0 || slot >= studio::keys::MaxGroupKeys) return false;
    if (down) {
        if (g_horiz_down[g][slot]) return true;        // 自动重复（含已被新键断开的旧键）
        g_horiz_down[g][slot] = true;
        group_order_touch(g, slot);
        const int prev = g_group_active[g];
        g_group_active[g] = slot;
        if (prev >= 0 && prev != slot) {
            // 同轨旧键还没松开就按了新键：断开旧键（释放显示轨），随后立刻重新按下新键
            release_lane(lane, te);
        }
        press_lane(lane, te);
    } else {
        const bool isActive = (g_group_active[g] == slot);
        const bool wasDown = g_horiz_down[g][slot];
        g_horiz_down[g][slot] = false;
        group_order_remove(g, slot);
        if (isActive) {
            g_group_active[g] = -1;
            release_lane(lane, te);                    // 生效键抬起：释放显示轨
        } else if (!wasDown && g_group_active[g] < 0) {
            // 未登记按下的键抬起（手动对齐时按键不进键组）：兜底清掉可能残留的按住态
            release_lane(lane, te);
        }
    }
    return true;
}

// 每帧收口：松手（含丢失 keyup 的兜底）与"按满整条"两种结局
void tick_holds(i64 tj) {
    for (size_t i = 0; i < g_app.chart.notes.size(); ++i) {
        if (!g_app.holding[i]) continue;
        const Note& n = g_app.chart.notes[i];
        if (!g_app.held[note_display_lane(n)]) { release_hold((int)i, tj); continue; }
        if (tj >= n.at + n.hold) {
            g_app.hold_full++;
            finish_hold((int)i, g_app.head_grade[i]);
        }
    }
}

// 合并单元内部：玩家一直按住显示轨，程序按谱面原始时刻逐键切换注入。
// 视觉/判定只需一次长按，游戏收到的仍是谱面里手工合并的那串原始按键。
void tick_fold_units(i64 tj) {
    const bool inject = fold_inject_armed();
    const bool sound = lane_sound_on();
    if (!inject && !sound) return;
    const int nkeys = display_keys();
    for (int disp = 0; disp < nkeys; ++disp) {
        const int group = g_unit_idx[disp];
        if (group < 0 || group >= (int)g_fold_units.size()) continue;
        const FoldUnit& u = g_fold_units[group];
        size_t step = g_unit_step[disp];
        if (step >= u.ats.size()) { g_unit_idx[disp] = -1; continue; }

        while (true) {
            size_t next = step + 1;
            while (next < u.ats.size() && u.ats[next] <= u.ats[step] + kFoldChordUs)
                ++next;                      // 同刻原始音属于同一批，不重复切换
            if (next >= u.ats.size() || tj < u.ats[next]) break;
            step = next;
            int lanes[kLanes] = {};
            const int cnt = fold_unit_group_lanes(u, step, lanes);
            if (inject) fold_switch_lanes(disp, lanes, cnt);
            if (sound) {
                // 合并长按内部切到下一个原音时，独立打谱的发声也跟着换原始音级。
                // 连续成员原始音级相同（如 1-1-1）时掩码不变，set_mask 不会重新起音，
                // 需对仍在新掩码里的已发声音显式 retrigger，否则多个音会被拖成一个长音。
                const unsigned prev_sounding = g_lane_sound.sounding_mask();
                unsigned m = 0;
                for (int j = 0; j < cnt; ++j) m |= 1u << lanes[j];
                g_sound_want[disp] = m;
                lane_sound_sync();
                lane_sound_retrigger_overlap(prev_sounding, m);
            }
        }
        g_unit_step[disp] = step;

        if (tj >= u.end) {
            fold_release_injected(disp);     // 单元最后一个音结束，不再向游戏按键
            g_unit_idx[disp] = -1;
        }
    }
}

// 恢复演奏时把暂停前仍按住的轨道重新注入游戏（暂停时已松开注入键，保持游戏侧状态一致）。
void resume_injections() {
    // 非折叠的自动弹奏走 auto_press；折叠谱自动弹奏与手动跟弹统一由下方折叠注入恢复
    if (auto_play_armed() && !display_folded()) {
        for (int l = 0; l < kLanes; ++l)
            if (g_app.held[l]) auto_press(l);
    }
    // 普通 7 轨改键映射：暂停时释放过注入键，恢复时按物理键仍按住的状态补发固定键
    if (remap_armed()) {
        for (int l = 0; l < kLanes; ++l) {
            if (g_keys.lane[l] == studio::keys::kGameLaneKeys[l]) continue;
            if ((GetAsyncKeyState(g_keys.lane[l]) & 0x8000) == 0) continue;
            g_remap_down[l] = true;
            inject_key_raw(studio::keys::kGameLaneKeys[l], true);
        }
    }
    if (!fold_inject_armed()) return;
    const int nkeys = display_keys();
    for (int disp = 0; disp < nkeys; ++disp) {
        if (!g_app.held[disp]) continue;
        int lanes[kLanes] = {};
        int cnt = 0;
        const int group = g_unit_idx[disp];
        if (group >= 0 && group < (int)g_fold_units.size() && !g_fold_units[group].empty()) {
            cnt = fold_unit_group_lanes(g_fold_units[group], g_unit_step[disp], lanes);
        } else {
            for (int l = 0; l < kLanes; ++l)
                if (g_press_lanes_mask[disp] & (1u << l)) lanes[cnt++] = l;
        }
        if (cnt > 0) fold_inject_lanes(disp, lanes, cnt, true);
    }
}

// 暂停时 lane_sound_stop_all() 清空了 g_sound_want[]；恢复滚动时按仍按住的显示轨
// 重建发声掩码并同步，否则未对齐独立演奏中「按住长条 → 暂停 → 继续」会按键无声。
// 合并长按进行中按当前步的原始音级发声；普通按住沿用按下时命中的音级（空按回退物理键）。
void resume_lane_sound() {
    if (!lane_sound_on()) return;
    const int nkeys = display_keys();
    for (int d = 0; d < nkeys; ++d) {
        if (!g_app.held[d]) {
            g_sound_want[d] = 0;
            continue;
        }
        unsigned m = 0;
        const int group = g_unit_idx[d];
        if (group >= 0 && group < (int)g_fold_units.size() && !g_fold_units[group].empty()) {
            const FoldUnit& u = g_fold_units[group];
            const size_t step = g_unit_step[d] < u.ats.size() ? g_unit_step[d] : 0;
            int lanes[kLanes] = {};
            const int cnt = fold_unit_group_lanes(u, step, lanes);
            for (int j = 0; j < cnt; ++j) m |= 1u << lanes[j];
        }
        if (!m) {
            const int phys = display_folded() ? fold_key_index(d) : d;
            m = lane_sound_press_mask(g_press_lanes_mask[d], phys);
        }
        g_sound_want[d] = m;
    }
    lane_sound_sync();
}

// 开始 / 继续滚动：之后 song_us 才随时间推进。
void start_playing(i64 now) {
    g_app.run_t0 = now;
    g_app.running = true;
    g_app.paused = false;
    lane_sound_prepare();            // 未对齐独立打谱：先打开采样输出，首键即响
    resume_lane_sound();             // 暂停时清空的按键发声按仍按住轨道重建
    resume_injections();             // 从暂停恢复：把仍按住的轨道重新注入游戏
}

// 暂停：只松开注入键与按键音、冻结时钟，保留 held / holding 状态（paused 标记），
// 恢复后按剩余时长续算——暂停本身不能当成提前松手（否则长按会被判 MISS 并断连击）。
void pause_playing(i64 now) {
    if (!g_app.running) return;
    for (int l = 0; l < kLanes; ++l) {
        if (!g_app.held[l]) continue;
        fold_release_injected(l);    // 释放折叠映射注入的原始键
        auto_release(l);             // 释放自动弹奏注入的键
    }
    if (auto_play_armed()) auto_release_all();   // 兜底：未 held 的残留注入键也一并松开
    remap_release_all();             // 普通 7 轨改键映射：暂停先松开固定键，恢复时按物理键重发
    brick_release_all_injected();    // 无轨接取：暂停先松开已注入的原键，恢复后按住中的长条会补发
    lane_sound_stop_all();           // 暂停时按住音的按键全部停声
    g_app.played_us += (double)(now - g_app.run_t0) * g_app.speed;
    g_app.running = false;
    g_app.paused = true;
    g_app.run_t0 = now;
}

// 按键队列溢出（卡顿后事件回灌）丢弃了最旧事件：以物理键盘状态为准重同步按住态，
// 重点兜住"丢了 keyup 导致长按卡住 / 误算按满"的情况。
void resync_held_keys() {
    if (g_manual_mode) {
        for (int l = 0; l < kLanes; ++l)
            if (g_app.held[l]) release_lane(l, 0);
        return;
    }
    if (g_app.demo || auto_play_armed()) return;   // 演示 / 自动弹奏不走物理键盘按住态
    const i64 now = qpc_us();
    const i64 tj = song_us_at(now) - (i64)(g_app.judge_ms * 1000.0);
    if (key_groups_active()) {
        // 键组（2K 两组 / 1K 单组）：物理电平以实际键态为准，生效键优先沿用原槽位；
        // 失效时按组内按下顺序取最后一个仍按住的键（与按下时「最后按下的键生效」一致）。
        const int g_first = (g_fold_keys == 2) ? 0 : studio::keys::Group1K;
        const int g_num   = (g_fold_keys == 2) ? studio::keys::HorizLaneCount : 1;
        for (int g = g_first; g < g_first + g_num; ++g) {
            const int lane = (g_fold_keys == 2) ? g : 0;
            const int n = g_keys.group_count(g);
            const int keep = g_group_active[g];
            bool keepDown = false;
            for (int s = 0; s < studio::keys::MaxGroupKeys; ++s) {
                const bool d = s < n && (GetAsyncKeyState(g_keys.group_key(g, s)) & 0x8000) != 0;
                g_horiz_down[g][s] = d;
                if (s == keep && d) keepDown = true;
            }
            int active = keepDown ? keep : -1;
            if (active < 0) {
                for (int i = g_group_order_n[g] - 1; i >= 0; --i) {
                    const int s = g_group_order[g][i];
                    if (s >= 0 && s < studio::keys::MaxGroupKeys && g_horiz_down[g][s]) {
                        active = s;
                        break;
                    }
                }
            }
            if (active < 0)
                for (int s = studio::keys::MaxGroupKeys - 1; s >= 0; --s)
                    if (g_horiz_down[g][s]) { active = s; break; }
            // 重建按下顺序：其余仍按住的键保持原顺序，生效键放末尾
            {
                int rebuilt[studio::keys::MaxGroupKeys] = {};
                int rn = 0;
                for (int i = 0; i < g_group_order_n[g]; ++i) {
                    const int s = g_group_order[g][i];
                    if (s < 0 || s >= studio::keys::MaxGroupKeys || !g_horiz_down[g][s] || s == active)
                        continue;
                    rebuilt[rn++] = s;
                }
                for (int s = 0; s < studio::keys::MaxGroupKeys && rn < studio::keys::MaxGroupKeys; ++s) {
                    if (!g_horiz_down[g][s] || s == active) continue;
                    bool seen = false;
                    for (int j = 0; j < rn; ++j)
                        if (rebuilt[j] == s) { seen = true; break; }
                    if (!seen) rebuilt[rn++] = s;
                }
                if (active >= 0 && rn < studio::keys::MaxGroupKeys) rebuilt[rn++] = active;
                for (int i = 0; i < rn; ++i) g_group_order[g][i] = rebuilt[i];
                g_group_order_n[g] = rn;
            }
            g_group_active[g] = active;
            const bool down = active >= 0;
            if (down && !g_app.held[lane]) press_lane(lane, tj);
            else if (!down && g_app.held[lane]) release_lane(lane, tj);
        }
        return;
    }
    const int nkeys = display_keys();
    for (int l = 0; l < nkeys; ++l) {
        const int physIdx = display_folded() ? fold_key_index(l) : l;
        const bool down = (GetAsyncKeyState(g_keys.lane[physIdx]) & 0x8000) != 0;
        // 改键映射状态同步（仅普通 7 轨）：物理键已松开但映射按下态还在 → 补发固定键抬起
        if (!display_folded() && !down && g_remap_down[l]) {
            g_remap_down[l] = false;
            inject_key_raw(studio::keys::kGameLaneKeys[l], false);
        }
        if (down && !g_app.held[l]) press_lane(l, tj);
        else if (!down && g_app.held[l]) release_lane(l, tj);
    }
}

void sweep_miss(i64 tj) {
    const i64 deadline = tj - jw().good;
    const size_t n = g_app.chart.notes.size();
    if (g_miss_scan > n) g_miss_scan = n;
    while (g_miss_scan < n && g_app.chart.notes[g_miss_scan].at < deadline) {
        const size_t i = g_miss_scan++;
        if (g_app.judged[i] || g_app.holding[i]) continue;
        g_app.judged[i] = 1;
        award(note_display_lane(g_app.chart.notes[i]), kMiss);
    }
}

// ---------------------------------------------------------------- 无轨接取
//
// 布局（全部由当前布局 g_L 派生，窗口 / 对齐变化后自动跟随）：
//   - 判定线 y = 7 键圆心上端切线 = cy - key_r（已对齐取实测圆心/半径，未对齐取设计值）；
//   - 音符半径 / 长条半宽 = g_L.note_r（与下落式音符同尺寸：key_r × 22/32），判定半径同值；
//   - 盘子为倒梯形（上宽下窄），盘口（上沿）宽度 = 2 个按键直径 = 4 × key_r（已对齐取实测游戏
//     按键圆直径，未对齐取设计按键直径 64 → 盘口 128），判定宽度同值；
//   - 活动区 [L, R] = 底板左右内缘各内收半个盘口宽度；归一化 x ∈ [0, 1000] 映射到 [L, R]。
// 判定：二元命中 / MISS，窗口沿用 jw().good；短音窗口内首次落入盘口（|dx| ≤ 盘口半宽）锁定命中；
//       长条接住后每帧需与长条当前位置落入盘口，失去即 MISS（不可恢复、立即隐藏并松键）。

struct BrickGeom {
    float note_r  = 22.0f;     // 音符半径 / 长条半宽 = 判定半径（与下落式音符同尺寸）
    float note_d  = 44.0f;     // 音符直径（= 长条宽度）
    float plate_w = 128.0f;    // 盘口（上沿）宽度 = 2 个按键直径 = 4 × key_r（= 判定宽度）
    float plate_h = 22.0f;     // 盘子高度（倒梯形高，扁平样式）
    float judge_y = 608.0f;    // 判定线 y（按键上端切线）
    float L = 0.0f, R = 0.0f;  // 盘子中心可移动范围（屏幕 x）
};

BrickGeom brick_geom() {
    BrickGeom b;
    b.note_r  = std::max(4.0f, g_L.note_r);
    b.note_d  = b.note_r * 2.0f;
    // 接盘面积 / 判定宽度 = 2 个按键直径：已对齐取实测游戏按键圆直径（2 × key_r），
    // 未对齐取软件内设计按键直径（key_r = 32）；与上方下落音符直径无关。
    b.plate_w = std::max(8.0f, g_L.key_r * 4.0f);
    b.plate_h = b.plate_w * 0.17f;
    b.judge_y = g_L.cy - g_L.key_r;
    const float pl = g_L.aligned ? g_L.panel_l : 0.0f;
    const float pr = g_L.aligned ? g_L.panel_r : (float)g_L.win_w;
    const float half_plate = b.plate_w * 0.5f;
    b.L = pl + half_plate;
    b.R = pr - half_plate;
    if (b.R < b.L) {
        const float mid = (pl + pr) * 0.5f;
        b.L = b.R = mid;
    }
    return b;
}

inline float brick_px(const BrickGeom& b, float x_norm) {
    return b.L + x_norm * (b.R - b.L) / 1000.0f;
}

// 长条在时刻 t 的横向位置（归一化）：t ≤ at 取 x头，at..at+hold 线性插值到头尾，之后取 x尾。
inline float brick_note_x(const Note& n, i64 t) {
    const float xh = (float)(n.x_head < 0 ? 500 : n.x_head);
    const float xt = (float)(n.x_tail < 0 ? n.x_head : n.x_tail);
    if (!is_long_note(n) || n.hold <= 0 || t <= n.at) return xh;
    if (t >= n.at + n.hold) return xt;
    const double u = (double)(t - n.at) / (double)n.hold;
    return (float)((double)xh + ((double)xt - (double)xh) * u);
}

struct BrickState {
    float x = 500.0f;            // 盘子中心归一化位置 0..1000（初始居中）
    i64   last_us = 0;           // 上一帧时刻（移动用 dt）
    std::vector<unsigned char> inj;   // 0 无 / 1 待按下 / 2 已按下（自动发原键状态）
    std::vector<i64> press_at;        // 计划按下时刻（判定时基）
    std::vector<i64> release_at;      // 计划松开时刻
    std::vector<unsigned char> tap_hit;   // 短音已命中：判分即时生效，视觉继续沉到盘底再消失
    int   snd_note = -1;          // 未对齐独立演奏：当前发声音符下标（-1 无）
    i64   snd_off_at = 0;         // 该音停声时刻（判定时基）
};
BrickState g_brick_s;

// 无轨接取未对齐独立演奏的发声：接住音符即按该音原始音级起音（与轨道模式同一套采样输出）。
// 已对齐游戏时静音（游戏自己发声）；单声部，新音直接抢占旧音，同音级连续接取强制重新起音。
void brick_sound_begin(size_t i, i64 off_at) {
    if (!lane_sound_on()) return;
    if (i >= g_app.chart.notes.size()) return;
    const Note& n = g_app.chart.notes[i];
    if (n.lane < 0 || n.lane >= kLanes) return;
    g_brick_s.snd_note = (int)i;
    g_brick_s.snd_off_at = off_at;
    const unsigned prev = g_lane_sound.sounding_mask();
    const unsigned m = 1u << n.lane;
    g_sound_want[0] = m;
    lane_sound_sync();
    lane_sound_retrigger_overlap(prev, m);
}

void brick_sound_end(size_t i) {
    if (g_brick_s.snd_note == (int)i) g_brick_s.snd_note = -1;
}

void brick_release_note(size_t i) {
    if (i >= g_brick_s.inj.size()) return;
    if (g_brick_s.inj[i] == 2u && i < g_app.chart.notes.size()) {
        const Note& n = g_app.chart.notes[i];
        if (n.lane >= 0 && n.lane < kLanes)
            inject_key_raw(studio::keys::kGameLaneKeys[n.lane], false);
    }
    if (i < g_brick_s.inj.size()) g_brick_s.inj[i] = 0;
}

void brick_release_all_injected() {
    for (size_t i = 0; i < g_brick_s.inj.size(); ++i) brick_release_note(i);
    g_brick_s.inj.clear();
    g_brick_s.press_at.clear();
    g_brick_s.release_at.clear();
}

void brick_reset() {
    brick_release_all_injected();
    const size_t n = g_app.chart.notes.size();
    g_brick_s.inj.assign(n, 0);
    g_brick_s.press_at.assign(n, 0);
    g_brick_s.release_at.assign(n, 0);
    g_brick_s.tap_hit.assign(n, 0);
    g_brick_s.x = 500.0f;
    g_brick_s.snd_note = -1;
    g_brick_s.snd_off_at = 0;
    g_brick_s.last_us = qpc_us();
    for (int b = 0; b < studio::keys::BrickKeyCount; ++b) g_brick_held[b] = false;
}

// 安排一次自动发键：按下时刻取 max(当前, 音符 at)；松开按音符时长（长条到 at+hold）。
void brick_schedule_inject(size_t i, i64 t_now) {
    if (!brick_inject_armed()) return;
    if (i >= g_app.chart.notes.size() || i >= g_brick_s.inj.size()) return;
    if (g_brick_s.inj[i] != 0) return;
    const Note& n = g_app.chart.notes[i];
    if (n.lane < 0 || n.lane >= kLanes) return;
    const i64 press_t = std::max(t_now, n.at);
    i64 rel_t = press_t + std::max<i64>(n.hold, 20000);
    if (is_long_note(n)) rel_t = std::max(press_t + 20000, n.at + n.hold);
    g_brick_s.inj[i] = 1;
    g_brick_s.press_at[i] = press_t;
    g_brick_s.release_at[i] = rel_t;
}

// 按计划发送 / 松开原始音级键（游戏固定键 A S D F J K L）
void brick_tick_inject(i64 tj) {
    const size_t n = g_app.chart.notes.size();
    const bool armed = brick_inject_armed() && game_in_foreground();
    for (size_t i = 0; i < n && i < g_brick_s.inj.size(); ++i) {
        unsigned char& st = g_brick_s.inj[i];
        if (st == 0) continue;
        const Note& nt = g_app.chart.notes[i];
        const int vk = (nt.lane >= 0 && nt.lane < kLanes) ? studio::keys::kGameLaneKeys[nt.lane] : 0;
        if (st == 1) {
            if (tj >= g_brick_s.release_at[i]) { st = 0; continue; }   // 已过窗口：放弃本次发键
            if (!armed || !vk) continue;
            if (tj >= g_brick_s.press_at[i]) {
                inject_key(vk, true);
                st = 2;
            }
        } else {
            if (tj >= g_brick_s.release_at[i]) {
                if (vk) inject_key_raw(vk, false);
                st = 0;
            }
        }
    }
}

void brick_tick(i64 now, i64 tj) {
    const size_t n = g_app.chart.notes.size();
    if (g_brick_s.inj.size() != n) {
        g_brick_s.inj.resize(n, 0);
        g_brick_s.press_at.resize(n, 0);
        g_brick_s.release_at.resize(n, 0);
    }
    if (g_brick_s.tap_hit.size() != n) g_brick_s.tap_hit.resize(n, 0);
    const BrickGeom bg = brick_geom();

    // 1) 盘子移动：
    //    - 自动弹奏：不看物理移动键，盘子自动追向当前待接音符（长条接住后跟随其横移位置）。
    //      提前按 2 倍速靠近下一落点，到触线时刻（tj ≥ at）直接对齐，保证进入窗口时必定重叠。
    //    - 手动：无惯性恒速（[L,R] 单程约 0.7s，加速键 2 倍）；左右同按抵消；仅滚动/判定阶段响应。
    //      按住态优先取钩子维护的物理按住态（被钩子吞掉的键 GetAsyncKeyState 读不到），
    //      异步键态只作兜底，且该键当前若处于“本软件自动注入的按下态”则不采信——
    //      否则移动键与注入键重合（移动键 = A/D，游戏原键也是 A/D）时盘子会被自动发键带着走。
    const i64 dt_us = std::max<i64>(0, std::min<i64>(100000, now - g_brick_s.last_us));
    g_brick_s.last_us = now;
    if (auto_play_armed()) {
        const double v = 1000.0 / xg::kBrickTraverseSec;   // 归一化 / 秒
        // 按曲子时间推进（--speed 调试倍率下与音符下落同基），追位距离与可达约束一致
        const double dt = (double)dt_us * g_app.speed / 1000000.0;
        size_t target = n;   // 最早未判定的音符（谱面单声部、按 at 升序，同一时刻只有一个接取目标）
        for (size_t i = 0; i < n; ++i) {
            if (!g_app.judged[i]) { target = i; break; }
        }
        if (target < n) {
            const Note& tn = g_app.chart.notes[target];
            float tx = 500.0f;
            bool snap = false;
            if (is_long_note(tn) && g_app.holding[target]) {
                tx = brick_note_x(tn, tj);       // 长条跟随中：与判定同一位置公式，全程贴合盘口
                snap = true;
            } else {
                tx = (float)(tn.x_head < 0 ? 500 : tn.x_head);
                snap = tj >= tn.at;              // 已触线：直接对齐，必然进入盘口
            }
            if (snap) {
                g_brick_s.x = tx;
            } else {
                const double step = 2.0 * v * dt;   // 自动弹奏按 Shift 2 倍速靠近下一落点
                const double dx = (double)tx - (double)g_brick_s.x;
                g_brick_s.x = std::fabs(dx) <= step
                                  ? tx
                                  : (float)((double)g_brick_s.x + (dx > 0.0 ? step : -step));
            }
        }
        g_brick_s.x = std::max(0.0f, std::min(1000.0f, g_brick_s.x));
    } else {
        const bool focus_ok = g_app.running && !g_app.paused && !g_app.finished && input_target_active();
        const int kl = g_keys.brick_get(studio::keys::BrickLeft);
        const int kr = g_keys.brick_get(studio::keys::BrickRight);
        const int kb = g_keys.brick_get(studio::keys::BrickBoost);
        auto async_down = [](int vk) {
            if (vk <= 0 || vk >= 256 || g_inj_key_down[vk]) return false;
            return (GetAsyncKeyState(vk) & 0x8000) != 0;
        };
        const bool l = focus_ok && xg::brick_move_key_down(g_brick_held[studio::keys::BrickLeft],
                                                           kl > 0 && kl < 256 && g_inj_key_down[kl], async_down(kl));
        const bool r = focus_ok && xg::brick_move_key_down(g_brick_held[studio::keys::BrickRight],
                                                           kr > 0 && kr < 256 && g_inj_key_down[kr], async_down(kr));
        const bool b = focus_ok && xg::brick_move_key_down(g_brick_held[studio::keys::BrickBoost],
                                                           kb > 0 && kb < 256 && g_inj_key_down[kb], async_down(kb));
        if (l != r) {
            const double v = 1000.0 / xg::kBrickTraverseSec;   // 归一化 / 秒
            const double dt = (double)dt_us / 1000000.0;
            g_brick_s.x += (float)((r ? 1.0 : -1.0) * v * (b ? 2.0 : 1.0) * dt);
        }
        g_brick_s.x = std::max(0.0f, std::min(1000.0f, g_brick_s.x));
    }
    const float plate_px = brick_px(bg, g_brick_s.x);

    // 2) 判定：音符白色圆圈下缘接触判定线（tj ≥ at）后才可能接到；早于 at 不判。
    //    短音：at..at+good 内首次落入盘口即锁定命中；长条：接住后每帧须与当前位置同落盘口。
    const i64 good = jw().good;
    for (size_t i = 0; i < n; ++i) {
        if (g_app.judged[i]) continue;
        const Note& nt = g_app.chart.notes[i];
        const bool longn = is_long_note(nt);
        const float xh = (float)(nt.x_head < 0 ? 500 : nt.x_head);
        if (!g_app.holding[i]) {
            if (tj < nt.at) continue;         // 圆圈尚未触及判定线：不提前判
            if (tj > nt.at + good) {
                // 接触后整个窗口内从未落入盘口：miss
                g_app.judged[i] = 1;
                award(nt.lane, kMiss);
                continue;
            }
            const float npx = brick_px(bg, xh);
            if (std::fabs(plate_px - npx) <= bg.plate_w * 0.5f) {
                if (longn) {
                    g_app.holding[i] = 1;        // 接住长条，开始跟随判定
                    brick_schedule_inject(i, tj);
                    brick_sound_begin(i, nt.at + nt.hold);   // 未对齐：长条按住期间持续发声
                } else {
                    g_app.judged[i] = 1;
                    if (i < g_brick_s.tap_hit.size()) g_brick_s.tap_hit[i] = 1;   // 判分即时生效，视觉继续沉到盘底再消失
                    award(nt.lane, kPerfect);
                    brick_schedule_inject(i, tj);
                    brick_sound_begin(i, tj + 60000);        // 未对齐：短音按 60ms 起音后松开（与轨道自动弹奏一致）
                }
            }
        } else {
            // 长条跟随中：与长条当前横移位置比较
            const i64 end = nt.at + nt.hold;
            if (tj >= end) {
                g_app.holding[i] = 0;
                g_app.judged[i] = 1;
                award(nt.lane, kPerfect);
                brick_sound_end(i);
                continue;
            }
            const float cur = brick_note_x(nt, tj);
            const float npx = brick_px(bg, cur);
            if (std::fabs(plate_px - npx) > bg.plate_w * 0.5f) {
                // 中途失去重叠：立即 miss，不可恢复；立即隐藏（judged=1）并松开注入键
                g_app.holding[i] = 0;
                g_app.judged[i] = 1;
                award(nt.lane, kMiss);
                brick_release_note(i);
                brick_sound_end(i);
                continue;
            }
            brick_schedule_inject(i, tj);   // 暂停恢复后按住中的长条补发原键
        }
    }

    // 4) 未对齐独立演奏的发声同步：按当前发声音符更新采样输出。每帧按状态收敛，
    //    暂停被 lane_sound_stop_all 清空后，恢复时接住中的长条会自动重建起音。
    if (lane_sound_on()) {
        if (g_brick_s.snd_note >= 0 && tj >= g_brick_s.snd_off_at) g_brick_s.snd_note = -1;
        unsigned m = 0;
        if (g_brick_s.snd_note >= 0 && g_brick_s.snd_note < (int)n) {
            const int lane = g_app.chart.notes[g_brick_s.snd_note].lane;
            if (lane >= 0 && lane < kLanes) m = 1u << lane;
        }
        g_sound_want[0] = m;
        lane_sound_sync();
    } else if (g_brick_s.snd_note >= 0 || g_sound_want[0]) {
        g_brick_s.snd_note = -1;
        if (g_sound_want[0]) {
            g_sound_want[0] = 0;
            lane_sound_sync();
        }
    }

    // 5) 自动发键（原始音级键发 / 松）
    brick_tick_inject(tj);
}

void draw_brick_plate(Graphics& g, float cx, float jy, float w, float h) {
    // 倒梯形盘子：上沿（盘口）宽 w、贴判定线；下底较窄；整体在判定线下方
    const float hw = w * 0.5f;
    const float bh = w * 0.30f;    // 下底半宽（下底宽 = 盘口宽 × 0.6）
    const PointF pts[4] = {PointF(cx - hw, jy), PointF(cx + hw, jy),
                           PointF(cx + bh, jy + h), PointF(cx - bh, jy + h)};
    GraphicsPath p;
    p.AddPolygon(pts, 4);
    SolidBrush br(rgba(247, 232, 202, 242));
    g.FillPath(&br, &p);
    Pen pen(rgba(255, 186, 120, 215), std::max(1.6f, 2.0f * g_L.k));
    pen.SetLineJoin(LineJoinRound);
    g.DrawPath(&pen, &p);
    // 上沿高亮（贴判定线）
    fill_round(g, RectF(cx - hw, jy - 1.0f, w, std::max(2.2f, 3.0f * g_L.k)), 1.2f,
               rgba(255, 248, 228, 240));
}

void draw_brick_circle(Graphics& g, float cx, float cy, float r, int colorIdx, int num) {
    if (g_L.aligned) stroke_circle(g, cx, cy, r + 3.0f, 2.0f, rgba(90, 34, 14, 120));
    fill_circle(g, cx, cy, r + 5.0f * g_L.k, lane_color(colorIdx, 40));
    fill_circle(g, cx, cy, r - 1.0f - 2.0f * g_L.k, lane_color(colorIdx, 80));
    stroke_circle(g, cx, cy, r - 2.4f * g_L.k, 3.6f * g_L.k, rgba(245, 252, 248, 238));
    wchar_t buf[4];
    swprintf(buf, 4, L"%d", num);
    put_text(g, buf, RectF(cx - r, cy - 14.0f * g_L.k * (r / 22.0f), r * 2.0f, 28.0f * g_L.k * (r / 22.0f)),
             *g_app.f_note, rgba(255, 255, 252, 244), StringAlignmentCenter, StringAlignmentCenter);
}

void draw_brick_playfield(Graphics& g, i64 now, i64 s_draw) {
    const Chart& c = g_app.chart;
    const BrickGeom bg = brick_geom();
    const float jy = bg.judge_y;
    const float r  = bg.note_r;      // 音符半径 = 下落式音符同款尺寸
    // 判定点（盘子上沿）：圆圈下缘接触判定线时的圆心 y；随后允许继续下落沉入盘内，
    // 最低到盘内底部（sink_y）。盘子在本函数末尾绘制，图层在音符之上，遮住盘内部分。
    // 底部判定（可达最低点）从“圆圈下缘贴盘底”上移一个外圈光晕厚度（draw_brick_circle
    // 最外圈为 r + 5k，另加 1px 余量），否则最外圈光晕会从盘底下方露出（轻微穿模）。
    const float contact_y = jy - r;
    const float k  = g_L.k;
    const float sink_margin = 5.0f * k + 1.0f;
    const float sink_y = std::max(contact_y, jy + bg.plate_h - r - sink_margin);
    const double ppu = g_L.ppu;
    // 短音命中后沉到底所需的时间：圆心从盘口上沿（contact_y）到沉底位（sink_y）的距离
    // 为 plate_h − sink_margin，故到达盘底的时刻 = at + (plate_h − sink_margin) / ppu
    // （与命中发生在窗口内哪一帧无关）。
    const i64 sink_us = ppu > 0.0
                            ? (i64)std::ceil((double)std::max(0.0f, sink_y - contact_y) / ppu)
                            : 0;

    for (size_t i = 0; i < c.notes.size(); ++i) {
        const Note& n = c.notes[i];
        const bool longn = is_long_note(n);
        if (g_app.judged[i]) {
            // 短音命中：判分已在触线/落入盘口时生效，但视觉上继续下沉，直到圆圈下缘抵住
            // 盘底（s_draw ≥ at + plate_h/ppu）才消失；MISS 与长条结束/中断仍立即消失。
            const bool tap_sinking = !longn && i < g_brick_s.tap_hit.size() && g_brick_s.tap_hit[i] &&
                                     s_draw < n.at + sink_us;
            if (!tap_sinking) continue;
        }
        const int colorIdx = (n.lane >= 0 && n.lane < kLanes) ? n.lane : 0;
        const float xh = (float)(n.x_head < 0 ? 500 : n.x_head);
        const float xt = (float)(n.x_tail < 0 ? n.x_head : n.x_tail);
        if (!longn) {
            const double y_raw = (double)contact_y - (double)(n.at - s_draw) * ppu;
            const float cy = (float)std::min(y_raw, (double)sink_y);
            if (cy + r < g_L.top_y) continue;
            draw_brick_circle(g, brick_px(bg, xh), cy, r, colorIdx, n.lane + 1);
            continue;
        }
        const i64 end = n.at + n.hold;
        // 头部：到达 at（下缘触线）后继续沉入盘内至盘底，并取该时刻的横移位置
        float hx = brick_px(bg, xh);
        float hy = 0.0f;
        if (s_draw <= n.at) {
            hy = (float)std::min((double)contact_y - (double)(n.at - s_draw) * ppu, (double)sink_y);
        } else {
            const i64 tp = std::min<i64>(s_draw, end);
            hx = brick_px(bg, brick_note_x(n, tp));
            hy = (float)std::min((double)contact_y + (double)(s_draw - n.at) * ppu, (double)sink_y);
        }
        const float tx = brick_px(bg, xt);
        const float ty = (float)std::min((double)contact_y - (double)(end - s_draw) * ppu, (double)sink_y);
        if (hy + r < g_L.top_y && ty + r < g_L.top_y) continue;
        // 斜向长条：头尾连线（宽度 = 音符直径），内层亮芯
        if (std::fabs(hy - ty) > 1.0f || std::fabs(hx - tx) > 1.0f) {
            Pen outer(lane_color(colorIdx, 140), bg.note_d);
            outer.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
            g.DrawLine(&outer, hx, hy, tx, ty);
            Pen inner(lane_color(colorIdx, 95), bg.note_d * 0.55f);
            inner.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
            g.DrawLine(&inner, hx, hy, tx, ty);
        }
        if (hy + r >= g_L.top_y) draw_brick_circle(g, hx, hy, r, colorIdx, n.lane + 1);
    }

    // 盘子
    draw_brick_plate(g, brick_px(bg, g_brick_s.x), jy, bg.plate_w, bg.plate_h);

    // 判定特效：档位文字从盘子上方浮起
    for (auto& e : g_app.fx) {
        if (g_app.finished) continue;
        const double age = (double)(now - e.t0) / 1000.0;
        if (age > 460.0) continue;
        const double kk = 1.0 - age / 460.0;
        const float px = brick_px(bg, g_brick_s.x);
        const float ty2 = jy - bg.note_d - 14.0f - (float)(age * 0.03);
        put_text(g, kGradeText[e.grade], RectF(px - 70.0f, ty2, 140.0f, 18.0f * k), *g_app.f_grade,
                 Color((BYTE)(255 * kk), kGradeColor[e.grade].GetR(), kGradeColor[e.grade].GetG(),
                       kGradeColor[e.grade].GetB()),
                 StringAlignmentCenter, StringAlignmentCenter);
    }
}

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
    // 顶部高光（很淡，只让键面不至于像一块死平的色）
    fill_circle(g, cx, cy - r * 0.58f, r * 0.54f, rgba(64, 255, 255, 255));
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

// 音符 i 若是运行时压缩出来的“合并长条”（merge_group 单元），返回其单元；否则 nullptr。
// 演示 / 非折叠自动弹奏不压缩合并组，merged_bar 全为 -1，这里自然返回 nullptr。
inline const FoldUnit* merge_bar_unit(size_t i) {
    if (i >= g_app.merged_bar.size()) return nullptr;
    const int g = g_app.merged_bar[i];
    if (g < 0 || g >= (int)g_fold_units.size() || g_fold_units[g].empty()) return nullptr;
    return &g_fold_units[g];
}

// 合并成员 k 的显示轨（合并前该音符画在哪条显示轨）：优先 views，兜底原始音级。
// 仅用于决定 2K 横向长条内小圆的行位（同组显示轨一致，实际都在长条所在轨）。
inline int merge_member_view(const FoldUnit& u, size_t k) {
    if (k < u.views.size()) return u.views[k];
    return k < u.lanes.size() ? u.lanes[k] : 0;
}

// 合并成员 k 的原始音级（0..6）：糖葫芦小圆的颜色与数字取它被合并前所在的原轨道，
// 而不是折叠后的显示轨（同一显示轨的成员也会呈现各自原来的颜色与编号）。
inline int merge_member_lane(const FoldUnit& u, size_t k) {
    const int lane = k < u.lanes.size() ? u.lanes[k] : 0;
    return lane < 0 ? 0 : (lane >= kLanes ? kLanes - 1 : lane);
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

void manual_row_range(int row, float* lo, float* hi, bool* logScale) {
    switch (row) {
    case 0:  *lo = 4.0f;  *hi = 800.0f;  *logScale = true;  break;   // 半径
    case 1:  *lo = 0.0f;  *hi = (float)g_manual_frame.w; *logScale = false; break; // X
    case 2:  *lo = 0.0f;  *hi = (float)g_manual_frame.h; *logScale = false; break; // Y
    default: *lo = 8.0f;  *hi = 1600.0f; *logScale = true;  break;   // 间距
    }
}

float manual_row_cur(int row) {
    switch (row) {
    case 0:  return g_L.key_r;
    case 1:  return g_L.cx0;
    case 2:  return g_L.cy;
    default: return g_L.spacing;
    }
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
        if (horiz) {
        // 布谷快跑：对齐游戏后是居中的紧凑卡片（深色 150）；未对齐时活动显示带
        // 仍用 150，另加整窗 100 的半透明背景底板（原为全透明）
        if (g_L.aligned) {
            fill_round(g, RectF(hg.panel_l, hg.panel_t, hg.panel_r - hg.panel_l,
                                hg.panel_b - hg.panel_t),
                       hg.card ? std::max(8.0f, 14.0f * hg.k) : 14.0f,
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
    if (brick_active()) {
        // 无轨接取：不画轨道条 / 分隔线 / 键帽 / 五线谱，只保留一条判定线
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
        swprintf(sub, 128, L"bpm %g · step %d · %d 音 · 下落 %.1fs%s%s", c.bpm, c.step,
                 (int)c.notes.size(), g_travel_ms / 1000.0,
                 brick_active() ? L" · 无轨接取" : L"",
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
    if (brick_active() && !auto_play_armed()) {
        wchar_t bh[180];
        swprintf(bh, 180, L"%ls / %ls 移动盘子 · 按住 %ls 加速 ×2",
                 studio::key_label(g_keys.brick_get(studio::keys::BrickLeft)).c_str(),
                 studio::key_label(g_keys.brick_get(studio::keys::BrickRight)).c_str(),
                 studio::key_label(g_keys.brick_get(studio::keys::BrickBoost)).c_str());
        put_text(g, bh, RectF(16.0f, g_L.bottom_y + 41.0f, (float)g_L.win_w - 32.0f, 14.0f),
                 *g_app.f_tiny, rgba(146, 196, 244, 230));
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
    if (brick_active()) {
        // 无轨接取：盘子在判定线下方，音符按 x 坐标下落、长条可斜向横移
        draw_brick_playfield(g, now, s_draw);
        lap(1);
        lap(2);
    } else if (horiz) {
        // 布谷快跑：两键在左侧竖排，音符自右向左滑向键帽（x 越小越接近判定点）
        if (hg.card) {
            // 对齐后是居中的浮动面板：音符与长条都裁在面板内，从面板右缘进场
            g.SetClip(RectF(hg.panel_l, hg.panel_t, hg.panel_r - hg.panel_l,
                            hg.panel_b - hg.panel_t));
        }
        const float hnr = hg.note_r;
        for (size_t i = 0; i < c.notes.size(); ++i) {
            if (g_app.judged[i]) continue;
            const Note& n = c.notes[i];
            const int   disp = note_display_lane(n);
            const int   colorIdx = display_color_index(disp);
            const float ky = hg.row_y[(disp & 1)];
            const double x_raw = (double)hg.key_x + (double)(n.at - s_draw) * hg.ppu;
            // 只给真正要按住的长音画尾巴；单音（按下即判定）画成圆点，不带小尾巴
            const double hold_len = is_long_note(n) ? (double)n.hold * hg.ppu : 0.0;
            const double x_tail = x_raw + hold_len;
            if (g_app.holding[i]) {
                if (x_tail > (double)hg.key_x + 1.0) {
                    const float hw = hnr - 6.0f * hg.k;
                    const float bl = (float)(x_tail - hg.key_x);
                    fill_round(g, RectF(hg.key_x, ky - hw, bl, hw * 2.0f), hw,
                               lane_color(colorIdx, 165));
                    fill_round(g, RectF(hg.key_x + 5.0f * hg.k, ky - hw + 5.0f * hg.k,
                                        std::max(0.0f, bl - 10.0f * hg.k),
                                        hw * 2.0f - 10.0f * hg.k),
                               hw - 5.0f * hg.k, lane_color(colorIdx, 105));
                    fill_round(g, RectF((float)x_tail - 6.0f * hg.k, ky - hw, 6.0f * hg.k, hw * 2.0f),
                               3.0f * hg.k, rgba(240, 252, 255, 225));
                    // 合并长条：被合并的原音符以小一号圆环串在条内（糖葫芦），
                    // 跟着条从右向左滑到判定点（键帽处）逐个消掉；小圆颜色/数字用原始轨道。
                    if (const FoldUnit* u = merge_bar_unit(i)) {
                        const double rightEdge = std::min(x_tail, (double)hg.panel_r);
                        for (size_t k = 1; k < u->ats.size(); ++k) {
                            const double xk =
                                (double)hg.key_x + (double)(u->ats[k] - s_draw) * hg.ppu;
                            if (xk < (double)hg.key_x || xk > rightEdge) continue;
                            const int dk = merge_member_view(*u, k);
                            const int lk = merge_member_lane(*u, k);
                            draw_merge_inner_note(g, (float)xk, hg.row_y[dk & 1], hnr, hg.k, lk,
                                                  g_app.f_note_s_h);
                        }
                    }
                }
                continue;
            }
            // 过了判定点的音头钉在键帽圆心（与纵向 yc 截在 cy0 对应），而不是滑到左边屏幕外
            const double xc = std::max(x_raw, (double)hg.key_x);
            if (xc - hnr > (double)hg.panel_r) continue;   // 音头还在面板右缘之外
            if (hold_len > 2.0 && x_tail - xc > 2.0) {
                const float hw = hnr - 6.0f * hg.k;
                fill_round(g, RectF((float)xc, ky - hw, (float)(x_tail - xc), hw * 2.0f), hw,
                           lane_color(colorIdx, 135));
                fill_round(g, RectF((float)xc + 5.0f * hg.k, ky - hw + 5.0f * hg.k,
                                    (float)(x_tail - xc) - 10.0f * hg.k, hw * 2.0f - 10.0f * hg.k),
                           hw - 5.0f * hg.k, lane_color(colorIdx, 85));
            }
            // 合并长条：条内串上被合并的原音符（小一号圆环 + 原始轨道的编号与颜色），音头仍是左侧大圆
            if (const FoldUnit* u = merge_bar_unit(i)) {
                for (size_t k = 1; k < u->ats.size(); ++k) {
                    const double xk = (double)hg.key_x + (double)(u->ats[k] - s_draw) * hg.ppu;
                    if (xk < xc || xk > x_tail || xk > (double)hg.panel_r) continue;
                    const int dk = merge_member_view(*u, k);
                    const int lk = merge_member_lane(*u, k);
                    draw_merge_inner_note(g, (float)xk, hg.row_y[dk & 1], hnr, hg.k, lk,
                                          g_app.f_note_s_h);
                }
            }
            if (g_L.aligned)
                stroke_circle(g, (float)xc, ky, hnr + 3.0f * hg.k, 2.0f * hg.k,
                              rgba(90, 34, 14, 120));
            fill_circle(g, (float)xc, ky, hnr + 5.0f * hg.k, lane_color(colorIdx, 40));
            fill_circle(g, (float)xc, ky, hnr - 1.0f, lane_color(colorIdx, 80));
            stroke_circle(g, (float)xc, ky, hnr - 2.4f * hg.k, 3.6f * hg.k,
                          rgba(245, 252, 248, 238));

            wchar_t num[4];
            swprintf(num, 4, L"%d", disp + 1);
            put_text(g, num, RectF((float)xc - hnr, ky - 14.0f * hg.k, hnr * 2.0f,
                                   28.0f * hg.k),
                     *g_app.f_note_h, rgba(255, 255, 252, 244), StringAlignmentCenter,
                     StringAlignmentCenter);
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
        if (g_app.holding[i]) {
            // 已按住：头部被判定吃掉，剩下一截在收缩；顶端一顶亮帽表示"还要按到这里"。
            const Note& n = c.notes[i];
            const int   disp = note_display_lane(n);
            const int   colorIdx = display_color_index(disp);
            const float cx = display_cx(disp);
            const double y_tail = (double)cy0 - (double)((n.at + n.hold) - s_draw) * ppu;
            if (y_tail < (double)cy0 - 1.0) {
                const float hw = nr - 6.0f * g_L.k;
                const float bh = (float)((double)cy0 - y_tail);
                fill_round(g, RectF(cx - hw, (float)y_tail, hw * 2.0f, bh), hw,
                           lane_color(colorIdx, 165));
                fill_round(g, RectF(cx - hw + 5.0f, (float)y_tail, hw * 2.0f - 10.0f, bh),
                           hw - 5.0f, lane_color(colorIdx, 105));
                fill_round(g, RectF(cx - hw, (float)y_tail, hw * 2.0f, 6.0f), 3.0f,
                           rgba(240, 252, 255, 225));
                // 合并长条：条内串着被合并的原音符小圆（糖葫芦），按住期间随条下移、
                // 过判定线即被“吃掉”，最后一个成员结束处由顶帽收尾；小圆颜色/数字用原始轨道。
                if (const FoldUnit* u = merge_bar_unit(i)) {
                    for (size_t k = 1; k < u->ats.size(); ++k) {
                        const double yk = (double)cy0 - (double)(u->ats[k] - s_draw) * ppu;
                        if (yk < y_tail || yk > (double)cy0) continue;
                        if (yk < (double)g_L.top_y) continue;
                        const int lk = merge_member_lane(*u, k);
                        draw_merge_inner_note(g, cx, (float)yk, nr, g_L.k, lk, g_app.f_note_s);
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
        if (yc + nr < (double)g_L.top_y) continue;
        if (y_tail - nr > (double)cy0) continue;

        if (hgt > 2.0 && yc - y_tail > 2.0) {
            const float hw = nr - 6.0f * g_L.k;
            fill_round(g, RectF(cx - hw, (float)y_tail, hw * 2.0f, (float)(yc - y_tail)), hw,
                       lane_color(colorIdx, 135));
            fill_round(g, RectF(cx - hw + 5.0f, (float)y_tail, hw * 2.0f - 10.0f,
                                (float)(yc - y_tail)),
                       hw - 5.0f, lane_color(colorIdx, 85));
        }

        // 合并长条：条内串上被合并的原音符（小一号圆环 + 原始轨道的编号/颜色，糖葫芦），
        // 音头仍是下方到达判定点的大圆；各成员在自己的时刻位置随长条一起下落。
        if (const FoldUnit* u = merge_bar_unit(i)) {
            for (size_t k = 1; k < u->ats.size(); ++k) {
                const double yk = (double)cy0 - (double)(u->ats[k] - s_draw) * ppu;
                if (yk < (double)y_tail || yk > (double)cy0) continue;
                if (yk < (double)g_L.top_y) continue;   // 还在进场顶端之上
                const int lk = merge_member_lane(*u, k);
                draw_merge_inner_note(g, cx, (float)yk, nr, g_L.k, lk, g_app.f_note_s);
            }
        }

        // 对齐游戏后键帽是奶白的，音符环也是奶白的——加一层暗描边，
        // 让环在键面上仍然有边界（否则落到键上就"消失"了）。
        if (g_L.aligned) {
            stroke_circle(g, cx, (float)yc, nr + 3.0f, 2.0f, rgba(90, 34, 14, 120));
        }
        fill_circle(g, cx, (float)yc, nr + 5.0f, lane_color(colorIdx, 40));
        fill_circle(g, cx, (float)yc, nr - 1.0f, lane_color(colorIdx, 80));
        stroke_circle(g, cx, (float)yc, nr - 2.4f, 3.6f, rgba(245, 252, 248, 238));

        wchar_t num[4];
        // 编号跟颜色一起走显示轨（折叠谱 1 号轨全显示 1，不再显示原始音级号）
        swprintf(num, 4, L"%d", disp + 1);
        put_text(g, num, RectF(cx - nr, (float)yc - 14.0f * g_L.k, nr * 2.0f, 28.0f * g_L.k),
                 *g_app.f_note, rgba(255, 255, 252, 244), StringAlignmentCenter,
                 StringAlignmentCenter);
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
        std::wstring main, sub;
        if (need_align) {
            main = L"未对齐游戏 · " + align_key + L" 重新对齐 · " + manual_key + L" 手动";
            sub = L"自动对齐已尝试 " + std::to_wstring(kAutoAlignRetryMax) +
                  L" 次未成功；手动对齐可调按键大小 / 位置 / 间距并保存";
        } else {
            main = resume ? (L"已暂停 · 按 " + key + L" 继续 · 按" + restart_key + L"重开")
                          : (L"按 " + key + L" 开始");
            sub = resume
                ? std::wstring(L"音符停在暂停处；再次按下继续滚动")
                : (g_L.aligned ? L"已对齐游戏，音符停在起点等待开始"
                               : L"音符停在起点等待开始");
        }
        float bw = need_align ? 540.0f : 392.0f;
        if (!need_align && resume && g_app.f_title) {
            // 暂停行追加了「按F2重开」：按实际文字宽度撑开卡片，改绑成长键名也不会溢出
            RectF lay;
            if (g.MeasureString(main.c_str(), -1, g_app.f_title,
                                RectF(0.0f, 0.0f, 2000.0f, 40.0f), &lay) == Ok)
                bw = std::max(bw, lay.Width + 64.0f);
        }
        if (horiz && hg.card) bw = std::max(160.0f, std::min(bw, (hg.panel_r - hg.panel_l) - 32.0f * hg.k));
        const float bx = (horiz && hg.card)
                             ? hg.panel_l + ((hg.panel_r - hg.panel_l) - bw) * 0.5f
                             : ((float)g_L.win_w - bw) * 0.5f;
        const float by = horiz
                             ? (hg.card ? hg.panel_t + ((hg.panel_b - hg.panel_t) - 64.0f) * 0.5f
                                        : ((float)g_L.win_h * 0.5f - 32.0f))
                             : ((g_L.top_y + cy0) * 0.5f - 32.0f);   // 放在轨道中段：不挡住停在顶端的起始音符
        fill_round(g, RectF(bx, by, bw, 64.0f), 16.0f, rgba(120, 8, 10, 24));
        put_text(g, main.c_str(), RectF(bx, by + 9.0f, bw, 24.0f), *g_app.f_title,
                 need_align ? rgba(250, 255, 228, 142) : rgba(244, 248, 255, 250),
                 StringAlignmentCenter, StringAlignmentCenter);
        put_text(g, sub.c_str(), RectF(bx, by + 35.0f, bw, 18.0f), *g_app.f_tiny,
                 rgba(176, 196, 225, 235), StringAlignmentCenter, StringAlignmentCenter);
    }

    // 连击（结算框盖住这一带，结束后就别再画了，否则会从框下沿露出来）
    if (g_app.combo >= 2 && !g_app.finished) {
        const float combo_y = horiz
                                  ? (hg.card ? std::max(6.0f, hg.panel_t - 92.0f)
                                             : (g_L.top_y + 22.0f))
                                  : (cy0 - 214.0f);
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
        swprintf(buf, 64, L"%s / %s", a, b);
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
    g_app.sf.clear_bg();
    {
        Graphics g(g_app.sf.bg_dc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        draw_static(g);
    }
    const double dt = (double)(qpc_us() - t0);
    if (g_app.bakes == 0) g_app.bake_us[0] = dt;
    g_app.bake_us[1] += dt;
    ++g_app.bakes;
    g_app.dirty_bg = false;
}

// ---------------------------------------------------------------- 手动对齐（兜底）

struct ManualValues { float cx0, cy, spacing, key_r; };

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
    s.show_track_preview = true;
    s.judge_mode         = g_judge_mode;
    s.note_speed         = g_note_speed;
    s.visual_offset_ms   = (int)std::lround(g_app.visual_ms);
    s.judge_offset_ms    = (int)std::lround(g_app.judge_ms);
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
        fprintf(g_log,
                "manual-align: enter frame=%dx%d@(%d,%d) cx0=%.1f cy=%.1f spacing=%.1f key_r=%.1f\n",
                frame.w, frame.h, frame.x, frame.y, v.cx0, v.cy, v.spacing, v.key_r);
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
            fprintf(g_log, "manual-align: save failed cx0=%.1f cy=%.1f spacing=%.1f key_r=%.1f\n",
                    ma.cx0, ma.cy, ma.spacing, ma.key_r);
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
        fprintf(g_log,
                "manual-align: saved cx0=%.1f cy=%.1f spacing=%.1f key_r=%.1f client=%dx%d\n",
                ma.cx0, ma.cy, ma.spacing, ma.key_r, ma.client_w, ma.client_h);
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
    switch (g_manual_sel) {
    case 0:
        v.key_r = std::max(4.0f, std::min(800.0f, v.key_r + dir * (coarse ? 5.0f : 0.5f)));
        break;
    case 1:
        v.cx0 = std::max(0.0f, std::min((float)g_manual_frame.w,
                                       v.cx0 + dir * (coarse ? 10.0f : 1.0f)));
        break;
    case 2:
        v.cy = std::max(0.0f, std::min((float)g_manual_frame.h,
                                      v.cy + dir * (coarse ? 10.0f : 1.0f)));
        break;
    default:
        v.spacing = std::max(8.0f, std::min(1600.0f,
                                           v.spacing + dir * (coarse ? 5.0f : 0.5f)));
        break;
    }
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
    switch (row) {
    case 0:  mv.key_r = std::max(4.0f, std::min(800.0f, v)); break;
    case 1:  mv.cx0 = std::max(0.0f, std::min((float)g_manual_frame.w, v)); break;
    case 2:  mv.cy = std::max(0.0f, std::min((float)g_manual_frame.h, v)); break;
    default: mv.spacing = std::max(8.0f, std::min(1600.0f, v)); break;
    }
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

// ---------------------------------------------------------------- 主循环

// 演奏层只响应绑定键：播放/暂停 / 重新对齐 / 手动对齐 / 退出（+ 7 个轨道键在旁路处理）。
// 难度、HUD、底板、穿透、偏移以前是 F1–F4 / ←→ / [ ] 的运行时开关，现在全部
// 挪到主界面设置页，经命令行（或 settings.ini）在启动时决定，避免和游戏抢键。
// 启动后先对齐并停在起点，按播放/暂停键才开始滚动；再按暂停/继续；结束后同一键再来一次。
void handle_key(int vk) {
    // 退出键任何状态下都全局生效：手动对齐中、失焦在聊天窗口时都能按 F9 关掉叠加层
    if (vk == g_keys.exit) {
        if (g_log) {
            fprintf(g_log, "key-action: exit vk=%d (manual=%d)\n", vk, (int)g_manual_mode);
            fflush(g_log);
        }
        PostQuitMessage(0);
        return;
    }
    if (g_manual_mode) {               // 手动对齐中：其余按键交给调参面板
        handle_manual_key(vk);
        return;
    }
    if (vk == VK_ESCAPE) {
        // 对齐游戏后 Esc 是游戏自己的菜单键，不能拿来退我们的层；Esc 不可改绑。
        if (!g_L.aligned) PostQuitMessage(0);
        return;
    }
    if (vk == g_keys.play_pause) {
        const i64 now = qpc_us();
        const char* act = "play";
        if (g_app.finished) {
            reset_session();
            if (!g_app.running) start_playing(now);
            act = "replay";
        } else if (g_app.running) {
            pause_playing(now);
            act = "pause";
        } else {
            act = g_app.played_us > 0.0 ? "resume" : "play";
            start_playing(now);
        }
        if (g_log) {
            fprintf(g_log, "key-action: %s vk=%d\n", act, vk);
            fflush(g_log);
        }
        return;
    }
    if (vk == g_keys.restart) {
        // 重开本局：仅在暂停 / 待开始 / 曲终时响应；演奏滚动中忽略（先暂停再重开，防误触）
        if (g_app.demo || g_app.running) return;
        const i64 now = qpc_us();
        reset_session();
        if (!g_app.running) start_playing(now);   // 清空判定与连击后从头开始滚动
        if (g_log) {
            fprintf(g_log, "key-action: restart vk=%d\n", vk);
            fflush(g_log);
        }
        return;
    }
    if (vk == g_keys.realign) {
        if (g_log) {
            fprintf(g_log, "key-action: realign vk=%d\n", vk);
            fflush(g_log);
        }
        g_align_retry_n = 0;               // 手动对齐成功会清零；失败也给下一次 5 次重试预算
        g_align_gave_up = false;
        g_next_align_try_us = qpc_us() + 1500000;
        realign_now(&g_game);
        return;
    }
    if (vk == g_keys.manual_align) {
        if (g_log) {
            fprintf(g_log, "key-action: manual-align vk=%d\n", vk);
            fflush(g_log);
        }
        enter_manual_adjust();
        return;
    }
}

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        if (g_manual_mode) {
            const int mx = (int)(short)LOWORD(lp);
            const int my = (int)(short)HIWORD(lp);
            const int row = manual_row_at(mx, my);
            if (row >= 0) {
                g_manual_sel = row;
                const ManualRowGeom rg = manual_row_geom(row);
                if ((float)mx >= rg.trackL - 12.0f && (float)mx <= rg.trackR + 12.0f) {
                    g_manual_drag = row;
                    SetCapture(hwnd);
                    manual_drag_to_x(mx);   // 点击轨道任意位置直接跳到该值
                }
            }
            return 0;   // 手动对齐时不拖动窗口，避免窗口离开游戏客户区
        }
        if (!g_app.click_through) {
            ReleaseCapture();
            SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
        }
        return 0;
    }
    case WM_MOUSEMOVE:
        if (g_manual_mode && g_manual_drag >= 0) {
            manual_drag_to_x((int)(short)LOWORD(lp));
            return 0;
        }
        break;
    case WM_LBUTTONUP:
        if (g_manual_mode && g_manual_drag >= 0) {
            g_manual_drag = -1;
            ReleaseCapture();
            return 0;
        }
        break;
    case WM_CAPTURECHANGED:
        if (g_manual_drag >= 0) g_manual_drag = -1;
        break;
    case WM_SETCURSOR:
        if (g_manual_mode && LOWORD(lp) == HTCLIENT) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            if (g_manual_drag >= 0 || manual_slider_hover(pt.x, pt.y)) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
        }
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------- 画质探针
// 分层窗口 + GDI+ 有个老坑：往 32 位 DIB 里画半透明时，写进去的是
// 预乘 alpha 还是直通 alpha，实测不一致。这里画两个已知像素、读回来判定，
// 结果写到 render-probe.txt，用来决定 present 前要不要做一次预乘修正。

int run_probe() {
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return 1;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = 64;
    bi.bmiHeader.biHeight = -64;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib) {
        DeleteDC(dc);
        return 1;
    }
    HGDIOBJ old = SelectObject(dc, dib);
    std::memset(bits, 0, 64 * 64 * 4);

    {
        Graphics g(dc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintAntiAlias);
        SolidBrush a(rgba(128, 255, 255, 255));
        g.FillRectangle(&a, RectF(0.0f, 0.0f, 8.0f, 8.0f));
        SolidBrush b(rgba(128, 255, 0, 0));
        g.FillRectangle(&b, RectF(16.0f, 0.0f, 8.0f, 8.0f));
        SolidBrush c(rgba(255, 0, 255, 0));
        g.FillRectangle(&c, RectF(32.0f, 0.0f, 8.0f, 8.0f));
    }

    auto* px = (const BYTE*)bits;
    auto at = [&](int x, int y, int ch) { return (int)px[((size_t)y * 64 + x) * 4 + ch]; };
    FILE* f = _wfopen((exe_dir() + L"\\render-probe.txt").c_str(), L"wb");
    if (f) {
        fprintf(f, "white a=128 -> b=%d g=%d r=%d a=%d\n", at(4, 4, 0), at(4, 4, 1), at(4, 4, 2),
                at(4, 4, 3));
        fprintf(f, "red   a=128 -> b=%d g=%d r=%d a=%d\n", at(20, 4, 0), at(20, 4, 1),
                at(20, 4, 2), at(20, 4, 3));
        fprintf(f, "green a=255 -> b=%d g=%d r=%d a=%d\n", at(36, 4, 0), at(36, 4, 1),
                at(36, 4, 2), at(36, 4, 3));
        const char* verdict = (at(20, 4, 2) > 100) ? "PREMULTIPLIED" : "STRAIGHT";
        fprintf(f, "verdict: %s\n", verdict);
        fclose(f);
    }

    SelectObject(dc, old);
    DeleteObject(dib);
    DeleteDC(dc);
    return 0;
}

std::wstring exe_dir() {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH * 2);
    std::wstring p(buf, n);
    size_t pos = p.find_last_of(L"\\/");
    return pos == std::wstring::npos ? std::wstring(L".") : p.substr(0, pos);
}

int run_gui(const std::wstring& chart_path) {
    // 加载谱面
    std::string text;
    if (!file_read_all(chart_path, text)) {
        MessageBoxW(nullptr, (L"读不到谱面：\n" + chart_path).c_str(), L"布谷音盒", MB_ICONERROR);
        return 2;
    }
    ParseResult pr = chart_parse(text, g_app.chart);
    if (!pr.ok) {
        wchar_t msg[512];
        swprintf(msg, 512, L"谱面解析失败（第 %d 行）：%s", pr.line, from_u8(pr.msg).c_str());
        MessageBoxW(nullptr, msg, L"布谷音盒", MB_ICONERROR);
        return 3;
    }
    if (g_app.chart.notes.empty()) {
        MessageBoxW(nullptr, L"谱面里没有音符。", L"布谷音盒", MB_ICONERROR);
        return 4;
    }
    g_app.rating_key = chart_rating::key_from_path(chart_path);   // 曲终评分写到该键
    g_app.chart.sort_notes();
    sync_fold_from_chart();   // 同步谱面折叠信息；合并单元压缩成运行时长按视图，不写盘

    // 窗口
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"BuguBoxOverlay";
    if (!RegisterClassExW(&wc)) return 5;

    // 对齐游戏：先找窗口、抓一帧认键帽，再按实测几何建窗口。
    // 此刻自己的窗口还没建，抓不到自己画的轨道。
    GameGeom gg;
    if (g_app.want_align) {
        std::string why;
        if (align_to_game(gg, &why)) {
            apply_game_layout(gg);
            g_game = gg;
            g_aligned_by_manual = false;
        } else {
            // 自动识别失败：如果保存过手动对齐档案，按当前客户区换算直接兜底
            GameGeom frame, mg;
            if (studio::manual_align_valid(g_manual) && find_game(frame) &&
                make_manual_geom(frame, g_manual, &mg)) {
                gg = mg;
                apply_game_layout(gg);
                g_game = gg;
                g_aligned_by_manual = true;
                g_align_why.clear();
                if (g_log) {
                    fprintf(g_log, "manual-align: auto-align failed (%s), fallback to [align]\n",
                            why.c_str());
                    fflush(g_log);
                }
            } else {
                design_layout();
                g_align_why = why;
            }
        }
    } else {
        design_layout();
    }

    HWND hwnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW, wc.lpszClassName,
        L"布谷音盒 · 跟弹层", WS_POPUP, 0, 0, g_L.win_w, g_L.win_h,
        nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd) return 6;
    g_overlay_hwnd = hwnd;

    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    int x = 0, y = 0;
    if (g_L.aligned) {
        x = gg.x;
        y = gg.y;
    } else {
        x = (sw - g_L.win_w) / 2;
        y = sh > g_L.win_h + 80 ? 40 : 0;
    }
    // 未对齐独立演奏：显示时直接激活并取得键盘焦点（已对齐时仍不抢游戏焦点）
    SetWindowPos(hwnd, HWND_TOPMOST, x, y, g_L.win_w, g_L.win_h,
                 SWP_SHOWWINDOW | (g_L.aligned ? SWP_NOACTIVATE : 0u));
    focus_overlay_if_standalone();

    if (!g_app.sf.create(hwnd, g_L.win_w, g_L.win_h)) {
        DestroyWindow(hwnd);
        g_overlay_hwnd = nullptr;
        return 7;
    }
    build_fonts();

    // 对齐游戏后窗口盖满整个客户区：默认穿透，否则玩家点不到游戏里的按钮。
    // 设置页把「演奏时点击穿透」关掉时不加 WS_EX_TRANSPARENT（悬浮层自己接收鼠标）。
    if (g_L.aligned && g_click_through_pref) {
        g_app.click_through = true;
        LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex | WS_EX_TRANSPARENT);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    }

    // 键盘只读钩子（不注入、不拦截）
    HHOOK hook = SetWindowsHookExW(WH_KEYBOARD_LL, key_proc, GetModuleHandleW(nullptr), 0);
    const DWORD hook_err = hook ? 0 : GetLastError();
    if (!hook && !g_app.demo && !auto_play_armed() && g_app.test_keys.empty()) {
        // 没有钩子就收不到任何物理按键，手动跟弹判定完全不可用：明确提示并退出，
        // 不能静默显示一个"看似能用但按键无反应"的悬浮层。
        wchar_t msg[320];
        swprintf(msg, 320,
                 L"键盘钩子安装失败（错误码 %lu）：无法接收按键，跟弹判定不可用。\n\n"
                 L"请关闭可能拦截键盘钩子的安全软件后重试，或以管理员身份运行。",
                 (unsigned long)hook_err);
        MessageBoxW(hwnd, msg, L"布谷音盒", MB_ICONERROR | MB_OK);
        g_app.sf.destroy_all();
        DestroyWindow(hwnd);
        free_fonts();
        return 8;
    }

    timeBeginPeriod(1);
    g_app.start = qpc_us();   // 墙钟起点：--exit-after / --key-at 按它计时（重开不重置）
    reset_session();

    FILE* log = _wfopen((exe_dir() + L"\\app-run.log").c_str(), L"wb");
    g_log = log;
    if (log) {
        write_cli_warnings(log);
        if (!hook)
            fprintf(log, "hook: install failed err=%lu (demo/auto continues without keyboard input)\n",
                    (unsigned long)hook_err);
        fprintf(log,
                "chart=%s notes=%d fold=%d units=%d brick=%d dur_ms=%lld bpm=%g step=%d demo=%d speed=%.2f hook=%p\n",
                to_u8(chart_path).c_str(), (int)g_app.chart.notes.size(), g_fold_keys,
                (int)g_fold_units.size(), (int)g_brick, (long long)(g_app.chart.end_us() / 1000),
                g_app.chart.bpm, g_app.chart.step, (int)g_app.demo, g_app.speed, (void*)hook);
        fprintf(log, "judge=%s win_ms=%lld/%lld/%lld hold_ms=%lld@%d%%+%lld demo_off_us=%lld\n",
                jw().key, (long long)(jw().perfect / 1000), (long long)(jw().great / 1000),
                (long long)(jw().good / 1000), (long long)(jw().hold_miss_cap / 1000),
                jw().hold_miss_pct, (long long)(jw().hold_great / 1000),
                (long long)g_app.demo_off_us);
        fprintf(log,
                "align=%d win=%dx%d@(%d,%d) key_cx0=%.1f spacing=%.1f key_r=%.1f cy=%.1f "
                "panel=%.0f..%.0f glyphs=%d\n",
                (int)g_L.aligned, g_L.win_w, g_L.win_h, g_game.x, g_game.y, g_L.cx0,
                g_L.spacing, g_L.key_r, g_L.cy, g_L.panel_l, g_L.panel_r, (int)g_L.glyphs);
        if (g_aligned_by_manual)
            fprintf(log,
                    "manual-align: applied from settings.ini cx0=%.1f cy=%.1f spacing=%.1f "
                    "key_r=%.1f client=%dx%d\n",
                    g_L.cx0, g_L.cy, g_L.spacing, g_L.key_r, g_manual.client_w,
                    g_manual.client_h);
        fprintf(log, "env: elevated=%d raise_ok=%d\n", (int)g_was_elevated, (int)g_raise_ok);
        fprintf(log, "prefs: hud=%d panel=%d click_through=%d auto_align=%d visual_ms=%.0f "
                     "judge_ms=%.0f note_speed=%.1f travel_ms=%.0f\n",
                (int)g_app.hud, (int)g_app.panel, (int)g_click_through_pref,
                (int)g_app.want_align, g_app.visual_ms, g_app.judge_ms,
                studio::note_speed_seconds(g_note_speed), g_travel_ms);
        {
            std::string lanes;
            for (int i = 0; i < kLanes; ++i) {
                if (i) lanes += ",";
                lanes += to_u8(studio::key_token(g_keys.lane[i]));
            }
            fprintf(log, "keys: lane=%s play_pause=%s restart=%s realign=%s manual_align=%s exit=%s "
                         "brick_left=%s brick_right=%s brick_boost=%s\n",
                    lanes.c_str(),
                    to_u8(studio::key_token(g_keys.play_pause)).c_str(),
                    to_u8(studio::key_token(g_keys.restart)).c_str(),
                    to_u8(studio::key_token(g_keys.realign)).c_str(),
                    to_u8(studio::key_token(g_keys.manual_align)).c_str(),
                    to_u8(studio::key_token(g_keys.exit)).c_str(),
                    to_u8(studio::key_token(g_keys.brick_get(studio::keys::BrickLeft))).c_str(),
                    to_u8(studio::key_token(g_keys.brick_get(studio::keys::BrickRight))).c_str(),
                    to_u8(studio::key_token(g_keys.brick_get(studio::keys::BrickBoost))).c_str());
        }
        if (!g_align_why.empty()) fprintf(log, "align_fail=%s\n", g_align_why.c_str());
        if (!g_app.running)
            fprintf(log, "play: waiting for start (key=%s)\n",
                    to_u8(studio::key_token(g_keys.play_pause)).c_str());
        fflush(log);
    }

    i64 next = qpc_us();
    i64 fps_t0 = next;
    int fps_n = 0;
    g_app.fps_t0 = fps_t0;

    while (true) {
        MSG msg;
        bool quit = false;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                quit = true;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (quit) { auto_release_all(); break; }   // 退出前松开所有注入键，避免游戏里卡键

        i64 now = qpc_us();
        if (g_app.exit_after_ms > 0 &&
            now - g_app.start > g_app.exit_after_ms * 1000) {
            PostQuitMessage(0);
        }

        // 跟着游戏窗口走：改分辨率 / 挪位置 / 迟到的对齐机会
        poll_game_window(now);

        // 自动弹奏前台保护：只在「已对齐游戏」且游戏窗口存在、未处于手动对齐时，
        // 离开前台才暂停并松开已注入键（不向别的窗口打字），回到游戏后续播。
        // 未对齐时叠加层是桌面独立显示层（没有可注入的对齐目标），即便后台仍开着
        // 游戏窗口也不该因为“游戏不在前台”一直自动暂停；注入出口 auto_press 自身
        // 仍要求 game_in_foreground，不会把按键打进其它窗口。
        if (!g_app.demo && !g_manual_mode && auto_play_armed() &&
            g_L.aligned && game_window_present()) {
            if (!game_in_foreground()) {
                if (g_app.running) {
                    pause_playing(now);
                    auto_release_all();
                    g_focus_paused = true;
                    if (log) {
                        fprintf(log, "focus: target left foreground, auto-play paused\n");
                        fflush(log);
                    }
                }
            } else if (g_focus_paused) {
                g_focus_paused = false;
                if (g_app.paused && !g_app.finished) {
                    start_playing(now);
                    if (log) {
                        fprintf(log, "focus: target back in foreground, auto-play resumed\n");
                        fflush(log);
                    }
                }
            }
        } else if (g_focus_paused) {
            g_focus_paused = false;
        }

        // 未对齐独立演奏：叠层失去键盘焦点（鼠标点了别的应用 / 切到后台）时自动暂停，
        // 并松开仍按住的轨道（失焦后钩子不再拦截，抬起事件可能收不到）。
        // 不自动续播：点回叠层后按播放/暂停键继续。
        if (standalone_play_mode() && !standalone_overlay_focused() && g_app.running) {
            pause_playing(now);
            const i64 t_lost = song_us(now) - (i64)(g_app.judge_ms * 1000.0);
            const int nkeys = display_keys();
            for (int l = 0; l < nkeys; ++l)
                if (g_app.held[l]) release_lane(l, t_lost);
            if (log) {
                fprintf(log, "focus: standalone overlay lost foreground, paused\n");
                fflush(log);
            }
        }

        // 手动跟弹时前台切到别的程序：把仍按住的轨道按松手结算，避免 keyup 未入队
        // 导致长按卡住 / 被误算按满（自动弹奏与演示不走物理键盘按住态，不处理）。
        // 未对齐独立演奏已由上方失焦自动暂停处理，不在这里重复。
        if (!g_manual_mode && g_app.running && !g_app.demo && !auto_play_armed() &&
            !standalone_play_mode() && !input_target_active()) {
            const i64 t_lost = song_us(now) - (i64)(g_app.judge_ms * 1000.0);
            const int nkeys = display_keys();
            for (int l = 0; l < nkeys; ++l)
                if (g_app.held[l]) release_lane(l, t_lost);
            remap_release_all();   // 已注入游戏的固定键也松开，避免切走期间游戏卡键
        }

        // --key-at=：到点把合成按下/抬起写进同一个按键队列（调试开关；
        // 判定仍用事件时刻，和真实钩子事件走完全相同的分支）
        if (!g_app.test_keys.empty()) {
            const i64 elapsed_ms = (now - g_app.start) / 1000;
            for (auto& tk : g_app.test_keys) {
                if (!tk.down_sent && elapsed_ms >= tk.at_ms) {
                    tk.down_sent = true;
                    tk.up_at_ms = tk.at_ms + tk.hold_ms;
                    keyq_push(tk.vk, qpc_us(), true);
                    if (log) {
                        fprintf(log, "key-at: down vk=%d at %lldms\n", tk.vk,
                                (long long)elapsed_ms);
                        fflush(log);
                    }
                }
                if (tk.down_sent && !tk.up_sent && elapsed_ms >= tk.up_at_ms) {
                    tk.up_sent = true;
                    keyq_push(tk.vk, qpc_us(), false);
                }
            }
        }

        // 按键处理（钩子给的是事件时刻，判定用事件时刻而不是帧时刻）
        for (int i = 0; i < g_qn; ++i) {
            int vk = g_q[i].vk;
            if (g_manual_mode) {       // 手动对齐时按键全部交给面板，不判轨道、不触发操作键
                if (g_q[i].down) {
                    handle_key(vk);
                } else {
                    // 抬起不判定，但要清掉按住态：否则恢复演奏后会误以为仍按着长条。
                    // 键组（2K / 1K）的多键映射优先：非默认键抬起也要清按住态。
                    if (!group_key_event(vk, false, 0)) {
                        const int nkeys = display_keys();
                        for (int l = 0; l < nkeys; ++l) {
                            const int physIdx = display_folded() ? fold_key_index(l) : l;
                            if (vk == g_keys.lane[physIdx]) { release_lane(l, 0); break; }
                        }
                    }
                }
                continue;
            }
            bool lane_key = false;
            const i64 te = song_us_at(g_q[i].ts) - (i64)(g_app.judge_ms * 1000.0);
            if (brick_active()) {
                // 无轨接取：判定由盘子接触驱动；轨道键不参与判定（移动键由钩子吞掉并轮询读取）
                lane_key = false;
            } else if (key_groups_active()) {
                // 2K（横向 / 竖向）：F 轨组任意键 → 显示轨 0，J 轨组任意键 → 显示轨 1；
                // 1K：单组任意键 → 显示轨 0。
                lane_key = group_key_event(vk, g_q[i].down, te);
            } else {
                const int nkeys = display_keys();
                for (int l = 0; l < nkeys; ++l) {
                    // 折叠时玩家按的是显示轨对应的物理键（4k = D F J K），
                    // 非折叠时就是原始轨道键。
                    const int physIdx = display_folded() ? fold_key_index(l) : l;
                    if (vk == g_keys.lane[physIdx]) {
                        if (g_q[i].down) {
                            // 发声在 press_lane 内按命中原始音级处理；
                            // 已对齐游戏时 lane_sound_on() 为假，叠加层绝不发声。
                            press_lane(l, te);
                        } else {
                            release_lane(l, te);
                        }
                        lane_key = true;
                        break;
                    }
                }
            }
            // 操作键只在按下时处理：钩子现在也收 keyup，抬起再触发一次会让
            // 播放/暂停触发两遍、退出键重复投递。
            if (!lane_key && g_q[i].down) handle_key(vk);
        }
        g_qn = 0;
        if (g_q_dropped > 0) {
            const int lost = g_q_dropped;
            g_q_dropped = 0;
            if (log) {
                fprintf(log, "keyq: overflow dropped %d event(s), resync held keys\n", lost);
                fflush(log);
            }
            resync_held_keys();
        }

        // 时间推进
        i64 s = song_us(now);
        i64 tj = s - (i64)(g_app.judge_ms * 1000.0);
        if (g_app.running) {
            if (brick_active()) {
                // 无轨接取：独立判定状态机（盘子移动、短音/长条接取、自动发原始键）
                brick_tick(now, tj);
            } else {
            // 演示与自动弹奏共用"按谱面时刻喂判定"这条路径：
            // 演示(g_app.demo)只喂判定；自动弹奏(auto_play_armed)额外把对应按键注入游戏窗口。
            // 折叠谱的自动弹奏与手动跟弹一样按显示轨喂判定，注入交给折叠映射路径
            // （press_lane → judge_at → fold_inject_lanes / tick_fold_units）；普通 7 键谱
            // 仍由 auto_press 按原始轨道直接注入。注入键带 LLKHF_INJECTED，被 key_proc 过滤，
            // 不会再次进判定队列造成重复。
            if (g_app.demo || auto_play_armed()) {
                // 显示轨 l 当前按住的音符对应的结算时刻（多条时取最早结束的那条）；
                // 只遍历该轨的 holding 缓存，不再全谱扫描。
                auto holding_end = [](int l, i64* rel_out) -> bool {
                    bool found = false;
                    i64 best = 0;
                    for (size_t j : g_holding_idx[l]) {
                        const Note& hn = g_app.chart.notes[j];
                        const i64 rel = hn.at + hn.hold - g_app.demo_cut_us;
                        if (!found || rel < best) {
                            best = rel;
                            found = true;
                        }
                    }
                    if (found && rel_out) *rel_out = best;
                    return found;
                };
                // notes 按 at 升序且 demo_off_us 为常量：游标只推进到 t_press <= tj 的新音符，
                // 每帧不再从 0 遍历全谱（长谱 / 自动弹奏帧率不再随谱面长度退化）。
                while (g_demo_scan < g_app.chart.notes.size()) {
                    const size_t i = g_demo_scan;
                    const Note& n = g_app.chart.notes[i];
                    const i64 t_press = n.at + g_app.demo_off_us;
                    if (t_press > tj) break;
                    ++g_demo_scan;
                    if (g_app.judged[i] || g_app.holding[i]) continue;
                    const int l = note_display_lane(n);
                    if (g_app.held[l]) {
                        // 该显示轨上一音还没抬起（帧延迟积压 / 同轨快速连续音）：先按上一音自己的
                        // 结束时刻结算并抬起，否则 press_lane 会被 held 挡掉，本音随后被误判 MISS。
                        if (g_app.press_t[l] == t_press) continue;   // 本音已按过但没接住判定，别重发
                        i64 rel = 0;
                        if (holding_end(l, &rel))
                            release_lane(l, std::min(rel, t_press));
                        else
                            release_lane(l, std::min(g_app.press_t[l] + 60000, t_press));
                        if (!display_folded()) auto_release(l);
                    }
                    press_lane(l, t_press);
                    if (!display_folded()) auto_press(l);   // 自动弹奏：同一时刻把键注入游戏
                }
                const int nkeys = display_keys();
                for (int l = 0; l < nkeys; ++l) {
                    if (!g_app.held[l]) continue;
                    i64 rel = 0;
                    if (holding_end(l, &rel)) {
                        if (tj >= rel) {
                            release_lane(l, rel);
                            if (!display_folded()) auto_release(l);
                        }
                    } else if (tj - g_app.press_t[l] >= 60000) {
                        release_lane(l, tj);   // 单音：按 60ms 就抬，别挡住同轨下一个音
                        if (!display_folded()) auto_release(l);
                    }
                }
            }
            tick_fold_units(tj);
            tick_holds(tj);
            sweep_miss(tj);
            }
            if (s > g_app.chart.end_us() + 1200000) {
                g_app.running = false;
                g_app.finished = true;
                g_app.paused = false;
                auto_release_all();   // 曲终松开所有注入键
                lane_sound_stop_all();   // 曲终停止按键发声音
                // 曲终按本局判定结算评分并写 ratings.txt（演示 / 自动弹奏不计入玩家成绩）。
                chart_rating::Grade rg = chart_rating::Grade::None;
                bool rating_saved = false;
                if (!g_app.demo && !auto_play_armed() && !g_app.rating_key.empty()) {
                    rg = chart_rating::grade_from_counts(
                        g_app.count[kPerfect], g_app.count[kGreat], g_app.count[kGood],
                        g_app.count[kMiss]);
                    if (rg != chart_rating::Grade::None)
                        rating_saved = chart_rating::record(exe_dir(), g_app.rating_key, rg);
                }
                if (log) {
                    fprintf(log, "finish: score=%d combo_max=%d perfect=%d great=%d good=%d "
                                 "miss=%d\n",
                            g_app.score, g_app.max_combo, g_app.count[kPerfect],
                            g_app.count[kGreat], g_app.count[kGood], g_app.count[kMiss]);
                    if (rg != chart_rating::Grade::None)
                        fprintf(log, "rating: key=%s grade=%s acc=%.1f%% saved=%d\n",
                                to_u8(g_app.rating_key).c_str(),
                                to_u8(chart_rating::label(rg)).c_str(), accuracy(),
                                (int)rating_saved);
                    fflush(log);
                }
            }
        }
        g_app.fx.erase(std::remove_if(g_app.fx.begin(), g_app.fx.end(),
                                      [&](const Fx& e) { return now - e.t0 > 600000; }),
                       g_app.fx.end());

        // 绘制：静态层要重烘就先烘（换谱/开关底板才会发生）
        if (g_app.dirty_bg) bake_static();

        i64 t0 = qpc_us();
        g_app.sf.copy_bg();
        i64 tc = qpc_us();
        {
            Graphics g(g_app.sf.dc);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            g.SetTextRenderingHint(TextRenderingHintAntiAlias);
            g.SetPixelOffsetMode(PixelOffsetModeHalf);
            draw_dynamic(g, now);
        }
        i64 t1 = qpc_us();
        i64 t2 = g_app.sf.present();
        i64 t3 = qpc_us();

        g_app.sec_us[0] += (double)(tc - t0);
        g_app.draw_ms = (double)(t1 - t0) / 1000.0;
        g_app.ulw_ms = (double)t2 / 1000.0;

        // 统计
        double work = (double)(t3 - t0) / 1000.0;
        g_app.work_ms[g_app.work_i] = work;
        g_app.work_i = (g_app.work_i + 1) % 240;
        if (g_app.work_n < 240) g_app.work_n++;
        if ((g_app.work_n % 20) == 0) {
            double tmp[240];
            std::memcpy(tmp, g_app.work_ms, sizeof(double) * (size_t)g_app.work_n);
            std::sort(tmp, tmp + g_app.work_n);
            g_app.p50 = tmp[std::min(g_app.work_n - 1, (int)(g_app.work_n * 0.50))];
            g_app.p99 = tmp[std::min(g_app.work_n - 1, (int)(g_app.work_n * 0.99))];
        }

        ++fps_n;
        if (now - fps_t0 >= 500000) {
            g_app.fps = (int)(fps_n * 1000000LL / (now - fps_t0));
            fps_t0 = now;
            fps_n = 0;
        }

        // 帧节拍
        next += kFrameUs;
        i64 wait = next - qpc_us();
        if (wait > 1200) Sleep((DWORD)((wait - 600) / 1000));
        if (wait < -kFrameUs) next = qpc_us();
    }

    if (log) {
        const i64 t_exit = qpc_us();
        double played_ms = g_app.played_us / 1000.0;
        if (g_app.running)
            played_ms += (double)(t_exit - g_app.run_t0) * g_app.speed / 1000.0;
        fprintf(log, "clock: played_ms=%.0f song_ms=%lld running=%d finished=%d\n", played_ms,
                (long long)(song_us(t_exit) / 1000), (int)g_app.running, (int)g_app.finished);
        fprintf(log, "exit: fps=%d draw=%.2fms ulw=%.2fms p50=%.2fms p99=%.2fms frames=%d\n",
                g_app.fps, g_app.draw_ms, g_app.ulw_ms, g_app.p50, g_app.p99, g_app.frames);
        const char* name[5] = {"copy ", "notes", "fx   ", "text ", "end  "};
        double sum = 0;
        for (int i = 0; i < 5; ++i) {
            double ms = g_app.frames ? g_app.sec_us[i] / 1000.0 / g_app.frames : 0.0;
            sum += ms;
            fprintf(log, "  %s %.3f ms\n", name[i], ms);
        }
        fprintf(log, "  sum   %.3f ms\n", sum);
        fprintf(log, "bake: first=%.3f ms avg=%.3f ms n=%d\n",
                g_app.bake_us[0] / 1000.0,
                g_app.bakes ? g_app.bake_us[1] / 1000.0 / g_app.bakes : 0.0, g_app.bakes);
        fprintf(log,
                "judge[%s]: perfect=%d great=%d good=%d miss=%d combo_max=%d score=%d acc=%.1f%% "
                "long=%d full=%d cut=%d\n",
                jw().key, g_app.count[kPerfect], g_app.count[kGreat], g_app.count[kGood],
                g_app.count[kMiss], g_app.max_combo, g_app.score, accuracy(), g_app.long_n,
                g_app.hold_full, g_app.hold_cut);
        fclose(log);
        g_log = nullptr;
    }

    g_lane_sound.close();            // 退出：松开所有按键音并释放采样音频设备
    timeEndPeriod(1);
    if (hook) UnhookWindowsHookEx(hook);
    g_app.sf.destroy();
    DestroyWindow(hwnd);
    free_fonts();                    // 退出：释放 GDI+ 字体对象（须在 GdiplusShutdown 之前）
    return 0;
}

} // namespace

namespace {

// `--name=value` 取前缀之后的值（前缀长度自动计算，避免手写魔法偏移）。
bool opt_value(const std::wstring& a, const wchar_t* prefix, std::wstring* out) {
    const size_t n = std::wcslen(prefix);
    if (a.size() < n || a.compare(0, n, prefix) != 0) return false;
    if (out) *out = a.substr(n);
    return true;
}

// 解析毫秒偏移：必须整串是有限数字，夹紧到与设置页/设置文件一致的 ±100ms。
bool parse_ms_offset(const std::wstring& v, double* out) {
    if (v.empty()) return false;
    wchar_t* end = nullptr;
    const double d = std::wcstod(v.c_str(), &end);
    if (end == v.c_str() || *end != L'\0' || !std::isfinite(d)) return false;
    *out = std::max(-100.0, std::min(100.0, d));
    return true;
}

// 解析整串有限数字（用于速度等调试参数）；失败返回 false 并保持调用方默认值。
bool parse_double_strict(const std::wstring& v, double* out) {
    if (v.empty()) return false;
    wchar_t* end = nullptr;
    const double d = std::wcstod(v.c_str(), &end);
    if (end == v.c_str() || *end != L'\0' || !std::isfinite(d)) return false;
    *out = d;
    return true;
}

// 命令行键位覆盖：逐项校验。无法识别（如 ENTER/ESC 调试 token）或与其它绑定冲突时
// 只拒绝该项并提示，不把整组键位作废回退默认（避免一个坏 token 让所有覆盖静默失效）。
bool cli_bind(int idx, const std::wstring& tok) {
    const int k = studio::key_from_token(tok);
    if (!k || !studio::key_supported(k)) {
        cli_warn(L"布谷音盒: 忽略无法改绑的按键「%ls」（支持 A–Z、0–9、空格、方向键、F1–F12 与符号键 ; = , - . / ` [ \\ ] '）\n",
                 tok.c_str());
        return false;
    }
    for (int i = 0; i < studio::keys::Count; ++i) {
        if (i != idx && g_keys.get(i) == k) {
            cli_warn(L"布谷音盒: 忽略按键绑定「%ls」：已绑定给「%ls」\n",
                     tok.c_str(), studio::binding_name(i).c_str());
            return false;
        }
    }
    for (int b = 0; b < studio::keys::BrickKeyCount; ++b) {
        if (g_keys.brick_get(b) == k) {
            cli_warn(L"布谷音盒: 忽略按键绑定「%ls」：已用于「%ls」\n",
                     tok.c_str(), studio::brick_binding_name(b).c_str());
            return false;
        }
    }
    // 动作键不能占用键组（2K F/J 轨、1K）里的键（与 7 个轨道键重叠允许）
    if (idx >= studio::keys::LaneCount) {
        const int hg = studio::group_find_key(g_keys, k);
        if (hg >= 0) {
            cli_warn(L"布谷音盒: 忽略按键绑定「%ls」：已用于「%ls」\n",
                     tok.c_str(), studio::group_binding_name(hg).c_str());
            return false;
        }
    }
    g_keys.set(idx, k);
    return true;
}

// 无轨接取键位命令行覆盖（左移 / 右移 / 加速）：受支持、三键互不重复、不与轨道键 / 动作键冲突（可与 1K/2K 键组重叠）。
bool cli_bind_brick(int which, const std::wstring& tok) {
    const int k = studio::key_from_token(tok);
    if (!k || !studio::key_supported_brick(k)) {
        cli_warn(L"布谷音盒: 忽略无法改绑的无轨接取按键「%ls」\n", tok.c_str());
        return false;
    }
    for (int i = 0; i < studio::keys::Count; ++i) {
        if (g_keys.get(i) == k) {
            cli_warn(L"布谷音盒: 忽略无轨接取按键「%ls」：已绑定给「%ls」\n",
                     tok.c_str(), studio::binding_name(i).c_str());
            return false;
        }
    }
    for (int b = 0; b < studio::keys::BrickKeyCount; ++b) {
        if (b != which && g_keys.brick_get(b) == k) {
            cli_warn(L"布谷音盒: 忽略无轨接取按键「%ls」：已用于「%ls」\n",
                     tok.c_str(), studio::brick_binding_name(b).c_str());
            return false;
        }
    }
    g_keys.brick_set(which, k);
    return true;
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int) {
    // DPI：按物理像素布局，避免被系统缩放拉糊
    using SetCtxFn = BOOL(WINAPI*)(void*);
    if (auto* u32 = GetModuleHandleW(L"user32.dll")) {
        auto fn = reinterpret_cast<SetCtxFn>(
            reinterpret_cast<void*>(GetProcAddress(u32, "SetProcessDpiAwarenessContext")));
        if (fn) fn((void*)-4);   // PER_MONITOR_AWARE_V2
        else SetProcessDPIAware();
    }

    GdiplusStartupInput gsi;
    ULONG_PTR token = 0;
    if (GdiplusStartup(&token, &gsi, nullptr) != Ok) return 1;

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool probe = false;
    bool no_elevate = false;
    bool studio_mode = (argc <= 1);       // 无参数启动默认进入主界面
    bool studio_no_elevate = false;       // 跟弹层以普通权限启动（跳过 UAC，验证对齐画面用）
    std::wstring studio_page, studio_chart, studio_import;
    std::wstring path;

    // 演奏偏好与键位：先读程序目录 settings.ini 作默认值，命令行参数随后覆盖
    // （主界面走自己的模型与同一份 settings.ini；直接启动播放层也能读到改键）。
    {
        studio::SettingsState prefs;
        studio::KeyBindings kb;
        studio::ManualAlign ma;
        if (studio::load_settings_ini(studio::default_settings_path(), prefs, kb, ma)) {
            g_judge_mode = std::max(0, std::min(kJudgeWindowCount - 1, prefs.judge_mode));
            g_note_speed = studio::clamp_note_speed(prefs.note_speed);
            g_travel_ms = studio::note_speed_travel_ms(g_note_speed);
            g_app.hud = prefs.show_hud;
            g_app.panel = prefs.show_panel;
            g_app.visual_ms = (double)prefs.visual_offset_ms;
            g_app.judge_ms = (double)prefs.judge_offset_ms;
            g_app.want_align = prefs.auto_calibrate;
            g_click_through_pref = prefs.click_through;
            g_targets = prefs.targets;
            g_consent = prefs.consent;
            g_auto_play = prefs.auto_play;
            if (studio::key_bindings_valid(kb)) g_keys = kb;
            if (studio::manual_align_valid(ma)) g_manual = ma;
        }
    }

    // 命令行解析状态与表驱动分派：无值开关 → flags，--name=value → vals。
    struct CliState {
        bool probe = false;
        bool no_elevate = false;
        bool studio_mode = false;
        bool studio_no_elevate = false;
        std::wstring studio_page, studio_chart, studio_import;
        std::wstring path;
        double num = 0.0;
    } cli;
    cli.probe = probe;
    cli.no_elevate = no_elevate;
    cli.studio_mode = studio_mode;
    cli.studio_no_elevate = studio_no_elevate;
    cli.studio_page = studio_page;
    cli.studio_chart = studio_chart;
    cli.studio_import = studio_import;

    using FlagFn = void (*)(CliState&);
    using ValFn  = void (*)(CliState&, const std::wstring&);
    struct FlagOpt { const wchar_t* name; FlagFn fn; };
    struct ValOpt  { const wchar_t* prefix; ValFn fn; };

    const FlagOpt flags[] = {
        {L"--selftest", [](CliState& s) { s.probe = true; }},
        {L"--studio", [](CliState& s) { s.studio_mode = true; }},
        {L"--studio-no-elevate", [](CliState& s) {
             s.studio_mode = true;
             s.studio_no_elevate = true;
         }},
        {L"--demo", [](CliState&) { g_app.demo = true; }},
        {L"--auto-play", [](CliState&) { g_auto_play = true; }},   // 闸一；闸二 consent 另校验
        {L"--no-align", [](CliState&) { g_app.want_align = false; }},
        {L"--no-elevate", [](CliState& s) { s.no_elevate = true; }},
        {L"--dump-grab", [](CliState&) { g_dump_grab = true; }},
        {L"--no-click-through", [](CliState&) { g_click_through_pref = false; }},
    };

    const ValOpt vals[] = {
        {L"--studio-page=", [](CliState& s, const std::wstring& v) {
             s.studio_mode = true;
             s.studio_page = v;
         }},
        {L"--studio-chart=", [](CliState& s, const std::wstring& v) {
             s.studio_mode = true;
             s.studio_chart = v;
         }},
        {L"--studio-import=", [](CliState& s, const std::wstring& v) {
             s.studio_mode = true;
             s.studio_import = v;
         }},
        {L"--hud=", [](CliState&, const std::wstring& v) {
             if (v == L"1") g_app.hud = true;
             else if (v == L"0") g_app.hud = false;
             else cli_warn(L"布谷音盒: 忽略 --hud=「%ls」（只接受 0 或 1）\n", v.c_str());
         }},
        {L"--visual-offset=", [](CliState& s, const std::wstring& v) {
             if (parse_ms_offset(v, &s.num)) g_app.visual_ms = s.num;
             else cli_warn(L"布谷音盒: 忽略 --visual-offset=「%ls」（需为 -100..100 的毫秒数）\n", v.c_str());
         }},
        {L"--judge-offset=", [](CliState& s, const std::wstring& v) {
             if (parse_ms_offset(v, &s.num)) g_app.judge_ms = s.num;
             else cli_warn(L"布谷音盒: 忽略 --judge-offset=「%ls」（需为 -100..100 的毫秒数）\n", v.c_str());
         }},
        {L"--keys=", [](CliState&, const std::wstring& v) {
             // 逗号分隔 7 个轨道键（A,S,D,F,J,K,L）；全部受支持且互不重复、不与其它绑定冲突才采用
             int tmp[kLanes] = {};
             int n = 0;
             bool ok = true;
             std::wstring bad;
             size_t p = 0;
             while (p <= v.size()) {
                 size_t c = v.find(L',', p);
                 if (c == std::wstring::npos) c = v.size();
                 const std::wstring tok = v.substr(p, c - p);
                 const int k = studio::key_from_token(tok);
                 if (n >= kLanes || !k || !studio::key_supported(k)) {
                     ok = false;
                     bad = tok;
                     break;
                 }
                 for (int j = 0; j < n; ++j)
                     if (tmp[j] == k) { ok = false; bad = tok; break; }
                 if (!ok) break;
                 for (int idx = studio::keys::LaneCount; idx < studio::keys::Count; ++idx)
                     if (g_keys.get(idx) == k) { ok = false; bad = tok; break; }
                 if (!ok) break;
                 for (int b = 0; b < studio::keys::BrickKeyCount; ++b)
                     if (g_keys.brick_get(b) == k) { ok = false; bad = tok; break; }
                 if (!ok) break;
                 tmp[n++] = k;
                 if (c >= v.size()) break;
                 p = c + 1;
             }
             if (ok && n == kLanes) {
                 for (int j = 0; j < kLanes; ++j) g_keys.lane[j] = tmp[j];
             } else if (!ok) {
                 cli_warn(L"布谷音盒: 忽略 --keys（按键「%ls」无效、重复或与其它绑定冲突）\n", bad.c_str());
             } else {
                 cli_warn(L"布谷音盒: 忽略 --keys（需要正好 7 个逗号分隔的按键）\n");
             }
         }},
        {L"--key-play-pause=", [](CliState&, const std::wstring& v) { cli_bind(studio::keys::PlayPause, v); }},
        {L"--key-restart=", [](CliState&, const std::wstring& v) { cli_bind(studio::keys::Restart, v); }},
        {L"--key-realign=", [](CliState&, const std::wstring& v) { cli_bind(studio::keys::Realign, v); }},
        {L"--key-manual-align=", [](CliState&, const std::wstring& v) { cli_bind(studio::keys::ManualAlign, v); }},
        {L"--key-exit=", [](CliState&, const std::wstring& v) { cli_bind(studio::keys::Exit, v); }},
        {L"--key-brick-left=", [](CliState&, const std::wstring& v) {
             cli_bind_brick(studio::keys::BrickLeft, v);
         }},
        {L"--key-brick-right=", [](CliState&, const std::wstring& v) {
             cli_bind_brick(studio::keys::BrickRight, v);
         }},
        {L"--key-brick-boost=", [](CliState&, const std::wstring& v) {
             cli_bind_brick(studio::keys::BrickBoost, v);
         }},
        {L"--key-at=", [](CliState& s, const std::wstring& v) {
             // 调试：会话内指定时刻投递合成按键（走与钩子相同的分发），
             // 格式 <ms>:<token>[:<hold_ms>]，如 2000:Q,2500:J:300
             size_t p = 0;
             while (p <= v.size()) {
                 size_t c = v.find(L',', p);
                 if (c == std::wstring::npos) c = v.size();
                 const std::wstring item = v.substr(p, c - p);
                 const size_t colon = item.find(L':');
                 if (colon != std::wstring::npos && parse_double_strict(item.substr(0, colon), &s.num)) {
                     std::wstring rest = item.substr(colon + 1);
                     i64 hold = 45;
                     const size_t colon2 = rest.find(L':');
                     if (colon2 != std::wstring::npos) {
                         double hv = 0.0;
                         const std::wstring htxt = rest.substr(colon2 + 1);
                         if (parse_double_strict(htxt, &hv)) hold = (i64)std::min(10000.0, std::max(0.0, hv));
                         rest = rest.substr(0, colon2);
                     }
                     const int vk = studio::key_from_token(rest);
                     if (vk) {
                         TestKey tk;
                         tk.at_ms = (i64)std::min(1.0e9, std::max(0.0, s.num));
                         tk.vk = vk;
                         tk.hold_ms = hold;
                         g_app.test_keys.push_back(tk);
                     }
                 }
                 if (c >= v.size()) break;
                 p = c + 1;
             }
         }},
        {L"--hold-cut=", [](CliState& s, const std::wstring& v) {
             if (parse_double_strict(v, &s.num))
                 g_app.demo_cut_us = (i64)(std::min(1.0e9, std::max(0.0, s.num)) * 1000.0);
         }},
        {L"--demo-offset=", [](CliState& s, const std::wstring& v) {
             if (parse_double_strict(v, &s.num))
                 g_app.demo_off_us = (i64)(std::min(1.0e9, std::max(0.0, s.num)) * 1000.0);
         }},
        {L"--note-speed=", [](CliState&, const std::wstring& v) {
             const int tenths = studio::parse_note_speed_seconds(v);
             if (tenths > 0) {
                 g_note_speed = studio::clamp_note_speed(tenths);
                 g_travel_ms = studio::note_speed_travel_ms(g_note_speed);
             } else {
                 cli_warn(L"布谷音盒: 忽略 --note-speed=「%ls」（需为 0.1–5.0 的秒数，最多一位小数）\n",
                          v.c_str());
             }
         }},
        {L"--judge=", [](CliState&, const std::wstring& v) {
             for (int k = 0; k < kJudgeWindowCount; ++k)
                 if (v == from_u8(kJudgeWindows[k].key)) g_judge_mode = k;
         }},
        {L"--panel=", [](CliState&, const std::wstring& v) {
             if (v == L"1") g_app.panel = true;
             else if (v == L"0") g_app.panel = false;
             else cli_warn(L"布谷音盒: 忽略 --panel=「%ls」（只接受 0 或 1）\n", v.c_str());
         }},
        {L"--speed=", [](CliState& s, const std::wstring& v) {
             if (parse_double_strict(v, &s.num)) g_app.speed = std::max(0.25, std::min(20.0, s.num));
             else cli_warn(L"布谷音盒: 忽略 --speed=「%ls」（需为数字）\n", v.c_str());
         }},
        {L"--exit-after=", [](CliState& s, const std::wstring& v) {
             if (parse_double_strict(v, &s.num))
                 g_app.exit_after_ms = (i64)std::min(1.0e9, std::max(0.0, s.num));
         }},
        {L"--at=", [](CliState& s, const std::wstring& v) {
             if (parse_double_strict(v, &s.num))
                 g_app.freeze_at = (i64)std::llround(std::min(1.0e9, std::max(0.0, s.num)) * 1000.0);   // ms
         }},
    };

    for (int i = 1; i < argc; ++i) {
        const std::wstring a = argv[i];
        bool matched = false;
        for (const FlagOpt& f : flags) {
            if (a != f.name) continue;
            f.fn(cli);
            matched = true;
            break;
        }
        if (!matched) {
            std::wstring v;
            for (const ValOpt& o : vals) {
                if (!opt_value(a, o.prefix, &v)) continue;
                o.fn(cli, v);
                matched = true;
                break;
            }
        }
        // 未知选项忽略（避免拼错的 --xxx 被当成谱面路径）；其余非选项参数视为谱面路径
        if (!matched && !a.empty() && a[0] != L'-') cli.path = a;
    }
    probe = cli.probe;
    no_elevate = cli.no_elevate;
    studio_mode = cli.studio_mode;
    studio_no_elevate = cli.studio_no_elevate;
    studio_page = cli.studio_page;
    studio_chart = cli.studio_chart;
    studio_import = cli.studio_import;
    path = cli.path;
    if (!studio::key_bindings_valid(g_keys)) {
        cli_warn(L"布谷音盒: 命令行键位存在冲突，已退回默认键位\n");
        g_keys = studio::KeyBindings{};
    }

    int rc = 0;
    xg::ensure_directory(exe_dir() + L"\\charts");   // 程序目录缺少 charts 时自动创建
    if (studio_mode) {
        // 主界面不经过跟弹层日志链路：命令行告警追加写入同一份 app-run.log，保证可见
        if (!g_cli_warnings.empty()) {
            if (FILE* f = _wfopen((exe_dir() + L"\\app-run.log").c_str(), L"ab")) {
                write_cli_warnings(f);
                fclose(f);
            }
        }
        // 主界面是普通桌面窗口：不需要提权，也不经过悬浮层/钩子链路
        rc = studio::run_ui(GetModuleHandleW(nullptr), studio_page, studio_chart,
                            studio_no_elevate, studio_import);
    } else if (probe) {
        rc = run_probe();
    } else {
        // 游戏是管理员进程，不提权就既抬不起窗口、也收不到它的按键
        g_was_elevated = self_elevated();
        if (!no_elevate && !g_was_elevated) {
            if (relaunch_elevated()) {
                if (argv) LocalFree(argv);
                GdiplusShutdown(token);
                return 0;               // 交给提权后的自己跑
            }
        }
        if (path.empty()) path = exe_dir() + L"\\charts\\小星星.xbgd";
        rc = run_gui(path);
    }

    if (argv) LocalFree(argv);
    GdiplusShutdown(token);
    return rc;
}

// app_main.cpp —— 布谷音盒（BuguBox）主程序入口与跟弹悬浮层
//
// 职责：
//   · 入口：命令行解析、读取 settings.ini、GDI+ 初始化与退出清理；无参数启动进入主界面
//     （studio_shell.cpp：曲库 / 编谱器 / 设置），带谱面或跟弹参数时进入悬浮层。
//   · 跟弹悬浮层：分层窗口叠加与点击穿透、目标窗口识别与键帽对齐（自动 + 手动兜底）、
//     键盘钩子与自动弹奏注入（A S D F J K L）、判定（7 轨 / 多键折叠 / 布谷接盘 / 布谷传说 /
//     布谷御环 / 布谷快跑）、静态层预烘焙与逐帧绘制、曲终评分与运行日志 app-run.log。
//   · 未对齐独立演奏时的按键 / 自动弹奏采样发声（lane_sound.cpp）。
// 源码按职责拆为 app_*.inl 节段文件（在同一匿名命名空间内 #include，共享全局状态）：
//   app_core / app_align / app_input / app_inject / app_judge / app_modes / app_stage /
//   app_defense / app_render / app_loop / app_probe / app_cli。
// 谱面解析与导入导出见 score.cpp、midi_import.cpp、json_chart.cpp、chart_export.cpp；
// 键位映射 / 折叠规则见 key_fold.h；目标窗口识别见 target_finder.cpp。

#include <windows.h>
#include <objidl.h>      // GDI+ 头依赖 PROPID 等 COM 类型
#include <propidl.h>
#include <gdiplus.h>
#include <d3d11_1.h>     // GPU 渲染：D3D11 + DXGI 1.2 + Direct2D 1.1 + DirectWrite + DirectComposition
#include <dxgi1_2.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <dcomp.h>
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
#include <unordered_map>
#include <vector>

#include "score.h"
#include "chart_rating.h"
#include "key_fold.h"
#include "lane_sound.h"
#include "studio_ui.h"
#include "studio_model.h"
#include "settings_store.h"
#include "target_finder.h"
#include "common_util.h"
#include "defense_input.h"

// WIN32_LEAN_AND_MEAN 把 mmsystem 排除掉了，计时器精度这两只单独声明
extern "C" {
__declspec(dllimport) UINT WINAPI timeBeginPeriod(UINT);
__declspec(dllimport) UINT WINAPI timeEndPeriod(UINT);
}

using namespace xg;

// 跟弹层渲染包装层（app_gfx.inl）沿用 GDI+ 的值类型与枚举常量，只把绘制对象换成
// 「GDI+ / Direct2D 双后端」同名包装类（Graphics / Pen / SolidBrush / ...）。
// 这里只引入值类型与枚举，不引入 Gdiplus::Graphics 等绘制类，避免与包装类重名。
using Gdiplus::Color;
using Gdiplus::RectF;
using Gdiplus::PointF;
using Gdiplus::StringAlignment;
using Gdiplus::StringAlignmentNear;
using Gdiplus::StringAlignmentCenter;
using Gdiplus::StringAlignmentFar;
using Gdiplus::StringFormatFlagsNoWrap;
using Gdiplus::FontStyle;
using Gdiplus::FontStyleRegular;
using Gdiplus::FontStyleBold;
using Gdiplus::Unit;
using Gdiplus::UnitPixel;
using Gdiplus::LineJoin;
using Gdiplus::LineJoinRound;
using Gdiplus::LineCap;
using Gdiplus::LineCapRound;
using Gdiplus::DashCap;
using Gdiplus::DashCapRound;
using Gdiplus::DashStyle;
using Gdiplus::DashStyleDot;
using Gdiplus::CombineMode;
using Gdiplus::CombineModeIntersect;
using Gdiplus::SmoothingMode;
using Gdiplus::SmoothingModeAntiAlias;
using Gdiplus::TextRenderingHint;
using Gdiplus::TextRenderingHintAntiAlias;
using Gdiplus::PixelOffsetMode;
using Gdiplus::PixelOffsetModeHalf;
using Gdiplus::Status;
using Gdiplus::Ok;
using Gdiplus::GdiplusStartupInput;
using Gdiplus::GdiplusStartup;
using Gdiplus::GdiplusShutdown;

namespace {

// 主界面启动跟弹层时经 --parent-pid= 传入主进程 PID；主进程退出（含被强制结束）后，
// 跟弹层在主循环检测到父进程句柄已置信号，自动走正常退出流程（松开所有注入键）。
DWORD g_parent_pid = 0;

// 以下节段文件共同构成跟弹层单编译单元（同一匿名命名空间）：
#include "app_core.inl"
#include "app_gfx.inl"
#include "app_align.inl"
#include "app_input.inl"
#include "app_inject.inl"
#include "app_judge.inl"
#include "app_modes.inl"
#include "app_stage.inl"
#include "app_defense.inl"
#include "app_render.inl"
#include "app_loop.inl"
#include "app_probe.inl"

} // namespace

namespace {

#include "app_cli.inl"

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
    // 命令行解析状态与表驱动分派：无值开关 → flags，--name=value → vals。
    struct CliState {
#ifdef BUGUBOX_DEV_TOOLS
        bool probe = false;
#endif
        bool no_elevate = false;
        bool studio_mode = false;
        bool studio_no_elevate = false;
#ifdef BUGUBOX_DEV_TOOLS
        std::wstring studio_import;
#endif
        std::wstring studio_page, studio_chart;
        std::wstring path;
        double num = 0.0;
    } cli;
    cli.studio_mode = (argc <= 1);        // 无参数启动默认进入主界面
    // cli.studio_no_elevate：跟弹层以普通权限启动（跳过 UAC，验证对齐画面用）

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
            apply_fps_limit(prefs.fps_limit);
            g_app.judge_rect = prefs.show_judge_rect;
            g_brick_mouse = prefs.brick_mouse;
            g_defense_mouse = prefs.defense_mouse;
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
    using FlagFn = void (*)(CliState&);
    using ValFn  = void (*)(CliState&, const std::wstring&);
    struct FlagOpt { const wchar_t* name; FlagFn fn; };
    struct ValOpt  { const wchar_t* prefix; ValFn fn; };

    const FlagOpt flags[] = {
#ifdef BUGUBOX_DEV_TOOLS
        {L"--selftest", [](CliState& s) { s.probe = true; }},
#endif
        {L"--studio", [](CliState& s) { s.studio_mode = true; }},
        {L"--studio-no-elevate", [](CliState& s) {
             s.studio_mode = true;
             s.studio_no_elevate = true;
         }},
        {L"--demo", [](CliState&) { g_app.demo = true; }},
        {L"--auto-play", [](CliState&) { g_auto_play = true; }},   // 闸一；闸二 consent 另校验
        {L"--no-align", [](CliState&) { g_app.want_align = false; }},
        {L"--no-elevate", [](CliState& s) { s.no_elevate = true; }},
#ifdef BUGUBOX_DEV_TOOLS
        {L"--dump-grab", [](CliState&) { g_dump_grab = true; }},
#endif
        {L"--trace-slow", [](CliState&) { g_trace_slow = true; }},
        {L"--log-verbose", [](CliState&) { g_log_verbose = true; }},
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
#ifdef BUGUBOX_DEV_TOOLS
        {L"--studio-import=", [](CliState& s, const std::wstring& v) {
             s.studio_mode = true;
             s.studio_import = v;
         }},
#endif
        {L"--judge-rect=", [](CliState&, const std::wstring& v) {
             if (v == L"1") g_app.judge_rect = true;
             else if (v == L"0") g_app.judge_rect = false;
             else cli_warn(L"布谷音盒: 忽略 --judge-rect=「%ls」（只接受 0 或 1）\n", v.c_str());
         }},
        {L"--brick-mouse=", [](CliState&, const std::wstring& v) {
             if (v == L"1") g_brick_mouse = true;
             else if (v == L"0") g_brick_mouse = false;
             else cli_warn(L"布谷音盒: 忽略 --brick-mouse=「%ls」（只接受 0 或 1）\n", v.c_str());
         }},
        {L"--defense-mouse=", [](CliState&, const std::wstring& v) {
             if (v == L"1") g_defense_mouse = true;
             else if (v == L"0") g_defense_mouse = false;
             else cli_warn(L"布谷音盒: 忽略 --defense-mouse=「%ls」（只接受 0 或 1）\n", v.c_str());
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
             std::wstring toks[kLanes];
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
                 tmp[n] = k;
                 toks[n] = tok;
                 ++n;
                 if (c >= v.size()) break;
                 p = c + 1;
             }
             if (ok && n == kLanes) {
                 // 先用候选键位整体替换，再逐轨按统一冲突规则校验（重复 / 动作键 / 布谷接盘键）
                 studio::KeyBindings cand = g_keys;
                 for (int j = 0; j < kLanes; ++j) cand.lane[j] = tmp[j];
                 for (int j = 0; j < kLanes; ++j) {
                     studio::BindTarget t;
                     t.kind = studio::BindKind::Lane;
                     t.index = j;
                     if (studio::key_bind_check(cand, t, tmp[j]).code != studio::BindCheck::Code::Ok) {
                         ok = false;
                         bad = toks[j];
                         break;
                     }
                 }
                 if (ok)
                     for (int j = 0; j < kLanes; ++j) g_keys.lane[j] = tmp[j];
             }
             if (!ok) {
                 cli_warn(L"布谷音盒: 忽略 --keys（按键「%ls」无效、重复或与其它绑定冲突）\n", bad.c_str());
             } else if (n != kLanes) {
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
        {L"--key-stage-left=", [](CliState&, const std::wstring& v) {
             cli_bind_stage(studio::keys::StageLeft, v);
         }},
        {L"--key-stage-up=", [](CliState&, const std::wstring& v) {
             cli_bind_stage(studio::keys::StageUp, v);
         }},
        {L"--key-stage-right=", [](CliState&, const std::wstring& v) {
             cli_bind_stage(studio::keys::StageRight, v);
         }},
        {L"--key-defense-up=", [](CliState&, const std::wstring& v) {
             cli_bind_defense(studio::keys::DefenseUp, v);
         }},
        {L"--key-defense-down=", [](CliState&, const std::wstring& v) {
             cli_bind_defense(studio::keys::DefenseDown, v);
         }},
        {L"--key-defense-left=", [](CliState&, const std::wstring& v) {
             cli_bind_defense(studio::keys::DefenseLeft, v);
         }},
        {L"--key-defense-right=", [](CliState&, const std::wstring& v) {
             cli_bind_defense(studio::keys::DefenseRight, v);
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
        {L"--fps-limit=", [](CliState& s, const std::wstring& v) {
             if (parse_double_strict(v, &s.num) && s.num > 0.0) {
                 apply_fps_limit((int)std::llround(std::min(100000.0, s.num)));
             } else {
                 cli_warn(L"布谷音盒: 忽略 --fps-limit=「%ls」（需为 30–240 的数字）\n", v.c_str());
             }
         }},
#ifdef BUGUBOX_DEV_TOOLS
        {L"--render=", [](CliState&, const std::wstring& v) {
             if (v == L"gpu") g_render_mode = 1;
             else if (v == L"gdi") g_render_mode = 2;
             else if (v == L"auto") g_render_mode = 0;
             else cli_warn(L"布谷音盒: 忽略 --render=「%ls」（只接受 gpu / gdi / auto）\n", v.c_str());
         }},
#endif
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
        {L"--parent-pid=", [](CliState&, const std::wstring& v) {
             unsigned long pid = 0;
             bool ok = !v.empty();
             for (wchar_t ch : v) {
                 if (ch < L'0' || ch > L'9') { ok = false; break; }
                 pid = pid * 10 + (unsigned long)(ch - L'0');
                 if (pid > 0xFFFFFFFFul) { ok = false; break; }
             }
             if (ok && pid > 0) g_parent_pid = (DWORD)pid;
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
    if (!studio::key_bindings_valid(g_keys)) {
        cli_warn(L"布谷音盒: 命令行键位存在冲突，已退回默认键位\n");
        g_keys = studio::KeyBindings{};
    }

    int rc = 0;
    xg::ensure_directory(module_dir() + L"\\charts");   // 程序目录缺少 charts 时自动创建
    if (cli.studio_mode) {
        // 主界面不经过跟弹层日志链路：命令行告警追加写入同一份 app-run.log，保证可见
        if (!g_cli_warnings.empty()) {
            if (FILE* f = _wfopen((module_dir() + L"\\app-run.log").c_str(), L"ab")) {
                write_cli_warnings(f);
                fclose(f);
            }
        }
        // 主界面是普通桌面窗口：不需要提权，也不经过悬浮层/钩子链路
#ifdef BUGUBOX_DEV_TOOLS
        const std::wstring start_import = cli.studio_import;
#else
        const std::wstring start_import;
#endif
        rc = studio::run_ui(GetModuleHandleW(nullptr), cli.studio_page, cli.studio_chart,
                            cli.studio_no_elevate, start_import);
#ifdef BUGUBOX_DEV_TOOLS
    } else if (cli.probe) {
        rc = run_probe();
#endif
    } else {
        // 游戏是管理员进程，不提权就既抬不起窗口、也收不到它的按键
        g_was_elevated = self_elevated();
        if (!cli.no_elevate && !g_was_elevated) {
            if (relaunch_elevated()) {
                if (argv) LocalFree(argv);
                GdiplusShutdown(token);
                return 0;               // 交给提权后的自己跑
            }
        }
        if (cli.path.empty()) cli.path = module_dir() + L"\\charts\\小星星.xbgd";
        rc = run_gui(cli.path);
    }

    if (argv) LocalFree(argv);
    GdiplusShutdown(token);
    return rc;
}

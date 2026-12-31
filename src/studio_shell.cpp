// studio_shell.cpp —— Studio 主界面窗口外壳、消息循环与交互分发
//
// 负责：普通 Win32 窗口（可缩放/可拖动）、GDI+ 双缓冲绘制、鼠标命中与悬停、
// 键盘/搜索输入、toast 与预览播放计时。页面布局全部在 studio_pages.cpp。
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <commdlg.h>
#include "studio_ui.h"
#include "studio_ui_internal.h"
#include "settings_store.h"
#include "preview_audio.h"
#include "key_fold.h"
#include "target_finder.h"
#include "chart_export.h"
#include "update_check.h"
#include "common_util.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cwchar>
#include <functional>
#include <memory>
#include <vector>

using namespace Gdiplus;

namespace studio {
namespace {

using ui::Ctx;
using ui::Hit;
using ui::RectF;

constexpr UINT_PTR kTimerId = 1;
constexpr UINT kTimerMs = 50;

using xg::module_dir;
using xg::path_file_name;
using xg::path_parent;
using xg::path_stem;
using xg::starts_with;

// 取动态 id 里 prefix 后的十进制下标；前缀长度自动计算，非纯数字/空/过大返回 -1。
int id_number(const std::wstring& id, const wchar_t* prefix) {
    const size_t n = wcslen(prefix);
    if (id.size() <= n || id.compare(0, n, prefix) != 0) return -1;
    int v = 0;
    for (size_t i = n; i < id.size(); ++i) {
        const wchar_t ch = id[i];
        if (ch < L'0' || ch > L'9') return -1;
        const int d = static_cast<int>(ch - L'0');
        if (v > (100000000 - d) / 10) return -1;
        v = v * 10 + d;
    }
    return v;
}

bool path_exists(const std::wstring& p) {
    return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES;
}

// 未授权后果文案（与风险告知正文一致；传说 / 御环 / 接盘 / 折叠 / 自定义键位闸门共用）
constexpr const wchar_t* kConsentUnauthInject =
    L"此时软件不会把原始音级键发送给游戏，只能在本机判定与计分，无法让游戏端参与判定。";
constexpr const wchar_t* kConsentUnauthFold =
    L"此时按下的折叠键无法转换为原谱按键发送给游戏，只能在本机判定，无法正常跟弹。";
constexpr const wchar_t* kConsentUnauthRemap =
    L"此时不会拦截自定义按键，按键按键盘原生输入发送，游戏收不到固定键，只能在本机判定，无法正常跟弹。";

// 线性滚动条换算：轨道 y → [0,1] 比例（夹紧）。风险告知 / 窗口选择 / 设置页共用。
float scroll_ratio_at(const RectF& track, int my) {
    const float h = track.Height > 1.0f ? track.Height : 1.0f;
    const float ratio = ((float)my - track.Y) / h;
    return std::max(0.0f, std::min(1.0f, ratio));
}

// 滑块中心跟随换算：轨道 y → [0,1] 比例（夹紧），滑块高度按 viewH / contentH 计算。
// 事件表 / 曲库列表滚动条拖动共用。
float scroll_thumb_ratio(const RectF& track, int my, float viewH, float contentH) {
    const float trackY = track.Y;
    const float trackH = track.Height > 1.0f ? track.Height : 1.0f;
    const float thumbH =
        std::min(trackH, std::max(24.0f, trackH * viewH / std::max(1.0f, contentH)));
    const float travel = std::max(1.0f, trackH - thumbH);
    const float ratio = ((float)my - trackY - thumbH * 0.5f) / travel;
    return std::max(0.0f, std::min(1.0f, ratio));
}

// 软件图标：圆角蓝底 + 白色音符，窗口标题栏与任务栏共用。
HICON make_note_icon() {
    constexpr int S = 32;
    Bitmap bmp(S, S, PixelFormat32bppARGB);
    Graphics g(&bmp);
    g.SetSmoothingMode(SmoothingModeHighQuality);
    g.Clear(Color(0, 0, 0, 0));
    ui::round_fill(g, RectF(1.0f, 1.0f, 30.0f, 30.0f), 7.0f, ui::pal::accent);

    SolidBrush white(Color(255, 255, 255, 255));
    g.FillEllipse(&white, 8.0f, 19.0f, 10.0f, 7.0f);
    g.FillRectangle(&white, 16.0f, 7.0f, 3.0f, 14.0f);
    GraphicsPath flag;
    flag.AddLine(19.0f, 7.0f, 27.0f, 10.0f);
    flag.AddLine(27.0f, 10.0f, 27.0f, 14.0f);
    flag.AddLine(27.0f, 14.0f, 19.0f, 11.0f);
    flag.CloseFigure();
    g.FillPath(&white, &flag);

    HBITMAP colorBmp = nullptr;
    if (bmp.GetHBITMAP(Color(0, 0, 0, 0), &colorBmp) != Ok || !colorBmp) return nullptr;
    HBITMAP maskBmp = CreateBitmap(S, S, 1, 1, nullptr);
    if (!maskBmp) {
        DeleteObject(colorBmp);
        return nullptr;
    }
    std::vector<BYTE> zeros((((S + 31) / 32) * 4) * S, 0);
    if (SetBitmapBits(maskBmp, static_cast<DWORD>(zeros.size()), zeros.data()) == 0) {
        DeleteObject(colorBmp);
        DeleteObject(maskBmp);
        return nullptr;
    }

    ICONINFO info{};
    info.fIcon = TRUE;
    info.xHotspot = S / 2;
    info.yHotspot = S / 2;
    info.hbmColor = colorBmp;
    info.hbmMask = maskBmp;
    HICON icon = CreateIconIndirect(&info);
    DeleteObject(colorBmp);
    DeleteObject(maskBmp);
    return icon;
}

// 项目外链（欢迎弹窗 / 侧栏状态卡 / 设置页「关于」共用）
constexpr wchar_t kUrlHome[] = L"https://github.com/ziyezyk/BuguBox";
constexpr wchar_t kUrlReleases[] = L"https://github.com/ziyezyk/BuguBox/releases";
constexpr wchar_t kUrlBilibili[] = L"https://space.bilibili.com/1930658819";
constexpr wchar_t kUrlAfdian[] = L"https://afdian.com/a/ziyezyk";

// 软件输入框（音符流速 / BPM / 步进）共用的编辑键操作集合
struct TextEditOps {
    std::function<void()> commit;
    std::function<void()> cancel;
    std::function<void()> caret_left;
    std::function<void()> caret_right;
    std::function<void()> caret_home;
    std::function<void()> caret_end;
    std::function<void()> erase;
    std::function<void()> select_all;
    std::function<std::wstring()> selection;
};

struct WaitChild {
    HANDLE proc = nullptr;
    DWORD  pid = 0;
    HWND   hwnd = nullptr;
};

// 主窗口存活标记：WM_CREATE 置位、WM_DESTROY 清空；后台线程投递消息前同时核对
// 该标记与进程 / 窗口有效性，避免窗口销毁后 HWND 被系统复用导致误投递。
std::atomic<HWND> g_live_main_hwnd{nullptr};

void post_to_main_if_alive(HWND hwnd, UINT msg, WPARAM wp) {
    if (!hwnd || g_live_main_hwnd.load(std::memory_order_acquire) != hwnd) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId() || !IsWindow(hwnd)) return;
    PostMessageW(hwnd, msg, wp, 0);
}

// 跟弹层退出后通知主窗口恢复（用户自己提前恢复的不抢焦点）
DWORD WINAPI wait_child_thread(LPVOID param) {
    WaitChild* w = reinterpret_cast<WaitChild*>(param);
    WaitForSingleObject(w->proc, INFINITE);
    CloseHandle(w->proc);
    post_to_main_if_alive(w->hwnd, WM_APP + 1, (WPARAM)w->pid);
    delete w;
    return 0;
}

// 结束跟弹层子进程前先给它的顶层窗口发 WM_CLOSE：走正常退出流程（松开仍注入到游戏的按键）。
// 同权限可送达；提权子进程会被 UIPI 拦下，此时依赖跟弹层自身的 --parent-pid 检测退出。
struct OverlayCloseCtx {
    DWORD pid = 0;
    int   posted = 0;
};

BOOL CALLBACK overlay_close_enum(HWND h, LPARAM lp) {
    OverlayCloseCtx* c = reinterpret_cast<OverlayCloseCtx*>(lp);
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != c->pid) return TRUE;
    wchar_t cls[64] = {};
    if (!GetClassNameW(h, cls, 64) || wcscmp(cls, L"BuguBoxOverlay") != 0) return TRUE;
    if (PostMessageW(h, WM_CLOSE, 0, 0)) c->posted++;
    return TRUE;
}

// 后台检查 GitHub Releases 更新（不阻塞界面）；结果以 WM_APP + 2 通知主线程，
// wParam：0 = 已是最新，1 = 发现更高版本，2 = 检查失败（网络 / 超时 / 限流 / 响应异常）。
DWORD WINAPI update_check_thread(LPVOID param) {
    const HWND hwnd = reinterpret_cast<HWND>(param);
    const UpdateCheckResult r = check_latest_release(kAppVersion);
    const WPARAM result = !r.ok ? 2u : (r.has_update ? 1u : 0u);
    post_to_main_if_alive(hwnd, WM_APP + 2, result);
    return 0;
}

struct Shell;

// 搜索框 / 标题改为系统原生单行 EDIT 子控件：点击定位光标、拖动框选、双击选词、
// Ctrl+C/V/X/Z、右键菜单等全部由系统原生处理；下面保存子类化所需的全局绑定。
WNDPROC g_search_edit_orig = nullptr;
Shell*  g_search_edit_owner = nullptr;
HWND    g_title_edit = nullptr;
WNDPROC g_title_edit_orig = nullptr;
Shell*  g_title_edit_owner = nullptr;

LRESULT CALLBACK field_edit_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

struct Shell {
    HWND hwnd = nullptr;
    bool no_elevate_overlay = false;   // --studio-no-elevate：跟弹层以普通权限启动（不弹 UAC，验证画面用）
    DWORD spawn_error = 0;
    std::vector<DWORD> overlay_pids;   // 本主界面启动、尚未退出的跟弹层子进程 PID（同一时刻至多一个）
    HDC mem_dc = nullptr;
    HBITMAP mem_bmp = nullptr;
    HBITMAP old_bmp = nullptr;
    int bw = 0, bh = 0;

    FontFamily* family = nullptr;
    StudioModel model;
    std::vector<Hit> hits;
    std::wstring hover;
    bool tracking_mouse = false;
    bool search_focus = false;    // 搜索框原生 EDIT 是否持有焦点（驱动高亮描边/图标颜色）
    bool manual_update_check = false;   // 本次后台版本检查是否由用户手动触发（决定是否 toast 反馈）

    // ---- 原生输入框（搜索 / 标题）：系统 EDIT 子控件 ----
    HWND   edit_search = nullptr;
    HWND   edit_title = nullptr;
    HFONT  field_font_search = nullptr;   // 12.5px Medium（搜索框）
    HFONT  field_font_title = nullptr;    // 12px Medium（标题）
    HBRUSH brush_search = nullptr;        // 搜索框底色（白）
    HBRUSH brush_title = nullptr;         // 标题框底色（fieldBg）
    bool   syncing_edit = false;          // 程序回填文字时忽略 EN_CHANGE
    bool   has_search_rect = false;       // 上次绘制是否登记了搜索框内框
    bool   has_title_rect = false;        // 上次绘制是否登记了标题内框
    RectF  search_edit_rect;
    RectF  title_edit_rect;

    std::wstring base_dir;    // 程序目录（charts\ 与 settings.ini 所在）
    std::wstring ini_path;    // 程序目录 settings.ini
    ManualAlign manual_align; // [align] 手动对齐档案：主界面只负责原样带着，不在这里改
    int  capture_idx = -1;    // 按键绑定页正在等待新按键的项；-1 = 未在改键
    bool pending_keys_detail = false;   // 因未授权被拦下「游戏键位设置」详情：授权完成后自动进入
    bool ctrl_down = false;   // 自行跟踪 Ctrl / Shift：测试投递的 WM_KEYDOWN 也能触发组合键
    bool shift_down = false;

    ULONGLONG toast_until = 0;
    ULONGLONG last_tick = 0;
    xg::PreviewAudio preview_audio;   // 预览播放音（游戏竖笛音色采样，WinMM waveOut 实时混音）

    // ---- 编辑器预览交互（进度条拖动 / 右侧面板分隔条 / 事件表滚动条拖动） ----
    int   drag_mode = 0;          // 0 无，1 进度条，3 面板分隔条，4 布谷接盘预览横向拖动音符
    bool  seek_resume_play = false;
    RectF seek_rect;
    int   preview_x_drag_mx = 0;      // 拖动起点鼠标 x
    float preview_x_drag_span = 1.0f; // 预览画布 x 轴可用宽度（px，对应 0..1000）
    float preview_track_x0 = 0.0f;    // 普通谱/折叠谱：轨道区左缘 x（px）
    float preview_track_w = 1.0f;     // 普通谱/折叠谱：轨道区总宽（px）
    int   preview_track_cols = 7;     // 普通谱/折叠谱：轨道列数（7 或 fold_keys）
    float split_work_y = 0.0f;
    float split_work_h = 1.0f;
    bool  editor_sb_drag = false;
    RectF editor_sb_track_rect;   // 事件表滚动条轨道命中矩形（绘制时由页面登记）
    bool  library_sb_drag = false;
    RectF library_sb_track_rect;  // 曲库列表滚动条轨道命中矩形（绘制时由页面登记）
    bool  settings_sb_drag = false;
    RectF settings_track_rect;    // 设置页正文滚动条轨道命中矩形（绘制时由页面登记）

    // ---- 风险告知弹窗滚动条拖动----
    bool  risk_drag = false;
    RectF risk_track_rect;   // 滚动条轨道命中矩形（绘制时由页面登记）
    int   risk_last_sec = -1;
    bool  risk_was_ready = false;

    // ---- 窗口选择列表滚动条拖动 ----
    bool  pick_sb_drag = false;
    RectF pick_track_rect;   // 滚动条轨道命中矩形（绘制时由页面登记）


    // ---- 按键记录：真实键盘按下 / 松开的 QPC 时刻（模型只持有展示状态） ----
    struct RecLane {
        bool    down = false;
        int64_t down_us = 0;
        int     seq = 0;
    };
    struct RecNote {
        int     lane = 0;
        int64_t at_us = 0;
        int64_t off_us = 0;
        int     seq = 0;
    };
    RecLane rec_lanes[7]{};
    std::vector<RecNote> rec_raw;
    LARGE_INTEGER rec_freq{};
    LARGE_INTEGER rec_t0{};
    bool rec_anchor = false;
    int  rec_seq = 0;
    // ---- 曲库与编辑页 ----
#include "studio_shell_ops.inl"

    void copy_import_report() {
        ImportOutcome::Report& rep = model.import_report;
        if (!rep.visible) return;
        if (copy_text_to_clipboard(rep.report_all)) {
            rep.copied = true;
            if (rep.total > 0)
                notify(L"错误清单已复制到剪贴板（" + std::to_wstring(rep.total) + L" 个违规音符）");
            else
                notify(L"错误清单已复制到剪贴板");
        } else {
            notify(L"复制失败：无法打开剪贴板");
        }
        invalidate();
    }

    void dismiss_import_report() {
        if (!model.import_report.visible) return;
        model.import_report = ImportOutcome::Report{};
        invalidate();
    }

    void do_import_file(const std::wstring& path) {
        const ImportOutcome r = model.import_chart_file(path);
        search_focus = false;
        capture_idx = -1;
        if (!r.ok) {
            model.import_report = r.report;     // 模态清单面板
            invalidate();
            return;
        }
        // 成功导入但带提示（如多段变速 MIDI）：保留提示面板，不只靠短 toast
        model.import_report = r.report.visible ? r.report : ImportOutcome::Report{};
        std::wstring msg;
        if (r.midi) {
            msg = L"已导入 MIDI：" + r.rel_path + L"（" + std::to_wstring(r.note_count) +
                  L" 个音符 · " + std::to_wstring(r.bpm) + L" BPM";
            if (r.overlaps_trimmed > 0)
                msg += L" · 已自动消除 " + std::to_wstring(r.overlaps_trimmed) + L" 处重叠";
            msg += L"）";
        }
        else if (r.json_chart) {
            msg = L"已导入 JSON 谱面：" + r.rel_path + L"（" + std::to_wstring(r.note_count) +
                  L" 个音符 · " + std::to_wstring(r.bpm) + L" BPM";
            // JSON 自带标注：乐器 / 难度 / 谱面作者（MIDI 无这些信息，不进提示）
            if (const ChartSummary* sm = model.selected_summary()) {
                if (!sm->instrument.empty()) msg += L" · " + instrument_label(sm->instrument);
                if (sm->difficulty > 0) {
                    msg += L" · 难度 " + std::to_wstring(sm->difficulty);
                    const std::wstring dl = difficulty_label(sm->difficulty);
                    if (!dl.empty()) msg += L"（" + dl + L"）";
                }
                if (!sm->author.empty()) msg += L" · 谱面作者 " + sm->author;
            }
            msg += L"）";
        }
        else if (r.existed)
            msg = L"已在曲库：" + r.title + L"（" + std::to_wstring(r.note_count) +
                  L" 个音符，已选中）";
        else
            msg = L"已导入谱面：" + r.rel_path + L"（" + std::to_wstring(r.note_count) +
                  L" 个音符）";
        notify(msg);
        invalidate();
    }

    void on_drop_files(HDROP hd) {
        const UINT n = DragQueryFileW(hd, 0xFFFFFFFF, nullptr, 0);
        int ok_count = 0;
        bool failed = false;
        bool has_warning = false;
        ImportOutcome::Report first_warning;
        std::wstring last_rel;
        for (UINT i = 0; i < n; ++i) {
            // 先取实际长度再动态分配，避免长路径（>1023 字符）被截断
            const UINT len = DragQueryFileW(hd, i, nullptr, 0);
            if (len == 0) continue;
            std::vector<wchar_t> buf((size_t)len + 1, L'\0');
            if (!DragQueryFileW(hd, i, buf.data(), len + 1)) continue;
            const std::wstring path(buf.data(), len);
            const ImportOutcome r = model.import_chart_file(path);
            if (!r.ok) {
                if (!failed) {
                    model.import_report = r.report;
                    failed = true;
                }
            } else {
                ++ok_count;
                last_rel = r.rel_path;
                if (!has_warning && r.report.visible) {
                    first_warning = r.report;
                    has_warning = true;
                }
            }
        }
        DragFinish(hd);
        search_focus = false;
        capture_idx = -1;
        if (!failed && ok_count > 0) {
            model.import_report = has_warning ? first_warning : ImportOutcome::Report{};
            if (ok_count == 1) notify(L"已导入谱面：" + last_rel);
            else notify(L"已导入 " + std::to_wstring(ok_count) + L" 个谱面（charts 目录）");
        }
        invalidate();
    }

    void open_import_dialog() {
        wchar_t file[MAX_PATH] = {};
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd;
        ofn.lpstrFilter =
            L"谱面文件 (*.xbgd;*.mid;*.midi;*.json)\0*.xbgd;*.mid;*.midi;*.json\0"
            L"xbgd 谱面 (*.xbgd)\0*.xbgd\0"
            L"MIDI 文件 (*.mid;*.midi)\0*.mid;*.midi\0"
            L"JSON 谱面 (*.json)\0*.json\0"
            L"所有文件 (*.*)\0*.*\0";
        ofn.lpstrFile = file;
        ofn.nMaxFile = MAX_PATH;
        ofn.lpstrTitle = L"导入谱面（.xbgd / .mid / .midi / .json）";
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
        if (!GetOpenFileNameW(&ofn)) return;      // 取消 / 关闭对话框
        do_import_file(file);
    }

    // ---- 格式转换（设置-高级）：.xbgd 逆向导出为 .mid / .json ----
    // 界面用的来源 / 标签不属于谱面内容，导出 JSON 时过滤掉。
    static bool is_ui_tag(const std::wstring& tag) {
        if (tag == L"导入" || tag == L"本地" || tag == L"内置" || tag == L"折叠" || tag == L"草稿")
            return true;
        if (tag.size() >= 2 && tag.back() == L'键') {   // "4键" 这类折叠键数标签
            bool digits = true;
            for (size_t i = 0; i + 1 < tag.size(); ++i)
                if (tag[i] < L'0' || tag[i] > L'9') { digits = false; break; }
            if (digits) return true;
        }
        return false;
    }
    // 谱面 + 标注打包为导出字节；失败时弹框说明原因。
    bool build_export_content(bool to_json, const xg::Chart& chart, const ChartSummary& sm,
                              std::string& bytes, xg::ChartExportResult& r) {
        xg::ExportMeta meta;
        meta.title = chart.title;
        meta.subtitle = xg::to_u8(sm.subtitle);
        meta.author = xg::to_u8(sm.author);
        meta.instrument = xg::to_u8(sm.instrument);
        meta.notes = xg::to_u8(sm.notes_text);
        meta.difficulty = sm.difficulty;
        for (const std::wstring& t : sm.tags)
            if (!is_ui_tag(t)) meta.tags.push_back(xg::to_u8(t));
        r = to_json ? xg::chart_export_json_bytes(chart, meta, bytes)
                    : xg::chart_export_midi_bytes(chart, meta, bytes);
        if (!r.ok) {
            MessageBoxW(hwnd, xg::from_u8(r.msg).c_str(), L"格式转换失败", MB_OK | MB_ICONWARNING);
            return false;
        }
        return true;
    }

    // 保存框 + 写入 + 完成提示；def_dir / def_stem 决定默认保存位置（同目录同名）。
    void save_export_content(bool to_json, const std::string& bytes,
                             const xg::ChartExportResult& r, const std::wstring& def_dir,
                             const std::wstring& def_stem) {
        const std::wstring charts_dir = base_dir + L"\\charts";
        const std::wstring ext = to_json ? L".json" : L".mid";
        wchar_t dst[MAX_PATH] = {};
        const std::wstring def_path =
            def_dir.empty() ? (def_stem + ext) : (def_dir + L"\\" + def_stem + ext);
        wcsncpy(dst, def_path.c_str(), MAX_PATH - 1);
        dst[MAX_PATH - 1] = 0;
        OPENFILENAMEW sfn{};
        sfn.lStructSize = sizeof(sfn);
        sfn.hwndOwner = hwnd;
        sfn.lpstrFilter = to_json ? L"JSON 谱面 (*.json)\0*.json\0所有文件 (*.*)\0*.*\0"
                                  : L"MIDI 文件 (*.mid)\0*.mid\0所有文件 (*.*)\0*.*\0";
        sfn.lpstrFile = dst;
        sfn.nMaxFile = MAX_PATH;
        sfn.lpstrInitialDir = def_dir.empty() ? charts_dir.c_str() : def_dir.c_str();
        sfn.lpstrTitle = to_json ? L"导出为 JSON 谱面（bugu-tunes 兼容）"
                                 : L"导出为 MIDI 文件（C4 白键）";
        sfn.lpstrDefExt = to_json ? L"json" : L"mid";
        sfn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
        if (!GetSaveFileNameW(&sfn)) return;
        std::wstring dst_path = dst;
        // 去掉尾部多余的点（如 "foo."），再按默认扩展名补全
        while (dst_path.size() > path_file_name(dst_path).size() + 1 && dst_path.back() == L'.')
            dst_path.pop_back();
        if (dst_path.size() == 1 && dst_path[0] == L'.') dst_path.clear();   // 极端：整个文件名只有点
        const std::wstring fname = path_file_name(dst_path);
        std::wstring ext_note;
        const size_t dot = fname.find_last_of(L'.');
        if (dot == std::wstring::npos || dot == 0) {
            dst_path += ext;
        } else {
            std::wstring have = fname.substr(dot);
            for (wchar_t& ch : have) ch = (ch >= L'A' && ch <= L'Z') ? (wchar_t)(ch - L'A' + L'a') : ch;
            if (have != ext)
                ext_note = L" · 注意：扩展名为 " + have + L"，文件内容为 " +
                           (to_json ? std::wstring(L"JSON") : std::wstring(L"MIDI"));
        }
        if (dst_path.empty()) return;
        if (!xg::file_write_all(dst_path, bytes)) {
            const std::wstring msg = L"写入失败：" + dst_path + L"\n请检查目标目录权限或文件是否被占用。";
            MessageBoxW(hwnd, msg.c_str(), L"格式转换失败", MB_OK | MB_ICONWARNING);
            return;
        }

        std::wstring msg = to_json ? L"已转换 JSON：" : L"已转换 MIDI：";
        msg += path_file_name(dst_path);
        msg += L"（" + std::to_wstring(r.notes) + L" 个音符 · " + std::to_wstring(r.bpm) + L" BPM";
        if (to_json) {
            msg += L" · " + std::to_wstring(r.bars) + L" 小节";
            if (r.max_shift_ms > 0.05) {
                wchar_t b[32];
                swprintf(b, 32, L"%.1f", r.max_shift_ms);
                msg += L" · 最大吸附 " + std::wstring(b) + L" ms";
            }
            if (r.fallback_beats > 0)
                msg += L" · 注意：" + std::to_wstring(r.fallback_beats) +
                       L" 拍超出 12ms 容差，已按最接近格吸附";
            if (r.truncated_holds > 0)
                msg += L" · " + std::to_wstring(r.truncated_holds) + L" 个长音按单声部截到下一音前";
        } else {
            msg += L" · C4 白键 · 单轨 SMF";
            if (r.multi_tempo_downgraded)
                msg += L" · 注意：原谱为多段变速，已按首段 BPM 输出单速 MIDI（速度曲线未保留）";
        }
        msg += ext_note;
        msg += L"）· 保存为 " + dst_path;
        notify(msg);
        invalidate();
    }

    // 导出指定 .xbgd 文件（设置页与曲库快捷导出共用）。
    void convert_chart_file(const std::wstring& src_path, bool to_json) {
        xg::Chart chart;
        ChartSummary sm;
        std::wstring err;
        if (!load_chart_with_summary(src_path, chart, sm, err)) {
            MessageBoxW(hwnd, err.c_str(), L"格式转换失败", MB_OK | MB_ICONWARNING);
            return;
        }
        std::string bytes;
        xg::ChartExportResult r;
        if (!build_export_content(to_json, chart, sm, bytes, r)) return;
        save_export_content(to_json, bytes, r, path_parent(src_path), path_stem(src_path));
    }

    void open_convert_dialog(bool to_json) {
        // 来源：默认填入曲库当前选中的谱面（未保存草稿 / 不存在则留空），可另选任意 .xbgd
        wchar_t src[MAX_PATH] = {};
        const int sel = model.selected_chart();
        if (sel >= 0 && sel < (int)model.charts().size() && !model.charts()[sel].draft) {
            const std::wstring rel = model.charts()[sel].chart_file;
            if (!rel.empty()) {
                const std::wstring p = base_dir + L"\\" + rel;
                if (path_exists(p)) {
                    wcsncpy(src, p.c_str(), MAX_PATH - 1);
                    src[MAX_PATH - 1] = 0;
                }
            }
        }
        const std::wstring charts_dir = base_dir + L"\\charts";
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd;
        ofn.lpstrFilter = L"xbgd 谱面 (*.xbgd)\0*.xbgd\0所有文件 (*.*)\0*.*\0";
        ofn.lpstrFile = src;
        ofn.nMaxFile = MAX_PATH;
        ofn.lpstrInitialDir = charts_dir.c_str();
        ofn.lpstrTitle = to_json ? L"格式转换：选择要导出为 JSON 的 .xbgd 谱面"
                                 : L"格式转换：选择要导出为 MIDI 的 .xbgd 谱面";
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
        if (!GetOpenFileNameW(&ofn)) return;
        convert_chart_file(src, to_json);
    }

    // 曲库详情卡快捷导出：直接使用当前选中谱面，省去再选 .xbgd 的步骤。
    void export_selected_chart(bool to_json) {
        search_focus = false;
        const int idx = model.selected_chart();
        const ChartSummary* sm = model.selected_summary();
        if (!sm || idx < 0) {
            notify(L"没有选中的谱面");
            return;
        }
        if (sm->chart_file.empty() || sm->draft) {
            notify(L"草稿尚未保存，请先进入编辑器按 Ctrl+S 保存为 .xbgd 后再导出");
            return;
        }
        const std::wstring p = base_dir + L"\\" + sm->chart_file;
        if (!path_exists(p)) {
            notify(L"找不到谱面文件：" + sm->chart_file + L"（可尝试重新导入或删除后重建）");
            return;
        }
        convert_chart_file(p, to_json);
    }

    // 删除当前选中的谱面：先弹确认框，确认后再删（谱面选择页的「删除」按钮与 Delete 键共用）
    void delete_selected_chart() {
        search_focus = false;
        const int idx = model.selected_chart();
        const ChartSummary* sm = model.selected_summary();
        if (!sm || idx < 0) {
            notify(L"没有选中的谱面");
            return;
        }
        std::wstring msg = L"确定删除" + std::wstring(sm->builtin ? L"内置" : L"") +
                           L"谱面「" + sm->title + L"」吗？\n\n";
        if (sm->chart_file.empty()) {
            msg += L"这是未保存的草稿，删除后不可恢复。";
        } else {
            msg += L"将同时删除文件：" + sm->chart_file + L"\n此操作不可撤销。";
        }
        const int r = MessageBoxW(hwnd, msg.c_str(), L"删除谱面",
                                  MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
        if (r == IDYES) {
            const std::wstring title = sm->title;
            const bool had_file = !sm->chart_file.empty();
            if (model.delete_chart(idx)) {
                notify(L"已删除谱面「" + title + L"」" + (had_file ? L"及其文件" : L""));
            } else {
                notify(model.last_error().empty() ? L"删除谱面失败" : model.last_error());
            }
        }
    }

    // ---- settings.ini ----
    void load_settings() {
        SettingsState s = model.settings;
        KeyBindings kb = model.keys;
        ManualAlign ma;
        if (studio::load_settings_ini(ini_path, s, kb, ma)) {
            model.settings = s;
            if (key_bindings_valid(kb)) model.keys = kb;   // 手改坏了键位就退回默认
            manual_align = ma;
            model.align_profile = ma;                      // 设置页对齐档案展示
        }
    }

    bool save_settings() {
        return studio::save_settings_ini(ini_path, model.settings, model.keys, manual_align);
    }

    // 改完设置：落盘并提示；写失败时不假装成功
    void commit(const std::wstring& msg) {
        if (save_settings()) notify(msg);
        else notify(L"设置保存失败：无法写入 settings.ini（改动仅本次运行有效）");
    }

    // ---- 目标窗口与对齐 ----
    void open_target_picker() {
        const std::vector<tf::WindowInfo> wins = tf::enum_windows(hwnd);  // 排除自己
        model.window_picks.clear();
        for (size_t i = 0; i < wins.size(); ++i) {
            const tf::WindowInfo& w = wins[i];
            WindowPickItem it;
            it.slot = (int)i;
            it.title = w.title; it.cls = w.cls; it.exe = w.exe;
            it.w = w.w; it.h = w.h; it.foreground = w.foreground;
            model.window_picks.push_back(it);
        }
        model.target_picker_visible = true;
        model.target_pick_scroll = 0.0f;
        model.target_pick_scroll_max = 0.0f;
        pick_sb_drag = false;
        invalidate();
    }

    // ---- 风险告知授权（自动弹奏与折叠谱按键映射共用）----
    static std::wstring today_wstring() {
        const std::time_t now = std::time(nullptr);
        std::tm lt{};
        localtime_s(&lt, &now);
        wchar_t buf[16] = {};
        swprintf(buf, 16, L"%04d-%02d-%02d", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday);
        return buf;
    }
    // 只记录授权留痕，不自动打开「自动弹奏」开关：两者入口相互独立。
    void grant_consent() {
        model.settings.consent.granted = true;
        model.settings.consent.date = today_wstring();
        model.settings.consent.version = studio::kAppVersion;
        model.settings.consent.doc_hash = studio::kRiskDocHash;
        commit(L"风险告知授权已完成 · 折叠谱按键映射、自定义键位与自动弹奏已解锁（下次开始跟弹生效）");
        if (pending_keys_detail) {
            // 从「游戏键位设置」详情被拦下 → 阅读授权后直接回到该详情页
            pending_keys_detail = false;
            model.settings_tab = SettingsTab::Keys;
            model.settings_keys_detail = true;
            model.settings_scroll = 0.0f;
            capture_idx = -1;
        }
    }
    void revoke_auto_play() {
        pending_keys_detail = false;
        model.settings.auto_play = false;
        model.settings.consent = studio::AutoPlayConsent{};
        commit(L"已撤销风险告知授权 · 留痕已清除，自动弹奏已关闭；折叠谱与自定义键位不再拦截转发");
    }

    void add_target(const studio::TargetEntry& t) {
        if (!target_entry_valid(t)) { notify(L"该窗口取不到 exe / 标题 / 类名，无法加入"); return; }
        const std::wstring name = t.name.empty() ? t.exe : t.name;
        // 目标窗口只能绑定一个：重新选择会替换上一次绑定的程序（旧目标直接从列表移除）。
        const bool had = !model.settings.targets.empty();
        bool same = false;
        if (had) {
            const studio::TargetEntry& e = model.settings.targets.front();
            same = (!t.exe.empty() && e.exe == t.exe) ||
                   (t.exe.empty() && !t.title.empty() && e.title == t.title);
        }
        if (same) {
            model.target_picker_visible = false;
            commit(L"目标未变化：" + name + L"（下次开始跟弹生效）");
            return;
        }
        model.settings.targets.clear();
        model.settings.targets.push_back(t);
        model.target_picker_visible = false;
        commit((had ? L"已改绑目标：" : L"已绑定目标：") + name +
               L"（已移除上一次绑定的程序，下次开始跟弹生效）");
    }

    // 立即重新对齐：最小化自己 → 抓目标窗口一帧实测几何 → 恢复。
    // 主界面是普通窗口，抓屏会把它一起抓进去，所以必须先最小化；不启动跟弹层。
    void do_measure() {
        MeasureResult& mr = model.measure_result;
        mr = MeasureResult{};
        mr.done = true;

        ShowWindow(hwnd, SW_MINIMIZE);
        UpdateWindow(hwnd);
        Sleep(220);                       // 等最小化动画，避免抓到主界面

        tf::TargetGeom gg;
        bool by_config = false;
        std::string why;
        const bool ok = tf::measure(&gg, &why, model.settings.targets, &by_config, nullptr);
        ShowWindow(hwnd, SW_RESTORE);

        if (!ok) {
            mr.ok = false;
            mr.message = xg::from_u8(why.empty() ? std::string("实测失败") : why);
            notify(L"抓屏实测失败：" + mr.message);
            invalidate();
            return;
        }
        mr.ok = true;
        mr.by_config = by_config;
        mr.client_w = gg.w; mr.client_h = gg.h;
        mr.cx0 = gg.cx0; mr.cy = gg.cy; mr.spacing = gg.spacing; mr.key_r = gg.key_r;
        // 记录命中的窗口名（供展示 / 存档）
        const HWND h = (HWND)gg.hwnd;
        wchar_t buf[256] = {};
        GetWindowTextW(h, buf, 256);
        mr.title = buf;
        GetClassNameW(h, buf, 256);
        mr.cls = buf;    // 类名：exe 难取时识别/展示兜底
        notify(L"实测完成：键帽 x=" + std::to_wstring((int)gg.cx0) +
               L" y=" + std::to_wstring((int)gg.cy) +
               L"（点「保存为对齐档」写入 settings.ini）");
        invalidate();
    }

    void save_measure() {
        const MeasureResult& mr = model.measure_result;
        if (!mr.done || !mr.ok) { notify(L"没有成功的实测结果可保存"); return; }
        ManualAlign ma;
        ma.valid = true;
        ma.client_w = mr.client_w; ma.client_h = mr.client_h;
        ma.cx0 = mr.cx0; ma.cy = mr.cy; ma.spacing = mr.spacing; ma.key_r = mr.key_r;
        if (!studio::manual_align_valid(ma)) { notify(L"实测几何不合法，未保存"); return; }
        manual_align = ma;
        model.align_profile = ma;
        commit(L"对齐档已保存：" + std::to_wstring(ma.client_w) + L"×" +
               std::to_wstring(ma.client_h) + L" 客户区");
    }

    // ---- 画布 ----
    void release_surface() {
        if (mem_dc) {
            if (old_bmp) SelectObject(mem_dc, old_bmp);
            if (mem_bmp) DeleteObject(mem_bmp);
            DeleteDC(mem_dc);
        }
        mem_dc = nullptr;
        mem_bmp = nullptr;
        old_bmp = nullptr;
        bw = bh = 0;
    }

    bool ensure_surface(HDC ref, int w, int h) {
        if (mem_dc && w == bw && h == bh) return true;
        release_surface();
        mem_dc = CreateCompatibleDC(ref);
        if (!mem_dc) return false;
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        mem_bmp = CreateDIBSection(mem_dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!mem_bmp) {
            DeleteDC(mem_dc);
            mem_dc = nullptr;
            return false;
        }
        old_bmp = (HBITMAP)SelectObject(mem_dc, mem_bmp);
        bw = w;
        bh = h;
        return true;
    }

    void paint(HDC dc, int w, int h) {
        if (w <= 0 || h <= 0) return;
        if (!ensure_surface(dc, w, h)) return;
        Graphics g(mem_dc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        hits.clear();
        Ctx c{g, *family, model, w, h, hover, search_focus, hits, (double)GetTickCount64(),
              capture_idx};
        ui::sync_risk_scroll(c);   // 风险告知滚动上限先同步，绘制函数保持只读
        ui::draw_shell(c);
        // 记录本次页面登记的输入框内框，并同步原生 EDIT 子控件的位置 / 显隐 / 文字
        has_search_rect = c.has_search_edit;
        search_edit_rect = c.search_edit_rect;
        has_title_rect = c.has_title_edit;
        title_edit_rect = c.title_edit_rect;
        sync_field_edits();
        BitBlt(dc, 0, 0, w, h, mem_dc, 0, 0, SRCCOPY);
    }

    // ---- 提示与命中 ----
    void notify(const std::wstring& text) {
        model.notify(text);
        // 长提示（转换成功说明 / 失败原因等）延长停留时间，避免 2.4s 内来不及阅读
        const size_t n = text.size();
        const ULONGLONG extra = n > 96 ? 3000ULL : (n > 48 ? 1600ULL : 0ULL);
        toast_until = GetTickCount64() + 2400ULL + extra;
    }

    std::wstring hit_at(int x, int y) {
        // 模态弹窗打开时只允许命中该弹窗自己的前缀；新增模态只需在表里追加一行。
        struct ModalFilter {
            bool visible;
            const wchar_t* prefix;
        };
        const ModalFilter modalFilters[] = {
            {model.welcome_visible, ui::ids::kWelcomePrefix},
            {model.import_report.visible, ui::ids::kImportPrefix},
            {model.quantize_panel_visible, ui::ids::kQuantPrefix},
            {model.fold_panel_visible, ui::ids::kFoldPrefix},
            {model.target_picker_visible, ui::ids::kPickPrefix},
            {model.risk_dialog_visible, ui::ids::kRiskPrefix},
        };
        for (auto it = hits.rbegin(); it != hits.rend(); ++it) {
            bool blocked = false;
            for (const ModalFilter& mf : modalFilters) {
                if (mf.visible && !starts_with(it->id, mf.prefix)) {
                    blocked = true;
                    break;
                }
            }
            if (blocked) continue;
            const RectF& r = it->rect;
            if ((float)x >= r.X && (float)x < r.X + r.Width &&
                (float)y >= r.Y && (float)y < r.Y + r.Height) {
                if (it->id == ui::ids::kRiskScroll) risk_track_rect = r;   // 拖动换算用
                if (it->id == ui::ids::kPickScroll) pick_track_rect = r;
                if (it->id == ui::ids::kEditorScroll) editor_sb_track_rect = r;
                if (it->id == ui::ids::kLibScroll) library_sb_track_rect = r;
                if (it->id == ui::ids::kSetScroll) settings_track_rect = r;
                return it->id;
            }
        }
        return L"";
    }

    // 把滚动条轨道上的鼠标 y 换算成正文滚动像素
    void risk_scroll_to_y(int my) {
        if (!risk_drag) return;
        model.risk_scroll = scroll_ratio_at(risk_track_rect, my) * model.risk_scroll_max;
        invalidate();
    }

    // 窗口选择列表滚动：滚轮 / 拖动滚动条 / 键盘；夹紧到 [0, max]
    void pick_scroll_by(float delta) {
        model.target_pick_scroll += delta;
        if (model.target_pick_scroll < 0.0f) model.target_pick_scroll = 0.0f;
        if (model.target_pick_scroll > model.target_pick_scroll_max)
            model.target_pick_scroll = model.target_pick_scroll_max;
        invalidate();
    }
    void pick_scroll_to_y(int my) {
        if (!pick_sb_drag) return;
        model.target_pick_scroll = scroll_ratio_at(pick_track_rect, my) * model.target_pick_scroll_max;
        invalidate();
    }

    // ---- 设置页正文滚动（小窗口 / 内容超出卡片高度时） ----
    void settings_scroll_clamp() {
        if (model.settings_scroll < 0.0f) model.settings_scroll = 0.0f;
        if (model.settings_scroll > model.settings_scroll_max)
            model.settings_scroll = model.settings_scroll_max;
        if (model.settings_scroll_max <= 0.0f) model.settings_scroll = 0.0f;
    }
    void settings_scroll_by(float delta) {
        model.settings_scroll += delta;
        settings_scroll_clamp();
        invalidate();
    }
    void settings_scroll_to_y(int my) {
        if (!settings_sb_drag) return;
        model.settings_scroll = scroll_ratio_at(settings_track_rect, my) * model.settings_scroll_max;
        invalidate();
    }

    // 事件表滚动条：按滑块中心跟随鼠标 y 换算首行，支持拖动快速滑动
    void editor_scroll_to_y(int my) {
        if (!editor_sb_drag) return;
        const int total = (int)model.editor_view_rows().size();
        const int rows = rows_visible();
        const int maxScroll = std::max(0, total - rows);
        if (maxScroll <= 0) return;
        const float ratio = scroll_thumb_ratio(editor_sb_track_rect, my, (float)rows,
                                               (float)std::max(1, total));
        model.editor_scroll = (int)std::lround(ratio * (double)maxScroll);
        invalidate();
    }

    // ---- 曲库列表滚动（滚轮 / 滚动条拖动 / 键盘选中项保持可见） ----
    // 列表行高 64、行距 70，可视区矩形由绘制时登记的 lib.list 命中项给出。
    void library_metrics(float& viewH, float& maxScroll) const {
        const RectF r = find_hit_rect(ui::ids::kLibList);
        viewH = r.Height > 1.0f ? r.Height : 1.0f;
        const int total = (int)model.visible().size();
        const float contentH = total > 0 ? (float)(total - 1) * 70.0f + 64.0f : 0.0f;
        maxScroll = std::max(0.0f, contentH - viewH);
    }

    void library_scroll_clamp() {
        float viewH = 1.0f, maxScroll = 0.0f;
        library_metrics(viewH, maxScroll);
        if (model.library_scroll < 0.0) model.library_scroll = 0.0;
        if (model.library_scroll > (double)maxScroll) model.library_scroll = (double)maxScroll;
    }

    void library_scroll_by(double delta) {
        model.library_scroll += delta;
        library_scroll_clamp();
        invalidate();
    }

    // 曲库滚动条：按滑块中心跟随鼠标 y 换算滚动偏移，支持拖动快速滑动
    void library_scroll_to_y(int my) {
        if (!library_sb_drag) return;
        float viewH = 1.0f, maxScroll = 0.0f;
        library_metrics(viewH, maxScroll);
        if (maxScroll <= 0.0f) return;
        const int total = (int)model.visible().size();
        const float contentH = std::max(1.0f, (float)(total - 1) * 70.0f + 64.0f);
        const float ratio = scroll_thumb_ratio(library_sb_track_rect, my, viewH, contentH);
        model.library_scroll = (double)(ratio * maxScroll);
        invalidate();
    }

    // 键盘 ↑↓ 切换选中行后，保证选中项滚进可视区
    void library_ensure_selected_visible() {
        float viewH = 1.0f, maxScroll = 0.0f;
        library_metrics(viewH, maxScroll);
        if (maxScroll <= 0.0f) return;
        int pos = -1;
        for (int i = 0; i < (int)model.visible().size(); ++i)
            if (model.visible()[i] == model.selected_chart()) { pos = i; break; }
        if (pos < 0) return;
        const double top = (double)pos * 70.0;
        const double bottom = top + 64.0;
        if (top < model.library_scroll) model.library_scroll = top;
        else if (bottom > model.library_scroll + (double)viewH)
            model.library_scroll = bottom - (double)viewH;
        library_scroll_clamp();
    }

    void invalidate() { InvalidateRect(hwnd, nullptr, FALSE); }

    // 发起一次后台版本检查（manual=true 时结果以 toast 反馈；检查中不重复发起）
    void start_update_check(bool manual) {
        if (model.update_state == UpdateState::Checking) return;
        model.update_state = UpdateState::Checking;
        manual_update_check = manual;
        HANDLE th = CreateThread(nullptr, 0, update_check_thread, hwnd, 0, nullptr);
        if (th) {
            CloseHandle(th);
        } else {
            model.update_state = UpdateState::Failed;
            if (manual_update_check) {
                manual_update_check = false;
                notify(L"检查更新失败：无法启动检查");
            }
        }
        invalidate();
    }

    // ---- 启动跟弹层 ----
    // 把当前选中谱面的 .xbgd 与设置页判定档传给本程序的演奏模式
    // （带谱面路径参数即离开主界面，进入分层悬浮层）。
    // 清理本主界面启动的跟弹层子进程（主界面退出 / 重新启动跟弹层前调用）。
    // 先发 WM_CLOSE 走优雅退出（会自动松开注入到游戏的按键），短等待后仍未退出的再强制结束；
    // 提权子进程无权限操作时，其自身 --parent-pid 检测会在主进程退出后自行退出。
    void terminate_overlays() {
        if (overlay_pids.empty()) return;
        const std::vector<DWORD> pids = overlay_pids;
        overlay_pids.clear();
        for (DWORD pid : pids) {
            OverlayCloseCtx ctx{pid, 0};
            EnumWindows(overlay_close_enum, reinterpret_cast<LPARAM>(&ctx));
        }
        for (DWORD pid : pids) {
            HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, pid);
            if (!h) continue;
            if (WaitForSingleObject(h, 250) == WAIT_TIMEOUT) {
                TerminateProcess(h, 1);
                WaitForSingleObject(h, 250);
            }
            CloseHandle(h);
        }
    }

    void launch_overlay() {
        const ChartSummary* cs = model.selected_summary();
        if (!cs) return;
        if (cs->chart_file.empty()) {
            notify(L"这条谱面还没有 .xbgd 文件，请先在编辑器中保存后再跟弹");
            return;
        }
        wchar_t exe[MAX_PATH] = {};
        if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) {
            notify(L"启动失败：取不到程序路径");
            return;
        }
        const std::wstring dir = module_dir();
        const std::wstring chart = dir + L"\\" + cs->chart_file;
        if (GetFileAttributesW(chart.c_str()) == INVALID_FILE_ATTRIBUTES) {
            notify(L"找不到谱面文件：" + cs->chart_file + L"（确认 charts 目录完整）");
            return;
        }

        // 各玩法授权闸门：未授权时不注入 / 不转发按键，统一经 require_chart_consent 提示授权。
        // 布谷传说谱：软件会拦截舞台键（切盾）并按原始音级向游戏注入按键。
        if (cs->fold_stage &&
            !require_chart_consent(L"布谷传说谱", kConsentUnauthInject, L"布谷传说谱面需要授权"))
            return;

        // 布谷御环谱：软件自动把原始音级键发给游戏。
        if (cs->fold_defense &&
            !require_chart_consent(L"布谷御环谱", kConsentUnauthInject, L"布谷御环谱面需要授权"))
            return;

        // 折叠谱：未授权时按键无法转换为原谱按键，跟弹不能正常进行。
        const bool folded_chart = cs->fold_keys >= 1 && cs->fold_keys < keys::LaneCount &&
                                  !cs->fold_defense;
        if (folded_chart) {
            const std::wstring play = (cs->fold_keys == 2 && cs->fold_horizontal)
                ? std::wstring(L"布谷快跑折叠谱")
                : (std::to_wstring(cs->fold_keys) + L" 键折叠谱");
            if (!require_chart_consent(play, kConsentUnauthFold, L"折叠谱面需要授权")) return;
        }

        // 布谷接盘谱：软件自动把原始音级键发给游戏。
        if (cs->play_brick &&
            !require_chart_consent(L"布谷接盘谱", kConsentUnauthInject, L"布谷接盘谱面需要授权"))
            return;

        // 自定义轨道键（改绑）属于截获按键输入，与折叠谱共用同一风险告知闸门：
        // 未授权时只透传键盘原生输入、不向游戏转发固定键，跟弹无法正常进行。
        if (studio::lane_remap_custom(model.keys) &&
            !require_consent_or_prompt(
                L"游戏键位已改为自定义（按自定义键时向游戏发送固定键 A S D F J K L）。",
                kConsentUnauthRemap, L"自定义键位需要授权"))
            return;

        // 已有跟弹层在运行（主界面被恢复后再次点开始跟弹）：先结束旧进程，避免叠加残留
        if (!overlay_pids.empty()) terminate_overlays();

        // 演奏中一切切换（难度 / HUD / 底板 / 穿透 / 偏移 / 键位）都由设置页决定，
        // 这里一次性拼成命令行交给播放层；演奏中只剩绑定的键本身会响应。
        const SettingsState& s = model.settings;
        std::wstring args = L"\"" + chart + L"\" --judge=" + (s.judge_mode == 1 ? L"easy" : L"normal");
        args += L" --note-speed=";
        {
            wchar_t spbuf[16] = {};
            swprintf(spbuf, 16, L"%.1f", studio::note_speed_seconds(s.note_speed));
            args += spbuf;
        }
        args += L" --fps-limit=" + std::to_wstring(studio::clamp_fps_limit(s.fps_limit));
        if (s.show_judge_rect) args += L" --judge-rect=1";
        if (s.brick_mouse) args += L" --brick-mouse=1";
        if (s.defense_mouse) args += L" --defense-mouse=1";
        if (!s.show_hud) args += L" --hud=0";
        if (!s.show_panel) args += L" --panel=0";
        if (!s.click_through) args += L" --no-click-through";
        if (!s.auto_calibrate) args += L" --no-align";
        if (s.judge_offset_ms != 0) args += L" --judge-offset=" + std::to_wstring(s.judge_offset_ms);
        if (s.visual_offset_ms != 0)
            args += L" --visual-offset=" + std::to_wstring(s.visual_offset_ms);
        // 自动弹奏：闸一=开关，闸二=有效留痕；两闸都过才把 --auto-play 传给跟弹层
        if (s.auto_play && studio::consent_valid(s.consent)) args += L" --auto-play";
        std::wstring lane_tokens;
        for (int i = 0; i < keys::LaneCount; ++i) {
            if (i) lane_tokens += L",";
            lane_tokens += key_token(model.keys.lane[i]);
        }
        args += L" --keys=" + lane_tokens;
        args += L" --key-play-pause=" + key_token(model.keys.play_pause);
        args += L" --key-restart=" + key_token(model.keys.restart);
        args += L" --key-realign=" + key_token(model.keys.realign);
        args += L" --key-manual-align=" + key_token(model.keys.manual_align);
        args += L" --key-exit=" + key_token(model.keys.exit);
        args += L" --key-brick-left=" + key_token(model.keys.brick_get(keys::BrickLeft));
        args += L" --key-brick-right=" + key_token(model.keys.brick_get(keys::BrickRight));
        args += L" --key-brick-boost=" + key_token(model.keys.brick_get(keys::BrickBoost));
        args += L" --key-stage-left=" + key_token(model.keys.stage_get(keys::StageLeft));
        args += L" --key-stage-up=" + key_token(model.keys.stage_get(keys::StageUp));
        args += L" --key-stage-right=" + key_token(model.keys.stage_get(keys::StageRight));
        args += L" --key-defense-up=" + key_token(model.keys.defense_get(keys::DefenseUp));
        args += L" --key-defense-down=" + key_token(model.keys.defense_get(keys::DefenseDown));
        args += L" --key-defense-left=" + key_token(model.keys.defense_get(keys::DefenseLeft));
        args += L" --key-defense-right=" + key_token(model.keys.defense_get(keys::DefenseRight));
        args += L" --parent-pid=" + std::to_wstring(GetCurrentProcessId());
        if (no_elevate_overlay) args += L" --no-elevate";

        // 跟弹层要靠抓屏识别键帽，主界面留在屏幕上会挡住游戏：先最小化自己。
        search_focus = false;
        ShowWindow(hwnd, SW_MINIMIZE);
        UpdateWindow(hwnd);
        Sleep(160);              // 等最小化动画结束，别让抓屏抓到主界面

        HANDLE proc = nullptr;
        spawn_error = 0;
        if (no_elevate_overlay) {
            std::wstring cmd = L"\"" + std::wstring(exe) + L"\" " + args;
            std::vector<wchar_t> buf(cmd.begin(), cmd.end());
            buf.push_back(L'\0');
            STARTUPINFOW si{};
            si.cb = sizeof(si);
            PROCESS_INFORMATION pi{};
            if (CreateProcessW(exe, buf.data(), nullptr, nullptr, FALSE, 0, nullptr,
                               dir.c_str(), &si, &pi)) {
                CloseHandle(pi.hThread);
                proc = pi.hProcess;
            } else {
                spawn_error = GetLastError();
            }
        } else {
            // 与直接命令行启动一致：游戏是管理员进程，跟弹层需要提权
            SHELLEXECUTEINFOW sei{};
            sei.cbSize = sizeof(sei);
            sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
            sei.lpVerb = L"runas";
            sei.lpFile = exe;
            sei.lpParameters = args.c_str();
            sei.lpDirectory = dir.c_str();
            sei.nShow = SW_SHOWNORMAL;
            if (ShellExecuteExW(&sei)) {
                proc = sei.hProcess;
            } else {
                spawn_error = GetLastError();
            }
        }

        if (!proc) {
            if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
            wchar_t code[32] = {};
            swprintf(code, 32, L"%lu", (unsigned long)spawn_error);
            const std::wstring hint =
                (spawn_error == ERROR_CANCELLED)
                    ? L"已取消提权；可用 --studio-no-elevate 启动本界面，以普通权限验证对齐画面"
                    : L"请确认程序目录下 charts 完整、且未被安全软件拦截";
            notify(std::wstring(L"启动跟弹层失败（错误 ") + code + L"）：" + hint);
            return;
        }

        const DWORD child_pid = GetProcessId(proc);
        if (child_pid != 0) overlay_pids.push_back(child_pid);
        auto* w = new WaitChild{proc, child_pid, hwnd};
        HANDLE th = CreateThread(nullptr, 0, wait_child_thread, w, 0, nullptr);
        if (th) {
            CloseHandle(th);
        } else {
            if (child_pid != 0)
                overlay_pids.erase(
                    std::remove(overlay_pids.begin(), overlay_pids.end(), child_pid),
                    overlay_pids.end());
            CloseHandle(proc);
            delete w;
            // 子进程已启动且主界面已最小化：线程创建失败时无线程负责恢复主窗口
            if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
            notify(L"跟弹层已启动，但创建等待监视线程失败；已恢复主窗口，请手动切回跟弹层");
        }
    }

    // ---- 动作分发（表驱动点击处理见 studio_shell_clicks.inl）----
#include "studio_shell_clicks.inl"
};

// 窗口过程与原生输入框子类化
#include "studio_shell_window.inl"

} // namespace

int run_ui(HINSTANCE inst, const std::wstring& start_page, const std::wstring& start_chart,
           bool no_elevate_overlay, const std::wstring& start_import) {
    // DPI 感知：按物理像素布局，避免被系统缩放拉糊（重复调用无副作用）
    using SetCtxFn = BOOL(WINAPI*)(void*);
    if (HMODULE u32 = GetModuleHandleW(L"user32.dll")) {
        auto fn = reinterpret_cast<SetCtxFn>(
            reinterpret_cast<void*>(GetProcAddress(u32, "SetProcessDpiAwarenessContext")));
        if (fn) fn((void*)-4);
    }

    Shell sh;
    sh.no_elevate_overlay = no_elevate_overlay;
    sh.family = pick_font_family().release();
    sh.ini_path = studio::default_settings_path();
    sh.load_settings();
    sh.load_library();
    if (!start_import.empty()) sh.do_import_file(start_import);   // --studio-import=（调试 / 测试直达）

    const std::wstring sp = xg::w_lower(start_page);
    if (sp == L"editor") sh.model.go(Page::Editor);
    else if (sp == L"settings") sh.model.go(Page::Settings);
    else sh.model.page = Page::Library;
    if (!start_chart.empty()) {
        const std::wstring want = xg::w_lower(start_chart);
        for (int i = 0; i < (int)sh.model.charts().size(); ++i) {
            if (xg::w_iequals(sh.model.charts()[i].id, want) ||
                sh.model.charts()[i].title == start_chart) {
                sh.model.select_chart(i);
                if (sh.model.page == Page::Editor) sh.model.open_editor(i);
                break;
            }
        }
    }

    static HICON app_icon = make_note_icon();
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = app_icon;
    wc.hIconSm = app_icon;
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"BuguBoxMain";
    if (!RegisterClassExW(&wc)) {
        delete sh.family;
        return 10;
    }

    const DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    RECT rc{0, 0, 1240, 800};
    AdjustWindowRectEx(&rc, style, FALSE, 0);
    const int ww = rc.right - rc.left, wh = rc.bottom - rc.top;
    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    const int wx = (int)wa.left + std::max(0, ((int)(wa.right - wa.left) - ww) / 2);
    const int wy = (int)wa.top + std::max(0, ((int)(wa.bottom - wa.top) - wh) / 2);

    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"布谷音盒", style, wx, wy, ww, wh,
                                nullptr, nullptr, inst, &sh);
    if (!hwnd) {
        delete sh.family;
        return 11;
    }
    SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(app_icon));
    SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(app_icon));

    sh.model.open_welcome();   // 每次启动先弹欢迎页；不落盘、不记忆
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    SetForegroundWindow(hwnd);

    // 启动后台版本检查（线程自结束，句柄立即关闭；结果经 WM_APP + 2 回到主线程）
    sh.start_update_check(false);

    MSG msg{};
    BOOL gm = 0;
    while ((gm = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    sh.release_surface();
    ui::clear_font_cache();   // 字体对象在字体族销毁前释放
    delete sh.family;
    if (gm == -1) return 1;   // 取消息出错：msg 未被写入，不能把未初始化值当退出码
    return (int)msg.wParam;
}

} // namespace studio

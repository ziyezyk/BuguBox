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

bool starts_with(const std::wstring& s, const wchar_t* prefix) {
    const size_t n = wcslen(prefix);
    return s.size() >= n && s.compare(0, n, prefix) == 0;
}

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

std::wstring module_dir() {
    wchar_t exe[MAX_PATH] = {};
    if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) return L".";
    std::wstring dir(exe);
    const size_t slash = dir.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring(L".") : dir.substr(0, slash);
}

bool path_exists(const std::wstring& p) {
    return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES;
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
    bmp.GetHBITMAP(Color(0, 0, 0, 0), &colorBmp);
    HBITMAP maskBmp = CreateBitmap(S, S, 1, 1, nullptr);
    std::vector<BYTE> zeros((((S + 31) / 32) * 4) * S, 0);
    SetBitmapBits(maskBmp, static_cast<DWORD>(zeros.size()), zeros.data());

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
    post_to_main_if_alive(w->hwnd, WM_APP + 1, 0);
    delete w;
    return 0;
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
    int   drag_mode = 0;          // 0 无，1 进度条，3 面板分隔条，4 无轨接取预览横向拖动音符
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
    void load_library() {
        base_dir = module_dir();
        xg::ensure_directory(base_dir + L"\\charts");   // 仅拷贝 exe 到空目录时自动补建 charts
        model.set_base_dir(base_dir);
        model.clear_library();
        std::vector<std::wstring> names;
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW((base_dir + L"\\charts\\*.xbgd").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) names.push_back(fd.cFileName);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        std::sort(names.begin(), names.end());
        for (const std::wstring& n : names) {
            const std::wstring rel = L"charts\\" + n;
            std::string text;
            if (xg::file_read_all(base_dir + L"\\" + rel, text))
                model.add_chart_from_text(rel, text);
        }
    }

    int rows_visible() const {
        RECT rc{};
        if (!hwnd || !GetClientRect(hwnd, &rc)) return 8;
        return ui::editor_rows_visible(rc.bottom - rc.top);
    }

    // 软件输入框共用的编辑键分派：Enter 提交 / Esc 取消 / 方向键与 Home/End 移光标 /
    // Delete 删字符 / Ctrl+A 全选 / Ctrl+C 复制。调用方负责 invalidate 与返回 0。
    void handle_text_edit_key(int vk, const TextEditOps& ops) {
        const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        if (vk == VK_RETURN) {
            ops.commit();
        } else if (vk == VK_ESCAPE) {
            ops.cancel();
        } else if (vk == VK_LEFT) {
            ops.caret_left();
        } else if (vk == VK_RIGHT) {
            ops.caret_right();
        } else if (vk == VK_HOME) {
            ops.caret_home();
        } else if (vk == VK_END) {
            ops.caret_end();
        } else if (vk == VK_DELETE) {
            ops.erase();
        } else if (vk == 'A' && ctrl) {
            ops.select_all();
        } else if (vk == 'C' && ctrl) {
            const std::wstring sel = ops.selection();
            if (!sel.empty()) copy_text_to_clipboard(sel);
        }
    }

    bool save_editor() {
        std::wstring msg, err;
        if (model.editor_save(&msg, &err)) {
            model.editor_ensure_visible(rows_visible());
            notify(msg);
            return true;
        }
        model.editor_ensure_visible(rows_visible());
        notify(err);
        return false;
    }

    // 离开编辑页 / 关闭窗口前的未保存拦截：是=保存并离开，否=放弃修改，取消=留下
    bool maybe_leave_editor() {
        if (model.recording) rec_finish();   // 录制先落盘，再走未保存拦截
        if (model.page != Page::Editor || !model.editor_dirty()) return true;
        if (model.preview_playing) stop_preview_audio();   // 模态框期间不让声音继续跑
        const int r = MessageBoxW(
            hwnd,
            L"当前谱面有未保存的修改。\n\n是：保存并离开\n否：放弃修改离开\n取消：继续编辑",
            L"谱面编辑", MB_YESNOCANCEL | MB_ICONQUESTION);
        if (r == IDYES) return save_editor();
        if (r == IDNO) {
            model.editor_reload();
            return true;
        }
        return false;
    }

    // 折叠转换前处理未保存修改：转换会复制内存谱面并切到新副本，不能让原谱的
    // 未保存修改被静默搁置。是=保存原谱后转换；否=放弃修改重载磁盘版本再转换；
    // 取消=留在编辑器继续编辑。
    bool confirm_fold_convert() {
        if (model.recording) rec_finish();
        if (model.page != Page::Editor || !model.editor_dirty()) return true;
        if (model.preview_playing) stop_preview_audio();
        const int r = MessageBoxW(
            hwnd,
            L"当前谱面有未保存的修改。\n\n是：保存原谱后再转换\n否：放弃修改并转换\n取消：继续编辑",
            L"折叠转换", MB_YESNOCANCEL | MB_ICONQUESTION);
        if (r == IDYES) return save_editor();
        if (r == IDNO) {
            model.editor_reload();
            return true;
        }
        return false;
    }

    // 停止预览与声音（保留播放头位置；手动停止 / 离开页面 / 改谱前调用）
    void stop_preview_audio() {
        preview_audio.stop();
        model.preview_playing = false;
    }

    // 选中行 / 滚轮定位等会改 preview_pos 的操作：正在播时先暂停，避免画面与声音脱节
    void pause_preview_for_seek() {
        if (model.preview_playing || preview_audio.playing()) stop_preview_audio();
    }

    // 应用量化选项：改谱前先停声，面板关闭，结果走 toast
    void apply_quantize() {
        model.quantize_panel_visible = false;
        if (model.preview_playing) stop_preview_audio();
        model.preview_pos = 0.0;
        const std::wstring msg =
            model.editor_quantize_ex(model.quantize_grid, model.quantize_strength, rows_visible());
        if (!msg.empty()) notify(msg);
    }

    // 从谱面比例 pos 开始（或继续）预览：音频同步从同一时刻起播
    bool start_preview_at(double pos) {
        if (!model.editor_loaded() || model.editor_chart().notes.empty()) {
            notify(L"还没有音符可预览");
            return false;
        }
        const xg::Chart& ch = model.editor_chart();
        const int64_t total_us = xg::effective_lead_us(ch) + ch.end_us();
        if (total_us <= 50000) {
            notify(L"还没有音符可预览");
            return false;
        }
        if (pos < 0.0) pos = 0.0;
        if (pos >= 1.0) pos = 0.0;   // 已播完后再按播放：从头开始
        int64_t start_us = (int64_t)std::llround(pos * (double)total_us);
        if (start_us >= total_us) {
            pos = 0.0;
            start_us = 0;
        }
        std::wstring err;
        if (!preview_audio.start(xg::preview_audio_notes(ch), &err,
                                 xg::PreviewAudioBackend::Auto, start_us, ch.instrument)) {
            notify(L"预览音频不可用：" + err + L"（本次仅显示播放头）");
        }
        model.preview_playing = true;
        model.preview_pos = pos;
        last_tick = GetTickCount64();
        invalidate();
        return true;
    }

    // 播放 / 暂停 / 继续：暂停保留位置；中途再按从暂停处继续，已到结尾则从头
    void toggle_preview() {
        if (!model.editor_loaded() || model.editor_chart().notes.empty()) {
            notify(L"还没有音符可预览");
            return;
        }
        if (model.preview_playing) {
            preview_audio.stop();
            model.preview_playing = false;
            invalidate();
            return;
        }
        double pos = model.preview_pos;
        if (!(pos > 0.0 && pos < 1.0)) pos = 0.0;
        start_preview_at(pos);
    }

    // ---- 按键记录（F2 / 工具栏按钮）：录下按键与真实时长、间隔 ----
    static int lane_for_rec_key(int vk) {
        return studio::editor_key_lane(vk);   // 1–7 / 小键盘 1–7 / A S D F J K L
    }

    int64_t rec_now_us() const {
        if (!rec_anchor || rec_freq.QuadPart <= 0) return 0;
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        const double us = (double)(now.QuadPart - rec_t0.QuadPart) * 1000000.0 /
                          (double)rec_freq.QuadPart;
        return us > 0.0 ? (int64_t)us : 0;
    }

    void rec_clear_runtime() {
        rec_raw.clear();
        for (auto& l : rec_lanes) l = RecLane{};
        rec_anchor = false;
        rec_seq = 0;
        model.recording = false;
        model.record_notes = 0;
        model.record_held = 0;
        model.record_elapsed_ms = 0;
    }

    bool rec_begin() {
        if (!model.editor_loaded()) {
            notify(L"请先打开或新建谱面，再开始按键记录");
            return false;
        }
        if (model.editor_is_folded()) {
            notify(L"折叠谱不提供按键记录；录入音符请到 7 键谱面，折叠谱只调整显示轨与合并组");
            return false;
        }
        if (model.recording) return false;
        model.editor_input_cancel();
        if (model.preview_playing || preview_audio.playing()) {
            preview_audio.stop();
            model.preview_playing = false;
        }
        rec_clear_runtime();
        QueryPerformanceFrequency(&rec_freq);
        model.recording = true;
        notify(L"按键记录开始（写入到选中音符之后）：按 1–7 或 A S D F J K L，Esc / F2 结束");
        invalidate();
        return true;
    }

    bool rec_key_down(int vk) {
        if (!model.recording) return false;
        if (vk == VK_ESCAPE || vk == keys::kF2) {
            rec_finish();
            return true;
        }
        if (ctrl_down || shift_down) return true;   // 组合键不录入
        const int lane = lane_for_rec_key(vk);
        if (lane < 0) return true;                   // 记录期间吞掉其余键，避免误改谱
        RecLane& l = rec_lanes[lane];
        if (l.down) return true;                     // Windows 长按自动重复，不算新音
        if (!rec_anchor) {
            QueryPerformanceCounter(&rec_t0);
            rec_anchor = true;
        }
        l.down = true;
        l.down_us = rec_now_us();
        l.seq = ++rec_seq;
        model.record_held |= (1 << lane);
        invalidate();
        return true;
    }

    bool rec_key_up(int vk) {
        if (!model.recording) return false;
        const int lane = lane_for_rec_key(vk);
        if (lane < 0) return true;
        RecLane& l = rec_lanes[lane];
        if (!l.down) return true;
        const int64_t off = rec_now_us();
        rec_raw.push_back({lane, l.down_us, std::max(l.down_us, off), l.seq});
        l.down = false;
        model.record_held &= ~(1 << lane);
        model.record_notes = (int)rec_raw.size();
        invalidate();
        return true;
    }

    void rec_tick() {
        if (!model.recording) return;
        model.record_elapsed_ms = (int)std::max<int64_t>(0, rec_now_us() / 1000);
        model.record_notes = (int)rec_raw.size();
    }

    void rec_finish() {
        if (!model.recording) return;
        if (rec_anchor) {
            const int64_t end_us = rec_now_us();
            for (int lane = 0; lane < 7; ++lane) {
                RecLane& l = rec_lanes[lane];
                if (!l.down) continue;
                rec_raw.push_back({lane, l.down_us, std::max(l.down_us, end_us), l.seq});
                l.down = false;
            }
        }
        std::stable_sort(rec_raw.begin(), rec_raw.end(), [](const RecNote& a, const RecNote& b) {
            if (a.at_us != b.at_us) return a.at_us < b.at_us;
            return a.seq < b.seq;
        });
        std::vector<xg::Note> notes;
        notes.reserve(rec_raw.size());
        for (const RecNote& r : rec_raw) {
            xg::Note n;
            n.lane = r.lane;
            n.at = std::max<int64_t>(0, r.at_us);
            n.hold = std::max<int64_t>(20000, r.off_us - r.at_us);
            notes.push_back(n);
        }
        // .xbgd 事件序列是单线的：同时 / 重叠按住要截到下一音前，保证保存通过校验
        int trimmed = 0;
        constexpr int64_t kMinStepUs = 20000;
        // 先全量右推 at，保证所有相邻间隔都 >= kMinStepUs，再统一截断 hold；
        // 否则先推后的 at 仍用未推后的下一音 at 计算 room，密集输入会产生负时值。
        for (size_t i = 0; i < notes.size(); ++i) {
            if (i > 0 && notes[i].at < notes[i - 1].at + kMinStepUs)
                notes[i].at = notes[i - 1].at + kMinStepUs;
        }
        for (size_t i = 0; i + 1 < notes.size(); ++i) {
            const int64_t room = notes[i + 1].at - notes[i].at;
            if (notes[i].hold > room) {
                notes[i].hold = room;
                ++trimmed;
            }
        }
        rec_clear_runtime();
        const std::wstring msg = model.editor_apply_recording(notes, trimmed, rows_visible());
        if (!msg.empty()) notify(msg);
        invalidate();
    }

    // ---- 预览交互：拖动进度条 / 平移缩放后的轨道 / 拖动右侧分隔条 ----
    RectF find_hit_rect(const std::wstring& id) const {
        for (const Hit& h : hits) {
            if (h.id == id) return h.rect;
        }
        return RectF(0.0f, 0.0f, 0.0f, 0.0f);
    }

    void editor_work_area(float& y, float& h) const {
        RECT rc{};
        if (!hwnd || !GetClientRect(hwnd, &rc)) {
            y = 0.0f;
            h = 1.0f;
            return;
        }
        const RectF area = ui::content_rect(rc.right, rc.bottom);
        y = area.Y + 62.0f;
        h = std::max(120.0f, area.GetBottom() - y - ui::kEditorFooterH);
    }

    void preview_begin_seek(int mx) {
        const RectF r = find_hit_rect(ui::ids::kEditorSeek);
        if (r.Width <= 0.0f) return;
        seek_rect = r;
        drag_mode = 1;
        seek_resume_play = model.preview_playing;
        if (model.preview_playing || preview_audio.playing()) {
            preview_audio.stop();   // 拖动过程中先停声（含刚播完的释放尾音），松手后按新位置续播
        }
        model.preview_playing = false;
        preview_seek_to_x(mx);
    }

    void preview_seek_to_x(int mx) {
        if (seek_rect.Width <= 0.0f) return;
        double frac = ((double)mx - (double)seek_rect.X) / (double)seek_rect.Width;
        frac = std::max(0.0, std::min(1.0, frac));
        model.preview_pos = frac;
        invalidate();
    }

    void split_begin(int my) {
        editor_work_area(split_work_y, split_work_h);
        drag_mode = 3;
        split_apply(my);
    }

    void split_apply(int my) {
        if (split_work_h <= 1.0f) return;
        double ratio = ((double)my - (double)split_work_y) / (double)split_work_h;
        const double min_r = (double)ui::kEditorMinPrevH / (double)split_work_h;
        const double max_r =
            1.0 - (double)(ui::kEditorRightGap + ui::kEditorMinInfoH) / (double)split_work_h;
        if (max_r >= min_r) ratio = std::max(min_r, std::min(max_r, ratio));
        else ratio = 0.5;
        model.preview_panel_ratio = ratio;
        invalidate();
    }

    // ---- 轨道预览：选中音符横向拖动（无轨接取改 x；普通谱改键位 lane；折叠谱改显示轨 view）
    // 拖动中只改预览，松手才写回左侧事件表 ----
    bool preview_x_drag_begin_at(int note_idx, int mx) {
        const RectF tr = find_hit_rect(ui::ids::kEditorTrack);
        preview_x_drag_mx = mx;
        if (model.editor_is_brick()) {
            if (!model.preview_x_drag_begin(note_idx)) return false;
            if (tr.Width <= 14.0f) {
                model.preview_x_drag_cancel();
                return false;
            }
            preview_x_drag_span = tr.Width - 14.0f;   // 去掉预览画布左右各 7px 留边
        } else {
            if (!model.preview_track_drag_begin(note_idx)) return false;
            const int cols = model.preview_track_drag_cols;
            if (tr.Width <= 1.0f || cols <= 0) {
                model.preview_track_drag_cancel();
                return false;
            }
            preview_track_x0 = tr.X;
            preview_track_w = tr.Width;
            preview_track_cols = cols;
        }
        drag_mode = 4;
        hover.clear();
        SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
        invalidate();
        return true;
    }

    void preview_x_drag_to(int mx) {
        if (drag_mode != 4) return;
        if (model.preview_x_drag) {
            if (preview_x_drag_span <= 0.0f) return;
            const double delta = ((double)mx - (double)preview_x_drag_mx) * 1000.0 /
                                 (double)preview_x_drag_span;
            model.preview_x_drag_set(delta);
        } else if (model.preview_track_drag) {
            if (preview_track_cols <= 0 || preview_track_w <= 1.0f) return;
            // 音符直接跳到鼠标所在轨道列（按列宽取整，夹到首尾列）
            const double u = ((double)mx - (double)preview_track_x0) / (double)preview_track_w;
            int col = (int)std::floor(u * (double)preview_track_cols);
            col = std::max(0, std::min(preview_track_cols - 1, col));
            model.preview_track_drag_set_col(col);
        } else {
            return;
        }
        invalidate();
    }

    void preview_x_drag_finish(bool commit) {
        if (drag_mode != 4) return;
        drag_mode = 0;
        if (commit) {
            const std::wstring msg = model.preview_x_drag
                                         ? model.preview_x_drag_commit(rows_visible())
                                         : model.preview_track_drag_commit(rows_visible());
            if (!msg.empty()) notify(msg);
        } else {
            model.preview_x_drag_cancel();
            model.preview_track_drag_cancel();
        }
        invalidate();
    }

    void end_preview_drag(bool resume_seek) {
        const int mode = drag_mode;
        drag_mode = 0;
        if (mode == 4) {
            model.preview_x_drag_cancel();
            model.preview_track_drag_cancel();
        }
        if (mode == 1) {
            const bool was = seek_resume_play;
            seek_resume_play = false;
            if (resume_seek && was) {
                if (model.preview_pos >= 0.9995) model.preview_pos = 1.0;
                else start_preview_at(model.preview_pos);
            }
        }
        invalidate();
    }

    const wchar_t* cursor_for_id(const std::wstring& id) const {
        if (drag_mode == 1) return IDC_HAND;
        if (drag_mode == 3) return IDC_SIZENS;
        if (drag_mode == 4) return IDC_SIZEWE;
        if (id == ui::ids::kEditorSplit || id == ui::ids::kEditorScroll ||
            id == ui::ids::kLibScroll || id == ui::ids::kSetScroll) return IDC_SIZENS;
        // 轨道预览：悬停已选中音符提示可横向拖动（无轨接取改 x / 普通谱改键位 / 折叠谱改显示轨）
        if (starts_with(id, ui::ids::kEditorNotePrefix)) {
            const int note = id_number(id, ui::ids::kEditorNotePrefix);
            const int row = model.editor_view_row_of_note(note);
            if (row >= 0 && model.editor_preview_selected(row)) return IDC_SIZEWE;
        }
        return id.empty() ? IDC_ARROW : IDC_HAND;
    }

    // ---- 导入谱面（.xbgd / .mid / .midi / .json） ----
    bool copy_text_to_clipboard(const std::wstring& text) {
        if (!OpenClipboard(hwnd)) return false;
        EmptyClipboard();
        const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
        HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
        bool ok = false;
        if (mem) {
            void* p = GlobalLock(mem);
            if (p) {
                std::memcpy(p, text.c_str(), bytes);
                GlobalUnlock(mem);
                if (SetClipboardData(CF_UNICODETEXT, mem)) {
                    mem = nullptr;          // 所有权交给剪贴板
                    ok = true;
                }
            }
            if (mem) GlobalFree(mem);
        }
        CloseClipboard();
        return ok;
    }

    bool clipboard_text(std::wstring* out) const {
        if (!out || !OpenClipboard(hwnd)) return false;
        bool ok = false;
        if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
            if (const wchar_t* p = static_cast<const wchar_t*>(GlobalLock(h))) {
                *out = p;
                GlobalUnlock(h);
                ok = true;
            }
        }
        CloseClipboard();
        return ok;
    }

    // ---- 原生输入框（搜索 / 标题）：创建、同步、会话控制 ----
    std::wstring control_text(HWND h) const {
        if (!h) return std::wstring();
        const int n = GetWindowTextLengthW(h);
        if (n <= 0) return std::wstring();
        std::wstring s((size_t)n, L'\0');
        const int got = GetWindowTextW(h, &s[0], n + 1);
        s.resize((size_t)(got > 0 ? got : 0));
        return s;
    }

    void set_control_text(HWND h, const std::wstring& text) {
        if (!h) return;
        syncing_edit = true;
        SetWindowTextW(h, text.c_str());
        syncing_edit = false;
    }

    void create_field_edits() {
        auto make_font = [](int px, int weight) -> HFONT {
            return CreateFontW(-px, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                               DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
        };
        field_font_search = make_font(13, FW_MEDIUM);   // 约 12.5px 字号
        field_font_title = make_font(12, FW_MEDIUM);    // 12px 字号
        brush_search = CreateSolidBrush(RGB(255, 255, 255));
        brush_title = CreateSolidBrush(RGB(247, 249, 252));

        HINSTANCE inst = GetModuleHandleW(nullptr);
        auto make_edit = [&](int id, HFONT font, int limit) -> HWND {
            HWND h = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_LEFT | ES_AUTOHSCROLL,
                                     0, 0, 10, 10, hwnd,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), inst, nullptr);
            if (!h) return nullptr;
            SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
            SendMessageW(h, EM_SETLIMITTEXT, (WPARAM)limit, 0);
            SendMessageW(h, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(2, 2));
            return h;
        };
        edit_search = make_edit(4201, field_font_search, 32);
        edit_title = make_edit(4202, field_font_title, 64);
        if (edit_search) {
            g_search_edit_owner = this;
            g_search_edit_orig = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
                edit_search, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(field_edit_proc)));
        }
        if (edit_title) {
            g_title_edit = edit_title;
            g_title_edit_owner = this;
            g_title_edit_orig = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
                edit_title, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(field_edit_proc)));
        }
    }

    void destroy_field_edits() {
        if (edit_search) { DestroyWindow(edit_search); edit_search = nullptr; }
        if (edit_title) { DestroyWindow(edit_title); edit_title = nullptr; }
        g_title_edit = nullptr;
        g_search_edit_owner = nullptr;
        g_title_edit_owner = nullptr;
        if (field_font_search) { DeleteObject(field_font_search); field_font_search = nullptr; }
        if (field_font_title) { DeleteObject(field_font_title); field_font_title = nullptr; }
        if (brush_search) { DeleteObject(brush_search); brush_search = nullptr; }
        if (brush_title) { DeleteObject(brush_title); brush_title = nullptr; }
    }

    bool search_focused() const { return edit_search && GetFocus() == edit_search; }
    bool title_focused() const { return edit_title && GetFocus() == edit_title; }

    void focus_search_edit() {
        if (!edit_search || !IsWindowVisible(edit_search)) return;
        const bool already = search_focused();
        if (!already) {
            SetFocus(edit_search);      // WM_SETFOCUS 会置 search_focus 并重绘
            const int n = GetWindowTextLengthW(edit_search);
            SendMessageW(edit_search, EM_SETSEL, (WPARAM)n, (LPARAM)n);
        }
        invalidate();
    }

    // 开始（或继续）标题原生输入会话：模型里仍是 meta_edit_active / meta_edit_field == 2，
    // 但文字、光标、选区都保存在系统 EDIT 控件内，提交时再写回模型。
    void begin_title_edit() {
        if (model.page != Page::Editor || !model.editor_loaded()) return;
        if (model.meta_edit_active && model.meta_edit_field == 2) return;
        // 点击子控件不会经过 on_click 的提交逻辑：先把其它行内输入收尾
        if (model.editor_edit_active) {
            const std::wstring msg = model.editor_input_commit(rows_visible());
            if (!msg.empty()) notify(msg);
        }
        if (model.meta_edit_active) {
            const std::wstring msg = model.meta_input_commit(rows_visible());
            if (!msg.empty()) notify(msg);
        }
        const std::wstring msg = model.meta_input_begin(2);
        if (!msg.empty()) {
            notify(msg);
            return;
        }
        if (edit_title && control_text(edit_title) != model.meta_edit_buf)
            set_control_text(edit_title, model.meta_edit_buf);
        invalidate();
    }

    void pull_title_text() {
        if (edit_title && model.meta_edit_active && model.meta_edit_field == 2)
            model.meta_edit_buf = control_text(edit_title);
    }

    void refresh_title_edit_text() {
        if (!edit_title) return;
        const std::wstring now = model.editor_loaded() ? xg::from_u8(model.editor_chart().title)
                                                       : std::wstring();
        if (control_text(edit_title) != now) set_control_text(edit_title, now);
    }

    // 提交标题编辑（失焦 / Enter / 点击别处 / 滚轮触发），并刷新子控件为规范化后的标题
    void commit_native_title() {
        if (!model.meta_edit_active || model.meta_edit_field != 2) return;
        pull_title_text();
        const std::wstring msg = model.meta_input_commit(rows_visible());
        if (!msg.empty()) notify(msg);
        refresh_title_edit_text();
        invalidate();
    }

    void cancel_native_title() {
        if (model.meta_edit_active && model.meta_edit_field == 2) model.meta_input_cancel();
        refresh_title_edit_text();
        if (title_focused()) SetFocus(hwnd);
        invalidate();
    }

    // 设置页「音符流速」输入提交：合法则落盘并提示，非法只提示原因不修改
    void commit_speed_edit() {
        if (!model.speed_edit_active) return;
        bool applied = false;
        const std::wstring err = model.speed_input_commit(&applied);
        if (applied) {
            commit(L"音符流速：" + ui::note_speed_text(model.settings.note_speed) +
                   L" · 下次开始跟弹生效");
        } else if (!err.empty()) {
            notify(err);
        }
        invalidate();
    }

    // 统一的谱面信息卡提交入口：标题提交原生 EDIT 内容，BPM / 步进保持软件输入
    std::wstring commit_meta_input() {
        if (!model.meta_edit_active) return std::wstring();
        if (model.meta_edit_field == 2) {
            pull_title_text();
            const bool had_focus = title_focused();
            const std::wstring msg = model.meta_input_commit(rows_visible());
            refresh_title_edit_text();
            if (had_focus) SetFocus(hwnd);   // 会触发 WM_KILLFOCUS；此时模型已退出标题态
            return msg;
        }
        return model.meta_input_commit(rows_visible());
    }

    void place_edit(HWND h, bool show, const RectF& r) {
        if (!h) return;
        const bool was_visible = IsWindowVisible(h) != 0;
        if (!show) {
            if (was_visible) ShowWindow(h, SW_HIDE);
            return;
        }
        RECT cur{};
        GetWindowRect(h, &cur);
        POINT tl{cur.left, cur.top};
        ScreenToClient(hwnd, &tl);
        const int x = (int)std::lround(r.X);
        const int y = (int)std::lround(r.Y);
        const int w = std::max(16, (int)std::lround(r.Width));
        const int hh = std::max(12, (int)std::lround(r.Height));
        if (!was_visible || tl.x != x || tl.y != y || (cur.right - cur.left) != w ||
            (cur.bottom - cur.top) != hh) {
            SetWindowPos(h, nullptr, x, y, w, hh, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (!was_visible) ShowWindow(h, SW_SHOWNA);
    }

    // 每次绘制后同步：按登记的矩形摆放/显隐原生输入框，并在模型与控件之间对齐文字
    void sync_field_edits() {
        const bool modal = model.welcome_visible || model.import_report.visible ||
                           model.quantize_panel_visible || model.fold_panel_visible ||
                           model.target_picker_visible || model.risk_dialog_visible;
        // 换页 / 重载 / 撤销等导致模型侧退出标题态：结束会话并收回子控件焦点
        if (!(model.meta_edit_active && model.meta_edit_field == 2) ||
            model.page != Page::Editor) {
            if (title_focused()) SetFocus(hwnd);
        }
        const bool show_search = !modal && model.page == Page::Library && has_search_rect;
        const bool show_title =
            !modal && model.page == Page::Editor && has_title_rect && model.editor_loaded();
        if (show_search) {
            place_edit(edit_search, true, search_edit_rect);
            if (edit_search) {
                const std::wstring want = model.search();
                if (control_text(edit_search) != want) {
                    const bool had_focus = search_focused();
                    set_control_text(edit_search, want);
                    if (had_focus) {
                        const int n = (int)want.size();
                        SendMessageW(edit_search, EM_SETSEL, (WPARAM)n, (LPARAM)n);
                    }
                }
            }
        } else {
            place_edit(edit_search, false, search_edit_rect);
        }
        if (show_title) {
            place_edit(edit_title, true, title_edit_rect);
            if (edit_title) {
                const bool editing = model.meta_edit_active && model.meta_edit_field == 2;
                const std::wstring want =
                    editing ? model.meta_edit_buf
                            : (model.editor_loaded() ? xg::from_u8(model.editor_chart().title)
                                                     : std::wstring());
                // 正在用原生控件编辑时不覆盖文字，避免重置光标与选区
                if (control_text(edit_title) != want && !(editing && title_focused()))
                    set_control_text(edit_title, want);
            }
        } else {
            place_edit(edit_title, false, title_edit_rect);
        }
    }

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
    static std::wstring path_file_name(const std::wstring& p) {
        const size_t s = p.find_last_of(L"\\/");
        return s == std::wstring::npos ? p : p.substr(s + 1);
    }
    static std::wstring path_stem(const std::wstring& p) {
        std::wstring n = path_file_name(p);
        const size_t d = n.find_last_of(L'.');
        if (d != std::wstring::npos && d > 0) n.resize(d);
        return n;
    }
    static std::wstring path_parent(const std::wstring& p) {
        const size_t s = p.find_last_of(L"\\/");
        return s == std::wstring::npos ? std::wstring() : p.substr(0, s);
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
        toast_until = GetTickCount64() + 2400;
    }

    std::wstring hit_at(int x, int y) {
        for (auto it = hits.rbegin(); it != hits.rend(); ++it) {
            if (model.welcome_visible && !starts_with(it->id, ui::ids::kWelcomePrefix)) continue;
            if (model.import_report.visible && !starts_with(it->id, ui::ids::kImportPrefix)) continue;
            if (model.quantize_panel_visible && !starts_with(it->id, ui::ids::kQuantPrefix)) continue;
            if (model.fold_panel_visible && !starts_with(it->id, ui::ids::kFoldPrefix)) continue;
            if (model.target_picker_visible && !starts_with(it->id, ui::ids::kPickPrefix)) continue;
            if (model.risk_dialog_visible && !starts_with(it->id, ui::ids::kRiskPrefix)) continue;
            const RectF& r = it->rect;
            if ((float)x >= r.X && (float)x < r.X + r.Width &&
                (float)y >= r.Y && (float)y < r.Y + r.Height) {
                if (it->id == ui::ids::kRiskScroll) risk_track_rect = r;   // 拖动换算用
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
        const float h = risk_track_rect.Height > 1.0f ? risk_track_rect.Height : 1.0f;
        float ratio = ((float)my - risk_track_rect.Y) / h;
        ratio = std::max(0.0f, std::min(1.0f, ratio));
        model.risk_scroll = ratio * model.risk_scroll_max;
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
        const float h = settings_track_rect.Height > 1.0f ? settings_track_rect.Height : 1.0f;
        float ratio = ((float)my - settings_track_rect.Y) / h;
        ratio = std::max(0.0f, std::min(1.0f, ratio));
        model.settings_scroll = ratio * model.settings_scroll_max;
        invalidate();
    }

    // 事件表滚动条：按滑块中心跟随鼠标 y 换算首行，支持拖动快速滑动
    void editor_scroll_to_y(int my) {
        if (!editor_sb_drag) return;
        const int total = (int)model.editor_view_rows().size();
        const int rows = rows_visible();
        const int maxScroll = std::max(0, total - rows);
        if (maxScroll <= 0) return;
        const float trackY = editor_sb_track_rect.Y;
        const float trackH = editor_sb_track_rect.Height > 1.0f ? editor_sb_track_rect.Height : 1.0f;
        const float thumbH =
            std::min(trackH, std::max(24.0f, trackH * (float)rows / (float)std::max(1, total)));
        const float travel = std::max(1.0f, trackH - thumbH);
        float ratio = ((float)my - trackY - thumbH * 0.5f) / travel;
        ratio = std::max(0.0f, std::min(1.0f, ratio));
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
        const float trackY = library_sb_track_rect.Y;
        const float trackH = library_sb_track_rect.Height > 1.0f ? library_sb_track_rect.Height : 1.0f;
        const float thumbH = std::min(trackH, std::max(24.0f, trackH * viewH / contentH));
        const float travel = std::max(1.0f, trackH - thumbH);
        float ratio = ((float)my - trackY - thumbH * 0.5f) / travel;
        ratio = std::max(0.0f, std::min(1.0f, ratio));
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

        // 折叠谱：未授权时按键无法转换为原谱按键，跟弹不能正常进行，先提示授权。
        const SettingsState& s = model.settings;
        const bool folded_chart = cs->fold_keys >= 1 && cs->fold_keys < keys::LaneCount;
        if (folded_chart && !studio::consent_valid(s.consent)) {
            const std::wstring kind = (cs->fold_keys == 2 && cs->fold_horizontal)
                ? std::wstring(L"布谷快跑折叠谱")
                : (std::to_wstring(cs->fold_keys) + L" 键折叠谱");
            const std::wstring msg =
                L"这条谱面是 " + kind + L"。\n\n"
                L"尚未完成风险告知授权：此时按下的折叠键无法转换为原谱按键发送给游戏，"
                L"只能在本机判定，无法正常跟弹。\n\n"
                L"是否前往「设置 → 玩法与判定」阅读风险告知并授权？";
            const int r = MessageBoxW(hwnd, msg.c_str(), L"折叠谱面需要授权",
                                      MB_YESNO | MB_ICONWARNING);
            if (r == IDYES) {
                search_focus = false;
                model.settings_tab = SettingsTab::Gameplay;
                model.go(Page::Settings);
                invalidate();
            }
            return;
        }

        // 无轨接取谱：软件自动把原始音级键发给游戏，未授权不注入按键，先提示授权。
        if (cs->play_brick && !studio::consent_valid(s.consent)) {
            const std::wstring msg =
                L"这条谱面是无轨接取谱。\n\n"
                L"尚未完成风险告知授权：此时软件不会把原始音级键发送给游戏，"
                L"只能在本机判定与计分，无法让游戏端参与判定。\n\n"
                L"是否前往「设置 → 玩法与判定」阅读风险告知并授权？";
            const int r = MessageBoxW(hwnd, msg.c_str(), L"无轨接取谱面需要授权",
                                      MB_YESNO | MB_ICONWARNING);
            if (r == IDYES) {
                search_focus = false;
                model.settings_tab = SettingsTab::Gameplay;
                model.go(Page::Settings);
                invalidate();
            }
            return;
        }

        // 自定义轨道键（改绑）属于截获按键输入，与折叠谱共用同一风险告知闸门：
        // 未授权时只透传键盘原生输入、不向游戏转发固定键，跟弹无法正常进行，先提示授权。
        if (!studio::consent_valid(s.consent) && studio::lane_remap_custom(model.keys)) {
            const std::wstring msg =
                L"游戏键位已改为自定义（按自定义键时向游戏发送固定键 A S D F J K L）。\n\n"
                L"尚未完成风险告知授权：此时不会拦截自定义按键，按键按键盘原生输入发送，"
                L"游戏收不到固定键，只能在本机判定，无法正常跟弹。\n\n"
                L"是否前往「设置 → 玩法与判定」阅读风险告知并授权？";
            const int r = MessageBoxW(hwnd, msg.c_str(), L"自定义键位需要授权",
                                      MB_YESNO | MB_ICONWARNING);
            if (r == IDYES) {
                search_focus = false;
                model.settings_tab = SettingsTab::Gameplay;
                model.go(Page::Settings);
                invalidate();
            }
            return;
        }

        // 演奏中一切切换（难度 / HUD / 底板 / 穿透 / 偏移 / 键位）都由设置页决定，
        // 这里一次性拼成命令行交给播放层；演奏中只剩绑定的键本身会响应。
        std::wstring args = L"\"" + chart + L"\" --judge=" + (s.judge_mode == 1 ? L"easy" : L"normal");
        args += L" --note-speed=";
        {
            wchar_t spbuf[16] = {};
            swprintf(spbuf, 16, L"%.1f", studio::note_speed_seconds(s.note_speed));
            args += spbuf;
        }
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

        auto* w = new WaitChild{proc, hwnd};
        HANDLE th = CreateThread(nullptr, 0, wait_child_thread, w, 0, nullptr);
        if (th) {
            CloseHandle(th);
        } else {
            CloseHandle(proc);
            delete w;
            // 子进程已启动且主界面已最小化：线程创建失败时无线程负责恢复主窗口
            if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
            notify(L"跟弹层已启动，但创建等待监视线程失败；已恢复主窗口，请手动切回跟弹层");
        }
    }

    // ---- 动作分发 ----
    // 分层：模态面板拦截 → 固定全局卡 → 输入态收尾 → 前缀 ID 注册表 → 固定 ID 分派（曲库 / 编辑 / 设置）。
    void open_url(const wchar_t* url) {
        if ((INT_PTR)ShellExecuteW(nullptr, L"open", url, nullptr, nullptr,
                                   SW_SHOWNORMAL) <= 32)
            notify(L"打开网页失败，请手动复制网址");
    }

    // 模态面板：命中任一可见面板即消费本次点击（面板外点击不落到下层页面）
    bool on_click_modal(const std::wstring& id) {
        // 启动欢迎弹窗是模态面板：三个外链按钮 +「知道了」
        if (model.welcome_visible) {
            if (id == ui::ids::kWelcomeOk) {
                model.close_welcome();
            } else if (id == ui::ids::kWelcomeHome) {
                open_url(kUrlBilibili);
            } else if (id == ui::ids::kWelcomeSponsor) {
                open_url(kUrlAfdian);
            } else if (id == ui::ids::kWelcomeDownload) {
                open_url(kUrlReleases);
            }
            invalidate();
            return true;
        }
        // 风险告知是模态面板：滚动条 / 取消 / 确认（确认需划到底且满 3s）
        if (model.risk_dialog_visible) {
            if (id == ui::ids::kRiskCancel) {
                model.risk_dialog_visible = false;
                pending_keys_detail = false;   // 取消授权：放弃自动进入键位详情
            } else if (id == ui::ids::kRiskAck) {
                const unsigned long long now = GetTickCount64();
                const bool timeOk = now >= model.risk_open_ms + 3000ULL;
                if (timeOk && model.risk_at_bottom()) {
                    grant_consent();
                    model.risk_dialog_visible = false;
                }
            } else if (id == ui::ids::kRiskScroll) {                // 点滚动条轨道：把滑块跳到点击位置附近
                // （具体位移在 WM_LBUTTONDOWN 里按 y 精确处理，这里留空避免误触）
            }
            invalidate();
            return true;
        }
        // 导入失败清单是模态面板：只响应「复制清单 / 关闭」
        if (model.import_report.visible) {
            if (id == ui::ids::kImportCopy) copy_import_report();
            else if (id == ui::ids::kImportClose) dismiss_import_report();
            return true;
        }
        if (model.quantize_panel_visible) {
            if (starts_with(id, ui::ids::kQuantGridPrefix)) {
                const int g = id_number(id, ui::ids::kQuantGridPrefix);
                if (g == 4 || g == 8 || g == 16 || g == 32) model.quantize_grid = g;
            } else if (starts_with(id, ui::ids::kQuantStrengthPrefix)) {
                const int s = id_number(id, ui::ids::kQuantStrengthPrefix);
                if (s == 25 || s == 50 || s == 75 || s == 100) model.quantize_strength = s;
            } else if (id == ui::ids::kQuantCancel) {
                model.quantize_panel_visible = false;
            } else if (id == ui::ids::kQuantApply) {
                apply_quantize();
            }
            return true;
        }
        // 多键折叠面板是模态的：只响应面板内的选择 / 操作。
        if (model.fold_panel_visible) {
            if (id == ui::ids::kFoldHoriz2K) {
                model.fold_panel_keys = 2;
                model.fold_panel_horiz = true;
                model.fold_panel_brick = false;
            } else if (starts_with(id, ui::ids::kFoldKeysPrefix)) {
                const int n = id_number(id, ui::ids::kFoldKeysPrefix);
                if (n >= 1 && n <= 6) {
                    model.fold_panel_keys = n;
                    model.fold_panel_horiz = false;
                    model.fold_panel_brick = false;
                }
            } else if (starts_with(id, ui::ids::kFoldModePrefix)) {
                const int n = id_number(id, ui::ids::kFoldModePrefix);
                if (n == 1) {
                    // 无轨接取：独立玩法（不并入折叠键数），选中后点转换生成无轨接取副本
                    model.fold_panel_brick = true;
                } else if (n == 3 || n == 4) {
                    const wchar_t* nm = n == 3 ? L"3k舞台" : L"4k防御";
                    notify(std::wstring(L"「") + nm + L"」玩法开发中，敬请期待");
                }
            } else if (id == ui::ids::kFoldApply) {
                if (!confirm_fold_convert()) {
                    invalidate();
                    return true;
                }
                const std::wstring msg = model.fold_panel_brick
                    ? model.editor_convert_brick()
                    : model.editor_convert_fold(model.fold_panel_keys, model.fold_panel_horiz);
                if (!msg.empty()) notify(msg);
                model.fold_panel_visible = false;
            } else if (id == ui::ids::kFoldUnfold) {
                const std::wstring msg = model.editor_unfold();
                if (!msg.empty()) notify(msg);
            } else if (id == ui::ids::kFoldClose || id == ui::ids::kFoldCancel) {
                model.fold_panel_visible = false;
            }
            return true;
        }
        return false;
    }

    // ---- 前缀 ID 处理函数（每个函数自行解析 id 尾部下标） ----
    bool click_lib_filter(const std::wstring& id) {
        const int f = id_number(id, ui::ids::kLibFilterPrefix);
        model.set_filter(f <= 0 ? Filter::All : (f == 1 ? Filter::Folded : Filter::Favorite));
        search_focus = false;
        return true;
    }
    bool click_lib_foldtype(const std::wstring& id) {
        const int n = id_number(id, ui::ids::kLibFoldtypePrefix);
        // 再次点击已选中的类型：取消类型筛选（回到全部折叠谱）
        if (n >= 1 && n <= 6) model.set_fold_type(model.fold_type() == n ? 0 : n);
        search_focus = false;
        return true;
    }
    bool click_lib_mode(const std::wstring& id) {
        // 折叠库玩法模式按钮：布谷快跑 = 2 键横移折叠（已实现，筛选布谷快跑谱面）；
        // 无轨接取 / 3k舞台 / 4k防御 先占位，点击仅提示开发中。
        const int n = id_number(id, ui::ids::kLibModePrefix);
        search_focus = false;
        if (n == 2) {
            model.set_fold_type(model.fold_type() == 7 ? 0 : 7);
        } else if (n == 1) {
            model.set_fold_type(model.fold_type() == 8 ? 0 : 8);
        } else if (n == 3 || n == 4) {
            const wchar_t* nm = n == 3 ? L"3k舞台" : L"4k防御";
            notify(std::wstring(L"「") + nm + L"」玩法开发中，敬请期待");
        }
        return true;
    }
    bool click_chart(const std::wstring& id) {
        search_focus = false;
        model.select_chart(id_number(id, ui::ids::kChartPrefix));
        return true;
    }
    bool click_editor_time(const std::wstring& id, const wchar_t* prefix, int field) {
        const int idx = id_number(id, prefix);
        pause_preview_for_seek();
        const std::wstring msg = model.editor_input_begin(idx, field, rows_visible());
        if (!msg.empty()) notify(msg);
        return true;
    }
    bool click_editor_at(const std::wstring& id) {
        return click_editor_time(id, ui::ids::kEditorAtPrefix, 0);
    }
    bool click_editor_hold(const std::wstring& id) {
        return click_editor_time(id, ui::ids::kEditorHoldPrefix, 1);
    }
    bool click_editor_gap(const std::wstring& id) {
        return click_editor_time(id, ui::ids::kEditorGapPrefix, 2);
    }
    bool click_editor_x(const std::wstring& id, const wchar_t* prefix, int which) {
        const int idx = id_number(id, prefix);
        pause_preview_for_seek();
        const std::wstring msg = model.editor_input_begin_x(idx, which, rows_visible());
        if (!msg.empty()) notify(msg);
        return true;
    }
    bool click_editor_xhead(const std::wstring& id) {
        return click_editor_x(id, ui::ids::kEditorXHeadPrefix, 0);
    }
    bool click_editor_xtail(const std::wstring& id) {
        return click_editor_x(id, ui::ids::kEditorXTailPrefix, 1);
    }
    bool click_editor_view(const std::wstring& id) {
        const int idx = id_number(id, ui::ids::kEditorViewPrefix);
        const std::wstring msg = model.editor_cycle_view(idx);
        if (!msg.empty()) notify(msg);
        return true;
    }
    bool click_editor_lane(const std::wstring& id) {
        const int idx = id_number(id, ui::ids::kEditorLanePrefix);
        const std::wstring msg = model.editor_cycle_lane(idx);
        if (!msg.empty()) notify(msg);
        return true;
    }
    bool click_editor_multi(const std::wstring& id) {
        // 折叠谱：仅「间隔 ms」列及右侧区域切换多选（加入 / 取消该行）
        const int idx = id_number(id, ui::ids::kEditorMultiPrefix);
        pause_preview_for_seek();
        const std::wstring msg = model.editor_toggle_select(idx);
        if (!msg.empty()) notify(msg);
        return true;
    }
    bool click_editor_note(const std::wstring& id) {
        // 轨道预览里点音符：事件表跳到对应行（该行滚到顶部并选中），预览时间轴保持不动
        const int note = id_number(id, ui::ids::kEditorNotePrefix);
        const int row = model.editor_view_row_of_note(note);
        if (row >= 0) model.editor_reveal_row(row, rows_visible());
        return true;
    }
    bool click_editor_row(const std::wstring& id) {
        // 整行其它区域：普通谱单选该行；折叠谱移动选择框并清空多选集合
        const int idx = id_number(id, ui::ids::kEditorRowPrefix);
        pause_preview_for_seek();
        if (model.editor_is_folded()) model.editor_focus_row(idx);
        else model.editor_select_row(idx);
        return true;
    }
    bool click_set_tab(const std::wstring& id) {
        const int t = id_number(id, ui::ids::kSetTabPrefix);
        model.settings_tab =
            (SettingsTab)std::max(0, std::min(kSettingsTabCount - 1, t));
        model.settings_keys_detail = false;
        model.settings_more_keys_detail = false;
        model.settings_scroll = 0.0f;
        model.settings_scroll_max = 0.0f;
        capture_idx = -1;
        pending_keys_detail = false;
        return true;
    }
    bool click_pick_row(const std::wstring& id) {
        const int slot = id_number(id, ui::ids::kPickRowPrefix);
        if (slot >= 0 && slot < (int)model.window_picks.size()) {
            const WindowPickItem& it = model.window_picks[(size_t)slot];
            studio::TargetEntry t;
            t.name = it.exe.empty() ? it.title : it.exe;
            t.exe = it.exe;
            t.title = it.title;
            t.cls = it.cls;
            add_target(t);
        }
        return true;
    }
    bool click_set_target_del(const std::wstring& id) {
        const int idx = id_number(id, ui::ids::kSetTargetDelPrefix);
        if (idx >= 0 && idx < (int)model.settings.targets.size()) {
            const std::wstring nm = model.settings.targets[(size_t)idx].name;
            model.settings.targets.erase(model.settings.targets.begin() + idx);
            commit(L"已删除目标：" + (nm.empty() ? L"（未命名）" : nm));
        }
        return true;
    }
    bool click_key_bind(const std::wstring& id) {
        const int idx = id_number(id, ui::ids::kKeyBindPrefix);
        if (idx >= 0 && idx < keys::Count) {
            capture_idx = idx;
            model.toast.clear();
        }
        return true;
    }
    bool click_horiz_key(const std::wstring& id) {
        // 键组：点已有键块 → 该槽位改绑
        const int flat = id_number(id, ui::ids::kHorizKeyPrefix);
        const int g = flat / keys::MaxGroupKeys;
        const int slot = flat % keys::MaxGroupKeys;
        if (flat >= 0 && g >= 0 && g < keys::GroupCount && slot >= 0 &&
            slot < model.keys.group_count(g)) {
            capture_idx = ui::kKeyCaptureHorizBase + flat;
            model.toast.clear();
        }
        return true;
    }
    bool click_brick_key(const std::wstring& id) {
        // 无轨接取键组：点键块 → 捕获新按键
        const int b = id_number(id, ui::ids::kBrickKeyPrefix);
        if (b >= 0 && b < keys::BrickKeyCount) {
            capture_idx = ui::kKeyCaptureBrickBase + b;
            model.toast.clear();
        }
        return true;
    }
    bool click_horiz_add(const std::wstring& id) {
        // 键组：「＋ 添加」→ 追加槽位（满员不可再加）
        const int g = id_number(id, ui::ids::kHorizAddPrefix);
        if (g >= 0 && g < keys::GroupCount) {
            const int n = model.keys.group_count(g);
            const int maxK = model.keys.group_max_keys(g);
            if (n >= maxK) {
                notify(L"「" + group_binding_name(g) + L"」最多绑定 " +
                       std::to_wstring(maxK) + L" 个按键");
            } else {
                capture_idx = ui::kKeyCaptureHorizBase + g * keys::MaxGroupKeys + n;
                model.toast.clear();
            }
        }
        return true;
    }
    bool click_horiz_del(const std::wstring& id) {
        // 键组：键块右侧 × 移除该键（每组至少保留 1 个）
        const int flat = id_number(id, ui::ids::kHorizDelPrefix);
        const int g = flat / keys::MaxGroupKeys;
        const int slot = flat % keys::MaxGroupKeys;
        capture_idx = -1;
        // 先校验动态 ID 范围再访问键组，避免异常 ID 造成数组越界读
        const int n = (flat >= 0 && g >= 0 && g < keys::GroupCount) ? model.keys.group_count(g) : 0;
        if (flat >= 0 && g >= 0 && g < keys::GroupCount && slot >= 0 && slot < n) {
            const std::wstring oldKey = key_label(model.keys.group_key(g, slot));
            std::wstring err;
            if (!model.group_remove_key(g, slot, &err)) {
                notify(err);
            } else {
                const std::wstring msg = L"「" + group_binding_name(g) + L"」已移除按键 " +
                                         oldKey + L" · 已保存，下次开始跟弹生效";
                if (save_settings()) notify(msg);
                else notify(L"已移除按键，但保存 settings.ini 失败（仅本次运行有效）");
            }
        }
        return true;
    }

    // 前缀 ID 注册表：prefix → 处理函数
    bool on_click_prefix(const std::wstring& id) {
        using PrefixFn = bool (Shell::*)(const std::wstring&);
        struct PrefixEntry {
            const wchar_t* prefix;
            PrefixFn fn;
        };
        static constexpr PrefixEntry kTable[] = {
            {ui::ids::kLibFilterPrefix, &Shell::click_lib_filter},
            {ui::ids::kLibFoldtypePrefix, &Shell::click_lib_foldtype},
            {ui::ids::kLibModePrefix, &Shell::click_lib_mode},
            {ui::ids::kChartPrefix, &Shell::click_chart},
            {ui::ids::kEditorAtPrefix, &Shell::click_editor_at},
            {ui::ids::kEditorHoldPrefix, &Shell::click_editor_hold},
            {ui::ids::kEditorGapPrefix, &Shell::click_editor_gap},
            {ui::ids::kEditorViewPrefix, &Shell::click_editor_view},
            {ui::ids::kEditorLanePrefix, &Shell::click_editor_lane},
            {ui::ids::kEditorMultiPrefix, &Shell::click_editor_multi},
            {ui::ids::kEditorNotePrefix, &Shell::click_editor_note},
            {ui::ids::kEditorRowPrefix, &Shell::click_editor_row},
            {ui::ids::kSetTabPrefix, &Shell::click_set_tab},
            {ui::ids::kPickRowPrefix, &Shell::click_pick_row},
            {ui::ids::kSetTargetDelPrefix, &Shell::click_set_target_del},
            {ui::ids::kKeyBindPrefix, &Shell::click_key_bind},
            {ui::ids::kHorizKeyPrefix, &Shell::click_horiz_key},
            {ui::ids::kHorizAddPrefix, &Shell::click_horiz_add},
            {ui::ids::kHorizDelPrefix, &Shell::click_horiz_del},
            {ui::ids::kBrickKeyPrefix, &Shell::click_brick_key},
            {ui::ids::kEditorXHeadPrefix, &Shell::click_editor_xhead},
            {ui::ids::kEditorXTailPrefix, &Shell::click_editor_xtail},
        };
        for (const PrefixEntry& e : kTable)
            if (starts_with(id, e.prefix)) return (this->*e.fn)(id);
        return false;
    }

    // 固定 ID：全局导航与曲库页
    bool on_click_library(const std::wstring& id) {
        if (id == ui::ids::kNavLibrary) {
            search_focus = false;
            pending_keys_detail = false;
            model.go(Page::Library);
        } else if (id == ui::ids::kNavEditor) {
            search_focus = false;
            pending_keys_detail = false;
            model.go(Page::Editor);
        } else if (id == ui::ids::kNavSettings) {
            search_focus = false;
            model.go(Page::Settings);
        } else if (id == ui::ids::kLibSearch) {
            focus_search_edit();
        } else if (id == ui::ids::kLibFavorite) {
            search_focus = false;
            const int idx = model.selected_chart();
            const ChartSummary* sm = model.selected_summary();
            if (!sm || idx < 0) {
                notify(L"没有选中的谱面");
            } else {
                const std::wstring title = sm->title;
                const bool was = sm->favorite;
                const bool now = model.toggle_favorite(idx);
                if (now != was)
                    notify(now ? L"已收藏「" + title + L"」" : L"已取消收藏「" + title + L"」");
                else
                    notify(L"收藏状态未变化");
            }
        } else if (id == ui::ids::kLibNew) {
            search_focus = false;
            if (model.new_chart())
                notify(L"新建谱面：按 1–7 或 A S D F J K L 录入音符，Ctrl+S 保存到 charts 目录");
            else
                notify(model.last_error().empty() ? L"新建谱面失败" : model.last_error());
        } else if (id == ui::ids::kLibImport) {
            open_import_dialog();
        } else if (id == ui::ids::kLibConvertMidi) {
            export_selected_chart(false);
        } else if (id == ui::ids::kLibConvertJson) {
            export_selected_chart(true);
        } else if (id == ui::ids::kLibDelete) {
            delete_selected_chart();
            invalidate();
        } else if (id == ui::ids::kLibPlay) {
            search_focus = false;
            launch_overlay();
        } else if (id == ui::ids::kLibEdit) {
            search_focus = false;
            const int idx = model.selected_chart();
            if (idx < 0 || !model.open_editor(idx))
                notify(model.last_error().empty() ? L"没有可编辑的谱面" : model.last_error());
        } else {
            return false;
        }
        return true;
    }

    // 固定 ID：编辑页
    bool on_click_editor(const std::wstring& id) {
        if (id == ui::ids::kEditorBack) {
            model.back_to_library();
        } else if (id == ui::ids::kEditorPreview) {
            toggle_preview();
        } else if (id == ui::ids::kEditorRecord) {
            rec_begin();
        } else if (id == ui::ids::kEditorFold) {
            if (!model.editor_loaded() || model.editor_chart().notes.empty()) {
                notify(L"请先打开有音符的谱面");
            } else {
                if (model.editor_is_folded()) {
                    model.fold_panel_keys = model.editor_fold_keys();
                    model.fold_panel_horiz = model.editor_fold_horizontal();
                }
                model.fold_panel_brick = model.editor_is_brick();
                model.fold_panel_visible = true;
            }
        } else if (id == ui::ids::kEditorFoldAction) {
            const auto op = model.editor_fold_op_state();
            const std::wstring msg = op.split ? model.editor_unmerge_selected(rows_visible())
                                              : model.editor_merge_selected(rows_visible());
            if (!msg.empty()) notify(msg);
        } else if (id == ui::ids::kEditorQuantize) {
            if (model.editor_is_folded()) {
                notify(L"折叠谱不提供量化；节奏对齐请到 7 键原谱编辑");
            } else if (model.editor_is_brick()) {
                notify(L"无轨接取谱不提供量化；节奏在转换时已由原 7 键谱确定");
            } else if (model.editor_chart().multi_tempo) {
                notify(L"多段变速谱的 BPM 只记录首段，不支持网格量化");
            } else if (!model.editor_loaded() || model.editor_chart().notes.empty()) {
                notify(L"还没有音符可量化");
            } else {
                model.quantize_grid = model.editor_chart().step;
                model.quantize_panel_visible = true;
            }
        } else if (id == ui::ids::kEditorMetaTitle) {
            // 标题是系统原生 EDIT 子控件：聚焦它即可开始编辑（WM_SETFOCUS → begin_title_edit）
            if (edit_title && IsWindowVisible(edit_title)) {
                if (!title_focused()) SetFocus(edit_title);
                invalidate();
            }
        } else if (id == ui::ids::kEditorMetaBpm) {
            const std::wstring msg = model.meta_input_begin(0);
            if (!msg.empty()) notify(msg);
        } else if (id == ui::ids::kEditorMetaStep) {
            const std::wstring msg = model.meta_input_begin(1);
            if (!msg.empty()) notify(msg);
        } else if (id == ui::ids::kEditorMetaDifficulty) {
            const std::wstring msg = model.meta_input_begin(3);
            if (!msg.empty()) notify(msg);
        } else if (id == ui::ids::kEditorMetaInstrumentRecorder ||
                   id == ui::ids::kEditorMetaInstrumentGuitar) {
            if (model.editor_loaded()) {
                if (model.preview_playing) stop_preview_audio();
                model.preview_pos = 0.0;
                const std::wstring msg = model.editor_set_instrument(
                    id == ui::ids::kEditorMetaInstrumentGuitar
                        ? xg::Instrument::Guitar
                        : xg::Instrument::Recorder);
                if (!msg.empty()) notify(msg);
            }
        } else if (id == ui::ids::kEditorZoomIn) {
            model.preview_zoom_in();
        } else if (id == ui::ids::kEditorZoomOut) {
            model.preview_zoom_out();
        } else if (id == ui::ids::kEditorZoomFit) {
            model.preview_zoom_fit();
        } else if (id == ui::ids::kEditorClear) {
            if (model.editor_is_folded()) {
                notify(L"折叠谱不能清空音符；请先「还原普通谱」或到 7 键原谱编辑");
            } else if (model.editor_is_brick()) {
                notify(L"无轨接取谱不能清空音符；请到原 7 键谱编辑后重新转换");
            } else if (model.recording) {
                notify(L"正在按键记录，请先按 Esc / F2 结束记录");
            } else {
                if (model.preview_playing) stop_preview_audio();
                model.preview_pos = 0.0;
                const std::wstring msg = model.editor_clear_all(rows_visible());
                if (!msg.empty()) notify(msg);
            }
        } else if (id == ui::ids::kEditorUndo) {
            if (model.preview_playing) stop_preview_audio();
            model.preview_pos = 0.0;
            const std::wstring msg = model.editor_undo(rows_visible());
            if (!msg.empty()) notify(msg);
        } else if (id == ui::ids::kEditorRedo) {
            if (model.preview_playing) stop_preview_audio();
            model.preview_pos = 0.0;
            const std::wstring msg = model.editor_redo(rows_visible());
            if (!msg.empty()) notify(msg);
        } else if (id == ui::ids::kEditorSave) {
            save_editor();
        } else {
            return false;
        }
        return true;
    }

    // 固定 ID：设置页与目标窗口 / 授权 / 改键
    bool on_click_settings(const std::wstring& id) {
        if (id == ui::ids::kSetPreviewToggle) {
            model.settings.show_track_preview = !model.settings.show_track_preview;
            commit(model.settings.show_track_preview ? L"显示轨道预览：开"
                                                     : L"显示轨道预览：关");
        } else if (id == ui::ids::kSetJudge0 || id == ui::ids::kSetJudge1) {
            model.settings.judge_mode = (id == ui::ids::kSetJudge1) ? 1 : 0;
            commit(model.settings.judge_mode ? L"判定难度：简单档 · 下次开始跟弹生效"
                                             : L"判定难度：普通档 · 下次开始跟弹生效");
        } else if (id == ui::ids::kSetSpeedMinus) {
            model.settings.note_speed = studio::clamp_note_speed(model.settings.note_speed - 1);
            commit(L"音符流速：" + ui::note_speed_text(model.settings.note_speed) +
                   L" · 下次开始跟弹生效");
        } else if (id == ui::ids::kSetSpeedPlus) {
            model.settings.note_speed = studio::clamp_note_speed(model.settings.note_speed + 1);
            commit(L"音符流速：" + ui::note_speed_text(model.settings.note_speed) +
                   L" · 下次开始跟弹生效");
        } else if (id == ui::ids::kSetSpeedValue) {
            if (!model.speed_edit_active) model.speed_input_begin();
            invalidate();
        } else if (id == ui::ids::kSetHudToggle) {
            model.settings.show_hud = !model.settings.show_hud;
            commit(model.settings.show_hud ? L"演奏 HUD：显示 · 下次开始跟弹生效"
                                           : L"演奏 HUD：隐藏 · 下次开始跟弹生效");
        } else if (id == ui::ids::kSetPanelToggle) {
            model.settings.show_panel = !model.settings.show_panel;
            commit(model.settings.show_panel ? L"轨道底板（黑底）：显示 · 下次开始跟弹生效"
                                             : L"轨道底板（黑底）：隐藏 · 下次开始跟弹生效");
        } else if (id == ui::ids::kSetVisualMinus) {
            model.settings.visual_offset_ms =
                std::max(-100, model.settings.visual_offset_ms - 5);
            commit(L"视觉偏移 " + ui::offset_text(model.settings.visual_offset_ms) + L" · 已保存");
        } else if (id == ui::ids::kSetVisualPlus) {
            model.settings.visual_offset_ms =
                std::min(100, model.settings.visual_offset_ms + 5);
            commit(L"视觉偏移 " + ui::offset_text(model.settings.visual_offset_ms) + L" · 已保存");
        } else if (id == ui::ids::kSetJudgeMinus) {
            model.settings.judge_offset_ms =
                std::max(-100, model.settings.judge_offset_ms - 5);
            commit(L"判定偏移 " + ui::offset_text(model.settings.judge_offset_ms) + L" · 已保存");
        } else if (id == ui::ids::kSetJudgePlus) {
            model.settings.judge_offset_ms =
                std::min(100, model.settings.judge_offset_ms + 5);
            commit(L"判定偏移 " + ui::offset_text(model.settings.judge_offset_ms) + L" · 已保存");
        } else if (id == ui::ids::kSetAuthOpen) {
            // 独立授权入口：与「自动弹奏」开关分开，未授权用户也能直接找到风险告知
            model.open_risk_dialog(GetTickCount64());
            invalidate();
        } else if (id == ui::ids::kSetAutoplayToggle) {
            if (model.settings.auto_play) {
                // 开启态：点一下先关闭功能（留痕保留，方便再次开启）
                model.settings.auto_play = false;
                commit(L"自动弹奏已关闭（授权留痕保留，可再次开启）");
            } else if (studio::consent_valid(model.settings.consent)) {
                model.settings.auto_play = true;
                commit(L"自动弹奏已开启 · 下次开始跟弹生效");
            } else {
                notify(L"请先点击上方「风险告知授权」完成阅读并授权，再开启自动弹奏");
            }
        } else if (id == ui::ids::kSetAutoplayRevoke) {
            revoke_auto_play();
        } else if (id == ui::ids::kPickCancel) {
            model.target_picker_visible = false;
            invalidate();
        } else if (id == ui::ids::kPickForeground) {
            studio::TargetEntry t;
            std::wstring why;
            if (tf::foreground_to_entry(&t, &why, hwnd)) add_target(t);
            else notify(L"拾取失败：" + why);
        } else if (id == ui::ids::kSetTargetAdd) {
            open_target_picker();
        } else if (id == ui::ids::kSetAutocalToggle) {
            model.settings.auto_calibrate = !model.settings.auto_calibrate;
            commit(model.settings.auto_calibrate
                       ? L"自动对齐：开 · 窗口尺寸变化时自动重测键帽"
                       : L"自动对齐：关 · 跟弹层按设计尺寸启动（下次开始跟弹生效）");
        } else if (id == ui::ids::kSetClickthroughToggle) {
            model.settings.click_through = !model.settings.click_through;
            commit(model.settings.click_through
                       ? L"演奏时点击穿透：开 · 下次开始跟弹生效"
                       : L"演奏时点击穿透：关 · 悬浮层会接收鼠标（下次开始跟弹生效）");
        } else if (id == ui::ids::kSetKeysCard) {
            // 改绑轨道键 = 截获按键输入（默认键位直接透传不拦截），须先完成风险告知授权
            if (!studio::consent_valid(model.settings.consent)) {                const std::wstring msg =
                    L"「游戏键位设置」内改 7 个轨道键属于截获按键输入：\n"
                    L"游戏内轨道键固定为 A S D F J K L，改绑后按自定义键时由本软件拦截，"
                    L"并向游戏发送该轨固定键（如轨道 1 改 Z → 按 Z 游戏收到 A）。\n"
                    L"默认键位不拦截，直接使用键盘原生输入。\n\n"
                    L"尚未完成风险告知授权：需先阅读风险告知并授权，才能进入详情更改游戏键位。\n\n"
                    L"是否前往「设置 → 玩法与判定」阅读风险告知并授权？";
                const int r = MessageBoxW(hwnd, msg.c_str(), L"更改游戏键位需要授权",
                                          MB_YESNO | MB_ICONWARNING);
                if (r == IDYES) {
                    pending_keys_detail = true;
                    model.settings_keys_detail = false;
                    model.settings_scroll = 0.0f;
                    capture_idx = -1;
                    search_focus = false;
                    model.settings_tab = SettingsTab::Gameplay;
                    model.go(Page::Settings);
                    invalidate();
                }
            } else {
                model.settings_keys_detail = true;
                model.settings_scroll = 0.0f;
                capture_idx = -1;
                model.toast.clear();
            }
        } else if (id == ui::ids::kSetKeysBack) {
            model.settings_keys_detail = false;
            model.settings_scroll = 0.0f;
            capture_idx = -1;
        } else if (id == ui::ids::kSetMoreKeysCard) {
            model.settings_more_keys_detail = true;
            model.settings_scroll = 0.0f;
            capture_idx = -1;
            model.toast.clear();
        } else if (id == ui::ids::kSetMoreKeysBack) {
            model.settings_more_keys_detail = false;
            model.settings_scroll = 0.0f;
            capture_idx = -1;
        } else if (id == ui::ids::kSetKeysReset) {
            model.reset_keys();
            capture_idx = -1;
            commit(L"键位已恢复默认（含 2K 键组：F D S A / J K L ;；1K 键组：F D S A J K L ;；"
                   L"无轨接取：左移 ← / 右移 → / 加速 Shift）");
        } else if (id == ui::ids::kSetRealign) {
            do_measure();
        } else if (id == ui::ids::kSetMeasureSave) {
            save_measure();
        } else if (id == ui::ids::kSetSponsorPage) {
            open_url(kUrlAfdian);
        } else if (id == ui::ids::kSetSponsorHome) {
            open_url(kUrlBilibili);
        } else if (id == ui::ids::kSetSponsorGithub) {
            open_url(kUrlHome);
        } else if (id == ui::ids::kSetOpenDir || id == ui::ids::kSetOpenIni || id == ui::ids::kSetOpenCharts) {
            std::wstring p = base_dir;
            if (id == ui::ids::kSetOpenIni) p = ini_path;
            else if (id == ui::ids::kSetOpenCharts) {
                p += L"\\charts";
                if (!path_exists(p)) CreateDirectoryW(p.c_str(), nullptr);
            }
            if (!path_exists(p)) notify(L"路径不存在：" + p);
            else if ((INT_PTR)ShellExecuteW(nullptr, L"open", p.c_str(), nullptr, nullptr,
                                            SW_SHOWNORMAL) <= 32)
                notify(L"打开失败：" + p);
        } else if (id == ui::ids::kSetOpenLog) {
            const std::wstring p = base_dir + L"\\app-run.log";
            if (!path_exists(p)) notify(L"日志尚未生成：app-run.log（开始一次跟弹后会出现）");
            else if ((INT_PTR)ShellExecuteW(nullptr, L"open", L"notepad.exe", p.c_str(), nullptr,
                                            SW_SHOWNORMAL) <= 32)
                notify(L"打开日志失败：" + p);
        } else if (id == ui::ids::kSetConvertMidi) {
            open_convert_dialog(false);
        } else if (id == ui::ids::kSetConvertJson) {
            open_convert_dialog(true);
        } else if (id == ui::ids::kSetReset) {
            model.reset_settings();
            manual_align = studio::ManualAlign{};        // [align] 手动对齐档案一并恢复
            model.align_profile = studio::ManualAlign{}; // 设置页展示同步清空
            capture_idx = -1;
            commit(L"已恢复默认设置、键位与手动对齐（含 settings.ini）");
        } else {
            return false;
        }
        return true;
    }

    void on_click(const std::wstring& id) {
        if (on_click_modal(id)) return;
        // 左下角版本状态卡 / 设置-高级「版本与状态」卡：功能一致——
        // 有新版本时点击跳转下载页；其余状态（已是最新 / 失败 / 未检查）点击只触发一次手动检查
        if (id == ui::ids::kSideUpdate || id == ui::ids::kSetUpdateCard) {
            if (model.update_state == UpdateState::Available) {
                open_url(kUrlReleases);
            } else {
                start_update_check(true);
            }
            return;
        }
        // 正在改键时点了别处：取消改键，再照常处理这次点击
        // （点另一条改键项 / 布谷快跑键块 / ＋ 添加 时由各自分支重新设定捕获目标）
        if (capture_idx >= 0 && !starts_with(id, ui::ids::kKeyBindPrefix) &&
            !starts_with(id, ui::ids::kHorizKeyPrefix) && !starts_with(id, ui::ids::kHorizAddPrefix) &&
            !starts_with(id, ui::ids::kBrickKeyPrefix))
            capture_idx = -1;
        // 按键记录中：再点记录按钮=结束；点别处先落盘这次录制，再照常分发
        if (model.recording) {
            rec_finish();
            if (id == ui::ids::kEditorRecord) return;
        }
        // 行内输入中：先提交旧值（空输入视为放弃），再执行点击
        if (model.editor_edit_active) {
            const std::wstring msg = model.editor_input_commit(rows_visible());
            if (!msg.empty()) notify(msg);
        }
        if (model.meta_edit_active) {
            const std::wstring msg = commit_meta_input();
            if (!msg.empty()) notify(msg);
        }
        if (model.speed_edit_active && id != ui::ids::kSetSpeedValue) commit_speed_edit();
        // 离开编辑页前先处理未保存修改（保存 / 放弃 / 取消）
        if (model.page == Page::Editor &&
            (id == ui::ids::kNavLibrary || id == ui::ids::kNavSettings || id == ui::ids::kEditorBack)) {
            if (!maybe_leave_editor()) return;
            if (model.preview_playing) stop_preview_audio();
        }
        if (on_click_prefix(id)) {
            invalidate();
            return;
        }
        if (!on_click_library(id) && !on_click_editor(id)) on_click_settings(id);
        invalidate();
    }

    // 改键捕获：把这次按下的键绑给 capture_idx 指向的动作（或键组槽位）
    void on_capture_key(int vk) {
        const int idx = capture_idx;
        capture_idx = -1;
        vk = normalize_key_vk(vk);
        if (vk == keys::kEsc) {
            notify(L"已取消改键");
            invalidate();
            return;
        }
        if (idx >= ui::kKeyCaptureBrickBase) {
            // 无轨接取三键（左移 / 右移 / 加速）
            const int b = idx - ui::kKeyCaptureBrickBase;
            if (b < 0 || b >= keys::BrickKeyCount) { invalidate(); return; }
            const int before = model.keys.brick_get(b);
            std::wstring err;
            if (!model.brick_bind_key(b, vk, &err)) {
                notify(err);
                invalidate();
                return;
            }
            const std::wstring nm = brick_binding_name(b);
            const std::wstring keyTxt = key_label(vk);
            if (before == vk) {
                notify(L"「" + nm + L"」保持 " + keyTxt);
                invalidate();
                return;
            }
            const std::wstring msg =
                L"「" + nm + L"」" + key_label(before) + L" → " + keyTxt +
                L" · 已保存，下次开始跟弹生效";
            if (save_settings()) notify(msg);
            else notify(L"已改键，但保存 settings.ini 失败（仅本次运行有效）");
            invalidate();
            return;
        }
        if (idx >= ui::kKeyCaptureHorizBase) {
            // 键组：slot == count 为追加新键，否则改绑该槽位
            const int flat = idx - ui::kKeyCaptureHorizBase;
            const int g = flat / keys::MaxGroupKeys;
            const int slot = flat % keys::MaxGroupKeys;
            if (g < 0 || g >= keys::GroupCount) { invalidate(); return; }
            const int n = model.keys.group_count(g);
            const bool appending = (slot >= n);
            const int before = appending ? 0 : model.keys.group_key(g, slot);
            std::wstring err;
            if (!model.group_bind_key(g, slot, vk, &err)) {
                notify(err);
                invalidate();
                return;
            }
            const std::wstring nm = group_binding_name(g);
            const std::wstring keyTxt = key_label(vk);
            if (!appending && before == vk) {
                notify(L"「" + nm + L"」保持 " + keyTxt);
                invalidate();
                return;
            }
            const std::wstring msg =
                appending ? L"「" + nm + L"」已添加按键 " + keyTxt + L" · 已保存，下次开始跟弹生效"
                          : L"「" + nm + L"」" + key_label(before) + L" → " + keyTxt +
                                L" · 已保存，下次开始跟弹生效";
            if (save_settings()) notify(msg);
            else notify(L"已改键，但保存 settings.ini 失败（仅本次运行有效）");
            invalidate();
            return;
        }
        const int before = model.keys.get(idx);
        std::wstring err;
        if (!model.bind_key(idx, vk, &err)) {
            notify(err);
            invalidate();
            return;
        }
        if (model.keys.get(idx) == before) {
            notify(L"「" + binding_name(idx) + L"」保持 " + key_label(vk));
            invalidate();
            return;
        }
        const std::wstring msg =
            L"「" + binding_name(idx) + L"」→ " + key_label(vk) + L" · 已保存，下次开始跟弹生效";
        if (save_settings()) notify(msg);
        else notify(L"已改键，但保存 settings.ini 失败（仅本次运行有效）");
        invalidate();
    }

    void on_tick() {
        const ULONGLONG now = GetTickCount64();
        bool dirty = false;
        if (model.recording) {
            rec_tick();
            dirty = true;   // 录制计时与按键状态实时刷新
        }
        if (!model.toast.empty() && toast_until && now >= toast_until) {
            model.toast.clear();
            toast_until = 0;
            dirty = true;
        }
        if (model.preview_playing && model.page == Page::Editor) {
            double dt = (double)(now - last_tick) / 1000.0;
            last_tick = now;
            if (dt > 0.25) dt = 0.25;
            const xg::Chart& ch = model.editor_chart();
            const double total_s =
                (double)(xg::effective_lead_us(ch) + ch.end_us()) / 1000000.0;
            if (!model.editor_loaded() || total_s <= 0.05) {
                preview_audio.stop();
                model.preview_playing = false;
            } else {
                model.preview_pos += dt / total_s;
                if (model.preview_pos >= 1.0) {
                    model.preview_pos = 1.0;
                    // 到结尾：采样引擎让最后的释放尾音自然播完（自行停下）；stop() 再释放设备
                    preview_audio.finish();
                    model.preview_playing = false;
                } else {
                    // 判定线固定在底部、谱面下落，无需跟随滚动
                }
            }
            dirty = true;
        } else if (preview_audio.playing()) {
            // 离开编辑页等未显式停声的兜底；编辑页内的自然尾音留给引擎播完
            if (model.page != Page::Editor) preview_audio.stop();
        } else if (!model.preview_playing) {
            preview_audio.stop();   // 幂等：音频已自然播完时释放设备（含 waveOut 句柄）
        }
        if (model.risk_dialog_visible) {
            // 3s 冷却倒计时：按秒推进刷新一次，让按钮从灰变红
            const int sec = (int)((now - model.risk_open_ms) / 1000);
            if (sec != risk_last_sec) { risk_last_sec = sec; dirty = true; }
            if (sec >= 3 && !risk_was_ready) { risk_was_ready = true; dirty = true; }
        } else {
            risk_last_sec = -1;
            risk_was_ready = false;
        }
        if (dirty || model.speed_edit_active) invalidate();   // 流速输入光标闪烁
    }
};

// 原生输入框子类化：系统负责光标 / 选区 / 鼠标拖动 / 剪贴板快捷键 / 右键菜单；
// 这里只补三件事：单行 EDIT 缺失的 Ctrl+A、Enter/Esc 的提交与取消、空框占位提示。
LRESULT CALLBACK field_edit_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    const bool is_title = (h == g_title_edit);
    Shell* sh = is_title ? g_title_edit_owner : g_search_edit_owner;
    WNDPROC orig = is_title ? g_title_edit_orig : g_search_edit_orig;
    if (!sh || !orig) return DefWindowProcW(h, msg, wp, lp);
    switch (msg) {
    case WM_SETFOCUS:
        if (is_title) {
            sh->begin_title_edit();
            sh->invalidate();
        } else {
            sh->search_focus = true;
            sh->invalidate();
        }
        break;
    case WM_KILLFOCUS: {
        const LRESULT r = CallWindowProcW(orig, h, msg, wp, lp);
        if (is_title) {
            if (sh->model.meta_edit_active && sh->model.meta_edit_field == 2)
                sh->commit_native_title();
        } else if (sh->search_focus) {
            sh->search_focus = false;
            sh->invalidate();
        }
        return r;
    }
    case WM_KEYDOWN: {
        if (wp == VK_RETURN) {
            if (is_title) sh->commit_native_title();
            SetFocus(sh->hwnd);   // 失焦同时触发标题提交 / 搜索框退出焦点态
            return 0;
        }
        if (wp == VK_ESCAPE) {
            if (is_title) sh->cancel_native_title();   // 内部已收回焦点
            else SetFocus(sh->hwnd);
            return 0;
        }
        if (wp == 'A' && (GetKeyState(VK_CONTROL) & 0x8000) != 0) {
            // 单行 EDIT 默认不响应 Ctrl+A，补发系统全选；其余编辑快捷键系统原生支持
            SendMessageW(h, EM_SETSEL, 0, -1);
            return 0;
        }
        break;
    }
    case WM_CHAR:
        // 避免 Enter/Esc 提示音与 Ctrl+A 产生的控制字符插入
        if (wp == VK_RETURN || wp == VK_ESCAPE || wp == 1) return 0;
        break;
    case WM_MOUSEWHEEL:
        // 滚轮交给主界面按原逻辑处理：先结束当前输入会话并把焦点还给主窗口
        if (is_title) {
            sh->commit_native_title();
            SetFocus(sh->hwnd);
        } else if (GetFocus() == h) {
            SetFocus(sh->hwnd);
        }
        SendMessageW(sh->hwnd, WM_MOUSEWHEEL, wp, lp);
        return 0;
    case WM_PAINT: {
        // 单行 EDIT 没有原生 placeholder：空框时自绘占位提示，其余情况走系统绘制
        if (GetWindowTextLengthW(h) == 0 && sh->field_font_title && sh->field_font_search) {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            RECT rc;
            GetClientRect(h, &rc);
            FillRect(dc, &rc, is_title ? sh->brush_title : sh->brush_search);
            wchar_t empty[4] = {};
            if (GetWindowTextW(h, empty, 4) == 0) {
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, RGB(139, 149, 167));
                HGDIOBJ old = SelectObject(dc, is_title ? sh->field_font_title
                                                        : sh->field_font_search);
                RECT tr = rc;
                tr.left += 2;
                DrawTextW(dc, is_title ? L"未命名" : L"搜索标题或拼音首字母…", -1, &tr,
                          DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                SelectObject(dc, old);
            }
            EndPaint(h, &ps);
            return 0;
        }
        break;
    }
    default:
        break;
    }
    return CallWindowProcW(orig, h, msg, wp, lp);
}

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    Shell* sh = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        sh = reinterpret_cast<Shell*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)sh);
        sh->hwnd = hwnd;
    } else {
        sh = reinterpret_cast<Shell*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!sh) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_CREATE:
        g_live_main_hwnd.store(hwnd, std::memory_order_release);
        SetTimer(hwnd, kTimerId, kTimerMs, nullptr);
        DragAcceptFiles(hwnd, TRUE);
        sh->create_field_edits();
        return 0;
    case WM_COMMAND: {
        const HWND ctl = reinterpret_cast<HWND>(lp);
        const int code = HIWORD(wp);
        if (ctl && sh->edit_search && ctl == sh->edit_search && code == EN_CHANGE &&
            !sh->syncing_edit) {
            const std::wstring text = sh->control_text(ctl);
            if (sh->model.search() != text) sh->model.set_search(text);
            sh->invalidate();
            return 0;
        }
        if (ctl && sh->edit_title && ctl == sh->edit_title && code == EN_CHANGE &&
            !sh->syncing_edit) {
            if (sh->model.meta_edit_active && sh->model.meta_edit_field == 2) {
                sh->model.meta_edit_buf = sh->control_text(ctl);
                sh->invalidate();
            }
            return 0;
        }
        break;
    }
    case WM_CTLCOLOREDIT: {
        const HDC dc = reinterpret_cast<HDC>(wp);
        const HWND ctl = reinterpret_cast<HWND>(lp);
        if (ctl && ctl == sh->edit_search && sh->brush_search) {
            SetTextColor(dc, RGB(31, 38, 51));
            SetBkColor(dc, RGB(255, 255, 255));
            return reinterpret_cast<LRESULT>(sh->brush_search);
        }
        if (ctl && ctl == sh->edit_title && sh->brush_title) {
            SetTextColor(dc, RGB(31, 38, 51));
            SetBkColor(dc, RGB(247, 249, 252));
            return reinterpret_cast<LRESULT>(sh->brush_title);
        }
        break;
    }
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
        mmi->ptMinTrackSize.x = 1080;
        mmi->ptMinTrackSize.y = 720;
        return 0;
    }
    case WM_SIZE:
        sh->model.settings_scroll = 0.0f;   // 尺寸变化后正文回到顶部，避免沿用旧滚动偏移
        sh->invalidate();
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        sh->paint(dc, rc.right - rc.left, rc.bottom - rc.top);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!sh->tracking_mouse) {
            TRACKMOUSEEVENT tme{};
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            TrackMouseEvent(&tme);
            sh->tracking_mouse = true;
        }
        if (sh->library_sb_drag) {
            sh->library_scroll_to_y(GET_Y_LPARAM(lp));
            return 0;
        }
        if (sh->editor_sb_drag) {
            sh->editor_scroll_to_y(GET_Y_LPARAM(lp));
            return 0;
        }
        if (sh->drag_mode == 4) {
            sh->preview_x_drag_to(GET_X_LPARAM(lp));
            return 0;
        }
        if (sh->drag_mode == 1) {
            sh->preview_seek_to_x(GET_X_LPARAM(lp));
            return 0;
        }
        if (sh->drag_mode == 3) {
            sh->split_apply(GET_Y_LPARAM(lp));
            return 0;
        }
        if (sh->risk_drag) {
            sh->risk_scroll_to_y(GET_Y_LPARAM(lp));
            return 0;
        }
        if (sh->settings_sb_drag) {
            sh->settings_scroll_to_y(GET_Y_LPARAM(lp));
            return 0;
        }
        const std::wstring id = sh->hit_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (id != sh->hover) {
            sh->hover = id;
            SetCursor(LoadCursorW(nullptr, sh->cursor_for_id(id)));
            sh->invalidate();
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        sh->tracking_mouse = false;
        if (sh->drag_mode == 0 && !sh->hover.empty()) {
            sh->hover.clear();
            sh->invalidate();
        }
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            SetCursor(LoadCursorW(nullptr, sh->cursor_for_id(sh->hover)));
            return TRUE;
        }
        break;
    case WM_LBUTTONDOWN: {
        SetFocus(hwnd);
        const int mx = GET_X_LPARAM(lp), my = GET_Y_LPARAM(lp);
        const std::wstring id = sh->hit_at(mx, my);
        if (id == ui::ids::kLibScroll) {
            sh->library_sb_drag = true;       // hit_at 已登记 library_sb_track_rect
            sh->library_scroll_to_y(my);
            SetCapture(hwnd);
            return 0;
        }
        if (id == ui::ids::kEditorScroll) {
            sh->editor_sb_drag = true;        // hit_at 已登记 editor_sb_track_rect
            sh->editor_scroll_to_y(my);
            SetCapture(hwnd);
            return 0;
        }
        if (id == ui::ids::kRiskScroll) {
            sh->risk_drag = true;             // hit_at 已登记 risk_track_rect
            sh->risk_scroll_to_y(my);
            SetCapture(hwnd);
            return 0;
        }
        if (id == ui::ids::kSetScroll) {
            sh->settings_sb_drag = true;      // hit_at 已登记 settings_track_rect
            sh->settings_scroll_to_y(my);
            SetCapture(hwnd);
            return 0;
        }
        if (id == ui::ids::kEditorSeek) {
            sh->preview_begin_seek(mx);
            SetCapture(hwnd);
            return 0;
        }
        // 轨道预览：按住已选中音符 → 开始横向拖动（无轨接取改 x / 普通谱改键位 / 折叠谱改显示轨；
        // 未换轨则松手按纯点击处理，不写谱面）
        if (starts_with(id, ui::ids::kEditorNotePrefix) &&
            sh->preview_x_drag_begin_at(id_number(id, ui::ids::kEditorNotePrefix), mx)) {
            SetCapture(hwnd);
            return 0;
        }
        if (id == ui::ids::kEditorTrack) return 0;   // 判定线固定，轨道区响应滚轮滚动谱面 / Ctrl+滚轮缩放
        if (id == ui::ids::kEditorSplit) {
            sh->split_begin(my);
            SetCapture(hwnd);
            return 0;
        }
        if (!id.empty()) {
            if (id != ui::ids::kLibSearch) sh->search_focus = false;
            sh->on_click(id);
        } else {
            if (sh->model.editor_edit_active) {
                const std::wstring commit_msg = sh->model.editor_input_commit(sh->rows_visible());
                if (!commit_msg.empty()) sh->notify(commit_msg);
            }
            if (sh->model.meta_edit_active) {
                const std::wstring commit_msg = sh->commit_meta_input();
                if (!commit_msg.empty()) sh->notify(commit_msg);
            }
            if (sh->model.speed_edit_active) sh->commit_speed_edit();
            if (sh->search_focus) {
                sh->search_focus = false;
                sh->invalidate();
            }
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (sh->library_sb_drag) {
            sh->library_sb_drag = false;
            ReleaseCapture();
            return 0;
        }
        if (sh->editor_sb_drag) {
            sh->editor_sb_drag = false;
            ReleaseCapture();
            return 0;
        }
        if (sh->risk_drag) {
            sh->risk_drag = false;
            ReleaseCapture();
            return 0;
        }
        if (sh->settings_sb_drag) {
            sh->settings_sb_drag = false;
            ReleaseCapture();
            return 0;
        }
        if (sh->drag_mode == 4) {
            sh->preview_x_drag_finish(true);
            ReleaseCapture();
            return 0;
        }
        if (sh->drag_mode != 0) {
            const bool seek = (sh->drag_mode == 1);
            sh->end_preview_drag(seek);
            ReleaseCapture();
            return 0;
        }
        return 0;
    case WM_CAPTURECHANGED:
        sh->library_sb_drag = false;
        sh->editor_sb_drag = false;
        sh->settings_sb_drag = false;
        sh->risk_drag = false;
        if (sh->drag_mode != 0) sh->end_preview_drag(false);
        return 0;
    case WM_DROPFILES:
        sh->on_drop_files(reinterpret_cast<HDROP>(wp));
        return 0;
    case WM_CHAR: {
        if (sh->model.welcome_visible) return 0;
        if (sh->model.import_report.visible || sh->model.quantize_panel_visible ||
            sh->model.fold_panel_visible || sh->model.target_picker_visible ||
            sh->model.risk_dialog_visible) return 0;
        // 设置页「音符流速」（软件输入，只收数字与最多一位小数）
        if (sh->model.speed_edit_active && sh->model.page == Page::Settings) {
            const wchar_t ch = (wchar_t)wp;
            if (ch == 8) sh->model.speed_input_backspace();
            else sh->model.speed_input_char(ch);
            sh->invalidate();
            return 0;
        }
        // BPM / 步进（软件输入，需要按数字过滤）：标题与搜索框已改用原生 EDIT，不会走到这里
        if (sh->model.meta_edit_active && sh->model.page == Page::Editor &&
            sh->model.meta_edit_field != 2) {
            const wchar_t ch = (wchar_t)wp;
            if (ch == 8) sh->model.meta_input_backspace();
            else sh->model.meta_input_char(ch);
            sh->invalidate();
            return 0;
        }
        if (sh->model.editor_edit_active) {
            const wchar_t ch = (wchar_t)wp;
            if (ch == 8) sh->model.editor_input_backspace();
            else sh->model.editor_input_digit(ch);
            sh->invalidate();
            return 0;
        }
        return 0;
    }
    case WM_KEYDOWN: {
        const int vk = (int)wp;
        if (sh->model.welcome_visible) {
            if (vk == VK_RETURN || vk == VK_SPACE || vk == VK_ESCAPE) sh->model.close_welcome();
            sh->invalidate();
            return 0;
        }
        if (sh->model.import_report.visible) {
            if (vk == VK_ESCAPE || vk == VK_RETURN) sh->dismiss_import_report();
            else if (vk == 'C' && sh->ctrl_down) sh->copy_import_report();
            return 0;
        }
        if (sh->model.quantize_panel_visible) {
            if (vk == VK_ESCAPE) sh->model.quantize_panel_visible = false;
            else if (vk == VK_RETURN) sh->apply_quantize();
            return 0;
        }
        if (sh->model.fold_panel_visible) {
            if (vk == VK_ESCAPE) sh->model.fold_panel_visible = false;
            return 0;
        }
        if (sh->model.target_picker_visible) {
            if (vk == VK_ESCAPE) {
                sh->model.target_picker_visible = false;
                sh->invalidate();
            }
            return 0;
        }
        if (sh->model.risk_dialog_visible) {
            if (vk == VK_ESCAPE) {
                sh->model.risk_dialog_visible = false;
                sh->pending_keys_detail = false;
            } else if (vk == VK_END || vk == VK_DOWN || vk == VK_NEXT) {
                sh->model.risk_scroll = sh->model.risk_scroll_max;  // End / ↓ / PgDn 到底
            } else if (vk == VK_HOME || vk == VK_PRIOR) {
                sh->model.risk_scroll = 0.0f;
            } else if (vk == VK_RETURN) {
                const unsigned long long now = GetTickCount64();
                if (now >= sh->model.risk_open_ms + 3000ULL && sh->model.risk_at_bottom()) {
                    sh->grant_consent();
                    sh->model.risk_dialog_visible = false;
                }
            }
            sh->invalidate();
            return 0;
        }
        if (sh->capture_idx >= 0) {
            sh->on_capture_key(vk);
            return 0;
        }
        // 设置页「音符流速」输入：Enter 提交，Esc 取消，方向键 / Home / End 移动光标，
        // Delete 删光标处字符，Ctrl+A 全选、Ctrl+C 复制（与 BPM / 步进一致）
        if (sh->model.speed_edit_active && sh->model.page == Page::Settings) {
            sh->handle_text_edit_key(vk, {
                [sh]() { sh->commit_speed_edit(); },
                [sh]() { sh->model.speed_input_cancel(); },
                [sh]() { sh->model.speed_input_caret_left(); },
                [sh]() { sh->model.speed_input_caret_right(); },
                [sh]() { sh->model.speed_input_caret_home(); },
                [sh]() { sh->model.speed_input_caret_end(); },
                [sh]() { sh->model.speed_input_delete(); },
                [sh]() { sh->model.speed_input_select_all(); },
                [sh]() { return sh->model.speed_input_selection(); },
            });
            sh->invalidate();
            return 0;
        }
        // 谱面信息卡 BPM / 步进（软件输入）：Enter 确认，Esc 取消，
        // 方向键 / Home / End 移动光标，Delete 删光标处字符，Ctrl+A 全选、Ctrl+C 复制
        if (sh->model.meta_edit_active && sh->model.page == Page::Editor &&
            sh->model.meta_edit_field != 2) {
            sh->handle_text_edit_key(vk, {
                [sh]() {
                    const std::wstring commit_msg = sh->commit_meta_input();
                    if (!commit_msg.empty()) sh->notify(commit_msg);
                },
                [sh]() { sh->model.meta_input_cancel(); },
                [sh]() { sh->model.meta_input_caret_left(); },
                [sh]() { sh->model.meta_input_caret_right(); },
                [sh]() { sh->model.meta_input_caret_home(); },
                [sh]() { sh->model.meta_input_caret_end(); },
                [sh]() { sh->model.meta_input_delete(); },
                [sh]() { sh->model.meta_input_select_all(); },
                [sh]() { return sh->model.meta_input_selection(); },
            });
            sh->invalidate();
            return 0;
        }
        // 事件表行内输入：数字交给 WM_CHAR；这里处理确认 / 取消与 +/− 微调
        if (sh->model.editor_edit_active) {
            const int rows = sh->rows_visible();
            if (vk == VK_RETURN) {
                const std::wstring commit_msg = sh->model.editor_input_commit(rows);
                if (!commit_msg.empty()) sh->notify(commit_msg);
            } else if (vk == VK_ESCAPE) {
                sh->model.editor_input_cancel();
            } else if (vk == VK_OEM_PLUS || vk == VK_ADD) {
                const std::wstring msg = sh->model.editor_adjust(1, rows);
                if (!msg.empty()) sh->notify(msg);
            } else if (vk == VK_OEM_MINUS || vk == VK_SUBTRACT) {
                const std::wstring msg = sh->model.editor_adjust(-1, rows);
                if (!msg.empty()) sh->notify(msg);
            }
            sh->invalidate();
            return 0;
        }
        if (wp == VK_CONTROL || wp == VK_LCONTROL || wp == VK_RCONTROL) {
            sh->ctrl_down = true;
            return 0;
        }
        if (wp == VK_SHIFT || wp == VK_LSHIFT || wp == VK_RSHIFT) {
            sh->shift_down = true;
            return 0;
        }
        if (sh->model.recording && sh->rec_key_down(vk)) return 0;
        if (vk == VK_ESCAPE) {
            if (sh->model.page == Page::Editor) {
                if (sh->maybe_leave_editor()) sh->model.back_to_library();
            }
            sh->invalidate();
            return 0;
        }
        if (sh->model.page == Page::Library) {
            if (vk == VK_UP) {
                sh->model.select_next(-1);
                sh->library_ensure_selected_visible();
            } else if (vk == VK_DOWN) {
                sh->model.select_next(1);
                sh->library_ensure_selected_visible();
            } else if (vk == VK_RETURN && sh->model.selected_chart() >= 0) {
                sh->model.open_editor(sh->model.selected_chart());
            } else if (vk == VK_DELETE) {
                // 选中谱面后按 Delete 等同点击「删除」：弹出同样的删除确认框
                sh->delete_selected_chart();
            } else {
                return 0;
            }
            sh->invalidate();
            return 0;
        }
        if (sh->model.page == Page::Editor) {
            if (!sh->model.editor_loaded()) return 0;
            const bool ctrl = sh->ctrl_down;
            const int rows = sh->rows_visible();
            // 改动谱面的按键先停预览与声音，避免声音继续按旧时间轴播放
            const bool mutating =
                (ctrl && (vk == 'Z' || vk == 'Y')) ||
                (!ctrl && (studio::editor_key_lane(vk) >= 0 ||
                           vk == VK_DELETE ||
                           ((vk == VK_OEM_PLUS || vk == VK_ADD || vk == VK_OEM_MINUS ||
                             vk == VK_SUBTRACT) && sh->model.editor_edit_active)));
            if (mutating) {
                if (sh->model.preview_playing) sh->stop_preview_audio();
                sh->model.preview_pos = 0.0;
            }
            std::wstring edit_msg;
            if (ctrl && vk == 'Z') {
                edit_msg = sh->model.editor_undo(rows);
            } else if (ctrl && vk == 'Y') {
                edit_msg = sh->model.editor_redo(rows);
            } else if (ctrl && vk == 'S') {
                sh->save_editor();
            } else if (!ctrl && studio::editor_key_lane(vk) >= 0) {
                // 数字 1–7、小键盘 1–7 与字母 A S D F J K L 都按对应轨道插入音符
                edit_msg = sh->model.editor_insert_lane(studio::editor_key_lane(vk), rows);
            } else if ((vk == VK_OEM_PLUS || vk == VK_ADD || vk == VK_OEM_MINUS ||
                        vk == VK_SUBTRACT) && sh->model.editor_edit_active) {
                // 仅明确点中数值格（输入框打开）时 +/− 才调整该格数值 1ms
                const int delta = (vk == VK_OEM_PLUS || vk == VK_ADD) ? 1 : -1;
                edit_msg = sh->model.editor_adjust(delta, rows);
            } else if (vk == VK_DELETE) {
                edit_msg = sh->model.editor_delete(rows);
            } else if (vk == VK_SPACE) {
                sh->toggle_preview();
            }
            if (!edit_msg.empty()) sh->notify(edit_msg);
            sh->invalidate();
            return 0;
        }
        return 0;
    }
    case WM_APP + 1:
        // 跟弹层退出：它在曲终可能已写入新评分（ratings.txt），重读后刷新曲库图标。
        sh->model.refresh_ratings();
        if (IsIconic(hwnd)) {
            ShowWindow(hwnd, SW_RESTORE);
            SetForegroundWindow(hwnd);
        }
        sh->invalidate();
        return 0;
    case WM_APP + 2: {
        // 后台版本检查结果：0 = 已是最新，1 = 发现新版本，2 = 检查失败
        const bool manual = sh->manual_update_check;
        sh->manual_update_check = false;
        if (wp == 1) sh->model.update_state = UpdateState::Available;
        else if (wp == 0) sh->model.update_state = UpdateState::Latest;
        else sh->model.update_state = UpdateState::Failed;
        if (manual) {
            if (wp == 1) sh->notify(L"发现新版本，点击版本卡前往下载");
            else if (wp == 0) sh->notify(L"当前已是最新版本");
            else sh->notify(L"检查更新失败，请检查网络后重试");
        }
        sh->invalidate();
        return 0;
    }
    case WM_TIMER:
        if (wp == kTimerId) sh->on_tick();
        return 0;
    case WM_MOUSEWHEEL: {
        if (sh->model.risk_dialog_visible) {
            const int d = GET_WHEEL_DELTA_WPARAM(wp);
            sh->model.risk_scroll -= (float)d * 0.6f;   // 向下滚(d<0) → scroll 增大
            if (sh->model.risk_scroll < 0.0f) sh->model.risk_scroll = 0.0f;
            if (sh->model.risk_scroll > sh->model.risk_scroll_max)
                sh->model.risk_scroll = sh->model.risk_scroll_max;
            sh->invalidate();
            return 0;
        }
        // 任何模态面板打开时，滚轮都不穿透到下层页面（风险告知自行滚动，其余忽略）
        if (sh->model.welcome_visible || sh->model.import_report.visible ||
            sh->model.quantize_panel_visible || sh->model.fold_panel_visible ||
            sh->model.target_picker_visible) return 0;
        // 曲库页：滚轮在谱面列表上滚动（每格 2 行），其它区域忽略
        if (sh->model.page == Page::Library) {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &pt);
            const std::wstring id = sh->hit_at(pt.x, pt.y);
            if (id == ui::ids::kLibList || id == ui::ids::kLibScroll || starts_with(id, ui::ids::kChartPrefix)) {
                const int d = GET_WHEEL_DELTA_WPARAM(wp);
                if (d != 0) sh->library_scroll_by(-((double)d / 120.0) * 2.0 * 70.0);
                return 0;
            }
            break;
        }
        if (sh->model.page == Page::Editor) {
            if (sh->model.editor_edit_active) {
                const std::wstring commit_msg = sh->model.editor_input_commit(sh->rows_visible());
                if (!commit_msg.empty()) sh->notify(commit_msg);
            }
            if (sh->model.meta_edit_active) {
                const std::wstring commit_msg = sh->commit_meta_input();
                if (!commit_msg.empty()) sh->notify(commit_msg);
            }
            const int d = GET_WHEEL_DELTA_WPARAM(wp);
            if (d == 0) return 0;
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &pt);
            const std::wstring hover_id = sh->hit_at(pt.x, pt.y);
            const bool ctrlWheel = sh->ctrl_down || (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool onPreview = hover_id == ui::ids::kEditorTrack || hover_id == ui::ids::kEditorSeek ||
                                   starts_with(hover_id, ui::ids::kEditorNotePrefix) ||
                                   starts_with(hover_id, ui::ids::kEditorZoomPrefix);
            // Ctrl+滚轮：缩放轨道预览（判定线上方可视窗口）
            if (ctrlWheel) {
                if (d > 0) sh->model.preview_zoom_in();
                else sh->model.preview_zoom_out();
                sh->invalidate();
                return 0;
            }
            // 普通滚轮：预览区上下滚动谱面（与左侧事件表滚轮翻行一致），其它区域滚事件表
            if (onPreview) {
                if (sh->model.editor_loaded() && !sh->model.editor_chart().notes.empty()) {
                    sh->pause_preview_for_seek();   // 滚动定位时暂停，避免画面与声音时间轴脱节
                    const double notches = (double)d / 120.0;
                    sh->model.preview_scroll_win(-notches * 0.08);
                }
                sh->invalidate();
                return 0;
            }
            sh->model.editor_scroll_by(d > 0 ? -3 : 3, sh->rows_visible());
            sh->invalidate();
            return 0;
        }
        // 设置页：鼠标滚轮纵向滚动正文（小窗口下内容超出卡片时可查看全部设置）
        if (sh->model.page == Page::Settings) {
            const int d = GET_WHEEL_DELTA_WPARAM(wp);
            if (d != 0) sh->settings_scroll_by(-((float)d / 120.0f) * 84.0f);
            return 0;
        }
        break;
    }
    case WM_KILLFOCUS:
        if (sh->model.recording) sh->rec_finish();   // 失焦时把按住的音收尾，不留悬空按键
        sh->ctrl_down = false;
        sh->shift_down = false;
        break;
    case WM_KEYUP: {
        if (sh->model.recording) sh->rec_key_up((int)wp);
        if (wp == VK_CONTROL || wp == VK_LCONTROL || wp == VK_RCONTROL) sh->ctrl_down = false;
        if (wp == VK_SHIFT || wp == VK_LSHIFT || wp == VK_RSHIFT) sh->shift_down = false;
        return 0;
    }
    case WM_CLOSE:
        if (!sh->maybe_leave_editor()) return 0;
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        g_live_main_hwnd.store(nullptr, std::memory_order_release);
        KillTimer(hwnd, kTimerId);
        sh->preview_audio.stop();
        sh->destroy_field_edits();
        sh->release_surface();
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

std::unique_ptr<FontFamily> pick_font_family() {
    static const wchar_t* names[] = {
        L"Microsoft YaHei UI", L"Microsoft YaHei", L"Segoe UI", L"SimSun",
    };
    for (const wchar_t* n : names) {
        auto* f = new FontFamily(n);
        if (f->GetLastStatus() == Ok && f->IsAvailable()) return std::unique_ptr<FontFamily>(f);
        delete f;
    }
    return std::unique_ptr<FontFamily>(new FontFamily(L"Microsoft Sans Serif"));
}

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

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    sh.release_surface();
    delete sh.family;
    return (int)msg.wParam;
}

} // namespace studio

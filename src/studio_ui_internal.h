// studio_ui_internal.h —— Studio 主界面内部契约（配色 / 绘制工具 / 页面入口）
//
// 分层：
//   studio_shell.cpp   Win32 窗口、消息循环、输入命中、toast/预览计时
//   studio_render.cpp  GDI+ 绘制原语与通用控件（按钮、开关、分段、图标）
//   studio_pages.cpp   外壳导航 + 谱面选择 / 谱面编辑 / 设置 三页布局
// 页面只通过 Ctx 读模型、通过 hits 注册可点击区域，不直接碰窗口消息。
// 事件 id 统一见 ui_ids.h（页面注册与外壳分发共用同一组常量，避免拼写漂移）。
#pragma once

#include <windows.h>
#include <objidl.h>
#include <propidl.h>
#include <gdiplus.h>

#include <string>
#include <vector>

#include "studio_model.h"
#include "ui_ids.h"

namespace studio {
namespace ui {

using Gdiplus::Color;
using Gdiplus::RectF;

inline Color rgb(int r, int g, int b, int a = 255) {
    return Color((unsigned char)a, (unsigned char)r, (unsigned char)g, (unsigned char)b);
}

// ---------------------------------------------------------------- 配色
namespace pal {
inline const Color mainBg      = rgb(244, 246, 250);
inline const Color card        = rgb(255, 255, 255);
inline const Color border      = rgb(228, 232, 240);
inline const Color borderStrong= rgb(211, 218, 229);
inline const Color ink         = rgb(31, 38, 51);
inline const Color inkSecond   = rgb(90, 101, 120);
inline const Color inkDim      = rgb(139, 149, 167);
inline const Color accent      = rgb(61, 111, 232);
inline const Color accentHover = rgb(47, 95, 214);
inline const Color accentSoft  = rgb(235, 241, 255);
inline const Color accentSoftB = rgb(199, 216, 255);
inline const Color accentText  = rgb(47, 92, 205);
inline const Color success     = rgb(47, 163, 107);
inline const Color successSoft = rgb(232, 246, 238);
inline const Color warning     = rgb(205, 128, 33);
inline const Color warningSoft = rgb(255, 244, 227);
inline const Color danger      = rgb(211, 76, 72);
inline const Color dangerSoft  = rgb(255, 241, 240);
inline const Color sidebarBg   = rgb(27, 34, 50);
inline const Color sidebarItem = rgb(37, 47, 68);
inline const Color sidebarAct  = rgb(45, 62, 94);
inline const Color sidebarHov  = rgb(33, 42, 61);
inline const Color sidebarText = rgb(168, 179, 198);
inline const Color sidebarDim  = rgb(111, 125, 149);
inline const Color sidebarIconAct = rgb(127, 166, 255);
inline const Color softBg      = rgb(246, 248, 252);
inline const Color softHover   = rgb(238, 242, 248);
inline const Color fieldBg     = rgb(247, 249, 252);
inline const Color toggleOff   = rgb(206, 213, 224);
inline const Color segBg       = rgb(238, 241, 247);
inline const Color segHover    = rgb(228, 233, 243);
inline const Color tableHead   = rgb(247, 249, 252);
inline const Color rowHover    = rgb(246, 248, 252);
inline const Color white       = rgb(255, 255, 255);

// 7 轨配色（与编谱器一致）
inline const Color lane[7] = {
    rgb(76, 125, 240), rgb(52, 178, 123), rgb(232, 163, 61), rgb(226, 96, 79),
    rgb(142, 107, 224), rgb(47, 168, 199), rgb(210, 84, 140),
};
} // namespace pal

// ---------------------------------------------------------------- 命中区
struct Hit {
    std::wstring id;
    RectF rect;
};

// 改键捕获目标编码：0..keys::Count-1 = 普通绑定项；>= kKeyCaptureHorizBase 为键组
// （0/1 = 2K F/J 轨，2 = 1K），offset = kKeyCaptureHorizBase + group * keys::MaxGroupKeys + slot
// （slot == count 表示追加新键）。
constexpr int kKeyCaptureHorizBase = 64;
// 布谷接盘三键捕获编码：kKeyCaptureBrickBase + which（keys::BrickLeft/Right/Boost）
constexpr int kKeyCaptureBrickBase = 128;
// 布谷传说三键捕获编码：kKeyCaptureStageBase + which（keys::StageLeft/Up/Right）
constexpr int kKeyCaptureStageBase = 160;
// 布谷御环四键捕获编码：kKeyCaptureDefenseBase + which（keys::DefenseUp/Down/Left/Right）
constexpr int kKeyCaptureDefenseBase = 192;

struct Ctx {
    Gdiplus::Graphics& g;
    Gdiplus::FontFamily& family;
    StudioModel& m;
    int W = 0;
    int H = 0;
    std::wstring hover;
    bool search_focus = false;
    std::vector<Hit>& hits;
    double now_ms = 0.0;
    int capturing = -1;     // >=0：正在等待新按键的绑定项（按键绑定页显示"按下新按键…"）
    // 标题 / 搜索框使用系统原生 EDIT 子控件：页面只登记内框矩形，外壳负责放置、
    // 显示隐藏、字体配色与文字同步；点击定位光标 / 拖动框选 / 系统快捷键全由子控件处理。
    bool  has_search_edit = false;
    RectF search_edit_rect{};
    bool  has_title_edit = false;
    RectF title_edit_rect{};
};

// ---------------------------------------------------------------- 布局常量
constexpr int kSidebarW  = 228;
constexpr int kHeaderTop = 26;
constexpr int kContentTop = 98;
constexpr int kContentSide = 30;
constexpr int kContentBottom = 24;

inline RectF content_rect(int W, int H) {
    const float x = (float)(kSidebarW + kContentSide);
    return RectF(x, (float)kContentTop, (float)W - x - (float)kContentSide,
                 (float)H - (float)kContentTop - (float)kContentBottom);
}

inline bool hovered(const Ctx& c, const std::wstring& id) { return c.hover == id; }

// 编辑页右侧栏：轨道预览卡与谱面信息卡之间的最小高度 / 间距（页面绘制与
// 外壳拖动分隔条共用同一套约束，避免两边算出的比例不一致）。
constexpr float kEditorMinPrevH = 150.0f;
constexpr float kEditorMinInfoH = 170.0f;
constexpr float kEditorRightGap = 12.0f;
// 编辑页底部留白：仅底部一行 MIDI 导入建议小字（其余空间归还事件表 / 预览 / 信息卡）
constexpr float kEditorFooterH = 20.0f;

// 编辑页事件表可见行数（与 studio_pages.cpp 的 draw_editor 布局一致：
// 内容区高度 − 工具栏 62 − 底部提示区 kEditorFooterH − 卡片标题/表头/边距 100，
// 每行 32px；折叠谱不再预留底部操作区，事件表与普通谱同高）。
// 外壳处理 ↑↓ / 插入 / 删除 / 滚轮时用它做滚动与选中行可见性。
inline int editor_rows_visible(int client_h) {
    const float aH = (float)client_h - (float)kContentTop - (float)kContentBottom;
    const float workH = aH - 62.0f - kEditorFooterH;
    const int rows = (int)((workH - 100.0f) / 32.0f);
    return rows < 1 ? 1 : rows;
}

// ---------------------------------------------------------------- 绘制原语
void round_fill(Gdiplus::Graphics& g, const RectF& r, float rad, const Color& c);
void round_stroke(Gdiplus::Graphics& g, const RectF& r, float rad, const Color& c, float w = 1.0f);
void fill_circle(Gdiplus::Graphics& g, float cx, float cy, float r, const Color& c);
void gray_mix(Gdiplus::Graphics& g, const RectF& r, float rad,
              const Color& top, const Color& bottom);   // 垂直渐变（仅用于装饰块）

// 释放字体缓存（须在字体族销毁 / GDI+ 关闭之前调用）。
void clear_font_cache();

void draw_text(Gdiplus::Graphics& g, Gdiplus::FontFamily& fam, const std::wstring& s,
               const RectF& r, float px, int weight, const Color& c,
               int align = 0, bool ellipsis = false);    // align: 0 左 1 中 2 右
float text_w(Gdiplus::Graphics& g, Gdiplus::FontFamily& fam, const std::wstring& s,
             float px, int weight = 400);

void draw_pill(Gdiplus::Graphics& g, Gdiplus::FontFamily& fam, const RectF& r,
               const std::wstring& s, const Color& bg, const Color& fg,
               float px = 11.5f, int weight = 600);
float pill_w(Gdiplus::Graphics& g, Gdiplus::FontFamily& fam, const std::wstring& s,
             float px = 11.5f, int weight = 600);

// ---------------------------------------------------------------- 控件
struct ButtonStyle {
    Color bg;
    Color hover_bg;
    Color border;
    Color text;
    bool  has_border = false;
};

ButtonStyle style_primary();
ButtonStyle style_secondary();
ButtonStyle style_ghost();
ButtonStyle style_danger();
ButtonStyle style_soft();

void button(Ctx& c, const std::wstring& id, const RectF& r, const std::wstring& label,
            const ButtonStyle& st, float px = 13.0f, float radius = 10.0f);
void seg_button(Ctx& c, const std::wstring& id, const RectF& r, const std::wstring& label,
                bool selected, float px = 12.5f);
void toggle_switch(Ctx& c, const std::wstring& id, float x, float y, bool on);
void stepper(Ctx& c, const std::wstring& id_minus, const std::wstring& id_plus,
             const RectF& r, const std::wstring& value);

enum class Icon { Library, Editor, Settings, Play, Pause, Plus, Search, Back, Music, ChevronRight,
                  Import, Warning, Check, Close, Dot };
void draw_icon(Gdiplus::Graphics& g, Icon ic, const RectF& r, const Color& c, float sw = 1.7f);

// ---------------------------------------------------------------- 页面
// 偏移量的统一显示格式（"0 ms" / "+25 ms" / "-10 ms"）
std::wstring offset_text(int ms);

// 音符流速的统一显示格式（十分之一秒 → "2.4 秒"）
std::wstring note_speed_text(int tenths);

void draw_shell(Ctx& c);
void draw_library(Ctx& c, const RectF& area);
void draw_editor(Ctx& c, const RectF& area);
void draw_settings(Ctx& c, const RectF& area);

// 风险告知弹窗绘制前由外壳调用：按当前字号/卡片宽度折行，更新滚动上限并夹紧
// 当前滚动量，使 draw_risk_dialog 保持只读（不修改模型状态）。
void sync_risk_scroll(Ctx& c);

} // namespace ui
} // namespace studio

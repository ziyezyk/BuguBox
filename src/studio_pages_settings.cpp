// studio_pages_settings.cpp —— 设置页绘制（玩法 / 目标窗口 / 高级 / 赞助鸣谢 / 按键绑定）
// 由 studio_pages_common.h 提供共享绘制工具；页面入口声明见 studio_ui_internal.h。
#include "studio_pages_common.h"
#include "key_fold.h"
#include "score.h"
#include "auto_play_notice.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <functional>
#include <unordered_map>

using namespace Gdiplus;

namespace studio {
namespace ui {

// ---------------------------------------------------------------- 设置
void setting_row(Ctx& c, float ix, float iw, float y, float h,
                 const std::wstring& title, const std::wstring& sub,
                 float reserve, bool warn = false) {
    const float twLimit = iw - reserve - 24.0f;
    const float realTw = std::min(text_w(c.g, c.family, title, 13.5f, 600), twLimit);
    draw_text(c.g, c.family, title, RectF(ix, y + 8.0f, twLimit + 4.0f, 22.0f), 13.5f, 600,
              pal::ink, 0, true);
    if (warn) {
        const float pw = pill_w(c.g, c.family, L"高风险", 10.0f, 600);
        draw_pill(c.g, c.family, RectF(ix + realTw + 8.0f, y + 11.0f, pw, 18.0f), L"高风险",
                  pal::warningSoft, pal::warning, 10.0f, 600);
    }
    draw_text(c.g, c.family, sub, RectF(ix, y + 31.0f, iw - reserve - 8.0f, 18.0f), 11.5f, 400,
              pal::inkDim, 0, true);
    divider(c, ix, ix + iw, y + h - 1.0f);
}

// 设置-高级「版本与状态」卡：整卡可点击（登记 kSetUpdateCard）。
// 有新版时整卡跳转下载页；其余状态点击由外壳触发一次后台检查。
void draw_about_box(Ctx& c, float ix, float y, float iw, const std::wstring& heading,
                    const std::wstring& status, const Color& status_col, int status_weight,
                    const std::wstring& line1, const std::wstring& line2, const std::wstring& line3) {
    const RectF r(ix, y, iw, 122.0f);
    const bool hov = hovered(c, ids::kSetUpdateCard);
    round_fill(c.g, r, 12.0f, hov ? pal::accentSoft : pal::softBg);
    round_stroke(c.g, r, 12.0f, hov ? pal::accent : pal::border, 1.0f);
    draw_text(c.g, c.family, heading, RectF(ix + 16.0f, y + 10.0f, iw - 32.0f, 20.0f),
              12.0f, 600, pal::ink, 0);
    draw_text(c.g, c.family, status, RectF(ix + 16.0f, y + 32.0f, iw - 32.0f, 20.0f),
              11.5f, status_weight, status_col, 0, true);
    draw_text(c.g, c.family, line1, RectF(ix + 16.0f, y + 56.0f, iw - 32.0f, 18.0f),
              11.5f, 400, pal::inkSecond, 0, true);
    draw_text(c.g, c.family, line2, RectF(ix + 16.0f, y + 76.0f, iw - 32.0f, 18.0f),
              11.5f, 400, pal::inkSecond, 0, true);
    draw_text(c.g, c.family, line3, RectF(ix + 16.0f, y + 96.0f, iw - 32.0f, 18.0f),
              11.5f, 400, pal::inkDim, 0, true);
    c.hits.push_back({ids::kSetUpdateCard, r});
}

float draw_settings_gameplay(Ctx& c, float ix, float iw, float y) {
    Graphics& g = c.g;
    const SettingsState& s = c.m.settings;
    setting_row(c, ix, iw, y, 70.0f, L"判定难度",
                L"两档只改容差，档位语义与计分权重一致，ACC 可直接对比。", 190.0f);
    segmented2(c, ids::kSetJudge0, ids::kSetJudge1, RectF(ix + iw - 156.0f, y + 16.0f, 156.0f, 34.0f),
               L"普通", L"简单", s.judge_mode, 12.0f);
    y += 70.0f;

    const std::wstring winText = (s.judge_mode == 0)
        ? L"普通档　PERFECT ±45ms　·　GREAT ±85ms　·　GOOD ±135ms　·　长按余量 min(200ms, 40%)"
        : L"简单档　PERFECT ±90ms　·　GREAT ±160ms　·　GOOD ±240ms　·　长按余量 min(300ms, 55%)";
    round_fill(c.g, RectF(ix, y, iw, 44.0f), 10.0f, pal::accentSoft);
    draw_text(c.g, c.family, winText, RectF(ix + 16.0f, y, iw - 32.0f, 44.0f), 11.5f, 500,
              pal::accentText, 0, true);
    y += 44.0f + 12.0f;

    setting_row(c, ix, iw, y, 70.0f, L"无轨玩法切换",
                L"切换布谷接盘和布谷御环的游玩方式。", 190.0f);
    segmented2(c, ids::kSetBrickKbd, ids::kSetBrickMouse,
               RectF(ix + iw - 156.0f, y + 16.0f, 156.0f, 34.0f),
               L"键盘", L"鼠标", (s.brick_mouse || s.defense_mouse) ? 1 : 0, 12.0f);
    y += 70.0f;

    setting_row(c, ix, iw, y, 56.0f, L"音符流速",
                L"0.1–5.0 秒（精确到 0.1 秒）：数值越大下落越慢、间距越大；点数值可直接输入，± 每次 0.1 秒。", 190.0f);
    {
        // 自绘步进器：中间数值区可点击直接输入（只收最多一位小数，见 speed_input_*）
        const RectF sr(ix + iw - 170.0f, y + 11.0f, 170.0f, 34.0f);
        const bool editing = c.m.speed_edit.active;
        const bool hovVal = hovered(c, ids::kSetSpeedValue);
        round_fill(g, sr, 9.0f, pal::white);
        round_stroke(g, sr, 9.0f, editing ? pal::accent : (hovVal ? pal::accent : pal::border),
                     editing ? 1.5f : (hovVal ? 1.2f : 1.0f));
        const float bw = 32.0f;
        const RectF lm(sr.X, sr.Y + 2.0f, bw, sr.Height - 4.0f);
        const RectF rm(sr.X + sr.Width - bw, sr.Y + 2.0f, bw, sr.Height - 4.0f);
        if (hovered(c, ids::kSetSpeedMinus)) round_fill(g, lm, 7.0f, pal::softHover);
        if (hovered(c, ids::kSetSpeedPlus)) round_fill(g, rm, 7.0f, pal::softHover);
        draw_text(g, c.family, L"-", lm, 15.0f, 600, pal::inkSecond, 1, false);
        draw_text(g, c.family, L"+", rm, 15.0f, 600, pal::inkSecond, 1, false);
        const RectF sv(sr.X + bw, sr.Y, sr.Width - bw * 2.0f, sr.Height);
        if (editing) {
            const std::wstring& buf = c.m.speed_edit.buf;
            const float tx = sv.X + 10.0f;
            int sel_lo = 0, sel_hi = 0;
            if (c.m.speed_edit.sel_range(&sel_lo, &sel_hi)) {
                const float x0 = tx + text_w(g, c.family, buf.substr(0, (size_t)sel_lo), 12.5f, 600);
                const float x1 = tx + text_w(g, c.family, buf.substr(0, (size_t)sel_hi), 12.5f, 600);
                SolidBrush sb(rgb(61, 111, 232, 70));
                g.FillRectangle(&sb, RectF(x0, sv.Y + 5.0f, std::max(1.0f, x1 - x0),
                                           sv.Height - 10.0f));
            }
            draw_text(g, c.family, buf, RectF(tx, sv.Y, sv.Width - 14.0f, sv.Height),
                      12.5f, 600, pal::ink, 0, true);
            if ((int)(c.now_ms / 530.0) % 2 == 0) {
                const int caret = std::max(0, std::min((int)buf.size(), c.m.speed_edit.caret));
                float cx = tx + text_w(g, c.family, buf.substr(0, (size_t)caret), 12.5f, 600) + 1.0f;
                cx = std::max(tx, std::min(cx, sv.GetRight() - 4.0f));
                Pen pen(pal::accent, 1.4f);
                g.DrawLine(&pen, cx, sv.Y + 7.0f, cx, sv.GetBottom() - 7.0f);
            }
        } else {
            draw_text(g, c.family, note_speed_text(s.note_speed), sv, 12.5f, 600,
                      hovVal ? pal::accentText : pal::ink, 1, false);
        }
        c.hits.push_back({ids::kSetSpeedMinus, lm});
        c.hits.push_back({ids::kSetSpeedPlus, rm});
        c.hits.push_back({ids::kSetSpeedValue, sv});
    }
    y += 56.0f;

    setting_row(c, ix, iw, y, 56.0f, L"视觉偏移",
                L"只改变音符落点（t_draw），不影响判定时刻。", 170.0f);
    stepper(c, ids::kSetVisualMinus, ids::kSetVisualPlus,
            RectF(ix + iw - 142.0f, y + 11.0f, 142.0f, 34.0f), offset_text(s.visual_offset_ms));
    y += 56.0f;

    setting_row(c, ix, iw, y, 56.0f, L"判定偏移",
                L"只改变按键判定时刻（Δ 与档位），不影响音符落点。", 170.0f);
    stepper(c, ids::kSetJudgeMinus, ids::kSetJudgePlus,
            RectF(ix + iw - 142.0f, y + 11.0f, 142.0f, 34.0f), offset_text(s.judge_offset_ms));
    y += 56.0f;

    // 多键折叠已改为在「谱面编辑」里一次性转换为折叠谱，不再有全局运行时键数设置。

    const bool ackValid = studio::consent_valid(s.consent);

    // 授权与自动弹奏分成两个独立入口：折叠谱按键映射和自动弹奏都需要授权，
    // 玩家不必先打开「自动弹奏」开关才能找到风险告知入口。
    std::wstring authSub;
    if (ackValid) {
        authSub = L"已授权（" + s.consent.date + L" · v" + s.consent.version +
                  L"）；折叠谱、自定义键位与自动弹奏均已解锁。";
    } else if (s.consent.granted) {
        authSub = L"授权已失效（版本或告知文案已更新），需重新阅读告知并授权。";
    } else {
        authSub = L"自动弹奏、折叠谱或改键位前必须授权；未授权时折叠键与自定义键不拦截转发。";
    }
    setting_row(c, ix, iw, y, 56.0f, L"风险告知授权", authSub, 150.0f);
    if (ackValid) {
        const float pw = pill_w(c.g, c.family, L"已授权", 11.0f, 600) + 12.0f;
        draw_pill(c.g, c.family, RectF(ix + iw - pw, y + 14.0f, pw, 26.0f), L"已授权",
                  pal::successSoft, pal::success, 11.0f, 600);
    } else {
        button(c, ids::kSetAuthOpen, RectF(ix + iw - 132.0f, y + 11.0f, 132.0f, 34.0f),
               s.consent.granted ? L"重新授权" : L"阅读并授权", style_primary(), 12.0f, 8.0f);
    }
    y += 56.0f;

    // 授权留痕行：有效授权或仍有旧开关时显示日期/版本/文案哈希与「撤销授权」
    if (s.consent.granted || s.auto_play) {
        std::wstring ack = L"留痕：" + (s.consent.date.empty() ? L"—" : s.consent.date) +
                           L" · " + (s.consent.version.empty() ? L"—" : s.consent.version) +
                           L" · " + (s.consent.doc_hash.empty() ? L"—" : s.consent.doc_hash) +
                           (!ackValid ? L"  （已失效）" : L"");
        draw_text(c.g, c.family, ack, RectF(ix, y, iw - 116.0f, 30.0f), 10.5f, 400,
                  ackValid ? pal::inkDim : pal::warning, 0, true);
        button(c, ids::kSetAutoplayRevoke, RectF(ix + iw - 108.0f, y, 108.0f, 30.0f),
               L"撤销授权", style_ghost(), 11.0f, 7.0f);
        y += 36.0f;
    }

    std::wstring apSub;
    if (!ackValid) {
        apSub = s.auto_play ? L"授权已失效，当前不会注入按键；请先完成上方「风险告知授权」。"
                            : L"需先完成上方「风险告知授权」后才能开启。";
    } else {
        apSub = L"按谱面自动注入按键；开启后下次跟弹生效。";
    }
    setting_row(c, ix, iw, y, 56.0f, L"自动弹奏", apSub, 80.0f, true);
    toggle_switch(c, ids::kSetAutoplayToggle, ix + iw - 42.0f, y + 16.0f, s.auto_play);
    y += 56.0f;

    draw_text(c.g, c.family,
              L"改动即时写入 settings.ini，下次「开始跟弹」生效；演奏中只响应「按键绑定」里绑定的按键。",
              RectF(ix, y, iw, 18.0f), 11.0f, 400, pal::inkDim, 0, true);
    return y + 18.0f;
}

void draw_archive_row(Ctx& c, float ix, float iw, float y, const std::wstring& name,
                      const std::wstring& status, const Color& bg, const Color& fg) {
    const RectF r(ix, y, iw, 46.0f);
    round_fill(c.g, r, 9.0f, pal::softBg);
    fill_circle(c.g, ix + 20.0f, y + 23.0f, 4.0f, fg);
    draw_text(c.g, c.family, name, RectF(ix + 34.0f, y, iw - 150.0f, 46.0f), 12.5f, 500,
              pal::ink, 0, true);
    const float pw = pill_w(c.g, c.family, status, 10.5f, 600);
    draw_pill(c.g, c.family, RectF(ix + iw - pw - 12.0f, y + 12.0f, pw, 22.0f), status, bg, fg,
              10.5f, 600);
}

float draw_settings_target(Ctx& c, float ix, float iw, float y) {
    Graphics& g = c.g;
    const SettingsState& s = c.m.settings;

    // ---- 目标窗口（单目标绑定） ----
    draw_text(g, c.family, L"目标窗口", RectF(ix, y, iw - 112.0f, 22.0f), 12.5f, 600,
              pal::ink, 0);
    draw_text(g, c.family,
              s.targets.empty() ? L"未配置（将回退自动识别 UnityWndClass）"
                                : L"已绑定 1 个 · 重新选择将替换旧目标",
              RectF(ix, y, iw - 112.0f, 22.0f), 10.5f, 400, pal::inkDim, 2, true);
    button(c, ids::kSetTargetAdd, RectF(ix + iw - 104.0f, y - 6.0f, 104.0f, 32.0f),
           L"选择窗口…", style_secondary(), 11.5f);
    y += 28.0f;

    const float rowH = 30.0f;
    if (s.targets.empty()) {
        round_fill(g, RectF(ix, y, iw, rowH), 7.0f, pal::fieldBg);
        draw_text(g, c.family, L"没有目标：跟弹层会尝试自动识别游戏窗口（UnityWndClass）。",
                  RectF(ix + 10.0f, y, iw - 20.0f, rowH), 11.0f, 400, pal::inkDim, 0, true);
        y += rowH + 6.0f;
    } else {
        for (size_t i = 0; i < s.targets.size(); ++i) {
            const TargetEntry& t = s.targets[i];
            const RectF rr(ix, y, iw, rowH);
            round_fill(g, rr, 7.0f, hovered(c, ids::kSetTargetRowPrefix + std::to_wstring(i))
                                       ? pal::softHover : pal::fieldBg);
            round_stroke(g, rr, 7.0f, pal::border, 1.0f);
            std::wstring label = t.name.empty() ? (t.exe.empty() ? t.title : t.exe) : t.name;
            if (!t.exe.empty() && label != t.exe) label += L" · " + t.exe;
            if (!t.title.empty()) {
                const std::wstring ttl = t.title.size() > 22 ? t.title.substr(0, 22) + L"…" : t.title;
                label += L" · “" + ttl + L"”";
            }
            if (!t.cls.empty()) label += L" · [" + t.cls + L"]";
            draw_text(g, c.family, label, RectF(ix + 10.0f, y, iw - 60.0f, rowH),
                      11.0f, 500, pal::ink, 0, true);
            button(c, ids::kSetTargetDelPrefix + std::to_wstring(i),
                   RectF(ix + iw - 48.0f, y + 3.0f, 42.0f, 24.0f), L"删除", style_ghost(), 10.5f);
            y += rowH + 4.0f;
        }
        y += 6.0f;
    }

    // ---- 帧率上限（两行小字：基础说明 + 当前显示器刷新率与建议值） ----
    {
        const int hz = xg::display_refresh_hz();
        const int fps = clamp_fps_limit(s.fps_limit);
        wchar_t hint[240] = {};
        bool uneven = false;   // 当前上限不是刷新率的整数分频（帧间隔会在 1/2 个刷新周期间交替）
        if (hz > 1) {
            const int top = clamp_fps_limit(hz);
            int half = clamp_fps_limit((hz + 1) / 2);
            const bool half_ok = hz % half == 0;
            if (fps >= hz) {
                swprintf(hint, 240, L"当前显示器 %dHz：上限不低于刷新率，实际按 %dHz 显示。", hz, hz);
            } else if (hz % fps == 0) {
                swprintf(hint, 240, L"当前显示器 %dHz：%d 是整数分频（每 %d 个刷新周期一帧），帧间隔均匀。",
                         hz, fps, hz / fps);
            } else if (half_ok && half >= kFpsLimitMin && half * 2 == top) {
                uneven = true;
                swprintf(hint, 240, L"当前显示器 %dHz：%d 非其整数分频，建议选 %d 或 %d。", hz, fps,
                         top, half);
            } else {
                uneven = true;
                swprintf(hint, 240, L"当前显示器 %dHz：%d 非其整数分频，建议选 %d（或其约数）。", hz,
                         fps, top);
            }
        } else {
            swprintf(hint, 240, L"未能读取显示器刷新率；建议选刷新率或其约数。");
        }
        draw_text(g, c.family, L"帧率上限", RectF(ix, y + 8.0f, iw - 170.0f, 22.0f), 13.5f, 600,
                  pal::ink, 0, true);
        draw_text(g, c.family, L"30–240，步长 10；只限制渲染帧率，实际显示不超过刷新率。",
                  RectF(ix, y + 31.0f, iw - 178.0f, 18.0f), 11.5f, 400, pal::inkDim, 0, true);
        draw_text(g, c.family, hint, RectF(ix, y + 49.0f, iw - 178.0f, 18.0f), 11.5f, 400,
                  uneven ? pal::warning : pal::inkDim, 0, true);
        stepper(c, ids::kSetFpsMinus, ids::kSetFpsPlus,
                RectF(ix + iw - 142.0f, y + 19.0f, 142.0f, 34.0f),
                std::to_wstring(s.fps_limit) + L" FPS");
        divider(c, ix, ix + iw, y + 71.0f);
        y += 72.0f;
    }

    // ---- 自动校准 / 点击穿透 ----
    setting_row(c, ix, iw, y, 54.0f, L"自动校准",
                L"窗口尺寸变化时重抓键帽几何；关则不抓屏、按设计尺寸启动。识别失败可回退手动档。", 84.0f);
    toggle_switch(c, ids::kSetAutocalToggle, ix + iw - 42.0f, y + 17.0f, s.auto_calibrate);
    y += 54.0f;

    setting_row(c, ix, iw, y, 54.0f, L"演奏时点击穿透",
                L"悬浮层覆盖游戏时鼠标仍落到游戏窗口；关则悬浮层接收鼠标。", 84.0f);
    toggle_switch(c, ids::kSetClickthroughToggle, ix + iw - 42.0f, y + 17.0f, s.click_through);
    y += 54.0f + 8.0f;

    // ---- 对齐档案（真实 [align] 数据） ----
    draw_text(g, c.family, L"对齐档案 [align]", RectF(ix, y, iw, 18.0f), 11.5f, 600,
              pal::inkDim, 0);
    y += 22.0f;
    const ManualAlign& ma = c.m.align_profile;
    if (ma.valid) {
        wchar_t buf[200] = {};
        swprintf(buf, 200, L"客户区 %d×%d · 起点 x=%.0f · 判定 y=%.0f · 间距 %.0f · 半径 %.0f",
                 ma.client_w, ma.client_h, ma.cx0, ma.cy, ma.spacing, ma.key_r);
        draw_archive_row(c, ix, iw, y, buf, L"已校准", pal::successSoft, pal::success);
    } else {
        draw_archive_row(c, ix, iw, y, L"尚无手动对齐档案（自动识别优先，失败可用 F6 微调保存）",
                         L"未保存", pal::softBg, pal::inkDim);
    }
    y += 50.0f + 10.0f;

    // ---- 立即重新对齐（抓屏实测） ----
    button(c, ids::kSetRealign, RectF(ix, y, 148.0f, 36.0f), L"立即重新对齐", style_secondary(), 12.0f);
    const MeasureResult& mr = c.m.measure_result;
    if (!mr.done) {
        draw_text(g, c.family, L"点一下：最小化本界面 → 抓目标窗口一帧 → 实测 7 个键帽几何并展示。",
                  RectF(ix + 158.0f, y - 2.0f, iw - 158.0f, 40.0f), 11.0f, 400, pal::inkDim, 0, true);
    } else if (!mr.ok) {
        draw_text(g, c.family, L"实测失败：" + mr.message,
                  RectF(ix + 158.0f, y - 2.0f, iw - 158.0f, 40.0f), 11.0f, 400, pal::warning, 0, true);
    } else {
        const std::wstring line =
            std::wstring(L"实测 ") + (mr.client_w ? L"成功" : L"完成") + L"：x=" +
            std::to_wstring((long long)std::llround(mr.cx0)) + L" · y=" +
            std::to_wstring((long long)std::llround(mr.cy)) + L" · 间距 " +
            std::to_wstring((long long)std::llround(mr.spacing)) + L" · 半径 " +
            std::to_wstring((long long)std::llround(mr.key_r)) + L"（" +
            (mr.by_config ? L"目标命中" : L"自动识别") + L"）";
        // 与上方灰色提示文字一致：垂直居中于「立即重新对齐」按钮
        draw_text(g, c.family, line,
                  RectF(ix + 158.0f, y - 2.0f, iw - 158.0f, 40.0f), 11.0f, 500, pal::success, 0, true);
        // 保存为对齐档：放在「立即重新对齐」正下方，按钮尺寸与其一致
        button(c, ids::kSetMeasureSave,
               RectF(ix, y + 44.0f, 148.0f, 36.0f), L"保存为对齐档", style_primary(), 12.0f);
    }
    return y + ((mr.done && mr.ok) ? 92.0f : 56.0f);
}

float draw_settings_advanced(Ctx& c, float ix, float iw, float y) {
    const SettingsState& s = c.m.settings;
    const std::wstring iniPath = c.m.base_dir() + L"\\settings.ini";
    const std::wstring chartDir = c.m.base_dir() + L"\\charts";
    const std::wstring logPath = c.m.base_dir() + L"\\app-run.log";

    setting_row(c, ix, iw, y, 56.0f, L"显示判定窗口",
                L"各玩法判定点周围的判定矩形（色带与 MISS 段）；关闭后不画，布谷传说只保留黄色判定线。", 80.0f);
    toggle_switch(c, ids::kSetJudgeRectToggle, ix + iw - 42.0f, y + 16.0f, s.show_judge_rect);
    y += 56.0f;

    setting_row(c, ix, iw, y, 56.0f, L"演奏 HUD",
                L"演奏时显示标题、性能、得分与难度信息；关闭后只留音符与判定环。", 80.0f);
    toggle_switch(c, ids::kSetHudToggle, ix + iw - 42.0f, y + 16.0f, s.show_hud);
    y += 56.0f;

    setting_row(c, ix, iw, y, 56.0f, L"轨道底板（黑底）",
                L"轨道区的半透明深色底板；关闭后底板不画，音符直接落在游戏画面上。", 80.0f);
    toggle_switch(c, ids::kSetPanelToggle, ix + iw - 42.0f, y + 16.0f, s.show_panel);
    y += 56.0f;

    setting_row(c, ix, iw, y, 74.0f, L"配置存储",
                L"生效的设置与键位即时写入 settings.ini（.tmp 原子替换）：" + iniPath, 150.0f);
    button(c, ids::kSetOpenDir, RectF(ix + iw - 96.0f, y + 7.0f, 96.0f, 28.0f),
           L"打开目录", style_secondary(), 11.5f);
    button(c, ids::kSetOpenIni, RectF(ix + iw - 96.0f, y + 39.0f, 96.0f, 28.0f),
           L"打开 ini", style_secondary(), 11.5f);
    y += 74.0f;

    setting_row(c, ix, iw, y, 62.0f, L"谱面目录",
                L"charts\\*.xbgd · 当前 " + std::to_wstring(c.m.charts().size()) + L" 首：" + chartDir,
                122.0f);
    button(c, ids::kSetOpenCharts, RectF(ix + iw - 96.0f, y + 14.0f, 96.0f, 34.0f),
           L"打开目录", style_secondary(), 12.0f);
    y += 62.0f;

    setting_row(c, ix, iw, y, 74.0f, L"格式转换",
                L"把 .xbgd 逆向导出为 MIDI（C4 白键 · 单轨 SMF）或 JSON（bugu-tunes 兼容 sheet）；只读谱面，不改动原谱。",
                150.0f);
    button(c, ids::kSetConvertMidi, RectF(ix + iw - 116.0f, y + 7.0f, 116.0f, 28.0f),
           L"转为 MIDI", style_secondary(), 11.5f);
    button(c, ids::kSetConvertJson, RectF(ix + iw - 116.0f, y + 39.0f, 116.0f, 28.0f),
           L"转为 JSON", style_secondary(), 11.5f);
    y += 74.0f;

    setting_row(c, ix, iw, y, 62.0f, L"运行日志",
                L"校准与跟弹运行记录：" + logPath + L"；尚未生成时会提示。", 122.0f);
    button(c, ids::kSetOpenLog, RectF(ix + iw - 96.0f, y + 14.0f, 96.0f, 34.0f),
           L"查看日志", style_secondary(), 12.0f);
    y += 62.0f;

    setting_row(c, ix, iw, y, 66.0f, L"恢复默认设置",
                L"把玩法判定、显示开关、偏移、目标窗口、对齐、自动弹奏授权与键位恢复为初始值，并写回 settings.ini。",
                122.0f);
    button(c, ids::kSetReset, RectF(ix + iw - 96.0f, y + 16.0f, 96.0f, 34.0f),
           L"恢复默认", style_danger(), 12.0f);
    y += 66.0f + 14.0f;

    const bool ackValid = studio::consent_valid(s.consent);
    const std::wstring ack = !s.consent.granted ? L"未授权"
                             : (ackValid ? L"有效（" + s.consent.date + L"）" : L"已失效（需重读告知）");
    const UpdateStatusView uv = update_status_view(c.m.update_state);
    const Color status_col = update_status_color(uv.tone, false);
    const int status_weight = uv.tone == UpdateTone::Idle ? 500 : uv.weight;
    draw_about_box(c, ix, y, iw, L"版本与状态", uv.text, status_col, status_weight,
                   L"布谷音盒（BuguBox）v" + studio::kAppVersion + L" · 告知文案 " + studio::kRiskDocHash,
                   L"自动弹奏授权：" + ack + L" · 跟弹层从 settings.ini 读取同一套设置与键位。",
                   L"配置：" + iniPath);
    return y + 122.0f;
}

// ---------------------------------------------------------------- 设置：赞助与鸣谢
float draw_settings_sponsor(Ctx& c, float ix, float iw, float y) {
    Graphics& g = c.g;

    const RectF sponsor(ix, y, iw, 150.0f);
    round_fill(g, sponsor, 12.0f, pal::warningSoft);
    round_stroke(g, sponsor, 12.0f, rgb(240, 214, 166), 1.0f);
    draw_text(g, c.family, L"赞助与支持", RectF(ix + 18.0f, y + 14.0f, iw - 36.0f, 24.0f),
              14.0f, 700, pal::ink, 0);
    draw_text(g, c.family, L"赞助完全自愿，不影响任何功能。",
              RectF(ix + 18.0f, y + 44.0f, iw - 36.0f, 20.0f), 12.0f, 400, pal::inkSecond, 0, true);
    draw_text(g, c.family, L"afdian.com/a/ziyezyk",
              RectF(ix + 18.0f, y + 68.0f, iw - 36.0f, 20.0f), 11.5f, 400, pal::inkDim, 0, true);
    ButtonStyle green = style_primary();
    green.bg = pal::success;
    green.hover_bg = rgb(38, 140, 90);
    green.border = pal::success;
    green.text = pal::white;
    button(c, ids::kSetSponsorPage, RectF(ix + 18.0f, y + 96.0f, 180.0f, 36.0f),
           L"打开爱发电赞助页", green, 12.5f, 9.0f);
    y += 150.0f + 16.0f;

    const RectF others(ix, y, iw, 120.0f);
    round_fill(g, others, 12.0f, pal::softBg);
    round_stroke(g, others, 12.0f, pal::border, 1.0f);
    draw_text(g, c.family, L"作者的其它地方", RectF(ix + 18.0f, y + 14.0f, iw - 36.0f, 24.0f),
              14.0f, 700, pal::ink, 0);
    draw_text(g, c.family, L"GitHub 主页与源码发布都在这里。",
              RectF(ix + 18.0f, y + 44.0f, iw - 36.0f, 20.0f), 12.0f, 400, pal::inkSecond, 0, true);
    button(c, ids::kSetSponsorHome, RectF(ix + 18.0f, y + 72.0f, 106.0f, 34.0f),
           L"B站主页", style_secondary(), 12.5f, 8.0f);
    button(c, ids::kSetSponsorGithub, RectF(ix + 132.0f, y + 72.0f, 118.0f, 34.0f),
           L"GitHub主页", style_secondary(), 12.5f, 8.0f);
    y += 120.0f + 18.0f;

    // 鸣谢
    draw_text(g, c.family,
              L"在此感谢《布谷小调》的开发者@B站翊小久，以及所有的谱面创作者们",
              RectF(ix + 4.0f, y, iw - 8.0f, 24.0f), 12.5f, 600, pal::ink, 0, true);
    return y + 24.0f;
}

// 改键捕获目标显示名：普通绑定项用 binding_name，键组槽位（编码 >= kKeyCaptureHorizBase）用组名
std::wstring key_capture_name(int cap) {
    if (cap >= kKeyCaptureDefenseBase) return defense_binding_name(cap - kKeyCaptureDefenseBase);
    if (cap >= kKeyCaptureStageBase) return stage_binding_name(cap - kKeyCaptureStageBase);
    if (cap >= kKeyCaptureBrickBase) return brick_binding_name(cap - kKeyCaptureBrickBase);
    if (cap >= kKeyCaptureHorizBase) {
        const int flat = cap - kKeyCaptureHorizBase;
        return group_binding_name(flat / keys::MaxGroupKeys);
    }
    return binding_name(cap);
}

// ---------------------------------------------------------------- 设置：按键绑定
// 所有跟弹层会监听的按键都在这里改：7 个轨道键合并为一张「游戏键位设置」入口卡，
// 点开进入详情（7 条轨道键逐个改绑）；其余动作键（播放/暂停 / 重新对齐 / 手动对齐 / 退出）
// 留在列表里。下方「2K / 1K 按键绑定」为折叠谱的显示轨配键组：2K（横向与竖向通用）F 轨 / J 轨
// 各 1–4 键（默认 F D S A / J K L ;），1K 单轨 1–8 键（默认 F D S A J K L ;）；
// 折叠谱面下按组内任意键都判定为该轨。点击键块进入捕获态（外壳把下一次
// WM_KEYDOWN 交给 bind_key / group_bind_key 校验），键块右侧 × 移除，满员后不可再添加。
float draw_settings_keys(Ctx& c, float ix, float iw, float y) {
    // 普通绑定行与布谷接盘三键行只差名称、取值与动态 id 前缀，共用同一行绘制。
    // sep：是否在该行底部画分割线。更多玩法页按组分类画线（组内末行 sep=true，组内其余行 false）
    auto draw_key_row = [&](const std::wstring& name, int vk, const std::wstring& id, bool cap,
                            float ry, bool sep = true) {
        const float rh = 44.0f;
        if (cap)
            round_fill(c.g, RectF(ix - 10.0f, ry + 2.0f, iw + 20.0f, rh - 4.0f), 9.0f,
                       pal::accentSoft);
        draw_text(c.g, c.family, name, RectF(ix + (cap ? 6.0f : 0.0f), ry, iw - 150.0f, rh),
                  13.0f, cap ? 600 : 500, cap ? pal::accentText : pal::ink, 0, true);
        const RectF br(ix + iw - 112.0f, ry + 6.0f, 112.0f, 32.0f);
        button(c, id, br, cap ? L"按下新按键…" : key_label(vk),
               cap ? style_soft() : style_secondary(), 12.5f, 8.0f);
        if (sep) divider(c, ix, ix + iw, ry + rh - 1.0f);
    };

    auto draw_row = [&](int i, float ry) {
        draw_key_row(binding_name(i), c.m.keys.get(i),
                     ids::kKeyBindPrefix + std::to_wstring(i), c.capturing == i, ry);
    };

    auto draw_group_row = [&](int g, float ry, bool sep = true) {
        const float rh = 46.0f;
        const int n = c.m.keys.group_count(g);
        const int maxK = c.m.keys.group_max_keys(g);
        const float chipH = 30.0f, chipGap = 6.0f, delW = 20.0f, addW = 78.0f;
        float widths[keys::MaxGroupKeys] = {};
        float total = 0.0f;
        for (int s = 0; s < n; ++s) {
            const std::wstring lbl = key_label(c.m.keys.group_key(g, s));
            widths[s] = std::max(44.0f, text_w(c.g, c.family, lbl, 12.5f, 600) + 20.0f +
                                           (n > 1 ? delW : 0.0f));
            total += widths[s] + (s ? chipGap : 0.0f);
        }
        const bool canAdd = n < maxK;
        if (canAdd) total += chipGap + addW;   // 未满：右侧放「＋ 添加」按钮
        float x = ix + iw - total;             // 满员时键块整体贴右（不再为提示文字预留右侧空位）
        const float cy = ry + rh * 0.5f;
        // 已满提示：小字放在键块组左侧（标签与键块之间），不占键块右侧
        const std::wstring fullNote = L"已满 " + std::to_wstring(maxK) + L" 键";
        const float noteW = canAdd ? 0.0f : text_w(c.g, c.family, fullNote, 10.5f, 500);
        const float noteGap = 14.0f;
        const float noteReserve = canAdd ? 0.0f : noteW + noteGap;
        draw_text(c.g, c.family, group_binding_name(g),
                  RectF(ix, ry, std::max(40.0f, x - ix - 10.0f - noteReserve), rh),
                  12.5f, 500, pal::ink, 0, true);
        if (!canAdd) {
            const float nx = x - noteGap - noteW;
            draw_text(c.g, c.family, fullNote, RectF(nx, cy - 12.0f, noteW + 2.0f, 24.0f),
                      10.5f, 500, pal::inkDim, 2, false);
        }
        for (int s = 0; s < n; ++s) {
            const int flat = g * keys::MaxGroupKeys + s;
            const bool capNow = (c.capturing == kKeyCaptureHorizBase + flat);
            const std::wstring kid = ids::kHorizKeyPrefix + std::to_wstring(flat);
            const RectF r(x, cy - chipH * 0.5f, widths[s], chipH);
            const bool hov = hovered(c, kid);
            round_fill(c.g, r, 8.0f, capNow ? pal::accentSoft : (hov ? pal::softHover : pal::white));
            round_stroke(c.g, r, 8.0f, capNow ? pal::accent : pal::border, 1.0f);
            draw_text(c.g, c.family, capNow ? L"…" : key_label(c.m.keys.group_key(g, s)),
                      RectF(x, r.Y, widths[s] - (n > 1 ? delW : 0.0f), chipH), 12.5f, 600,
                      capNow ? pal::accentText : pal::ink, 1, false);
            c.hits.push_back({kid, r});
            if (n > 1) {
                // 右侧 × 移除区（比键块后登记，命中时优先于改键）
                const std::wstring did = ids::kHorizDelPrefix + std::to_wstring(flat);
                const RectF dr(x + widths[s] - delW, r.Y, delW, chipH);
                const bool dhov = hovered(c, did);
                draw_icon(c.g, Icon::Close,
                          RectF(dr.X + 4.0f, dr.Y + (chipH - 12.0f) * 0.5f, 12.0f, 12.0f),
                          dhov ? pal::danger : pal::inkDim, 1.5f);
                c.hits.push_back({did, dr});
            }
            x += widths[s] + chipGap;
        }
        if (canAdd) {
            const bool capNow = (c.capturing == kKeyCaptureHorizBase + g * keys::MaxGroupKeys + n);
            const std::wstring aid = ids::kHorizAddPrefix + std::to_wstring(g);
            const RectF ar(x, cy - chipH * 0.5f, addW, chipH);
            const bool hov = hovered(c, aid);
            round_fill(c.g, ar, 8.0f, capNow ? pal::accentSoft : (hov ? pal::softHover : pal::softBg));
            round_stroke(c.g, ar, 8.0f, capNow ? pal::accent : pal::border, 1.0f);
            draw_text(c.g, c.family, capNow ? L"请按键…" : L"＋ 添加",
                      RectF(ar.X, ar.Y, ar.Width, ar.Height), 11.5f, 600,
                      capNow ? pal::accentText : pal::inkSecond, 1, true);
            c.hits.push_back({aid, ar});
        }
        if (sep) divider(c, ix, ix + iw, ry + rh - 1.0f);
    };

    auto draw_brick_row = [&](int b, float ry, bool sep = true) {
        draw_key_row(brick_binding_name(b), c.m.keys.brick_get(b),
                     ids::kBrickKeyPrefix + std::to_wstring(b),
                     c.capturing == kKeyCaptureBrickBase + b, ry, sep);
    };

    auto draw_stage_row = [&](int b, float ry, bool sep = true) {
        draw_key_row(stage_binding_name(b), c.m.keys.stage_get(b),
                     ids::kStageKeyPrefix + std::to_wstring(b),
                     c.capturing == kKeyCaptureStageBase + b, ry, sep);
    };

    auto draw_defense_row = [&](int b, float ry, bool sep = true) {
        draw_key_row(defense_binding_name(b), c.m.keys.defense_get(b),
                     ids::kDefenseKeyPrefix + std::to_wstring(b),
                     c.capturing == kKeyCaptureDefenseBase + b, ry, sep);
    };

    if (c.m.settings_keys_detail) {
        // 详情页：返回按钮 + 7 条轨道键
        button(c, ids::kSetKeysBack, RectF(ix, y, 96.0f, 32.0f), L"← 返回",
               style_secondary(), 12.0f, 8.0f);
        draw_text(c.g, c.family, L"游戏键位设置",
                  RectF(ix + 112.0f, y + 2.0f, iw - 112.0f, 28.0f), 13.5f, 600, pal::ink, 0, true);
        y += 42.0f;
        for (int i = 0; i < keys::LaneCount; ++i) {
            draw_row(i, y);
            y += 44.0f;
        }
    } else if (c.m.settings_more_keys_detail) {
        // 二级页：更多玩法键位设置（1K 折叠键组 / 2K 键组 / 布谷接盘三键 / 布谷传说三键 / 布谷御环四键）
        button(c, ids::kSetMoreKeysBack, RectF(ix, y, 96.0f, 32.0f), L"← 返回",
               style_secondary(), 12.0f, 8.0f);
        draw_text(c.g, c.family, L"更多玩法键位设置",
                  RectF(ix + 112.0f, y + 2.0f, iw - 112.0f, 28.0f), 13.5f, 600, pal::ink, 0, true);
        y += 44.0f;
        auto section = [&](const wchar_t* head, const wchar_t* tip) {
            draw_text(c.g, c.family, head, RectF(ix, y, 200.0f, 24.0f), 12.5f, 600, pal::ink, 0, true);
            if (tip && tip[0]) {
                const float tw = text_w(c.g, c.family, head, 12.5f, 600);
                draw_text(c.g, c.family, tip,
                          RectF(ix + tw + 12.0f, y, std::max(0.0f, iw - tw - 12.0f), 24.0f),
                          10.5f, 400, pal::inkDim, 0, true);
            }
            y += 26.0f;
        };
        section(L"① 1K 折叠谱键组", L"1K 折叠谱面下组内任意键都判定为该轨 · 1–8 键");
        draw_group_row(keys::Group1K, y);
        y += 46.0f;
        y += 6.0f;
        section(L"② 2K 键组（F 轨 / J 轨）", L"2K（横向 / 竖向）每组最多 4 键，两组 2K 之间不可重复");
        // 组内不画分割线，仅在每组末行底部画一条（分隔相邻组）
        draw_group_row(keys::Group2KF, y, false);
        y += 46.0f;
        draw_group_row(keys::Group2KJ, y);
        y += 46.0f;
        y += 6.0f;
        section(L"③ 布谷接盘键组", L"布谷接盘玩法：左移 / 右移 / 加速（三键互不重复，按住状态轮询）");
        for (int b = 0; b < keys::BrickKeyCount; ++b) {
            draw_brick_row(b, y, b == keys::BrickKeyCount - 1);
            y += 44.0f;
        }
        y += 6.0f;
        section(L"④ 布谷传说键组", L"布谷传说玩法：左 / 上 / 右 盾牌切侧（默认 A / W / D，三键互不重复）");
        for (int b = 0; b < keys::StageKeyCount; ++b) {
            draw_stage_row(b, y, b == keys::StageKeyCount - 1);
            y += 44.0f;
        }
        y += 6.0f;
        section(L"⑤ 布谷御环方向键组", L"布谷御环玩法：上 / 下 / 左 / 右（默认 W / S / A / D，四键组合 8 方向）");
        for (int b = 0; b < keys::DefenseKeyCount; ++b) {
            draw_defense_row(b, y, b == keys::DefenseKeyCount - 1);
            y += 44.0f;
        }
    } else {
        // 入口卡：整卡可点，显示当前 7 个轨道键
        const float rh = 60.0f;
        const RectF r(ix, y, iw, rh);
        const bool hov = hovered(c, ids::kSetKeysCard);
        round_fill(c.g, r, 12.0f, hov ? pal::accentSoft : pal::softBg);
        round_stroke(c.g, r, 12.0f, hov ? pal::accent : pal::border, 1.0f);
        draw_text(c.g, c.family, L"游戏键位设置",
                  RectF(ix + 16.0f, y + 9.0f, iw - 80.0f, 22.0f), 13.5f, 600, pal::ink, 0, true);
        std::wstring cur = L"轨道 1–7 · 当前：";
        for (int i = 0; i < keys::LaneCount; ++i) {
            if (i) cur += L" / ";
            cur += key_label(c.m.keys.get(i));
        }
        if (!studio::consent_valid(c.m.settings.consent)) cur += L" · 更改需先完成风险告知授权";
        draw_text(c.g, c.family, cur, RectF(ix + 16.0f, y + 33.0f, iw - 80.0f, 18.0f),
                  11.5f, 400, pal::inkDim, 0, true);
        draw_icon(c.g, Icon::ChevronRight, RectF(ix + iw - 34.0f, y + rh * 0.5f - 9.0f, 18.0f, 18.0f),
                  pal::inkDim, 1.8f);
        c.hits.push_back({ids::kSetKeysCard, r});
        y += rh + 10.0f;
        for (int i = keys::LaneCount; i < keys::Count; ++i) {
            draw_row(i, y);
            y += 44.0f;
        }
        // 更多玩法键位设置入口卡：1K 折叠键组 / 2K 键组 / 布谷接盘三键 / 布谷传说三键 / 布谷御环四键
        {
            const float rh2 = 60.0f;
            const RectF r2(ix, y, iw, rh2);
            const bool hov2 = hovered(c, ids::kSetMoreKeysCard);
            round_fill(c.g, r2, 12.0f, hov2 ? pal::accentSoft : pal::softBg);
            round_stroke(c.g, r2, 12.0f, hov2 ? pal::accent : pal::border, 1.0f);
            draw_text(c.g, c.family, L"更多玩法键位设置",
                      RectF(ix + 16.0f, y + 9.0f, iw - 80.0f, 22.0f), 13.5f, 600, pal::ink, 0, true);
            std::wstring cur2 = L"1K / 2K 键组 · 布谷接盘：左移 " +
                                key_label(c.m.keys.brick_get(keys::BrickLeft)) + L" / 右移 " +
                                key_label(c.m.keys.brick_get(keys::BrickRight)) + L" / 加速 " +
                                key_label(c.m.keys.brick_get(keys::BrickBoost)) +
                                L" · 布谷传说：左 " + key_label(c.m.keys.stage_get(keys::StageLeft)) +
                                L" / 上 " + key_label(c.m.keys.stage_get(keys::StageUp)) +
                                L" / 右 " + key_label(c.m.keys.stage_get(keys::StageRight)) +
                                L" · 布谷御环：上 " + key_label(c.m.keys.defense_get(keys::DefenseUp)) +
                                L" / 下 " + key_label(c.m.keys.defense_get(keys::DefenseDown)) +
                                L" / 左 " + key_label(c.m.keys.defense_get(keys::DefenseLeft)) +
                                L" / 右 " + key_label(c.m.keys.defense_get(keys::DefenseRight));
            draw_text(c.g, c.family, cur2, RectF(ix + 16.0f, y + 33.0f, iw - 80.0f, 18.0f),
                      11.5f, 400, pal::inkDim, 0, true);
            draw_icon(c.g, Icon::ChevronRight,
                      RectF(ix + iw - 34.0f, y + rh2 * 0.5f - 9.0f, 18.0f, 18.0f),
                      pal::inkDim, 1.8f);
            c.hits.push_back({ids::kSetMoreKeysCard, r2});
            y += rh2 + 10.0f;
        }
    }
    y += 8.0f;
    if (c.capturing >= 0) {
        draw_text(c.g, c.family,
                  L"正在为「" + key_capture_name(c.capturing) + L"」改键：按下新按键，Esc 取消",
                  RectF(ix, y + 2.0f, iw - 130.0f, 28.0f), 11.5f, 600, pal::accentText, 0, true);
    } else if (c.m.settings_keys_detail || c.m.settings_more_keys_detail) {
        draw_text(c.g, c.family,
                  L"点击按键块改绑：游戏固定 A S D F J K L，改绑后按新键即向游戏发送该轨固定键（轨道 1 改 Z → 按 Z 发 A）；改动即时保存，Esc 取消",
                  RectF(ix, y + 2.0f, iw - 130.0f, 28.0f), 11.0f, 400, pal::inkDim, 0, true);
    } else {
        draw_text(c.g, c.family,
                  L"改动即时保存到 settings.ini；启动先对齐，按「播放 / 暂停」键开始滚动；Esc 取消改键。",
                  RectF(ix, y + 2.0f, iw - 130.0f, 28.0f), 11.0f, 400, pal::inkDim, 0, true);
    }
    button(c, ids::kSetKeysReset, RectF(ix + iw - 116.0f, y, 116.0f, 32.0f), L"恢复默认按键",
           style_secondary(), 11.5f, 8.0f);
    return y + 32.0f;
}

void draw_settings(Ctx& c, const RectF& a) {
    Graphics& g = c.g;
    const float leftW = 190.0f;
    const float gap = 18.0f;
    const RectF navR(a.X, a.Y, leftW, 10.0f + (float)kSettingsTabCount * 44.0f + 8.0f);
    round_fill(g, navR, 14.0f, pal::card);
    round_stroke(g, navR, 14.0f, pal::border, 1.0f);

    const wchar_t* tabs[kSettingsTabCount] = {L"玩法与判定", L"按键绑定", L"赞助与鸣谢",
                                              L"目标窗口与对齐", L"高级"};
    for (int i = 0; i < kSettingsTabCount; ++i) {
        const std::wstring id = ids::kSetTabPrefix + std::to_wstring(i);
        const RectF r(a.X + 10.0f, a.Y + 12.0f + i * 44.0f, leftW - 20.0f, 40.0f);
        const bool sel = ((int)c.m.settings_tab == i);
        const bool hov = hovered(c, id);
        if (sel) {
            round_fill(g, r, 9.0f, pal::accentSoft);
            round_fill(g, RectF(r.X, r.Y + 10.0f, 3.0f, 20.0f), 1.5f, pal::accent);
        } else if (hov) {
            round_fill(g, r, 9.0f, pal::softHover);
        }
        draw_text(g, c.family, tabs[i], RectF(r.X + 16.0f, r.Y, r.Width - 24.0f, r.Height),
                  12.5f, sel ? 600 : 500, sel ? pal::accentText : pal::inkSecond, 0, true);
        c.hits.push_back({id, r});
    }

    const RectF card(a.X + leftW + gap, a.Y, a.Width - leftW - gap, a.Height);
    round_fill(g, card, 14.0f, pal::card);
    round_stroke(g, card, 14.0f, pal::border, 1.0f);
    const float ix = card.X + 28.0f;
    const float iw = card.Width - 56.0f;

    const wchar_t* descs[kSettingsTabCount] = {
        L"演奏悬浮层的判定档位、偏移与显示开关；改动即时保存，下次开始跟弹生效。",
        L"轨道键改绑=按新键发游戏固定键 A–L（属截获输入，须先完成风险告知授权）；另有 5 个动作键与 2K / 1K 键组。",
        L"赞助完全自愿，不影响任何功能；外链用系统默认浏览器打开。也在此鸣谢《布谷小调》与所有谱面创作者。",
        L"目标窗口不写死；自动对齐失败时回退设计尺寸，或在跟弹层按「手动对齐」微调按键大小 / 位置 / 间距并保存。",
        L"编辑页轨道预览、配置与日志入口、格式转换、恢复默认；生效项以 settings.ini 原子替换写入程序目录。",
    };
    const int tab = std::max(0, std::min(kSettingsTabCount - 1, (int)c.m.settings_tab));
    draw_text(g, c.family, tabs[tab], RectF(ix, card.Y + 20.0f, iw, 24.0f), 16.0f, 600,
              pal::ink, 0);
    draw_text(g, c.family, descs[tab], RectF(ix, card.Y + 48.0f, iw, 20.0f), 11.5f, 400,
              pal::inkDim, 0, true);
    divider(c, ix, ix + iw, card.Y + 78.0f);

    // 正文区（裁剪 + 纵向滚动）：小窗口下内容超出卡片时可用滚轮 / 拖动滚动条查看
    const float y0 = card.Y + 90.0f;
    const float viewTop = card.Y + 86.0f;
    const float viewBottom = card.GetBottom() - 12.0f;
    const float viewH = std::max(1.0f, viewBottom - viewTop);
    const float viewX = card.X + 2.0f;
    const float viewW = card.Width - 4.0f;
    float scroll = std::max(0.0f, std::min(c.m.settings_scroll, c.m.settings_scroll_max));
    if (c.m.settings_scroll_max <= 0.0f) scroll = 0.0f;

    const size_t hitStart = c.hits.size();
    GraphicsState clipState = g.Save();
    g.SetClip(RectF(viewX, viewTop, viewW, viewH), CombineModeIntersect);
    float bottom = y0;
    switch (c.m.settings_tab) {
    case SettingsTab::Gameplay:   bottom = draw_settings_gameplay(c, ix, iw, y0 - scroll); break;
    case SettingsTab::Keys:       bottom = draw_settings_keys(c, ix, iw, y0 - scroll); break;
    case SettingsTab::Sponsor:    bottom = draw_settings_sponsor(c, ix, iw, y0 - scroll); break;
    case SettingsTab::Target:     bottom = draw_settings_target(c, ix, iw, y0 - scroll); break;
    case SettingsTab::Advanced:   bottom = draw_settings_advanced(c, ix, iw, y0 - scroll); break;
    }
    g.Restore(clipState);

    // 可视区外的控件不保留命中区（否则滚动出屏的按钮仍可被点击到别处）
    for (size_t i = hitStart; i < c.hits.size();) {
        RectF& r = c.hits[i].rect;
        const float x0 = std::max(r.X, viewX);
        const float y0c = std::max(r.Y, viewTop);
        const float x1 = std::min(r.X + r.Width, viewX + viewW);
        const float y1 = std::min(r.Y + r.Height, viewBottom);
        if (x1 <= x0 + 0.5f || y1 <= y0c + 0.5f) {
            c.hits.erase(c.hits.begin() + (std::ptrdiff_t)i);
        } else {
            r = RectF(x0, y0c, x1 - x0, y1 - y0c);
            ++i;
        }
    }

    // 末尾留出底部呼吸空间，并补偿正文起点 y0 相对裁剪顶 viewTop 的 4px 偏移，
    // 滚到底时最后一项（按钮 / 卡片底边）完整可见，不会贴着裁剪边缘被切掉。
    const float kBottomPad = 18.0f;
    const float contentH = std::max(viewH, bottom - y0 + scroll + (y0 - viewTop) + kBottomPad);
    const float maxScroll = std::max(0.0f, contentH - viewH);
    c.m.settings_scroll_max = maxScroll;
    if (c.m.settings_scroll < 0.0f) c.m.settings_scroll = 0.0f;
    if (c.m.settings_scroll > maxScroll) c.m.settings_scroll = maxScroll;

    // 滚动条：仅内容超出可视区时显示，支持拖动与滚轮；样式与谱面列表滚动条一致
    if (maxScroll > 0.5f) {
        const float sbX = card.GetRight() - 14.0f;
        const float sbTop = viewTop + 2.0f;
        const float sbH = std::max(1.0f, viewH - 4.0f);
        draw_scrollbar(c, ids::kSetScroll, sbX, sbTop, sbH, viewH, contentH, scroll, maxScroll);
    }
}


} // namespace ui
} // namespace studio

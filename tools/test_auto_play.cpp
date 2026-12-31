// test_auto_play.cpp —— 自动弹奏风险告知留痕（consent）与 [autoplay] ini 自检
// 构建：build-test.bat。只覆盖不依赖窗口 / GDI 的数据层。
#include <cstdio>
#include <cstring>
#include <string>

#include "settings_store.h"
#include "auto_play_notice.h"
#include "defense_input.h"
#include "test_common.h"

using namespace testutil;

using studio::SettingsState;
using studio::KeyBindings;
using studio::ManualAlign;
using studio::AutoPlayConsent;

// 把 [keys] 文本写入临时 ini 后加载并返回解析出的键位（多组用例共用）。
static KeyBindings load_keys_text(const std::wstring& path, const char* txt) {
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (f) { std::fwrite(txt, 1, std::strlen(txt), f); std::fclose(f); }
    KeyBindings r;
    SettingsState ss;
    ManualAlign mm;
    studio::load_settings_ini(path, ss, r, mm);
    return r;
}

int main() {
    // [1] consent_valid：四项全中才有效
    {
        AutoPlayConsent c;
        check(!studio::consent_valid(c), "empty consent invalid");
        c.granted = true;
        check(!studio::consent_valid(c), "missing date/version/hash invalid");
        c.date = L"2026-12-15";
        check(!studio::consent_valid(c), "missing version/hash invalid");
        c.version = studio::kAppVersion;
        check(!studio::consent_valid(c), "missing hash invalid");
        c.doc_hash = studio::kRiskDocHash;
        check(studio::consent_valid(c), "full consent valid");
    }

    // [2] 版本 / 文案哈希失配即失效（触发重新告知）
    {
        AutoPlayConsent c;
        c.granted = true; c.date = L"2026-12-15";
        c.version = L"0.5.0"; c.doc_hash = studio::kRiskDocHash;
        check(!studio::consent_valid(c), "old app version invalidates consent");
        c.version = studio::kAppVersion; c.doc_hash = L"risk-stale";
        check(!studio::consent_valid(c), "stale doc hash invalidates consent");
    }

    // [3] 留痕写入 → 读回完全一致
    const std::wstring path = L"build-test\\test_auto_play_settings.ini";
    {
        SettingsState s;
        s.auto_play = true;
        s.consent.granted = true;
        s.consent.date = L"2026-12-15";
        s.consent.version = studio::kAppVersion;
        s.consent.doc_hash = studio::kRiskDocHash;
        KeyBindings kb; ManualAlign ma;
        check(studio::save_settings_ini(path, s, kb, ma), "save settings with consent");
        SettingsState r; KeyBindings kb2; ManualAlign ma2;
        check(studio::load_settings_ini(path, r, kb2, ma2), "load settings back");
        check(r.consent.granted && r.consent.date == L"2026-12-15" &&
                  r.consent.version == studio::kAppVersion &&
                  r.consent.doc_hash == studio::kRiskDocHash,
              "consent round-trips");
        check(studio::consent_valid(r.consent), "loaded consent is valid");
        check(r.auto_play, "auto_play switch round-trips");
    }

    // [4] 撤销授权：granted=false 落盘后读回无效，且不残留日期
    {
        SettingsState s; KeyBindings kb; ManualAlign ma;
        check(studio::load_settings_ini(path, s, kb, ma), "load before revoke");
        s.auto_play = false;
        s.consent = AutoPlayConsent{};
        check(studio::save_settings_ini(path, s, kb, ma), "save after revoke");
        SettingsState r; KeyBindings kb2; ManualAlign ma2;
        studio::load_settings_ini(path, r, kb2, ma2);
        check(!r.consent.granted && r.consent.date.empty(), "revoke clears consent on disk");
        check(!studio::consent_valid(r.consent), "revoked consent invalid");
    }

    // [5] 手改 ini：auto_play=true 但无留痕 → 开关读得到，但 consent 无效（闸二生效）
    {
        std::string raw = "[play]\r\n";
        raw += "auto_play=true\r\n";
        FILE* f = _wfopen(path.c_str(), L"wb");
        check(f != nullptr, "open ini for hand-edit");
        if (f) {
            std::fwrite(raw.data(), 1, raw.size(), f);
            std::fclose(f);
        }
        SettingsState r; KeyBindings kb2; ManualAlign ma2;
        check(studio::load_settings_ini(path, r, kb2, ma2), "load hand-edited ini");
        check(r.auto_play, "hand-edited auto_play=true is read as switch-on");
        check(!studio::consent_valid(r.consent),
              "hand-edited auto_play=true without ack stays blocked");
    }

    // [6] 文案已嵌入且分节完整
    {
        const auto& lines = studio::risk_notice_lines();
        bool hasRisk = false, hasResponsibility = false, hasRevoke = false;
        for (const auto& ln : lines) {
            if (ln.text.find(L"风险告知") != std::wstring::npos && ln.kind == 1) hasRisk = true;
            if (ln.text.find(L"三、责任") != std::wstring::npos) hasResponsibility = true;
            if (ln.text.find(L"随时撤销") != std::wstring::npos) hasRevoke = true;
        }
        check(lines.size() >= 20 && hasRisk && hasResponsibility && hasRevoke,
              "embedded notice has all sections", std::to_string(lines.size()));
        // 文案哈希由嵌入文案计算得出（不再手写常量），格式 risk-<16 位十六进制>
        check(studio::kRiskDocHash == studio::risk_doc_hash() &&
                  studio::kRiskDocHash.rfind(L"risk-", 0) == 0 &&
                  studio::kRiskDocHash.size() == 21,
              "risk doc hash is derived from embedded notice",
              std::string(studio::kRiskDocHash.begin(), studio::kRiskDocHash.end()));
    }

    // [7] 音符流速 0.1–5.0 秒（十分之一秒整数）：默认 1.0 秒、输入解析/一位小数过滤、ini 往返
    {
        check(studio::kNoteSpeedDefault == 10 &&
                  studio::note_speed_travel_ms(10) == 1000.0 &&
                  studio::note_speed_seconds(10) == 1.0 &&
                  studio::SettingsState{}.note_speed == 10,
              "note speed default 1.0s");
        check(studio::note_speed_seconds(studio::kNoteSpeedDefault) == 1.0,
              "default note speed formats as 1.0s");
        check(studio::note_speed_travel_ms(1) == 100.0 &&
                  studio::note_speed_travel_ms(50) == 5000.0,
              "note speed 0.1s/5.0s travel ms bounds");
        check(studio::clamp_note_speed(0) == 1 && studio::clamp_note_speed(51) == 50,
              "note speed clamps to 0.1..5.0s");
        check(studio::parse_note_speed_seconds(L"2.4") == 24 &&
                  studio::parse_note_speed_seconds(L"5") == 50 &&
                  studio::parse_note_speed_seconds(L"0.1") == 1 &&
                  studio::parse_note_speed_seconds(L".5") == 5,
              "valid seconds text parses to tenths");
        check(studio::parse_note_speed_seconds(L"0.001") == -1 &&
                  studio::parse_note_speed_seconds(L"2.45") == -1 &&
                  studio::parse_note_speed_seconds(L"5.1") == -1 &&
                  studio::parse_note_speed_seconds(L"0") == -1 &&
                  studio::parse_note_speed_seconds(L"abc") == -1,
              "more than one decimal or out-of-range rejected");
        // 行内输入：第二位小数被忽略，不允许输入 0.001 / 2.45
        studio::StudioModel m;
        m.settings.note_speed = 24;
        m.speed_input_begin();
        for (wchar_t ch : std::wstring(L"2.456")) m.speed_input_char(ch);
        bool applied = false;
        check(m.speed_edit.buf == L"2.4", "ui input stops at one decimal digit",
              std::string(m.speed_edit.buf.begin(), m.speed_edit.buf.end()));
        check(m.speed_input_commit(&applied).empty() && applied && m.settings.note_speed == 24,
              "ui input 2.456 commits as 2.4s");
        m.speed_input_begin();
        for (wchar_t ch : std::wstring(L"0.001")) m.speed_input_char(ch);
        applied = false;
        const bool okZero = m.speed_input_commit(&applied).empty() && applied;
        check(!okZero && !applied && m.settings.note_speed == 24,
              "ui input 0.001 cannot be committed");
        m.speed_input_begin();
        for (wchar_t ch : std::wstring(L"9")) m.speed_input_char(ch);
        applied = false;
        check(!m.speed_input_commit(&applied).empty() && !applied && m.settings.note_speed == 24,
              "out-of-range ui input rejected with message");

        const std::wstring sp = L"build-test\\test_note_speed_settings.ini";
        SettingsState s; KeyBindings kb; ManualAlign ma;
        s.note_speed = 45;
        check(studio::save_settings_ini(sp, s, kb, ma), "save note_speed");
        SettingsState r; KeyBindings kb2; ManualAlign ma2;
        check(studio::load_settings_ini(sp, r, kb2, ma2) && r.note_speed == 45,
              "note_speed round-trips (4.5s)");
        std::string raw = "[play]\r\nnote_speed=42\r\n";
        FILE* f = _wfopen(sp.c_str(), L"wb");
        if (f) { std::fwrite(raw.data(), 1, raw.size(), f); std::fclose(f); }
        SettingsState c2; KeyBindings kb3; ManualAlign ma3;
        check(studio::load_settings_ini(sp, c2, kb3, ma3) && c2.note_speed == 50,
              "hand-edited note_speed is clamped to 5.0s");
    }

    // [7.2] 渲染帧率上限 30–240（步长 10）：默认 120、夹取与对齐、ini 往返/坏值回退
    {
        check(studio::kFpsLimitMin == 30 && studio::kFpsLimitMax == 240 &&
                  studio::kFpsLimitStep == 10 && studio::kFpsLimitDefault == 120 &&
                  studio::SettingsState{}.fps_limit == 120,
              "fps limit defaults to 120 (30..240 step 10)");
        check(studio::clamp_fps_limit(30) == 30 && studio::clamp_fps_limit(240) == 240 &&
                  studio::clamp_fps_limit(29) == 30 && studio::clamp_fps_limit(-5) == 30 &&
                  studio::clamp_fps_limit(300) == 240 && studio::clamp_fps_limit(200) == 200 &&
                  studio::clamp_fps_limit(143) == 140 && studio::clamp_fps_limit(145) == 150,
              "fps limit clamps to 30..240 and snaps to step 10");
        const std::wstring fp = L"build-test\\test_fps_limit_settings.ini";
        SettingsState s; KeyBindings kb; ManualAlign ma;
        s.fps_limit = 165;
        check(studio::save_settings_ini(fp, s, kb, ma), "save fps_limit");
        SettingsState r; KeyBindings kb2; ManualAlign ma2;
        check(studio::load_settings_ini(fp, r, kb2, ma2) && r.fps_limit == 170,
              "fps_limit round-trips (snapped to step 10)");
        std::string raw = "[play]\r\nfps_limit=999\r\n";
        FILE* f = _wfopen(fp.c_str(), L"wb");
        if (f) { std::fwrite(raw.data(), 1, raw.size(), f); std::fclose(f); }
        SettingsState c2; KeyBindings kb3; ManualAlign ma3;
        check(studio::load_settings_ini(fp, c2, kb3, ma3) && c2.fps_limit == 240,
              "hand-edited fps_limit is clamped to 240");
        raw = "[play]\r\nfps_limit=abc\r\n";
        f = _wfopen(fp.c_str(), L"wb");
        if (f) { std::fwrite(raw.data(), 1, raw.size(), f); std::fclose(f); }
        SettingsState c3; KeyBindings kb4; ManualAlign ma4;
        check(studio::load_settings_ini(fp, c3, kb4, ma4) && c3.fps_limit == 120,
              "invalid fps_limit falls back to default 120");
    }

    // [7.1] 无轨玩法切换（键盘 / 鼠标二选一，布谷接盘与布谷御环同步）：默认键盘，[play] brick_mouse 往返
    {
        SettingsState def;
        check(!def.brick_mouse, "brick control: defaults to keyboard");
        const std::wstring bp = L"build-test\\test_brick_mouse_settings.ini";
        SettingsState s; KeyBindings kb; ManualAlign ma;
        s.brick_mouse = true;
        check(studio::save_settings_ini(bp, s, kb, ma), "brick control: save mouse mode");
        SettingsState r; KeyBindings kb2; ManualAlign ma2;
        check(studio::load_settings_ini(bp, r, kb2, ma2) && r.brick_mouse && r.defense_mouse,
              "brick control: mouse mode round-trips and unifies defense mouse");
        std::string raw = "[play]\r\nbrick_mouse=false\r\n";
        FILE* fb = _wfopen(bp.c_str(), L"wb");
        if (fb) { std::fwrite(raw.data(), 1, raw.size(), fb); std::fclose(fb); }
        SettingsState r2; KeyBindings kb3; ManualAlign ma3;
        check(studio::load_settings_ini(bp, r2, kb3, ma3) && !r2.brick_mouse && !r2.defense_mouse,
              "brick control: hand-edited false selects keyboard for both");
        raw = "[play]\r\nbrick_mouse=true\r\n";
        fb = _wfopen(bp.c_str(), L"wb");
        if (fb) { std::fwrite(raw.data(), 1, raw.size(), fb); std::fclose(fb); }
        SettingsState r3; KeyBindings kb4; ManualAlign ma4;
        check(studio::load_settings_ini(bp, r3, kb4, ma4) && r3.brick_mouse && r3.defense_mouse,
              "brick control: hand-edited true selects mouse for both");
        _wunlink(bp.c_str());
    }

    // [7.2] 无轨玩法切换（布谷御环侧 / ini [play] defense_mouse 兼容旧档）：默认键盘，读取后与 brick_mouse 同步
    {
        SettingsState def;
        check(!def.defense_mouse, "defense control: defaults to keyboard");
        const std::wstring dp = L"build-test\\test_defense_mouse_settings.ini";
        SettingsState s; KeyBindings kb; ManualAlign ma;
        s.defense_mouse = true;
        check(studio::save_settings_ini(dp, s, kb, ma), "defense control: save mouse mode");
        SettingsState r; KeyBindings kb2; ManualAlign ma2;
        check(studio::load_settings_ini(dp, r, kb2, ma2) && r.defense_mouse && r.brick_mouse,
              "defense control: mouse mode round-trips and unifies brick mouse");
        std::string raw = "[play]\r\ndefense_mouse=false\r\n";
        FILE* fb = _wfopen(dp.c_str(), L"wb");
        if (fb) { std::fwrite(raw.data(), 1, raw.size(), fb); std::fclose(fb); }
        SettingsState r2; KeyBindings kb3; ManualAlign ma3;
        check(studio::load_settings_ini(dp, r2, kb3, ma3) && !r2.defense_mouse && !r2.brick_mouse,
              "defense control: hand-edited false selects keyboard for both");
        raw = "[play]\r\ndefense_mouse=true\r\n";
        fb = _wfopen(dp.c_str(), L"wb");
        if (fb) { std::fwrite(raw.data(), 1, raw.size(), fb); std::fclose(fb); }
        SettingsState r3; KeyBindings kb4; ManualAlign ma4;
        check(studio::load_settings_ini(dp, r3, kb4, ma4) && r3.defense_mouse && r3.brick_mouse,
              "defense control: hand-edited true selects mouse for both");
        _wunlink(dp.c_str());
    }

    // [7.3] 布谷御环四键 → 8 方向：单键 / 相邻两键 / 同轴冲突按时间差 / 绝对同时抵消 / 松开回退
    {
        using namespace xg;
        auto near = [](float a, float b) {
            float d = a - b;
            while (d > 3.14159265f) d -= 6.2831853f;
            while (d < -3.14159265f) d += 6.2831853f;
            return d > -1e-4f && d < 1e-4f;
        };
        const float kUp = 0.0f, kRight = 1.5707963f, kDown = 3.1415927f,
                    kLeft = 4.7123890f, kUpRight = 0.7853982f, kDownRight = 2.3561945f,
                    kDownLeft = 3.9269908f, kUpLeft = 5.4977871f;
        DefenseKeyState s;
        float a = -1.0f;
        check(!defense_key_angle(s, &a), "defense keys: no key keeps previous");
        s.down[kDefenseKeyUp] = true; s.down_at[kDefenseKeyUp] = 100;
        check(defense_key_angle(s, &a) && near(a, kUp), "defense keys: W up");
        s = DefenseKeyState{};
        s.down[kDefenseKeyDown] = true; s.down_at[kDefenseKeyDown] = 100;
        check(defense_key_angle(s, &a) && near(a, kDown), "defense keys: S down");
        s = DefenseKeyState{};
        s.down[kDefenseKeyLeft] = true; s.down_at[kDefenseKeyLeft] = 100;
        check(defense_key_angle(s, &a) && near(a, kLeft), "defense keys: A left");
        s = DefenseKeyState{};
        s.down[kDefenseKeyRight] = true; s.down_at[kDefenseKeyRight] = 100;
        check(defense_key_angle(s, &a) && near(a, kRight), "defense keys: D right");
        s = DefenseKeyState{};
        s.down[kDefenseKeyUp] = s.down[kDefenseKeyLeft] = true;
        s.down_at[kDefenseKeyUp] = s.down_at[kDefenseKeyLeft] = 100;
        check(defense_key_angle(s, &a) && near(a, kUpLeft), "defense keys: W+A upper-left");
        s = DefenseKeyState{};
        s.down[kDefenseKeyUp] = s.down[kDefenseKeyRight] = true;
        s.down_at[kDefenseKeyUp] = s.down_at[kDefenseKeyRight] = 100;
        check(defense_key_angle(s, &a) && near(a, kUpRight), "defense keys: W+D upper-right");
        s = DefenseKeyState{};
        s.down[kDefenseKeyDown] = s.down[kDefenseKeyRight] = true;
        s.down_at[kDefenseKeyDown] = s.down_at[kDefenseKeyRight] = 100;
        check(defense_key_angle(s, &a) && near(a, kDownRight), "defense keys: S+D lower-right");
        s = DefenseKeyState{};
        s.down[kDefenseKeyDown] = s.down[kDefenseKeyLeft] = true;
        s.down_at[kDefenseKeyDown] = s.down_at[kDefenseKeyLeft] = 100;
        check(defense_key_angle(s, &a) && near(a, kDownLeft), "defense keys: S+A lower-left");

        // 同轴冲突：后按下者胜出（W 先 S 后 → 下；S 先 W 后 → 上）
        s = DefenseKeyState{};
        s.down[kDefenseKeyUp] = s.down[kDefenseKeyDown] = true;
        s.down_at[kDefenseKeyUp] = 100; s.down_at[kDefenseKeyDown] = 200;
        check(defense_key_angle(s, &a) && near(a, kDown), "defense keys: W then S switches down");
        s.down_at[kDefenseKeyUp] = 300;
        check(defense_key_angle(s, &a) && near(a, kUp), "defense keys: later W wins (up)");
        s.down_at[kDefenseKeyDown] = 300;   // 绝对同时
        check(!defense_key_angle(s, &a), "defense keys: simultaneous W+S keeps previous");
        // 松开后按键回落到先按键
        s.down[kDefenseKeyDown] = false;
        check(defense_key_angle(s, &a) && near(a, kUp), "defense keys: release S falls back to W");
        // A+D 绝对同时：抵消，无方向；若 W 同时按则取中为 W 向上
        s = DefenseKeyState{};
        s.down[kDefenseKeyLeft] = s.down[kDefenseKeyRight] = true;
        s.down_at[kDefenseKeyLeft] = s.down_at[kDefenseKeyRight] = 500;
        check(!defense_key_angle(s, &a), "defense keys: simultaneous A+D cancels");
        s.down[kDefenseKeyUp] = true; s.down_at[kDefenseKeyUp] = 500;
        check(defense_key_angle(s, &a) && near(a, kUp), "defense keys: simultaneous A+W+D yields W up");
        // A/D 时间不同 + W：取后按的 A 或 D 与 W 合成斜向
        s = DefenseKeyState{};
        s.down[kDefenseKeyLeft] = s.down[kDefenseKeyRight] = s.down[kDefenseKeyUp] = true;
        s.down_at[kDefenseKeyLeft] = 100; s.down_at[kDefenseKeyRight] = 200;
        s.down_at[kDefenseKeyUp] = 150;
        check(defense_key_angle(s, &a) && near(a, kUpRight), "defense keys: A+W+D time diff = D+W upper-right");
        s.down_at[kDefenseKeyLeft] = 300;
        check(defense_key_angle(s, &a) && near(a, kUpLeft), "defense keys: later A gives W+A upper-left");
        // 四键绝对同时：保持之前
        s = DefenseKeyState{};
        for (int b = 0; b < kDefenseKeyCount; ++b) {
            s.down[b] = true; s.down_at[b] = 700;
        }
        check(!defense_key_angle(s, &a), "defense keys: simultaneous A+W+S+D keeps previous");
        // 竖直轴抵消 + 水平单键：保留水平方向
        s = DefenseKeyState{};
        s.down[kDefenseKeyUp] = s.down[kDefenseKeyDown] = s.down[kDefenseKeyLeft] = true;
        s.down_at[kDefenseKeyUp] = s.down_at[kDefenseKeyDown] = 100;
        s.down_at[kDefenseKeyLeft] = 100;
        check(defense_key_angle(s, &a) && near(a, kLeft),
              "defense keys: simultaneous W+S neutral, A still left");
    }

    // [8] 键组：2K（横向 / 竖向通用）F/J 轨各 1–4 键，1K 单轨 1–8 键；组内 / 2K 两组间不重复，
    // 1K 与 2K 可重叠，动作键与任何键组互斥
    {
        KeyBindings kb;
        check(kb.horiz_count(0) == 4 && kb.horiz_count(1) == 4,
              "2K defaults have 4 keys per lane");
        check(kb.horiz[0][0] == 'F' && kb.horiz[0][1] == 'D' && kb.horiz[0][2] == 'S' &&
                  kb.horiz[0][3] == 'A',
              "2K F lane defaults to F D S A");
        check(kb.horiz[1][0] == 'J' && kb.horiz[1][1] == 'K' && kb.horiz[1][2] == 'L' &&
                  kb.horiz[1][3] == studio::keys::kSemicolon,
              "2K J lane defaults to J K L ;");
        check(kb.group_count(2) == 8 && kb.group_key(2, 0) == 'F' && kb.group_key(2, 1) == 'D' &&
                  kb.group_key(2, 2) == 'S' && kb.group_key(2, 3) == 'A' &&
                  kb.group_key(2, 4) == 'J' && kb.group_key(2, 5) == 'K' &&
                  kb.group_key(2, 6) == 'L' && kb.group_key(2, 7) == studio::keys::kSemicolon,
              "1K group defaults to 8 keys F D S A J K L ;");
        check(kb.group_max_keys(0) == 4 && kb.group_max_keys(1) == 4 && kb.group_max_keys(2) == 8 &&
                  kb.group_max_keys(-1) == 0 && kb.group_max_keys(3) == 0,
              "group max keys: 4/4/8");
        check(studio::key_supported(studio::keys::kSemicolon) &&
                  studio::key_token(studio::keys::kSemicolon) == L"SEMICOLON" &&
                  studio::key_from_token(L"SEMICOLON") == studio::keys::kSemicolon &&
                  studio::key_from_token(L";") == studio::keys::kSemicolon &&
                  studio::key_label(studio::keys::kSemicolon) == L";",
              "semicolon key supported and round-trips");
        check(studio::key_from_token(L"F5") == studio::keys::kF1 + 4 &&
                  studio::key_from_token(L"F12") == studio::keys::kF1 + 11 &&
                  studio::key_from_token(L"f1") == studio::keys::kF1 &&
                  studio::key_from_token(L"F5abc") == 0 &&
                  studio::key_from_token(L"F05") == 0 &&
                  studio::key_from_token(L"F+1") == 0 &&
                  studio::key_from_token(L"F13") == 0 &&
                  studio::key_from_token(L"F") == 'F',
              "F-key tokens parsed strictly (F1..F12 only)");
        check(studio::key_bindings_valid(kb), "default bindings valid with 2K + 1K groups");
        check(studio::group_find_key(kb, 'D') == 0 && studio::group_find_key(kb, 'S') == 0 &&
                  studio::group_find_key(kb, 'A') == 0 && studio::group_find_key(kb, 'F') == 0 &&
                  studio::group_find_key(kb, 'J') == 1 &&
                  studio::group_find_key(kb, studio::keys::kSemicolon) == 1 &&
                  studio::group_find_key(kb, 'Q') == -1,
              "group_find_key maps keys to groups (2K groups win over overlapping 1K)");
        check(studio::group_binding_name(0) == L"2K 按键绑定 F" &&
                  studio::group_binding_name(1) == L"2K 按键绑定 J" &&
                  studio::group_binding_name(2) == L"1K 按键绑定",
              "group binding names");
        {
            KeyBindings bad;
            bad.horiz[1][0] = 'F';
            check(!studio::key_bindings_valid(bad), "overlapping 2K groups invalid");
            KeyBindings bad2;
            bad2.horiz[0][0] = studio::keys::kSpace;
            check(!studio::key_bindings_valid(bad2), "group key colliding with action key invalid");
            KeyBindings bad3;
            bad3.one[7] = 'Q'; bad3.one[0] = 'Q';
            check(!studio::key_bindings_valid(bad3), "duplicate inside 1K group invalid");
            KeyBindings bad4;
            for (int i = 0; i < studio::keys::OneMaxKeys; ++i) bad4.one[i] = 'A' + i;   // 8 键
            bad4.one[0] = 'F'; bad4.one[1] = 'D'; bad4.one[2] = 'S'; bad4.one[3] = 'A';
            bad4.one[4] = 'J'; bad4.one[5] = 'K'; bad4.one[6] = 'L'; bad4.one[7] = 'Q';
            check(studio::key_bindings_valid(bad4), "1K group overlapping 2K groups is valid");
            KeyBindings bad5 = bad4;
            bad5.one[7] = studio::keys::kSpace;
            check(!studio::key_bindings_valid(bad5), "1K key colliding with action key invalid");
        }
        {
            // 1K 独占键（不在 2K 组里）：group_find_key 返回 2
            KeyBindings k1;
            k1.one[7] = 'Q';
            check(studio::group_find_key(k1, 'Q') == 2, "1K-only key reports group 2");
        }

        studio::StudioModel m;
        std::wstring err;
        check(!m.group_bind_key(0, 4, 'Q', &err) && err.find(L"最多") != std::wstring::npos &&
                  m.keys.group_count(0) == 4,
              "5th key rejected on 2K group (max 4)");
        err.clear();
        check(!m.group_bind_key(0, 1, 'F', &err) && m.keys.horiz[0][1] == 'D',
              "duplicate within same 2K group rejected");
        err.clear();
        check(!m.group_bind_key(1, 0, 'D', &err) && m.keys.horiz[1][0] == 'J' &&
                  err.find(L"2K 按键绑定 F") != std::wstring::npos,
              "duplicate across 2K groups rejected");
        err.clear();
        check(!m.group_bind_key(0, 0, studio::keys::kSpace, &err) &&
                  err.find(L"播放 / 暂停") != std::wstring::npos &&
                  m.keys.horiz[0][0] == 'F',
              "action key conflict rejected");
        err.clear();
        check(m.group_bind_key(0, 0, 'Q', &err) && m.keys.horiz[0][0] == 'Q' &&
                  m.keys.group_count(0) == 4,
              "replace slot keeps count");
        err.clear();
        check(m.group_remove_key(0, 1, &err) && m.keys.group_count(0) == 3 &&
                  m.keys.horiz[0][1] == 'S' && m.keys.horiz[0][2] == 'A',
              "remove shifts remaining keys");
        err.clear();
        check(m.group_bind_key(0, 3, 'W', &err) && m.keys.group_count(0) == 4 &&
                  m.keys.horiz[0][3] == 'W',
              "append fills 4th slot");
        check(m.group_remove_key(1, 0) && m.group_remove_key(1, 0) && m.group_remove_key(1, 0) &&
                  m.keys.group_count(1) == 1 && m.keys.horiz[1][0] == studio::keys::kSemicolon,
              "remove down to one key");
        err.clear();
        check(!m.group_remove_key(1, 0, &err) && m.keys.group_count(1) == 1 && !err.empty(),
              "last key cannot be removed");
        // 动作键改绑不能占用键组里的键；7 轨键与键组重叠仍允许
        err.clear();
        check(!m.bind_key(studio::keys::PlayPause, 'W', &err) &&
                  err.find(L"2K 按键绑定 F") != std::wstring::npos,
              "action rebind to 2K group key rejected");
        err.clear();
        check(m.bind_key(studio::keys::PlayPause, 'P', &err), "action rebind to free key allowed");
        err.clear();
        check(!m.bind_key(studio::keys::Realign, ';', &err),
              "action rebind to remaining 2K group key rejected");
        err.clear();
        check(m.bind_key(0, 'Q', &err), "lane key may overlap group key");

        // bind_key_checked：命令行与设置页共用真源（支持性 → 同键早退 → 冲突 → 写回）
        {
            studio::KeyBindings bkb;
            studio::BindTarget prod;
            prod.kind = studio::BindKind::Action;
            prod.index = studio::keys::PlayPause;
            studio::BindAttempt a = studio::bind_key_checked(bkb, prod, 'P', studio::key_supported);
            check(a.ok && !a.unchanged && bkb.get(studio::keys::PlayPause) == 'P',
                  "bind_key_checked writes free key");
            studio::BindAttempt same =
                studio::bind_key_checked(bkb, prod, 'P', studio::key_supported);
            check(same.ok && same.unchanged, "bind_key_checked same key early-returns unchanged");
            studio::BindTarget rl;
            rl.kind = studio::BindKind::Action;
            rl.index = studio::keys::Realign;
            studio::BindAttempt unsup =
                studio::bind_key_checked(bkb, rl, studio::keys::kEsc, studio::key_supported);
            check(!unsup.ok && unsup.check.code == studio::BindCheck::Code::Unsupported,
                  "bind_key_checked reports unsupported key");
            studio::BindAttempt conflict =
                studio::bind_key_checked(bkb, rl, 'P', studio::key_supported);
            check(!conflict.ok && conflict.check.code == studio::BindCheck::Code::Conflict &&
                      bkb.get(studio::keys::Realign) == studio::keys::kF5,
                  "bind_key_checked reports conflict and leaves bindings untouched");
            check(studio::key_unsupported_text(true).find(L"Shift") != std::wstring::npos &&
                      studio::key_unsupported_text(false).find(L"Shift") == std::wstring::npos,
                  "unsupported key text shares brick-specific hint");
        }
    }

    // [9] 键组 settings.ini 往返与坏档回退（horiz_f / horiz_j / one）
    {
        const std::wstring hp = L"build-test\\test_horiz_settings.ini";
        KeyBindings kb;
        SettingsState s;
        ManualAlign ma;
        kb.horiz[0][2] = 0; kb.horiz[0][3] = 0;   // 2K F 轨只留 F,D
        kb.one[1] = 0; kb.one[2] = 0; kb.one[3] = 0; kb.one[4] = 0; kb.one[5] = 0; kb.one[6] = 0; kb.one[7] = 0;
        kb.one[1] = 'A';
        check(studio::save_settings_ini(hp, s, kb, ma), "save group bindings");
        KeyBindings back;
        SettingsState s2;
        ManualAlign ma2;
        check(studio::load_settings_ini(hp, s2, back, ma2), "load group bindings");
        check(back.group_count(0) == 2 && back.horiz[0][0] == 'F' && back.horiz[0][1] == 'D' &&
                  back.group_count(1) == 4 && back.horiz[1][3] == studio::keys::kSemicolon &&
                  back.group_count(2) == 2 && back.one[0] == 'F' && back.one[1] == 'A',
              "2K and 1K groups round-trip through ini");
        check(studio::key_bindings_valid(back), "loaded group bindings valid");

        auto load_text = [&](const char* txt) { return load_keys_text(hp, txt); };
        {
            KeyBindings r = load_text("[keys]\r\nhoriz_f=F,D,S,A,Q\r\nhoriz_j=J,K,L,SEMICOLON\r\n");
            check(r.group_count(0) == 4 && r.horiz[0][3] == 'A' && r.group_count(1) == 4 &&
                      r.horiz[1][0] == 'J' && r.group_count(2) == 8,
                  "hand-edited 5-key 2K group falls back to defaults");
        }
        {
            KeyBindings r = load_text("[keys]\r\nhoriz_f=F,F\r\nhoriz_j=J,K\r\n");
            check(r.group_count(0) == 4 && r.horiz[0][1] == 'D' && r.group_count(1) == 4 &&
                      r.horiz[1][0] == 'J',
                  "duplicate in hand-edited 2K group keeps defaults");
        }
        {
            KeyBindings r = load_text("[keys]\r\nhoriz_f=Q,W\r\nhoriz_j=J,K\r\n");
            check(r.group_count(0) == 2 && r.horiz[0][0] == 'Q' && r.horiz[0][1] == 'W' &&
                      r.group_count(1) == 2 && r.horiz[1][0] == 'J' && r.group_count(2) == 8,
                  "valid hand-edited 2K groups load, 1K keeps default");
        }
        {
            KeyBindings r = load_text("[keys]\r\nplay_pause=Q\r\nhoriz_f=Q,W\r\nhoriz_j=J,K\r\n");
            check(r.play_pause == 'Q' && r.group_count(0) == 4 && r.horiz[0][0] == 'F' &&
                      r.group_count(1) == 4 && r.horiz[1][0] == 'J',
                  "group conflicting with action key ignored");
        }
        {
            KeyBindings r = load_text("[keys]\r\nhoriz_f=J,K\r\nhoriz_j=K,L\r\n");
            check(r.group_count(0) == 4 && r.horiz[0][0] == 'F' && r.group_count(1) == 4 &&
                      r.horiz[1][0] == 'J',
                  "overlap across hand-edited 2K groups ignored");
        }
        {
            KeyBindings r = load_text("[keys]\r\nhoriz_f=F,D\r\n");
            check(r.group_count(0) == 2 && r.horiz[0][1] == 'D' && r.group_count(1) == 4 &&
                      r.horiz[1][0] == 'J',
                  "single 2K group written, others keep default");
        }
        {
            KeyBindings r = load_text("[keys]\r\none=F,A,J,K\r\n");
            check(r.group_count(2) == 4 && r.group_key(2, 0) == 'F' && r.group_key(2, 1) == 'A' &&
                      r.group_key(2, 2) == 'J' && r.group_key(2, 3) == 'K' &&
                      r.group_count(0) == 4 && r.horiz[0][0] == 'F' && r.group_count(1) == 4,
                  "hand-edited 1K group loads (overlap with 2K groups allowed)");
        }
        {
            KeyBindings r = load_text("[keys]\r\none=A,B,C,D,E,F,G,H,I\r\n");
            check(r.group_count(2) == 8 && r.group_key(2, 0) == 'F' && r.group_key(2, 7) == studio::keys::kSemicolon,
                  "hand-edited 1K group with 9 keys falls back to default");
        }
        {
            KeyBindings r = load_text("[keys]\r\nplay_pause=Q\r\nhoriz_f=Q,W\r\nhoriz_j=J,K\r\none=F,Q\r\n");
            check(r.play_pause == 'Q' && r.group_count(0) == 4 && r.group_count(1) == 4 &&
                      r.group_count(2) == 8 && r.one[0] == 'F' && r.one[7] == studio::keys::kSemicolon,
                  "1K group conflicting with action key falls back");
        }
        _wunlink(hp.c_str());
    }

    // [9b] 1K 键组：最多 8 键、至少 1 键、与 2K 组互相允许重叠、独占键与动作键冲突
    {
        studio::StudioModel m;
        std::wstring err;
        check(m.keys.group_count(2) == 8, "1K group starts with 8 keys");
        err.clear();
        check(!m.group_bind_key(2, 8, 'Q', &err) && err.find(L"最多") != std::wstring::npos &&
                  m.keys.group_count(2) == 8,
              "9th key rejected on 1K group (max 8)");
        err.clear();
        check(m.group_remove_key(2, 7, &err) && m.keys.group_count(2) == 7 &&
                  m.keys.group_key(2, 7) == 0,
              "remove last slot on 1K group");
        err.clear();
        check(!m.group_bind_key(2, 0, 'D', &err) && err.find(L"1K 按键绑定") != std::wstring::npos &&
                  m.keys.group_key(2, 0) == 'F',
              "duplicate within 1K group rejected");
        err.clear();
        check(m.group_bind_key(2, 7, 'Q', &err) && m.keys.group_count(2) == 8 &&
                  m.keys.group_key(2, 7) == 'Q',
              "1K group appends free key back to 8");
        err.clear();
        m.keys.horiz[1][3] = 0;                  // 2K J 轨留 3 键
        check(m.group_bind_key(1, 3, 'Q', &err) && m.keys.group_key(1, 3) == 'Q',
              "2K group may take a key that 1K group also holds (cross-mode overlap)");
        check(studio::key_bindings_valid(m.keys), "bindings valid with 1K/2K overlap");
        err.clear();
        check(!m.group_bind_key(0, 0, 'Q', &err) && err.find(L"2K 按键绑定 J") != std::wstring::npos,
              "2K F group still rejects key held by 2K J group");
        // 1K 独占键（Q 此时同时在 2K J 与 1K 中）：group_find_key 先命中 2K；另找独占键
        check(m.group_bind_key(2, 6, 'U', &err) && m.keys.group_key(2, 6) == 'U',
              "1K group takes U");
        check(studio::group_find_key(m.keys, 'U') == 2, "U belongs to 1K group only");
        err.clear();
        check(!m.bind_key(studio::keys::PlayPause, 'U', &err) &&
                  err.find(L"1K 按键绑定") != std::wstring::npos,
              "action key cannot take 1K-only key");
        check(m.group_remove_key(2, 0) && m.group_remove_key(2, 0) && m.group_remove_key(2, 0) &&
                  m.group_remove_key(2, 0) && m.group_remove_key(2, 0) && m.group_remove_key(2, 0) &&
                  m.group_remove_key(2, 0) && m.keys.group_count(2) == 1,
              "1K group removable down to one key");
        err.clear();
        check(!m.group_remove_key(2, 0, &err) && err.find(L"至少保留 1 个按键") != std::wstring::npos,
              "last 1K key cannot be removed");
    }

    // [10] 符号键白名单：; = , - . / ` [ \ ] ' 可改绑、token/字符双解析、ini 往返与不可绑键拒绝
    {
        struct P { int vk; wchar_t label; const wchar_t* token; };
        const P punct[] = {
            {studio::keys::kSemicolon, L';',  L"SEMICOLON"},
            {studio::keys::kEquals,    L'=',  L"EQUALS"},
            {studio::keys::kComma,     L',',  L"COMMA"},
            {studio::keys::kMinus,     L'-',  L"MINUS"},
            {studio::keys::kPeriod,    L'.',  L"PERIOD"},
            {studio::keys::kSlash,     L'/',  L"SLASH"},
            {studio::keys::kBacktick,  L'`',  L"BACKTICK"},
            {studio::keys::kLBracket,  L'[',  L"LBRACKET"},
            {studio::keys::kBackslash, L'\\', L"BACKSLASH"},
            {studio::keys::kRBracket,  L']',  L"RBRACKET"},
            {studio::keys::kQuote,     L'\'', L"QUOTE"},
        };
        bool all_ok = true;
        for (const P& p : punct) {
            const bool ok = studio::key_supported(p.vk) &&
                            studio::key_token(p.vk) == p.token &&
                            studio::key_from_token(p.token) == p.vk &&
                            studio::key_from_token(std::wstring(1, p.label)) == p.vk &&
                            studio::key_label(p.vk) == std::wstring(1, p.label);
            if (!ok) std::printf("  punctuation key failed: token=%ls\n", p.token);
            all_ok = all_ok && ok;
        }
        check(all_ok, "11 punctuation keys supported and round-trip (token + char)");
        check(studio::key_from_token(L"semi") == studio::keys::kSemicolon &&
                  studio::key_from_token(L"eq") == studio::keys::kEquals &&
                  studio::key_from_token(L"grave") == studio::keys::kBacktick &&
                  studio::key_from_token(L"apostrophe") == studio::keys::kQuote,
              "punctuation aliases resolve");
        check(!studio::key_supported(0x09) && !studio::key_supported(0x0D) &&
                  !studio::key_supported(0x10) && !studio::key_supported(0xDF) &&
                  !studio::key_supported(0xE2) && !studio::key_supported(studio::keys::kEsc),
              "tab/enter/shift/OEM_8/OEM_102/esc still not bindable");

        studio::StudioModel m;
        std::wstring err;
        check(m.bind_key(studio::keys::PlayPause, studio::keys::kEquals, &err) &&
                  m.keys.play_pause == studio::keys::kEquals,
              "action key binds punctuation");
        err.clear();
        check(!m.bind_key(studio::keys::Realign, studio::keys::kEquals, &err) &&
                  err.find(L"播放 / 暂停") != std::wstring::npos,
              "duplicate punctuation key rejected with label");
        err.clear();
        check(m.group_remove_key(0, 3, &err) && m.group_bind_key(0, 3, studio::keys::kComma, &err) &&
                  m.keys.horiz[0][3] == studio::keys::kComma,
              "horiz group accepts punctuation key");
        const std::wstring hp = L"build-test\\test_punct_settings.ini";
        SettingsState s;
        ManualAlign ma;
        check(studio::save_settings_ini(hp, s, m.keys, ma), "save punctuation bindings");
        KeyBindings back;
        SettingsState s2;
        ManualAlign ma2;
        check(studio::load_settings_ini(hp, s2, back, ma2) &&
                  back.play_pause == studio::keys::kEquals &&
                  back.horiz[0][3] == studio::keys::kComma,
              "punctuation bindings round-trip through ini");
        auto load_text = [&](const char* txt) { return load_keys_text(hp, txt); };
        {
            KeyBindings r = load_text("[keys]\r\nhoriz_f=[,COMMA,-,.\r\n");
            check(r.horiz_count(0) == 4 && r.horiz[0][0] == studio::keys::kLBracket &&
                      r.horiz[0][1] == studio::keys::kComma && r.horiz[0][2] == studio::keys::kMinus &&
                      r.horiz[0][3] == studio::keys::kPeriod &&
                      r.horiz_count(1) == 4 && r.horiz[1][0] == 'J',
                  "hand-edited punctuation group loads");
        }
        {
            KeyBindings r = load_text("[keys]\r\nhoriz_f=[,COMMA,EQUALS,PERIOD\r\n"
                                      "horiz_j=/,BACKSLASH,QUOTE\r\nplay_pause=MINUS\r\n");
            check(r.play_pause == studio::keys::kMinus && r.horiz_count(1) == 3 &&
                      r.horiz[1][0] == studio::keys::kSlash &&
                      r.horiz[1][1] == studio::keys::kBackslash &&
                      r.horiz[1][2] == studio::keys::kQuote,
                  "hand-edited punctuation action key loads");
        }
        {
            KeyBindings r = load_text("[keys]\r\nplay_pause=ENTER\r\nlane=ESC,S,D,F,J,K,L\r\n");
            check(r.play_pause == studio::keys::kSpace &&
                      r.lane[0] == 'A' && r.lane[1] == 'S',
                  "debug-only ENTER/ESC tokens rejected from ini bindings");
        }
        _wunlink(hp.c_str());
    }

    // [11] 谱面编辑 / 按键记录：数字 1–7、小键盘 1–7 与字母 A S D F J K L 都映射到轨道 0..6
    {
        bool ok = true;
        for (int i = 0; i < 7; ++i) {
            if (studio::editor_key_lane('1' + i) != i) ok = false;
            if (studio::editor_key_lane(studio::keys::kNumpad1 + i) != i) ok = false;
        }
        check(ok, "editor_key_lane maps digits 1-7 and numpad 1-7 to lanes 0-6");
        check(studio::editor_key_lane('A') == 0 && studio::editor_key_lane('S') == 1 &&
                  studio::editor_key_lane('D') == 2 && studio::editor_key_lane('F') == 3 &&
                  studio::editor_key_lane('J') == 4 && studio::editor_key_lane('K') == 5 &&
                  studio::editor_key_lane('L') == 6,
              "editor_key_lane maps A S D F J K L to lanes 0-6");
        check(studio::editor_key_lane('0') == -1 && studio::editor_key_lane('8') == -1 &&
                  studio::editor_key_lane('G') == -1 && studio::editor_key_lane('R') == -1 &&
                  studio::editor_key_lane('Q') == -1 && studio::editor_key_lane('Z') == -1 &&
                  studio::editor_key_lane(studio::keys::kSpace) == -1 &&
                  studio::editor_key_lane(studio::keys::kNumpad7 + 1) == -1,
              "editor_key_lane rejects non-lane keys and shortcuts");
    }

    // [12] 游戏固定轨道键 A S D F J K L（游戏内不可改；改绑只是映射转发到这些固定键）
    {
        const int expect[7] = {'A', 'S', 'D', 'F', 'J', 'K', 'L'};
        bool ok = true;
        for (int i = 0; i < 7; ++i)
            if (studio::keys::kGameLaneKeys[i] != expect[i]) ok = false;
        check(ok, "game fixed lane keys are A S D F J K L");
        check(studio::keys::kGameLaneKeys[0] == 'A' && studio::keys::kGameLaneKeys[6] == 'L',
              "game fixed lane keys span do..ti");
        // 改键映射决策：默认键不拦截；自定义键 → 对应固定游戏键
        int fixed = 0;
        KeyBindings def;
        check(studio::remap_lane_for_key(def, 'A', &fixed) == -1 &&
                  studio::remap_lane_for_key(def, 'L', &fixed) == -1 &&
                  studio::remap_lane_for_key(def, 'Z', &fixed) == -1,
              "default lane keys need no remap");
        KeyBindings kb;
        for (int i = 0; i < 7; ++i) kb.lane[i] = 'Z' + i;   // Z X C V B N M
        bool map_ok = true;
        for (int i = 0; i < 7; ++i) {
            fixed = 0;
            if (studio::remap_lane_for_key(kb, 'Z' + i, &fixed) != i ||
                fixed != expect[i]) map_ok = false;
        }
        check(map_ok, "custom lane keys remap to fixed A S D F J K L");
        fixed = 0;
        check(studio::remap_lane_for_key(kb, 'A', &fixed) == -1 &&
                  studio::remap_lane_for_key(kb, studio::keys::kSpace, &fixed) == -1,
              "unbound fixed key / action key are not remapped");
        KeyBindings sw;
        sw.lane[0] = 'S'; sw.lane[1] = 'A';   // 交换 do / re
        check(studio::remap_lane_for_key(sw, 'S', &fixed) == 0 && fixed == 'A' &&
                  studio::remap_lane_for_key(sw, 'A', &fixed) == 1 && fixed == 'S' &&
                  studio::remap_lane_for_key(sw, 'D', &fixed) == -1,
              "swapped lanes remap to their own fixed keys");
        // 是否需要风险告知授权：全默认键位不拦截（原生输入）；任一轨道键自定义即属截获输入
        check(!studio::lane_remap_custom(def), "default lane keys do not intercept (native input)");
        check(studio::lane_remap_custom(kb) && studio::lane_remap_custom(sw),
              "custom lane keys count as intercepted input");
        KeyBindings one = def;
        one.lane[6] = 'M';   // 只改最后一轨也算
        check(studio::lane_remap_custom(one), "single custom lane key counts as intercepted");
        KeyBindings act = def;   // 仅改动作键不算截获轨道键
        act.play_pause = 'P';
        check(!studio::lane_remap_custom(act), "action key change does not mark lane remap");
    }

    // [13] 重新开始键：默认 F2、可改绑、settings.ini 往返，旧版 ini 的 restart 字段仍按播放/暂停兼容
    {
        KeyBindings def;
        check(def.restart == studio::keys::kF2 && def.get(studio::keys::Restart) == studio::keys::kF2 &&
                  studio::key_bindings_valid(def),
              "restart defaults to F2 and key bindings stay valid");
        check(studio::binding_name(studio::keys::Restart) == L"重新开始",
              "restart binding label");
        studio::StudioModel m;
        std::wstring err;
        check(m.bind_key(studio::keys::Restart, 'R', &err) && m.keys.restart == 'R' &&
                  m.keys.get(studio::keys::Restart) == 'R',
              "restart key rebindable");
        err.clear();
        check(!m.bind_key(studio::keys::PlayPause, 'R', &err) &&
                  err.find(L"重新开始") != std::wstring::npos,
              "restart key occupies its key for other actions");
        err.clear();
        check(!m.bind_key(studio::keys::Restart, studio::keys::kSpace, &err),
              "restart cannot take play/pause key");

        const std::wstring rp = L"build-test\\test_restart_settings.ini";
        SettingsState s;
        ManualAlign ma;
        KeyBindings kb;
        kb.restart = 'Q';
        check(studio::save_settings_ini(rp, s, kb, ma), "save custom restart key");
        KeyBindings back;
        SettingsState s2;
        ManualAlign ma2;
        check(studio::load_settings_ini(rp, s2, back, ma2) &&
                  back.restart == 'Q' && back.play_pause == studio::keys::kSpace,
              "restart key round-trips through settings.ini");

        auto load_text = [&](const char* txt) { return load_keys_text(rp, txt); };
        {
            KeyBindings r = load_text("[keys]\r\nplay_pause=Q\r\nrestart_song=P\r\n");
            check(r.play_pause == 'Q' && r.restart == 'P' && studio::key_bindings_valid(r),
                  "hand-edited restart_song loaded");
        }
        {
            KeyBindings r = load_text("[keys]\r\nrestart=Q\r\n");
            check(r.play_pause == 'Q' && r.restart == studio::keys::kF2 &&
                      studio::key_bindings_valid(r),
                  "legacy restart ini field still maps to play/pause");
        }
        {
            KeyBindings r = load_text("[keys]\r\nrestart=F2\r\nrestart_song=P\r\n");
            check(r.play_pause == studio::keys::kF2 && r.restart == 'P' &&
                      studio::key_bindings_valid(r),
                  "legacy restart compared with final restart_song (order independent)");
            KeyBindings r2 = load_text("[keys]\r\nrestart_song=P\r\nrestart=F2\r\n");
            check(r2.play_pause == studio::keys::kF2 && r2.restart == 'P' &&
                      studio::key_bindings_valid(r2),
                  "legacy restart after restart_song yields same result");
        }
        {
            KeyBindings r = load_text("[keys]\r\nrestart=F2\r\n");
            check(r.play_pause == studio::keys::kSpace && r.restart == studio::keys::kF2 &&
                      studio::key_bindings_valid(r),
                  "legacy restart=F2 does not collide with default restart binding");
        }
        _wunlink(rp.c_str());
    }

    return finish();
}

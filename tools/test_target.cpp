// test_target.cpp —— 目标窗口配置（settings.ini [target.*]）读写的自检
// 构建：build-test.bat。只覆盖不依赖窗口 / GDI 的数据层。
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "settings_store.h"
#include "target_finder.h"
#include "common_util.h"
#include "test_common.h"

using namespace testutil;

using studio::SettingsState;
using studio::KeyBindings;
using studio::ManualAlign;
using studio::TargetEntry;

int main() {
    const std::wstring path = L"build-test\\test_target_settings.ini";

    // [1] 目标窗口只绑定一个：多条时只保留最后一条有效项（含中文 / 类名 / 标题片段）
    {
        SettingsState s;
        KeyBindings kb;
        ManualAlign ma;
        TargetEntry a;
        a.name = L"目标游戏"; a.exe = L"target.exe"; a.title = L"目标游戏"; a.cls = L"UnityWndClass";
        TargetEntry b;
        b.name = L"备用"; b.exe = L"other.exe"; b.title = L"别的游戏窗口"; b.cls = L"";
        TargetEntry bad;   // 三项全空，应被 save 跳过
        s.targets = {a, b, bad};

        check(studio::save_settings_ini(path, s, kb, ma), "save settings with targets");

        SettingsState r;
        KeyBindings kb2;
        ManualAlign ma2;
        check(studio::load_settings_ini(path, r, kb2, ma2), "load settings back");
        check(r.targets.size() == 1, "single target kept on save/load",
              std::to_string(r.targets.size()));
        check(r.targets[0].exe == L"other.exe" && r.targets[0].title == L"别的游戏窗口" &&
                  r.targets[0].name == L"备用",
              "latest valid target round-trips (exe/title/name)");
    }

    // [1b] 布谷接盘三键（左移 / 右移 / 加速）：默认 ← → Shift；保存 / 读回；坏档（重复 / 与动作键冲突）回退默认
    {
        SettingsState s;
        KeyBindings kb;
        ManualAlign ma;
        check(kb.brick_get(studio::keys::BrickLeft) == studio::keys::kLeft &&
                  kb.brick_get(studio::keys::BrickRight) == studio::keys::kRight &&
                  kb.brick_get(studio::keys::BrickBoost) == studio::keys::kShift,
              "brick defaults are LEFT / RIGHT / SHIFT");
        kb.brick_set(studio::keys::BrickBoost, 'V');
        kb.brick_set(studio::keys::BrickLeft, 'Q');
        check(studio::save_settings_ini(path, s, kb, ma), "save brick keys");
        SettingsState r;
        KeyBindings kb2;
        ManualAlign ma2;
        check(studio::load_settings_ini(path, r, kb2, ma2), "load brick keys back");
        check(kb2.brick_get(studio::keys::BrickLeft) == 'Q' &&
                  kb2.brick_get(studio::keys::BrickBoost) == 'V' &&
                  kb2.brick_get(studio::keys::BrickRight) == studio::keys::kRight,
              "brick keys round-trip through ini");

        // 坏档：brick_right 写成常量键 LEFT（同时与默认左移重复）→ 三键全部回退默认
        FILE* f = _wfopen(path.c_str(), L"wb");
        const char* txt = "[keys]\r\nleft=Q\r\nbrick_left=LEFT\r\nbrick_right=LEFT\r\nbrick_boost=SHIFT\r\n";
        std::fwrite(txt, 1, std::strlen(txt), f);
        std::fclose(f);
        SettingsState r2;
        KeyBindings kb3;
        ManualAlign ma3;
        check(studio::load_settings_ini(path, r2, kb3, ma3), "load bad brick keys");
        check(kb3.brick_get(studio::keys::BrickLeft) == studio::keys::kLeft &&
                  kb3.brick_get(studio::keys::BrickRight) == studio::keys::kRight &&
                  kb3.brick_get(studio::keys::BrickBoost) == studio::keys::kShift,
              "duplicate brick keys fall back to defaults");
        check(studio::key_bindings_valid(kb3), "bad brick ini still yields valid bindings");
    }

    // [1c] 布谷传说三键（左 / 上 / 右）：默认 A / W / D；保存 / 读回；坏档（重复 / 与动作键冲突）回退默认
    {
        SettingsState s;
        KeyBindings kb;
        ManualAlign ma;
        check(kb.stage_get(studio::keys::StageLeft) == 'A' &&
                  kb.stage_get(studio::keys::StageUp) == 'W' &&
                  kb.stage_get(studio::keys::StageRight) == 'D',
              "stage defaults are A / W / D");
        check(studio::key_bindings_valid(kb), "stage default bindings valid");
        kb.stage_set(studio::keys::StageLeft, 'Z');
        kb.stage_set(studio::keys::StageUp, 'X');
        check(studio::save_settings_ini(path, s, kb, ma), "save stage keys");
        SettingsState r;
        KeyBindings kb2;
        ManualAlign ma2;
        check(studio::load_settings_ini(path, r, kb2, ma2), "load stage keys back");
        check(kb2.stage_get(studio::keys::StageLeft) == 'Z' &&
                  kb2.stage_get(studio::keys::StageUp) == 'X' &&
                  kb2.stage_get(studio::keys::StageRight) == 'D',
              "stage keys round-trip through ini");

        // 坏档：stage_left / stage_up 重复 → 三键全部回退默认
        FILE* f = _wfopen(path.c_str(), L"wb");
        const char* txt = "[keys]\r\nstage_left=U\r\nstage_up=U\r\nstage_right=J\r\n";
        std::fwrite(txt, 1, std::strlen(txt), f);
        std::fclose(f);
        SettingsState r2;
        KeyBindings kb3;
        ManualAlign ma3;
        check(studio::load_settings_ini(path, r2, kb3, ma3), "load duplicate stage keys");
        check(kb3.stage_get(0) == 'A' && kb3.stage_get(1) == 'W' &&
                  kb3.stage_get(2) == 'D',
              "duplicate stage keys fall back to defaults");
        check(studio::key_bindings_valid(kb3), "bad stage ini still yields valid bindings");

        // 坏档：stage_left 占用动作键（空格 = 播放 / 暂停）→ 回退默认
        f = _wfopen(path.c_str(), L"wb");
        const char* txt2 = "[keys]\r\nstage_left=SPACE\r\nstage_up=I\r\nstage_right=O\r\n";
        std::fwrite(txt2, 1, std::strlen(txt2), f);
        std::fclose(f);
        SettingsState r3;
        KeyBindings kb4;
        ManualAlign ma4;
        check(studio::load_settings_ini(path, r3, kb4, ma4), "load stage key clashing action");
        check(kb4.stage_get(0) == 'A' && kb4.stage_get(1) == 'W' &&
                  kb4.stage_get(2) == 'D',
              "stage key clashing action key falls back to defaults");
        check(studio::key_bindings_valid(kb4), "action-clash stage ini still valid");
    }

    // [1c2] 布谷御环方向键（上 / 下 / 左 / 右）：默认 W / S / A / D；保存 / 读回；
    //       坏档（重复 / 与动作键冲突）整组回退默认
    {
        SettingsState s;
        KeyBindings kb;
        ManualAlign ma;
        check(kb.defense_get(studio::keys::DefenseUp) == 'W' &&
                  kb.defense_get(studio::keys::DefenseDown) == 'S' &&
                  kb.defense_get(studio::keys::DefenseLeft) == 'A' &&
                  kb.defense_get(studio::keys::DefenseRight) == 'D',
              "defense defaults are W / S / A / D");
        check(studio::key_bindings_valid(kb), "defense default bindings valid");
        kb.defense_set(studio::keys::DefenseUp, 'I');
        kb.defense_set(studio::keys::DefenseRight, 'O');
        check(studio::save_settings_ini(path, s, kb, ma), "save defense keys");
        SettingsState r;
        KeyBindings kb2;
        ManualAlign ma2;
        check(studio::load_settings_ini(path, r, kb2, ma2), "load defense keys back");
        check(kb2.defense_get(0) == 'I' && kb2.defense_get(1) == 'S' &&
                  kb2.defense_get(2) == 'A' && kb2.defense_get(3) == 'O',
              "defense keys round-trip through ini");

        FILE* f = _wfopen(path.c_str(), L"wb");
        const char* txt = "[keys]\r\ndefense_up=U\r\ndefense_down=U\r\ndefense_left=J\r\ndefense_right=K\r\n";
        std::fwrite(txt, 1, std::strlen(txt), f);
        std::fclose(f);
        SettingsState r2;
        KeyBindings kb3;
        ManualAlign ma3;
        check(studio::load_settings_ini(path, r2, kb3, ma3), "load duplicate defense keys");
        check(kb3.defense_get(0) == 'W' && kb3.defense_get(1) == 'S' &&
                  kb3.defense_get(2) == 'A' && kb3.defense_get(3) == 'D',
              "duplicate defense keys fall back to defaults");
        check(studio::key_bindings_valid(kb3), "bad defense ini still yields valid bindings");

        f = _wfopen(path.c_str(), L"wb");
        const char* txt2 = "[keys]\r\ndefense_up=SPACE\r\ndefense_down=S\r\ndefense_left=A\r\ndefense_right=D\r\n";
        std::fwrite(txt2, 1, std::strlen(txt2), f);
        std::fclose(f);
        SettingsState r3;
        KeyBindings kb4;
        ManualAlign ma4;
        check(studio::load_settings_ini(path, r3, kb4, ma4), "load defense key clashing action");
        check(kb4.defense_get(0) == 'W' && kb4.defense_get(1) == 'S' &&
                  kb4.defense_get(2) == 'A' && kb4.defense_get(3) == 'D',
              "defense key clashing action key falls back to defaults");
        check(studio::key_bindings_valid(kb4), "action-clash defense ini still valid");
    }

    // [1d] 全局判定窗口开关（[play] judge_rect）：默认关；保存 / 读回；非法值忽略
    {
        SettingsState s;
        KeyBindings kb;
        ManualAlign ma;
        check(!s.show_judge_rect, "judge rect default off");
        s.show_judge_rect = true;
        check(studio::save_settings_ini(path, s, kb, ma), "save judge_rect on");
        SettingsState r;
        KeyBindings kb2;
        ManualAlign ma2;
        check(studio::load_settings_ini(path, r, kb2, ma2) && r.show_judge_rect,
              "judge_rect=true round-trips");
        FILE* f = _wfopen(path.c_str(), L"wb");
        const char* txt = "[play]\r\njudge_rect=maybe\r\n";
        std::fwrite(txt, 1, std::strlen(txt), f);
        std::fclose(f);
        SettingsState r2;
        check(studio::load_settings_ini(path, r2, kb2, ma2) && !r2.show_judge_rect,
              "invalid judge_rect keeps default off");
        f = _wfopen(path.c_str(), L"wb");
        const char* txt2 = "[play]\r\njudge_rect=true\r\nhud=false\r\n";
        std::fwrite(txt2, 1, std::strlen(txt2), f);
        std::fclose(f);
        SettingsState r3;
        check(studio::load_settings_ini(path, r3, kb2, ma2) &&
                  r3.show_judge_rect && !r3.show_hud,
              "hand-edited judge_rect parsed with following keys");
    }

    // [1e] 严格数字解析：[target.1abc] 忽略；带尾随字符 / nan 的数值不覆盖默认；合法值正常读入
    {
        FILE* f = _wfopen(path.c_str(), L"wb");
        const char* txt =
            "[target.1abc]\r\n"
            "exe=bogus.exe\r\n"
            "[target.2]\r\n"
            "exe=two.exe\r\n"
            "[timing]\r\n"
            "visual_offset_ms=5ms\r\n"
            "judge_offset_ms=12\r\n"
            "[play]\r\n"
            "fold_keys=3x\r\n"
            "[align]\r\n"
            "manual=true\r\n"
            "client_w=1280\r\n"
            "client_h=12px\r\n"
            "cx0=nan\r\n"
            "cy=593.0\r\n"
            "spacing=113.64\r\n"
            "key_r=42.79\r\n";
        std::fwrite(txt, 1, std::strlen(txt), f);
        std::fclose(f);
        SettingsState r;
        KeyBindings kb;
        ManualAlign ma;
        check(studio::load_settings_ini(path, r, kb, ma), "load strict numeric ini");
        check(r.targets.size() == 1 && r.targets[0].exe == L"two.exe",
              "[target.1abc] ignored as invalid section number",
              std::to_string(r.targets.size()));
        check(r.visual_offset_ms == 0 && r.judge_offset_ms == 12,
              "strict int: trailing garbage keeps default, valid value parsed",
              std::to_string(r.visual_offset_ms) + "/" + std::to_string(r.judge_offset_ms));
        check(r.fold_keys == 7, "strict fold_keys: trailing garbage keeps default",
              std::to_string(r.fold_keys));
        check(!ma.valid, "strict align: invalid numeric values reject manual align");
    }

    // [2] 手改坏档：编号跳号 / 半截项 / 非法行，坏项忽略、其余保留、不整文件失败
    {
        FILE* f = _wfopen(path.c_str(), L"wb");
        const char* txt =
            "; hand edited\r\n"
            "[target.7]\r\n"
            "exe=seven.exe\r\n"
            "cls=UnityWndClass\r\n"
            "[target.2]\r\n"
            "exe=two.exe\r\n"
            "title=窗口二\r\n"
            "[target.9]\r\n"
            "name=只有名字没有匹配键\r\n"
            "garbage-line\r\n"
            "[play]\r\n"
            "judge=easy\r\n";
        std::fwrite(txt, 1, std::strlen(txt), f);
        std::fclose(f);

        SettingsState r;
        KeyBindings kb;
        ManualAlign ma;
        check(studio::load_settings_ini(path, r, kb, ma), "load hand-edited ini");
        check(r.targets.size() == 1, "half-empty target ignored, only latest valid kept",
              std::to_string(r.targets.size()));
        check(r.targets[0].exe == L"seven.exe",
              "highest section number (latest binding) wins");
        check(r.judge_mode == 1, "other sections still parsed after bad target");
    }

    // [3] 无目标列表：load 不误造目标；save 不写 [target.*] 段
    {
        FILE* f = _wfopen(path.c_str(), L"wb");
        const char* txt = "[play]\r\njudge=normal\r\n";
        std::fwrite(txt, 1, std::strlen(txt), f);
        std::fclose(f);
        SettingsState r;
        KeyBindings kb;
        ManualAlign ma;
        studio::load_settings_ini(path, r, kb, ma);
        check(r.targets.empty(), "absent target list stays empty");
        studio::save_settings_ini(path, r, kb, ma);
        FILE* g = _wfopen(path.c_str(), L"rb");
        std::string all;
        char buf[512]; size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, g)) > 0) all.append(buf, n);
        std::fclose(g);
        check(all.find("[target.") == std::string::npos, "no target section when list empty");
    }

    // [4] 键帽检测：装饰条带让奶白最多的行偏离圆心时仍能识别（回归：自动识别误报弦样本不足）
    {
        const int w = 2560, h = 1440;
        std::vector<uint32_t> px((size_t)w * h, 0x00203020u);
        const uint32_t cream = 0x00F1E9D8u;
        const float cx0 = 597.5f, spacing = 227.2f, cy = 1187.0f, r = 86.0f;
        auto put = [&](int x, int y) {
            if (x >= 0 && x < w && y >= 0 && y < h) px[(size_t)y * w + x] = cream;
        };
        for (int j = 0; j < 7; ++j) {
            const float cx = cx0 + spacing * (float)j;
            for (int y = (int)(cy - r); y <= (int)(cy + r); ++y) {
                const float dy = (float)y - cy;
                const float dx = std::sqrt(std::max(0.0f, r * r - dy * dy));
                for (int x = (int)(cx - dx); x <= (int)(cx + dx); ++x) put(x, y);
            }
        }
        // 圆心上方加一条独立奶白装饰带（不在键帽列上），让"最多奶白行"偏到 y≈1140
        for (int y = 1132; y <= 1148; ++y)
            for (int x = 0; x <= 380; ++x) put(x, y);
        tf::TargetGeom gg;
        gg.w = w; gg.h = h;
        std::string why;
        const bool ok = tf::detect_keys(px, gg, &why);
        check(ok, "detect keycaps with off-center best_y", why);
        if (ok) {
            check(std::fabs(gg.cy - cy) < 4.0f, "detected cy near circle centers",
                  std::to_string(gg.cy));
            check(std::fabs(gg.key_r - r) < 5.0f, "detected key radius",
                  std::to_string(gg.key_r));
            check(std::fabs(gg.spacing - spacing) < 4.0f, "detected lane spacing",
                  std::to_string(gg.spacing));
        }
    }

    // 公共严格浮点解析（设置文件与命令行共用）：十进制整串 + 首尾空白，拒绝十六进制浮点 /
    // inf / nan / 尾随字符；路径拆分同样走公共实现。
    {
        double v = 0.0;
        check(xg::parse_double_strict(L" 1.5 ", &v) && v == 1.5,
              "strict double: trim + decimal accepted", std::to_string(v));
        check(xg::parse_double_strict(L"-2e3", &v) && v == -2000.0,
              "strict double: exponent accepted", std::to_string(v));
        check(!xg::parse_double_strict(L"0x1p2", &v), "strict double: hex float rejected");
        check(!xg::parse_double_strict(L"1.5ms", &v), "strict double: trailing garbage rejected");
        check(!xg::parse_double_strict(L"inf", &v) && !xg::parse_double_strict(L"nan", &v),
              "strict double: inf / nan rejected");
        check(!xg::parse_double_strict(L"   ", &v), "strict double: blank rejected");

        int64_t i64 = 0;
        int i32 = 0;
        check(xg::parse_i64_strict(L" 42 ", &i64) && i64 == 42, "strict i64: trim + digits");
        check(xg::parse_i64_strict(L"-9000000000", &i64) && i64 == -9000000000LL,
              "strict i64: sign + 64-bit range accepted");
        check(xg::parse_i64_strict(L"9223372036854775807", &i64) &&
                  i64 == 9223372036854775807LL,
              "strict i64: INT64_MAX accepted");
        check(!xg::parse_i64_strict(L"9223372036854775808", &i64),
              "strict i64: overflow rejected");
        check(!xg::parse_i64_strict(L"12ms", &i64) && !xg::parse_i64_strict(L"0x10", &i64) &&
                  !xg::parse_i64_strict(L"-", &i64) && !xg::parse_i64_strict(L"  ", &i64),
              "strict i64: trailing garbage / hex / lone sign / blank rejected");
        check(xg::parse_int_strict(L"5", &i32) && i32 == 5, "strict int: in-range");
        check(!xg::parse_int_strict(L"2147483648", &i32) && !xg::parse_int_strict(L"1.5", &i32),
              "strict int: overflow and decimal rejected");

        check(xg::path_file_name(L"C:\\a\\b\\曲.xbgd") == L"曲.xbgd", "path_file_name strips dirs");
        check(xg::path_stem(L"C:\\a\\b\\曲.xbgd") == L"曲", "path_stem strips dir + ext");
        check(xg::path_stem(L"C:\\a\\b\\.hidden") == L".hidden", "path_stem keeps dotfile name");
        check(xg::path_parent(L"C:\\a\\b\\曲.xbgd") == L"C:\\a\\b", "path_parent strips file");
        check(xg::path_parent(L"曲.xbgd").empty(), "path_parent of bare name is empty");
    }

    return finish();
}

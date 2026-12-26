// test_target.cpp —— 目标窗口配置（settings.ini [target.*]）读写的自检
// 构建：build-test.bat。只覆盖不依赖窗口 / GDI 的数据层。
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "settings_store.h"
#include "target_finder.h"

using studio::SettingsState;
using studio::KeyBindings;
using studio::ManualAlign;
using studio::TargetEntry;

static int g_fail = 0;
static void check(bool ok, const char* what, const std::string& detail = std::string()) {
    if (ok) std::printf("  PASS  %s\n", what);
    else { std::printf("  FAIL  %s  %s\n", what, detail.c_str()); ++g_fail; }
}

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

    // [1b] 无轨接取三键（左移 / 右移 / 加速）：默认 ← → Shift；保存 / 读回；坏档（重复 / 与动作键冲突）回退默认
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

    std::printf("\n%s\n", g_fail == 0 ? "ALL PASS (0 failures)" : "FAILED");
    return g_fail ? 1 : 0;
}

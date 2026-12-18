// test_target.cpp —— 目标窗口配置（settings.ini [target.*]）读写的自检
// 构建：build-test.bat。只覆盖不依赖窗口 / GDI 的数据层。
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "settings_store.h"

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

    // [1] 写入多条目标 → 读回完全一致（含中文 / 类名 / 标题片段）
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
        check(r.targets.size() == 2, "invalid target skipped on save",
              std::to_string(r.targets.size()));
        check(r.targets[0].exe == L"target.exe" && r.targets[0].cls == L"UnityWndClass" &&
                  r.targets[0].name == L"目标游戏",
              "target[0] round-trips (exe/cls/name)");
        check(r.targets[1].exe == L"other.exe" && r.targets[1].title == L"别的游戏窗口",
              "target[1] round-trips (exe/title)");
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
        check(r.targets.size() == 2, "half-empty target ignored, valid kept",
              std::to_string(r.targets.size()));
        check(r.targets[0].exe == L"two.exe" && r.targets[1].exe == L"seven.exe",
              "targets sorted by section number");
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

    std::printf("\n%s\n", g_fail == 0 ? "ALL PASS (0 failures)" : "FAILED");
    return g_fail ? 1 : 0;
}

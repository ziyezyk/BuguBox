// test_auto_play.cpp —— 自动弹奏风险告知留痕（consent）与 [autoplay] ini 自检
// 构建：build-test.bat。只覆盖不依赖窗口 / GDI 的数据层。
#include <cstdio>
#include <string>

#include "settings_store.h"
#include "auto_play_notice.h"

using studio::SettingsState;
using studio::KeyBindings;
using studio::ManualAlign;
using studio::AutoPlayConsent;

static int g_fail = 0;
static void check(bool ok, const char* what, const std::string& detail = std::string()) {
    if (ok) std::printf("  PASS  %s\n", what);
    else { std::printf("  FAIL  %s  %s\n", what, detail.c_str()); ++g_fail; }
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

    std::printf("\n%s (%d failures)\n", g_fail == 0 ? "ALL PASS" : "FAILED", g_fail);
    return g_fail == 0 ? 0 : 1;
}

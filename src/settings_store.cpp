// settings_store.cpp —— settings.ini 读写实现（不依赖 GDI / 界面）
#include "settings_store.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwctype>
#include <string>
#include <vector>

namespace studio {
namespace {

// 写入 ini 单行值的清洗：换行 / 制表符 / 其它控制字符会破坏分行或注入新节，
// 换行统一替换成空格、其余控制字符剔除（窗口标题等外部字符串不可信）。
std::string ini_value(const std::wstring& w) {
    const std::string raw = xg::to_u8(w);
    std::string out;
    out.reserve(raw.size());
    for (unsigned char ch : raw) {
        if (ch == '\r' || ch == '\n' || ch == '\t') {
            out.push_back(' ');
            continue;
        }
        if (ch < 0x20 || ch == 0x7F) continue;
        out.push_back(static_cast<char>(ch));
    }
    return out;
}

std::wstring trim(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && (iswspace(s[a]) || s[a] == 0xFEFF)) ++a;
    while (b > a && iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::wstring lower(const std::wstring& s) {
    std::wstring o = s;
    for (auto& ch : o) ch = (wchar_t)towlower(ch);
    return o;
}

bool parse_bool(const std::wstring& v, bool* out) {
    const std::wstring l = lower(trim(v));
    if (l == L"1" || l == L"true" || l == L"on" || l == L"yes") { *out = true; return true; }
    if (l == L"0" || l == L"false" || l == L"off" || l == L"no") { *out = false; return true; }
    return false;
}

int clamp_ms(int v) {
    return std::max(-100, std::min(100, v));
}

std::vector<std::wstring> split_comma(const std::wstring& s) {
    std::vector<std::wstring> out;
    size_t a = 0;
    while (a <= s.size()) {
        size_t b = s.find(L',', a);
        if (b == std::wstring::npos) b = s.size();
        out.push_back(trim(s.substr(a, b - a)));
        if (b >= s.size()) break;
        a = b + 1;
    }
    return out;
}

constexpr size_t kMaxSettingsBytes = 1024 * 1024;   // settings.ini 上限 1MiB：异常大文件不读入

// 取当前 exe 的完整路径；缓冲区不够时逐步扩大（处理长路径截断），取不到返回空串。
std::wstring module_file_path() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = ::GetModuleFileNameW(nullptr, &buf[0], static_cast<DWORD>(buf.size()));
        if (n == 0) return std::wstring();
        if (n < buf.size()) {
            buf.resize(n);
            return buf;
        }
        if (buf.size() >= 32768) return std::wstring();   // 防御：异常循环
        buf.resize(buf.size() * 2);
    }
}

} // namespace

std::wstring default_settings_path() {
    const std::wstring p = module_file_path();
    const size_t pos = p.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return L"settings.ini";   // 取不到模块路径：退回当前目录
    return p.substr(0, pos) + L"\\settings.ini";
}

bool load_settings_ini(const std::wstring& path, SettingsState& s, KeyBindings& kb,
                       ManualAlign& ma) {
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return false;
    std::string text;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (text.size() + n > kMaxSettingsBytes) {
            fclose(f);
            return false;   // 异常大的文件：不读入，调用方保留默认设置
        }
        text.append(buf, n);
    }
    fclose(f);

    // [align] 先收集到临时变量，文件读完时整组校验通过才覆盖 ma，半截/坏档不生效。
    bool   ma_flag = false;
    int    ma_w = 0, ma_h = 0;
    float  ma_cx0 = 0.0f, ma_cy = 0.0f, ma_spacing = 0.0f, ma_key_r = 0.0f;
    bool   ma_have_cx0 = false, ma_have_cy = false, ma_have_sp = false, ma_have_r = false;

    // [target.N] 先收集到临时 map（按编号排序），读完再整体覆盖 s.targets。
    std::vector<std::pair<int, TargetEntry>> target_tmp;

    // [keys] horiz_f / horiz_j / one：先收集，读完整组校验后再采用（坏档保留默认）。
    bool h_seen[keys::GroupCount] = {false, false, false};
    bool h_ok[keys::GroupCount] = {false, false, false};
    int  h_keys[keys::GroupCount][keys::MaxGroupKeys] = {};
    int  h_count[keys::GroupCount] = {0, 0, 0};
    // [keys] brick_left / brick_right / brick_boost：无轨接取三键，先收集再整体校验
    bool b_seen[keys::BrickKeyCount] = {false, false, false};
    int  b_val[keys::BrickKeyCount] = {0, 0, 0};
    bool b_ok[keys::BrickKeyCount] = {false, false, false};
    // 旧版 restart 字段（现 play/pause）先暂存，读完整个 [keys] 再与最终 restart_song 比较，
    // 避免结果依赖文件里 restart 与 restart_song 的行顺序。
    bool pp_explicit = false;
    bool legacy_restart_seen = false;
    int  legacy_restart_vk = 0;

    std::wstring section;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        std::string line = text.substr(pos, eol - pos);
        pos = eol + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::wstring w = trim(xg::from_u8(line));
        if (w.empty() || w[0] == L';' || w[0] == L'#') continue;
        if (w.front() == L'[' && w.back() == L']') {
            section = lower(trim(w.substr(1, w.size() - 2)));
            continue;
        }
        const size_t eq = w.find(L'=');
        if (eq == std::wstring::npos) continue;      // 不是 key=value：跳过这一行
        const std::wstring key = lower(trim(w.substr(0, eq)));
        const std::wstring val = trim(w.substr(eq + 1));

        // [target.<n>]：编号段，逐项收集到 target_tmp（整组在文件末尾覆盖）
        if (section.compare(0, 7, L"target.") == 0) {
            const int idx = _wtoi(section.c_str() + 7);
            if (idx <= 0) continue;              // 编号从 1 开始
            TargetEntry* dst = nullptr;
            for (auto& kv : target_tmp)
                if (kv.first == idx) { dst = &kv.second; break; }
            if (!dst) {
                target_tmp.push_back({idx, TargetEntry{}});
                dst = &target_tmp.back().second;
            }
            if (key == L"name") dst->name = val;
            else if (key == L"exe") dst->exe = val;
            else if (key == L"title") dst->title = val;
            else if (key == L"cls") dst->cls = val;
            continue;
        }

        if (section == L"play") {
            if (key == L"judge") {
                const std::wstring lv = lower(val);
                if (lv == L"normal") s.judge_mode = 0;
                else if (lv == L"easy") s.judge_mode = 1;
            } else if (key == L"note_speed") {
                // 秒（十进制文本，如 2.4）；手改值宽松解析后夹取到 0.1–5.0 秒（十分之一秒整数）
                const std::wstring v = trim(val);
                wchar_t* end = nullptr;
                const double sec = wcstod(v.c_str(), &end);
                if (end && end != v.c_str() && *end == L'\0' && std::isfinite(sec)) {
                    // 先夹到 0.1–5.0 秒再取整，避免超大有限值（如 1e300）llround 溢出（UB）
                    const double clamped = std::max(0.1, std::min(5.0, sec));
                    const int tenths = (int)std::llround(clamped * 10.0);
                    s.note_speed = clamp_note_speed(tenths);
                }
            } else if (key == L"hud") {
                bool b = false;
                if (parse_bool(val, &b)) s.show_hud = b;
            } else if (key == L"panel") {
                bool b = false;
                if (parse_bool(val, &b)) s.show_panel = b;
            } else if (key == L"click_through") {
                bool b = false;
                if (parse_bool(val, &b)) s.click_through = b;
            } else if (key == L"auto_calibrate") {
                bool b = false;
                if (parse_bool(val, &b)) s.auto_calibrate = b;
            } else if (key == L"fold_keys") {
                const int foldN = _wtoi(val.c_str());
                if (foldN >= 1 && foldN <= keys::LaneCount) s.fold_keys = foldN;
            } else if (key == L"auto_play") {
                // 功能开关（闸一），与 [autoplay] 留痕分开存储；是否注入仍由 consent_valid 决定
                bool b = false;
                if (parse_bool(val, &b)) s.auto_play = b;
            }
        } else if (section == L"timing") {
            if (key == L"visual_offset_ms") s.visual_offset_ms = clamp_ms(_wtoi(val.c_str()));
            else if (key == L"judge_offset_ms") s.judge_offset_ms = clamp_ms(_wtoi(val.c_str()));
        } else if (section == L"editor") {
            if (key == L"show_track_preview") {
                bool b = false;
                if (parse_bool(val, &b)) s.show_track_preview = b;
            }
        } else if (section == L"keys") {
            if (key == L"lane") {
                const std::vector<std::wstring> toks = split_comma(val);
                if ((int)toks.size() == keys::LaneCount) {
                    int tmp[keys::LaneCount] = {};
                    bool ok = true;
                    for (int i = 0; i < keys::LaneCount; ++i) {
                        tmp[i] = key_from_token(toks[(size_t)i]);
                        if (!tmp[i] || !key_supported(tmp[i])) { ok = false; break; }
                    }
                    if (ok)
                        for (int i = 0; i < keys::LaneCount; ++i) kb.lane[i] = tmp[i];
                }
            } else if (key == L"horiz_f" || key == L"horiz_j" || key == L"one") {
                // 键组：2K F 轨（horiz_f，1..4 键）/ 2K J 轨（horiz_j，1..4 键）/ 1K（one，1..8 键），
                // 逗号分隔的受支持按键，组内不可重复
                const int g = (key == L"horiz_f") ? keys::Group2KF
                              : (key == L"horiz_j") ? keys::Group2KJ : keys::Group1K;
                h_seen[g] = true;
                h_ok[g] = false;
                const std::vector<std::wstring> toks = split_comma(val);
                if (!toks.empty() && toks.size() <= (size_t)keys::MaxGroupKeys) {
                    int tmp[keys::MaxGroupKeys] = {};
                    int cnt = 0;
                    bool ok = true;
                    for (const std::wstring& tok : toks) {
                        const int k = key_from_token(tok);
                        if (!k || !key_supported(k)) { ok = false; break; }
                        bool dup = false;
                        for (int j = 0; j < cnt; ++j)
                            if (tmp[j] == k) { dup = true; break; }
                        if (dup) { ok = false; break; }
                        tmp[cnt++] = k;
                    }
                    if (ok && cnt >= 1) {
                        for (int j = 0; j < cnt; ++j) h_keys[g][j] = tmp[j];
                        h_count[g] = cnt;
                        h_ok[g] = true;
                    }
                }
            } else if (key == L"brick_left" || key == L"brick_right" || key == L"brick_boost") {
                const int bi = (key == L"brick_left") ? keys::BrickLeft
                               : (key == L"brick_right") ? keys::BrickRight : keys::BrickBoost;
                b_seen[bi] = true;
                const int v = key_from_token(val);
                if (v && key_supported_brick(v)) {
                    b_val[bi] = v;
                    b_ok[bi] = true;
                } else {
                    b_ok[bi] = false;
                }
            } else if (key == L"play_pause") {
                const int v = key_from_token(val);
                if (v && key_supported(v)) {
                    kb.play_pause = v;
                    pp_explicit = true;
                }
            } else if (key == L"restart") {
                // restart 是上一版 ini 的旧名（那个键当时是「重新开始」即现在的播放 / 暂停），
                // 先暂存，读完整个 [keys] 再应用（若与新版 restart_song 同键则忽略，避免碰撞）。
                const int v = key_from_token(val);
                if (v && key_supported(v)) {
                    legacy_restart_vk = v;
                    legacy_restart_seen = true;
                }
            } else if (key == L"restart_song") {
                const int v = key_from_token(val);
                if (v && key_supported(v)) kb.restart = v;
            } else if (key == L"realign") {
                const int v = key_from_token(val);
                if (v && key_supported(v)) kb.realign = v;
            } else if (key == L"manual_align") {
                const int v = key_from_token(val);
                if (v && key_supported(v)) kb.manual_align = v;
            } else if (key == L"exit") {
                const int v = key_from_token(val);
                if (v && key_supported(v)) kb.exit = v;
            }
        } else if (section == L"align") {
            if (key == L"manual") {
                bool b = false;
                if (parse_bool(val, &b)) ma_flag = b;
            } else if (key == L"client_w") {
                ma_w = _wtoi(val.c_str());
            } else if (key == L"client_h") {
                ma_h = _wtoi(val.c_str());
            } else if (key == L"cx0") {
                ma_cx0 = (float)_wtof(val.c_str()); ma_have_cx0 = true;
            } else if (key == L"cy") {
                ma_cy = (float)_wtof(val.c_str()); ma_have_cy = true;
            } else if (key == L"spacing") {
                ma_spacing = (float)_wtof(val.c_str()); ma_have_sp = true;
            } else if (key == L"key_r") {
                ma_key_r = (float)_wtof(val.c_str()); ma_have_r = true;
            }
        } else if (section == L"autoplay") {
            // 授权留痕。四项都读到才可能是有效授权，最终由 consent_valid 校验。
            if (key == L"ack") {
                bool b = false;
                if (parse_bool(val, &b)) s.consent.granted = b;
            } else if (key == L"date") {
                s.consent.date = val;
            } else if (key == L"version") {
                s.consent.version = val;
            } else if (key == L"doc_hash") {
                s.consent.doc_hash = val;
            }
        }
    }
    // 旧版 restart 字段按播放 / 暂停兼容：显式 play_pause 优先，其余以最终 restart_song 为准。
    if (!pp_explicit && legacy_restart_seen && legacy_restart_vk != kb.restart)
        kb.play_pause = legacy_restart_vk;
    // 键组（2K F / J 轨各 1..4 键，1K 1..8 键）：只写其中一组时其余用默认值；整体校验
    // （每组 1..上限、组内不重复、两组 2K 之间不重复、1K 与 2K 可重叠、不与动作键冲突）
    // 通过才写入，任一坏档三组都保留默认，避免半截覆盖。
    if (h_seen[0] || h_seen[1] || h_seen[2]) {
        const KeyBindings def;
        int cand[keys::GroupCount][keys::MaxGroupKeys] = {};
        int cnt[keys::GroupCount] = {0, 0, 0};
        bool ok = true;
        for (int g = 0; g < keys::GroupCount; ++g) {
            if (h_seen[g]) {
                if (!h_ok[g]) { ok = false; break; }
                cnt[g] = h_count[g];
                for (int j = 0; j < cnt[g]; ++j) cand[g][j] = h_keys[g][j];
            } else {
                cnt[g] = def.group_count(g);
                for (int j = 0; j < cnt[g]; ++j) cand[g][j] = def.group_key(g, j);
            }
            if (cnt[g] < 1 || cnt[g] > def.group_max_keys(g)) ok = false;
        }
        if (ok) {
            for (int g = 0; g < keys::GroupCount && ok; ++g) {
                for (int j = 0; j < cnt[g] && ok; ++j) {
                    const int v = cand[g][j];
                    for (int j2 = j + 1; j2 < cnt[g] && ok; ++j2)
                        if (cand[g][j2] == v) ok = false;
                    // 只有 2K 两组之间互斥
                    if (g < keys::HorizLaneCount) {
                        const int other = (g == 0) ? 1 : 0;
                        for (int j2 = 0; j2 < cnt[other] && ok; ++j2)
                            if (cand[other][j2] == v) ok = false;
                    }
                    for (int a = keys::LaneCount; a < keys::Count && ok; ++a)
                        if (kb.get(a) == v) ok = false;
                }
            }
        }
        if (ok) {
            for (int g = 0; g < keys::GroupCount; ++g) {
                const int maxK = def.group_max_keys(g);
                for (int j = 0; j < maxK; ++j) kb.group_set(g, j, 0);
                for (int j = 0; j < cnt[g]; ++j) kb.group_set(g, j, cand[g][j]);
            }
        }
    }
    // 无轨接取三键（左移 / 右移 / 加速）：任一出现即整体校验（未写的取默认值）；
    // 要求受支持、互不重复、不与动作键冲突；坏档三键全部保留默认。
    if (b_seen[0] || b_seen[1] || b_seen[2]) {
        const KeyBindings def;
        int cand[keys::BrickKeyCount] = {def.brick_get(0), def.brick_get(1), def.brick_get(2)};
        bool ok = true;
        for (int b = 0; b < keys::BrickKeyCount; ++b) {
            if (!b_seen[b]) continue;
            if (!b_ok[b]) { ok = false; break; }
            cand[b] = b_val[b];
        }
        if (ok) {
            for (int b = 0; b < keys::BrickKeyCount && ok; ++b) {
                if (!key_supported_brick(cand[b])) ok = false;
                for (int b2 = b + 1; b2 < keys::BrickKeyCount && ok; ++b2)
                    if (cand[b2] == cand[b]) ok = false;
                for (int a = keys::LaneCount; a < keys::Count && ok; ++a)
                    if (kb.get(a) == cand[b]) ok = false;
            }
        }
        if (ok) {
            for (int b = 0; b < keys::BrickKeyCount; ++b) kb.brick_set(b, cand[b]);
        }
    }
    if (ma_flag && ma_have_cx0 && ma_have_cy && ma_have_sp && ma_have_r) {
        ManualAlign tmp;
        tmp.valid = true;
        tmp.client_w = ma_w;
        tmp.client_h = ma_h;
        tmp.cx0 = ma_cx0;
        tmp.cy = ma_cy;
        tmp.spacing = ma_spacing;
        tmp.key_r = ma_key_r;
        if (manual_align_valid(tmp)) ma = tmp;
    }
    // 目标列表：按编号排序，只收有效项（三者全空 = 半截坏档，忽略）。
    // 目标窗口只能绑定一个：旧配置里若残留多条，保留编号最大的那条（最后一次绑定）。
    if (!target_tmp.empty()) {
        std::sort(target_tmp.begin(), target_tmp.end(),
                  [](const std::pair<int, TargetEntry>& a, const std::pair<int, TargetEntry>& b) {
                      return a.first < b.first;
                  });
        std::vector<TargetEntry> loaded;
        for (const auto& kv : target_tmp)
            if (target_entry_valid(kv.second)) loaded.push_back(kv.second);
        s.targets.clear();
        if (!loaded.empty()) s.targets.push_back(loaded.back());
    }
    return true;
}

bool save_settings_ini(const std::wstring& path, const SettingsState& s, const KeyBindings& kb,
                       const ManualAlign& ma) {
    const std::wstring tmp = path + L".tmp";
    FILE* f = _wfopen(tmp.c_str(), L"wb");
    if (!f) return false;

    std::string lane;
    for (int i = 0; i < keys::LaneCount; ++i) {
        if (i) lane += ",";
        lane += xg::to_u8(key_token(kb.lane[i]));
    }

    fprintf(f, "; BuguBox settings (auto-generated; hand edits are fine and read on next launch)\r\n");
    fprintf(f, "[play]\r\n");
    fprintf(f, "judge=%s\r\n", s.judge_mode == 1 ? "easy" : "normal");
    fprintf(f, "note_speed=%.1f\r\n", note_speed_seconds(s.note_speed));
    fprintf(f, "hud=%s\r\n", s.show_hud ? "true" : "false");
    fprintf(f, "panel=%s\r\n", s.show_panel ? "true" : "false");
    fprintf(f, "click_through=%s\r\n", s.click_through ? "true" : "false");
    fprintf(f, "auto_calibrate=%s\r\n", s.auto_calibrate ? "true" : "false");
    fprintf(f, "auto_play=%s\r\n", s.auto_play ? "true" : "false");
    fprintf(f, "\r\n[timing]\r\n");
    fprintf(f, "visual_offset_ms=%d\r\n", s.visual_offset_ms);
    fprintf(f, "judge_offset_ms=%d\r\n", s.judge_offset_ms);
    fprintf(f, "\r\n[editor]\r\n");
    fprintf(f, "show_track_preview=%s\r\n", s.show_track_preview ? "true" : "false");
    fprintf(f, "\r\n[keys]\r\n");
    fprintf(f, "lane=%s\r\n", lane.c_str());
    for (int g = 0; g < keys::GroupCount; ++g) {
        std::string hg;
        const int n = kb.group_count(g);
        for (int j = 0; j < n; ++j) {
            if (j) hg += ",";
            hg += xg::to_u8(key_token(kb.group_key(g, j)));
        }
        fprintf(f, "%s=%s\r\n",
                g == keys::Group2KF ? "horiz_f" : (g == keys::Group2KJ ? "horiz_j" : "one"),
                hg.c_str());
    }
    fprintf(f, "brick_left=%s\r\n", xg::to_u8(key_token(kb.brick_get(keys::BrickLeft))).c_str());
    fprintf(f, "brick_right=%s\r\n", xg::to_u8(key_token(kb.brick_get(keys::BrickRight))).c_str());
    fprintf(f, "brick_boost=%s\r\n", xg::to_u8(key_token(kb.brick_get(keys::BrickBoost))).c_str());
    fprintf(f, "play_pause=%s\r\n", xg::to_u8(key_token(kb.play_pause)).c_str());
    fprintf(f, "restart_song=%s\r\n", xg::to_u8(key_token(kb.restart)).c_str());
    fprintf(f, "realign=%s\r\n", xg::to_u8(key_token(kb.realign)).c_str());
    fprintf(f, "manual_align=%s\r\n", xg::to_u8(key_token(kb.manual_align)).c_str());
    fprintf(f, "exit=%s\r\n", xg::to_u8(key_token(kb.exit)).c_str());
    fprintf(f, "\r\n[align]\r\n");
    fprintf(f, "manual=%s\r\n", ma.valid ? "true" : "false");
    if (ma.valid) {
        fprintf(f, "client_w=%d\r\n", ma.client_w);
        fprintf(f, "client_h=%d\r\n", ma.client_h);
        fprintf(f, "cx0=%.2f\r\n", ma.cx0);
        fprintf(f, "cy=%.2f\r\n", ma.cy);
        fprintf(f, "spacing=%.2f\r\n", ma.spacing);
        fprintf(f, "key_r=%.2f\r\n", ma.key_r);
    }
    // 目标窗口只绑定一个：跳过无效项（exe/title/cls 全空），多条时只写最后一条有效项。
    const TargetEntry* one_target = nullptr;
    for (const TargetEntry& t : s.targets)
        if (target_entry_valid(t)) one_target = &t;
    if (one_target) {
        fprintf(f, "\r\n[target.1]\r\n");
        fprintf(f, "name=%s\r\n", ini_value(one_target->name).c_str());
        fprintf(f, "exe=%s\r\n", ini_value(one_target->exe).c_str());
        fprintf(f, "title=%s\r\n", ini_value(one_target->title).c_str());
        fprintf(f, "cls=%s\r\n", ini_value(one_target->cls).c_str());
    }
    // 自动弹奏授权留痕 [autoplay]：撤销后 granted=false，只写 ack=false 并清空其它项。
    fprintf(f, "\r\n[autoplay]\r\n");
    fprintf(f, "ack=%s\r\n", s.consent.granted ? "true" : "false");
    if (s.consent.granted) {
        fprintf(f, "date=%s\r\n", ini_value(s.consent.date).c_str());
        fprintf(f, "version=%s\r\n", ini_value(s.consent.version).c_str());
        fprintf(f, "doc_hash=%s\r\n", ini_value(s.consent.doc_hash).c_str());
    }

    const bool ok = fflush(f) == 0 && !ferror(f);
    fclose(f);
    if (!ok) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

} // namespace studio

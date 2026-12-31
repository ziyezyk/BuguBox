// app_cli.inl —— app_main.cpp 节段实现：命令行键位覆盖与数值解析辅助
// 由 app_main.cpp 在匿名命名空间内 #include；与本编译单元共享全部内部状态，不单独编译。


// 解析毫秒偏移：必须整串是有限数字，夹紧到与设置页/设置文件一致的 ±100ms。
bool parse_ms_offset(const std::wstring& v, double* out) {
    if (v.empty()) return false;
    wchar_t* end = nullptr;
    const double d = std::wcstod(v.c_str(), &end);
    if (end == v.c_str() || *end != L'\0' || !std::isfinite(d)) return false;
    *out = std::max(-100.0, std::min(100.0, d));
    return true;
}

// 解析整串有限数字（用于速度等调试参数）；失败返回 false 并保持调用方默认值。
// 与设置文件共用 xg::parse_double_strict（拒绝十六进制浮点 / inf / nan / 尾随字符）。
using xg::parse_double_strict;

// 命令行键位覆盖：token 解析后走与设置页 / 自检同一真源 studio::bind_key_checked
// （支持性检查 → 同键早退 → key_bind_check 冲突规则 → 写回）。
// 无法识别（如 ENTER/ESC 调试 token）或与其它绑定冲突时只拒绝该项并提示，
// 不把整组键位作废回退默认（避免一个坏 token 让所有覆盖静默失效）。
bool cli_bind_target(studio::BindTarget t, const std::wstring& tok, bool (*supported)(int),
                     const wchar_t* label, const wchar_t* bind_label, const wchar_t* hint) {
    const int k = studio::key_from_token(tok);
    if (!k || !supported(k)) {
        cli_warn(L"布谷音盒: 忽略无法改绑的%ls「%ls」%ls\n", label, tok.c_str(), hint);
        return false;
    }
    const studio::BindAttempt a = studio::bind_key_checked(g_keys, t, k, supported);
    if (!a.ok) {
        if (a.check.code == studio::BindCheck::Code::Conflict) {
            cli_warn(L"布谷音盒: 忽略%ls「%ls」：%ls「%ls」\n", bind_label, tok.c_str(),
                     a.check.conflict_is_used ? L"已用于" : L"已绑定给", a.check.conflict.c_str());
        }
        return false;
    }
    return true;
}

bool cli_bind(int idx, const std::wstring& tok) {
    studio::BindTarget t;
    t.kind = (idx < studio::keys::LaneCount) ? studio::BindKind::Lane : studio::BindKind::Action;
    t.index = idx;
    return cli_bind_target(t, tok, studio::key_supported, L"按键", L"按键绑定",
                           studio::kKeyUnsupportedHint);
}

// 布谷接盘键位命令行覆盖（左移 / 右移 / 加速）：冲突规则与设置页 / 自检统一走 key_bind_check。
bool cli_bind_brick(int which, const std::wstring& tok) {
    studio::BindTarget t;
    t.kind = studio::BindKind::Brick;
    t.index = which;
    return cli_bind_target(t, tok, studio::key_supported_brick, L"布谷接盘按键", L"布谷接盘按键",
                           studio::kKeyUnsupportedBrickHint);
}

// 布谷传说键位命令行覆盖（左 / 上 / 右）：冲突规则与设置页 / 自检统一走 key_bind_check。
bool cli_bind_stage(int which, const std::wstring& tok) {
    studio::BindTarget t;
    t.kind = studio::BindKind::Stage;
    t.index = which;
    return cli_bind_target(t, tok, studio::key_supported, L"布谷传说按键", L"布谷传说按键",
                           studio::kKeyUnsupportedHint);
}

// 布谷御环方向键位命令行覆盖（上 / 下 / 左 / 右）：冲突规则与设置页 / 自检统一走 key_bind_check。
bool cli_bind_defense(int which, const std::wstring& tok) {
    studio::BindTarget t;
    t.kind = studio::BindKind::Defense;
    t.index = which;
    return cli_bind_target(t, tok, studio::key_supported, L"布谷御环按键", L"布谷御环按键",
                           studio::kKeyUnsupportedHint);
}

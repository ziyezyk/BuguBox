// update_check.h —— 启动时检查 GitHub Releases 是否有新版本
//
// 分两层：版本标签解析、比较与 releases/latest 响应提取是纯逻辑，可离线自检；
// 网络请求由后台线程调用 check_latest_release，动态加载系统自带的 winhttp.dll，
// 不新增链接依赖。网络失败 / 限流 / 响应异常一律返回 ok=false，界面保持
// 「当前已是最新版」，不弹窗、不阻塞主界面。
#pragma once

#include <string>

namespace studio {

struct UpdateCheckResult {
    bool ok = false;              // 成功取到合法版本号（不代表一定有新版本）
    bool has_update = false;      // 远端最新版本高于当前版本
    std::wstring latest_tag;      // 远端原始 tag_name（如 L"v0.7.4"）
    std::wstring error;           // 诊断信息（不展示给用户）
};

// 解析版本标签：可选前导 v/V，严格三段十进制数字 major.minor.patch，
// 不允许多余字符或后缀（如 -beta）。溢出或格式非法返回 false。
bool parse_version_tag(const std::wstring& tag, int* major, int* minor, int* patch);

// latest 是否严格高于 current；任一版本标签无法解析时返回 false。
bool is_newer_version(const std::wstring& current, const std::wstring& latest);

// 从 GitHub API releases/latest 的 JSON 中提取顶层 tag_name 并与当前版本比较。
// JSON 采用小型完整解析：跳过未知字段时会正确处理嵌套对象/数组与转义，
// body 中形如 "tag_name": "..." 的文本不会被误认。
UpdateCheckResult evaluate_latest_release_json(const std::string& json,
                                               const std::wstring& current_version);

// 同步访问 GitHub API（仅应在后台线程调用）；超时与错误都转成返回值，不抛异常。
UpdateCheckResult check_latest_release(const std::wstring& current_version);

} // namespace studio

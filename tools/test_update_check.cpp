// test_update_check.cpp —— 版本监测纯逻辑自检（版本标签 / 比较 / releases JSON 提取）
//
// 构建：build-test.bat；全部样本在代码里手工构造，不访问网络。
#include <cstdio>
#include <string>

#include "update_check.h"

using namespace studio;

static int g_fail = 0;

static void check(bool ok, const char* what) {
    if (ok) {
        std::printf("  PASS  %s\n", what);
    } else {
        std::printf("  FAIL  %s\n", what);
        ++g_fail;
    }
}

static bool same_tag(const UpdateCheckResult& r, const wchar_t* tag) {
    return r.latest_tag == tag;
}

int main() {
    // ---------------------------------------------------------------- 1. 版本标签解析
    std::printf("[1] version tag parsing\n");
    {
        int a = -1, b = -1, c = -1;
        check(parse_version_tag(L"0.7.3", &a, &b, &c) && a == 0 && b == 7 && c == 3,
              "plain 0.7.3");
        check(parse_version_tag(L"v0.7.3", &a, &b, &c) && a == 0 && b == 7 && c == 3,
              "v-prefixed v0.7.3");
        check(parse_version_tag(L"V1.2.10", &a, &b, &c) && a == 1 && b == 2 && c == 10,
              "uppercase V1.2.10");
        check(parse_version_tag(L"v0.10.0", &a, &b, &c) && a == 0 && b == 10 && c == 0,
              "numeric component 10");
        check(parse_version_tag(L"v10.0.0", &a, &b, &c) && a == 10, "major 10");
        check(parse_version_tag(L"v0.0.1", &a, &b, &c) && c == 1, "patch 1");

        check(!parse_version_tag(L"", &a, &b, &c), "reject empty");
        check(!parse_version_tag(L"v", &a, &b, &c), "reject bare v");
        check(!parse_version_tag(L"v0.7", &a, &b, &c), "reject 2 components");
        check(!parse_version_tag(L"v0.7.3.1", &a, &b, &c), "reject 4 components");
        check(!parse_version_tag(L"v0.7.3-beta", &a, &b, &c), "reject suffix -beta");
        check(!parse_version_tag(L"v0.7.3 ", &a, &b, &c), "reject trailing space");
        check(!parse_version_tag(L" v0.7.3", &a, &b, &c), "reject leading space");
        check(!parse_version_tag(L"v.7.3", &a, &b, &c), "reject missing major");
        check(!parse_version_tag(L"v0..3", &a, &b, &c), "reject empty minor");
        check(!parse_version_tag(L"v0.7.", &a, &b, &c), "reject empty patch");
        check(!parse_version_tag(L"v0.7.a", &a, &b, &c), "reject non-digit");
        check(!parse_version_tag(L"v-1.2.3", &a, &b, &c), "reject negative");
        check(!parse_version_tag(L"vv0.7.3", &a, &b, &c), "reject duplicate v");
        check(!parse_version_tag(L"0.7.3\n", &a, &b, &c), "reject newline");
        check(!parse_version_tag(L"v99999999999999999999.0.0", &a, &b, &c),
              "reject overflowing component");
    }

    // ---------------------------------------------------------------- 2. 版本比较
    std::printf("[2] newer-version comparison\n");
    {
        check(!is_newer_version(L"0.7.3", L"v0.7.3"), "same version is not newer");
        check(!is_newer_version(L"0.7.3", L"0.7.3"), "same without v");
        check(is_newer_version(L"0.7.3", L"v0.7.4"), "patch bump");
        check(is_newer_version(L"0.7.3", L"v0.8.0"), "minor bump");
        check(is_newer_version(L"0.7.3", L"v1.0.0"), "major bump");
        check(is_newer_version(L"0.7.3", L"0.8.0"), "tag without v prefix");
        check(!is_newer_version(L"0.7.3", L"v0.7.2"), "older patch");
        check(!is_newer_version(L"0.7.3", L"v0.6.9"), "older minor");
        check(is_newer_version(L"0.9.0", L"v0.10.0"), "numeric not lexicographic");
        check(!is_newer_version(L"0.9.0", L"v0.8.0"), "numeric not lexicographic (older)");
        check(!is_newer_version(L"dev", L"v0.8.0"), "invalid current -> no update");
        check(!is_newer_version(L"0.7.3", L"nightly"), "invalid latest -> no update");
        check(!is_newer_version(L"0.7.3", L"v0.7.3 "), "trailing space -> no update");
    }

    // ---------------------------------------------------------------- 3. JSON 提取
    std::printf("[3] releases/latest JSON extraction\n");
    {
        const std::string simple =
            "{\"tag_name\":\"v0.7.4\",\"html_url\":\"https://github.com/ziyezyk/BuguBox/"
            "releases/tag/v0.7.4\",\"draft\":false,\"prerelease\":false}";
        UpdateCheckResult r = evaluate_latest_release_json(simple, L"0.7.3");
        check(r.ok && r.has_update && same_tag(r, L"v0.7.4"), "simple newer release");

        r = evaluate_latest_release_json(simple, L"0.7.4");
        check(r.ok && !r.has_update && same_tag(r, L"v0.7.4"), "equal release -> no update");

        r = evaluate_latest_release_json(simple, L"0.8.0");
        check(r.ok && !r.has_update, "local newer than remote -> no update");

        // 真实响应形状：前置 body 里带转义引号与假 tag_name，嵌套 author / assets。
        const std::string realistic =
            "{\n"
            "  \"url\": \"https://api.github.com/repos/ziyezyk/BuguBox/releases/1\",\n"
            "  \"body\": \"修复若干问题，含文本 \\\"tag_name\\\": \\\"v9.9.9\\\" 与 "
            "\\\\u0034 转义\",\n"
            "  \"author\": {\"login\": \"ziyezyk\", \"id\": 370572019, \"site_admin\": false},\n"
            "  \"assets\": [{\"name\": \"BuguBox-v0.7.4-win64.zip\", \"size\": 647587, "
            "\"labels\": [], \"uploader\": {\"login\": \"ziyezyk\"}}],\n"
            "  \"draft\": false,\n"
            "  \"prerelease\": false,\n"
            "  \"tag_name\": \"v0.7.4\"\n"
            "}\n";
        r = evaluate_latest_release_json(realistic, L"0.7.3");
        check(r.ok && r.has_update && same_tag(r, L"v0.7.4"),
              "decoy tag inside body is ignored");

        // 真正的 tag_name 在最后、前面有大量未知字段（数组 / 对象 / 数字 / null / bool）。
        r = evaluate_latest_release_json(
            "{\"a\":[1,-2.5e3,true,false,null,{\"b\":[[]]}],\"c\":{},\"tag_name\":\"v0.7.4\"}",
            L"0.7.3");
        check(r.ok && r.has_update && same_tag(r, L"v0.7.4"), "unknown fields skipped");

        // \uXXXX 转义解码
        r = evaluate_latest_release_json("{\"tag_name\":\"v0.7.\\u0034\"}", L"0.7.3");
        check(r.ok && r.has_update && same_tag(r, L"v0.7.4"), "unicode escape in tag_name");

        // 草稿 / 预发布防御：即使 tag 更高也不提示更新
        r = evaluate_latest_release_json(
            "{\"tag_name\":\"v9.9.9\",\"draft\":true,\"prerelease\":false}", L"0.7.3");
        check(r.ok && !r.has_update, "draft release ignored");
        r = evaluate_latest_release_json(
            "{\"tag_name\":\"v9.9.9\",\"draft\":false,\"prerelease\":true}", L"0.7.3");
        check(r.ok && !r.has_update, "prerelease ignored");

        // 失败路径：均不得 ok
        r = evaluate_latest_release_json("", L"0.7.3");
        check(!r.ok, "empty response rejected");
        r = evaluate_latest_release_json("[]", L"0.7.3");
        check(!r.ok, "non-object JSON rejected");
        r = evaluate_latest_release_json("{\"tag_name\":\"v0.7.4\"", L"0.7.3");
        check(!r.ok, "truncated JSON rejected");
        r = evaluate_latest_release_json("{\"tag_name\":\"v0.7.4\"} extra", L"0.7.3");
        check(!r.ok, "trailing garbage rejected");
        r = evaluate_latest_release_json("{}", L"0.7.3");
        check(!r.ok, "missing tag_name rejected");
        r = evaluate_latest_release_json("{\"tag_name\":\"\"}", L"0.7.3");
        check(!r.ok, "empty tag_name rejected");
        r = evaluate_latest_release_json("{\"tag_name\":null}", L"0.7.3");
        check(!r.ok, "non-string tag_name rejected");
        r = evaluate_latest_release_json("{\"tag_name\":123}", L"0.7.3");
        check(!r.ok, "numeric tag_name rejected");
        r = evaluate_latest_release_json("{\"tag_name\":\"nightly\"}", L"0.7.3");
        check(!r.ok, "non-version tag rejected");
        r = evaluate_latest_release_json("{\"tag_name\":\"v0.7.4\",}", L"0.7.3");
        check(!r.ok, "trailing comma rejected");
        r = evaluate_latest_release_json("{\"x\": tru}", L"0.7.3");
        check(!r.ok, "malformed unknown field rejected");
        r = evaluate_latest_release_json("{\"x\": trueX}", L"0.7.3");
        check(!r.ok, "true with trailing word chars rejected");
        r = evaluate_latest_release_json("{\"tag_name\":\"v0.7.4\",\"draft\":falsey}", L"0.7.3");
        check(!r.ok, "draft false with trailing word chars rejected");
        r = evaluate_latest_release_json("{\"body\":\"\\uD800\"}", L"0.7.3");
        check(!r.ok, "lone surrogate rejected");

        // 嵌套深度上限（超过 64 层）
        std::string deep = "{\"x\":";
        for (int i = 0; i < 70; ++i) deep += "[";
        for (int i = 0; i < 70; ++i) deep += "]";
        deep += ",\"tag_name\":\"v0.7.4\"}";
        r = evaluate_latest_release_json(deep, L"0.7.3");
        check(!r.ok, "overly deep JSON rejected");
    }

    std::printf("\n%s (%d failures)\n", g_fail == 0 ? "ALL PASS" : "FAILED", g_fail);
    return g_fail == 0 ? 0 : 1;
}

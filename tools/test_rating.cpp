// test_rating.cpp —— 谱面评分规则与 ratings.txt 读写自检
#include <cstdio>
#include <string>
#include <vector>

#include <direct.h>

#include "chart_rating.h"
#include "score.h"

using namespace chart_rating;

static int g_fail = 0;
static void check(bool ok, const std::string& what, const std::string& detail = std::string()) {
    if (ok) std::printf("  PASS  %s\n", what.c_str());
    else { std::printf("  FAIL  %s  %s\n", what.c_str(), detail.c_str()); ++g_fail; }
}

static std::string acc_str(int p, int g, int o, int m) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "acc=%.3f%%", accuracy_from_counts(p, g, o, m));
    return buf;
}

int main() {
    std::printf("[1] 评分规则：金色 S / 银色 S / A / B / C\n");
    check(grade_from_counts(0, 0, 0, 0) == Grade::None, "no judged notes -> unrated");
    check(grade_from_counts(57, 0, 0, 0) == Grade::SGold, "all PERFECT -> gold S (57/57)");
    check(grade_from_counts(1, 0, 0, 0) == Grade::SGold, "single PERFECT -> gold S");

    // 全连（无 MISS）且 acc >= 95% → 银色 S
    check(grade_from_counts(9, 1, 0, 0) == Grade::SSilver,
          "full combo 1 GREAT rest PERFECT (acc 97%) -> silver S", acc_str(9, 1, 0, 0));
    check(grade_from_counts(19, 0, 1, 0) == Grade::SSilver,
          "full combo with 1 GOOD (acc 97%) -> silver S", acc_str(19, 0, 1, 0));
    check(grade_from_counts(5, 1, 0, 0) == Grade::SSilver,
          "silver S boundary: acc exactly 95% -> silver S", acc_str(5, 1, 0, 0));
    check(grade_from_counts(8, 2, 0, 0) == Grade::A,
          "full combo acc 94% below silver -> A", acc_str(8, 2, 0, 0));
    check(grade_from_counts(10, 0, 2, 0) == Grade::A,
          "full combo with GOODs acc 92% -> A", acc_str(10, 0, 2, 0));

    // 非全连即使 acc >= 95% 也不能拿银色 S
    check(grade_from_counts(19, 0, 0, 1) == Grade::A,
          "not full combo with acc 95% -> A (no silver S)", acc_str(19, 0, 0, 1));
    check(grade_from_counts(99, 0, 0, 1) == Grade::A,
          "1 MISS in 100 notes acc 99% -> A (no silver S)", acc_str(99, 0, 0, 1));

    // A / B / C 三档（按 acc：>=90 A、>=80 B、其余 C）
    check(grade_from_counts(9, 0, 0, 1) == Grade::A,
          "A boundary: acc exactly 90% -> A", acc_str(9, 0, 0, 1));
    check(grade_from_counts(8, 0, 0, 2) == Grade::B,
          "B boundary: acc exactly 80% -> B", acc_str(8, 0, 0, 2));
    check(grade_from_counts(6, 4, 0, 0) == Grade::B,
          "acc 88% (6 PERFECT 4 GREAT) -> B", acc_str(6, 4, 0, 0));
    check(grade_from_counts(7, 0, 0, 3) == Grade::C,
          "acc 70% -> C", acc_str(7, 0, 0, 3));
    check(grade_from_counts(0, 0, 0, 10) == Grade::C, "all MISS -> C");
    check(grade_from_counts(-3, 0, 0, 0) == Grade::None, "negative counts clamp to 0 -> unrated");

    std::printf("\n[2] 标签 / token / better\n");
    check(std::wstring(label(Grade::SGold)) == L"S" && std::wstring(label(Grade::SSilver)) == L"S" &&
              std::wstring(label(Grade::A)) == L"A" && std::wstring(label(Grade::B)) == L"B" &&
              std::wstring(label(Grade::C)) == L"C" && std::wstring(label(Grade::None)).empty(),
          "labels: S / S / A / B / C / empty");
    check(std::wstring(token(Grade::SGold)) == L"S_GOLD" &&
              std::wstring(token(Grade::SSilver)) == L"S_SILVER" &&
              std::wstring(token(Grade::A)) == L"A" && std::wstring(token(Grade::B)) == L"B" &&
              std::wstring(token(Grade::C)) == L"C" && std::wstring(token(Grade::None)).empty(),
          "tokens unique per grade");
    check(from_token("S_GOLD") == Grade::SGold && from_token("S_SILVER") == Grade::SSilver &&
              from_token("A") == Grade::A && from_token("B") == Grade::B &&
              from_token("C") == Grade::C,
          "token roundtrip");
    check(from_token("") == Grade::None && from_token("S") == Grade::None &&
              from_token("SS") == Grade::None && from_token("gold") == Grade::None,
          "unknown / ambiguous tokens -> None");
    check(better(Grade::SGold, Grade::SSilver) == Grade::SGold &&
              better(Grade::SSilver, Grade::SGold) == Grade::SGold &&
              better(Grade::C, Grade::None) == Grade::C &&
              better(Grade::A, Grade::B) == Grade::A,
          "better keeps higher grade (gold S > silver S > A > B > C > None)");

    std::printf("\n[3] 评分键（路径 → 文件主干）\n");
    check(key_from_path(L"charts\\小星星.xbgd") == L"小星星", "relative charts path");
    check(key_from_path(L"D:\\dir\\charts/我的 悲伤-2k.XBGD") == L"我的 悲伤-2k",
          "absolute path, mixed separators, uppercase ext");
    check(key_from_path(L"charts\\abc.mid") == L"abc", "other extension stripped");
    check(key_from_path(L"charts\\noext") == L"noext", "no extension kept as is");

    std::printf("\n[4] ratings.txt 读写（先读后写、只升不降、坏行/BOM 兼容）\n");
    const std::wstring dir = L".\\test_rating_tmp";
    _wmkdir(dir.c_str());
    _wunlink(ratings_path(dir).c_str());

    check(!record(dir, L"", Grade::A), "empty key rejected");
    check(!record(dir, L"小星星", Grade::None), "None grade rejected");
    check(record(dir, L"xiaoxingxing", Grade::A), "record first grade A");
    {
        std::string txt;
        check(xg::file_read_all(ratings_path(dir), txt) && txt == "xiaoxingxing\tA\n",
              "ratings.txt line format <key>\\t<token>");
    }
    check(record(dir, L"xiaoxingxing", Grade::SGold), "upgrade A -> gold S");
    check(record(dir, L"xiaoxingxing", Grade::C), "record lower grade does not downgrade");
    {
        auto list = load(dir);
        check(list.size() == 1 && lookup(list, L"xiaoxingxing") == Grade::SGold,
              "stored grade stays best (gold S)");
    }
    check(record(dir, L"折叠测试", Grade::SSilver), "record second chart (folded key)");
    {
        auto list = load(dir);
        check(list.size() == 2 && lookup(list, L"xiaoxingxing") == Grade::SGold &&
                  lookup(list, L"折叠测试") == Grade::SSilver && lookup(list, L"不存在") == Grade::None,
              "load returns both keys, lookup unknown -> None");
    }
    check(erase(dir, L"折叠测试"), "erase folded chart record");
    {
        auto list = load(dir);
        check(list.size() == 1 && lookup(list, L"折叠测试") == Grade::None,
              "erased key gone from ratings.txt");
    }
    check(erase(dir, L"不存在"), "erase missing key is a no-op success");

    // 容错：BOM、空行、CRLF、无 tab 坏行、重复键保留更高评分（不降级）、未知 token 跳过、键前后空白
    {
        std::string raw = "\xEF\xBB\xBF";
        raw += "\r\n";
        raw += "foo\tA\r\n";
        raw += "bad line without tab\n";
        raw += "\tB\n";
        raw += "bar\tNOPE\n";
        raw += " 小星星 \t S_GOLD \n";
        raw += "foo\tC\n";
        xg::file_write_all(ratings_path(dir), raw);
        auto list = load(dir);
        check(list.size() == 2 && lookup(list, L"foo") == Grade::A &&
                  lookup(list, L"小星星") == Grade::SGold,
              "load skips BOM/blank/bad lines, trims key/token, duplicate keeps better grade");
        check(lookup(list, L"bar") == Grade::None, "unknown token ignored");
    }
    _wunlink(ratings_path(dir).c_str());
    _wrmdir(dir.c_str());

    std::printf("\n%s (%d failures)\n", g_fail == 0 ? "ALL PASS" : "FAILED", g_fail);
    return g_fail == 0 ? 0 : 1;
}

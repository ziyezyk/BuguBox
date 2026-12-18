// chart_rating.cpp —— 谱面评分计算与 ratings.txt 读写
#include "chart_rating.h"

#include "score.h"

#include <algorithm>

namespace chart_rating {

namespace {

std::wstring trim_ws(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == L' ' || s[a] == L'\t' || s[a] == L'\r')) ++a;
    while (b > a && (s[b - 1] == L' ' || s[b - 1] == L'\t' || s[b - 1] == L'\r')) --b;
    return s.substr(a, b - a);
}

} // namespace

Grade grade_from_counts(int perfect, int great, int good, int miss) {
    if (perfect < 0) perfect = 0;
    if (great < 0) great = 0;
    if (good < 0) good = 0;
    if (miss < 0) miss = 0;
    const long long n = (long long)perfect + great + good + miss;
    if (n <= 0) return Grade::None;
    // 判定加权和（每音满分 10）：PERFECT 10、GREAT 7、GOOD 4、MISS 0，
    // acc% = sum * 10 / n；用整数比较避免 95 / 90 / 80 边界上的浮点误差。
    const long long sum = (long long)perfect * 10 + (long long)great * 7 + (long long)good * 4;
    if (miss == 0 && sum == n * 10) return Grade::SGold;          // acc == 100%
    if (miss == 0 && 2 * sum >= n * 19) return Grade::SSilver;    // acc >= 95%
    if (sum >= n * 9) return Grade::A;                            // acc >= 90%
    if (sum >= n * 8) return Grade::B;                            // acc >= 80%
    return Grade::C;
}

double accuracy_from_counts(int perfect, int great, int good, int miss) {
    if (perfect < 0) perfect = 0;
    if (great < 0) great = 0;
    if (good < 0) good = 0;
    if (miss < 0) miss = 0;
    const long long n = (long long)perfect + great + good + miss;
    if (n <= 0) return 0.0;
    const double hit = (double)perfect + (double)great * 0.7 + (double)good * 0.4;
    return hit / (double)n * 100.0;
}

const wchar_t* label(Grade g) {
    switch (g) {
    case Grade::SGold:
    case Grade::SSilver: return L"S";
    case Grade::A: return L"A";
    case Grade::B: return L"B";
    case Grade::C: return L"C";
    default: return L"";
    }
}

const wchar_t* token(Grade g) {
    switch (g) {
    case Grade::SGold: return L"S_GOLD";
    case Grade::SSilver: return L"S_SILVER";
    case Grade::A: return L"A";
    case Grade::B: return L"B";
    case Grade::C: return L"C";
    default: return L"";
    }
}

Grade from_token(const std::string& t) {
    if (t == "S_GOLD") return Grade::SGold;
    if (t == "S_SILVER") return Grade::SSilver;
    if (t == "A") return Grade::A;
    if (t == "B") return Grade::B;
    if (t == "C") return Grade::C;
    return Grade::None;
}

namespace {
int grade_rank(Grade g) {
    switch (g) {
    case Grade::SGold: return 5;
    case Grade::SSilver: return 4;
    case Grade::A: return 3;
    case Grade::B: return 2;
    case Grade::C: return 1;
    default: return 0;
    }
}
} // namespace

Grade better(Grade a, Grade b) { return grade_rank(a) >= grade_rank(b) ? a : b; }

std::wstring key_from_path(const std::wstring& path) {
    std::wstring f = path;
    const size_t slash = f.find_last_of(L"\\/");
    if (slash != std::wstring::npos) f = f.substr(slash + 1);
    if (xg::w_iends_with(f, L".xbgd")) return f.substr(0, f.size() - 5);
    const size_t dot = f.find_last_of(L'.');
    if (dot != std::wstring::npos) f = f.substr(0, dot);
    return f;
}

std::wstring ratings_path(const std::wstring& base_dir) {
    return base_dir + L"\\ratings.txt";
}

std::vector<std::pair<std::wstring, Grade>> load(const std::wstring& base_dir) {
    std::vector<std::pair<std::wstring, Grade>> out;
    if (base_dir.empty()) return out;
    std::string text;
    if (!xg::file_read_all(ratings_path(base_dir), text)) return out;
    if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB &&
        (unsigned char)text[2] == 0xBF)
        text.erase(0, 3);   // 跳过 UTF-8 BOM
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        const std::string line = text.substr(pos, eol - pos);
        pos = eol < text.size() ? eol + 1 : text.size();
        const size_t tab = line.rfind('\t');
        if (tab == std::string::npos) continue;
        const std::wstring key = trim_ws(xg::from_u8(line.substr(0, tab)));
        const std::string tok = xg::u8_trim(line.substr(tab + 1));
        if (key.empty() || tok.empty()) continue;
        const Grade g = from_token(tok);
        if (g == Grade::None) continue;
        bool found = false;
        for (auto& kv : out) {
            if (kv.first == key) {
                kv.second = better(kv.second, g);   // 同一 key 多行：保留更高评分，不降级
                found = true;
                break;
            }
        }
        if (!found) out.emplace_back(key, g);
    }
    return out;
}

Grade lookup(const std::vector<std::pair<std::wstring, Grade>>& list, const std::wstring& key) {
    if (key.empty()) return Grade::None;
    for (const auto& kv : list)
        if (kv.first == key) return kv.second;
    return Grade::None;
}

bool save(const std::wstring& base_dir,
          const std::vector<std::pair<std::wstring, Grade>>& list) {
    if (base_dir.empty()) return false;
    std::string out;
    for (const auto& kv : list) {
        if (kv.first.empty() || !rated(kv.second)) continue;
        out += xg::to_u8(kv.first);
        out += '\t';
        out += xg::to_u8(token(kv.second));
        out += '\n';
    }
    return xg::file_write_all(ratings_path(base_dir), out);
}

bool record(const std::wstring& base_dir, const std::wstring& key, Grade grade) {
    if (base_dir.empty() || key.empty() || !rated(grade)) return false;
    auto list = load(base_dir);
    for (auto& kv : list) {
        if (kv.first == key) {
            const Grade merged = better(kv.second, grade);
            if (merged == kv.second) return true;   // 已有更高 / 相同评分：保持不变，不重写文件
            kv.second = merged;
            return save(base_dir, list);
        }
    }
    list.emplace_back(key, grade);
    return save(base_dir, list);
}

bool erase(const std::wstring& base_dir, const std::wstring& key) {
    if (base_dir.empty() || key.empty()) return false;
    auto list = load(base_dir);
    const size_t before = list.size();
    list.erase(std::remove_if(list.begin(), list.end(),
                              [&](const std::pair<std::wstring, Grade>& kv) {
                                  return kv.first == key;
                              }),
               list.end());
    if (list.size() == before) return true;   // 本来就没有记录
    return save(base_dir, list);
}

} // namespace chart_rating

// key_fold.cpp —— 多键折叠核心（按单线按键频率生成音游谱型）
#include "key_fold.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <utility>

namespace xg {

bool valid_fold_keys(int n) {
    return n >= 1 && n <= kFullKeys;
}

int fold_key_offset(int n) {
    if (!valid_fold_keys(n)) return 0;
    return (kFullKeys - n + 1) / 2;          // 右偏居中：4k→2(D F J K)，1k→3(F)
}

int fold_hit_lanes(const int* hit, int cnt, int* out) {
    if (!hit || cnt <= 0 || !out) return 0;
    int out_cnt = 0;
    for (int i = 0; i < cnt; ++i) {
        const int lane = hit[i];
        if (lane < 0 || lane >= kFullKeys) continue;
        bool seen = false;
        for (int j = 0; j < out_cnt; ++j) {
            if (out[j] == lane) { seen = true; break; }
        }
        if (!seen) out[out_cnt++] = lane;
    }
    return out_cnt;
}

FoldPattern fold_pattern_for_ioi(int64_t ioi_us) {
    if (ioi_us <= kFoldAltIoiUs) return FoldPattern::Alt;
    if (ioi_us <= kFoldStairIoiUs) return FoldPattern::Stair;
    if (ioi_us <= kFoldJackIoiUs) return FoldPattern::Jack;
    return FoldPattern::Scatter;
}

const char* fold_pattern_name(FoldPattern p) {
    switch (p) {
    case FoldPattern::Alt:     return "交互";
    case FoldPattern::Stair:   return "楼梯";
    case FoldPattern::Jack:    return "纵连";
    case FoldPattern::Scatter: return "散键";
    }
    return "散键";
}

namespace {

// 确定性散列：只用来打破并列 / 让散键的轨选择不呆板，不引入随机状态。
uint32_t mix32(uint32_t x) {
    x += 0x9e3779b9u;
    x = (x ^ (x >> 16)) * 0x85ebca6bu;
    x = (x ^ (x >> 13)) * 0xc2b2ae35u;
    return x ^ (x >> 16);
}

struct Event {
    size_t  begin = 0;
    size_t  end   = 0;
    int64_t at    = 0;
};

// 单线按键序列 → 显示轨分配器：各谱型共享使用次数统计，选轨优先低负载轨。
class LaneAllocator {
public:
    explicit LaneAllocator(int n) : n_(n), usage_((size_t)n, 0) {}

    int emit(FoldPattern p, size_t seq) {
        if (n_ <= 1) {
            alt_left_ = 0;
            stair_left_ = 0;
            jack_left_ = 0;
            usage_[0]++;
            prev_ = 0;
            return 0;
        }
        int v = 0;
        switch (p) {
        case FoldPattern::Alt:
            stair_left_ = 0;
            jack_left_ = 0;
            v = emit_alt(seq);
            break;
        case FoldPattern::Stair:
            alt_left_ = 0;
            jack_left_ = 0;
            v = emit_stair(seq);
            break;
        case FoldPattern::Jack:
            alt_left_ = 0;
            stair_left_ = 0;
            v = emit_jack(seq);
            break;
        default:
            alt_left_ = 0;
            stair_left_ = 0;
            jack_left_ = 0;
            v = emit_scatter(seq);
            break;
        }
        usage_[(size_t)v]++;
        prev_ = v;
        return v;
    }

private:
    // 交互：在负载最低的一对显示轨之间来回交替。键对不要求相邻（如 D K、F K、D J 都行）；
    // 换键对时优先保留上一对里的一个轨、只动另一条轨（两轨全换代价更高，同对最次）；
    // 每 kFoldAltPairRun 个音换一次对，并列用确定性散列决定，形成变化的键对组合。
    int emit_alt(size_t seq) {
        if (alt_left_ <= 0 || alt_pair_a_ < 0 || alt_pair_b_ < 0) {
            int best_a = -1, best_b = -1;
            long long best_sum = LLONG_MAX;
            int best_kind = INT_MAX;
            uint32_t best_hash = UINT32_MAX;
            const bool prev_valid = alt_pair_a_ >= 0 && alt_pair_b_ >= 0;
            for (int a = 0; a < n_; ++a) {
                for (int b = a + 1; b < n_; ++b) {
                    const long long sum = (long long)usage_[(size_t)a] + usage_[(size_t)b];
                    int kind = 0;
                    if (prev_valid) {
                        const bool same = a == alt_pair_a_ && b == alt_pair_b_;
                        const bool shares = !same && prev_valid &&
                            (a == alt_pair_a_ || a == alt_pair_b_ ||
                             b == alt_pair_a_ || b == alt_pair_b_);
                        kind = same ? 2 : (shares ? 0 : 1);   // 只动一条轨 < 两轨全换 < 原对不动
                    }
                    const uint32_t h = mix32((uint32_t)seq * 2654435761u +
                                             (uint32_t)a * 2246822519u +
                                             (uint32_t)b * 3266489917u + 0x85ebca6bu);
                    const bool better = best_a < 0 || sum < best_sum ||
                        (sum == best_sum &&
                         (kind < best_kind || (kind == best_kind && h < best_hash)));
                    if (better) {
                        best_a = a;
                        best_b = b;
                        best_sum = sum;
                        best_kind = kind;
                        best_hash = h;
                    }
                }
            }
            alt_pair_a_ = best_a;
            alt_pair_b_ = best_b;
            // 同负载时用散列决定先落哪一轨，避免起手键总在左边
            int start = best_a, other = best_b;
            if (usage_[(size_t)best_b] < usage_[(size_t)best_a]) {
                start = best_b;
                other = best_a;
            } else if (usage_[(size_t)best_a] == usage_[(size_t)best_b]) {
                const uint32_t flip = mix32((uint32_t)seq * 374761393u +
                                            (uint32_t)best_a * 668265263u +
                                            (uint32_t)best_b * 2147483647u);
                if (flip & 1u) {
                    start = best_b;
                    other = best_a;
                }
            }
            alt_cur_ = start;
            alt_other_ = other;
            alt_left_ = kFoldAltPairRun;
        }
        const int v = alt_cur_;
        std::swap(alt_cur_, alt_other_);
        --alt_left_;
        return v;
    }

    // 楼梯：从任意键起步的顺/逆阶跑动。每 kFoldStairRun 个音重新规划一段：
    //   - 方向：升序（0→1→…→n-1）或降序；
    //   - 走法：周回（绕回起点，如 F J K F J K）或折返（触边弹回，如 F J K J F J）；
    //   - 轨集：全部 n 轨，或绕开当前负载最高的一轨（n≥4 时，如 D J K D J K）；
    //   - 起步键：任意键位（如从 F 起、从 J 起），不再固定从 D 走到 K 再回 D。
    // 选段时枚举候选走法，按「历史使用次数 + 本段占用」的平方和挑最均衡的一段，
    // 并列用确定性散列打破——既雨露均沾，又让起步键 / 方向 / 走法多变。
    int emit_stair(size_t seq) {
        if (stair_left_ <= 0 || stair_route_.empty()) {
            std::vector<int> best_route;
            int best_idx = 0, best_dir = 1;
            bool best_bounce = false;
            long long best_cost = LLONG_MAX;
            uint32_t best_hash = UINT32_MAX;
            std::vector<int> cand_seq;
            cand_seq.reserve(kFoldStairRun);

            std::vector<int> drops;
            drops.push_back(-1);
            if (n_ >= 4)
                for (int l = 0; l < n_; ++l) drops.push_back(l);

            for (size_t di = 0; di < drops.size(); ++di) {
                const int drop = drops[di];
                for (int desc_i = 0; desc_i < 2; ++desc_i) {
                    const bool desc = desc_i != 0;
                    std::vector<int> route;
                    if (!desc) {
                        for (int l = 0; l < n_; ++l)
                            if (l != drop) route.push_back(l);
                    } else {
                        for (int l = n_ - 1; l >= 0; --l)
                            if (l != drop) route.push_back(l);
                    }
                    const int m = (int)route.size();
                    if (m <= 0) continue;
                    for (int start = 0; start < m; ++start) {
                        // 周回（升序 / 降序各枚举一次）
                        evaluate_stair(route, start, 1, false, seq,
                                       di, desc, 0, best_route, best_idx, best_dir,
                                       best_bounce, best_cost, best_hash, cand_seq);
                        // 折返：升序轨表 + 初始方向 ±1 已覆盖全部折返序列
                        if (!desc && m >= 2) {
                            for (int d = -1; d <= 1; d += 2) {
                                evaluate_stair(route, start, d, true, seq,
                                               di, desc, d + 2, best_route, best_idx, best_dir,
                                               best_bounce, best_cost, best_hash, cand_seq);
                            }
                        }
                    }
                }
            }
            stair_route_ = best_route;
            stair_idx_ = best_idx;
            stair_dir_ = best_dir;
            stair_bounce_ = best_bounce;
            stair_left_ = kFoldStairRun;
        }
        const int m = (int)stair_route_.size();
        const int v = stair_route_[(size_t)stair_idx_];
        --stair_left_;
        if (m <= 1) {
            stair_left_ = 0;
        } else if (stair_bounce_) {
            stair_idx_ += stair_dir_;
            if (stair_idx_ >= m) {
                stair_dir_ = -1;
                stair_idx_ = m - 2;
            } else if (stair_idx_ < 0) {
                stair_dir_ = 1;
                stair_idx_ = 1;
            }
        } else {
            stair_idx_ = (stair_idx_ + 1) % m;
        }
        return v;
    }

    // 模拟一段楼梯候选并打分（只看本段 usage 增量；分数越低越均衡）。
    void evaluate_stair(const std::vector<int>& route, int start, int dir, bool bounce,
                        size_t seq, size_t plan_tag, bool desc, int dir_code,
                        std::vector<int>& best_route, int& best_idx, int& best_dir,
                        bool& best_bounce, long long& best_cost, uint32_t& best_hash,
                        std::vector<int>& cand_seq) {
        const int m = (int)route.size();
        if (m <= 0) return;
        cand_seq.clear();
        int idx = start, d = dir;
        for (int t = 0; t < kFoldStairRun; ++t) {
            cand_seq.push_back(route[(size_t)idx]);
            if (m <= 1) continue;
            if (bounce) {
                idx += d;
                if (idx >= m) {
                    d = -1;
                    idx = m - 2;
                } else if (idx < 0) {
                    d = 1;
                    idx = 1;
                }
            } else {
                idx = (idx + 1) % m;
            }
        }
        int delta[kFullKeys] = {};
        for (int v : cand_seq) delta[v]++;
        long long cost = 0;
        for (int l = 0; l < n_; ++l) {
            const long long u = (long long)usage_[(size_t)l] + delta[l];
            cost += u * u;
        }
        // 楼梯每步都换轨：跨段首音尽量别和上一个音落在同一轨
        if (n_ > 1 && prev_ >= 0 && cand_seq[0] == prev_) cost += 200;
        const uint32_t h = mix32((uint32_t)seq * 2246822519u +
                                 (uint32_t)(plan_tag + 1) * 73856093u +
                                 (uint32_t)(start + 1) * 19349663u +
                                 (uint32_t)(dir_code + 1) * 83492791u +
                                 (desc ? 1u : 0u) * 2654435761u);
        const bool better = cost < best_cost || (cost == best_cost && h < best_hash);
        if (better) {
            best_cost = cost;
            best_hash = h;
            best_route = route;
            best_idx = start;
            best_dir = dir;
            best_bounce = bounce;
        }
    }

    // 纵连：同一显示轨连按 kFoldJackRun 个音；一组结束后换到负载最低的另一轨。
    int emit_jack(size_t seq) {
        if (jack_left_ <= 0) {
            int best = 0;
            unsigned long long best_score = ULLONG_MAX;
            for (int l = 0; l < n_; ++l) {
                if (n_ > 1 && l == prev_) continue;     // 不把两组连成更长的纵连
                unsigned long long score = (unsigned long long)usage_[(size_t)l] * 10000ULL;
                if (l == jack_lane_) score += 400ULL;
                score += mix32((uint32_t)seq * 2654435761u +
                               (uint32_t)l * 2246822519u) & 0xFFu;
                if (score < best_score) {
                    best_score = score;
                    best = l;
                }
            }
            jack_lane_ = best;
            jack_left_ = kFoldJackRun;
        }
        const int v = jack_lane_;
        --jack_left_;
        return v;
    }

    // 散键：优先最低负载轨，避开同一轨与贴邻轨；并列用确定性散列决定。
    int emit_scatter(size_t seq) {
        int best = 0;
        unsigned long long best_score = ULLONG_MAX;
        for (int l = 0; l < n_; ++l) {
            if (n_ > 1 && l == prev_) continue;         // 散键不连续落同一轨
            unsigned long long score = (unsigned long long)usage_[(size_t)l] * 10000ULL;
            if (prev_ >= 0 && n_ >= 3) {
                const int dist = l > prev_ ? l - prev_ : prev_ - l;
                if (dist == 1) score += 120ULL;     // 散键尽量跳着走，不贴邻
            }
            score += mix32((uint32_t)seq * 2654435761u +
                           (uint32_t)l * 2246822519u) & 0xFFu;
            if (score < best_score) {
                best_score = score;
                best = l;
            }
        }
        return best;
    }

    int n_ = 1;
    std::vector<int> usage_;
    int prev_ = -1;

    int stair_left_ = 0;
    std::vector<int> stair_route_;
    int stair_idx_ = 0;
    int stair_dir_ = 1;
    bool stair_bounce_ = false;

    int alt_cur_ = -1;
    int alt_other_ = -1;
    int alt_pair_a_ = -1;
    int alt_pair_b_ = -1;
    int alt_left_ = 0;

    int jack_lane_ = -1;
    int jack_left_ = 0;
};

} // namespace

int fold_layout_notes(Note* notes, size_t count, int n) {
    if (!valid_fold_keys(n)) return -1;
    if (count == 0) return 0;
    if (!notes) return -1;   // 非空数组却给了空指针：不能当成功返回 0
    for (size_t i = 1; i < count; ++i)
        if (notes[i].at < notes[i - 1].at) return -1;   // 契约：notes 必须已按 at 升序

    // 把 7 级原始音谱看作一条按时间排列的单线按键流：同刻和弦（≤15ms）归为一个按键组。
    std::vector<Event> events;
    events.reserve(count);
    for (size_t i = 0; i < count;) {
        size_t j = i + 1;
        while (j < count && notes[j].at - notes[i].at <= kFoldChordUs) ++j;
        events.push_back({i, j, notes[i].at});
        i = j;
    }

    const int64_t kInf = INT64_MAX / 4;
    LaneAllocator alloc(n);
    const size_t m = events.size();
    for (size_t e = 0; e < m; ++e) {
        const int64_t prev_ioi = e > 0 ? events[e].at - events[e - 1].at : kInf;
        const int64_t next_ioi = e + 1 < m ? events[e + 1].at - events[e].at : kInf;
        const int64_t ioi = std::min(prev_ioi, next_ioi);
        const FoldPattern pattern =
            ioi >= kInf ? FoldPattern::Scatter : fold_pattern_for_ioi(ioi);
        const int view = alloc.emit(pattern, e);
        for (size_t k = events[e].begin; k < events[e].end; ++k) {
            notes[k].view = view;
            notes[k].merge_group = -1;
        }
    }
    return (int)count;
}

int fold_convert_chart(Chart& chart, int n) {
    if (!valid_fold_keys(n)) return -1;
    chart.sort_notes();
    if (fold_layout_notes(chart.notes.data(), chart.notes.size(), n) < 0) return -1;
    chart.fold_keys = n;
    chart.fold_horizontal = false;   // 横向布局由调用方在 2 键折叠后显式设置
    chart.event_mode = true;   // view / group 只能落进事件格式
    return (int)chart.notes.size();
}

int fold_normalize_views(Chart& chart) {
    if (chart.fold_keys < 1 || chart.fold_keys >= kFullKeys) return 0;
    const int n = chart.fold_keys;
    int fixed = 0;
    for (Note& note : chart.notes) {
        const int v = note_view(note);
        if (v >= 0 && v < n) continue;
        note.view = ((v % n) + n) % n;
        ++fixed;
    }
    return fixed;
}

int fold_next_group(const Note* notes, size_t count) {
    int max_id = -1;
    if (!notes) return 0;
    for (size_t i = 0; i < count; ++i)
        if (notes[i].merge_group > max_id) max_id = notes[i].merge_group;
    if (max_id >= 1000000) return -1;   // 防御异常组号加一溢出
    return max_id + 1;
}

std::vector<FoldUnit> fold_collect_units(const Note* notes, size_t count) {
    std::vector<FoldUnit> out;
    if (!notes || count == 0) return out;
    // notes 已按 at 升序；vector 以 group id 直接下标，空槽=未使用的组。
    // 防御：合法 group id 必须小于音符总数（解析层已校验），这里按上限截断，
    // 避免非法超大 id 触发巨量 resize；超界的成员按未合并处理。
    size_t cap = 0;
    for (size_t i = 0; i < count; ++i) {
        const Note& n = notes[i];
        if (!note_merged(n) || n.merge_group < 0) continue;
        const size_t g = static_cast<size_t>(n.merge_group);
        if (g < count && g + 1 > cap) cap = g + 1;
    }
    if (cap == 0) return out;
    out.resize(cap);
    for (size_t i = 0; i < count; ++i) {
        const Note& n = notes[i];
        if (!note_merged(n) || n.merge_group < 0) continue;
        const size_t g = static_cast<size_t>(n.merge_group);
        if (g >= cap) continue;
        FoldUnit& u = out[g];
        if (u.lanes.empty()) {
            u.view = note_view(n);
            u.group = static_cast<int>(g);
            u.at = n.at;
        }
        u.lanes.push_back(n.lane);
        u.ats.push_back(n.at);
        u.views.push_back(note_view(n));
        u.indices.push_back(i);
        u.end = std::max(u.end, n.at + n.hold);
    }
    return out;
}

namespace {

constexpr double kBrickNormSpeed = 1000.0 / kBrickTraverseSec;   // 盘子一端到另一端约 0.7s（归一化/秒）

struct BrickReflect {
    double x = 0.0;
    int dir = 1;
};

// 从 from 沿 dir 移动 step，越过 [0, 1000] 按边界折返（反射剩余距离）并反向
BrickReflect brick_reflect(double from, int dir, double step) {
    double x = from + (double)dir * step;
    int d = dir;
    for (int guard = 0; guard < 64; ++guard) {
        if (x > 1000.0) {
            x = 2000.0 - x;
            d = -d;
        } else if (x < 0.0) {
            x = -x;
            d = -d;
        } else {
            break;
        }
    }
    if (x < 0.0) x = 0.0;
    if (x > 1000.0) x = 1000.0;
    return {x, d};
}

// Shift 2 倍速可达距离（归一化）：reach(dt) = 2 × v × dt秒
double brick_reach(int64_t dt_us) {
    if (dt_us <= 0) return 0.0;
    return 2.0 * kBrickNormSpeed * (static_cast<double>(dt_us) / 1000000.0);
}

// 可达夹取：目标夹进 [prev - reach, prev + reach] ∩ [0, 1000]
double brick_clamp_reach(double raw, double prev, int64_t dt_us) {
    const double reach = brick_reach(dt_us);
    const double lo = std::max(0.0, std::min(1000.0, prev - reach));
    const double hi = std::max(0.0, std::min(1000.0, prev + reach));
    if (raw < lo) return lo;
    if (raw > hi) return hi;
    return raw;
}

int brick_round_x(double v) {
    if (v < 0.0) v = 0.0;
    if (v > 1000.0) v = 1000.0;
    int r = static_cast<int>(std::llround(v));
    if (r < 0) r = 0;
    if (r > 1000) r = 1000;
    return r;
}

} // namespace

int brick_auto_layout(Chart& chart) {
    std::vector<Note>& notes = chart.notes;
    if (notes.empty()) return 0;

    bool have_prev = false;
    bool prev_long = false;
    double prev_x = 0.0;
    int64_t prev_at = 0, prev_hold = 0;
    int dir = 1;
    std::vector<double> group_points;   // 上一组（或当前正在累积的组）的落点：长条按头、尾两点
    bool have_group = false;
    int group_notes = 0;                // 当前组已含音符数（含组头；达到上限后下一音强制开新组）

    for (size_t i = 0; i < notes.size(); ++i) {
        Note& n = notes[i];
        const int lane = std::max(0, std::min(kLaneCount - 1, n.lane));
        const bool has_prev_note = (i > 0);
        const int64_t ioi = has_prev_note ? n.at - notes[i - 1].at : 0;
        // 分组：首音、IOI > 300ms、或当前组已满上限（kBrickGroupMaxNotes）→ 新组头。
        // 上限存在的意义：按键频率很高的歌 IOI 极小、步长很小，若不封顶则整首歌都会落进同一组，
        // 只是一路小步横移撞边折返（左右折返单一形态）；封顶后每满 10 个音符按组头规则
        // （音级映射落点 + 组头方向）重新定位，形态会随音级/上一组分布变化。
        const bool head = !has_prev_note || ioi > kBrickGroupIoiUs || group_notes >= kBrickGroupMaxNotes;

        double raw = 0.0;
        if (head) {
            // 组头方向：1/2 → 右；6/7 → 左；3/4/5 → 看上一组落点在中线 500 左/右数量，向少侧，相等/无上一组 → 右
            if (lane <= 1) {
                dir = 1;
            } else if (lane >= 5) {
                dir = -1;
            } else if (has_prev_note && have_group) {
                int left = 0, right = 0;
                for (double px : group_points) {
                    if (px < 500.0) ++left;
                    else if (px > 500.0) ++right;
                }
                dir = (left < right) ? -1 : 1;
            } else {
                dir = 1;
            }
            group_points.clear();
            have_group = true;
            raw = static_cast<double>(lane) * 1000.0 / 6.0;
            group_notes = 1;
        } else {
            const double step = kBrickNormKeyWidth *
                                (static_cast<double>(ioi) / static_cast<double>(kBrickStepIoiUs));
            const BrickReflect r = brick_reflect(prev_x, dir, step);
            raw = r.x;
            dir = r.dir;
            ++group_notes;
        }

        double xh = raw;
        if (have_prev) {
            const int64_t dt = prev_long ? (n.at - (prev_at + prev_hold)) : (n.at - prev_at);
            xh = brick_clamp_reach(raw, prev_x, dt < 0 ? 0 : dt);
        }
        if (xh < 0.0) xh = 0.0;
        if (xh > 1000.0) xh = 1000.0;

        double xt = xh;
        if (n.hold > kLongHoldUs) {
            const double tstep = kBrickNormKeyWidth *
                                 (static_cast<double>(n.hold) / static_cast<double>(kBrickStepIoiUs));
            const BrickReflect r = brick_reflect(xh, dir, tstep);
            xt = brick_clamp_reach(r.x, xh, n.hold);
            dir = r.dir;                       // 尾部折返后组方向同步反向
            if (xt < 0.0) xt = 0.0;
            if (xt > 1000.0) xt = 1000.0;
            group_points.push_back(xh);
            group_points.push_back(xt);
        } else {
            group_points.push_back(xh);
        }

        n.x_head = brick_round_x(xh);
        n.x_tail = (n.hold > kLongHoldUs) ? brick_round_x(xt) : n.x_head;
        prev_x = (n.hold > kLongHoldUs) ? xt : xh;
        prev_long = n.hold > kLongHoldUs;
        prev_at = n.at;
        prev_hold = n.hold;
        have_prev = true;
    }
    return static_cast<int>(notes.size());
}

int stage_auto_layout(Chart& chart) {
    std::vector<Note>& notes = chart.notes;
    if (notes.empty()) return 0;

    int cnt[3] = {0, 0, 0};
    int last = -1;        // 上一音方向；-1 = 尚无
    int chain = 0;        // 当前纵连段已含音符数（含段头）

    // 新段头（含散键）：取当前累计最少的方向；并列时避开上一音方向（若还有别的候选），
    // 再按“从左/上一音方向的下一个方向开始，左→上→右循环”取第一个，结果完全确定。
    auto pick_dir = [&](int prev) -> int {
        const int m = std::min(cnt[0], std::min(cnt[1], cnt[2]));
        bool cand[3] = {cnt[0] == m, cnt[1] == m, cnt[2] == m};
        const int n_cand = (cand[0] ? 1 : 0) + (cand[1] ? 1 : 0) + (cand[2] ? 1 : 0);
        if (prev >= 0 && n_cand > 1) cand[prev] = false;
        for (int step = 1; step <= 3; ++step) {
            const int d = (prev + step + 3) % 3;   // prev=-1 时依次为 0,1,2
            if (cand[d]) return d;
        }
        return 0;
    };

    for (size_t i = 0; i < notes.size(); ++i) {
        Note& n = notes[i];
        const int64_t ioi = i > 0 ? notes[i].at - notes[i - 1].at : 0;
        int dir = last;
        const bool extend = i > 0 && ioi <= kStageChainIoiUs && chain < kStageChainMaxNotes;
        if (extend) {
            ++chain;               // 继续纵连：方向沿用段头
        } else {
            dir = pick_dir(last);  // 首音 / 散键 / 满 6 音后的新段头
            chain = 1;
        }
        n.view = dir;
        ++cnt[dir];
        last = dir;
    }
    return static_cast<int>(notes.size());
}

} // namespace xg

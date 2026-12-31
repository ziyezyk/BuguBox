// studio_model_editor.cpp —— 编谱器编辑内核、谱面转换与 MIDI / JSON 导入落盘
// 曲库 / 收藏评分 / 设置键位见 studio_model.cpp；共享辅助见 studio_model_internal.h。
#include "studio_model_internal.h"

namespace studio {
using namespace detail;

// ---------------------------------------------------------------- 编辑页（编谱器内核）

namespace {
constexpr int kEditorUndoMax = 200;
constexpr int64_t kInsertGapUs = 94000;   // 插入默认间隔 94ms（样本中位数）
constexpr size_t kMaxTitleChars = 64;     // 谱名上限（宽字符数），避免标题撑破头部与卡片
} // namespace

const wchar_t* StudioModel::editor_plain_edit_denied() const {
    if (!editor_loaded_) return L"";
    if (editor_is_folded()) return kFoldedEditDenied;
    if (editor_is_brick()) return kBrickEditDenied;
    if (editor_is_defense()) return kDefenseEditDenied;
    return nullptr;
}

void StudioModel::apply_edit(const EditorEdit& e, bool forward) {
    invalidate_editor_rows();
    auto& notes = editor_chart_.notes;
    switch (e.kind) {
    case EditorEdit::Insert:
        if (forward) {
            notes.insert(notes.begin() + (long long)e.idx, e.note);
            if (e.delta != 0) {
                for (size_t i = e.idx + 1; i < notes.size(); ++i) notes[i].at += e.delta;
            }
        } else {
            if (e.delta != 0) {
                for (size_t i = e.idx + 1; i < notes.size(); ++i) notes[i].at -= e.delta;
            }
            notes.erase(notes.begin() + (long long)e.idx);
        }
        break;
    case EditorEdit::Remove:
        if (forward) notes.erase(notes.begin() + (long long)e.idx);
        else notes.insert(notes.begin() + (long long)e.idx, e.note);
        break;
    case EditorEdit::SetHold:
        notes[e.idx].hold = forward ? e.hold_after : e.note.hold;
        break;
    case EditorEdit::SetAt:
        notes[e.idx].at = forward ? e.at_after : e.note.at;
        break;
    case EditorEdit::ShiftTail:
        // 平移量在提交前已按 [0, kMaxTimelineUs] 夹紧，这里不再单独夹 at：夹紧会使撤销
        // 时统一的 -delta 无法还原原始时间戳（负向平移后无法回到原位）。
        for (size_t i = e.idx; i < notes.size(); ++i)
            notes[i].at += forward ? e.delta : -e.delta;
        break;
    case EditorEdit::SetMeta:
        if (e.scale_meta) {
            // 改 BPM 连带缩放了全部时值：整谱还原，避免浮点往返误差累积。
            editor_chart_ = forward ? e.after : e.before;
            imported_raw_ = forward ? e.raw_after : e.raw_before;
            has_raw_ = forward ? e.has_raw_after : e.has_raw_before;
            imported_raw_step_ = forward ? e.raw_step_after : e.raw_step_before;
            imported_raw_event_mode_ = forward ? e.raw_event_after : e.raw_event_before;
        } else {
            editor_chart_.bpm = forward ? e.bpm_after : e.bpm_before;
            editor_chart_.step = forward ? e.step_after : e.step_before;
        }
        break;
    case EditorEdit::SetTitle:
        editor_chart_.title = xg::to_u8(forward ? e.title_after : e.title_before);
        break;
    case EditorEdit::SetInstrument:
        editor_chart_.instrument = forward ? e.instrument_after : e.instrument_before;
        break;
    case EditorEdit::SetDifficulty:
        editor_chart_.difficulty = forward ? e.difficulty_after : e.difficulty_before;
        break;
    case EditorEdit::SetX:
        if (e.idx < notes.size()) {
            notes[e.idx].x_head = forward ? e.x_head_after : e.x_head_before;
            notes[e.idx].x_tail = forward ? e.x_tail_after : e.x_tail_before;
        }
        break;
    case EditorEdit::Load: {
        const bool was_in_fold = editor_is_folded() || editor_is_brick() || editor_is_defense();
        editor_chart_ = forward ? e.after : e.before;
        const bool now_in_fold = editor_is_folded() || editor_is_brick() || editor_is_defense();
        if (now_in_fold != was_in_fold) {
            // 折叠谱 / 布谷接盘 ↔ 普通谱：曲库筛选与折叠状态同步归位，
            // 避免还原后仍停在折叠库，或撤销回折叠态却留在「全部」。
            if (now_in_fold) {
                filter_ = Filter::Folded;
                if (fold_type_ != 0 && !fold_type_matches_chart(fold_type_, editor_chart_))
                    fold_type_ = 0;
            } else {
                filter_ = Filter::All;
                fold_type_ = 0;
            }
            rebuild_visible();
        }
        break;
    }
    }
}

void StudioModel::commit_edit(const EditorEdit& e) {
    apply_edit(e, true);
    undo_.push_back(e);
    if ((int)undo_.size() > kEditorUndoMax) undo_.erase(undo_.begin());
    redo_.clear();
    editor_dirty_ = true;
}

const std::vector<StudioModel::EditorViewRow>& StudioModel::editor_view_rows() const {
    if (!editor_rows_valid_) {
        editor_rows_cache_ = build_editor_rows(editor_chart_);
        editor_rows_valid_ = true;
    }
    return editor_rows_cache_;
}

int StudioModel::editor_view_row_of_note(int note_idx) const {
    const int n = (int)editor_chart_.notes.size();
    if (note_idx < 0 || note_idx >= n) return -1;
    const auto rows = editor_view_rows();
    const int g = editor_chart_.notes[(size_t)note_idx].merge_group;
    for (int r = 0; r < (int)rows.size(); ++r) {
        if (rows[(size_t)r].note == note_idx) return r;
        if (g >= 0 && rows[(size_t)r].group == g) return r;
    }
    return -1;
}

void StudioModel::editor_normalize_selection() {
    const int nr = (int)editor_view_rows().size();
    if (nr <= 0) {
        editor_row = 0;
        editor_selected.clear();
        return;
    }
    editor_row = std::max(0, std::min(nr - 1, editor_row));
    std::vector<int> sel;
    sel.reserve(editor_selected.size() + 1);
    for (int r : editor_selected)
        if (r >= 0 && r < nr) sel.push_back(r);
    // 折叠谱的多选集合只由右侧多选区维护，不把选择框所在行自动加入；普通谱保持当前行必选中。
    if (!editor_is_folded()) sel.push_back(editor_row);
    std::sort(sel.begin(), sel.end());
    sel.erase(std::unique(sel.begin(), sel.end()), sel.end());
    editor_selected.swap(sel);
}

void StudioModel::editor_reset_selection_to_active() {
    const int nr = (int)editor_view_rows().size();
    if (nr <= 0) {
        editor_row = 0;
        editor_selected.clear();
        return;
    }
    editor_row = std::max(0, std::min(nr - 1, editor_row));
    if (editor_is_folded()) editor_selected.clear();
    else editor_selected.assign(1, editor_row);
}

bool StudioModel::editor_is_selected(int row) const {
    if (row < 0) return false;
    for (int r : editor_selected)
        if (r == row) return true;
    return false;
}

void StudioModel::editor_ensure_visible(int rows_visible) {
    const int n = (int)editor_view_rows().size();
    if (n <= 0) {
        editor_row = 0;
        editor_selected.clear();
        editor_scroll = 0;
        return;
    }
    if (rows_visible < 1) rows_visible = 1;
    editor_normalize_selection();
    if (editor_scroll > editor_row) editor_scroll = editor_row;
    if (editor_row >= editor_scroll + rows_visible) editor_scroll = editor_row - rows_visible + 1;
    const int max_scroll = n > rows_visible ? n - rows_visible : 0;
    if (editor_scroll > max_scroll) editor_scroll = max_scroll;
    if (editor_scroll < 0) editor_scroll = 0;
}

void StudioModel::editor_select_row(int idx) {
    const int nr = (int)editor_view_rows().size();
    if (nr <= 0) {
        editor_row = 0;
        editor_selected.clear();
        return;
    }
    editor_row = std::max(0, std::min(nr - 1, idx));
    editor_selected.assign(1, editor_row);
    preview_seek_to_row(editor_row);
}

void StudioModel::editor_focus_row(int idx) {
    const int nr = (int)editor_view_rows().size();
    if (nr <= 0) {
        editor_row = 0;
        editor_selected.clear();
        return;
    }
    editor_row = std::max(0, std::min(nr - 1, idx));
    editor_selected.clear();             // 点中区：移动选择框并清空多选集合（该行不自动加入）
    preview_seek_to_row(editor_row);
}

// 由轨道预览音符反查事件表：行为与点击事件表整行一致（普通谱单选该行、
// 折叠谱移动选择框并清空多选），但不调用 preview_seek_to_row，避免画面跳动。
void StudioModel::editor_reveal_row(int row, int rows_visible) {
    const int nr = (int)editor_view_rows().size();
    if (nr <= 0) {
        editor_row = 0;
        editor_selected.clear();
        editor_scroll = 0;
        return;
    }
    editor_row = std::max(0, std::min(nr - 1, row));
    if (editor_is_folded()) editor_selected.clear();
    else editor_selected.assign(1, editor_row);
    if (rows_visible < 1) rows_visible = 1;
    // 选中行尽量贴到可视区顶部；靠近末尾时夹到最后一页，避免下方出现空白
    const int max_scroll = std::max(0, nr - rows_visible);
    editor_scroll = std::min(editor_row, max_scroll);
    if (editor_scroll < 0) editor_scroll = 0;
}

std::wstring StudioModel::editor_toggle_select(int row) {
    if (!editor_loaded_) return L"请先打开谱面";
    if (!editor_is_folded()) return L"普通 7 键谱为单选，仅折叠谱支持多选合并";
    const int nr = (int)editor_view_rows().size();
    if (nr <= 0) return L"谱面还没有音符";
    if (row < 0 || row >= nr) return L"没有选中的音符";
    std::vector<int> sel;
    for (int r : editor_selected)
        if (r >= 0 && r < nr) sel.push_back(r);
    std::sort(sel.begin(), sel.end());
    sel.erase(std::unique(sel.begin(), sel.end()), sel.end());
    const auto it = std::find(sel.begin(), sel.end(), row);
    if (it != sel.end()) sel.erase(it);   // 再点一次取消选中（允许清空多选集合）
    else {
        sel.push_back(row);
        std::sort(sel.begin(), sel.end());
    }
    editor_selected.swap(sel);
    editor_row = row;                     // 选择框跟随点击行；选中集合与选择框互不绑定
    preview_seek_to_row(editor_row);
    return std::wstring();
}

void StudioModel::editor_step_row(int delta, int rows_visible) {
    const int nr = (int)editor_view_rows().size();
    if (nr <= 0) return;
    editor_row = std::max(0, std::min(nr - 1, editor_row + delta));
    // 折叠谱 ↑↓ 只移动选择框，不改右侧多选集合；普通谱保持单选该行。
    if (!editor_is_folded()) editor_selected.assign(1, editor_row);
    editor_ensure_visible(rows_visible);
    preview_seek_to_row(editor_row);
}

void StudioModel::editor_set_field(int field) {
    editor_field = std::max(0, std::min(2, field));
}

void StudioModel::editor_choose_column(int col) {
    if (col >= 2 && col <= 4) editor_field = col - 2;
}

void StudioModel::editor_scroll_by(int delta_rows, int rows_visible) {
    const int n = (int)editor_view_rows().size();
    if (rows_visible < 1) rows_visible = 1;
    const int max_scroll = n > rows_visible ? n - rows_visible : 0;
    editor_scroll = std::max(0, std::min(max_scroll, editor_scroll + delta_rows));
}

std::wstring StudioModel::editor_insert_lane(int lane, int rows_visible) {
    if (const wchar_t* deny = editor_plain_edit_denied()) return deny;
    if (lane < 0 || lane >= xg::kLaneCount) return std::wstring();
    xg::Note n;
    n.lane = lane;
    n.hold = xg::kTapHoldUs;

    EditorEdit e;
    const auto rows = editor_view_rows();
    if (rows.empty()) {
        n.at = 0;
        e.kind = EditorEdit::Insert;
        e.idx = 0;
        e.note = n;
        commit_edit(e);
        editor_row = 0;
        editor_selected.assign(1, 0);
        editor_ensure_visible(rows_visible);
        return L"插入音符 1（" + lane_label(lane) + L"）";
    }
    const int cur = std::max(0, std::min((int)rows.size() - 1, editor_row));
    const EditorViewRow& cr = rows[(size_t)cur];
    n.at = cr.end + kInsertGapUs;
    if (!xg::note_time_in_range(n.at, n.hold))
        return L"已达到时间轴上限（10 小时），无法在末尾继续插入音符";
    const size_t pos = (size_t)cr.last_note + 1;
    int64_t tail_shift = 0;
    if (pos < editor_chart_.notes.size()) {
        const int64_t need = n.at + n.hold + kInsertGapUs;
        if (need > editor_chart_.notes[pos].at) tail_shift = need - editor_chart_.notes[pos].at;
        // 后移也不得把尾部任一音符推过 10 小时上限
        if (tail_shift > 0 &&
            tail_shift > xg::kMaxTimelineUs - tail_end_from(editor_chart_.notes, pos))
            return L"已达到时间轴上限（10 小时），无法在末尾继续插入音符";
    }
    e.kind = EditorEdit::Insert;
    e.idx = pos;
    e.note = n;
    e.delta = tail_shift;
    commit_edit(e);
    editor_row = cur + 1;   // 新音显示在所选行之后
    editor_selected.assign(1, editor_row);
    editor_ensure_visible(rows_visible);
    return L"插入音符 " + std::to_wstring(editor_row + 1) + L"（" + lane_label(lane) + L"）";
}

std::wstring StudioModel::editor_delete(int rows_visible) {
    if (const wchar_t* deny = editor_plain_edit_denied()) return deny;
    const auto rows = editor_view_rows();
    if (rows.empty()) return L"没有可删除的音符";
    const int cur = std::max(0, std::min((int)rows.size() - 1, editor_row));
    if (rows[(size_t)cur].group >= 0) return L"合并单元请先「拆分单元」再删除";
    const size_t i = (size_t)rows[(size_t)cur].note;
    EditorEdit e;
    e.kind = EditorEdit::Remove;
    e.idx = i;
    e.note = editor_chart_.notes[i];
    commit_edit(e);
    const int nr = (int)editor_view_rows().size();
    editor_row = nr > 0 ? std::min(cur, nr - 1) : 0;
    if (nr > 0) editor_selected.assign(1, editor_row);
    else editor_selected.clear();
    editor_ensure_visible(rows_visible);
    return L"已删除第 " + std::to_wstring(cur + 1) + L" 个音符";
}

std::wstring StudioModel::editor_set_value_us(int row, int field, int64_t us, int rows_visible) {
    if (const wchar_t* deny = editor_plain_edit_denied()) return deny;
    const auto rows = editor_view_rows();
    if (rows.empty()) return L"没有可调整的音符";
    const int ridx = std::max(0, std::min((int)rows.size() - 1, row));
    if (rows[(size_t)ridx].group >= 0) return L"合并单元请先「拆分单元」再改时值";
    const size_t i = (size_t)rows[(size_t)ridx].note;
    const int n = (int)editor_chart_.notes.size();
    const xg::Note& note = editor_chart_.notes[i];
    const wchar_t* names[3] = {L"起始", L"按下", L"间隔"};

    constexpr int64_t kMinHoldUs = 20000;
    constexpr int64_t kMaxValueUs = 3600000000LL;   // 单值上限 1 小时，防止误输入爆表
    if (field == 2) {
        const int64_t gap = (ridx + 1 < (int)rows.size())
                                ? rows[(size_t)ridx + 1].at - rows[(size_t)ridx].end
                                : -1;
        if (gap == -1) return L"最后一个音没有「间隔」";
        int64_t target = std::max<int64_t>(0, std::min(kMaxValueUs, us));
        const int64_t want = target;
        int64_t d = target - gap;
        // 后续音符整体平移量在编辑期就按时间轴上限夹紧（最早不早于 0、最晚结束不超过 10 小时），
        // 这样应用时无需再做 0 夹紧，撤销直接反向平移 delta 即可精确还原。
        // 平移起点取「下一显示行」首音的真实下标，而不是 i + 1：折叠谱若出现非连续的
        // merge_group（手改 .xbgd），组内后续音会排到别的行之后，i + 1 可能是组内音符而非下一行，
        // 用它作起点会把中间音符一起平移并把边界算错。
        const size_t tail_from = (size_t)rows[(size_t)ridx + 1].note;
        const int64_t d_lo = -editor_chart_.notes[tail_from].at;
        const int64_t d_hi = xg::kMaxTimelineUs - tail_end_from(editor_chart_.notes, tail_from);
        d = std::max(d_lo, std::min(d_hi, d));
        if (d == 0) {
            if (target != gap) return L"间隔已到边界（后续音符不能早于 0 或超过 10 小时）";
            return L"间隔已到边界";
        }
        target = gap + d;
        EditorEdit e;
        e.kind = EditorEdit::ShiftTail;
        e.idx = tail_from;
        e.delta = d;
        commit_edit(e);
        editor_ensure_visible(rows_visible);
        return L"间隔 " + std::to_wstring(ridx + 1) + L" → " +
               ms_text(target) + L" ms" +
               (target != want ? L"（已到 10 小时上限）" : L"") +
               L"（后面的音整体平移）";
    }

    int64_t lo = 0, hi = kMaxValueUs;
    if (field == 0) {
        // 起始只能落在上一音结束与下一音开始之间，保证事件序列仍可保存
        if (i > 0) {
            const xg::Note& prev = editor_chart_.notes[i - 1];
            lo = prev.at + prev.hold;
        }
        if (i + 1 < (size_t)n) hi = editor_chart_.notes[i + 1].at - note.hold;
        if (hi < lo) return L"起始无法调整：前后音符已经重叠，先调「间隔」或「按下」";
    } else {
        lo = kMinHoldUs;
        if (i + 1 < (size_t)n) hi = editor_chart_.notes[i + 1].at - note.at;
        if (hi < lo) return L"按下无法调整：与下一个音符重叠，先调「间隔」";
        // 按下继续增大超过与下一音的间隔（间隔已为 0）时：
        // 保持间隔为 0，把后方所有音符的起始整体后移同样距离
        if (i + 1 < (size_t)n && us > hi) {
            int64_t target2 = std::min(kMaxValueUs, us);
            int64_t push = target2 - hi;
            if (push > 0) {
                // 后方音符整体后移同样受 10 小时时间轴上限约束：按剩余余量夹紧推进行程
                const int64_t room =
                    xg::kMaxTimelineUs - tail_end_from(editor_chart_.notes, i + 1);
                if (room <= 0) return L"按下无法继续延长：后方音符已到 10 小时上限";
                if (push > room) {
                    push = room;
                    target2 = hi + push;
                }
                xg::Chart after = editor_chart_;
                after.notes[i].hold = target2;
                for (size_t j = i + 1; j < after.notes.size(); ++j) after.notes[j].at += push;
                EditorEdit e;
                e.kind = EditorEdit::Load;
                e.before = editor_chart_;
                e.after = after;
                commit_edit(e);
                editor_ensure_visible(rows_visible);
                return L"按下 " + std::to_wstring(ridx + 1) + L" → " + ms_text(target2) +
                       L" ms（间隔保持 0，后方音符起始整体后移 " + ms_text(push) + L" ms）" +
                       (target2 < std::min(kMaxValueUs, us) ? L"（已到 10 小时上限）" : L"");
            }
        }
    }
    const int64_t target = std::max(lo, std::min(hi, us));
    const int64_t old = (field == 0) ? note.at : note.hold;
    if (target == old) return std::wstring(names[field]) + L"已到边界";
    EditorEdit e;
    e.kind = (field == 0) ? EditorEdit::SetAt : EditorEdit::SetHold;
    e.idx = i;
    e.note = note;
    if (field == 0) e.at_after = target;
    else e.hold_after = target;
    commit_edit(e);
    editor_ensure_visible(rows_visible);
    std::wstring msg = std::wstring(names[field]) + L" " + std::to_wstring(ridx + 1) + L" → " +
                       ms_text((field == 0) ? editor_chart_.notes[i].at
                                            : editor_chart_.notes[i].hold) + L" ms";
    if (target != us) {
        msg += L"（限制在 " + ms_text(lo) + L"–" + ms_text(hi) + L" ms）";
    }
    return msg;
}

std::wstring StudioModel::editor_set_value_ms(int row, int field, int64_t ms, int rows_visible) {
    if (field < 0 || field > 2) return std::wstring();
    ms = std::max<int64_t>(0, std::min<int64_t>(3600000, ms));
    return editor_set_value_us(row, field, ms * 1000, rows_visible);
}

std::wstring StudioModel::editor_set_x_value(int row, int which, int x, int rows_visible) {
    if (!editor_loaded_) return std::wstring();
    if (!editor_is_xmode()) return L"当前不是布谷接盘 / 布谷御环谱";
    const auto rows = editor_view_rows();
    if (rows.empty()) return L"谱面还没有音符";
    const int ridx = std::max(0, std::min((int)rows.size() - 1, row));
    const size_t i = (size_t)rows[(size_t)ridx].note;
    if (i >= editor_chart_.notes.size()) return L"没有选中的音符";
    const xg::Note& note = editor_chart_.notes[i];
    const bool longNote = note.hold > xg::kLongHoldUs;
    if (which != 0 && which != 1) return std::wstring();
    if (which == 1 && !longNote) return L"短音只有单点 x（x头即 x尾）";
    const bool clamped = x < 0 || x > 1000;
    if (x < 0) x = 0;
    if (x > 1000) x = 1000;
    const int oldH = note.x_head, oldT = note.x_tail;
    int newH = oldH, newT = oldT;
    if (which == 0) {
        newH = x;
        if (!longNote) newT = x;
    } else {
        newT = x;
    }
    if (newH == oldH && newT == oldT) return L"x 已到边界";
    EditorEdit e;
    e.kind = EditorEdit::SetX;
    e.idx = i;
    e.x_head_before = oldH;
    e.x_tail_before = oldT;
    e.x_head_after = newH;
    e.x_tail_after = newT;
    commit_edit(e);
    editor_ensure_visible(rows_visible);
    std::wstring msg = std::wstring(which == 0 ? L"x头 " : L"x尾 ") + std::to_wstring(ridx + 1) +
                       L" → " + std::to_wstring(which == 0 ? newH : newT);
    if (which == 1 && clamped) msg += L"（已到边界）";
    return msg;
}

std::wstring StudioModel::editor_set_x(int row, int which, int x, int rows_visible) {
    return editor_set_x_value(row, which, x, rows_visible);
}

// ---- 布谷接盘轨道预览：选中音符横向拖动 ----
// 拖动中只更新 preview_x_drag_head/tail（预览绘制覆盖用），不改 editor_chart_，
// 所以左侧事件表数值保持原值；松手 commit 才写回（整条音符同步平移，长音头尾相对形状不变）。
bool StudioModel::preview_x_drag_begin(int note_idx) {
    if (!editor_loaded_ || !editor_is_xmode()) return false;
    if (note_idx < 0 || note_idx >= (int)editor_chart_.notes.size()) return false;
    const int row = editor_view_row_of_note(note_idx);
    if (row < 0 || !editor_is_selected(row)) return false;
    const xg::Note& n = editor_chart_.notes[(size_t)note_idx];
    int h = n.x_head < 0 ? (n.x_tail < 0 ? 500 : (int)n.x_tail) : (int)n.x_head;
    const bool longNote = n.hold > xg::kLongHoldUs;
    int t = longNote ? (n.x_tail < 0 ? h : (int)n.x_tail) : h;
    h = std::max(0, std::min(1000, h));
    t = std::max(0, std::min(1000, t));
    preview_x_drag = true;
    preview_x_drag_note = note_idx;
    preview_x_drag_head = preview_x_drag_head0 = h;
    preview_x_drag_tail = preview_x_drag_tail0 = t;
    return true;
}

void StudioModel::preview_x_drag_set(double delta) {
    if (!preview_x_drag) return;
    // 头尾整体平移，夹到 0..1000（长条不压缩、不出界）
    const double lo = -(double)std::min(preview_x_drag_head0, preview_x_drag_tail0);
    const double hi = 1000.0 - (double)std::max(preview_x_drag_head0, preview_x_drag_tail0);
    delta = std::max(lo, std::min(hi, delta));
    preview_x_drag_head = (double)preview_x_drag_head0 + delta;
    preview_x_drag_tail = (double)preview_x_drag_tail0 + delta;
}

void StudioModel::preview_x_drag_cancel() {
    preview_x_drag = false;
    preview_x_drag_note = -1;
    preview_x_drag_head = preview_x_drag_tail = 0.0;
    preview_x_drag_head0 = preview_x_drag_tail0 = 0;
}

std::wstring StudioModel::preview_x_drag_commit(int rows_visible) {
    if (!preview_x_drag) return std::wstring();
    const int ni = preview_x_drag_note;
    const int oh = preview_x_drag_head0, ot = preview_x_drag_tail0;
    const int nh = std::max(0, std::min(1000, (int)std::llround(preview_x_drag_head)));
    const int nt = std::max(0, std::min(1000, (int)std::llround(preview_x_drag_tail)));
    preview_x_drag_cancel();
    if (ni < 0 || ni >= (int)editor_chart_.notes.size()) return std::wstring();
    if (nh == oh && nt == ot) return std::wstring();   // 未移动（纯点击）：不产生编辑记录
    const xg::Note& note = editor_chart_.notes[(size_t)ni];
    const bool longNote = note.hold > xg::kLongHoldUs;
    EditorEdit e;
    e.kind = EditorEdit::SetX;
    e.idx = ni;
    e.x_head_before = note.x_head;
    e.x_tail_before = note.x_tail;
    e.x_head_after = nh;
    e.x_tail_after = longNote ? nt : nh;
    commit_edit(e);
    editor_ensure_visible(rows_visible);
    if (!longNote) return L"x " + std::to_wstring(oh) + L" → " + std::to_wstring(nh);
    return L"x头 " + std::to_wstring(oh) + L" → " + std::to_wstring(nh) +
           L" / x尾 " + std::to_wstring(ot) + L" → " + std::to_wstring(longNote ? nt : nh);
}

// ---- 普通谱 / 折叠谱轨道预览：选中音符横向拖动改轨道 ----
// 拖动中只更新 preview_track_drag_col（预览绘制覆盖用），不改 editor_chart_，
// 所以左侧事件表保持原值；松手 commit 才写回（普通谱改 lane；折叠谱改 view，合并组整组）。
bool StudioModel::preview_track_drag_begin(int note_idx) {
    if (!editor_loaded_ || editor_is_brick() || editor_is_defense()) return false;
    if (note_idx < 0 || note_idx >= (int)editor_chart_.notes.size()) return false;
    const int row = editor_view_row_of_note(note_idx);
    if (row < 0 || !editor_preview_selected(row)) return false;
    const bool folded = editor_is_folded();
    const int cols = folded ? std::max(1, std::min(6, editor_fold_keys())) : 7;
    const xg::Note& n = editor_chart_.notes[(size_t)note_idx];
    int cur = folded ? xg::note_view(n) : n.lane;
    cur = std::max(0, std::min(cols - 1, cur));
    preview_track_drag = true;
    preview_track_drag_note = note_idx;
    preview_track_drag_col = preview_track_drag_col0 = cur;
    preview_track_drag_cols = cols;
    preview_track_drag_view = folded;
    return true;
}

void StudioModel::preview_track_drag_set_col(int col) {
    if (!preview_track_drag) return;
    preview_track_drag_col = std::max(0, std::min(preview_track_drag_cols - 1, col));
}

void StudioModel::preview_track_drag_cancel() {
    preview_track_drag = false;
    preview_track_drag_note = -1;
    preview_track_drag_col = preview_track_drag_col0 = 0;
    preview_track_drag_cols = 7;
    preview_track_drag_view = false;
}

std::wstring StudioModel::preview_track_drag_commit(int rows_visible) {
    if (!preview_track_drag) return std::wstring();
    const int ni = preview_track_drag_note;
    const int oldc = preview_track_drag_col0;
    const int newc = preview_track_drag_col;
    const bool isView = preview_track_drag_view;
    preview_track_drag_cancel();
    if (ni < 0 || ni >= (int)editor_chart_.notes.size()) return std::wstring();
    if (newc == oldc) return std::wstring();   // 未换轨（纯点击）：不产生编辑记录
    if (isView != editor_is_folded()) return std::wstring();   // 途中谱面状态已变，放弃
    const xg::Chart before = editor_chart_;
    xg::Chart after = before;
    if (isView) {
        if (newc < 0 || newc >= editor_fold_keys()) return std::wstring();
        const int g = after.notes[(size_t)ni].merge_group;
        if (g >= 0) {
            for (xg::Note& n : after.notes)
                if (n.merge_group == g) n.view = newc;
        } else {
            after.notes[(size_t)ni].view = newc;
        }
    } else {
        const int lane = std::max(0, std::min(6, newc));
        after.notes[(size_t)ni].lane = lane;
        after.notes[(size_t)ni].view = -1;   // 普通谱没有独立显示轨，清掉可能残留的旧 view
    }
    EditorEdit e;
    e.kind = EditorEdit::Load;
    e.before = before;
    e.after = after;
    commit_edit(e);
    editor_ensure_visible(rows_visible);
    if (isView) {
        if (editor_is_stage()) {
            static const wchar_t* kDir[3] = {L"左", L"上", L"右"};
            return L"来向已改为「" + std::wstring(kDir[std::max(0, std::min(2, newc))]) +
                   L"」（原始音级不变）";
        }
        return L"显示轨已改为 " + std::to_wstring(newc + 1) + L"（原始音级不变）";
    }
    return L"键位已改为 " + std::to_wstring(newc + 1) + L"（" + lane_key_w(newc) + L"）";
}

// ---- 多键折叠（编辑期）：所有批量改动用整谱 Load edit 包装，可撤销 ----
// 转换副本统一收尾：标题 / 文件名加后缀 → 生成不重名路径（上限 9999）→ 序列化落盘 →
// 加入曲库并切换到副本；原谱（内存谱面 + 磁盘文件 + 曲库条目）完全不动。
std::wstring StudioModel::commit_converted_copy(xg::Chart copy, const std::wstring& suffix,
                                                const std::wstring& what,
                                                const std::wstring& tail_tip) {
    const std::wstring oldTitle = xg::from_u8(copy.title);
    const std::wstring stripped = strip_fold_suffix(oldTitle);

    // 文件名以当前谱面文件的 stem 为准；草稿用标题。
    std::wstring stem = editor_path_.empty()
        ? sanitize_stem(stripped)
        : strip_fold_suffix(file_stem(editor_path_));
    if (stem.empty()) stem = L"未命名";
    const std::wstring base = stem + suffix;
    const std::wstring rel = make_unique_chart_rel(base_dir_, base);
    if (rel.empty())
        return L"同名文件过多：「" + base + L"」在 charts 目录已占用 9999 个文件名，无法保存" +
               what + L"副本，请先清理";
    // 重名副本的文件名会带序号（-2、-3…）：标题同步带同一序号，使曲库列表与文件名一致、
    // 多次转换产生的同名副本可以分辨；序号仍位于玩法后缀之后，现有后缀识别 / 剥离均兼容。
    std::wstring title_serial;
    {
        std::wstring rel_head, rel_serial;
        if (split_trailing_serial(file_stem(rel), rel_head, rel_serial) &&
            lower_w(rel_head) == lower_w(base)) {
            title_serial = rel_serial;
        }
    }
    copy.title = xg::to_u8(stripped + suffix + title_serial);
    const std::wstring abs = base_dir_ + L"\\" + rel;

    // 副本只能写事件格式；直接落盘为新文件，不碰原谱文件。
    ensure_charts_dir(base_dir_);
    const std::string text = xg::chart_serialize(copy);
    if (!xg::file_write_all(abs, text)) return L"写入" + what + L"副本失败：" + rel;

    // 把副本加入曲库并切换到它，原谱条目保持原样。
    ChartSummary summary = summary_from_chart(rel, copy);
    summary.id = unique_chart_id(charts_, summary.id);   // 与其它入库路径一致
    charts_.push_back(summary);
    const int newIndex = (int)charts_.size() - 1;
    editing_ = newIndex;
    selected_ = newIndex;
    filter_ = Filter::Folded;   // 折叠谱归「多键折叠库」：转换后切到折叠库，返回时仍可见
    if (fold_type_ != 0 && !fold_type_matches_chart(fold_type_, copy)) fold_type_ = 0;
    editor_chart_ = copy;
    invalidate_editor_rows();
    editor_path_ = abs;
    editor_loaded_ = true;
    editor_dirty_ = false;
    clear_editor_session();   // 切到新谱面：撤销栈重置，和打开谱面一致
    rebuild_visible();
    page = Page::Editor;

    return L"已复制为「" + xg::from_u8(copy.title) + L"」并保存（" + rel +
           L"）；原谱未改动，" + tail_tip +
           L"；已基于当前谱的 7 键原始数据重新生成（原手工调整的显示轨 / 来向 / x 已重置；"
           L"收藏与评分不随副本继承）";
}

std::wstring StudioModel::editor_convert_fold(int n, bool horizontal) {
    if (!editor_loaded_) return L"请先打开谱面";
    if (!xg::valid_fold_keys(n) || n >= 7) return L"折叠键数需在 1..6 之间";
    if (horizontal && n != 2) return L"布谷快跑仅支持 2 键";
    if (editor_chart_.notes.empty()) return L"谱面还没有音符";

    // 复制当前谱并还原为 7 键原始数据基座：四种玩法与折叠谱可互相转换，
    // 原谱（内存谱面 + 磁盘文件 + 曲库条目）完全不动。
    xg::Chart fold = plain_seven_base(editor_chart_);
    if (xg::fold_convert_chart(fold, n) < 0) return L"转换失败";
    fold.fold_horizontal = horizontal && n == 2;

    // 新谱命名「原谱面名-Nk」：标题与文件名都加后缀，避免重复转换叠加；
    // 布谷快跑用「-布谷快跑」与普通 2 键折叠谱区分。
    const std::wstring suffix = (horizontal && n == 2)
        ? std::wstring(L"-布谷快跑")
        : (L"-" + std::to_wstring(n) + L"k");
    return commit_converted_copy(fold, suffix, L"折叠谱", L"正在编辑副本");
}

std::wstring StudioModel::editor_convert_brick() {
    if (!editor_loaded_) return L"请先打开谱面";
    if (editor_chart_.play_brick) return L"当前已是布谷接盘谱";
    if (editor_chart_.notes.empty()) return L"谱面还没有音符";

    // 复制当前谱并还原为 7 键原始数据基座：四种玩法与折叠谱可互相转换，
    // 原谱（内存谱面 + 磁盘文件 + 曲库条目）完全不动。
    xg::Chart b = plain_seven_base(editor_chart_);
    b.play_brick = true;
    b.event_mode = true;
    xg::brick_auto_layout(b);

    // 新谱命名「原谱面名-布谷接盘」：标题与文件名都加后缀，避免重复转换叠加。
    return commit_converted_copy(b, L"-布谷接盘", L"布谷接盘谱",
                                 L"已自动生成横向坐标，正在编辑副本");
}

std::wstring StudioModel::editor_convert_stage() {
    if (!editor_loaded_) return L"请先打开谱面";
    if (editor_chart_.fold_stage) return L"当前已是布谷传说谱";
    if (editor_chart_.notes.empty()) return L"谱面还没有音符";

    // 布谷传说仅支持单声部、不重叠谱面：同刻多音或前音未结束就接下一音时拒绝生成。
    {
        const std::wstring err = single_voice_error(editor_chart_, L"布谷传说");
        if (!err.empty()) return err;
    }

    // 复制当前谱并还原为 7 键原始数据基座：四种玩法与折叠谱可互相转换，
    // 原谱（内存谱面 + 磁盘文件 + 曲库条目）完全不动。
    xg::Chart b = plain_seven_base(editor_chart_);
    // 舞台谱：固定 3 轨 + fold_style: stage，再自动生成三向来向。
    b.fold_keys = 3;
    b.fold_stage = true;
    b.event_mode = true;
    xg::stage_auto_layout(b);

    // 新谱命名「原谱面名-布谷传说」：标题与文件名都加后缀，避免重复转换叠加。
    return commit_converted_copy(b, L"-布谷传说", L"布谷传说谱",
                                 L"已自动生成三向来向（左 / 上 / 右），正在编辑副本");
}

std::wstring StudioModel::editor_convert_defense() {
    if (!editor_loaded_) return L"请先打开谱面";
    if (editor_is_defense()) return L"当前已是布谷御环谱";
    if (editor_chart_.notes.empty()) return L"谱面还没有音符";

    // 布谷御环与布谷传说同为单声部不重叠玩法：同刻多音或前音未结束就接下一音时拒绝生成。
    {
        const std::wstring err = single_voice_error(editor_chart_, L"布谷御环");
        if (!err.empty()) return err;
    }

    // 复制当前谱并还原为 7 键原始数据基座：四种玩法与折叠谱可互相转换，
    // 原谱（内存谱面 + 磁盘文件 + 曲库条目）完全不动。
    xg::Chart b = plain_seven_base(editor_chart_);
    // 布谷御环：固定 fold: 4 + fold_style: defense，再按布谷接盘的生成规则自动铺满圆周角度 x。
    b.fold_keys = 4;
    b.fold_defense = true;
    b.event_mode = true;
    xg::brick_auto_layout(b);

    // 新谱命名「原谱面名-布谷御环」：标题与文件名都加后缀，避免重复转换叠加。
    return commit_converted_copy(b, L"-布谷御环", L"布谷御环谱",
                                 L"已自动生成圆周角度 x（0=12 点、顺时针），正在编辑副本");
}

std::wstring StudioModel::editor_unfold() {
    if (!editor_loaded_) return L"当前不是折叠谱";
    if (!editor_is_folded() && !editor_is_brick() && !editor_is_defense())
        return L"当前不是折叠谱";
    const xg::Chart before = editor_chart_;
    xg::Chart after = before;
    reset_chart_to_plain_seven(after);
    EditorEdit e;
    e.kind = EditorEdit::Load;
    e.before = before;
    e.after = after;
    commit_edit(e);
    editor_reset_selection_to_active();
    return L"已还原为普通 7 键谱（原始音级未改动）";
}

std::wstring StudioModel::editor_set_view(int row, int view) {
    if (!editor_loaded_ || !editor_is_folded()) return L"当前不是折叠谱";
    const auto rows = editor_view_rows();
    if (row < 0 || row >= (int)rows.size()) return L"没有选中的音符";
    if (view < 0 || view >= editor_fold_keys()) return L"显示轨超出范围";
    const EditorViewRow& vr = rows[(size_t)row];
    const xg::Chart before = editor_chart_;
    xg::Chart after = before;
    if (vr.group >= 0) {
        // 合并单元整组一起改显示轨，保持同一单元的成员轨一致
        for (xg::Note& n : after.notes)
            if (n.merge_group == vr.group) n.view = view;
    } else {
        after.notes[(size_t)vr.note].view = view;
    }
    EditorEdit e;
    e.kind = EditorEdit::Load;
    e.before = before;
    e.after = after;
    commit_edit(e);
    if (editor_is_stage()) {
        static const wchar_t* kDir[3] = {L"左", L"上", L"右"};
        return L"来向已改为「" + std::wstring(kDir[std::max(0, std::min(2, view))]) +
               L"」（原始音级不变）";
    }
    return L"显示轨已改为 " + std::to_wstring(view + 1) + L"（原始音级不变）";
}

std::wstring StudioModel::editor_cycle_view(int row) {
    if (!editor_loaded_ || !editor_is_folded()) return L"当前不是折叠谱";
    const auto rows = editor_view_rows();
    if (rows.empty()) return L"谱面还没有音符";
    if (row < 0 || row >= (int)rows.size()) return L"没有选中的音符";
    const int cur = rows[(size_t)row].view;
    const int next = (cur + 1) % editor_fold_keys();
    return editor_set_view(row, next);
}

StudioModel::FoldOpState StudioModel::editor_fold_op_state() const {
    FoldOpState st;
    if (!editor_loaded_ || editor_is_brick() || !editor_is_folded()) return st;
    if (editor_is_stage()) return st;   // 布谷传说谱不支持合并长按，也不会有合并单元
    const auto& rows = editor_view_rows();
    if (rows.empty()) return st;
    std::vector<int> sel;
    for (int r : editor_selected)
        if (r >= 0 && r < (int)rows.size()) sel.push_back(r);
    std::sort(sel.begin(), sel.end());
    sel.erase(std::unique(sel.begin(), sel.end()), sel.end());
    if (sel.empty()) return st;
    bool all_merged = true;
    for (int r : sel)
        if (rows[(size_t)r].group < 0) { all_merged = false; break; }
    if (all_merged) {
        st.split = true;
        st.usable = true;
        return st;
    }
    if (sel.size() < 2) return st;
    for (size_t k = 1; k < sel.size(); ++k) {
        if (sel[k] != sel[k - 1] + 1 ||
            rows[(size_t)sel[k]].view != rows[(size_t)sel[0]].view)
            return st;
    }
    st.usable = true;
    return st;
}

std::wstring StudioModel::editor_cycle_lane(int row) {
    if (!editor_loaded_) return L"请先打开谱面";
    if (editor_is_folded())
        return L"折叠谱原始键位固定，不能改键位；请用「改显示轨」或先「还原普通谱」";
    if (editor_is_brick()) return L"布谷接盘谱的原始音级固定，不能改音级";
    if (editor_is_defense()) return L"布谷御环谱的原始音级固定，不能改音级";
    const auto rows = editor_view_rows();
    if (row < 0 || row >= (int)rows.size()) return L"没有选中的音符";
    const size_t i = (size_t)rows[(size_t)row].note;
    const xg::Chart before = editor_chart_;
    xg::Chart after = before;
    const int lane = (before.notes[i].lane + 1) % 7;
    after.notes[i].lane = lane;
    after.notes[i].view = -1;   // 普通谱显示轨=音级，清掉可能残留的旧 view
    EditorEdit e;
    e.kind = EditorEdit::Load;
    e.before = before;
    e.after = after;
    commit_edit(e);
    return L"键位已改为 " + std::to_wstring(lane + 1) + L"（" + lane_key_w(lane) + L"）";
}

// 合并选中行（仅折叠谱；普通 7 键谱不允许合并长按）：严格要求同一显示轨且行号连续；
// 合并后压缩成一行「合N」。
// 选中里已有合并单元时连同其整组音符一起并入新组（合N + 单音 → 更大的合N）。
std::wstring StudioModel::editor_merge_selected(int rows_visible) {
    if (!editor_loaded_) return L"请先打开谱面";
    if (editor_is_brick()) return L"布谷接盘谱不支持合并长按";
    if (editor_is_stage()) return L"布谷传说谱不支持合并长按";
    if (editor_is_defense()) return L"布谷御环谱不支持合并长按";
    if (!editor_is_folded()) return L"普通 7 键谱不支持合并长按；请先转换为折叠谱";
    const auto rows = editor_view_rows();
    if (rows.empty()) return L"谱面还没有音符";
    std::vector<int> sel;
    for (int r : editor_selected)
        if (r >= 0 && r < (int)rows.size()) sel.push_back(r);
    std::sort(sel.begin(), sel.end());
    sel.erase(std::unique(sel.begin(), sel.end()), sel.end());
    if (sel.size() < 2)
        return L"请先在「间隔 ms」列及其右侧区域点选至少两个连续且同一显示轨的胶囊";
    for (size_t k = 1; k < sel.size(); ++k) {
        if (sel[k] != sel[k - 1] + 1 ||
            rows[(size_t)sel[k]].view != rows[(size_t)sel[0]].view)
            return L"所选胶囊不一致：只能合并同一显示轨上的连续行";
    }

    const xg::Chart before = editor_chart_;
    xg::Chart after = before;
    const int g = xg::fold_next_group(after.notes.data(), after.notes.size());
    if (g < 0) return L"合并组编号已达上限，无法继续合并";
    std::vector<char> mark(after.notes.size(), 0);
    for (int r : sel) {
        const EditorViewRow& vr = rows[(size_t)r];
        if (vr.group >= 0) {
            for (size_t j = 0; j < after.notes.size(); ++j)
                if (after.notes[j].merge_group == vr.group) mark[j] = 1;
        } else {
            mark[(size_t)vr.note] = 1;
        }
    }
    int merged_notes = 0;
    for (size_t i = 0; i < after.notes.size(); ++i) {
        if (!mark[i]) continue;
        after.notes[i].merge_group = g;
        ++merged_notes;
    }
    EditorEdit e;
    e.kind = EditorEdit::Load;
    e.before = before;
    e.after = after;
    commit_edit(e);

    editor_row = sel.front();   // 合并后整组压在这一行
    editor_selected.assign(1, editor_row);
    editor_ensure_visible(rows_visible);
    return L"已把 " + std::to_wstring(merged_notes) + L" 个连续音符合并为一个长按单元（合" +
           std::to_wstring(rows[(size_t)sel.front()].view + 1) +
           L"，按住期间按原始音级逐键发）";
}

// 拆分选中的「合N」行：组内全部音符恢复独立行，选中集合回到拆分后的各行。
std::wstring StudioModel::editor_unmerge_selected(int rows_visible) {
    if (!editor_loaded_) return L"请先打开谱面";
    if (!editor_is_folded()) return L"普通 7 键谱不支持合并长按";
    const auto rows = editor_view_rows();
    if (rows.empty()) return L"谱面还没有音符";
    std::vector<int> groups;
    for (int r : editor_selected)
        if (r >= 0 && r < (int)rows.size() && rows[(size_t)r].group >= 0)
            groups.push_back(rows[(size_t)r].group);
    std::sort(groups.begin(), groups.end());
    groups.erase(std::unique(groups.begin(), groups.end()), groups.end());
    if (groups.empty()) return L"选中的音符不在合并单元里";

    const xg::Chart before = editor_chart_;
    xg::Chart after = before;
    std::vector<char> was(after.notes.size(), 0);
    int split_notes = 0;
    for (size_t i = 0; i < after.notes.size(); ++i) {
        if (std::find(groups.begin(), groups.end(), after.notes[i].merge_group) == groups.end())
            continue;
        after.notes[i].merge_group = -1;
        was[i] = 1;
        ++split_notes;
    }
    EditorEdit e;
    e.kind = EditorEdit::Load;
    e.before = before;
    e.after = after;
    commit_edit(e);

    const auto new_rows = editor_view_rows();
    editor_selected.clear();
    for (int r = 0; r < (int)new_rows.size(); ++r) {
        const EditorViewRow& vr = new_rows[(size_t)r];
        if (vr.group < 0 && was[(size_t)vr.note]) editor_selected.push_back(r);
    }
    if (editor_selected.empty()) editor_reset_selection_to_active();
    else editor_row = editor_selected.front();
    editor_ensure_visible(rows_visible);
    return L"已拆分长按单元（恢复 " + std::to_wstring(split_notes) + L" 行独立音符）";
}

std::wstring StudioModel::editor_adjust(int delta_ms, int rows_visible) {
    if (!editor_loaded_) return std::wstring();
    if (editor_is_folded()) return kFoldedEditDenied;
    const auto rows = editor_view_rows();
    if (rows.empty()) return L"没有可调整的音符";
    // 布谷接盘 / 布谷御环：+/− 同样调整打开中的 x 输入框（x头 / x尾），步进 10 / 次；节奏列仍拒绝
    if (editor_is_xmode()) {
        if (editor_field < 3) return editor_is_defense() ? kDefenseEditDenied : kBrickEditDenied;
        const int ridx = std::max(0, std::min((int)rows.size() - 1, editor_row));
        const size_t ni = (size_t)rows[(size_t)ridx].note;
        if (ni >= editor_chart_.notes.size()) return std::wstring();
        const xg::Note& nt = editor_chart_.notes[ni];
        int cur = (editor_field == 4) ? nt.x_tail : nt.x_head;
        // 输入框打开且用户已改写数字时，以框内数值为基准调整（与普通谱一致）
        if (editor_edit_active && !editor_edit_fresh && !editor_edit_buf.empty()) {
            int64_t v = 0;
            if (xg::parse_i64_strict(editor_edit_buf, &v)) cur = (int)v;
        }
        const int step = delta_ms * 10;   // x 归一化步进 10 / 次（± 键）
        const std::wstring msg =
            editor_set_x_value(ridx, editor_field == 4 ? 1 : 0, cur + step, rows_visible);
        if (editor_edit_active) {
            const auto nr = editor_view_rows();
            if (ridx >= 0 && ridx < (int)nr.size() &&
                nr[(size_t)ridx].note < (int)editor_chart_.notes.size()) {
                const xg::Note& nt2 = editor_chart_.notes[(size_t)nr[(size_t)ridx].note];
                editor_edit_buf = std::to_wstring(editor_field == 4 ? nt2.x_tail : nt2.x_head);
                editor_edit_fresh = true;
            }
        }
        return msg;
    }
    const int ridx = std::max(0, std::min((int)rows.size() - 1, editor_row));
    if (rows[(size_t)ridx].group >= 0) return L"合并单元请先「拆分单元」再调整时值";
    const EditorViewRow& vr = rows[(size_t)ridx];
    int64_t cur = 0;
    if (editor_field == 0) cur = vr.at;
    else if (editor_field == 1) cur = vr.hold;
    else {
        if (ridx + 1 >= (int)rows.size()) return L"最后一个音没有「间隔」";
        cur = rows[(size_t)ridx + 1].at - vr.end;
    }
    // 输入框打开且用户已改写数字时，以框内数值为基准调整（未改写则沿用谱面原值以保留亚毫秒）
    if (editor_edit_active && !editor_edit_fresh && !editor_edit_buf.empty()) {
        int64_t v = 0;
        if (xg::parse_i64_strict(editor_edit_buf, &v)) cur = v * 1000;
    }
    // 保留谱面里的亚毫秒时值：在原微秒值上直接增减，不先取整到 ms
    const int64_t target = cur + (int64_t)delta_ms * 1000;
    const std::wstring msg = editor_set_value_us(ridx, editor_field, target, rows_visible);
    // 行内输入框仍打开时，把预填值同步为调整后的结果，避免框内显示旧值
    if (editor_edit_active) {
        const auto nr = editor_view_rows();
        if (ridx >= 0 && ridx < (int)nr.size()) {
            const EditorViewRow& vr2 = nr[(size_t)ridx];
            int64_t us = 0;
            if (editor_field == 0) us = vr2.at;
            else if (editor_field == 1) us = vr2.hold;
            else if (ridx + 1 < (int)nr.size()) us = nr[(size_t)ridx + 1].at - vr2.end;
            wchar_t buf[32] = {};
            swprintf(buf, 32, L"%lld", (long long)std::llround(static_cast<double>(us) / 1000.0));
            editor_edit_buf = buf;
            editor_edit_fresh = true;
        }
    }
    return msg;
}

std::wstring StudioModel::editor_input_begin(int row, int field, int rows_visible) {
    if (!editor_loaded_) return std::wstring();
    if (editor_is_folded()) {
        editor_edit_active = false;
        return kFoldedEditDenied;
    }
    const bool brick = editor_is_xmode();
    // 布谷接盘 / 布谷御环：起始 / 按下 / 间隔锁定只读，只允许行内输入 x头(3) / x尾(4)
    if (brick && field < 3) {
        editor_edit_active = false;
        return editor_is_defense() ? kDefenseEditDenied : kBrickEditDenied;
    }
    if (!brick && field >= 3) {
        editor_edit_active = false;
        return std::wstring();
    }
    const auto rows = editor_view_rows();
    if (rows.empty()) return L"没有可编辑的音符";
    const int ridx = std::max(0, std::min((int)rows.size() - 1, row));
    if (rows[(size_t)ridx].group >= 0) {
        editor_edit_active = false;
        return L"合并单元请先「拆分单元」再改时值";
    }
    editor_row = ridx;
    editor_selected.assign(1, ridx);
    editor_field = brick ? field : std::max(0, std::min(2, field));
    editor_ensure_visible(rows_visible);
    preview_seek_to_row(ridx);
    const EditorViewRow& vr = rows[(size_t)ridx];
    if (brick) {
        const size_t ni = (size_t)vr.note;
        if (ni >= editor_chart_.notes.size()) {
            editor_edit_active = false;
            return std::wstring();
        }
        const xg::Note& nt = editor_chart_.notes[ni];
        if (editor_field == 4 && !(nt.hold > xg::kLongHoldUs)) {
            editor_edit_active = false;
            return L"短音只有单点 x（x头即 x尾）";
        }
        const int cur = editor_field == 4 ? nt.x_tail : nt.x_head;
        wchar_t buf[32] = {};
        swprintf(buf, 32, L"%d", cur < 0 ? 0 : cur);
        editor_edit_buf = buf;
        editor_edit_active = true;
        editor_edit_fresh = true;
        return std::wstring();
    }
    int64_t us = 0;
    if (editor_field == 0) us = vr.at;
    else if (editor_field == 1) us = vr.hold;
    else {
        if (ridx + 1 >= (int)rows.size()) {
            editor_edit_active = false;
            return L"最后一个音没有「间隔」";
        }
        us = rows[(size_t)ridx + 1].at - vr.end;
    }
    wchar_t buf[32] = {};
    swprintf(buf, 32, L"%lld", (long long)std::llround(static_cast<double>(us) / 1000.0));
    editor_edit_buf = buf;   // 整毫秒预填，与表格显示一致
    editor_edit_active = true;
    editor_edit_fresh = true;
    return std::wstring();
}

void StudioModel::editor_input_digit(wchar_t ch) {
    if (!editor_edit_active || ch < L'0' || ch > L'9') return;
    if (editor_edit_fresh) {
        editor_edit_buf.clear();
        editor_edit_fresh = false;
    }
    const size_t maxLen = editor_field >= 3 ? 4u : 7u;   // x 为 0..1000 最多 4 位
    if (editor_edit_buf.size() < maxLen) editor_edit_buf.push_back(ch);
}

void StudioModel::editor_input_backspace() {
    if (!editor_edit_active) return;
    if (editor_edit_fresh) {
        editor_edit_buf.clear();
        editor_edit_fresh = false;
    } else if (!editor_edit_buf.empty()) {
        editor_edit_buf.pop_back();
    }
}

void StudioModel::editor_input_cancel() {
    editor_edit_active = false;
    editor_edit_fresh = false;
    editor_edit_buf.clear();
}

std::wstring StudioModel::editor_input_commit(int rows_visible) {
    if (!editor_edit_active) return std::wstring();
    const std::wstring buf = editor_edit_buf;
    const bool untouched = editor_edit_fresh;   // 只点开、没输入：不改动原值
    const int row = editor_row, field = editor_field;
    editor_input_cancel();
    if (untouched || buf.empty()) return std::wstring();     // 空输入 / 未改 = 放弃本次编辑
    int64_t val = 0;
    if (!xg::parse_i64_strict(buf, &val)) return std::wstring();
    if (field >= 3) {
        const int x = (int)std::max<int64_t>(std::numeric_limits<int>::min(),
                                             std::min<int64_t>(std::numeric_limits<int>::max(), val));
        return editor_set_x_value(row, field - 3, x, rows_visible);
    }
    return editor_set_value_ms(row, field, val, rows_visible);
}

// 布谷接盘谱的行内 x 输入入口（外壳点击 x 格时调用：field 3 = x头，4 = x尾）
std::wstring StudioModel::editor_input_begin_x(int row, int which, int rows_visible) {
    return editor_input_begin(row, which == 1 ? 4 : 3, rows_visible);
}

// ---------------------------------------------------------------- 谱面信息卡：BPM / 步进
namespace {
std::wstring meta_number_text(double v) {
    wchar_t buf[32] = {};
    if (std::fabs(v - std::floor(v + 0.5)) < 0.0005) swprintf(buf, 32, L"%.0f", v);
    else swprintf(buf, 32, L"%.3f", v);
    std::wstring s = buf;
    while (s.size() > 1 && s.back() == L'0' && s.find(L'.') != std::wstring::npos)
        s.pop_back();
    if (!s.empty() && s.back() == L'.') s.pop_back();
    return s;
}
} // namespace

std::wstring StudioModel::meta_input_begin(int field) {
    if (!editor_loaded_) return std::wstring();
    if (editor_is_folded() && field == 1) return kFoldedStepReadonly;
    if (editor_is_brick() && (field == 0 || field == 1)) return kBrickStepReadonly;
    if (editor_is_defense() && (field == 0 || field == 1)) return kDefenseStepReadonly;
    editor_edit_active = false;
    editor_edit_buf.clear();
    meta_edit_field = (field == 1) ? 1 : (field == 2 ? 2 : (field == 3 ? 3 : 0));
    std::wstring text;
    if (meta_edit_field == 0) text = meta_number_text(editor_chart_.bpm);
    else if (meta_edit_field == 1) text = std::to_wstring(editor_chart_.step);
    else if (meta_edit_field == 3) {
        int d = editor_chart_.difficulty;
        if (d < 0 && editing_ >= 0 && editing_ < (int)charts_.size())
            d = charts_[(size_t)editing_].difficulty;   // 内置 / 未写 difficulty 头的谱面沿用摘要难度
        text = std::to_wstring(std::max(0, std::min(5, d)));
    } else text = xg::from_u8(editor_chart_.title);
    // 光标停在末尾；标题保留原文可直接方向键移光标；
    // BPM / 步进 / 难度保留「首个数字覆盖整格」的老习惯（移动光标后改为局部插入）。
    meta_edit.begin(std::move(text), meta_edit_field != 2);
    return std::wstring();
}

void StudioModel::meta_input_char(wchar_t ch) {
    if (!meta_edit.active) return;
    meta_edit.clamp_caret();
    if (meta_edit_field == 2) {
        // 标题：任意可打印字符，换行 / Tab 归一为空格；在光标处插入（有选区时先替换选区）
        if (ch == L'\r' || ch == L'\n' || ch == L'\t') ch = L' ';
        if (ch < 32 || ch == 127) return;
        meta_edit.erase_selection();
        meta_edit.fresh = false;
        if (meta_edit.buf.size() >= (size_t)kMaxTitleChars) return;
        meta_edit.buf.insert(meta_edit.buf.begin() + meta_edit.caret, ch);
        ++meta_edit.caret;
        return;
    }
    if (ch != L'.' && (ch < L'0' || ch > L'9')) return;
    if ((meta_edit_field == 1 || meta_edit_field == 3) && ch == L'.') return;   // 步进 / 难度是整数
    const bool dot = ch == L'.';
    meta_edit.erase_selection();                      // 数字格有选区时同样先替换选区
    if (dot && meta_edit.buf.find(L'.') != std::wstring::npos) return;
    if (meta_edit.fresh) {
        meta_edit.buf.clear();
        meta_edit.caret = 0;
        meta_edit.fresh = false;
    }
    if (meta_edit.buf.size() >= 8) return;
    meta_edit.buf.insert(meta_edit.buf.begin() + meta_edit.caret, ch);
    ++meta_edit.caret;
}

void StudioModel::meta_input_text(const std::wstring& s) {
    if (!meta_edit.active || meta_edit_field != 2) return;
    for (wchar_t ch : s) meta_input_char(ch);
}

std::wstring StudioModel::meta_input_commit(int rows_visible) {
    if (!meta_edit.active) return std::wstring();
    const std::wstring buf = meta_edit.buf;
    const int field = meta_edit_field;
    meta_edit.cancel();
    if (field == 2) return editor_set_title(buf);
    if (buf.empty()) return std::wstring();
    if (field == 3) {
        int d = 0;
        if (xg::parse_int_strict(buf, &d)) return editor_set_difficulty(d);
        return std::wstring();
    }
    if (field == 0) {
        double v = 0.0;
        if (xg::parse_double_strict(buf, &v))
            return editor_set_meta(v, editor_chart_.step, rows_visible);
        return std::wstring();
    }
    int step = 0;
    if (xg::parse_int_strict(buf, &step))
        return editor_set_meta(editor_chart_.bpm, step, rows_visible);
    return std::wstring();
}

// ---------------------------------------------------------------- 设置页：音符流速输入
void StudioModel::speed_input_begin() {
    wchar_t buf[16] = {};
    swprintf(buf, 16, L"%.1f", note_speed_seconds(settings.note_speed));
    // 与 BPM / 步进一致：首个数字覆盖整格旧值
    speed_edit.begin(buf, true);
}

void StudioModel::speed_input_char(wchar_t ch) {
    if (!speed_edit.active) return;
    if (ch != L'.' && (ch < L'0' || ch > L'9')) return;
    speed_edit.clamp_caret();
    std::wstring cand = speed_edit.buf;
    int caret = speed_edit.caret;
    int lo = 0, hi = 0;
    if (speed_edit.sel_range(&lo, &hi)) {
        cand.erase(cand.begin() + lo, cand.begin() + hi);
        caret = lo;
    }
    if (speed_edit.fresh) {
        cand.clear();
        caret = 0;
    }
    cand.insert(cand.begin() + caret, ch);
    if (!note_speed_input_shape_ok(cand)) return;   // 第二位小数等非法输入直接忽略
    speed_edit.buf = cand;
    speed_edit.caret = caret + 1;
    speed_edit.sel_anchor = -1;
    speed_edit.fresh = false;
}

std::wstring StudioModel::speed_input_commit(bool* applied) {
    if (applied) *applied = false;
    if (!speed_edit.active) return std::wstring();
    const std::wstring buf = speed_edit.buf;
    const bool untouched = speed_edit.fresh;   // 只点开、没输入：不改动原值
    speed_edit.cancel();
    if (untouched || buf.empty()) return std::wstring();
    const int tenths = parse_note_speed_seconds(buf);
    if (tenths < 0)
        return L"音符流速需在 0.1–5.0 秒之间，且最多一位小数（未改动）";
    settings.note_speed = clamp_note_speed(tenths);
    if (applied) *applied = true;
    return std::wstring();
}

std::wstring StudioModel::editor_set_title(const std::wstring& title) {
    if (!editor_loaded_) return std::wstring();
    std::wstring clean;
    for (wchar_t ch : title) {
        const wchar_t c = (ch == L'\r' || ch == L'\n' || ch == L'\t') ? L' ' : ch;
        if (c < 32 || c == 127) continue;   // 控制字符不进入标题（避免破坏单行头部）
        clean.push_back(c);
    }
    auto is_ws = [](wchar_t c) {
        return c == L' ' || c == L'\t' || c == 0x3000;
    };
    while (!clean.empty() && is_ws(clean.front())) clean.erase(clean.begin());
    while (!clean.empty() && is_ws(clean.back())) clean.pop_back();
    if (clean.empty()) return L"标题不能为空（未改动）";
    if (clean.size() > kMaxTitleChars) clean.resize(kMaxTitleChars);
    const std::wstring before = xg::from_u8(editor_chart_.title);
    if (clean == before) return L"标题没有变化";
    EditorEdit e;
    e.kind = EditorEdit::SetTitle;
    e.title_before = before;
    e.title_after = clean;
    commit_edit(e);
    return L"标题已改为「" + clean + L"」（Ctrl+S 保存后生效，可撤销）";
}

std::wstring StudioModel::editor_set_instrument(xg::Instrument instrument) {
    if (!editor_loaded_) return std::wstring();
    const xg::Instrument before = editor_chart_.instrument;
    if (before == instrument) return L"音色没有变化";
    EditorEdit e;
    e.kind = EditorEdit::SetInstrument;
    e.instrument_before = before;
    e.instrument_after = instrument;
    commit_edit(e);
    return std::wstring(L"音色已改为") +
           (instrument == xg::Instrument::Guitar ? L"吉他" : L"竖笛") +
           L"（Ctrl+S 保存后生效，可撤销）";
}

std::wstring StudioModel::editor_set_difficulty(int difficulty) {
    if (!editor_loaded_) return std::wstring();
    if (difficulty < 0 || difficulty > 5) return L"难度需在 0..5 之间（未改动）";
    // 未写头部 difficulty: 的谱面（内置 / 旧本地谱）编辑前先同步摘要里的默认难度
    int before = editor_chart_.difficulty;
    if (before < 0 && editing_ >= 0 && editing_ < (int)charts_.size())
        before = charts_[(size_t)editing_].difficulty;
    if (before < 0) before = 0;
    if (before == difficulty) return L"难度没有变化";
    EditorEdit e;
    e.kind = EditorEdit::SetDifficulty;
    e.difficulty_before = before;
    e.difficulty_after = difficulty;
    commit_edit(e);
    return L"难度已设为 " + std::to_wstring(difficulty) + L"（Ctrl+S 保存后生效，可撤销）";
}

// 把谱面所有时值按 ratio 缩放：at / hold / lead_us 同乘。
// ratio = 旧BPM / 新BPM，BPM 升高 → ratio<1 → 时间缩短 → 播放变快。
// 比例缩放保持音符相对网格的位置不变（格宽也随 BPM 同比例变化）。
namespace {
void scale_note_times(std::vector<xg::Note>& notes, double ratio) {
    for (xg::Note& n : notes) {
        n.at = (int64_t)std::llround((double)n.at * ratio);
        if (n.at < 0) n.at = 0;
        if (n.hold > 0) {
            n.hold = (int64_t)std::llround((double)n.hold * ratio);
            if (n.hold < 1) n.hold = 1;   // 保持按下时长为正，避免整音消失
        }
    }
    // 等比例缩放不改变先后顺序；仅防浮点取整造成极小的相邻重叠。
    for (size_t i = 1; i < notes.size(); ++i) {
        if (notes[i].at < notes[i - 1].at) notes[i].at = notes[i - 1].at;
    }
    notes_round_ms(notes);   // 缩放后的时值同样取整到整毫秒
}
void scale_chart_time(xg::Chart& c, double ratio) {
    c.lead_us = (int64_t)std::llround((double)c.lead_us * ratio);
    if (c.lead_us < 0) c.lead_us = 0;
    scale_note_times(c.notes, ratio);
}
} // namespace

std::wstring StudioModel::editor_set_meta(double bpm, int step, int rows_visible) {
    if (!editor_loaded_) return std::wstring();
    if (!(bpm >= 20.0 && bpm <= 400.0)) return L"BPM 需在 20..400 之间（未改动）";
    if (step != 4 && step != 8 && step != 16 && step != 32)
        return L"步进只能是 4 / 8 / 16 / 32（未改动）";
    if (editor_is_brick()) return kBrickStepReadonly;
    if (editor_is_defense()) return kDefenseStepReadonly;
    if (editor_is_folded() && step != editor_chart_.step) return kFoldedStepReadonly;
    if (bpm == editor_chart_.bpm && step == editor_chart_.step)
        return L"BPM 与步进没有变化";

    EditorEdit e;
    e.kind = EditorEdit::SetMeta;
    e.bpm_before = editor_chart_.bpm;
    e.step_before = editor_chart_.step;
    e.bpm_after = bpm;
    e.step_after = step;

    if (bpm != editor_chart_.bpm) {
        // BPM 变化 → 全部时值按 旧/新 比例缩放，整首歌随 BPM 加速/减速。
        const double old_bpm = editor_chart_.bpm;
        const double ratio = old_bpm / bpm;
        e.scale_meta = true;
        e.before = editor_chart_;
        e.raw_before = imported_raw_;
        e.has_raw_before = has_raw_;
        e.raw_step_before = imported_raw_step_;
        e.raw_event_before = imported_raw_event_mode_;
        xg::Chart after = editor_chart_;
        scale_chart_time(after, ratio);
        after.bpm = bpm;
        after.step = step;
        e.after = after;
        e.raw_after = imported_raw_;
        e.has_raw_after = has_raw_;
        e.raw_step_after = imported_raw_step_;
        e.raw_event_after = imported_raw_event_mode_;
        if (has_raw_) scale_note_times(e.raw_after, ratio);
        commit_edit(e);
        editor_ensure_visible(rows_visible);
        const bool faster = bpm > old_bpm;
        return L"BPM " + meta_number_text(bpm) + L"（" + (faster ? L"加速" : L"减速") +
               L"：全部音符/前置时值已按 " + meta_number_text(old_bpm) + L"→" +
               meta_number_text(bpm) + L" 等比缩放，可撤销）";
    }

    // 仅步进变化：不改任何时值，沿用标量差分。
    editor_chart_.bpm = bpm;
    editor_chart_.step = step;
    commit_edit(e);
    editor_ensure_visible(rows_visible);
    return L"步进 1/" + std::to_wstring(step) + L"（网格已更新，音符时刻不变，可撤销）";
}

std::wstring StudioModel::editor_apply_recording(const std::vector<xg::Note>& notes, int trimmed,
                                                 int rows_visible) {
    if (const wchar_t* deny = editor_plain_edit_denied()) return deny;
    if (notes.empty()) return L"没有录到按键，谱面保持不变";

    // 插入锚点：当前选中的那一个音节（显示行）之后；空谱从 0 开始。
    // 已有音符保留，后续音符整体后移为录制块让出空间（与单音插入同一套规则）。
    const auto before_rows = editor_view_rows();
    const bool had_anchor = !before_rows.empty();
    int64_t base = 0;
    size_t pos = editor_chart_.notes.size();
    int cur_row = -1;
    if (had_anchor) {
        cur_row = std::max(0, std::min((int)before_rows.size() - 1, editor_row));
        const EditorViewRow& cr = before_rows[(size_t)cur_row];
        base = cr.end + kInsertGapUs;
        pos = (size_t)cr.last_note + 1;
    }
    int64_t rec_end = 0;
    for (const auto& n : notes) rec_end = std::max(rec_end, n.at + n.hold);
    int64_t tail_shift = 0;
    if (pos < editor_chart_.notes.size()) {
        const int64_t need = base + rec_end + kInsertGapUs;
        if (need > editor_chart_.notes[pos].at) tail_shift = need - editor_chart_.notes[pos].at;
    }
    // 与单音插入（editor_insert_lane）同一套时间轴上界校验：录制块本身及其后移都不得越过 10 小时上限
    if (!xg::note_time_in_range(base, rec_end))
        return L"已达到时间轴上限（10 小时），无法继续录制插入";
    if (tail_shift > 0 &&
        tail_shift > xg::kMaxTimelineUs - tail_end_from(editor_chart_.notes, pos))
        return L"已达到时间轴上限（10 小时），无法在末尾继续插入音符";

    EditorEdit e;
    e.kind = EditorEdit::Load;
    e.before = editor_chart_;
    e.after = editor_chart_;
    std::vector<xg::Note> merged;
    merged.reserve(editor_chart_.notes.size() + notes.size());
    for (size_t i = 0; i < pos; ++i) merged.push_back(editor_chart_.notes[i]);
    for (const xg::Note& n : notes) {
        xg::Note m = n;
        m.at += base;
        merged.push_back(m);
    }
    for (size_t i = pos; i < editor_chart_.notes.size(); ++i) {
        xg::Note m = editor_chart_.notes[i];
        m.at += tail_shift;
        merged.push_back(m);
    }
    e.after.notes = std::move(merged);
    xg::notes_round_ms(e.after.notes);   // 录制时刻取整到整毫秒
    e.after.event_mode = true;      // 真实时值通常不在网格上，按事件行保存
    commit_edit(e);

    // 选中首个新插入的音符，方便继续编辑或接着往后录
    const int first_new = (int)pos;
    editor_row = editor_view_row_of_note(first_new);
    if (editor_row < 0) editor_row = had_anchor ? cur_row + 1 : 0;
    const auto after_rows = editor_view_rows();
    if (after_rows.empty()) {
        editor_row = 0;
        editor_selected.clear();
    } else {
        editor_row = std::max(0, std::min((int)after_rows.size() - 1, editor_row));
        editor_selected.assign(1, editor_row);
    }
    record_notes = (int)notes.size();   // 外壳收尾会清运行时计数，这里保留本次写入的音符数供显示
    record_held = 0;
    editor_ensure_visible(rows_visible);
    std::wstring msg = std::wstring(L"按键记录完成：") +
                       (had_anchor ? L"在选中音符之后插入 " : L"写入 ") +
                       std::to_wstring(notes.size()) + L" 个音符 · 时长 " +
                       ms_text(e.after.end_us()) + L" ms";
    if (trimmed > 0)
        msg += L"（" + std::to_wstring(trimmed) + L" 个重叠按住已截到下一音前）";
    return msg;
}

std::wstring StudioModel::editor_clear_all(int rows_visible) {
    if (const wchar_t* deny = editor_plain_edit_denied()) return deny;
    if (editor_chart_.notes.empty()) return L"谱面没有音符可清空";
    EditorEdit e;
    e.kind = EditorEdit::Load;
    e.before = editor_chart_;
    e.after = editor_chart_;
    e.after.notes.clear();
    commit_edit(e);
    editor_row = 0;
    editor_selected.clear();
    editor_scroll = 0;
    editor_ensure_visible(rows_visible);
    return L"已清空全部音符（Ctrl+Z 撤销，Ctrl+Y 重做）";
}

// 撤销 / 重做共用一步历史迁移：仅来源栈、写入方向与提示文案不同
std::wstring StudioModel::editor_history_step(bool undo, int rows_visible) {
    if (!editor_loaded_) return std::wstring();
    std::vector<EditorEdit>& from = undo ? undo_ : redo_;
    std::vector<EditorEdit>& to = undo ? redo_ : undo_;
    if (from.empty()) return undo ? L"没有可撤销的操作" : L"没有可重做的操作";
    EditorEdit e = from.back();
    from.pop_back();
    apply_edit(e, !undo);
    to.push_back(e);
    editor_dirty_ = true;
    if (editor_is_folded()) editor_normalize_selection();
    else editor_reset_selection_to_active();
    editor_ensure_visible(rows_visible);
    return undo ? L"已撤销一步（Ctrl+Y 可重做）" : L"已重做一步";
}

std::wstring StudioModel::editor_undo(int rows_visible) {
    return editor_history_step(true, rows_visible);
}

std::wstring StudioModel::editor_redo(int rows_visible) {
    return editor_history_step(false, rows_visible);
}

std::wstring StudioModel::editor_quantize(int rows_visible) {
    if (const wchar_t* deny = editor_plain_edit_denied()) return deny;
    if (editor_chart_.multi_tempo)
        return L"多段变速谱的 BPM 只记录首段，不能按单一网格量化";
    if (editor_chart_.notes.empty()) return L"还没有音符可吸附";
    xg::Chart tmp = editor_chart_;
    const int64_t err = xg::chart_quantize_to_grid(tmp, editor_chart_.step, 40000);
    if (err < 0) return L"有音符离网格太远（>40ms），不做量化；可用「间隔」逐音微调";
    if (!has_raw_) save_import_snapshot();   // 首次量化前才存快照；失败不置位
    EditorEdit e;
    e.kind = EditorEdit::Load;
    e.before = editor_chart_;
    e.after = tmp;
    commit_edit(e);
    editor_reset_selection_to_active();
    editor_ensure_visible(rows_visible);
    return L"已吸附到 1/" + std::to_wstring(editor_chart_.step) + L" 网格，最大偏差 " +
           ms_text(err) + L" ms（可撤销）";
}

std::wstring StudioModel::editor_quantize_ex(int grid, int strength, int rows_visible) {
    if (const wchar_t* deny = editor_plain_edit_denied()) return deny;
    if (editor_chart_.multi_tempo)
        return L"多段变速谱的 BPM 只记录首段，不能按单一网格量化";
    if (editor_chart_.notes.empty()) return L"还没有音符可量化";
    if (grid != 4 && grid != 8 && grid != 16 && grid != 32) grid = editor_chart_.step;
    strength = std::max(25, std::min(100, strength));
    xg::Chart tmp = editor_chart_;
    tmp.step = grid;
    const double us = tmp.grid_us();
    if (us < 1.0) return L"量化网格无效";
    if (!has_raw_) save_import_snapshot();   // 首次量化前才存快照；失败不置位
    const double k = strength / 100.0;
    int moved = 0;
    for (size_t i = 0; i < tmp.notes.size(); ++i) {
        xg::Note& n = tmp.notes[i];
        const int64_t snapped = (int64_t)std::llround(std::floor((double)n.at / us + 0.5) * us);
        int64_t target = n.at + (int64_t)std::llround((double)(snapped - n.at) * k);
        // 量化不能制造负间隔：夹在上一音结束与下一音开始之间
        if (i > 0) target = std::max(target, tmp.notes[i - 1].at + tmp.notes[i - 1].hold);
        if (i + 1 < tmp.notes.size())
            target = std::min(target, tmp.notes[i + 1].at - n.hold);
        if (target < 0) target = 0;
        if (target != n.at) { n.at = target; ++moved; }
        if (n.hold > xg::kLongHoldUs) {
            const int64_t hs = (int64_t)std::llround(std::floor((double)n.hold / us + 0.5) * us);
            int64_t hold = n.hold + (int64_t)std::llround((double)(hs - n.hold) * k);
            if (hold < 20000) hold = 20000;
            if (i + 1 < tmp.notes.size())
                hold = std::min(hold, tmp.notes[i + 1].at - n.at);
            if (hold >= 20000) n.hold = hold;
        }
    }
    tmp.sort_notes();
    xg::notes_round_ms(tmp.notes);   // 量化结果取整到整毫秒（网格可能含小数毫秒）
    // 强度 < 100 通常不落格；直接按取整后的最终结果判定保存格式，避免内存态与写盘不一致
    tmp.event_mode = !xg::chart_fits_grid(tmp, nullptr);
    EditorEdit e;
    e.kind = EditorEdit::Load;
    e.before = editor_chart_;
    e.after = tmp;
    commit_edit(e);
    editor_reset_selection_to_active();
    editor_ensure_visible(rows_visible);
    return L"已按 1/" + std::to_wstring(grid) + L" 网格量化（强度 " +
           std::to_wstring(strength) + L"%）：" + std::to_wstring(moved) +
           L" 个音符移动" + (moved == 0 ? L"，已对齐" : L"") + L"（可撤销）";
}

std::wstring StudioModel::editor_restore_raw(int rows_visible) {
    if (const wchar_t* deny = editor_plain_edit_denied()) return deny;
    if (!has_raw_) return L"没有可还原的原始导入数据";
    xg::Chart tmp = editor_chart_;
    tmp.notes = imported_raw_;
    tmp.step = imported_raw_step_;               // 连同量化时可能改掉的步进一起还原
    tmp.event_mode = imported_raw_event_mode_;   // 原始快照若为网格写法，还原后仍可走网格
    EditorEdit e;
    e.kind = EditorEdit::Load;
    e.before = editor_chart_;
    e.after = tmp;
    commit_edit(e);
    editor_reset_selection_to_active();
    editor_ensure_visible(rows_visible);
    return L"已还原为导入时的原始时值（非导入谱为首次量化前）";
}

bool StudioModel::editor_save(std::wstring* msg, std::wstring* err) {
    auto fail = [&](const std::wstring& s) {
        if (err) *err = s;
        return false;
    };
    if (!editor_loaded_ || editing_ < 0 || editing_ >= (int)charts_.size())
        return fail(L"没有打开的谱面");
    if (editor_chart_.notes.empty())
        return fail(L"谱面里没有音符：按 1–7 或 A S D F J K L 录入至少一个音再保存");
    for (size_t i = 0; i + 1 < editor_chart_.notes.size(); ++i) {
        if (editor_chart_.gap_us(i) < 0) {
            const int rr = editor_view_row_of_note((int)i);
            editor_row = rr >= 0 ? rr : 0;
            if (!editor_is_folded()) editor_selected.assign(1, editor_row);
            if (editor_chart_.notes[i + 1].at == editor_chart_.notes[i].at)
                return fail(L"第 " + std::to_wstring(i + 1) +
                            L" 个音符与下一个同时开始（和弦）；本程序只支持单声部谱面，请错开或只保留一个再保存");
            return fail(L"第 " + std::to_wstring(i + 1) + L" 个音符与下一个重叠，先把「间隔」调正再保存");
        }
    }
    // 写盘前兜底：任一音符结束时刻超过 10 小时上限都拒绝保存，避免写出自身无法回读的谱面
    if (const size_t ov = xg::chart_time_overflow_index(editor_chart_);
        ov < editor_chart_.notes.size()) {
        const int rr = editor_view_row_of_note((int)ov);
        if (rr >= 0) {
            editor_row = rr;
            if (!editor_is_folded()) editor_selected.assign(1, editor_row);
        }
        return fail(L"第 " + std::to_wstring(ov + 1) +
                    L" 个音符的结束时刻（时刻 + 按下时长）超过 10 小时上限，无法保存");
    }

    ChartSummary& sm = charts_[editing_];
    std::wstring rel = sm.chart_file;
    std::wstring abs = editor_path_;
    if (abs.empty()) {
        // 新草稿：<程序目录>\charts\<标题>.xbgd；重名自动加 -2、-3…（探测有上限，防极端死循环）
        const std::wstring clean = sanitize_stem(xg::from_u8(editor_chart_.title));
        rel = make_unique_chart_rel(base_dir_, clean);
        if (rel.empty())
            return fail(L"同名文件过多：「" + clean + L"」在 charts 目录已有 9999 个重名文件，请先清理或改用其它标题");
        abs = base_dir_ + L"\\" + rel;
    }

    ensure_charts_dir(base_dir_);
    const std::string text = xg::chart_serialize(editor_chart_);
    // 写盘前做一次序列化 → 解析往返校验：内存里的 Chart 若带异常头部 / 非有限 BPM / 未按
    // 时刻排序的音符，可能写出下次打不开或行为不同的 .xbgd，这里提前拒绝而不是先写坏文件。
    {
        xg::Chart probe;
        const xg::ParseResult pr = xg::chart_parse(text, probe);
        if (!pr.ok)
            return fail(L"保存前校验失败：生成的谱面无法通过解析（第 " +
                        std::to_wstring(pr.line) + L" 行：" + xg::from_u8(pr.msg) + L"）");
    }
    if (!xg::file_write_all(abs, text)) return fail(L"写文件失败：" + rel + L"（检查 charts 目录权限）");

    editor_path_ = abs;
    // 与 chart_serialize 共用同一判定，不靠搜索序列化文本里的 "mode: event" 猜测
    editor_chart_.event_mode = xg::chart_uses_event_format(editor_chart_);
    editor_dirty_ = false;

    // 同步曲库摘要
    const bool was_draft = sm.draft;
    const bool was_special =
        is_folded_summary(sm) || is_brick_summary(sm) || is_defense_summary(sm);
    sm.title = xg::from_u8(editor_chart_.title);
    sm.bpm = (int)std::lround(editor_chart_.bpm);
    if (editor_chart_.instrument == xg::Instrument::Guitar) sm.instrument = L"guitar";
    else if (xg::w_lower(sm.instrument) == L"guitar") sm.instrument.clear();
    if (editor_chart_.difficulty >= 0 && editor_chart_.difficulty <= 5)
        sm.difficulty = editor_chart_.difficulty;
    sm.fold_keys = editor_chart_.fold_keys;
    sm.fold_horizontal = (editor_chart_.fold_keys == 2 && editor_chart_.fold_horizontal);
    sm.fold_stage = (editor_chart_.fold_keys == 3 && editor_chart_.fold_stage);
    sm.fold_defense = (editor_chart_.fold_keys == 4 && editor_chart_.fold_defense);
    sm.play_brick = editor_chart_.play_brick;
    sm.note_count = (int)editor_chart_.notes.size();
    sm.duration_sec = (int)std::ceil(static_cast<double>(
        xg::effective_lead_us(editor_chart_) + editor_chart_.end_us()) / 1000000.0);
    if (sm.duration_sec < 1) sm.duration_sec = 1;
    sm.chart_file = rel;
    sm.preview_notes = preview_notes_from(editor_chart_);
    // 折叠 / 布谷接盘状态随保存同步：归「多键折叠库」，拆回普通谱后归回「全部」。
    const bool now_special = is_brick_summary(sm) || is_defense_summary(sm) || is_folded_summary(sm);
    if (now_special) {
        apply_play_meta(sm);
        sm.accent = accent_for_title(sm.title);
        if (fold_type_ != 0 && !fold_type_matches_summary(fold_type_, sm)) fold_type_ = 0;
    } else if (was_special) {
        sm.source = L"本地谱面 · charts 目录";
        sm.description = L"来自 charts 目录的本地谱面，可在编辑页继续打磨；保存后自动更新音符数与时长。";
        sm.tags = {L"本地"};
        sm.accent = accent_for_title(sm.title);
        filter_ = Filter::All;
        fold_type_ = 0;
    }
    if (was_draft) {
        sm.draft = false;
        sm.id = unique_chart_id(charts_, file_stem(rel), editing_);
        if (!now_special) {
            sm.source = L"本地谱面 · charts 目录";
            sm.description = L"来自 charts 目录的本地谱面，可在编辑页继续打磨；保存后自动更新音符数与时长。";
            sm.tags = {L"本地"};
        }
        sm.accent = accent_for_title(sm.title);
        sm.rating = rating_for_chart_file(rel);   // 新文件名通常未评分，已有记录则沿用
        // 草稿期间点过收藏：保存后把收藏从草稿标记落到真实文件 id（折叠草稿同样保留收藏）
        if (sm.favorite) {
            if (!is_favorite_id(sm.id)) favorite_ids_.push_back(sm.id);
            save_favorites();
        }
    }
    rebuild_visible();
    if (msg) *msg = L"已保存 " + rel + L"（" + std::to_wstring(sm.note_count) + L" 个音符）";
    return true;
}

bool StudioModel::editor_reload() {
    if (editing_ < 0 || editing_ >= (int)charts_.size()) return false;
    const ChartSummary& sm = charts_[editing_];
    xg::Chart c;
    std::wstring abs;
    if (!sm.chart_file.empty()) {
        abs = base_dir_ + L"\\" + sm.chart_file;
        std::string text;
        if (!xg::file_read_all(abs, text)) return false;
        if (!xg::chart_parse(text, c).ok) return false;
    } else {
        c = draft_chart(sm);
    }
    editor_chart_ = c;
    invalidate_editor_rows();
    editor_path_ = abs;
    editor_loaded_ = true;
    editor_dirty_ = false;
    clear_editor_session();
    if (chart_is_imported(editor_chart_)) save_import_snapshot();   // 与 open_editor 一致：重载后仍可 R 还原
    // 放弃未保存修改回到磁盘版本：曲库筛选按磁盘谱面的折叠 / 布谷接盘状态重新对齐（与 open_editor 一致）
    if (in_fold_library_summary(sm)) {
        filter_ = Filter::Folded;
        if (fold_type_ != 0 && !fold_type_matches_summary(fold_type_, sm)) fold_type_ = 0;
    } else if (filter_ == Filter::Folded) {
        filter_ = Filter::All;
        fold_type_ = 0;
    }
    rebuild_visible();
    return true;
}

// ---------------------------------------------------------------- 导入谱面

ImportOutcome StudioModel::import_chart_file(const std::wstring& abs_path) {
    ImportOutcome out;
    import_report = ImportOutcome::Report{};
    const std::wstring fname = file_name_w(abs_path);
    auto fail = [&](const std::wstring& title, const std::wstring& head, const std::wstring& code) {
        ImportOutcome r;
        r.ok = false;
        r.report.visible = true;
        r.report.title = title;
        r.report.head = head;
        r.report.code = code;
        r.report.source = fname;
        r.report.report_all = head + (fname.empty() ? std::wstring() : L"\n文件：" + fname);
        return r;
    };
    // 把生成的谱面（MIDI / JSON 导入）写入 charts 并入库选中；文件名取曲名，重名自动加 -2/-3
    auto save_generated = [&](const xg::Chart& c, const std::wstring& title_w,
                              const std::wstring& lib_fail_title) -> ImportOutcome {
        ImportOutcome r;
        if (xg::chart_time_overflow_index(c) < c.notes.size())
            return fail(L"无法保存导入的谱面", L"谱面时间轴超过 10 小时上限（音符结束时刻）", L"");
        const std::string text = xg::chart_serialize(c);
        const std::wstring clean = sanitize_stem(title_w);
        const std::wstring rel = make_unique_chart_rel(base_dir_, clean);
        if (rel.empty())
            return fail(L"无法保存导入的谱面",
                        L"同名文件过多：「" + clean + L"」已占用 9999 个文件名，请先清理 charts 目录", L"");
        const std::wstring abs = base_dir_ + L"\\" + rel;
        if (!xg::file_write_all(abs, text)) {
            return fail(L"无法保存导入的谱面",
                        L"写文件失败：" + rel + L"（无法创建或写入 charts 目录，检查目录权限）", L"");
        }
        if (!add_chart_from_text(rel, text)) {
            xg::file_remove(abs);   // 入库失败：清掉刚写出的孤儿文件
            return fail(L"无法保存导入的谱面", L"生成的文件无法解析：" + rel, L"");
        }
        int idx = -1;
        for (int i = 0; i < (int)charts_.size(); ++i)
            if (lower_w(charts_[i].chart_file) == lower_w(rel)) { idx = i; break; }
        if (idx < 0) {
            xg::file_remove(abs);
            return fail(lib_fail_title, L"入库失败：" + rel, L"");
        }
        filter_ = Filter::All;
        search_.clear();
        rebuild_visible();
        selected_ = idx;
        r.ok = true;
        r.title = charts_[idx].title;
        r.rel_path = rel;
        r.note_count = charts_[idx].note_count;
        r.bpm = charts_[idx].bpm;
        r.duration_sec = charts_[idx].duration_sec;
        return r;
    };
    if (fname.empty()) return fail(L"无法导入谱面", L"路径为空", L"");
    ensure_charts_dir(base_dir_);   // 缺少 charts 目录时自动创建，避免直接报写文件失败
    std::string bytes;
    if (!xg::file_read_all(abs_path, bytes))
        return fail(L"无法导入谱面", L"读不到文件：" + fname, L"");
    const std::wstring ext = ext_lower_w(abs_path);

    // ---- MIDI（.mid / .midi）----
    if (ext == L"mid" || ext == L"midi") {
        const xg::MidiImport mi = xg::midi_import_bytes(bytes);
        if (!mi.ok) {
            ImportOutcome r;
            r.midi = true;
            r.report.visible = true;
            r.report.title = L"无法导入 MIDI";
            r.report.code = xg::from_u8(mi.code);
            r.report.head = xg::from_u8(mi.msg);
            r.report.source = fname;
            r.report.total = (int)mi.issues.size();
            for (size_t i = 0; i < mi.issues.size() && i < 10; ++i)
                r.report.rows.push_back(xg::from_u8(xg::midi_issue_line(mi.issues[i])));
            r.report.report_all = xg::from_u8(xg::midi_error_report(mi, xg::to_u8(fname)));
            return r;
        }
        const std::wstring raw_stem = stem_w(fname);
        const std::wstring title_w = raw_stem.empty() ? std::wstring(L"未命名") : raw_stem;
        const xg::Chart c = xg::midi_import_chart(mi, xg::to_u8(title_w), xg::to_u8(fname),
                                                  local_iso_minute());
        out = save_generated(c, title_w, L"无法导入 MIDI");
        out.midi = true;
        if (!out.ok) return out;
        out.multi_tempo = mi.variable_tempo;
        out.overlaps_trimmed = mi.overlaps_trimmed;
        if (mi.variable_tempo) {
            // 多段变速成功导入：给明确警告（不是失败）。谱面按事件绝对时刻保存，
            // 但 Chart 只有一个 bpm（首段），网格量化对后半段会错位，已禁用。
            wchar_t bpm_buf[32];
            swprintf(bpm_buf, 32, L"%g", mi.bpm);
            out.report = ImportOutcome::Report{};
            out.report.visible = true;
            out.report.title = L"MIDI 已导入（多段变速提示）";
            out.report.code = L"多段变速";
            out.report.source = fname;
            out.report.head =
                std::wstring(L"这份 MIDI 含多个速度段（") + std::to_wstring(mi.tempo_changes) +
                L" 个速度事件）：谱面已按事件绝对时刻完整保留；但 BPM 只记录首段 " +
                bpm_buf + L"，因此编辑页的网格量化已禁用，避免按单一 BPM 吸附后半段。";
            out.report.report_all = out.report.head +
                                    (fname.empty() ? std::wstring() : L"\n文件：" + fname);
        }
        return out;
    }

    // ---- 外部 JSON 谱面（.json）----
    if (ext == L"json") {
        const std::wstring raw_stem = stem_w(fname);
        const std::wstring fallback = raw_stem.empty() ? std::wstring(L"未命名") : raw_stem;
        const xg::JsonChartImport ji = xg::json_chart_import_bytes(
            bytes, xg::to_u8(fallback), xg::to_u8(fname), local_iso_minute());
        if (!ji.ok) {
            out = fail(L"无法导入 JSON 谱面", xg::from_u8(ji.msg), xg::from_u8(ji.code));
            out.json_chart = true;
            return out;
        }
        out = save_generated(ji.chart, xg::from_u8(ji.chart.title), L"无法导入 JSON 谱面");
        out.json_chart = true;
        return out;
    }

    // ---- 文本谱面（.xbgd）----
    if (ext != L"xbgd")
        return fail(L"无法导入谱面", L"只支持 .xbgd / .mid / .midi / .json 文件：" + fname, L"");

    xg::Chart c;
    const xg::ParseResult pr = xg::chart_parse(bytes, c);
    if (!pr.ok) {
        return fail(L"无法导入谱面",
                    L"谱面解析失败（第 " + std::to_wstring(pr.line) + L" 行）：" +
                        xg::from_u8(pr.msg), L"");
    }

    const std::wstring charts_prefix = lower_w(base_dir_ + L"\\charts\\");
    const std::wstring low_abs = lower_w(abs_path);
    const bool in_charts =
        low_abs.size() > charts_prefix.size() &&
        low_abs.compare(0, charts_prefix.size(), charts_prefix) == 0 &&
        low_abs.find(L'\\', charts_prefix.size()) == std::wstring::npos &&
        low_abs.find(L'/', charts_prefix.size()) == std::wstring::npos;
    std::wstring rel;
    bool copied_new = false;   // 本次新拷贝进 charts 的文件（入库失败时需清理）
    if (in_charts) {
        rel = L"charts\\" + fname;
    } else {
        const std::wstring stem = stem_w(fname);
        for (int n = 1; n <= 9999; ++n) {
            const std::wstring name =
                (n == 1 ? fname : stem + L"-" + std::to_wstring(n) + L".xbgd");
            const std::wstring cand = L"charts\\" + name;
            const std::wstring abs = base_dir_ + L"\\" + cand;
            std::string existing;
            if (!xg::file_read_all(abs, existing)) {     // 不存在：拷贝入库
                if (!xg::file_write_all(abs, bytes)) {
                    return fail(L"无法导入谱面",
                                L"写文件失败：" + cand + L"（无法创建或写入 charts 目录，检查目录权限）", L"");
                }
                rel = cand;
                copied_new = true;
                break;
            }
            if (existing == bytes) {                     // 已有同内容文件：不重复拷贝
                rel = cand;
                break;
            }
        }
        if (rel.empty())
            return fail(L"无法导入谱面",
                        L"同名文件过多：" + fname + L" 已占用 9999 个文件名，请先清理 charts 目录", L"");
    }

    int idx = -1;
    for (int i = 0; i < (int)charts_.size(); ++i)
        if (lower_w(charts_[i].chart_file) == lower_w(rel)) { idx = i; break; }
    const bool existed = idx >= 0;   // 是否原本就在曲库列表中（新文件不算“已在曲库”）
    if (idx >= 0) {
        // 命中已有条目：磁盘文件可能被外部改过，重读一次刷新摘要（保留 id / 收藏 / 评分）
        std::string text;
        xg::Chart rc;
        if (xg::file_read_all(base_dir_ + L"\\" + rel, text) && xg::chart_parse(text, rc).ok) {
            ChartSummary fresh = summary_from_chart(rel, rc);
            fresh.id = charts_[(size_t)idx].id;
            fresh.favorite = charts_[(size_t)idx].favorite;
            fresh.rating = charts_[(size_t)idx].rating;
            charts_[(size_t)idx] = fresh;
            rebuild_visible();
        }
    } else {
        std::string text;
        if (!xg::file_read_all(base_dir_ + L"\\" + rel, text) || !add_chart_from_text(rel, text)) {
            if (copied_new) xg::file_remove(base_dir_ + L"\\" + rel);
            return fail(L"无法导入谱面", L"谱面无法入库：" + rel, L"");
        }
        for (int i = 0; i < (int)charts_.size(); ++i)
            if (lower_w(charts_[i].chart_file) == lower_w(rel)) { idx = i; break; }
    }
    if (idx < 0) return fail(L"无法导入谱面", L"谱面无法入库：" + rel, L"");
    // 导入的折叠谱 / 布谷接盘谱自动切到「多键折叠库」，普通谱切回「全部」，导入完即可看到并选中。
    if (in_fold_library_summary(charts_[idx])) {
        filter_ = Filter::Folded;
        if (fold_type_ != 0 && !fold_type_matches_summary(fold_type_, charts_[idx])) fold_type_ = 0;
    } else {
        filter_ = Filter::All;
        fold_type_ = 0;
    }
    search_.clear();
    rebuild_visible();
    selected_ = idx;
    out.ok = true;
    out.existed = existed;
    out.title = charts_[idx].title;
    out.rel_path = rel;
    out.note_count = charts_[idx].note_count;
    out.bpm = charts_[idx].bpm;
    out.duration_sec = charts_[idx].duration_sec;
    return out;
}

} // namespace studio

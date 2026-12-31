// studio_model.cpp —— 主界面状态、真实曲库装载、收藏评分与设置 / 键位模型
// 编辑页内核与谱面导入见 studio_model_editor.cpp；两文件共享的辅助见 studio_model_internal.h。
#include "studio_model_internal.h"

namespace studio {
using namespace detail;

// 入库 / 草稿保存时给 chart id 去重：被其它条目占用时追加 -2 / -3… 后缀。
// 仅用于避免与内置拼音 id、草稿 id 等撞名，正常情况直接返回 base。
std::wstring detail::unique_chart_id(const std::vector<ChartSummary>& charts, const std::wstring& base,
                                    int skip_index) {
    auto taken = [&](const std::wstring& id) {
        for (size_t i = 0; i < charts.size(); ++i) {
            if (static_cast<int>(i) == skip_index) continue;
            if (charts[i].id == id) return true;
        }
        return false;
    };
    if (!taken(base)) return base;
    for (int n = 2; n < 100000; ++n) {
        const std::wstring cand = base + L"-" + std::to_wstring(n);
        if (!taken(cand)) return cand;
    }
    return base + L"-x";
}

std::wstring instrument_label(const std::wstring& raw) {
    const std::wstring l = xg::w_lower(raw);
    if (l == L"recorder") return L"竖笛";
    if (l == L"guitar") return L"吉他";
    return raw;
}

std::wstring difficulty_label(int difficulty) {
    switch (difficulty) {
    case 1:  return L"入门";
    case 2:  return L"进阶";
    case 3:  return L"挑战";
    default: return std::wstring();
    }
}

bool load_chart_with_summary(const std::wstring& abs_path, xg::Chart& chart, ChartSummary& summary,
                             std::wstring& err) {
    err.clear();
    std::string text;
    if (!xg::file_read_all(abs_path, text)) {
        err = L"读不到文件：" + abs_path;
        return false;
    }
    const xg::ParseResult pr = xg::chart_parse(text, chart);
    if (!pr.ok) {
        err = L"谱面解析失败";
        if (pr.line > 0) err += L"（第 " + std::to_wstring(pr.line) + L" 行）";
        err += L"：" + xg::from_u8(pr.msg);
        return false;
    }
    std::wstring name = abs_path;
    const size_t slash = name.find_last_of(L"\\/");
    if (slash != std::wstring::npos) name = name.substr(slash + 1);
    summary = summary_from_chart(L"charts\\" + name, chart);
    return true;
}

StudioModel::StudioModel() = default;

void StudioModel::set_base_dir(const std::wstring& dir) {
    base_dir_ = dir;
    load_favorites();
    load_ratings();
}

void StudioModel::load_ratings() {
    ratings_ = chart_rating::load(base_dir_);
}

chart_rating::Grade StudioModel::rating_for_chart_file(const std::wstring& rel) const {
    if (rel.empty()) return chart_rating::Grade::None;
    return chart_rating::lookup(ratings_, chart_rating::key_from_path(rel));
}

void StudioModel::refresh_ratings() {
    load_ratings();
    for (ChartSummary& c : charts_) {
        if (c.draft) {
            c.rating = chart_rating::Grade::None;
            continue;
        }
        // 摘要的 chart_file 与评分键（文件主干）一一对应；已有真实文件名的草稿转正也在此同步。
        c.rating = rating_for_chart_file(c.chart_file);
    }
    // 评分不参与筛选 / 排序：不重建 visible_，选中项、筛选与搜索原样保留。
}

std::wstring StudioModel::favorites_path() const {
    return base_dir_ + L"\\favorites.txt";
}

bool StudioModel::is_favorite_id(const std::wstring& id) const {
    if (id.empty()) return false;
    return std::find(favorite_ids_.begin(), favorite_ids_.end(), id) != favorite_ids_.end();
}

void StudioModel::load_favorites() {
    favorite_ids_.clear();
    if (base_dir_.empty()) return;
    std::string text;
    if (!xg::file_read_all(favorites_path(), text)) return;
    if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB &&
        (unsigned char)text[2] == 0xBF)
        text.erase(0, 3);   // 跳过 UTF-8 BOM
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        std::string line = text.substr(pos, eol - pos);
        pos = eol + 1;
        size_t a = 0, b = line.size();
        while (a < b && (line[a] == ' ' || line[a] == '\t' || line[a] == '\r')) ++a;
        while (b > a && (line[b - 1] == ' ' || line[b - 1] == '\t' || line[b - 1] == '\r')) --b;
        if (a < b) {
            const std::wstring id = xg::from_u8(line.substr(a, b - a));
            if (!id.empty() && !is_favorite_id(id)) favorite_ids_.push_back(id);
        }
        if (eol >= text.size()) break;
    }
}

void StudioModel::save_favorites() const {
    if (base_dir_.empty()) return;
    std::string out;
    for (const std::wstring& id : favorite_ids_) out += xg::to_u8(id) + "\n";
    xg::file_write_all(favorites_path(), out);
}

bool StudioModel::toggle_favorite(int idx) {
    if (idx < 0 || idx >= (int)charts_.size()) return false;
    ChartSummary& sm = charts_[idx];
    sm.favorite = !sm.favorite;
    if (!sm.draft) {
        auto it = std::find(favorite_ids_.begin(), favorite_ids_.end(), sm.id);
        if (sm.favorite) {
            if (it == favorite_ids_.end()) favorite_ids_.push_back(sm.id);
        } else if (it != favorite_ids_.end()) {
            favorite_ids_.erase(it);
        }
        save_favorites();
    }
    rebuild_visible();   // 在「收藏」页取消收藏会立刻从列表移除
    return sm.favorite;
}

void StudioModel::clear_library() {
    charts_.clear();
    visible_.clear();
    selected_ = -1;
    library_scroll = 0.0;
    editing_ = -1;
    editor_loaded_ = false;
    editor_dirty_ = false;
    editor_chart_ = xg::Chart();
    invalidate_editor_rows();
    editor_path_.clear();
    editor_row = editor_field = editor_scroll = 0;
    editor_selected.clear();
    editor_edit_active = editor_edit_fresh = false;
    editor_edit_buf.clear();
    recording = false;
    record_notes = record_held = record_elapsed_ms = 0;
    preview_playing = false;
    preview_pos = 0.0;
    preview_zoom = 2.0;
    preview_x_drag_cancel();
    preview_track_drag_cancel();
    preview_panel_ratio = 0.74;
    fold_panel_visible = false;
    fold_panel_keys = 4;
    fold_panel_horiz = false;
    fold_panel_brick = false;
    quantize_panel_visible = false;
    quantize_grid = 8;
    quantize_strength = 100;
    meta_edit.cancel();
    meta_edit_field = 0;
    undo_.clear();
    redo_.clear();
    imported_raw_.clear();
    has_raw_ = false;
    last_error_.clear();
}

bool StudioModel::add_chart_from_text(const std::wstring& rel_path, const std::string& text) {
    xg::Chart c;
    const xg::ParseResult r = xg::chart_parse(text, c);
    if (!r.ok) return false;
    ChartSummary sm = summary_from_chart(rel_path, c);
    sm.id = unique_chart_id(charts_, sm.id);
    sm.favorite = is_favorite_id(sm.id);
    sm.rating = rating_for_chart_file(sm.chart_file);
    charts_.push_back(sm);
    rebuild_visible();
    return true;
}

bool StudioModel::delete_chart(int idx) {
    if (idx < 0 || idx >= (int)charts_.size()) {
        last_error_ = L"没有选中的谱面";
        return false;
    }
    const std::wstring rel = charts_[idx].chart_file;
    if (!rel.empty()) {
        const std::wstring abs = base_dir_ + L"\\" + rel;
        if (!xg::file_remove(abs)) {
            last_error_ = L"删除谱面文件失败：" + rel;
            return false;
        }
    }
    // 收藏记录同步移除，避免日后同名文件误带收藏标记
    if (!charts_[idx].draft && charts_[idx].favorite) {
        auto fit = std::find(favorite_ids_.begin(), favorite_ids_.end(), charts_[idx].id);
        if (fit != favorite_ids_.end()) {
            favorite_ids_.erase(fit);
            save_favorites();
        }
    }
    // 评分记录同步移除，避免日后同名文件继承旧的评分字母
    if (!charts_[idx].draft) {
        const std::wstring rkey = chart_rating::key_from_path(charts_[idx].chart_file);
        if (!rkey.empty()) {
            ratings_.erase(std::remove_if(ratings_.begin(), ratings_.end(),
                                          [&](const std::pair<std::wstring, chart_rating::Grade>& kv) {
                                              return kv.first == rkey;
                                          }),
                           ratings_.end());
            chart_rating::erase(base_dir_, rkey);
        }
    }
    const bool was_editing = (editing_ == idx);
    charts_.erase(charts_.begin() + idx);
    if (was_editing) {
        editing_ = -1;
        editor_loaded_ = false;
        editor_dirty_ = false;
        editor_chart_ = xg::Chart();
        invalidate_editor_rows();
        editor_path_.clear();
        clear_editor_session();
    } else if (editing_ > idx) {
        --editing_;
    }
    if (selected_ == idx) selected_ = -1;
    else if (selected_ > idx) --selected_;
    rebuild_visible();
    last_error_.clear();
    return true;
}

void StudioModel::go(Page p) {
    if (p == Page::Editor && !editor_loaded_) {
        int idx = editing_ >= 0 ? editing_ : selected_;
        if (idx < 0 && !charts_.empty()) idx = 0;
        if (idx >= 0 && open_editor(idx)) return;
        if (charts_.empty() && new_chart()) return;
        page = Page::Library;
        return;
    }
    page = p;
    if (p != Page::Editor) preview_playing = false;
    if (p != Page::Settings) {
        speed_edit.cancel();
        settings_keys_detail = false;
        settings_more_keys_detail = false;
        settings_scroll = 0.0f;
        settings_scroll_max = 0.0f;
    }
}

void StudioModel::back_to_library() {
    preview_playing = false;
    page = Page::Library;
}

void StudioModel::clear_editor_session() {
    editor_row = editor_field = editor_scroll = 0;
    editor_selected.clear();
    // 普通谱打开即选中第 1 行；折叠谱选择框独立于多选集合，多选只由右侧点击建立，初始为空。
    if (!editor_is_folded() && !editor_view_rows().empty()) editor_selected.push_back(0);
    editor_edit_active = false;
    editor_edit_fresh = false;
    editor_edit_buf.clear();
    meta_edit.cancel();
    quantize_panel_visible = false;
    recording = false;
    record_notes = record_held = record_elapsed_ms = 0;
    preview_playing = false;
    preview_pos = 0.0;
    preview_zoom = 2.0;
    preview_x_drag_cancel();
    preview_track_drag_cancel();
    undo_.clear();
    redo_.clear();
    imported_raw_.clear();
    imported_raw_step_ = 8;
    imported_raw_event_mode_ = false;
    has_raw_ = false;
}

void StudioModel::save_import_snapshot() {
    imported_raw_ = editor_chart_.notes;
    imported_raw_step_ = editor_chart_.step;
    imported_raw_event_mode_ = editor_chart_.event_mode;
    has_raw_ = true;
}

// ---- 轨道预览缩放（判定线固定底部，谱面从上往下落） ----
namespace {
constexpr double kPreviewZooms[] = {1.0, 1.5, 2.0, 3.0, 4.0, 6.0, 8.0, 12.0, 16.0, 18.0, 20.0};
constexpr double kPreviewZoomMax = 20.0;
constexpr double kPreviewZoomDefault = 2.0;   // 默认倍率，也是「适应」回到的倍率
}  // namespace

void StudioModel::preview_zoom_in() {
    for (double z : kPreviewZooms) {
        if (z > preview_zoom + 1e-6) {
            preview_zoom = z;
            return;
        }
    }
    preview_zoom = kPreviewZoomMax;
}

void StudioModel::preview_zoom_out() {
    double prev = 1.0;
    for (double z : kPreviewZooms) {
        if (z >= preview_zoom - 1e-6) break;
        prev = z;
    }
    preview_zoom = prev;
}

void StudioModel::preview_zoom_fit() {
    preview_zoom = kPreviewZoomDefault;
}

void StudioModel::preview_scroll_win(double delta_win) {
    // 步长按判定线上方可视窗口占比换算成整曲比例；滚轮在缩放后步长随之变小
    const double win = 1.0 / std::max(1.0, preview_zoom);
    preview_pos = std::max(0.0, std::min(1.0, preview_pos + delta_win * win));
}

void StudioModel::preview_seek_to_row(int row) {
    if (!editor_loaded_) return;
    const auto rows = editor_view_rows();
    if (row < 0 || row >= (int)rows.size()) return;
    const xg::Chart& ch = editor_chart_;
    const double total = (double)(xg::effective_lead_us(ch) + ch.end_us());
    if (total <= 1.0) return;
    const double t = (double)xg::effective_lead_us(ch) + (double)rows[(size_t)row].at;
    preview_pos = std::max(0.0, std::min(1.0, t / total));
}

bool StudioModel::open_editor(int chart_index) {
    if (chart_index < 0 || chart_index >= (int)charts_.size()) return false;
    ChartSummary& sm = charts_[chart_index];
    xg::Chart c;
    std::wstring abs_path;
    if (!sm.chart_file.empty()) {
        abs_path = base_dir_ + L"\\" + sm.chart_file;
        std::string text;
        if (!xg::file_read_all(abs_path, text)) {
            last_error_ = L"读不到谱面文件：" + sm.chart_file;
            return false;
        }
        const xg::ParseResult r = xg::chart_parse(text, c);
        if (!r.ok) {
            last_error_ = L"谱面解析失败（" + sm.chart_file + L" 第 " + std::to_wstring(r.line) +
                          L" 行）：" + xg::from_u8(r.msg);
            return false;
        }
    } else {
        c = draft_chart(sm);
    }
    editing_ = chart_index;
    selected_ = chart_index;
    // 折叠谱只归「多键折叠库」：从其它入口（--start-chart 等）打开时同步筛选，
    // 保证返回曲库后它仍在列表里；从折叠库打开普通谱则切回「全部」。
    // 类型筛选与谱面键数不一致时复位为「全部」，避免返回曲库后看不到刚打开的谱面。
    if (in_fold_library_summary(sm)) {
        filter_ = Filter::Folded;
        if (fold_type_ != 0 && !fold_type_matches_summary(fold_type_, sm)) fold_type_ = 0;
    } else {
        if (filter_ == Filter::Folded) filter_ = Filter::All;
        fold_type_ = 0;
    }
    editor_chart_ = c;
    invalidate_editor_rows();
    editor_path_ = abs_path;
    editor_loaded_ = true;
    editor_dirty_ = false;
    clear_editor_session();
    if (chart_is_imported(editor_chart_)) save_import_snapshot();   // 导入时快照，R 可随时还原
    rebuild_visible();
    page = Page::Editor;
    return true;
}

bool StudioModel::new_chart() {
    for (int i = 0; i < (int)charts_.size(); ++i) {
        if (charts_[i].draft) return open_editor(i);
    }
    int n = 1;
    for (;;) {
        const std::wstring cand = L"draft-" + std::to_wstring(n);
        bool used = false;
        for (const auto& c : charts_) {
            if (c.id == cand) { used = true; break; }
        }
        if (!used) break;
        ++n;
    }
    charts_.push_back(make_draft_summary(n));
    filter_ = Filter::All;   // 草稿归「全部」；折叠库里新建后也能返回看到
    fold_type_ = 0;
    rebuild_visible();
    return open_editor((int)charts_.size() - 1);
}

void StudioModel::select_chart(int idx) {
    if (idx >= 0 && idx < (int)charts_.size()) selected_ = idx;
}

void StudioModel::select_next(int delta) {
    if (visible_.empty()) return;
    int pos = -1;
    for (int i = 0; i < (int)visible_.size(); ++i)
        if (visible_[i] == selected_) { pos = i; break; }
    if (pos < 0) pos = 0;
    else pos = (pos + delta + (int)visible_.size()) % (int)visible_.size();
    selected_ = visible_[pos];
}

void StudioModel::set_filter(Filter f) {
    filter_ = f;
    if (f != Filter::Folded) fold_type_ = 0;   // 类型筛选只在折叠库内生效
    library_scroll = 0.0;                      // 列表内容变化后回到顶部
    rebuild_visible();
}

void StudioModel::set_fold_type(int n) {
    if (n < 0) n = 0;
    if (n > 10) n = 10;   // 1..6 键数 / 7 = 布谷快跑 / 8 = 布谷接盘 / 9 = 布谷传说 / 10 = 布谷御环
    fold_type_ = n;
    library_scroll = 0.0;
    rebuild_visible();
}

void StudioModel::set_search(const std::wstring& q) {
    search_ = q;
    library_scroll = 0.0;
    rebuild_visible();
}

namespace {
// q_lower 为已小写的查询串（空 = 不按关键词过滤）；标题/来源/描述逐字符忽略大小写匹配，不再反复拷贝小写串。
bool matches_chart(const ChartSummary& c, Filter f, int fold_type, const std::wstring& q_lower,
                   bool has_query) {
    // 「全部」排除折叠谱与布谷接盘（它们只在「多键折叠库」）；「收藏」列出所有已收藏谱面（含折叠谱 / 布谷接盘）。
    const bool folded = in_fold_library_summary(c);
    if (f == Filter::Folded) {
        if (!folded) return false;
        if (!fold_type_matches_summary(fold_type, c)) return false;   // 按键数 / 布谷快跑 / 布谷接盘分类
    } else if (f == Filter::Favorite) {
        if (!c.favorite) return false;                                  // 收藏页列出已收藏的普通谱与折叠谱
    } else {
        if (folded) return false;
    }
    if (!has_query) return true;
    if (xg::w_icontains(c.title, q_lower) ||
        xg::w_icontains(c.source, q_lower) ||
        xg::w_icontains(c.description, q_lower) ||
        xg::w_icontains(c.subtitle, q_lower) ||
        xg::w_icontains(c.author, q_lower))
        return true;
    for (const std::wstring& tag : c.tags)
        if (xg::w_icontains(tag, q_lower)) return true;
    // 拼音首字母搜索：查询为纯 ASCII 字母/数字时，按标题各字（含拉丁字母、数字）
    // 的首字母串前缀匹配。例：标题「小星星」→ 首字母串 "xxx"，输入 x / xx 都能命中。
    if (is_ascii_alnum(q_lower)) {
        const std::wstring ini = py::initials(c.title);
        if (ini.size() >= q_lower.size() && ini.compare(0, q_lower.size(), q_lower) == 0)
            return true;
    }
    return false;
}
} // namespace

bool StudioModel::matches(const ChartSummary& c, Filter f, int fold_type, const std::wstring& q) {
    return matches_chart(c, f, fold_type, xg::w_lower(q), !q.empty());
}

void StudioModel::rebuild_visible() {
    visible_.clear();
    const std::wstring q_lower = xg::w_lower(search_);
    const bool has_query = !search_.empty();
    for (int i = 0; i < (int)charts_.size(); ++i)
        if (matches_chart(charts_[i], filter_, fold_type_, q_lower, has_query)) visible_.push_back(i);
    bool still = false;
    for (int i : visible_) if (i == selected_) { still = true; break; }
    if (!still) selected_ = visible_.empty() ? -1 : visible_.front();
}

const ChartSummary* StudioModel::selected_summary() const {
    if (selected_ < 0 || selected_ >= (int)charts_.size()) return nullptr;
    return &charts_[selected_];
}

const ChartSummary* StudioModel::editing_summary() const {
    if (editing_ < 0 || editing_ >= (int)charts_.size()) return nullptr;
    return &charts_[editing_];
}

void StudioModel::reset_keys() {
    keys = KeyBindings{};
}

void StudioModel::reset_settings() {
    settings = SettingsState{};
    keys = KeyBindings{};
}

namespace {
BindAttempt bind_check_failed(BindCheck::Code code) {
    BindAttempt r;
    r.check.code = code;
    return r;
}
int bind_current_key(const KeyBindings& kb, const BindTarget& t, bool* appending) {
    switch (t.kind) {
    case BindKind::Lane:
    case BindKind::Action:  return kb.get(t.index);
    case BindKind::Brick:   return kb.brick_get(t.index);
    case BindKind::Stage:   return kb.stage_get(t.index);
    case BindKind::Defense: return kb.defense_get(t.index);
    case BindKind::Group: {
        const int n = kb.group_count(t.index);
        if (t.slot >= n) {
            if (appending) *appending = true;
            return 0;
        }
        return kb.group_key(t.index, t.slot);
    }
    }
    return 0;
}
void bind_assign_key(KeyBindings& kb, const BindTarget& t, int vk) {
    switch (t.kind) {
    case BindKind::Lane:
    case BindKind::Action:  kb.set(t.index, vk); break;
    case BindKind::Brick:   kb.brick_set(t.index, vk); break;
    case BindKind::Stage:   kb.stage_set(t.index, vk); break;
    case BindKind::Defense: kb.defense_set(t.index, vk); break;
    case BindKind::Group:   kb.group_set(t.index, t.slot, vk); break;
    }
}
// 把一次改绑失败格式化为界面 / 命令行共用的错误文案
bool bind_attempt_reply(const BindAttempt& a, int vk, bool brick, std::wstring* err) {
    if (a.ok) return true;
    if (!err) return false;
    if (a.check.code == BindCheck::Code::Unsupported) {
        *err = key_unsupported_text(brick);
    } else if (a.check.code == BindCheck::Code::Conflict) {
        *err = L"「" + key_label(vk) + L"」" +
               (a.check.conflict_is_used ? L"已用于「" : L"已绑定给「") + a.check.conflict + L"」";
    }
    return false;
}
} // namespace

BindAttempt bind_key_checked(KeyBindings& kb, const BindTarget& t, int vk,
                             bool (*supported)(int)) {
    if (!supported || !supported(vk)) return bind_check_failed(BindCheck::Code::Unsupported);
    bool appending = false;
    const int cur = bind_current_key(kb, t, &appending);
    if (!appending && cur == vk) {
        BindAttempt r;
        r.ok = true;
        r.unchanged = true;
        return r;
    }
    BindAttempt r;
    r.check = key_bind_check(kb, t, vk);
    if (r.check.code != BindCheck::Code::Ok) return r;
    bind_assign_key(kb, t, vk);
    r.ok = true;
    return r;
}

bool StudioModel::bind_key(int idx, int vk, std::wstring* err) {
    if (idx < 0 || idx >= keys::Count) return false;
    BindTarget t;
    t.kind = (idx < keys::LaneCount) ? BindKind::Lane : BindKind::Action;
    t.index = idx;
    const BindAttempt a = bind_key_checked(keys, t, vk, key_supported);
    return bind_attempt_reply(a, vk, false, err);
}

bool StudioModel::brick_bind_key(int which, int vk, std::wstring* err) {
    if (which < 0 || which >= keys::BrickKeyCount) return false;
    BindTarget t;
    t.kind = BindKind::Brick;
    t.index = which;
    const BindAttempt a = bind_key_checked(keys, t, vk, key_supported_brick);
    return bind_attempt_reply(a, vk, true, err);
}

bool StudioModel::stage_bind_key(int which, int vk, std::wstring* err) {
    if (which < 0 || which >= keys::StageKeyCount) return false;
    BindTarget t;
    t.kind = BindKind::Stage;
    t.index = which;
    const BindAttempt a = bind_key_checked(keys, t, vk, key_supported);
    return bind_attempt_reply(a, vk, false, err);
}

bool StudioModel::defense_bind_key(int which, int vk, std::wstring* err) {
    if (which < 0 || which >= keys::DefenseKeyCount) return false;
    BindTarget t;
    t.kind = BindKind::Defense;
    t.index = which;
    const BindAttempt a = bind_key_checked(keys, t, vk, key_supported);
    return bind_attempt_reply(a, vk, false, err);
}

bool StudioModel::group_bind_key(int group, int slot, int vk, std::wstring* err) {
    if (group < 0 || group >= keys::GroupCount) return false;
    const int maxK = keys.group_max_keys(group);
    const int n = keys.group_count(group);
    if (maxK <= 0 || slot < 0 || slot > n || n <= 0) return false;
    const bool appending = (slot == n);
    if (appending && n >= maxK) {
        if (err) *err = L"「" + group_binding_name(group) + L"」最多绑定 " +
                        std::to_wstring(maxK) + L" 个按键";
        return false;
    }
    BindTarget t;
    t.kind = BindKind::Group;
    t.index = group;
    t.slot = appending ? n : slot;
    const BindAttempt a = bind_key_checked(keys, t, vk, key_supported);
    return bind_attempt_reply(a, vk, false, err);
}

bool StudioModel::group_remove_key(int group, int slot, std::wstring* err) {
    if (group < 0 || group >= keys::GroupCount) return false;
    const int n = keys.group_count(group);
    if (slot < 0 || slot >= n) return false;
    if (n <= 1) {
        if (err) *err = L"「" + group_binding_name(group) + L"」至少保留 1 个按键";
        return false;
    }
    for (int i = slot; i + 1 < n; ++i) keys.group_set(group, i, keys.group_key(group, i + 1));
    keys.group_set(group, n - 1, 0);
    return true;
}

void StudioModel::notify(const std::wstring& s) {
    toast = s;
    ++toast_seq;
}

// ---------------------------------------------------------------- 键位工具

int KeyBindings::get(int idx) const {
    if (idx >= 0 && idx < keys::LaneCount) return lane[idx];
    switch (idx) {
    case keys::PlayPause:   return play_pause;
    case keys::Restart:     return restart;
    case keys::Realign:     return realign;
    case keys::ManualAlign: return manual_align;
    case keys::Exit:        return exit;
    default:            return 0;
    }
}

void KeyBindings::set(int idx, int vk) {
    if (idx >= 0 && idx < keys::LaneCount) {
        lane[idx] = vk;
        return;
    }
    switch (idx) {
    case keys::PlayPause:   play_pause = vk; break;
    case keys::Restart:     restart = vk; break;
    case keys::Realign:     realign = vk; break;
    case keys::ManualAlign: manual_align = vk; break;
    case keys::Exit:        exit = vk; break;
    default:                break;
    }
}

int KeyBindings::brick_get(int which) const {
    return (which >= 0 && which < keys::BrickKeyCount) ? brick[which] : 0;
}

void KeyBindings::brick_set(int which, int vk) {
    if (which >= 0 && which < keys::BrickKeyCount) brick[which] = vk;
}

int KeyBindings::stage_get(int which) const {
    return (which >= 0 && which < keys::StageKeyCount) ? stage[which] : 0;
}

void KeyBindings::stage_set(int which, int vk) {
    if (which >= 0 && which < keys::StageKeyCount) stage[which] = vk;
}

int KeyBindings::defense_get(int which) const {
    return (which >= 0 && which < keys::DefenseKeyCount) ? defense[which] : 0;
}

void KeyBindings::defense_set(int which, int vk) {
    if (which >= 0 && which < keys::DefenseKeyCount) defense[which] = vk;
}

int normalize_key_vk(int vk) {
    if (vk == 0xA0 || vk == 0xA1) return keys::kShift;   // VK_LSHIFT / VK_RSHIFT
    if (vk == 0xA2 || vk == 0xA3) return 0x11;           // VK_LCONTROL / VK_RCONTROL
    if (vk == 0xA4 || vk == 0xA5) return 0x12;           // VK_LMENU / VK_RMENU
    return vk;
}

namespace {

// 符号键表：VK、界面显示符号、ini/命令行 token（全小写存表；输出时转大写）、别名（可空）。
// 物理键位按 US 101 布局；, 等符号不能直接写进逗号分隔的 ini 列表，所以 token 一律用英文名。
struct PunctKeyDef {
    int vk;
    wchar_t label;
    const wchar_t* token;   // 小写
    const wchar_t* alias;   // 小写，可 nullptr
};
const PunctKeyDef kPunctKeys[] = {
    {keys::kSemicolon, L';',  L"semicolon", L"semi"},
    {keys::kEquals,    L'=',  L"equals",    L"eq"},
    {keys::kComma,     L',',  L"comma",     nullptr},
    {keys::kMinus,     L'-',  L"minus",     nullptr},
    {keys::kPeriod,    L'.',  L"period",    nullptr},
    {keys::kSlash,     L'/',  L"slash",     nullptr},
    {keys::kBacktick,  L'`',  L"backtick",  L"grave"},
    {keys::kLBracket,  L'[',  L"lbracket",  nullptr},
    {keys::kBackslash, L'\\', L"backslash", nullptr},
    {keys::kRBracket,  L']',  L"rbracket",  nullptr},
    {keys::kQuote,     L'\'', L"quote",     L"apostrophe"},
};

const PunctKeyDef* find_punct_vk(int vk) {
    for (const PunctKeyDef& p : kPunctKeys)
        if (p.vk == vk) return &p;
    return nullptr;
}

} // namespace

bool key_supported(int vk) {
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) return true;
    if (vk == keys::kSpace) return true;
    if (vk >= keys::kLeft && vk <= keys::kDown) return true;
    if (vk >= keys::kF1 && vk <= keys::kF12) return true;
    if (find_punct_vk(vk)) return true;
    return false;
}

// 布谷接盘三键额外允许 Shift（按住加速）；Shift 不属于动作键 / 键组可改绑范围
// （动作键与键组按物理 vk 精确匹配，Shift 的左右键码不同，绑了也收不到）。
bool key_supported_brick(int vk) {
    return vk == keys::kShift || key_supported(vk);
}

std::wstring key_token(int vk) {
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9'))
        return std::wstring(1, (wchar_t)vk);
    if (vk == keys::kSpace) return L"SPACE";
    if (vk == keys::kShift) return L"SHIFT";
    if (const PunctKeyDef* p = find_punct_vk(vk)) {
        std::wstring t(p->token);
        for (wchar_t& ch : t) ch = (wchar_t)std::towupper(ch);
        return t;
    }
    if (vk == keys::kLeft)  return L"LEFT";
    if (vk == keys::kUp)    return L"UP";
    if (vk == keys::kRight) return L"RIGHT";
    if (vk == keys::kDown)  return L"DOWN";
    if (vk >= keys::kF1 && vk <= keys::kF12)
        return L"F" + std::to_wstring(vk - keys::kF1 + 1);
    return std::wstring();
}

int key_from_token(const std::wstring& token) {
    const std::wstring t = lower_w(token);
    if (t.size() == 1) {
        const wchar_t ch = (wchar_t)towupper(t[0]);
        if ((ch >= L'A' && ch <= L'Z') || (ch >= L'0' && ch <= L'9')) return (int)ch;
        for (const PunctKeyDef& p : kPunctKeys)
            if (p.label == t[0]) return p.vk;
        return 0;
    }
    if (t == L"space") return keys::kSpace;
    if (t == L"shift") return keys::kShift;
    for (const PunctKeyDef& p : kPunctKeys)
        if (t == p.token || (p.alias && t == p.alias)) return p.vk;
    if (t == L"left")  return keys::kLeft;
    if (t == L"up")    return keys::kUp;
    if (t == L"right") return keys::kRight;
    if (t == L"down")  return keys::kDown;
    if (t == L"enter" || t == L"return") return 0x0D;   // 调试 token（不可改绑，--key-at 手动对齐用）
    if (t == L"esc")   return keys::kEsc;
    if (t.size() >= 2 && t[0] == L'f') {
        // 严格接受 F1–F12：f 后只能是 1–2 位数字且无前导零（拒绝 F5abc / F05 / F+1）
        if (t.size() > 3 || t[1] == L'0') return 0;
        for (size_t i = 1; i < t.size(); ++i)
            if (t[i] < L'0' || t[i] > L'9') return 0;
        const int n = _wtoi(t.c_str() + 1);
        if (n >= 1 && n <= 12) return keys::kF1 + n - 1;
    }
    return 0;
}

std::wstring key_label(int vk) {
    if (vk == keys::kSpace) return L"空格";
    if (vk == keys::kShift) return L"Shift";
    if (const PunctKeyDef* p = find_punct_vk(vk)) return std::wstring(1, p->label);
    if (vk == keys::kLeft)  return L"←";
    if (vk == keys::kUp)    return L"↑";
    if (vk == keys::kRight) return L"→";
    if (vk == keys::kDown)  return L"↓";
    const std::wstring t = key_token(vk);
    return t.empty() ? L"?" : t;
}

int editor_key_lane(int vk) {
    if (vk >= '1' && vk <= '7') return vk - '1';
    if (vk >= keys::kNumpad1 && vk <= keys::kNumpad7) return vk - keys::kNumpad1;
    switch (vk) {
    case 'A': return 0;
    case 'S': return 1;
    case 'D': return 2;
    case 'F': return 3;
    case 'J': return 4;
    case 'K': return 5;
    case 'L': return 6;
    default: return -1;
    }
}

std::wstring group_binding_name(int group) {
    if (group == keys::Group2KF) return L"2K 按键绑定 F";
    if (group == keys::Group2KJ) return L"2K 按键绑定 J";
    return L"1K 按键绑定";
}

std::wstring brick_binding_name(int which) {
    if (which == keys::BrickLeft) return L"布谷接盘 · 左移";
    if (which == keys::BrickRight) return L"布谷接盘 · 右移";
    if (which == keys::BrickBoost) return L"布谷接盘 · 加速";
    return std::wstring();
}

std::wstring stage_binding_name(int which) {
    if (which == keys::StageLeft) return L"布谷传说 · 左";
    if (which == keys::StageUp) return L"布谷传说 · 上";
    if (which == keys::StageRight) return L"布谷传说 · 右";
    return std::wstring();
}

std::wstring defense_binding_name(int which) {
    if (which == keys::DefenseUp) return L"布谷御环 · 上";
    if (which == keys::DefenseDown) return L"布谷御环 · 下";
    if (which == keys::DefenseLeft) return L"布谷御环 · 左";
    if (which == keys::DefenseRight) return L"布谷御环 · 右";
    return std::wstring();
}

int KeyBindings::horiz_count(int group) const {
    if (group < 0 || group >= keys::HorizLaneCount) return 0;
    int n = 0;
    while (n < keys::HorizMaxKeys && horiz[group][n]) ++n;
    return n;
}

int KeyBindings::group_max_keys(int group) const {
    if (group >= 0 && group < keys::HorizLaneCount) return keys::HorizMaxKeys;
    if (group == keys::Group1K) return keys::OneMaxKeys;
    return 0;
}

int KeyBindings::group_count(int group) const {
    if (group >= 0 && group < keys::HorizLaneCount) return horiz_count(group);
    if (group == keys::Group1K) {
        int n = 0;
        while (n < keys::OneMaxKeys && one[n]) ++n;
        return n;
    }
    return 0;
}

int KeyBindings::group_key(int group, int slot) const {
    if (slot < 0) return 0;
    if (group >= 0 && group < keys::HorizLaneCount)
        return slot < keys::HorizMaxKeys ? horiz[group][slot] : 0;
    if (group == keys::Group1K)
        return slot < keys::OneMaxKeys ? one[slot] : 0;
    return 0;
}

void KeyBindings::group_set(int group, int slot, int vk) {
    if (slot < 0) return;
    if (group >= 0 && group < keys::HorizLaneCount) {
        if (slot < keys::HorizMaxKeys) horiz[group][slot] = vk;
    } else if (group == keys::Group1K) {
        if (slot < keys::OneMaxKeys) one[slot] = vk;
    }
}

int group_find_key(const KeyBindings& kb, int vk, int* slot) {
    if (vk == 0) return -1;
    for (int g = 0; g < keys::GroupCount; ++g) {
        const int n = kb.group_count(g);
        for (int s = 0; s < n; ++s) {
            if (kb.group_key(g, s) == vk) {
                if (slot) *slot = s;
                return g;
            }
        }
    }
    return -1;
}

std::wstring binding_name(int idx) {
    if (idx >= 0 && idx < keys::LaneCount)
        return L"轨道 " + std::to_wstring(idx + 1) + L" · " + lane_solfege_w(idx);
    switch (idx) {
    case keys::PlayPause:   return L"播放 / 暂停";
    case keys::Restart:     return L"重新开始";
    case keys::Realign:     return L"重新对齐";
    case keys::ManualAlign: return L"手动对齐";
    case keys::Exit:        return L"退出跟弹层";
    default:            return std::wstring();
    }
}

namespace {
BindCheck bind_collision(const std::wstring& name, bool used_word) {
    BindCheck r;
    r.code = BindCheck::Code::Conflict;
    r.conflict = name;
    r.conflict_is_used = used_word;
    return r;
}
} // namespace

BindCheck key_bind_check(const KeyBindings& kb, const BindTarget& t, int vk) {
    // 支持范围：布谷接盘额外允许 Shift，其余统一 key_supported
    if (t.kind == BindKind::Brick ? !key_supported_brick(vk) : !key_supported(vk)) {
        BindCheck r;
        r.code = BindCheck::Code::Unsupported;
        return r;
    }

    if (t.kind == BindKind::Lane || t.kind == BindKind::Action) {
        const bool is_lane = (t.kind == BindKind::Lane);
        // 7 轨键与动作键共用一个命名空间，互不重复（跳过自身槽位）
        for (int i = 0; i < keys::Count; ++i) {
            if (i == t.index) continue;
            if (kb.get(i) == vk) return bind_collision(binding_name(i), false);
        }
        // 布谷接盘键不得与 7 轨键 / 动作键重叠
        for (int b = 0; b < keys::BrickKeyCount; ++b) {
            if (kb.brick_get(b) == vk) return bind_collision(brick_binding_name(b), true);
        }
        if (!is_lane) {
            // 动作键不得占用键组与布谷传说键（键组键 / 舞台键会被输入层吞掉或抢占动作键）
            const int hg = group_find_key(kb, vk);
            if (hg >= 0) return bind_collision(group_binding_name(hg), true);
            for (int b = 0; b < keys::StageKeyCount; ++b) {
                if (kb.stage_get(b) == vk) return bind_collision(stage_binding_name(b), true);
            }
            for (int b = 0; b < keys::DefenseKeyCount; ++b) {
                if (kb.defense_get(b) == vk) return bind_collision(defense_binding_name(b), true);
            }
        }
        return {};
    }

    if (t.kind == BindKind::Brick) {
        // 不与 7 轨键 / 动作键重叠（可与键组重叠：不同玩法各自生效）
        for (int i = 0; i < keys::Count; ++i) {
            if (kb.get(i) == vk) return bind_collision(binding_name(i), false);
        }
        for (int b = 0; b < keys::BrickKeyCount; ++b) {
            if (b == t.index) continue;
            if (kb.brick_get(b) == vk) return bind_collision(brick_binding_name(b), false);
        }
        return {};
    }

    if (t.kind == BindKind::Stage) {
        // 不与动作键冲突（可与 7 轨键 / 布谷接盘键 / 键组重叠）
        for (int i = keys::LaneCount; i < keys::Count; ++i) {
            if (kb.get(i) == vk) return bind_collision(binding_name(i), false);
        }
        for (int b = 0; b < keys::StageKeyCount; ++b) {
            if (b == t.index) continue;
            if (kb.stage_get(b) == vk) return bind_collision(stage_binding_name(b), false);
        }
        return {};
    }

    if (t.kind == BindKind::Defense) {
        // 布谷御环方向键：不与动作键冲突；可与 7 轨键 / 布谷传说键 / 布谷接盘键 / 键组重叠
        // （不同玩法各自生效；默认 W A S D 即与 7 轨 A S D、布谷传说 A W D 重叠）
        for (int i = keys::LaneCount; i < keys::Count; ++i) {
            if (kb.get(i) == vk) return bind_collision(binding_name(i), false);
        }
        for (int b = 0; b < keys::DefenseKeyCount; ++b) {
            if (b == t.index) continue;
            if (kb.defense_get(b) == vk) return bind_collision(defense_binding_name(b), false);
        }
        return {};
    }

    // 键组：先查同组内重复，再查跨组（只有 1K 与 2K 可重叠，两组 2K 互斥），最后查动作键
    const int g = t.index;
    const int n = kb.group_count(g);
    for (int s = 0; s < n; ++s) {
        if (s == t.slot) continue;
        if (kb.group_key(g, s) == vk) return bind_collision(group_binding_name(g), false);
    }
    const int dupGroup = group_find_key(kb, vk);
    if (dupGroup >= 0 && dupGroup != g) {
        const bool crossMode = (g == keys::Group1K) != (dupGroup == keys::Group1K);
        if (!crossMode) return bind_collision(group_binding_name(dupGroup), false);
    }
    for (int i = keys::LaneCount; i < keys::Count; ++i) {
        if (kb.get(i) == vk) return bind_collision(binding_name(i), false);
    }
    return {};
}

bool key_bindings_valid(const KeyBindings& kb) {
    // 全部经 key_bind_check 统一校验：受支持、互斥关系与各自的重叠许可
    for (int i = 0; i < keys::Count; ++i) {
        BindTarget t;
        t.kind = (i < keys::LaneCount) ? BindKind::Lane : BindKind::Action;
        t.index = i;
        if (key_bind_check(kb, t, kb.get(i)).code != BindCheck::Code::Ok) return false;
    }
    for (int g = 0; g < keys::GroupCount; ++g) {
        const int maxK = kb.group_max_keys(g);
        const int n = kb.group_count(g);
        if (maxK <= 0 || n < 1 || n > maxK) return false;
        for (int s = 0; s < n; ++s) {
            BindTarget t;
            t.kind = BindKind::Group;
            t.index = g;
            t.slot = s;
            if (key_bind_check(kb, t, kb.group_key(g, s)).code != BindCheck::Code::Ok) return false;
        }
    }
    for (int b = 0; b < keys::BrickKeyCount; ++b) {
        BindTarget t;
        t.kind = BindKind::Brick;
        t.index = b;
        if (key_bind_check(kb, t, kb.brick_get(b)).code != BindCheck::Code::Ok) return false;
    }
    for (int s = 0; s < keys::StageKeyCount; ++s) {
        BindTarget t;
        t.kind = BindKind::Stage;
        t.index = s;
        if (key_bind_check(kb, t, kb.stage_get(s)).code != BindCheck::Code::Ok) return false;
    }
    for (int s = 0; s < keys::DefenseKeyCount; ++s) {
        BindTarget t;
        t.kind = BindKind::Defense;
        t.index = s;
        if (key_bind_check(kb, t, kb.defense_get(s)).code != BindCheck::Code::Ok) return false;
    }
    return true;
}

int remap_lane_for_key(const KeyBindings& kb, int vk, int* fixed_vk) {
    if (vk <= 0) return -1;
    for (int i = 0; i < keys::LaneCount; ++i) {
        if (kb.lane[i] != vk) continue;
        // 默认键位（物理键就是游戏固定键）：不需要拦截，直接透传给游戏
        if (kb.lane[i] == keys::kGameLaneKeys[i]) return -1;
        if (fixed_vk) *fixed_vk = keys::kGameLaneKeys[i];
        return i;
    }
    return -1;
}

bool lane_remap_custom(const KeyBindings& kb) {
    for (int i = 0; i < keys::LaneCount; ++i)
        if (kb.lane[i] != keys::kGameLaneKeys[i]) return true;
    return false;
}

bool manual_align_valid(const ManualAlign& ma) {
    if (!ma.valid) return false;
    if (ma.client_w < 320 || ma.client_w > 20000 || ma.client_h < 240 || ma.client_h > 20000)
        return false;
    if (!(ma.spacing >= 8.0f && ma.spacing <= 1600.0f)) return false;
    if (!(ma.key_r >= 4.0f && ma.key_r <= 800.0f)) return false;
    if (!(ma.cx0 >= -2000.0f && ma.cx0 <= 20000.0f)) return false;
    if (!(ma.cy >= 0.0f && ma.cy <= 20000.0f)) return false;
    return true;
}

const wchar_t* lane_key_w(int lane) {
    static const wchar_t* keys[7] = {L"A", L"S", L"D", L"F", L"J", L"K", L"L"};
    return keys[std::max(0, std::min(6, lane))];
}

const wchar_t* lane_solfege_w(int lane) {
    static const wchar_t* sf[7] = {L"do", L"re", L"mi", L"fa", L"so", L"la", L"ti"};
    return sf[std::max(0, std::min(6, lane))];
}

int lane_number(int lane) {
    return std::max(0, std::min(6, lane)) + 1;
}

} // namespace studio

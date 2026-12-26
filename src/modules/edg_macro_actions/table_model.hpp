#pragma once

// Pure C++20 table snapshot model, filter/sort engine, and paced batch command
// queue for `edg_macro_actions`. Zero Anvil or Windows dependencies.

#include "core/text_utils.hpp"
#include "dsl_parser.hpp"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace edg_macro {

enum class ActionAvailability : std::uint8_t {
    Ineligible = 0,  // parent_window or button.potential is false
    Blocked = 1,     // potential true, but button.trigger is false (e.g. cost/cap/cd)
    Ready = 2,       // ready to click right now
};

struct HeaderStatSnapshot {
    std::string label;
    std::string icon;
    std::int32_t value_milli = 0;
    std::int32_t max_value = 0;
    std::uint32_t color = 0xD8B669u;
    bool available = false;
};

struct TradeGoodOption {
    std::string key;
    std::string name;
    std::int32_t frame = -1;
    std::size_t count = 0;
};

struct ProvinceRowSnapshot {
    std::int32_t province_id = 0;
    std::string name;         // UTF-8
    std::string area_name;    // UTF-8
    std::string area_key;
    std::string trade_good_key;          // raw script key (e.g. "iron", "gold")
    std::string trade_good;              // UTF-8 localized
    std::int32_t trade_good_frame = -1;  // 0-based frame index into GFX_resource_icon_small
    std::string religion_key;            // raw script key (e.g. "catholic", "hussite")
    std::string religion;                // UTF-8 localized
    std::int32_t religion_frame = -1;    // 0-based frame index into GFX_icon_religion_small
    std::string culture;                 // UTF-8 localized
    std::string owner_tag;
    std::int32_t base_tax = 0;        // whole dev (from milli / 1000)
    std::int32_t base_production = 0;
    std::int32_t base_manpower = 0;
    std::int32_t development = 0;
    std::int32_t autonomy_milli = 0;    // 0..100000
    std::int32_t devastation_milli = 0; // 0..100000
    bool is_core = false;
    bool is_state_core = false;
    std::vector<std::int32_t> custom_var_milli;     // parallel to ProvinceVar columns
    std::vector<std::uint8_t> quick_filter_matches; // parallel to page.quick_filters
    std::vector<ActionAvailability> action_states;  // parallel to page.row_actions
};

struct PageSnapshot {
    std::string page_id;
    std::string title;
    std::vector<HeaderStatSnapshot> stats;
    std::vector<ProvinceRowSnapshot> rows;
    std::vector<std::string> area_options;             // sorted unique area_name values
    std::vector<TradeGoodOption> trade_good_options;   // unique trade goods present in rows
    std::uint64_t generation = 0;
};

struct TableFilterState {
    std::string search_text;
    std::string selected_area;  // empty = all areas
    std::unordered_set<std::string> selected_trade_goods;  // empty = all trade goods
    bool only_any_ready = false;
    std::int32_t only_action_ready_index = -1;  // >= 0: require that specific action Ready
    std::vector<bool> quick_filter_on;
};

struct TableSortState {
    MacroColumnKind column = MacroColumnKind::Development;
    std::size_t var_col_index = 0;
    bool descending = true;
};

inline bool contains_case_insensitive(std::string_view haystack, std::string_view needle) {
    if (needle.empty()) return true;
    const std::string h = edg::core::ascii_lower(haystack);
    const std::string n = edg::core::ascii_lower(needle);
    return h.find(n) != std::string::npos;
}

inline bool row_passes_filter(const ProvinceRowSnapshot& row, const TableFilterState& flt) {
    if (!flt.selected_area.empty() && row.area_name != flt.selected_area) return false;
    if (!flt.selected_trade_goods.empty()) {
        const std::string& match_key = !row.trade_good_key.empty() ? row.trade_good_key : row.trade_good;
        if (flt.selected_trade_goods.find(match_key) == flt.selected_trade_goods.end()) return false;
    }
    if (!flt.search_text.empty()) {
        const bool match_name = contains_case_insensitive(row.name, flt.search_text);
        const bool match_area = contains_case_insensitive(row.area_name, flt.search_text);
        const bool match_goods = contains_case_insensitive(row.trade_good, flt.search_text);
        if (!match_name && !match_area && !match_goods) return false;
    }
    for (std::size_t i = 0; i < flt.quick_filter_on.size() && i < row.quick_filter_matches.size(); ++i) {
        if (flt.quick_filter_on[i] && row.quick_filter_matches[i] == 0) return false;
    }
    if (flt.only_action_ready_index >= 0) {
        const auto idx = static_cast<std::size_t>(flt.only_action_ready_index);
        if (idx >= row.action_states.size() || row.action_states[idx] != ActionAvailability::Ready) return false;
    } else if (flt.only_any_ready) {
        bool any = false;
        for (ActionAvailability st : row.action_states) {
            if (st == ActionAvailability::Ready) {
                any = true;
                break;
            }
        }
        if (!any) return false;
    }
    return true;
}

inline std::vector<std::size_t> build_filtered_sorted_indices(const std::vector<ProvinceRowSnapshot>& rows,
                                                              const TableFilterState& flt,
                                                              const TableSortState& sort) {
    std::vector<std::size_t> indices;
    indices.reserve(rows.size());
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (row_passes_filter(rows[i], flt)) indices.push_back(i);
    }

    auto cmp = [&](std::size_t ia, std::size_t ib) -> bool {
        const auto& a = rows[ia];
        const auto& b = rows[ib];
        int diff = 0;
        switch (sort.column) {
            case MacroColumnKind::Province:
                diff = a.name.compare(b.name);
                break;
            case MacroColumnKind::Area:
                diff = a.area_name.compare(b.area_name);
                break;
            case MacroColumnKind::TradeGood:
                diff = a.trade_good.compare(b.trade_good);
                break;
            case MacroColumnKind::BaseTax:
                diff = (a.base_tax < b.base_tax) ? -1 : (a.base_tax > b.base_tax ? 1 : 0);
                break;
            case MacroColumnKind::BaseProduction:
                diff = (a.base_production < b.base_production) ? -1 : (a.base_production > b.base_production ? 1 : 0);
                break;
            case MacroColumnKind::BaseManpower:
                diff = (a.base_manpower < b.base_manpower) ? -1 : (a.base_manpower > b.base_manpower ? 1 : 0);
                break;
            case MacroColumnKind::Development:
                diff = (a.development < b.development) ? -1 : (a.development > b.development ? 1 : 0);
                break;
            case MacroColumnKind::Autonomy:
                diff = (a.autonomy_milli < b.autonomy_milli) ? -1 : (a.autonomy_milli > b.autonomy_milli ? 1 : 0);
                break;
            case MacroColumnKind::Devastation:
                diff = (a.devastation_milli < b.devastation_milli) ? -1 : (a.devastation_milli > b.devastation_milli ? 1 : 0);
                break;
            case MacroColumnKind::Core: {
                const int ca = a.is_state_core ? 2 : (a.is_core ? 1 : 0);
                const int cb = b.is_state_core ? 2 : (b.is_core ? 1 : 0);
                diff = ca - cb;
                break;
            }
            case MacroColumnKind::Religion:
                diff = a.religion.compare(b.religion);
                break;
            case MacroColumnKind::Culture:
                diff = a.culture.compare(b.culture);
                break;
            case MacroColumnKind::Owner:
                diff = a.owner_tag.compare(b.owner_tag);
                break;
            case MacroColumnKind::ProvinceVar: {
                const std::int32_t va = sort.var_col_index < a.custom_var_milli.size() ? a.custom_var_milli[sort.var_col_index] : 0;
                const std::int32_t vb = sort.var_col_index < b.custom_var_milli.size() ? b.custom_var_milli[sort.var_col_index] : 0;
                diff = (va < vb) ? -1 : (va > vb ? 1 : 0);
                break;
            }
        }
        if (diff == 0) return a.province_id < b.province_id;
        return sort.descending ? (diff > 0) : (diff < 0);
    };
    std::stable_sort(indices.begin(), indices.end(), cmp);
    return indices;
}

// Paced batch command queue so clicking "Execute All" on 200+ provinces spreads
// work smoothly across frames and supports instant cancellation.
struct QueuedProvinceCommand {
    std::string page_id;
    std::string action_id;
    std::string tier_id;
    std::int32_t province_id = 0;
};

class BatchDispatcher {
public:
    void enqueue_many(const std::vector<QueuedProvinceCommand>& items) {
        if (items.empty()) return;
        if (queue_.empty()) {
            total_in_batch_ = 0;
            processed_in_batch_ = 0;
            succeeded_in_batch_ = 0;
        }
        for (const auto& it : items) {
            queue_.push_back(it);
        }
        total_in_batch_ += items.size();
    }

    void enqueue_one(QueuedProvinceCommand item) {
        if (queue_.empty()) {
            total_in_batch_ = 0;
            processed_in_batch_ = 0;
            succeeded_in_batch_ = 0;
        }
        queue_.push_back(std::move(item));
        ++total_in_batch_;
    }

    void cancel() {
        queue_.clear();
        total_in_batch_ = 0;
        processed_in_batch_ = 0;
        succeeded_in_batch_ = 0;
    }

    bool empty() const noexcept { return queue_.empty(); }
    std::size_t pending() const noexcept { return queue_.size(); }
    std::size_t total() const noexcept { return total_in_batch_; }
    std::size_t processed() const noexcept { return processed_in_batch_; }
    std::size_t succeeded() const noexcept { return succeeded_in_batch_; }

    // Pops up to `budget` items and invokes `exec(item) -> bool`.
    // Returns number of commands attempted in this tick.
    template <class Fn>
    std::size_t step(std::size_t budget, Fn&& exec) {
        const std::size_t limit = std::max<std::size_t>(1, budget);
        std::size_t ran = 0;
        while (!queue_.empty() && ran < limit) {
            QueuedProvinceCommand cmd = std::move(queue_.front());
            queue_.pop_front();
            ++ran;
            ++processed_in_batch_;
            if (exec(cmd)) {
                ++succeeded_in_batch_;
            }
        }
        return ran;
    }

private:
    std::deque<QueuedProvinceCommand> queue_;
    std::size_t total_in_batch_ = 0;
    std::size_t processed_in_batch_ = 0;
    std::size_t succeeded_in_batch_ = 0;
};

}  // namespace edg_macro

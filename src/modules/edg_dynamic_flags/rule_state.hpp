#pragma once

// Pure C++20 rule index, trigger deduplication, country dynamic-flag state store,
// and round-robin AI evaluation scheduler.

#include "modules/edg_dynamic_flags/rule_parser.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace edg::dynamic_flags {

struct IndexedRule {
    std::string id;
    std::string flag_path;
    std::int32_t priority = 100;
    std::uint32_t load_order = 0;
    bool override_revolutionary = false;
    bool override_custom_flag = false;
    std::uint32_t trigger_index = 0;
    std::int32_t atlas_slot = -1;  // Filled once the flag image is packed into an atlas page.
};

struct UniqueTriggerDef {
    std::string text;
    std::string source_label;
};

class RuleIndex {
public:
    void build(const std::vector<FlagRule>& raw_rules) {
        rules_.clear();
        unique_triggers_.clear();
        tag_rules_.clear();
        global_rules_.clear();

        std::unordered_map<std::string, std::uint32_t> trig_dedup;
        trig_dedup.reserve(raw_rules.size());

        rules_.reserve(raw_rules.size());
        for (const FlagRule& r : raw_rules) {
            std::uint32_t tid = 0;
            const auto it = trig_dedup.find(r.trigger_text);
            if (it != trig_dedup.end()) {
                tid = it->second;
            } else {
                tid = static_cast<std::uint32_t>(unique_triggers_.size());
                trig_dedup.emplace(r.trigger_text, tid);
                unique_triggers_.push_back(UniqueTriggerDef{r.trigger_text, r.source_label});
            }

            const std::uint32_t rid = static_cast<std::uint32_t>(rules_.size());
            rules_.push_back(IndexedRule{
                r.id,
                r.flag_path,
                r.priority,
                r.load_order,
                r.override_revolutionary,
                r.override_custom_flag,
                tid,
                -1,
            });

            if (r.tags.empty()) {
                global_rules_.push_back(rid);
            } else {
                for (const std::string& tag : r.tags) {
                    tag_rules_[tag].push_back(rid);
                }
            }
        }

        auto cmp = [&](std::uint32_t a, std::uint32_t b) {
            const IndexedRule& ra = rules_[a];
            const IndexedRule& rb = rules_[b];
            if (ra.priority != rb.priority) return ra.priority > rb.priority;
            return ra.load_order > rb.load_order;
        };
        std::sort(global_rules_.begin(), global_rules_.end(), cmp);
        for (auto& kv : tag_rules_) {
            std::sort(kv.second.begin(), kv.second.end(), cmp);
        }
    }

    const std::vector<IndexedRule>& rules() const noexcept { return rules_; }
    std::vector<IndexedRule>& rules_mut() noexcept { return rules_; }
    const std::vector<UniqueTriggerDef>& unique_triggers() const noexcept { return unique_triggers_; }
    bool has_global_rules() const noexcept { return !global_rules_.empty(); }

    bool country_has_candidate_rules(std::string_view tag_upper) const {
        if (!global_rules_.empty()) return true;
        return tag_rules_.find(std::string(tag_upper)) != tag_rules_.end();
    }

    // Collects all candidate rule indices for `tag_upper`, sorted by priority desc then load_order desc.
    void collect_candidates_for_tag(std::string_view tag_upper, std::vector<std::uint32_t>& out) const {
        out.clear();
        const auto it = tag_rules_.find(std::string(tag_upper));
        if (it == tag_rules_.end() && global_rules_.empty()) return;

        if (it == tag_rules_.end()) {
            out = global_rules_;
            return;
        }
        if (global_rules_.empty()) {
            out = it->second;
            return;
        }

        const auto& specific = it->second;
        out.reserve(specific.size() + global_rules_.size());
        std::size_t i = 0;
        std::size_t j = 0;
        auto higher = [&](std::uint32_t a, std::uint32_t b) {
            const IndexedRule& ra = rules_[a];
            const IndexedRule& rb = rules_[b];
            if (ra.priority != rb.priority) return ra.priority > rb.priority;
            return ra.load_order > rb.load_order;
        };
        while (i < specific.size() && j < global_rules_.size()) {
            if (higher(specific[i], global_rules_[j])) {
                out.push_back(specific[i++]);
            } else {
                out.push_back(global_rules_[j++]);
            }
        }
        while (i < specific.size()) out.push_back(specific[i++]);
        while (j < global_rules_.size()) out.push_back(global_rules_[j++]);
    }

private:
    std::vector<IndexedRule> rules_;
    std::vector<UniqueTriggerDef> unique_triggers_;
    std::unordered_map<std::string, std::vector<std::uint32_t>> tag_rules_;
    std::vector<std::uint32_t> global_rules_;
};

struct CountryFlagState {
    std::int32_t orig_slot = 0;
    std::uint8_t orig_has_flag = 0;
    bool active = false;
    std::int32_t active_slot = -1;
    std::uint32_t active_rule_index = 0xFFFFFFFFu;
    bool override_revolutionary = false;
    bool override_custom_flag = false;
    std::uint32_t generation = 0;
};

struct StateChangeResult {
    bool changed = false;
    std::int32_t new_slot = 0;
    std::uint8_t new_has_flag = 0;
    std::uint32_t new_generation = 0;
};

class DynamicFlagStateStore {
public:
    void init_from_baseline(const std::vector<std::int32_t>& orig_slots,
                            const std::vector<std::uint8_t>& orig_has_flags) {
        const std::size_t n = std::min(orig_slots.size(), orig_has_flags.size());
        states_.assign(n, CountryFlagState{});
        for (std::size_t i = 0; i < n; ++i) {
            states_[i].orig_slot = orig_slots[i];
            states_[i].orig_has_flag = orig_has_flags[i];
        }
        global_generation_ = 1;
    }

    std::size_t size() const noexcept { return states_.size(); }
    std::uint32_t global_generation() const noexcept { return global_generation_; }

    const CountryFlagState* get(std::int32_t tag_index) const noexcept {
        if (tag_index < 0 || static_cast<std::size_t>(tag_index) >= states_.size()) return nullptr;
        return &states_[static_cast<std::size_t>(tag_index)];
    }

    StateChangeResult apply_match(std::int32_t tag_index, const IndexedRule* matched, std::uint32_t rule_index) noexcept {
        StateChangeResult res{};
        if (tag_index < 0 || static_cast<std::size_t>(tag_index) >= states_.size()) return res;
        CountryFlagState& st = states_[static_cast<std::size_t>(tag_index)];

        if (matched != nullptr && matched->atlas_slot >= 0) {
            const bool same = st.active && st.active_slot == matched->atlas_slot &&
                              st.override_revolutionary == matched->override_revolutionary &&
                              st.override_custom_flag == matched->override_custom_flag;
            st.active_rule_index = rule_index;
            if (same) return res;

            st.active = true;
            st.active_slot = matched->atlas_slot;
            st.override_revolutionary = matched->override_revolutionary;
            st.override_custom_flag = matched->override_custom_flag;
            ++st.generation;
            ++global_generation_;

            res.changed = true;
            res.new_slot = st.active_slot;
            res.new_has_flag = 1u;
            res.new_generation = st.generation;
            return res;
        }

        if (!st.active) return res;

        st.active = false;
        st.active_slot = -1;
        st.active_rule_index = 0xFFFFFFFFu;
        st.override_revolutionary = false;
        st.override_custom_flag = false;
        ++st.generation;
        ++global_generation_;

        res.changed = true;
        res.new_slot = st.orig_slot;
        res.new_has_flag = st.orig_has_flag;
        res.new_generation = st.generation;
        return res;
    }

    // Resets all active overrides back to baseline and returns every tag_index that changed.
    std::vector<std::int32_t> reset_all() {
        std::vector<std::int32_t> changed;
        for (std::size_t i = 0; i < states_.size(); ++i) {
            CountryFlagState& st = states_[i];
            if (!st.active) continue;
            st.active = false;
            st.active_slot = -1;
            st.active_rule_index = 0xFFFFFFFFu;
            st.override_revolutionary = false;
            st.override_custom_flag = false;
            ++st.generation;
            changed.push_back(static_cast<std::int32_t>(i));
        }
        if (!changed.empty()) ++global_generation_;
        return changed;
    }

    bool should_override_revolutionary(std::int32_t tag_index) const noexcept {
        const CountryFlagState* st = get(tag_index);
        return st != nullptr && st->active && st->override_revolutionary;
    }

    bool should_override_custom_flag(std::int32_t tag_index) const noexcept {
        const CountryFlagState* st = get(tag_index);
        return st != nullptr && st->active && st->override_custom_flag;
    }

private:
    std::vector<CountryFlagState> states_;
    std::uint32_t global_generation_ = 0;
};

class RoundRobinBatcher {
public:
    void reset() noexcept { cursor_ = 0; }

    template <class T>
    std::vector<T> next_batch(const std::vector<T>& items, std::size_t max_count) {
        std::vector<T> out;
        if (items.empty() || max_count == 0) return out;
        if (cursor_ >= items.size()) cursor_ = 0;
        const std::size_t take = std::min(max_count, items.size());
        out.reserve(take);
        for (std::size_t k = 0; k < take; ++k) {
            out.push_back(items[cursor_]);
            cursor_ = (cursor_ + 1u) % items.size();
        }
        return out;
    }

private:
    std::size_t cursor_ = 0;
};

}  // namespace edg::dynamic_flags

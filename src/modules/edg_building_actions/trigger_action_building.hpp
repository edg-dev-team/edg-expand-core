#pragma once

// `edg_action_building`: context-aware trigger registered via core::TriggerEngine
// for use inside building lifecycle on_actions (on_built, on_destroyed,
// on_obsolete, on_construction_started, on_construction_canceled).
//
// Supports:
//   edg_action_building = temple
//   edg_action_building = {
//       building = temple             # repeatable
//       buildings = "temple cathedral" # space/comma-separated whitelist
//       is_manufactory = yes          # optional
//       min_cost = 100                # optional
//       max_cost = 500                # optional
//       hidden = no                   # optional
//       tooltip = MY_LOC_KEY          # optional
//   }

#include "building_filter.hpp"
#include "core/localisation.hpp"
#include "core/trigger_engine.hpp"

#include <atomic>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>

namespace edg_building_actions {

using namespace edg::core;

struct CompiledActionBuildingTrigger {
    BuildingFilterSpec filter;
    bool hidden = false;
    std::string custom_tooltip_key;
};

inline void add_building_keys(BuildingFilterSpec& spec, std::string_view raw) {
    std::size_t i = 0;
    const std::size_t n = raw.size();
    while (i < n) {
        while (i < n && (std::isspace(static_cast<unsigned char>(raw[i])) || raw[i] == ',' || raw[i] == ';')) ++i;
        const std::size_t start = i;
        while (i < n && !std::isspace(static_cast<unsigned char>(raw[i])) && raw[i] != ',' && raw[i] != ';') ++i;
        if (i > start) {
            spec.allowed_keys_lower.push_back(ascii_lower(raw.substr(start, i - start)));
        }
    }
}

inline bool parse_i32_literal(std::string_view raw, std::int32_t& out) noexcept {
    const std::string_view s = trim_ascii_view(raw);
    if (s.empty()) return false;
    std::int32_t v = 0;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || ptr != s.data() + s.size()) return false;
    out = v;
    return true;
}

inline void* compile_action_building(const RawBlock& block) {
    auto* trig = new CompiledActionBuildingTrigger();
    if (!block.is_block) {
        add_building_keys(trig->filter, block.plain_value);
        return trig;
    }

    for (const RawMember& m : block.members) {
        const std::string k = ascii_lower(trim_ascii_view(m.name));
        const std::string_view v = trim_ascii_view(m.value);

        if (k == "building" || k == "buildings" || k == "which" || k == "type") {
            add_building_keys(trig->filter, v);
            continue;
        }
        if (k == "is_manufactory" || k == "manufactory") {
            if (const auto b = parse_bool_literal(v)) {
                trig->filter.require_manufactory = *b;
            }
            continue;
        }
        if (k == "min_cost") {
            std::int32_t c = 0;
            if (parse_i32_literal(v, c)) trig->filter.min_cost = c;
            continue;
        }
        if (k == "max_cost") {
            std::int32_t c = 0;
            if (parse_i32_literal(v, c)) trig->filter.max_cost = c;
            continue;
        }
        if (k == "hidden") {
            if (const auto b = parse_bool_literal(v)) trig->hidden = *b;
            continue;
        }
        if (k == "tooltip" || k == "custom_tooltip") {
            trig->custom_tooltip_key.assign(v);
            continue;
        }
    }
    return trig;
}

inline bool evaluate_action_building(void* compiled, void*) {
    const auto* trig = static_cast<const CompiledActionBuildingTrigger*>(compiled);
    if (!trig) return false;
    const ActiveBuildingContext* ctx = current_active_building();
    if (!ctx) return false;
    return matches_building_filter(trig->filter, *ctx);
}

inline std::string describe_action_building(void* compiled, void*, bool invert) {
    const auto* trig = static_cast<const CompiledActionBuildingTrigger*>(compiled);
    if (!trig || trig->hidden) return {};

    if (!trig->custom_tooltip_key.empty()) {
        const std::string loc = localise_key_or_empty(trig->custom_tooltip_key.c_str());
        return loc.empty() ? trig->custom_tooltip_key : loc;
    }

    std::string label;
    for (std::size_t i = 0; i < trig->filter.allowed_keys_lower.size(); ++i) {
        if (i > 0) label += ", ";
        const std::string& key = trig->filter.allowed_keys_lower[i];
        const std::string bkey = "building_" + key;
        const std::string loc = localise_key_or_empty(bkey.c_str());
        label += (!loc.empty() && loc != bkey) ? loc : key;
    }
    if (label.empty()) {
        if (trig->filter.require_manufactory.has_value()) {
            label = *trig->filter.require_manufactory ? "Manufactory" : "Non-Manufactory";
        } else {
            label = "Building";
        }
    }

    const bool zh = should_use_zh_game_text();
    if (zh) {
        return invert
            ? (std::string("触发建筑不是 \xA7Y") + label + "\xA7!")
            : (std::string("触发建筑为 \xA7Y") + label + "\xA7!");
    }
    return invert
        ? (std::string("Triggering building is NOT \xA7Y") + label + "\xA7!")
        : (std::string("Triggering building is \xA7Y") + label + "\xA7!");
}

inline void destroy_action_building(void* compiled) {
    delete static_cast<CompiledActionBuildingTrigger*>(compiled);
}

inline bool register_action_building(TriggerEngine& engine, const std::atomic<bool>* module_suspended) {
    TriggerSpec spec;
    spec.key = "edg_action_building";
    spec.accepts_block = true;
    spec.accepts_plain = true;
    spec.module_suspended = module_suspended;
    spec.compile = &compile_action_building;
    spec.evaluate = &evaluate_action_building;
    spec.describe = &describe_action_building;
    spec.destroy = &destroy_action_building;
    return engine.register_trigger(std::move(spec));
}

}  // namespace edg_building_actions

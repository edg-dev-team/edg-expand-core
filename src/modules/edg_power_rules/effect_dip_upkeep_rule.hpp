#pragma once

// Custom script effect `edg_set_dip_upkeep_rule`:
//
//   edg_set_dip_upkeep_rule = {
//       min_monthly_dip = 3              # Floor for net monthly DIP gain under excess relations
//       floor_mode = relations_only      # relations_only (default) | total_net
//       ignore_over_limit = yes          # Shortcut for penalty_multiplier = 0
//       penalty_multiplier = 0.5         # Scale excess diplomatic relations penalty (x1000)
//       max_penalty = 2                  # Hard cap on excess relations penalty (-1 disables)
//       tooltip_key = MY_LOC_KEY         # Optional custom localisation key for hover tooltip
//       reset = yes                      # Optional: reset previous fields before applying block
//       clear = yes                      # Optional: clear all active rules on this country
//   }

#include "core/effect_engine.hpp"
#include "core/localisation.hpp"
#include "power_rule_math.hpp"
#include "rule_store.hpp"
#include "settings.gen.hpp"

#include <atomic>
#include <cstdint>
#include <string>

namespace edg_power {

namespace dip_upkeep_effect_detail {

inline std::atomic<std::uint32_t> g_diag_budget{64};

inline void diag_log(const std::string& msg) noexcept {
    if (!cfg::power_rules_debug_log.get()) return;
    if (g_diag_budget.load(std::memory_order_relaxed) == 0) return;
    const std::uint32_t prev = g_diag_budget.fetch_sub(1, std::memory_order_relaxed);
    if (prev == 0 || prev > 64) return;
    try {
        anvil::Host{}.info("[edg-power-rules] {}", msg);
    } catch (...) {
    }
}

inline void* compile_block(const RawBlock& block) {
    auto* patch = new DipUpkeepRulePatch();
    bool has_any_valid = false;

    for (const auto& m : block.members) {
        const std::string key = to_lower_ascii(trim_ascii(m.name));
        const std::string val = trim_ascii(m.value);

        if (key == "clear") {
            if (const auto b = parse_bool_literal(val)) {
                patch->clear = *b;
                has_any_valid = true;
            }
        } else if (key == "reset") {
            if (const auto b = parse_bool_literal(val)) {
                patch->reset = *b;
                has_any_valid = true;
            }
        } else if (key == "ignore_over_limit" || key == "no_penalty") {
            if (const auto b = parse_bool_literal(val)) {
                patch->multiplier_milli = *b ? 0 : 1000;
                has_any_valid = true;
            }
        } else if (key == "penalty_multiplier" || key == "penalty_scale") {
            if (const auto fp = parse_fixed_milli(val)) {
                const std::int64_t clamped = *fp < 0 ? 0 : (*fp > 100000LL ? 100000LL : *fp);
                patch->multiplier_milli = static_cast<std::int32_t>(clamped);
                has_any_valid = true;
            }
        } else if (key == "max_penalty") {
            if (const auto n = parse_int_literal(val)) {
                patch->max_penalty = *n;
                has_any_valid = true;
            }
        } else if (key == "min_monthly_dip" || key == "min_monthly_gain") {
            if (const auto n = parse_int_literal(val)) {
                patch->min_monthly_dip = *n;
                has_any_valid = true;
            }
        } else if (key == "floor_mode") {
            const std::string low_val = to_lower_ascii(val);
            if (low_val == "relations_only" || low_val == "relations") {
                patch->floor_mode = FloorMode::RelationsOnly;
                has_any_valid = true;
            } else if (low_val == "total_net" || low_val == "total") {
                patch->floor_mode = FloorMode::TotalNet;
                has_any_valid = true;
            }
        } else if (key == "tooltip_key" || key == "tooltip") {
            const std::string low_val = to_lower_ascii(val);
            if (val.empty() || low_val == "none" || low_val == "default") {
                patch->tooltip_key_hash = 0;
                patch->tooltip_key_text.clear();
            } else {
                patch->tooltip_key_hash = TooltipKeyRegistry::instance().register_key(val);
                patch->tooltip_key_text = val;
            }
            has_any_valid = true;
        }
    }

    if (!has_any_valid) {
        delete patch;
        return nullptr;
    }

    diag_log("compiled edg_set_dip_upkeep_rule (clear=" + std::string(patch->clear ? "yes" : "no") +
             ", reset=" + std::string(patch->reset ? "yes" : "no") +
             ", has_mult=" + std::string(patch->multiplier_milli.has_value() ? "yes" : "no") +
             ", has_max=" + std::string(patch->max_penalty.has_value() ? "yes" : "no") +
             ", has_floor=" + std::string(patch->min_monthly_dip.has_value() ? "yes" : "no") + ")");
    return patch;
}

inline void execute_block(void* compiled, void* scope) {
    const auto* patch = static_cast<const DipUpkeepRulePatch*>(compiled);
    if (patch == nullptr || scope == nullptr) return;

    const std::uintptr_t country = country_from_scope(scope);
    if (country == 0) return;

    const DipUpkeepRule current =
        read_dip_upkeep_rule(reinterpret_cast<const void*>(country)).value_or(DipUpkeepRule{});
    const DipUpkeepRule updated = apply_rule_patch(current, *patch);

    const bool ok = write_dip_upkeep_rule(country, updated);
    diag_log("executed edg_set_dip_upkeep_rule -> ok=" + std::string(ok ? "true" : "false") +
             ", active=" + std::string(updated.active ? "true" : "false") +
             ", flags=" + std::to_string(updated.pack_flags()) +
             ", mult=" + std::to_string(updated.multiplier_milli) +
             ", floor=" + std::to_string(updated.min_monthly_dip));
}

inline std::string describe_block(void* compiled, void*) {
    const auto* patch = static_cast<const DipUpkeepRulePatch*>(compiled);
    if (patch == nullptr) return {};

    if (patch->clear) {
        return edg::core::lookup_game_ui_text(edg::core::i18n_key::power_rules_dip_clear_desc,
                                              "EDG_SET_DIP_UPKEEP_CLEAR_DESC");
    }

    if (patch->multiplier_milli.has_value() && *patch->multiplier_milli == 0) {
        return edg::core::lookup_game_ui_text(edg::core::i18n_key::power_rules_dip_waived_desc,
                                              "EDG_SET_DIP_UPKEEP_WAIVED_DESC");
    }

    if (patch->min_monthly_dip.has_value()) {
        const std::string val_s = std::to_string(*patch->min_monthly_dip);
        std::string text = edg::core::lookup_game_ui_text(edg::core::i18n_key::power_rules_dip_floor_desc,
                                                          "EDG_SET_DIP_UPKEEP_FLOOR_DESC");
        // Preserve backward-compatible $VAL$ substitution for mod .yml overrides.
        for (std::size_t pos = text.find("$VAL$"); pos != std::string::npos; pos = text.find("$VAL$", pos)) {
            text.replace(pos, 5, val_s);
            pos += val_s.size();
        }
        return edg::core::format_i18n_template(text, {{"val", val_s}});
    }

    if (patch->max_penalty.has_value() && *patch->max_penalty >= 0) {
        const std::string val_s = std::to_string(*patch->max_penalty);
        return edg::core::format_game_ui_text(edg::core::i18n_key::power_rules_dip_max_penalty_desc,
                                              {{"val", val_s}});
    }

    if (patch->multiplier_milli.has_value()) {
        const std::string pct_s = std::to_string((*patch->multiplier_milli) / 10);
        return edg::core::format_game_ui_text(edg::core::i18n_key::power_rules_dip_scaled_desc,
                                              {{"pct", pct_s}});
    }

    return {};
}

inline void destroy_block(void* compiled) {
    delete static_cast<DipUpkeepRulePatch*>(compiled);
}

}  // namespace dip_upkeep_effect_detail

inline bool register_dip_upkeep_rule_effect(edg::core::EffectEngine& engine, const std::atomic<bool>* suspended_flag = nullptr) {
    edg::core::EffectSpec spec;
    spec.module_suspended = suspended_flag;
    spec.key = "edg_set_dip_upkeep_rule";
    spec.accepts_block = true;
    spec.accepts_plain = false;
    spec.compile = &dip_upkeep_effect_detail::compile_block;
    spec.execute = &dip_upkeep_effect_detail::execute_block;
    spec.describe = &dip_upkeep_effect_detail::describe_block;
    spec.destroy = &dip_upkeep_effect_detail::destroy_block;
    return engine.register_effect(std::move(spec));
}

}  // namespace edg_power

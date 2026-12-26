#pragma once

// Core engine hooks for edg-power-rules:
//   1. Function hook on CCountry::CalcMonthlyPowerExpenses (0x384A60):
//      Synchronizes monthly power tick, topbar/court tooltips, court +X display & color,
//      months-to-reach-power ETA, and annexation/AI balance calculation in one place.
//   2. Call redirect at CAlertManager::Update (0xDFA674 -> 0x129290):
//      Synchronizes alert_over_diplomatic_relations (alert 0x24) visibility and $VAL$.

#include "core/game_bridge.hpp"
#include "core/localisation.hpp"
#include "power_rule_math.hpp"
#include "rule_store.hpp"
#include "settings.gen.hpp"

#include <atomic>
#include <cstdint>
#include <string>

namespace edg_power {

inline constexpr std::int32_t kPowerTypeDip = 1;

class ExpensesHookManager {
public:
    static ExpensesHookManager& instance() noexcept {
        static ExpensesHookManager mgr;
        return mgr;
    }

    void install(anvil::Host& host) {
        host.hook(expenses_hook_, sym::calc_monthly_power_expenses, &detour_calc_expenses);
        host.redirect(alert_call_hook_, sym::alert_over_dip_relations_call, &detour_alert_over_dip_rel);
    }

    void set_suspended(bool s) noexcept { suspended_.store(s, std::memory_order_release); }
    bool is_suspended() const noexcept { return suspended_.load(std::memory_order_acquire); }

private:
    anvil::HookOf<sym::calc_monthly_power_expenses> expenses_hook_;
    anvil::FunctionHook<std::int32_t(const void*)> alert_call_hook_;
    std::atomic<bool> suspended_{false};
    std::atomic<std::uint32_t> diag_budget_{64};

    void diag_log(const std::string& msg) noexcept {
        if (!cfg::power_rules_debug_log.get()) return;
        if (diag_budget_.load(std::memory_order_relaxed) == 0) return;
        const std::uint32_t prev = diag_budget_.fetch_sub(1, std::memory_order_relaxed);
        if (prev == 0 || prev > 64) return;
        try {
            anvil::Host{}.info("[edg-power-rules] {}", msg);
        } catch (...) {
        }
    }

    static std::string resolve_tooltip_label(const DipUpkeepRule& rule) {
        // 1. Explicit custom tooltip_key registered at parse time
        if (rule.tooltip_key_hash != 0) {
            if (const auto key = TooltipKeyRegistry::instance().lookup(rule.tooltip_key_hash)) {
                if (const auto loc = try_localise_key(key->c_str())) return *loc;
            }
        }
        // 2. Mode-specific .yml override (legacy EDG_DIP_UPKEEP_* -> EDG_UI_POWER_RULES_*)
        //    or generic EDG_DIP_UPKEEP_RELIEF, then external i18n/*.toml / baked fallback.
        if (rule.is_exempt()) {
            if (const auto loc = try_localise_key("EDG_DIP_UPKEEP_WAIVED")) return *loc;
            if (const auto loc = try_localise_key("EDG_DIP_UPKEEP_RELIEF")) return *loc;
            return edg::core::lookup_game_ui_text(edg::core::i18n_key::power_rules_dip_relief_waived);
        }
        if (rule.has_min_monthly_dip) {
            if (const auto loc = try_localise_key("EDG_DIP_UPKEEP_FLOOR_RELIEF")) return *loc;
            if (const auto loc = try_localise_key("EDG_DIP_UPKEEP_RELIEF")) return *loc;
            return edg::core::lookup_game_ui_text(edg::core::i18n_key::power_rules_dip_relief_floor);
        }
        return edg::core::lookup_game_ui_text(edg::core::i18n_key::power_rules_dip_relief_generic,
                                              "EDG_DIP_UPKEEP_RELIEF");
    }

    static void append_relief_tooltip(void* out_tooltip, const DipUpkeepRule& rule, std::int32_t relief) {
        if (out_tooltip == nullptr || relief == 0) return;
        try {
            std::string line;
            if (!game_string_ends_with_newline(reinterpret_cast<std::uintptr_t>(out_tooltip))) {
                line.push_back('\n');
            }
            line += resolve_tooltip_label(rule);
            line += ": ";
            if (relief > 0) {
                line += "\xA7G+";
                line += std::to_string(relief);
                line += "\xA7!\n";
            } else {
                line += "\xA7R";
                line += std::to_string(relief);
                line += "\xA7!\n";
            }
            append_game_string(out_tooltip, line);
        } catch (...) {
        }
    }

    static std::int32_t detour_calc_expenses(const void* country, std::int32_t power_type,
                                             void* out_tooltip) noexcept {
        auto& mgr = instance();
        const std::int32_t orig_total = mgr.expenses_hook_.next(country, power_type, out_tooltip);

        static thread_local bool t_in_hook = false;
        if (t_in_hook || mgr.is_suspended() || power_type != kPowerTypeDip || country == nullptr) {
            return orig_total;
        }

        const auto rule = read_dip_upkeep_rule(country);
        if (!rule.has_value()) {
            return orig_total;
        }

        const std::int32_t raw_rel = read_raw_excess_dip_relations(country);
        if (raw_rel <= 0 && !(rule->has_min_monthly_dip && rule->floor_mode == FloorMode::TotalNet)) {
            return orig_total;
        }

        t_in_hook = true;
        std::int32_t gross_income = 0;
        if (rule->has_min_monthly_dip) {
            if (!call_calc_monthly_power_income_seh(country, kPowerTypeDip, true, gross_income)) {
                t_in_hook = false;
                return orig_total;
            }
        }

        const DipUpkeepEval eval = evaluate_dip_upkeep_rule(*rule, raw_rel, orig_total, gross_income);
        if (out_tooltip != nullptr && eval.relief != 0) {
            append_relief_tooltip(out_tooltip, *rule, eval.relief);
        }

        if (eval.relief != 0) {
            mgr.diag_log("dip expenses adjusted: raw_rel=" + std::to_string(raw_rel) +
                         ", orig_total=" + std::to_string(orig_total) +
                         ", income=" + std::to_string(gross_income) +
                         ", eff_rel=" + std::to_string(eval.effective_rel_penalty) +
                         ", final_total=" + std::to_string(eval.final_total_expenses) +
                         ", relief=" + std::to_string(eval.relief));
        }

        t_in_hook = false;
        return eval.final_total_expenses;
    }

    static std::int32_t detour_alert_over_dip_rel(const void* country) noexcept {
        auto& mgr = instance();
        const std::int32_t raw_excess = mgr.alert_call_hook_.next(country);
        if (mgr.is_suspended() || country == nullptr || raw_excess <= 0) {
            return raw_excess;
        }

        const auto rule = read_dip_upkeep_rule(country);
        if (!rule.has_value()) {
            return raw_excess;
        }

        // Fast path for complete exemption: no need to call calc_expenses or calc_income.
        if (rule->is_exempt()) {
            return 0;
        }

        // Evaluate exact effective relations cost via original expenses (no hook recursion).
        const std::int32_t orig_total = mgr.expenses_hook_.next(country, kPowerTypeDip, nullptr);
        std::int32_t gross_income = 0;
        if (rule->has_min_monthly_dip) {
            if (!call_calc_monthly_power_income_seh(country, kPowerTypeDip, true, gross_income)) {
                return raw_excess;
            }
        }

        const DipUpkeepEval eval = evaluate_dip_upkeep_rule(*rule, raw_excess, orig_total, gross_income);
        return eval.effective_rel_penalty;
    }
};

}  // namespace edg_power

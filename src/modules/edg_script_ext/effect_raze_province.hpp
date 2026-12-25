#pragma once

// P1: `edg_raze_province` (Effect) and `edg_can_raze_province` (Trigger).
// Exposes EU4's province raze mechanic as a general, extensible, parameterized
// native primitive supporting both single-province and country-wide (`all_eligible = yes`)
// execution, optional cooldown modifier toggle, custom cooldown duration, mil-tech decay
// control, bonus gold/unity/core grants, and native `on_raze` dispatch.

#include "core/effect_engine.hpp"
#include "core/trigger_engine.hpp"
#include "formula_expr.hpp"
#include "formula_runtime.hpp"
#include "primitive_logic.hpp"
#include "script_bridge.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace edg_script {

struct RazeEligibilityOpts {
    bool check_eligibility = true;
    bool allow_core = false;
    bool ignore_cooldown = false;
    bool require_controlled = true;
    bool require_owned = true;
    std::int32_t min_development_int = 4;  // default > 3 total development
    std::string cooldown_modifier = "province_razed";
};

inline bool check_province_raze_eligible(std::uintptr_t prov_addr,
                                         std::uint64_t actor_tag,
                                         const RazeEligibilityOpts& opts) {
    if (prov_addr < 0x10000 || !tag_is_valid(actor_tag)) return false;
    if (!opts.check_eligibility) return true;

    const std::int16_t actor_idx = tag_index(actor_tag);
    if (opts.require_owned) {
        std::uint64_t own_tag = kInvalidTag;
        if (!safe_read(prov_addr + g_layout.province_owner, own_tag) ||
            !tag_is_valid(own_tag) || tag_index(own_tag) != actor_idx) {
            return false;
        }
    }
    if (opts.require_controlled) {
        std::uint64_t ctrl_tag = kInvalidTag;
        if (!safe_read(prov_addr + g_layout.province_controller, ctrl_tag) ||
            !tag_is_valid(ctrl_tag) || tag_index(ctrl_tag) != actor_idx) {
            return false;
        }
    }

    // Total development check
    std::int32_t tax = 0, prod = 0, mp = 0;
    if (!safe_read(prov_addr + g_layout.province_base_tax, tax) ||
        !safe_read(prov_addr + g_layout.province_base_prod, prod) ||
        !safe_read(prov_addr + g_layout.province_base_mp, mp)) {
        return false;
    }
    const std::int32_t total_int = (tax + prod + mp) / 1000;
    if (total_int < opts.min_development_int) return false;
    if ((tax / 1000) <= 1 && (prod / 1000) <= 1 && (mp / 1000) <= 1) return false;

    // Core check (vanilla forbids razing full cores; territorial cores are non-full cores, or check full vs any)
    if (!opts.allow_core) {
        if (province_has_full_core_of(prov_addr, actor_tag)) return false;
    }

    // Cooldown check: check both active `cooldown_modifier` (e.g. `province_razed`) and vanilla `last_razed` timestamp
    if (!opts.ignore_cooldown) {
        if (!opts.cooldown_modifier.empty()) {
            if (const void* cdef = call_find_valid_static_modifier_seh(opts.cooldown_modifier.c_str())) {
                std::uintptr_t mbeg = 0, mend = 0;
                if (safe_read(prov_addr + 0x2F0, mbeg) && safe_read(prov_addr + 0x2F8, mend) && mend > mbeg) {
                    const std::size_t n = std::min<std::size_t>((mend - mbeg) / 8, 512);
                    for (std::size_t i = 0; i < n; ++i) {
                        std::uintptr_t item = 0;
                        const void* item_def = nullptr;
                        if (safe_read(mbeg + i * 8, item) && item >= 0x10000 &&
                            safe_read(item + 0x30, item_def) && item_def == cdef) {
                            return false;
                        }
                    }
                }
            }
        }
        const std::uintptr_t root = game_root_ptr();
        std::int32_t cur_date = 0, last_razed = 0;
        if (root != 0 && safe_read(root + g_layout.root_current_date, cur_date) &&
            safe_read(prov_addr + g_layout.province_last_razed, last_razed) && last_razed > 0) {
            // 20 years = 20 * 8760 hours (0x2238)
            if (last_razed + 20 * 0x2238 > cur_date) return false;
        }
    }

    return true;
}

struct CompiledRazeProvinceEffect {
    FormulaContext ctx;

    bool has_who = false;
    std::string who_text;
    NativeScopeTarget who_target;

    bool all_eligible = false;
    RazeEligibilityOpts elig;

    bool apply_cooldown_modifier = true;
    std::int32_t cooldown_days = 7300;
    bool update_raze_timestamp = true;
    bool update_timestamp_explicit = false;

    bool use_raze_power_gain = true;
    bool respect_mil_tech_decay = true;
    bool use_vanilla_third_rounding = true;
    std::int64_t dev_reduce_ratio_milli = 333;

    bool has_power_mult_expr = false;
    FormulaProgram power_mult_prog;
    std::int64_t power_mult_const_milli = 1000;

    std::int64_t base_power_per_dev_milli = 25000;
    std::int64_t devastation_delta_milli = 10000;
    bool remove_loot = true;
    std::int64_t unity_per_dev_milli = 500;
    std::int64_t gold_per_dev_milli = 0;

    RazeCoreGrant grant_core = RazeCoreGrant::None;
    bool fire_on_raze = true;

    std::string save_razed_dev_to;
    std::string save_razed_count_to;

    bool hidden = false;
    std::string custom_tooltip_key;
    std::string parse_warning;
};

inline void* compile_raze_province(const RawBlock& block) {
    auto* eff = new CompiledRazeProvinceEffect();
    std::string warn;

    if (!block.is_block) {
        bool b = true;
        if (parse_bool_yes_no(block.plain_value, b) && !b) {
            eff->elig.check_eligibility = true;
        }
        return eff;
    }

    for (const RawSubBlock& sub : block.sub_blocks) {
        const std::string sk = to_lower_ascii(trim_ascii(sub.name));
        if (sk == "scopes") eff->ctx.compile_scopes_subblock(sub, warn);
    }
    for (const RawSubBlock& sub : block.sub_blocks) {
        const std::string sk = to_lower_ascii(trim_ascii(sub.name));
        if (sk == "let" || sk == "locals") eff->ctx.compile_let_subblock(sub, warn);
    }

    for (const RawMember& m : block.members) {
        const std::string k = to_lower_ascii(trim_ascii(m.name));
        const std::string_view v = trim_ascii(m.value);

        if (k == "who" || k == "country" || k == "receiver") {
            eff->has_who = true;
            eff->who_text.assign(v);
            if (!eff->who_target.init_from_token(m.rhs_token) && !eff->who_target.init_from_text(v)) {
                warn = "failed to parse who scope '" + std::string(v) + "'";
            }
        } else if (k == "all_eligible" || k == "all_owned") {
            (void)parse_bool_yes_no(v, eff->all_eligible);
        } else if (k == "check_eligibility") {
            (void)parse_bool_yes_no(v, eff->elig.check_eligibility);
        } else if (k == "allow_core") {
            (void)parse_bool_yes_no(v, eff->elig.allow_core);
        } else if (k == "ignore_cooldown" || k == "ignore_cooldown_modifier") {
            (void)parse_bool_yes_no(v, eff->elig.ignore_cooldown);
        } else if (k == "require_controlled") {
            (void)parse_bool_yes_no(v, eff->elig.require_controlled);
        } else if (k == "require_owned") {
            (void)parse_bool_yes_no(v, eff->elig.require_owned);
        } else if (k == "min_development" || k == "min_dev") {
            std::int64_t mv = 0;
            if (parse_fixed_milli(v, mv)) eff->elig.min_development_int = static_cast<std::int32_t>(mv / 1000);
        } else if (k == "apply_cooldown_modifier" || k == "add_raze_modifier" || k == "raze_modifier") {
            (void)parse_bool_yes_no(v, eff->apply_cooldown_modifier);
        } else if (k == "cooldown_modifier") {
            eff->elig.cooldown_modifier.assign(v);
        } else if (k == "cooldown_days" || k == "duration") {
            std::int64_t dv = 0;
            if (parse_fixed_milli(v, dv)) eff->cooldown_days = static_cast<std::int32_t>(dv / 1000);
        } else if (k == "update_raze_timestamp") {
            if (parse_bool_yes_no(v, eff->update_raze_timestamp)) eff->update_timestamp_explicit = true;
        } else if (k == "use_raze_power_gain") {
            (void)parse_bool_yes_no(v, eff->use_raze_power_gain);
        } else if (k == "respect_mil_tech_decay" || k == "mil_tech_decay") {
            (void)parse_bool_yes_no(v, eff->respect_mil_tech_decay);
        } else if (k == "dev_reduce_ratio") {
            if (parse_fixed_milli(v, eff->dev_reduce_ratio_milli)) {
                eff->use_vanilla_third_rounding = false;
            }
        } else if (k == "base_power_per_dev") {
            (void)parse_fixed_milli(v, eff->base_power_per_dev_milli);
        } else if (k == "power_multiplier" || k == "power_scale") {
            if (!parse_fixed_milli(v, eff->power_mult_const_milli)) {
                std::string err;
                if (compile_formula(v, eff->ctx.local_slots, eff->power_mult_prog, err)) {
                    eff->has_power_mult_expr = true;
                } else {
                    warn = "power_multiplier: " + err;
                }
            }
        } else if (k == "devastation") {
            (void)parse_fixed_milli(v, eff->devastation_delta_milli);
        } else if (k == "remove_loot") {
            (void)parse_bool_yes_no(v, eff->remove_loot);
        } else if (k == "unity_per_dev") {
            (void)parse_fixed_milli(v, eff->unity_per_dev_milli);
        } else if (k == "gold_per_dev") {
            (void)parse_fixed_milli(v, eff->gold_per_dev_milli);
        } else if (k == "grant_core" || k == "core") {
            const std::string low = to_lower_ascii(v);
            if (low == "none" || low == "no") eff->grant_core = RazeCoreGrant::None;
            else if (low == "territorial" || low == "territorial_core") eff->grant_core = RazeCoreGrant::Territorial;
            else if (low == "full" || low == "yes") eff->grant_core = RazeCoreGrant::Full;
        } else if (k == "fire_on_raze") {
            (void)parse_bool_yes_no(v, eff->fire_on_raze);
        } else if (k == "save_razed_dev_to") {
            eff->save_razed_dev_to.assign(v);
        } else if (k == "save_razed_count_to") {
            eff->save_razed_count_to.assign(v);
        } else if (k == "hidden") {
            (void)parse_bool_yes_no(v, eff->hidden);
        } else if (k == "tooltip" || k == "custom_tooltip") {
            eff->custom_tooltip_key.assign(v);
        } else {
            warn = "unrecognized member '" + m.name + "'";
        }
    }

    if (!eff->update_timestamp_explicit) {
        eff->update_raze_timestamp = eff->apply_cooldown_modifier;
    }
    if (!warn.empty()) {
        eff->parse_warning = warn;
        try { anvil::Host{}.warn("edg_raze_province: {}", warn); } catch (...) {}
    }
    return eff;
}

inline void execute_single_province_raze(const CompiledRazeProvinceEffect& eff,
                                         std::int32_t prov_id,
                                         std::uintptr_t prov_addr,
                                         std::uintptr_t actor_country,
                                         std::uint64_t actor_tag,
                                         std::int64_t power_mult_milli,
                                         std::int32_t raze_mod_milli,
                                         std::int32_t mil_tech,
                                         std::int32_t& io_total_dev_razed,
                                         std::int32_t& io_prov_count) {
    if (!check_province_raze_eligible(prov_addr, actor_tag, eff.elig)) return;

    RazeMathInput in;
    if (!safe_read(prov_addr + g_layout.province_base_tax, in.base_tax_milli) ||
        !safe_read(prov_addr + g_layout.province_base_prod, in.base_prod_milli) ||
        !safe_read(prov_addr + g_layout.province_base_mp, in.base_mp_milli)) {
        return;
    }
    in.raze_power_gain_mod_milli = eff.use_raze_power_gain ? raze_mod_milli : 0;
    in.mil_tech_level = mil_tech;
    in.respect_mil_tech_decay = eff.respect_mil_tech_decay;
    in.power_multiplier_milli = power_mult_milli;
    in.dev_reduce_ratio_milli = eff.dev_reduce_ratio_milli;
    in.use_vanilla_third_rounding = eff.use_vanilla_third_rounding;
    in.base_power_per_dev_milli = eff.base_power_per_dev_milli;
    in.unity_per_dev_milli = eff.unity_per_dev_milli;
    in.gold_per_dev_milli = eff.gold_per_dev_milli;

    const RazeMathOutput out = compute_raze_math(in);
    if (out.total_lost_int <= 0) return;

    void* prov = reinterpret_cast<void*>(prov_addr);
    void* country = reinterpret_cast<void*>(actor_country);

    // 1. Optional loot extraction
    if (eff.remove_loot) {
        call_take_province_loot_seh(prov_addr, actor_country, actor_tag);
    }

    // 2. Development reductions & monarch power awards (SetBase* takes new absolute milli value)
    if (out.tax_lost_int > 0) {
        call_prov_set_base_tax_seh(prov, std::max<std::int32_t>(1000, in.base_tax_milli - out.tax_lost_int * 1000));
    }
    if (out.prod_lost_int > 0) {
        call_prov_set_base_prod_seh(prov, std::max<std::int32_t>(1000, in.base_prod_milli - out.prod_lost_int * 1000));
    }
    if (out.mp_lost_int > 0) {
        call_prov_set_base_mp_seh(prov, std::max<std::int32_t>(1000, in.base_mp_milli - out.mp_lost_int * 1000));
    }

    if (out.adm_gained != 0) call_add_power_seh(country, 0, out.adm_gained);
    if (out.dip_gained != 0) call_add_power_seh(country, 1, out.dip_gained);
    if (out.mil_gained != 0) call_add_power_seh(country, 2, out.mil_gained);

    // 3. Devastation
    if (eff.devastation_delta_milli != 0) {
        std::int32_t cur_d = 0;
        if (safe_read(prov_addr + g_layout.province_devastation, cur_d)) {
            const std::int32_t next_d = static_cast<std::int32_t>(
                std::clamp<std::int64_t>(static_cast<std::int64_t>(cur_d) + eff.devastation_delta_milli, 0, 100000));
            if (safe_write(prov_addr + g_layout.province_devastation, next_d)) {
                call_prov_refresh_modifiers_seh(prov);
            }
        }
    }

    // 4. Unity / legitimacy & bonus gold
    if (out.unity_gained_milli != 0) {
        call_add_legitimacy_seh(country, out.unity_gained_milli);
    }
    if (out.gold_gained_milli > 0) {
        call_add_income_seh(country, out.gold_gained_milli);
    }

    // 5. Optional cooldown timestamp & permanent province modifier (`province_razed`)
    if (eff.update_raze_timestamp) {
        const std::uintptr_t root = game_root_ptr();
        std::int32_t cur_date = 0;
        if (root != 0 && safe_read(root + g_layout.root_current_date, cur_date)) {
            (void)safe_write(prov_addr + g_layout.province_last_razed, cur_date);
            (void)safe_write(prov_addr + g_layout.province_razed_by, actor_tag);
        }
    }
    if (eff.apply_cooldown_modifier && !eff.elig.cooldown_modifier.empty()) {
        if (const void* cdef = call_find_valid_static_modifier_seh(eff.elig.cooldown_modifier.c_str())) {
            call_province_add_timed_mod_seh(prov, cdef, eff.cooldown_days, true, false);
        }
    }

    // 6. Optional core grant (`territorial` or `full`)
    if (eff.grant_core != RazeCoreGrant::None) {
        call_grant_province_core_seh(prov_addr, actor_tag, eff.grant_core == RazeCoreGrant::Full);
    }

    // 7. Native `on_raze` dispatch (Province scope)
    if (eff.fire_on_raze && prov_id > 0) {
        call_fire_province_on_action_seh(prov_id, "on_raze");
    }

    io_total_dev_razed += out.total_lost_int;
    io_prov_count += 1;
}

inline void execute_raze_province(void* compiled, void* scope) {
    const auto* eff = static_cast<const CompiledRazeProvinceEffect*>(compiled);
    if (!eff || !scope) return;

    const ScopeInfo cur = inspect_scope(scope);
    ScopeInfo actor_sc = cur;
    if (eff->has_who) {
        actor_sc = eff->who_target.resolve(scope);
        if (actor_sc.country == 0 && !eff->who_text.empty()) {
            actor_sc = resolve_scope_chain(scope, cur, eff->who_text, &eff->ctx.scopes);
        }
    }
    std::uint64_t actor_tag = actor_sc.country_tag;
    const std::uintptr_t actor_country = scope_country_or_owner(actor_sc, &actor_tag);
    if (actor_country == 0 || !tag_is_valid(actor_tag)) return;

    // Evaluate power_multiplier
    std::int64_t power_mult_milli = eff->power_mult_const_milli;
    if (eff->has_power_mult_expr) {
        const FormulaResolver resolver = eff->ctx.make_resolver(scope, cur);
        std::vector<std::int64_t> locals;
        bool div_zero = false;
        eff->ctx.eval_locals(resolver, locals, div_zero);
        const FormulaEvalResult res = evaluate_formula(eff->power_mult_prog, resolver, locals, false);
        if (res.ok) power_mult_milli = res.value_milli;
    }

    // Query actor's raze_power_gain modifier & mil_tech once
    std::int32_t raze_mod_milli = 0;
    if (eff->use_raze_power_gain) {
        if (const auto mid = find_modifier_id("raze_power_gain")) {
            (void)call_read_country_modifier_seh(actor_country, *mid, raze_mod_milli);
        }
    }
    std::int32_t mil_tech = 3;
    if (eff->respect_mil_tech_decay) {
        std::int32_t mt_milli = 3000;
        if (call_eval_trigger_value_seh("mil_tech", actor_tag, 0, mt_milli)) {
            mil_tech = mt_milli / 1000;
        }
    }

    std::int32_t total_dev_razed = 0;
    std::int32_t prov_count = 0;

    if (cur.province != 0 && !eff->all_eligible) {
        execute_single_province_raze(*eff, cur.province_id, cur.province, actor_country, actor_tag,
                                     power_mult_milli, raze_mod_milli, mil_tech, total_dev_razed, prov_count);
    } else {
        // Country-wide batch raze over owned provinces
        std::uintptr_t data_ptr = 0;
        std::int32_t count = 0;
        if (safe_read(actor_country + g_layout.country_owned_provs_data, data_ptr) &&
            safe_read(actor_country + g_layout.country_owned_provs_count, count) &&
            count > 0 && count <= 16384) {
            // Snapshot IDs in case `on_raze` modifies owned province list
            std::vector<std::int32_t> pids;
            pids.reserve(static_cast<std::size_t>(count));
            for (std::int32_t i = 0; i < count; ++i) {
                std::int32_t pid = 0;
                if (safe_read(data_ptr + static_cast<std::size_t>(i) * 4, pid) && pid > 0) {
                    pids.push_back(pid);
                }
            }
            for (std::int32_t pid : pids) {
                const std::uintptr_t p = province_of_id(pid);
                if (p != 0) {
                    execute_single_province_raze(*eff, pid, p, actor_country, actor_tag,
                                                 power_mult_milli, raze_mod_milli, mil_tech, total_dev_razed, prov_count);
                }
            }
        }
    }

    ScopeInfo var_target = cur;
    if (var_target.country == 0 && var_target.province == 0) {
        var_target.country = actor_country;
        var_target.country_tag = actor_tag;
    }
    if (!eff->save_razed_dev_to.empty()) {
        ScopeInfo sc = actor_sc;
        if (sc.country == 0) { sc.country = actor_country; sc.country_tag = actor_tag; }
        (void)write_scope_variable(sc, eff->save_razed_dev_to, total_dev_razed * 1000);
    }
    if (!eff->save_razed_count_to.empty()) {
        ScopeInfo sc = actor_sc;
        if (sc.country == 0) { sc.country = actor_country; sc.country_tag = actor_tag; }
        (void)write_scope_variable(sc, eff->save_razed_count_to, prov_count * 1000);
    }
}

inline std::string describe_raze_province(void* compiled, void* scope) {
    const auto* eff = static_cast<const CompiledRazeProvinceEffect*>(compiled);
    if (!eff || eff->hidden || !scope) return {};
    if (!eff->custom_tooltip_key.empty()) {
        const std::string loc = localise_key(eff->custom_tooltip_key.c_str());
        return loc.empty() ? eff->custom_tooltip_key : loc;
    }
    const bool zh = game_text_is_utf8();
    if (eff->all_eligible) {
        return zh ? "焚掠国内所有符合条件的省份并获取对应君主点数" : "Raze all eligible provinces for Monarch Power";
    }
    return zh ? "焚掠该省份并获取对应君主点数" : "Raze province for Monarch Power";
}

inline void destroy_raze_province(void* compiled) {
    delete static_cast<CompiledRazeProvinceEffect*>(compiled);
}

// --- Companion Trigger: `edg_can_raze_province` ---

struct CompiledCanRazeTrigger {
    bool has_who = false;
    std::string who_text;
    NativeScopeTarget who_target;
    bool any_owned = false;
    RazeEligibilityOpts elig;
    bool hidden = false;
    std::string custom_tooltip_key;
};

inline void* compile_can_raze_province(const RawBlock& block) {
    auto* t = new CompiledCanRazeTrigger();
    if (!block.is_block) {
        const std::string low = to_lower_ascii(trim_ascii(block.plain_value));
        if (low == "any_owned") t->any_owned = true;
        return t;
    }
    for (const RawMember& m : block.members) {
        const std::string k = to_lower_ascii(trim_ascii(m.name));
        const std::string_view v = trim_ascii(m.value);
        if (k == "who" || k == "country") {
            t->has_who = true;
            t->who_text.assign(v);
            (void)(t->who_target.init_from_token(m.rhs_token) || t->who_target.init_from_text(v));
        } else if (k == "any_owned" || k == "all_eligible") {
            (void)parse_bool_yes_no(v, t->any_owned);
        } else if (k == "allow_core") {
            (void)parse_bool_yes_no(v, t->elig.allow_core);
        } else if (k == "ignore_cooldown" || k == "ignore_cooldown_modifier") {
            (void)parse_bool_yes_no(v, t->elig.ignore_cooldown);
        } else if (k == "require_controlled") {
            (void)parse_bool_yes_no(v, t->elig.require_controlled);
        } else if (k == "require_owned") {
            (void)parse_bool_yes_no(v, t->elig.require_owned);
        } else if (k == "min_development" || k == "min_dev") {
            std::int64_t mv = 0;
            if (parse_fixed_milli(v, mv)) t->elig.min_development_int = static_cast<std::int32_t>(mv / 1000);
        } else if (k == "cooldown_modifier") {
            t->elig.cooldown_modifier.assign(v);
        } else if (k == "hidden") {
            (void)parse_bool_yes_no(v, t->hidden);
        } else if (k == "tooltip" || k == "custom_tooltip") {
            t->custom_tooltip_key.assign(v);
        }
    }
    return t;
}

inline bool evaluate_can_raze_province(void* compiled, void* scope) {
    const auto* t = static_cast<const CompiledCanRazeTrigger*>(compiled);
    if (!t || !scope) return false;
    const ScopeInfo cur = inspect_scope(scope);
    ScopeInfo actor_sc = cur;
    if (t->has_who) {
        actor_sc = t->who_target.resolve(scope);
        if (actor_sc.country == 0 && !t->who_text.empty()) {
            actor_sc = resolve_scope_chain(scope, cur, t->who_text, nullptr);
        }
    }
    std::uint64_t actor_tag = actor_sc.country_tag;
    const std::uintptr_t actor_country = scope_country_or_owner(actor_sc, &actor_tag);
    if (actor_country == 0 || !tag_is_valid(actor_tag)) return false;

    if (cur.province != 0 && !t->any_owned) {
        return check_province_raze_eligible(cur.province, actor_tag, t->elig);
    }

    std::uintptr_t data_ptr = 0;
    std::int32_t count = 0;
    if (!safe_read(actor_country + g_layout.country_owned_provs_data, data_ptr) ||
        !safe_read(actor_country + g_layout.country_owned_provs_count, count) ||
        count <= 0 || count > 16384) {
        return false;
    }
    for (std::int32_t i = 0; i < count; ++i) {
        std::int32_t pid = 0;
        if (safe_read(data_ptr + static_cast<std::size_t>(i) * 4, pid) && pid > 0) {
            const std::uintptr_t p = province_of_id(pid);
            if (p != 0 && check_province_raze_eligible(p, actor_tag, t->elig)) {
                return true;
            }
        }
    }
    return false;
}

inline std::string describe_can_raze_province(void* compiled, void*, bool invert) {
    const auto* t = static_cast<const CompiledCanRazeTrigger*>(compiled);
    if (!t || t->hidden) return {};
    if (!t->custom_tooltip_key.empty()) {
        const std::string loc = localise_key(t->custom_tooltip_key.c_str());
        return loc.empty() ? t->custom_tooltip_key : loc;
    }
    const bool zh = game_text_is_utf8();
    if (t->any_owned) {
        return invert ? (zh ? "国内没有可焚掠的省份" : "Has no province eligible for razing")
                      : (zh ? "国内存在至少一个可焚掠的省份" : "Has at least one province eligible for razing");
    }
    return invert ? (zh ? "该省份不可被焚掠" : "Province cannot be razed")
                  : (zh ? "该省份可以被焚掠" : "Province can be razed");
}

inline void destroy_can_raze_province(void* compiled) {
    delete static_cast<CompiledCanRazeTrigger*>(compiled);
}

inline bool register_raze_primitives(edg::core::EffectEngine& effects,
                                     edg::core::TriggerEngine& triggers,
                                     const std::atomic<bool>* suspended_flag) {
    edg::core::EffectSpec es;
    es.key = "edg_raze_province";
    es.accepts_block = true;
    es.accepts_plain = true;
    es.module_suspended = suspended_flag;
    es.compile = &compile_raze_province;
    es.execute = &execute_raze_province;
    es.describe = &describe_raze_province;
    es.destroy = &destroy_raze_province;

    edg::core::TriggerSpec ts;
    ts.key = "edg_can_raze_province";
    ts.accepts_block = true;
    ts.accepts_plain = true;
    ts.module_suspended = suspended_flag;
    ts.compile = &compile_can_raze_province;
    ts.evaluate = &evaluate_can_raze_province;
    ts.describe = &describe_can_raze_province;
    ts.destroy = &destroy_can_raze_province;

    return effects.register_effect(std::move(es)) && triggers.register_trigger(std::move(ts));
}

}  // namespace edg_script

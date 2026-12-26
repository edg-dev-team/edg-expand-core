#pragma once

// `edg_add_value_from_var` built on top of EffectEngine + ValuePipeline + GameBridge.

#include "core/effect_engine.hpp"
#include "script_bridge.hpp"
#include "settings.gen.hpp"
#include "value_expr.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace edg_script {

enum class TargetKind : std::uint8_t {
    Invalid = 0,
    Treasury,
    AdmPower,
    DipPower,
    MilPower,
    Prestige,
    Legitimacy,
    ReformProgress,
    GovernmentPower,
    ScriptVariable,
    // Bonus country stats (verified offsets already available)
    Stability,
    Devotion,
    Meritocracy,
    RepublicanTradition,
    HordeUnity,
    ArmyTradition,
    NavyTradition,
    Corruption,
    WarExhaustion,
    Manpower,
    Absolutism,
    // P4: Direct province stat targets
    BaseTax,
    BaseProduction,
    BaseManpower,
    LocalAutonomy,
    Devastation,
};

enum class ApplyMode : std::uint8_t {
    Add = 0,
    Set = 1,
};

struct CompiledAddValueEffect {
    TargetKind target = TargetKind::Invalid;
    ApplyMode mode = ApplyMode::Add;

    std::string target_var_name;      // for TargetKind::ScriptVariable
    std::string mechanic_name;        // for TargetKind::GovernmentPower
    std::string power_type_name;      // for TargetKind::GovernmentPower

    bool has_from = false;
    std::string from_text;            // for diagnostics/tooltips
    NativeScopeTarget from_target;    // parsed via EU4 0x6FDA10

    ValuePipeline pipeline;

    bool hidden = false;
    std::string custom_tooltip_key;
    std::string parse_warning;
};

inline TargetKind parse_target_kind(std::string_view raw, std::string& out_var_name) {
    out_var_name.clear();
    const std::string_view trimmed = trim_ascii(raw);
    const std::string low = to_lower_ascii(trimmed);

    if (low.starts_with("var:")) {
        out_var_name = std::string(trim_ascii(trimmed.substr(4)));
        return out_var_name.empty() ? TargetKind::Invalid : TargetKind::ScriptVariable;
    }

    if (low == "treasury" || low == "ducats" || low == "cash" || low == "gold") return TargetKind::Treasury;
    if (low == "adm_power" || low == "adm") return TargetKind::AdmPower;
    if (low == "dip_power" || low == "dip") return TargetKind::DipPower;
    if (low == "mil_power" || low == "mil") return TargetKind::MilPower;
    if (low == "prestige") return TargetKind::Prestige;
    if (low == "legitimacy") return TargetKind::Legitimacy;
    if (low == "republican_tradition") return TargetKind::RepublicanTradition;
    if (low == "horde_unity") return TargetKind::HordeUnity;
    if (low == "devotion") return TargetKind::Devotion;
    if (low == "meritocracy") return TargetKind::Meritocracy;
    if (low == "reform_progress" || low == "government_reform_progress") return TargetKind::ReformProgress;
    if (low == "government_power" || low == "gov_power") return TargetKind::GovernmentPower;
    if (low == "stability") return TargetKind::Stability;
    if (low == "army_tradition") return TargetKind::ArmyTradition;
    if (low == "navy_tradition") return TargetKind::NavyTradition;
    if (low == "corruption") return TargetKind::Corruption;
    if (low == "war_exhaustion") return TargetKind::WarExhaustion;
    if (low == "manpower") return TargetKind::Manpower;
    if (low == "absolutism") return TargetKind::Absolutism;
    if (low == "base_tax") return TargetKind::BaseTax;
    if (low == "base_production" || low == "base_prod") return TargetKind::BaseProduction;
    if (low == "base_manpower" || low == "base_mp") return TargetKind::BaseManpower;
    if (low == "local_autonomy" || low == "autonomy") return TargetKind::LocalAutonomy;
    if (low == "devastation") return TargetKind::Devastation;

    return TargetKind::Invalid;
}

inline bool target_is_province_only(TargetKind kind) noexcept {
    return kind == TargetKind::BaseTax || kind == TargetKind::BaseProduction ||
           kind == TargetKind::BaseManpower || kind == TargetKind::LocalAutonomy ||
           kind == TargetKind::Devastation;
}

inline bool target_is_integer_only(TargetKind kind) noexcept {
    return kind == TargetKind::AdmPower || kind == TargetKind::DipPower || kind == TargetKind::MilPower ||
           kind == TargetKind::BaseTax || kind == TargetKind::BaseProduction || kind == TargetKind::BaseManpower;
}

inline bool target_positive_is_bad(TargetKind kind) noexcept {
    return kind == TargetKind::Corruption || kind == TargetKind::WarExhaustion ||
           kind == TargetKind::LocalAutonomy || kind == TargetKind::Devastation;
}

inline std::string target_display_name(const CompiledAddValueEffect& eff) {
    switch (eff.target) {
    case TargetKind::Treasury: return lookup_game_ui_text(i18n_key::script_target_treasury);
    case TargetKind::AdmPower: return lookup_game_ui_text(i18n_key::script_target_adm_power);
    case TargetKind::DipPower: return lookup_game_ui_text(i18n_key::script_target_dip_power);
    case TargetKind::MilPower: return lookup_game_ui_text(i18n_key::script_target_mil_power);
    case TargetKind::Prestige: return lookup_game_ui_text(i18n_key::script_target_prestige);
    case TargetKind::Legitimacy: return lookup_game_ui_text(i18n_key::script_target_legitimacy);
    case TargetKind::RepublicanTradition: return lookup_game_ui_text(i18n_key::script_target_republican_tradition);
    case TargetKind::HordeUnity: return lookup_game_ui_text(i18n_key::script_target_horde_unity);
    case TargetKind::Devotion: return lookup_game_ui_text(i18n_key::script_target_devotion);
    case TargetKind::Meritocracy: return lookup_game_ui_text(i18n_key::script_target_meritocracy);
    case TargetKind::ReformProgress: return lookup_game_ui_text(i18n_key::script_target_reform_progress);
    case TargetKind::GovernmentPower: {
        if (!eff.power_type_name.empty()) {
            const std::string loc = localise_key(eff.power_type_name.c_str());
            if (!loc.empty() && loc != eff.power_type_name) return loc;
            return eff.power_type_name;
        }
        return lookup_game_ui_text(i18n_key::script_target_gov_power);
    }
    case TargetKind::ScriptVariable: return eff.target_var_name;
    case TargetKind::Stability: return lookup_game_ui_text(i18n_key::script_target_stability);
    case TargetKind::ArmyTradition: return lookup_game_ui_text(i18n_key::script_target_army_tradition);
    case TargetKind::NavyTradition: return lookup_game_ui_text(i18n_key::script_target_navy_tradition);
    case TargetKind::Corruption: return lookup_game_ui_text(i18n_key::script_target_corruption);
    case TargetKind::WarExhaustion: return lookup_game_ui_text(i18n_key::script_target_war_exhaustion);
    case TargetKind::Manpower: return lookup_game_ui_text(i18n_key::script_target_manpower);
    case TargetKind::Absolutism: return lookup_game_ui_text(i18n_key::script_target_absolutism);
    case TargetKind::BaseTax: return lookup_game_ui_text(i18n_key::script_target_base_tax);
    case TargetKind::BaseProduction: return lookup_game_ui_text(i18n_key::script_target_base_production);
    case TargetKind::BaseManpower: return lookup_game_ui_text(i18n_key::script_target_base_manpower);
    case TargetKind::LocalAutonomy: return lookup_game_ui_text(i18n_key::script_target_local_autonomy);
    case TargetKind::Devastation: return lookup_game_ui_text(i18n_key::script_target_devastation);
    case TargetKind::Invalid: break;
    }
    return lookup_game_ui_text(i18n_key::script_target_unknown);
}

inline void* compile_add_value_from_var(const RawBlock& block) {
    auto* eff = new CompiledAddValueEffect();
    std::string warn;

    for (const RawMember& m : block.members) {
        const std::string k = to_lower_ascii(trim_ascii(m.name));
        const std::string_view v = trim_ascii(m.value);

        if (k == "target" || k == "type") {
            eff->target = parse_target_kind(v, eff->target_var_name);
            if (eff->target == TargetKind::Invalid) {
                warn = "unknown target '" + std::string(v) + "'";
            }
            continue;
        }
        if (k == "target_var") {
            eff->target = TargetKind::ScriptVariable;
            eff->target_var_name.assign(v);
            continue;
        }
        if (k == "mechanic" || k == "mechanic_type") {
            eff->mechanic_name.assign(v);
            continue;
        }
        if (k == "power_type" || k == "power") {
            eff->power_type_name.assign(v);
            continue;
        }
        if (k == "mode") {
            const std::string low = to_lower_ascii(v);
            if (low == "set") {
                eff->mode = ApplyMode::Set;
            } else if (low == "add") {
                eff->mode = ApplyMode::Add;
            } else {
                warn = "unknown mode '" + std::string(v) + "'";
            }
            continue;
        }
        if (k == "set") {
            bool flag = false;
            if (parse_bool_yes_no(v, flag)) {
                eff->mode = flag ? ApplyMode::Set : ApplyMode::Add;
            }
            continue;
        }
        if (k == "from") {
            eff->has_from = true;
            eff->from_text.assign(v);
            if (!eff->from_target.init_from_token(m.rhs_token)) {
                warn = "failed to parse from scope '" + std::string(v) + "'";
            }
            continue;
        }
        if (k == "hidden") {
            bool flag = false;
            if (parse_bool_yes_no(v, flag)) eff->hidden = flag;
            continue;
        }
        if (k == "tooltip" || k == "custom_tooltip") {
            eff->custom_tooltip_key.assign(v);
            continue;
        }

        std::string pipe_err;
        if (consume_pipeline_member(eff->pipeline, m.name, m.value, pipe_err)) {
            if (!pipe_err.empty()) warn = pipe_err;
            continue;
        }

        warn = "unrecognized member '" + m.name + "'";
    }

    if (eff->target == TargetKind::Invalid && !eff->power_type_name.empty()) {
        eff->target = TargetKind::GovernmentPower;
    }

    if (!warn.empty()) {
        eff->parse_warning = warn;
        try {
            anvil::Host{}.warn("{}: {}", block.key, warn);
        } catch (...) {
        }
    }
    return eff;
}

inline EvalResult evaluate_for_scope(const CompiledAddValueEffect& eff, void* current_scope) {
    const ScopeInfo cur = inspect_scope(current_scope);
    ScopeInfo source_scope = cur;
    if (eff.has_from) {
        source_scope = eff.from_target.resolve(current_scope);
        // Runtime fallback if parse-time CTokenScopeTarget did not resolve (e.g. tag parsed before country table)
        if (source_scope.country == 0 && source_scope.province == 0 && !eff.from_text.empty()) {
            source_scope = resolve_inline_scope(current_scope, cur, eff.from_text);
        }
    }

    ValueResolver resolver;
    resolver.read_var = [&](std::string_view scope_prefix, std::string_view var_name) -> std::optional<std::int64_t> {
        const ScopeInfo sc = resolve_inline_scope(current_scope, source_scope, scope_prefix);
        return read_scope_variable(sc, var_name);
    };
    resolver.read_export = [&](std::string_view scope_prefix, std::string_view export_key) -> std::optional<std::int64_t> {
        const ScopeInfo sc = resolve_inline_scope(current_scope, source_scope, scope_prefix);
        return read_scope_export(sc, current_scope, export_key, eff.mechanic_name, eff.power_type_name);
    };

    return evaluate_pipeline(eff.pipeline, resolver);
}

inline void execute_add_value_from_var(void* compiled, void* scope) {
    const auto* eff = static_cast<const CompiledAddValueEffect*>(compiled);
    if (!eff || eff->target == TargetKind::Invalid || !scope) return;

    const ScopeInfo cur = inspect_scope(scope);
    const EvalResult eval = evaluate_for_scope(*eff, scope);

    static std::atomic<std::uint32_t> s_diag_budget{64};
    if (eval.div_by_zero) {
        if (s_diag_budget.load(std::memory_order_relaxed) > 0) {
            s_diag_budget.fetch_sub(1, std::memory_order_relaxed);
            anvil::Host{}.warn("edg_add_value_from_var: division by zero ignored");
        }
    }

    const std::int32_t clamped_milli = static_cast<std::int32_t>(
        std::clamp<std::int64_t>(eval.value_milli, kFixedMin32, kFixedMax32));

    if (eff->target == TargetKind::ScriptVariable) {
        if (eff->target_var_name.empty()) return;
        std::int64_t next = clamped_milli;
        if (eff->mode == ApplyMode::Add) {
            const auto cur_v = read_scope_variable(cur, eff->target_var_name);
            next = sat_add_i64(cur_v.value_or(0), clamped_milli);
        }
        const std::int32_t next32 = static_cast<std::int32_t>(std::clamp<std::int64_t>(next, kFixedMin32, kFixedMax32));
        (void)write_scope_variable(cur, eff->target_var_name, next32);
        return;
    }

    if (target_is_province_only(eff->target)) {
        if (cur.province == 0) return;
        void* prov = reinterpret_cast<void*>(cur.province);
        switch (eff->target) {
        case TargetKind::BaseTax:
        case TargetKind::BaseProduction:
        case TargetKind::BaseManpower: {
            const std::size_t off = (eff->target == TargetKind::BaseTax) ? g_layout.province_base_tax
                                  : (eff->target == TargetKind::BaseProduction) ? g_layout.province_base_prod
                                                                                : g_layout.province_base_mp;
            std::int32_t cur_dev = 0;
            if (!safe_read(cur.province + off, cur_dev)) return;
            const std::int64_t quant_milli = (eval.value_milli / kFixedScale) * kFixedScale;
            std::int64_t next_milli = (eff->mode == ApplyMode::Set) ? quant_milli : (static_cast<std::int64_t>(cur_dev) + quant_milli);
            if (next_milli < 1000) next_milli = 1000;
            if (next_milli > 999000) next_milli = 999000;
            const std::int32_t next32 = static_cast<std::int32_t>(next_milli);
            if (next32 != cur_dev) {
                if (eff->target == TargetKind::BaseTax) call_prov_set_base_tax_seh(prov, next32);
                else if (eff->target == TargetKind::BaseProduction) call_prov_set_base_prod_seh(prov, next32);
                else call_prov_set_base_mp_seh(prov, next32);
            }
            break;
        }
        case TargetKind::LocalAutonomy: {
            if (eff->mode == ApplyMode::Set) {
                const std::int32_t next_a = static_cast<std::int32_t>(std::clamp<std::int32_t>(clamped_milli, 0, 100000));
                call_prov_set_autonomy_seh(prov, next_a);
            } else if (clamped_milli != 0) {
                call_prov_add_autonomy_seh(prov, clamped_milli);
            }
            break;
        }
        case TargetKind::Devastation: {
            std::int32_t cur_d = 0;
            if (!safe_read(cur.province + g_layout.province_devastation, cur_d)) return;
            const std::int64_t next_d = (eff->mode == ApplyMode::Set)
                                            ? static_cast<std::int64_t>(clamped_milli)
                                            : (static_cast<std::int64_t>(cur_d) + clamped_milli);
            const std::int32_t next32 = static_cast<std::int32_t>(std::clamp<std::int64_t>(next_d, 0, 100000));
            if (safe_write(cur.province + g_layout.province_devastation, next32)) {
                call_prov_refresh_modifiers_seh(prov);
            }
            break;
        }
        default:
            break;
        }
        return;
    }

    const std::uintptr_t country_addr = scope_country_or_owner(cur);
    if (country_addr == 0) return;
    void* country = reinterpret_cast<void*>(country_addr);

    auto write_fixed_clamped = [&](std::size_t off, std::int32_t min_v, std::int32_t max_v, bool recalc) {
        std::int32_t cur_v = 0;
        if (!safe_read(country_addr + off, cur_v)) return;
        const std::int64_t raw_next = (eff->mode == ApplyMode::Set)
                                          ? static_cast<std::int64_t>(clamped_milli)
                                          : static_cast<std::int64_t>(cur_v) + static_cast<std::int64_t>(clamped_milli);
        const std::int32_t next_v = static_cast<std::int32_t>(std::clamp<std::int64_t>(raw_next, min_v, max_v));
        if (safe_write(country_addr + off, next_v) && recalc) {
            call_recalc_modifiers_seh(country);
        }
    };

    switch (eff->target) {
    case TargetKind::Treasury: {
        std::int32_t delta = clamped_milli;
        if (eff->mode == ApplyMode::Set) {
            std::int32_t cur_t = 0;
            if (!safe_read(country_addr + g_layout.country_treasury, cur_t)) return;
            delta = static_cast<std::int32_t>(
                std::clamp<std::int64_t>(static_cast<std::int64_t>(clamped_milli) - cur_t, kFixedMin32, kFixedMax32));
        }
        if (delta > 0) {
            call_add_income_seh(country, delta);
        } else if (delta < 0) {
            const std::int32_t neg = (delta == kFixedMin32) ? kFixedMax32 : -delta;
            call_add_expense_seh(country, neg);
        }
        break;
    }
    case TargetKind::AdmPower:
    case TargetKind::DipPower:
    case TargetKind::MilPower: {
        const std::int32_t ptype = (eff->target == TargetKind::AdmPower) ? 0
                                 : (eff->target == TargetKind::DipPower) ? 1
                                                                         : 2;
        const std::int32_t amount_int = static_cast<std::int32_t>(eval.value_milli / kFixedScale);
        std::int32_t delta_int = amount_int;
        if (eff->mode == ApplyMode::Set) {
            std::int32_t cur_p = 0;
            if (!safe_read(country_addr + g_layout.country_monarch_power + static_cast<std::size_t>(ptype) * 4, cur_p)) {
                return;
            }
            delta_int = amount_int - cur_p;
        }
        call_add_power_seh(country, ptype, delta_int);
        break;
    }
    case TargetKind::Prestige: {
        std::int32_t delta = clamped_milli;
        if (eff->mode == ApplyMode::Set) {
            std::int32_t cur_p = 0;
            if (!safe_read(country_addr + g_layout.country_prestige, cur_p)) return;
            delta = static_cast<std::int32_t>(
                std::clamp<std::int64_t>(static_cast<std::int64_t>(clamped_milli) - cur_p, -200000, 200000));
        }
        call_add_prestige_seh(country, delta);
        break;
    }
    case TargetKind::Legitimacy: {
        std::int32_t delta = clamped_milli;
        if (eff->mode == ApplyMode::Set) {
            std::int32_t cur_l = 0;
            if (!safe_read(country_addr + g_layout.country_legitimacy, cur_l)) return;
            delta = static_cast<std::int32_t>(
                std::clamp<std::int64_t>(static_cast<std::int64_t>(clamped_milli) - cur_l, -100000, 100000));
        }
        call_add_legitimacy_seh(country, delta);
        break;
    }
    case TargetKind::RepublicanTradition:
    case TargetKind::HordeUnity:
        write_fixed_clamped(g_layout.country_legitimacy, 0, 100000, true);
        break;
    case TargetKind::Devotion:
        write_fixed_clamped(g_layout.country_devotion, 0, 100000, true);
        break;
    case TargetKind::Meritocracy:
        write_fixed_clamped(g_layout.country_meritocracy, 0, 100000, true);
        break;
    case TargetKind::ReformProgress: {
        std::int32_t cur_r = 0;
        if (!safe_read(country_addr + g_layout.country_reform_progress, cur_r)) return;
        const std::int64_t next = (eff->mode == ApplyMode::Set)
                                      ? static_cast<std::int64_t>(clamped_milli)
                                      : static_cast<std::int64_t>(cur_r) + static_cast<std::int64_t>(clamped_milli);
        const std::int32_t next32 = static_cast<std::int32_t>(std::clamp<std::int64_t>(next, 0, kFixedMax32));
        call_set_reform_progress_seh(country, next32);
        break;
    }
    case TargetKind::GovernmentPower: {
        const std::uintptr_t pinst = find_gov_power_instance(country_addr, eff->mechanic_name, eff->power_type_name);
        if (pinst == 0) {
            if (s_diag_budget.load(std::memory_order_relaxed) > 0) {
                s_diag_budget.fetch_sub(1, std::memory_order_relaxed);
                anvil::Host{}.warn("edg_add_value_from_var: government_power not found on {} (mechanic='{}', power_type='{}')",
                                   tag_to_text(cur.country_tag), eff->mechanic_name, eff->power_type_name);
            }
            return;
        }
        std::int32_t cur_gp = 0;
        if (!safe_read(pinst + 0x20, cur_gp)) return;
        const std::int64_t next = (eff->mode == ApplyMode::Set)
                                      ? static_cast<std::int64_t>(clamped_milli)
                                      : static_cast<std::int64_t>(cur_gp) + static_cast<std::int64_t>(clamped_milli);
        const std::int32_t next32 = static_cast<std::int32_t>(std::clamp<std::int64_t>(next, kFixedMin32, kFixedMax32));
        call_set_gov_power_seh(reinterpret_cast<void*>(pinst), next32);
        if (cfg::script_ext_debug_log.get() && s_diag_budget.load(std::memory_order_relaxed) > 0) {
            std::int32_t after_gp = 0;
            (void)safe_read(pinst + 0x20, after_gp);
            s_diag_budget.fetch_sub(1, std::memory_order_relaxed);
            anvil::Host{}.info("edg_add_value_from_var: gov_power {} ({}/{}) {} -> {} (wanted {})",
                               tag_to_text(cur.country_tag), eff->mechanic_name, eff->power_type_name,
                               format_fixed_milli(cur_gp), format_fixed_milli(after_gp), format_fixed_milli(next32));
        }
        break;
    }
    case TargetKind::Stability:
        write_fixed_clamped(g_layout.country_stability, -3000, 3000, true);
        break;
    case TargetKind::ArmyTradition:
        write_fixed_clamped(g_layout.country_army_tradition, 0, 100000, true);
        break;
    case TargetKind::NavyTradition:
        write_fixed_clamped(g_layout.country_navy_tradition, 0, 100000, true);
        break;
    case TargetKind::Corruption:
        write_fixed_clamped(g_layout.country_corruption, 0, 100000, true);
        break;
    case TargetKind::WarExhaustion:
        write_fixed_clamped(g_layout.country_war_exhaustion, 0, 20000, true);
        break;
    case TargetKind::Manpower:
        write_fixed_clamped(g_layout.country_manpower, 0, kFixedMax32, false);
        break;
    case TargetKind::Absolutism: {
        std::int32_t delta = clamped_milli;
        if (eff->mode == ApplyMode::Set) {
            std::int32_t cur_a = 0;
            if (!safe_read(country_addr + g_layout.country_absolutism, cur_a)) return;
            delta = static_cast<std::int32_t>(
                std::clamp<std::int64_t>(static_cast<std::int64_t>(clamped_milli) - cur_a, -200000, 200000));
        }
        call_add_absolutism_seh(country, delta);
        break;
    }
    case TargetKind::ScriptVariable:
    case TargetKind::BaseTax:
    case TargetKind::BaseProduction:
    case TargetKind::BaseManpower:
    case TargetKind::LocalAutonomy:
    case TargetKind::Devastation:
    case TargetKind::Invalid:
        break;
    }

    if (cfg::script_ext_debug_log.get() && s_diag_budget.load(std::memory_order_relaxed) > 0) {
        s_diag_budget.fetch_sub(1, std::memory_order_relaxed);
        anvil::Host{}.info("edg_add_value_from_var: tag={} target={} mode={} val={}",
                           tag_to_text(cur.country_tag),
                           target_display_name(*eff, false),
                           eff->mode == ApplyMode::Set ? "set" : "add",
                           format_fixed_milli(eval.value_milli, true));
    }
}

inline std::string describe_add_value_from_var(void* compiled, void* scope) {
    const auto* eff = static_cast<const CompiledAddValueEffect*>(compiled);
    if (!eff || eff->hidden || eff->target == TargetKind::Invalid || !scope) return {};

    if (!eff->custom_tooltip_key.empty()) {
        const std::string loc = localise_key(eff->custom_tooltip_key.c_str());
        return loc.empty() ? eff->custom_tooltip_key : loc;
    }

    const EvalResult eval = evaluate_for_scope(*eff, scope);
    const std::int64_t shown_milli = target_is_integer_only(eff->target)
                                         ? (eval.value_milli / kFixedScale) * kFixedScale
                                         : eval.value_milli;

    const std::string label = target_display_name(*eff);

    if (eff->mode == ApplyMode::Set) {
        const std::string num = format_fixed_milli(shown_milli, false);
        const bool has_color = label.find('\xA7') != std::string::npos;
        const std::string styled_label = has_color ? label : ("\xA7Y" + label + "\xA7!");
        return format_game_ui_text(i18n_key::script_add_value_set, {{"label", styled_label}, {"value", num}});
    }

    const bool negative = shown_milli < 0;
    const bool good = target_positive_is_bad(eff->target) ? negative : !negative;
    const std::string_view col = (shown_milli == 0) ? "\xA7Y" : (good ? "\xA7G" : "\xA7R");
    const std::string num = format_fixed_milli(shown_milli, true);

    return format_game_ui_text(negative ? i18n_key::script_add_value_lose : i18n_key::script_add_value_gain,
                               {{"color", col}, {"value", num}, {"label", label}});
}

inline void destroy_add_value_from_var(void* compiled) {
    delete static_cast<CompiledAddValueEffect*>(compiled);
}

inline bool register_add_value_from_var(edg::core::EffectEngine& engine, const std::atomic<bool>* suspended_flag = nullptr) {
    edg::core::EffectSpec primary;
    primary.key = "edg_add_value_from_var";
    primary.accepts_block = true;
    primary.accepts_plain = false;
    primary.module_suspended = suspended_flag;
    primary.compile = &compile_add_value_from_var;
    primary.execute = &execute_add_value_from_var;
    primary.describe = &describe_add_value_from_var;
    primary.destroy = &destroy_add_value_from_var;
    return engine.register_effect(std::move(primary));
}

}  // namespace edg_script

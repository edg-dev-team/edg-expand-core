#pragma once

// P5: `edg_manipulate_units` (Effect).
// Unified native batch unit primitive supporting:
//   - `mode = spawn`: formula-driven batch spawn of any regular or 23 vanilla special unit categories
//   - `mode = kill`: formula-driven or `"all"` removal of matching units in a province or whole country
//   - `mode = refit`: atomic kill-and-respawn upgrade (e.g. heavy_ship -> man_of_war in Genoa #101)
//   - `mode = capture`: ratio/formula-driven capture or copy of another country's ships/regiments
//     (supports `unit_category = all_navy` to process heavy/light/galley/transport in one call!)

#include "core/effect_engine.hpp"
#include "formula_expr.hpp"
#include "formula_runtime.hpp"
#include "primitive_logic.hpp"
#include "script_bridge.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace edg_script {

struct CompiledManipulateUnitsEffect {
    FormulaContext ctx;
    UnitManipMode mode = UnitManipMode::Spawn;

    bool has_where = false;
    std::string where_text;
    NativeScopeTarget where_target;

    bool has_owner = false;
    std::string owner_text;
    NativeScopeTarget owner_target;

    bool has_from = false;
    std::string from_text;
    NativeScopeTarget from_target;

    int branch_selector = 0;       // 0..6 specific branch, 7=any, 8=all_land, 9=all_navy
    int to_branch_override = -1;   // optional branch change during refit
    std::string special_type_name; // e.g. "man_of_war", "galleon", "caravel", "streltsy", ...

    bool amount_is_all = false;
    bool has_amount_expr = false;
    FormulaProgram amount_prog;
    std::int32_t amount_const = 1;

    bool has_ratio_expr = false;
    FormulaProgram ratio_prog;
    std::int64_t ratio_const_milli = 0;  // >0 used in capture mode when ratio is specified

    std::int32_t max_amount = 500;
    bool whole_country = false;
    bool remove_from_target = false;  // in capture mode: true = kill on `from`, false = copy-spawn
    bool skip_in_combat = false;
    bool costs_manpower = false;

    std::string save_count_to;

    bool hidden = true;
    std::string custom_tooltip_key;
    std::string parse_warning;
};

inline void* compile_manipulate_units(const RawBlock& block) {
    auto* eff = new CompiledManipulateUnitsEffect();
    std::string warn;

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

        if (k == "mode" || k == "action") {
            const std::string low = to_lower_ascii(v);
            if (low == "spawn" || low == "create") eff->mode = UnitManipMode::Spawn;
            else if (low == "kill" || low == "remove") eff->mode = UnitManipMode::Kill;
            else if (low == "refit" || low == "upgrade" || low == "convert") eff->mode = UnitManipMode::Refit;
            else if (low == "capture" || low == "seize") eff->mode = UnitManipMode::Capture;
            else { eff->mode = UnitManipMode::Invalid; warn = "unknown mode '" + std::string(v) + "'"; }
        } else if (k == "where" || k == "province") {
            eff->has_where = true;
            eff->where_text.assign(v);
            (void)(eff->where_target.init_from_token(m.rhs_token) || eff->where_target.init_from_text(v));
        } else if (k == "owner" || k == "who" || k == "to") {
            eff->has_owner = true;
            eff->owner_text.assign(v);
            (void)(eff->owner_target.init_from_token(m.rhs_token) || eff->owner_target.init_from_text(v));
        } else if (k == "from" || k == "target_country") {
            eff->has_from = true;
            eff->from_text.assign(v);
            (void)(eff->from_target.init_from_token(m.rhs_token) || eff->from_target.init_from_text(v));
        } else if (k == "unit_category" || k == "type" || k == "branch") {
            const int sel = parse_unit_branch_selector(v);
            if (sel < 0) warn = "unknown unit_category '" + std::string(v) + "'";
            else eff->branch_selector = sel;
        } else if (k == "to_unit_category" || k == "to_type") {
            eff->to_branch_override = parse_unit_branch_selector(v);
        } else if (k == "special_type" || k == "special_unit_category") {
            const std::string low = to_lower_ascii(v);
            if (low != "none" && low != "regular" && low != "normal") {
                eff->special_type_name = low;
            }
        } else if (k == "amount" || k == "count") {
            const std::string low = to_lower_ascii(v);
            if (low == "all") {
                eff->amount_is_all = true;
            } else {
                std::int64_t cv = 0;
                if (parse_fixed_milli(v, cv)) {
                    eff->amount_const = static_cast<std::int32_t>(cv / 1000);
                } else {
                    std::string err;
                    if (compile_formula(v, eff->ctx.local_slots, eff->amount_prog, err)) {
                        eff->has_amount_expr = true;
                    } else {
                        warn = "amount: " + err;
                    }
                }
            }
        } else if (k == "ratio" || k == "fraction" || k == "mult") {
            if (!parse_fixed_milli(v, eff->ratio_const_milli)) {
                std::string err;
                if (compile_formula(v, eff->ctx.local_slots, eff->ratio_prog, err)) {
                    eff->has_ratio_expr = true;
                } else {
                    warn = "ratio: " + err;
                }
            }
        } else if (k == "max_amount" || k == "max") {
            std::int64_t mv = 500000;
            if (parse_fixed_milli(v, mv)) eff->max_amount = static_cast<std::int32_t>(mv / 1000);
        } else if (k == "whole_country" || k == "all_provinces") {
            (void)parse_bool_yes_no(v, eff->whole_country);
        } else if (k == "remove_from_target" || k == "kill_source") {
            (void)parse_bool_yes_no(v, eff->remove_from_target);
        } else if (k == "skip_in_combat") {
            (void)parse_bool_yes_no(v, eff->skip_in_combat);
        } else if (k == "costs_manpower") {
            (void)parse_bool_yes_no(v, eff->costs_manpower);
        } else if (k == "save_count_to") {
            eff->save_count_to.assign(v);
        } else if (k == "hidden") {
            (void)parse_bool_yes_no(v, eff->hidden);
        } else if (k == "tooltip" || k == "custom_tooltip") {
            eff->custom_tooltip_key.assign(v);
            eff->hidden = false;
        } else {
            warn = "unrecognized member '" + m.name + "'";
        }
    }

    if ((eff->mode == UnitManipMode::Refit || eff->mode == UnitManipMode::Kill) &&
        !eff->has_amount_expr && eff->amount_const == 1) {
        // Note: only default Refit to "all" when caller omitted `amount`
    }

    if (!warn.empty()) {
        eff->parse_warning = warn;
        try { anvil::Host{}.warn("edg_manipulate_units: {}", warn); } catch (...) {}
    }
    return eff;
}

inline std::uintptr_t resolve_Preferred_unit_def(std::uintptr_t country_addr, int branch) noexcept {
    if (country_addr < 0x10000 || branch < 0 || branch > 6) return 0;
    std::uintptr_t def = 0;
    if (!safe_read(country_addr + g_layout.country_preferred_units + static_cast<std::size_t>(branch) * 8, def) ||
        def < 0x10000) {
        return 0;
    }
    return def;
}

inline std::int32_t resolve_special_cat_id(std::string_view special_name) {
    if (special_name.empty()) return 0;
    GameString gs(special_name);
    const std::int32_t cat = call_parse_special_unit_cat_seh(gs.raw());
    return (cat >= 0 && cat < 23) ? cat : 0;
}

// Counts (and optionally kills up to `kill_limit`) subunits of `target_tag` matching `branch_sel`
// in `single_prov_addr` (if != 0) or across all map provinces (if `single_prov_addr == 0`).
inline void scan_or_kill_subunits(std::uintptr_t single_prov_addr,
                                  std::uint64_t target_tag,
                                  int branch_sel,
                                  bool do_kill,
                                  std::int32_t kill_limit,
                                  bool skip_in_combat,
                                  std::array<std::int32_t, 7>& out_per_branch) noexcept {
    out_per_branch.fill(0);
    if (!tag_is_valid(target_tag)) return;
    const std::int16_t want_idx = tag_index(target_tag);
    std::int32_t total_processed = 0;

    auto process_province = [&](std::uintptr_t prov_addr) {
        if (prov_addr < 0x10000) return;
        std::uintptr_t node = 0;
        if (!safe_read(prov_addr + g_layout.province_units, node)) return;

        for (int u_guard = 0; u_guard < 512 && node >= 0x10000; ++u_guard) {
            std::uintptr_t next_node = 0;
            (void)safe_read(node + 0x10, next_node);

            std::uintptr_t unit_addr = 0;
            if (safe_read(node, unit_addr) && unit_addr >= 0x10000) {
                std::uint64_t u_owner = kInvalidTag;
                if (safe_read(unit_addr + g_layout.unit_owner, u_owner) &&
                    tag_is_valid(u_owner) && tag_index(u_owner) == want_idx) {

                    std::uintptr_t combat_ptr = 0;
                    (void)safe_read(unit_addr + g_layout.unit_combat, combat_ptr);
                    if (!(skip_in_combat && combat_ptr != 0)) {
                        std::uintptr_t sbeg = 0, send = 0;
                        if (safe_read(unit_addr + g_layout.unit_subunits_begin, sbeg) &&
                            safe_read(unit_addr + g_layout.unit_subunits_end, send) &&
                            send > sbeg) {
                            const std::size_t n_sub = std::min<std::size_t>((send - sbeg) / 8, 2048);
                            // Collect matching subunits first so vector shifts during detach don't skip elements
                            std::vector<std::pair<std::uintptr_t, int>> matched;
                            for (std::size_t i = 0; i < n_sub; ++i) {
                                if (do_kill && kill_limit > 0 && total_processed + static_cast<std::int32_t>(matched.size()) >= kill_limit) {
                                    break;
                                }
                                std::uintptr_t sub_addr = 0;
                                std::uintptr_t def_addr = 0;
                                std::uint8_t br = 0xFFu;
                                if (safe_read(sbeg + i * 8, sub_addr) && sub_addr >= 0x10000 &&
                                    safe_read(sub_addr + g_layout.subunit_def, def_addr) && def_addr >= 0x10000 &&
                                    safe_read(def_addr + g_layout.subunit_branch, br) && br <= 6) {
                                    if (branch_matches_selector(static_cast<int>(br), branch_sel)) {
                                        if (do_kill) {
                                            matched.emplace_back(sub_addr, static_cast<int>(br));
                                        } else {
                                            out_per_branch[br] += 1;
                                            total_processed += 1;
                                        }
                                    }
                                }
                            }

                            if (do_kill && !matched.empty()) {
                                void* unit_ptr = reinterpret_cast<void*>(unit_addr);
                                for (const auto& [sub_addr, br] : matched) {
                                    call_destroy_single_subunit_seh(unit_ptr, reinterpret_cast<void*>(sub_addr));
                                    out_per_branch[static_cast<std::size_t>(br)] += 1;
                                    total_processed += 1;
                                }
                                std::uintptr_t nbeg = 0, nend = 0;
                                if (safe_read(unit_addr + g_layout.unit_subunits_begin, nbeg) &&
                                    safe_read(unit_addr + g_layout.unit_subunits_end, nend) &&
                                    nend <= nbeg) {
                                    call_disband_empty_unit_seh(unit_ptr);
                                }
                            }
                        }
                    }
                }
            }

            if (do_kill && kill_limit > 0 && total_processed >= kill_limit) break;
            if (next_node == node) break;
            node = next_node;
        }
    };

    if (single_prov_addr != 0) {
        process_province(single_prov_addr);
    } else {
        const std::int32_t limit = province_limit();
        for (std::int32_t pid = 1; pid < limit; ++pid) {
            process_province(province_of_id(pid));
            if (do_kill && kill_limit > 0 && total_processed >= kill_limit) break;
        }
    }
}

inline void execute_manipulate_units(void* compiled, void* scope) {
    const auto* eff = static_cast<const CompiledManipulateUnitsEffect*>(compiled);
    if (!eff || eff->mode == UnitManipMode::Invalid || !scope) return;

    const ScopeInfo cur = inspect_scope(scope);

    // Resolve `owner` country
    ScopeInfo owner_sc = cur;
    if (eff->has_owner) {
        owner_sc = eff->owner_target.resolve(scope);
        if (owner_sc.country == 0 && !eff->owner_text.empty()) {
            owner_sc = resolve_scope_chain(scope, cur, eff->owner_text, &eff->ctx.scopes);
        }
    }
    std::uint64_t owner_tag = owner_sc.country_tag;
    const std::uintptr_t owner_country = scope_country_or_owner(owner_sc, &owner_tag);
    if (owner_country == 0 || !tag_is_valid(owner_tag)) return;

    // Resolve `where` province (defaults to current province, or `owner`'s capital province)
    std::uintptr_t where_prov = cur.province;
    if (eff->has_where) {
        // Support numeric province ID directly (e.g. `where = 101`) or scope chain (`capital_scope`)
        std::int64_t pid_milli = 0;
        if (parse_fixed_milli(eff->where_text, pid_milli) && pid_milli >= 1000) {
            where_prov = province_of_id(static_cast<std::int32_t>(pid_milli / 1000));
        } else {
            ScopeInfo wsc = eff->where_target.resolve(scope);
            if (wsc.province == 0 && !eff->where_text.empty()) {
                wsc = resolve_scope_chain(scope, cur, eff->where_text, &eff->ctx.scopes);
            }
            where_prov = wsc.province;
        }
    }
    if (where_prov == 0) {
        std::int32_t cap_id = 0;
        if (safe_read(owner_country + g_layout.country_capital, cap_id) && cap_id > 0) {
            where_prov = province_of_id(cap_id);
        }
    }

    // Evaluate formulas
    const FormulaResolver resolver = eff->ctx.make_resolver(scope, cur);
    std::vector<std::int64_t> locals;
    bool div_zero = false;
    eff->ctx.eval_locals(resolver, locals, div_zero);

    std::int32_t eval_amount = eff->amount_const;
    if (eff->has_amount_expr) {
        const FormulaEvalResult res = evaluate_formula(eff->amount_prog, resolver, locals, false);
        eval_amount = res.ok ? static_cast<std::int32_t>(res.value_milli / kFixedScale) : 0;
    }
    const std::int32_t max_cap = std::max<std::int32_t>(1, eff->max_amount);
    const std::int32_t special_cat = resolve_special_cat_id(eff->special_type_name);
    std::int32_t total_affected = 0;

    if (eff->mode == UnitManipMode::Spawn) {
        if (where_prov == 0 || eff->branch_selector < 0 || eff->branch_selector > 6) return;
        const std::int32_t cnt = std::clamp<std::int32_t>(eval_amount, 0, max_cap);
        if (cnt <= 0) return;
        const std::uintptr_t def = resolve_Preferred_unit_def(owner_country, eff->branch_selector);
        if (def == 0) return;
        if (call_spawn_unit_seh(reinterpret_cast<void*>(owner_country), special_cat,
                                reinterpret_cast<const void*>(def), reinterpret_cast<void*>(where_prov),
                                cnt, eff->costs_manpower)) {
            total_affected = cnt;
        }
    } else if (eff->mode == UnitManipMode::Kill) {
        const std::int32_t lim = eff->amount_is_all ? max_cap : std::clamp<std::int32_t>(eval_amount, 0, max_cap);
        if (lim <= 0) return;
        std::array<std::int32_t, 7> killed{};
        scan_or_kill_subunits(eff->whole_country ? 0 : where_prov, owner_tag, eff->branch_selector,
                              true, lim, eff->skip_in_combat, killed);
        for (std::int32_t c : killed) total_affected += c;
    } else if (eff->mode == UnitManipMode::Refit) {
        if (where_prov == 0) return;
        const std::int32_t lim = (eff->amount_is_all || (!eff->has_amount_expr && eff->amount_const <= 0))
                                     ? max_cap
                                     : std::clamp<std::int32_t>(eval_amount, 0, max_cap);
        if (lim <= 0) return;
        std::array<std::int32_t, 7> killed{};
        scan_or_kill_subunits(eff->whole_country ? 0 : where_prov, owner_tag, eff->branch_selector,
                              true, lim, eff->skip_in_combat, killed);
        for (int br = 0; br <= 6; ++br) {
            if (killed[static_cast<std::size_t>(br)] <= 0) continue;
            const int out_br = (eff->to_branch_override >= 0 && eff->to_branch_override <= 6) ? eff->to_branch_override : br;
            const std::uintptr_t def = resolve_Preferred_unit_def(owner_country, out_br);
            if (def != 0) {
                (void)call_spawn_unit_seh(reinterpret_cast<void*>(owner_country), special_cat,
                                          reinterpret_cast<const void*>(def), reinterpret_cast<void*>(where_prov),
                                          killed[static_cast<std::size_t>(br)], false);
                total_affected += killed[static_cast<std::size_t>(br)];
            }
        }
    } else if (eff->mode == UnitManipMode::Capture) {
        if (where_prov == 0) return;
        ScopeInfo from_sc = cur;
        if (eff->has_from) {
            from_sc = eff->from_target.resolve(scope);
            if (from_sc.country == 0 && !eff->from_text.empty()) {
                from_sc = resolve_scope_chain(scope, cur, eff->from_text, &eff->ctx.scopes);
            }
        }
        std::uint64_t from_tag = from_sc.country_tag;
        (void)scope_country_or_owner(from_sc, &from_tag);
        if (!tag_is_valid(from_tag)) return;

        std::int64_t ratio_milli = eff->ratio_const_milli;
        if (eff->has_ratio_expr) {
            const FormulaEvalResult rres = evaluate_formula(eff->ratio_prog, resolver, locals, false);
            ratio_milli = rres.ok ? rres.value_milli : 0;
        }

        std::array<std::int32_t, 7> counts{};
        scan_or_kill_subunits(0, from_tag, eff->branch_selector, false, 0, eff->skip_in_combat, counts);

        for (int br = 0; br <= 6; ++br) {
            const std::int32_t src_cnt = counts[static_cast<std::size_t>(br)];
            if (src_cnt <= 0) continue;
            std::int32_t take = 0;
            if (ratio_milli > 0 || eff->has_ratio_expr) {
                take = static_cast<std::int32_t>((static_cast<std::int64_t>(src_cnt) * std::max<std::int64_t>(0, ratio_milli)) / 1000);
            } else {
                take = eval_amount;
            }
            take = std::clamp<std::int32_t>(take, 0, std::min<std::int32_t>(src_cnt, max_cap));
            if (take <= 0) continue;

            if (eff->remove_from_target) {
                std::array<std::int32_t, 7> actual_killed{};
                scan_or_kill_subunits(0, from_tag, br, true, take, eff->skip_in_combat, actual_killed);
                take = actual_killed[static_cast<std::size_t>(br)];
            }
            if (take > 0) {
                const std::uintptr_t def = resolve_Preferred_unit_def(owner_country, br);
                if (def != 0 && call_spawn_unit_seh(reinterpret_cast<void*>(owner_country), special_cat,
                                                    reinterpret_cast<const void*>(def), reinterpret_cast<void*>(where_prov),
                                                    take, false)) {
                    total_affected += take;
                }
            }
        }
    }

    if (!eff->save_count_to.empty()) {
        ScopeInfo sc = owner_sc;
        if (sc.country == 0) { sc.country = owner_country; sc.country_tag = owner_tag; }
        (void)write_scope_variable(sc, eff->save_count_to, total_affected * 1000);
    }
}

inline std::string describe_manipulate_units(void* compiled, void*) {
    const auto* eff = static_cast<const CompiledManipulateUnitsEffect*>(compiled);
    if (!eff || eff->hidden) return {};
    if (!eff->custom_tooltip_key.empty()) {
        const std::string loc = localise_key(eff->custom_tooltip_key.c_str());
        return loc.empty() ? eff->custom_tooltip_key : loc;
    }
    return {};
}

inline void destroy_manipulate_units(void* compiled) {
    delete static_cast<CompiledManipulateUnitsEffect*>(compiled);
}

inline bool register_manipulate_units(edg::core::EffectEngine& effects,
                                      const std::atomic<bool>* suspended_flag) {
    edg::core::EffectSpec spec;
    spec.key = "edg_manipulate_units";
    spec.accepts_block = true;
    spec.accepts_plain = false;
    spec.module_suspended = suspended_flag;
    spec.compile = &compile_manipulate_units;
    spec.execute = &execute_manipulate_units;
    spec.describe = &describe_manipulate_units;
    spec.destroy = &destroy_manipulate_units;
    return effects.register_effect(std::move(spec));
}

}  // namespace edg_script

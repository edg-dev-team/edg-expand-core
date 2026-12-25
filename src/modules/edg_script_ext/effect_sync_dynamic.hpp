#pragma once

// P2: Runtime Dynamic '#' Key Interpolation Primitives:
//   - `edg_sync_dynamic_modifier` (Effect): tier (`1..N`) or binary (`1,2,4,8..max_bit`) modifier sync
//   - `edg_sync_dynamic_flag` (Effect): clear range + set/clear dynamically indexed country/province flag
//   - `edg_has_dynamic_flag` (Trigger): real-time check for dynamically indexed country/province flag

#include "core/effect_engine.hpp"
#include "core/trigger_engine.hpp"
#include "formula_expr.hpp"
#include "formula_runtime.hpp"
#include "primitive_logic.hpp"
#include "script_bridge.hpp"
#include "settings.gen.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace edg_script {

enum class DynamicModSyncMode : std::uint8_t {
    Tier = 0,
    Binary = 1,
};

struct CompiledSyncDynamicModEffect {
    FormulaContext ctx;

    bool has_to = false;
    std::string to_text;
    NativeScopeTarget to_target;

    std::string pattern;
    DynamicModSyncMode mode = DynamicModSyncMode::Tier;
    std::string raw_expr;
    FormulaProgram program;

    std::int64_t min_tier = 1;
    std::int64_t max_tier = 1;  // in Binary mode, represents max_bit (e.g. 512)
    bool clamp_value = true;

    std::int32_t duration_days = -1;
    bool permanent_province = false;
    bool hidden_modifier = false;
    bool force_province = false;
    bool force_country = false;

    bool hidden = true;
    std::string custom_tooltip_key;
    std::string parse_warning;
};

inline void* compile_sync_dynamic_modifier(const RawBlock& block) {
    auto* eff = new CompiledSyncDynamicModEffect();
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

        if (k == "to" || k == "target_scope") {
            eff->has_to = true;
            eff->to_text.assign(v);
            (void)(eff->to_target.init_from_token(m.rhs_token) || eff->to_target.init_from_text(v));
        } else if (k == "pattern" || k == "name" || k == "prefix") {
            eff->pattern.assign(v);
        } else if (k == "mode") {
            const std::string low = to_lower_ascii(v);
            if (low == "binary" || low == "bits") eff->mode = DynamicModSyncMode::Binary;
            else eff->mode = DynamicModSyncMode::Tier;
        } else if (k == "expr" || k == "value" || k == "index") {
            eff->raw_expr.assign(v);
        } else if (k == "min" || k == "min_tier") {
            std::int64_t mv = 1000;
            if (parse_fixed_milli(v, mv)) eff->min_tier = mv / 1000;
        } else if (k == "max" || k == "max_tier" || k == "max_bit") {
            std::int64_t mv = 1000;
            if (parse_fixed_milli(v, mv)) eff->max_tier = mv / 1000;
        } else if (k == "clamp") {
            (void)parse_bool_yes_no(v, eff->clamp_value);
        } else if (k == "duration") {
            std::int64_t dv = -1000;
            if (parse_fixed_milli(v, dv)) eff->duration_days = static_cast<std::int32_t>(dv / 1000);
        } else if (k == "permanent" || k == "permanent_province") {
            (void)parse_bool_yes_no(v, eff->permanent_province);
        } else if (k == "hidden_modifier") {
            (void)parse_bool_yes_no(v, eff->hidden_modifier);
        } else if (k == "scope_type") {
            const std::string low = to_lower_ascii(v);
            eff->force_province = (low == "province");
            eff->force_country = (low == "country");
        } else if (k == "hidden") {
            (void)parse_bool_yes_no(v, eff->hidden);
        } else if (k == "tooltip" || k == "custom_tooltip") {
            eff->custom_tooltip_key.assign(v);
            eff->hidden = false;
        } else {
            warn = "unrecognized member '" + m.name + "'";
        }
    }

    if (eff->pattern.empty()) {
        warn = "missing 'pattern'";
    } else if (eff->raw_expr.empty()) {
        warn = "missing 'expr' / 'value'";
    } else {
        std::string err;
        if (!compile_formula(eff->raw_expr, eff->ctx.local_slots, eff->program, err)) {
            warn = "expr: " + err;
        }
    }

    if (!warn.empty()) {
        eff->parse_warning = warn;
        try { anvil::Host{}.warn("edg_sync_dynamic_modifier: {}", warn); } catch (...) {}
    }
    return eff;
}

inline void execute_sync_dynamic_modifier(void* compiled, void* scope) {
    const auto* eff = static_cast<const CompiledSyncDynamicModEffect*>(compiled);
    if (!eff || eff->pattern.empty() || eff->program.empty() || !scope) return;

    const ScopeInfo cur = inspect_scope(scope);
    ScopeInfo tgt = cur;
    if (eff->has_to) {
        tgt = eff->to_target.resolve(scope);
        if (tgt.country == 0 && tgt.province == 0 && !eff->to_text.empty()) {
            tgt = resolve_scope_chain(scope, cur, eff->to_text, &eff->ctx.scopes);
        }
    }

    const FormulaResolver resolver = eff->ctx.make_resolver(scope, cur);
    std::vector<std::int64_t> locals;
    bool div_zero = false;
    eff->ctx.eval_locals(resolver, locals, div_zero);
    const FormulaEvalResult res = evaluate_formula(eff->program, resolver, locals, false);
    const std::int64_t val_int = res.ok ? (res.value_milli / kFixedScale) : 0;

    const bool use_prov = eff->force_province || (!eff->force_country && tgt.province != 0 && tgt.country == 0);
    std::uintptr_t target_addr = use_prov ? tgt.province : scope_country_or_owner(tgt);
    if (target_addr == 0) return;
    void* target_ptr = reinterpret_cast<void*>(target_addr);

    auto remove_one = [&](std::int64_t idx) {
        std::string key;
        if (!format_indexed_pattern(eff->pattern, idx, key)) return;
        if (const void* def = call_find_valid_static_modifier_seh(key.c_str())) {
            if (use_prov) call_province_remove_timed_mod_seh(target_ptr, def);
            else call_country_remove_timed_mod_seh(target_ptr, def);
        }
    };
    auto add_one = [&](std::int64_t idx) {
        std::string key;
        if (!format_indexed_pattern(eff->pattern, idx, key)) return;
        const void* def = call_find_valid_static_modifier_seh(key.c_str());
        if (def) {
            if (use_prov) {
                call_province_add_timed_mod_seh(target_ptr, def, eff->duration_days,
                                                eff->permanent_province, eff->hidden_modifier);
            } else {
                call_country_add_timed_mod_seh(target_ptr, def, eff->duration_days, eff->hidden_modifier);
            }
        }
        if (cfg::script_ext_debug_log.get()) {
            try {
                anvil::Host{}.info("edg_sync_dynamic_modifier: add key='{}' use_prov={} val={} found={}",
                                   key, use_prov ? 1 : 0, val_int, def != nullptr ? 1 : 0);
            } catch (...) {
            }
        }
    };

    if (eff->mode == DynamicModSyncMode::Tier) {
        const std::int64_t lo = std::min(eff->min_tier, eff->max_tier);
        const std::int64_t hi = std::max(eff->min_tier, eff->max_tier);
        if (hi - lo > 512) return;

        std::int64_t active = val_int;
        if (eff->clamp_value && active > hi) active = hi;

        for (std::int64_t t = lo; t <= hi; ++t) {
            if (t != active) remove_one(t);
        }
        if (active >= lo && active <= hi) {
            add_one(active);
        }
    } else {
        std::vector<std::int64_t> all_bits;
        std::vector<std::int64_t> active_bits;
        compute_binary_decomposition(val_int, eff->max_tier, eff->clamp_value, all_bits, active_bits);
        for (std::int64_t bit : all_bits) {
            if (std::find(active_bits.begin(), active_bits.end(), bit) == active_bits.end()) {
                remove_one(bit);
            }
        }
        for (std::int64_t bit : active_bits) {
            add_one(bit);
        }
    }

    if (!use_prov) {
        call_recalc_modifiers_seh(target_ptr);
    }
}

inline std::string describe_sync_dynamic_modifier(void* compiled, void*) {
    const auto* eff = static_cast<const CompiledSyncDynamicModEffect*>(compiled);
    if (!eff || eff->hidden) return {};
    if (!eff->custom_tooltip_key.empty()) {
        const std::string loc = localise_key(eff->custom_tooltip_key.c_str());
        return loc.empty() ? eff->custom_tooltip_key : loc;
    }
    return {};
}

inline void destroy_sync_dynamic_modifier(void* compiled) {
    delete static_cast<CompiledSyncDynamicModEffect*>(compiled);
}

// --- `edg_sync_dynamic_flag` (Effect) & `edg_has_dynamic_flag` (Trigger) ---

struct CompiledSyncDynamicFlagEffect {
    FormulaContext ctx;
    bool has_to = false;
    std::string to_text;
    NativeScopeTarget to_target;

    std::string pattern;
    std::string raw_expr;
    FormulaProgram program;

    bool has_clear_range = false;
    std::int64_t clear_min = 0;
    std::int64_t clear_max = -1;
    bool is_clear_action = false;
    bool force_province = false;
    bool force_country = false;

    bool hidden = true;
    std::string custom_tooltip_key;
};

inline void* compile_sync_dynamic_flag(const RawBlock& block) {
    auto* eff = new CompiledSyncDynamicFlagEffect();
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
        if (k == "to" || k == "target_scope") {
            eff->has_to = true;
            eff->to_text.assign(v);
            (void)(eff->to_target.init_from_token(m.rhs_token) || eff->to_target.init_from_text(v));
        } else if (k == "pattern" || k == "flag") {
            eff->pattern.assign(v);
        } else if (k == "index" || k == "expr" || k == "value") {
            eff->raw_expr.assign(v);
        } else if (k == "clear_min") {
            std::int64_t cv = 0;
            if (parse_fixed_milli(v, cv)) { eff->clear_min = cv / 1000; eff->has_clear_range = true; }
        } else if (k == "clear_max") {
            std::int64_t cv = 0;
            if (parse_fixed_milli(v, cv)) { eff->clear_max = cv / 1000; eff->has_clear_range = true; }
        } else if (k == "action" || k == "mode") {
            const std::string low = to_lower_ascii(v);
            eff->is_clear_action = (low == "clear" || low == "clr");
        } else if (k == "scope_type") {
            const std::string low = to_lower_ascii(v);
            eff->force_province = (low == "province");
            eff->force_country = (low == "country");
        } else if (k == "hidden") {
            (void)parse_bool_yes_no(v, eff->hidden);
        } else if (k == "tooltip" || k == "custom_tooltip") {
            eff->custom_tooltip_key.assign(v);
            eff->hidden = false;
        }
    }

    if (!eff->raw_expr.empty()) {
        std::string err;
        if (!compile_formula(eff->raw_expr, eff->ctx.local_slots, eff->program, err)) {
            warn = err;
        }
    }
    if (!warn.empty()) {
        try { anvil::Host{}.warn("edg_sync_dynamic_flag: {}", warn); } catch (...) {}
    }
    return eff;
}

inline void execute_sync_dynamic_flag(void* compiled, void* scope) {
    const auto* eff = static_cast<const CompiledSyncDynamicFlagEffect*>(compiled);
    if (!eff || eff->pattern.empty() || !scope) return;

    const ScopeInfo cur = inspect_scope(scope);
    ScopeInfo tgt = cur;
    if (eff->has_to) {
        tgt = eff->to_target.resolve(scope);
        if (tgt.country == 0 && tgt.province == 0 && !eff->to_text.empty()) {
            tgt = resolve_scope_chain(scope, cur, eff->to_text, &eff->ctx.scopes);
        }
    }

    const bool use_prov = eff->force_province || (!eff->force_country && tgt.province != 0 && tgt.country == 0);
    std::uintptr_t flags_addr = 0;
    if (use_prov) {
        if (tgt.province == 0) return;
        flags_addr = tgt.province + g_layout.province_flags;
    } else {
        const std::uintptr_t c = scope_country_or_owner(tgt);
        if (c == 0) return;
        flags_addr = c + g_layout.country_flags;
    }
    void* flags_ptr = reinterpret_cast<void*>(flags_addr);

    if (eff->has_clear_range && eff->clear_max >= eff->clear_min && (eff->clear_max - eff->clear_min) <= 512) {
        for (std::int64_t idx = eff->clear_min; idx <= eff->clear_max; ++idx) {
            std::string key;
            if (format_indexed_pattern(eff->pattern, idx, key)) {
                if (const auto fid = intern_flag_name(key)) {
                    call_flags_clear_seh(flags_ptr, *fid);
                }
            }
        }
    }

    if (!eff->program.empty()) {
        const FormulaResolver resolver = eff->ctx.make_resolver(scope, cur);
        std::vector<std::int64_t> locals;
        bool div_zero = false;
        eff->ctx.eval_locals(resolver, locals, div_zero);
        const FormulaEvalResult res = evaluate_formula(eff->program, resolver, locals, false);
        if (res.ok) {
            const std::int64_t idx = res.value_milli / kFixedScale;
            std::string key;
            if (format_indexed_pattern(eff->pattern, idx, key)) {
                if (const auto fid = intern_flag_name(key)) {
                    if (eff->is_clear_action) call_flags_clear_seh(flags_ptr, *fid);
                    else call_flags_set_seh(flags_ptr, *fid);
                }
            }
        }
    }
}

inline std::string describe_sync_dynamic_flag(void* compiled, void*) {
    const auto* eff = static_cast<const CompiledSyncDynamicFlagEffect*>(compiled);
    if (!eff || eff->hidden) return {};
    if (!eff->custom_tooltip_key.empty()) {
        const std::string loc = localise_key(eff->custom_tooltip_key.c_str());
        return loc.empty() ? eff->custom_tooltip_key : loc;
    }
    return {};
}

inline void destroy_sync_dynamic_flag(void* compiled) {
    delete static_cast<CompiledSyncDynamicFlagEffect*>(compiled);
}

struct CompiledHasDynamicFlagTrigger {
    FormulaContext ctx;
    bool has_from = false;
    std::string from_text;
    NativeScopeTarget from_target;

    std::string pattern;
    FormulaProgram program;
    bool force_province = false;
    bool force_country = false;

    bool hidden = false;
    std::string custom_tooltip_key;
};

inline void* compile_has_dynamic_flag(const RawBlock& block) {
    auto* t = new CompiledHasDynamicFlagTrigger();
    std::string warn;
    std::string raw_expr;

    for (const RawSubBlock& sub : block.sub_blocks) {
        const std::string sk = to_lower_ascii(trim_ascii(sub.name));
        if (sk == "scopes") t->ctx.compile_scopes_subblock(sub, warn);
    }
    for (const RawSubBlock& sub : block.sub_blocks) {
        const std::string sk = to_lower_ascii(trim_ascii(sub.name));
        if (sk == "let" || sk == "locals") t->ctx.compile_let_subblock(sub, warn);
    }

    for (const RawMember& m : block.members) {
        const std::string k = to_lower_ascii(trim_ascii(m.name));
        const std::string_view v = trim_ascii(m.value);
        if (k == "who" || k == "from" || k == "target_scope") {
            t->has_from = true;
            t->from_text.assign(v);
            (void)(t->from_target.init_from_token(m.rhs_token) || t->from_target.init_from_text(v));
        } else if (k == "pattern" || k == "flag") {
            t->pattern.assign(v);
        } else if (k == "index" || k == "expr" || k == "value") {
            raw_expr.assign(v);
        } else if (k == "scope_type") {
            const std::string low = to_lower_ascii(v);
            t->force_province = (low == "province");
            t->force_country = (low == "country");
        } else if (k == "hidden") {
            (void)parse_bool_yes_no(v, t->hidden);
        } else if (k == "tooltip" || k == "custom_tooltip") {
            t->custom_tooltip_key.assign(v);
        }
    }

    if (!raw_expr.empty()) {
        std::string err;
        (void)compile_formula(raw_expr, t->ctx.local_slots, t->program, err);
    }
    return t;
}

inline bool evaluate_has_dynamic_flag(void* compiled, void* scope) {
    const auto* t = static_cast<const CompiledHasDynamicFlagTrigger*>(compiled);
    if (!t || t->pattern.empty() || t->program.empty() || !scope) return false;

    const ScopeInfo cur = inspect_scope(scope);
    ScopeInfo tgt = cur;
    if (t->has_from) {
        tgt = t->from_target.resolve(scope);
        if (tgt.country == 0 && tgt.province == 0 && !t->from_text.empty()) {
            tgt = resolve_scope_chain(scope, cur, t->from_text, &t->ctx.scopes);
        }
    }

    const bool use_prov = t->force_province || (!t->force_country && tgt.province != 0 && tgt.country == 0);
    std::uintptr_t flags_addr = 0;
    if (use_prov) {
        if (tgt.province == 0) return false;
        flags_addr = tgt.province + g_layout.province_flags;
    } else {
        const std::uintptr_t c = scope_country_or_owner(tgt);
        if (c == 0) return false;
        flags_addr = c + g_layout.country_flags;
    }

    const FormulaResolver resolver = t->ctx.make_resolver(scope, cur);
    std::vector<std::int64_t> locals;
    bool div_zero = false;
    t->ctx.eval_locals(resolver, locals, div_zero);
    const FormulaEvalResult res = evaluate_formula(t->program, resolver, locals, false);
    if (!res.ok) return false;

    std::string key;
    if (!format_indexed_pattern(t->pattern, res.value_milli / kFixedScale, key)) return false;
    const auto fid = intern_flag_name(key);
    if (!fid) return false;
    return has_flag_id_in_container(flags_addr, *fid);
}

inline std::string describe_has_dynamic_flag(void* compiled, void*, bool) {
    const auto* t = static_cast<const CompiledHasDynamicFlagTrigger*>(compiled);
    if (!t || t->hidden) return {};
    if (!t->custom_tooltip_key.empty()) {
        const std::string loc = localise_key(t->custom_tooltip_key.c_str());
        return loc.empty() ? t->custom_tooltip_key : loc;
    }
    return {};
}

inline void destroy_has_dynamic_flag(void* compiled) {
    delete static_cast<CompiledHasDynamicFlagTrigger*>(compiled);
}

inline bool register_dynamic_sync_primitives(edg::core::EffectEngine& effects,
                                             edg::core::TriggerEngine& triggers,
                                             const std::atomic<bool>* suspended_flag) {
    edg::core::EffectSpec mod_spec;
    mod_spec.key = "edg_sync_dynamic_modifier";
    mod_spec.accepts_block = true;
    mod_spec.accepts_plain = false;
    mod_spec.module_suspended = suspended_flag;
    mod_spec.compile = &compile_sync_dynamic_modifier;
    mod_spec.execute = &execute_sync_dynamic_modifier;
    mod_spec.describe = &describe_sync_dynamic_modifier;
    mod_spec.destroy = &destroy_sync_dynamic_modifier;

    edg::core::EffectSpec flag_spec;
    flag_spec.key = "edg_sync_dynamic_flag";
    flag_spec.accepts_block = true;
    flag_spec.accepts_plain = false;
    flag_spec.module_suspended = suspended_flag;
    flag_spec.compile = &compile_sync_dynamic_flag;
    flag_spec.execute = &execute_sync_dynamic_flag;
    flag_spec.describe = &describe_sync_dynamic_flag;
    flag_spec.destroy = &destroy_sync_dynamic_flag;

    edg::core::TriggerSpec trig_spec;
    trig_spec.key = "edg_has_dynamic_flag";
    trig_spec.accepts_block = true;
    trig_spec.accepts_plain = false;
    trig_spec.module_suspended = suspended_flag;
    trig_spec.compile = &compile_has_dynamic_flag;
    trig_spec.evaluate = &evaluate_has_dynamic_flag;
    trig_spec.describe = &describe_has_dynamic_flag;
    trig_spec.destroy = &destroy_has_dynamic_flag;

    return effects.register_effect(std::move(mod_spec)) &&
           effects.register_effect(std::move(flag_spec)) &&
           triggers.register_trigger(std::move(trig_spec));
}

}  // namespace edg_script

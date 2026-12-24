#pragma once

// `edg_eval_var`: deterministic fixed-point formula evaluation effect with
// direct game data export, chained cross-scope reads/writes, `scopes` aliases,
// stack-only `let` local variables, and single (`var`+`expr`) or multi (`set={}`) writes.

#include "core/effect_engine.hpp"
#include "formula_expr.hpp"
#include "formula_runtime.hpp"
#include "script_bridge.hpp"
#include "settings.gen.hpp"

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace edg_script {

enum class EvalWriteMode : std::uint8_t {
    Set = 0,
    Add,
    Sub,
};

struct EvalSetEntry {
    std::string scope_prefix;  // optional inline scope prefix (e.g. "ROOT" in "ROOT.my_var")
    std::string var_name;
    FormulaProgram program;
};

struct CompiledEvalVarEffect {
    FormulaContext ctx;

    bool has_to = false;
    std::string to_text;
    NativeScopeTarget to_target;

    // Single-target form: var = <name_or_scope.name>, expr = "<formula>"
    std::string single_scope_prefix;
    std::string single_var_name;
    FormulaProgram single_program;
    EvalWriteMode single_mode = EvalWriteMode::Set;

    // Multi-target form: set = { a = "..." ROOT.b = "..." }
    std::vector<EvalSetEntry> set_entries;

    RoundMode round_mode = RoundMode::None;
    std::optional<ValueRef> clamp_min;
    std::optional<ValueRef> clamp_max;

    bool hidden = true;
    bool hidden_explicit = false;
    std::string custom_tooltip_key;
    std::string parse_warning;
};

inline void* compile_eval_var(const RawBlock& block) {
    auto* eff = new CompiledEvalVarEffect();
    std::string warn;

    // 1. Process `scopes` and `let` sub-blocks first so `set` and `expr` can see all aliases & locals.
    for (const RawSubBlock& sub : block.sub_blocks) {
        const std::string sk = to_lower_ascii(trim_ascii(sub.name));
        if (sk == "scopes") {
            eff->ctx.compile_scopes_subblock(sub, warn);
        }
    }
    for (const RawSubBlock& sub : block.sub_blocks) {
        const std::string sk = to_lower_ascii(trim_ascii(sub.name));
        if (sk == "let" || sk == "locals") {
            eff->ctx.compile_let_subblock(sub, warn);
        }
    }

    // 2. Process top-level members.
    std::string raw_expr;
    for (const RawMember& m : block.members) {
        const std::string k = to_lower_ascii(trim_ascii(m.name));
        const std::string_view v = trim_ascii(m.value);

        if (k == "to") {
            eff->has_to = true;
            eff->to_text.assign(v);
            if (!eff->to_target.init_from_token(m.rhs_token) && !eff->to_target.init_from_text(v)) {
                warn = "failed to parse to scope '" + std::string(v) + "'";
            }
            continue;
        }
        if (k == "var" || k == "target_var" || k == "which") {
            split_scope_chain(v, eff->single_scope_prefix, eff->single_var_name);
            continue;
        }
        if (k == "expr" || k == "formula" || k == "value") {
            raw_expr.assign(v);
            continue;
        }
        if (k == "mode") {
            const std::string low = to_lower_ascii(v);
            if (low == "set") eff->single_mode = EvalWriteMode::Set;
            else if (low == "add") eff->single_mode = EvalWriteMode::Add;
            else if (low == "sub" || low == "subtract") eff->single_mode = EvalWriteMode::Sub;
            else warn = "unknown mode '" + std::string(v) + "'";
            continue;
        }
        if (k == "round") {
            if (!parse_round_mode(v, eff->round_mode)) warn = "invalid round mode '" + std::string(v) + "'";
            continue;
        }
        if (k == "min") {
            ValueRef ref;
            if (parse_value_ref(v, ref)) eff->clamp_min = std::move(ref);
            else warn = "invalid min '" + std::string(v) + "'";
            continue;
        }
        if (k == "max") {
            ValueRef ref;
            if (parse_value_ref(v, ref)) eff->clamp_max = std::move(ref);
            else warn = "invalid max '" + std::string(v) + "'";
            continue;
        }
        if (k == "hidden") {
            bool flag = true;
            if (parse_bool_yes_no(v, flag)) {
                eff->hidden = flag;
                eff->hidden_explicit = true;
            }
            continue;
        }
        if (k == "tooltip" || k == "custom_tooltip") {
            eff->custom_tooltip_key.assign(v);
            continue;
        }

        warn = "unrecognized member '" + m.name + "'";
    }

    // 3. Compile `set = { ... }` multi-assignment sub-block(s).
    for (const RawSubBlock& sub : block.sub_blocks) {
        const std::string sk = to_lower_ascii(trim_ascii(sub.name));
        if (sk == "set") {
            for (const RawMember& m : sub.members) {
                EvalSetEntry entry;
                split_scope_chain(trim_ascii(m.name), entry.scope_prefix, entry.var_name);
                if (entry.var_name.empty()) continue;
                std::string err;
                if (!compile_formula(m.value, eff->ctx.local_slots, entry.program, err)) {
                    warn = "set." + m.name + ": " + err;
                    continue;
                }
                eff->set_entries.push_back(std::move(entry));
            }
        } else if (sk != "scopes" && sk != "let" && sk != "locals") {
            warn = "unrecognized sub-block '" + sub.name + "'";
        }
    }

    // 4. Compile single-target expr if present.
    if (!raw_expr.empty()) {
        std::string err;
        if (!compile_formula(raw_expr, eff->ctx.local_slots, eff->single_program, err)) {
            warn = "expr: " + err;
        }
    }

    if (!eff->custom_tooltip_key.empty() && !eff->hidden_explicit) {
        eff->hidden = false;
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

inline std::int64_t postprocess_eval_value(const CompiledEvalVarEffect& eff,
                                           std::int64_t v,
                                           const void* current_scope,
                                           const ScopeInfo& cur_scope) {
    v = apply_round_milli(v, eff.round_mode);
    if (const auto lo = eval_optional_bound(eff.clamp_min, current_scope, cur_scope, &eff.ctx.scopes)) {
        if (v < *lo) v = *lo;
    }
    if (const auto hi = eval_optional_bound(eff.clamp_max, current_scope, cur_scope, &eff.ctx.scopes)) {
        if (v > *hi) v = *hi;
    }
    return v;
}

inline ScopeInfo resolve_eval_dest_scope(const CompiledEvalVarEffect& eff,
                                         void* current_scope,
                                         const ScopeInfo& cur_scope,
                                         std::string_view inline_prefix) {
    if (!inline_prefix.empty()) {
        return resolve_scope_chain(current_scope, cur_scope, inline_prefix, &eff.ctx.scopes);
    }
    if (eff.has_to) {
        ScopeInfo to_sc = eff.to_target.resolve(current_scope);
        if (to_sc.country == 0 && to_sc.province == 0 && !eff.to_text.empty()) {
            to_sc = resolve_scope_chain(current_scope, cur_scope, eff.to_text, &eff.ctx.scopes);
        }
        return to_sc;
    }
    return cur_scope;
}

inline void execute_eval_var(void* compiled, void* scope) {
    const auto* eff = static_cast<const CompiledEvalVarEffect*>(compiled);
    if (!eff || !scope) return;

    const ScopeInfo cur = inspect_scope(scope);
    const FormulaResolver resolver = eff->ctx.make_resolver(scope, cur);
    std::vector<std::int64_t> locals;
    bool div_zero = false;
    eff->ctx.eval_locals(resolver, locals, div_zero);

    // Execute `set = { ... }` entries in declaration order
    for (const EvalSetEntry& entry : eff->set_entries) {
        const FormulaEvalResult res = evaluate_formula(entry.program, resolver, locals, false);
        if (res.div_by_zero) div_zero = true;
        if (!res.ok) continue;
        const std::int64_t final_v = postprocess_eval_value(*eff, res.value_milli, scope, cur);
        const ScopeInfo dest = resolve_eval_dest_scope(*eff, scope, cur, entry.scope_prefix);
        write_scope_variable(dest, entry.var_name, clamp_to_var_i32(final_v));
    }

    // Execute single `var` + `expr` if present
    if (!eff->single_var_name.empty() && !eff->single_program.empty()) {
        const FormulaEvalResult res = evaluate_formula(eff->single_program, resolver, locals, false);
        if (res.div_by_zero) div_zero = true;
        if (res.ok) {
            const ScopeInfo dest = resolve_eval_dest_scope(*eff, scope, cur, eff->single_scope_prefix);
            std::int64_t val = res.value_milli;
            if (eff->single_mode == EvalWriteMode::Add) {
                val = sat_add_i64(read_scope_variable(dest, eff->single_var_name).value_or(0), val);
            } else if (eff->single_mode == EvalWriteMode::Sub) {
                val = sat_sub_i64(read_scope_variable(dest, eff->single_var_name).value_or(0), val);
            }
            val = postprocess_eval_value(*eff, val, scope, cur);
            write_scope_variable(dest, eff->single_var_name, clamp_to_var_i32(val));
        }
    }

    if (div_zero && cfg::script_ext_debug_log.get()) {
        static std::atomic<std::uint32_t> budget{32};
        if (budget.load(std::memory_order_relaxed) > 0 && budget.fetch_sub(1, std::memory_order_relaxed) > 0) {
            try {
                anvil::Host{}.warn("edg_eval_var: division/modulo by zero encountered (returned 0)");
            } catch (...) {
            }
        }
    }
}

inline std::string describe_eval_var(void* compiled, void* scope) {
    const auto* eff = static_cast<const CompiledEvalVarEffect*>(compiled);
    if (!eff || eff->hidden) return {};

    if (!eff->custom_tooltip_key.empty()) {
        const std::string loc = localise_key(eff->custom_tooltip_key.c_str());
        if (!loc.empty()) return loc;
        return eff->custom_tooltip_key;
    }

    if (!scope || eff->single_var_name.empty() || eff->single_program.empty()) return {};
    const ScopeInfo cur = inspect_scope(scope);
    const FormulaResolver resolver = eff->ctx.make_resolver(scope, cur);
    std::vector<std::int64_t> locals;
    bool div_zero = false;
    eff->ctx.eval_locals(resolver, locals, div_zero);
    const FormulaEvalResult res = evaluate_formula(eff->single_program, resolver, locals, false);
    if (!res.ok) return {};

    const ScopeInfo dest = resolve_eval_dest_scope(*eff, scope, cur, eff->single_scope_prefix);
    std::int64_t val = res.value_milli;
    if (eff->single_mode == EvalWriteMode::Add) {
        val = sat_add_i64(read_scope_variable(dest, eff->single_var_name).value_or(0), val);
    } else if (eff->single_mode == EvalWriteMode::Sub) {
        val = sat_sub_i64(read_scope_variable(dest, eff->single_var_name).value_or(0), val);
    }
    val = postprocess_eval_value(*eff, val, scope, cur);

    const bool zh = should_use_zh_game_text();
    const std::string num = format_fixed_milli(val);
    if (zh) {
        return std::string("将变量 \xA7Y") + eff->single_var_name + "\xA7! 设为 \xA7Y" + num + "\xA7!";
    }
    return std::string("Set variable \xA7Y") + eff->single_var_name + "\xA7! to \xA7Y" + num + "\xA7!";
}

inline void destroy_eval_var(void* compiled) {
    delete static_cast<CompiledEvalVarEffect*>(compiled);
}

inline bool register_eval_var(EffectEngine& engine, const std::atomic<bool>* module_suspended) {
    EffectSpec spec;
    spec.key = "edg_eval_var";
    spec.accepts_block = true;
    spec.accepts_plain = false;
    spec.module_suspended = module_suspended;
    spec.compile = &compile_eval_var;
    spec.execute = &execute_eval_var;
    spec.describe = &describe_eval_var;
    spec.destroy = &destroy_eval_var;
    return engine.register_effect(std::move(spec));
}

}  // namespace edg_script

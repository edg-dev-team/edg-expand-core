#pragma once

// `edg_transfer_var`: cross-scope variable transfer & quick assignment/accumulation.
// Syntax:
//   edg_transfer_var = {
//       from = owner        # optional, default THIS
//       to = THIS           # optional, default THIS
//       var = global_dev    # source variable (or `export = total_development`)
//       as = emp_step       # optional dest variable name (defaults to `var` / `export`)
//       mode = set          # optional: set (default) | add | sub | mult | div
//       default = 0         # optional fallback if source missing
//       round = none        # optional: none | floor | ceil | nearest | trunc
//       min = ...           # optional clamp min
//       max = ...           # optional clamp max
//       hidden = yes        # optional: default yes (auto false if tooltip is provided)
//       tooltip = MY_KEY    # optional custom localisation key
//   }

#include "core/effect_engine.hpp"
#include "formula_runtime.hpp"
#include "script_bridge.hpp"
#include "settings.gen.hpp"
#include "value_expr.hpp"

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace edg_script {

enum class TransferMode : std::uint8_t {
    Set = 0,
    Add,
    Sub,
    Mult,
    Div,
};

struct CompiledTransferVarEffect {
    bool has_from = false;
    std::string from_text;
    NativeScopeTarget from_target;

    bool has_to = false;
    std::string to_text;
    NativeScopeTarget to_target;

    bool source_is_export = false;
    std::string source_key;
    std::string dest_var;

    TransferMode mode = TransferMode::Set;
    std::int64_t default_milli = 0;
    RoundMode round_mode = RoundMode::None;
    std::optional<ValueRef> clamp_min;
    std::optional<ValueRef> clamp_max;

    bool hidden = true;
    bool hidden_explicit = false;
    std::string custom_tooltip_key;
    std::string parse_warning;
};

inline void* compile_transfer_var(const RawBlock& block) {
    auto* eff = new CompiledTransferVarEffect();
    std::string warn;

    for (const RawMember& m : block.members) {
        const std::string k = to_lower_ascii(trim_ascii(m.name));
        const std::string_view v = trim_ascii(m.value);

        if (k == "from") {
            eff->has_from = true;
            eff->from_text.assign(v);
            if (!eff->from_target.init_from_token(m.rhs_token) && !eff->from_target.init_from_text(v)) {
                warn = "failed to parse from scope '" + std::string(v) + "'";
            }
            continue;
        }
        if (k == "to") {
            eff->has_to = true;
            eff->to_text.assign(v);
            if (!eff->to_target.init_from_token(m.rhs_token) && !eff->to_target.init_from_text(v)) {
                warn = "failed to parse to scope '" + std::string(v) + "'";
            }
            continue;
        }
        if (k == "var" || k == "which") {
            eff->source_is_export = false;
            eff->source_key.assign(v);
            continue;
        }
        if (k == "export") {
            eff->source_is_export = true;
            eff->source_key.assign(v);
            continue;
        }
        if (k == "as" || k == "to_var" || k == "target_var") {
            eff->dest_var.assign(v);
            continue;
        }
        if (k == "mode") {
            const std::string low = to_lower_ascii(v);
            if (low == "set") eff->mode = TransferMode::Set;
            else if (low == "add") eff->mode = TransferMode::Add;
            else if (low == "sub" || low == "subtract") eff->mode = TransferMode::Sub;
            else if (low == "mult" || low == "multiply") eff->mode = TransferMode::Mult;
            else if (low == "div" || low == "divide") eff->mode = TransferMode::Div;
            else warn = "unknown mode '" + std::string(v) + "'";
            continue;
        }
        if (k == "default") {
            if (!parse_fixed_milli(v, eff->default_milli)) {
                warn = "invalid default value '" + std::string(v) + "'";
            }
            continue;
        }
        if (k == "round") {
            if (!parse_round_mode(v, eff->round_mode)) {
                warn = "invalid round mode '" + std::string(v) + "'";
            }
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

    if (eff->dest_var.empty() && !eff->source_key.empty()) {
        eff->dest_var = eff->source_key;
    }
    if (!eff->custom_tooltip_key.empty() && !eff->hidden_explicit) {
        eff->hidden = false;
    }
    if (eff->source_key.empty() || eff->dest_var.empty()) {
        warn = "missing required 'var' (or 'export') source key";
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

inline std::optional<std::int64_t> compute_transfer_result(const CompiledTransferVarEffect& eff,
                                                           void* current_scope,
                                                           ScopeInfo& out_dest_scope) {
    if (eff.source_key.empty() || eff.dest_var.empty()) return std::nullopt;

    const ScopeInfo cur = inspect_scope(current_scope);
    ScopeInfo src_scope = cur;
    if (eff.has_from) {
        src_scope = eff.from_target.resolve(current_scope);
        if (src_scope.country == 0 && src_scope.province == 0 && !eff.from_text.empty()) {
            src_scope = resolve_scope_chain(current_scope, cur, eff.from_text);
        }
    }

    out_dest_scope = cur;
    if (eff.has_to) {
        out_dest_scope = eff.to_target.resolve(current_scope);
        if (out_dest_scope.country == 0 && out_dest_scope.province == 0 && !eff.to_text.empty()) {
            out_dest_scope = resolve_scope_chain(current_scope, cur, eff.to_text);
        }
    }

    std::optional<std::int64_t> src_val;
    if (eff.source_is_export) {
        src_val = read_scope_export(src_scope, current_scope, eff.source_key);
    } else {
        src_val = read_scope_variable(src_scope, eff.source_key);
    }
    const std::int64_t operand = src_val.value_or(eff.default_milli);

    std::int64_t result = operand;
    if (eff.mode != TransferMode::Set) {
        const std::int64_t existing = read_scope_variable(out_dest_scope, eff.dest_var).value_or(0);
        switch (eff.mode) {
        case TransferMode::Add: result = sat_add_i64(existing, operand); break;
        case TransferMode::Sub: result = sat_sub_i64(existing, operand); break;
        case TransferMode::Mult: result = mul_div_i64(existing, operand, kFixedScale); break;
        case TransferMode::Div: result = (operand == 0) ? existing : mul_div_i64(existing, kFixedScale, operand); break;
        case TransferMode::Set: break;
        }
    }

    result = apply_round_milli(result, eff.round_mode);
    if (const auto lo = eval_optional_bound(eff.clamp_min, current_scope, cur, nullptr)) {
        if (result < *lo) result = *lo;
    }
    if (const auto hi = eval_optional_bound(eff.clamp_max, current_scope, cur, nullptr)) {
        if (result > *hi) result = *hi;
    }
    return result;
}

inline void execute_transfer_var(void* compiled, void* scope) {
    const auto* eff = static_cast<const CompiledTransferVarEffect*>(compiled);
    if (!eff || !scope) return;

    ScopeInfo dest_scope;
    const auto val = compute_transfer_result(*eff, scope, dest_scope);
    if (!val.has_value()) return;
    write_scope_variable(dest_scope, eff->dest_var, clamp_to_var_i32(*val));
}

inline std::string describe_transfer_var(void* compiled, void* scope) {
    const auto* eff = static_cast<const CompiledTransferVarEffect*>(compiled);
    if (!eff || eff->hidden) return {};

    if (!eff->custom_tooltip_key.empty()) {
        const std::string loc = localise_key(eff->custom_tooltip_key.c_str());
        if (!loc.empty()) return loc;
        return eff->custom_tooltip_key;
    }

    ScopeInfo dest_scope;
    const auto val = compute_transfer_result(*eff, scope, dest_scope);
    if (!val.has_value()) return {};

    const bool zh = should_use_zh_game_text();
    const std::string num = format_fixed_milli(*val);
    if (zh) {
        return std::string("将变量 \xA7Y") + eff->dest_var + "\xA7! 设为 \xA7Y" + num + "\xA7!";
    }
    return std::string("Set variable \xA7Y") + eff->dest_var + "\xA7! to \xA7Y" + num + "\xA7!";
}

inline void destroy_transfer_var(void* compiled) {
    delete static_cast<CompiledTransferVarEffect*>(compiled);
}

inline bool register_transfer_var(EffectEngine& engine, const std::atomic<bool>* module_suspended) {
    EffectSpec spec;
    spec.key = "edg_transfer_var";
    spec.accepts_block = true;
    spec.accepts_plain = false;
    spec.module_suspended = module_suspended;
    spec.compile = &compile_transfer_var;
    spec.execute = &execute_transfer_var;
    spec.describe = &describe_transfer_var;
    spec.destroy = &destroy_transfer_var;
    return engine.register_effect(std::move(spec));
}

}  // namespace edg_script

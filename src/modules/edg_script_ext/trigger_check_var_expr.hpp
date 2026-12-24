#pragma once

// `edg_check_var_expr`: read-only real-time formula comparison trigger built on
// top of core::TriggerEngine + FormulaProgram + FormulaContext.
// Supports both block form (`scopes`, `let`, `expr`, `hidden`, `tooltip`) and
// plain-value shorthand (`edg_check_var_expr = "var:a >= 10"`).

#include "core/trigger_engine.hpp"
#include "formula_expr.hpp"
#include "formula_runtime.hpp"
#include "script_bridge.hpp"
#include "settings.gen.hpp"

#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace edg_script {

struct CompiledCheckVarExprTrigger {
    FormulaContext ctx;
    std::string raw_expr;
    FormulaProgram program;

    bool hidden = false;
    std::string custom_tooltip_key;
    std::string parse_warning;
};

inline void* compile_check_var_expr(const RawBlock& block) {
    auto* trig = new CompiledCheckVarExprTrigger();
    std::string warn;

    if (!block.is_block) {
        trig->raw_expr = std::string(trim_ascii(block.plain_value));
    } else {
        for (const RawSubBlock& sub : block.sub_blocks) {
            const std::string sk = to_lower_ascii(trim_ascii(sub.name));
            if (sk == "scopes") trig->ctx.compile_scopes_subblock(sub, warn);
        }
        for (const RawSubBlock& sub : block.sub_blocks) {
            const std::string sk = to_lower_ascii(trim_ascii(sub.name));
            if (sk == "let" || sk == "locals") trig->ctx.compile_let_subblock(sub, warn);
            else if (sk != "scopes") warn = "unrecognized sub-block '" + sub.name + "'";
        }

        for (const RawMember& m : block.members) {
            const std::string k = to_lower_ascii(trim_ascii(m.name));
            const std::string_view v = trim_ascii(m.value);
            if (k == "expr" || k == "formula" || k == "value") {
                trig->raw_expr.assign(v);
                continue;
            }
            if (k == "hidden") {
                bool flag = false;
                if (parse_bool_yes_no(v, flag)) trig->hidden = flag;
                continue;
            }
            if (k == "tooltip" || k == "custom_tooltip") {
                trig->custom_tooltip_key.assign(v);
                continue;
            }
            warn = "unrecognized member '" + m.name + "'";
        }
    }

    if (trig->raw_expr.empty()) {
        warn = "missing required 'expr' formula";
    } else {
        std::string err;
        if (!compile_formula(trig->raw_expr, trig->ctx.local_slots, trig->program, err)) {
            warn = "expr: " + err;
        }
    }

    if (!warn.empty()) {
        trig->parse_warning = warn;
        try {
            anvil::Host{}.warn("{}: {}", block.key, warn);
        } catch (...) {
        }
    }
    return trig;
}

inline FormulaEvalResult eval_check_var_expr_impl(const CompiledCheckVarExprTrigger& trig,
                                                  void* scope,
                                                  bool compute_compare_parts) {
    if (trig.program.empty() || !scope) {
        FormulaEvalResult r;
        r.ok = false;
        return r;
    }
    const ScopeInfo cur = inspect_scope(scope);
    const FormulaResolver resolver = trig.ctx.make_resolver(scope, cur);
    std::vector<std::int64_t> locals;
    bool div_zero = false;
    trig.ctx.eval_locals(resolver, locals, div_zero);
    FormulaEvalResult res = evaluate_formula(trig.program, resolver, locals, compute_compare_parts);
    if (div_zero) res.div_by_zero = true;
    return res;
}

inline bool evaluate_check_var_expr(void* compiled, void* scope) {
    const auto* trig = static_cast<const CompiledCheckVarExprTrigger*>(compiled);
    if (!trig) return false;
    const FormulaEvalResult res = eval_check_var_expr_impl(*trig, scope, false);
    if (res.div_by_zero && cfg::script_ext_debug_log.get()) {
        static std::atomic<std::uint32_t> budget{32};
        if (budget.load(std::memory_order_relaxed) > 0 && budget.fetch_sub(1, std::memory_order_relaxed) > 0) {
            try {
                anvil::Host{}.warn("edg_check_var_expr: division/modulo by zero encountered (returned 0)");
            } catch (...) {
            }
        }
    }
    return res.ok && res.value_milli != 0;
}

inline std::string describe_check_var_expr(void* compiled, void* scope, bool invert) {
    const auto* trig = static_cast<const CompiledCheckVarExprTrigger*>(compiled);
    if (!trig || trig->hidden) return {};

    if (!trig->custom_tooltip_key.empty()) {
        const std::string loc = localise_key(trig->custom_tooltip_key.c_str());
        if (!loc.empty()) return loc;
        return trig->custom_tooltip_key;
    }

    const FormulaEvalResult res = eval_check_var_expr_impl(*trig, scope, true);
    const bool zh = should_use_zh_game_text();

    if (res.ok && res.has_compare_parts) {
        const std::string lhs_s = format_fixed_milli(res.lhs_milli);
        const std::string rhs_s = format_fixed_milli(res.rhs_milli);
        const std::string_view op_s = compare_op_symbol(trig->program.top_compare, invert);
        if (zh) {
            return std::string("表达式条件：\xA7Y") + lhs_s + "\xA7! " + std::string(op_s) +
                   " \xA7Y" + rhs_s + "\xA7!";
        }
        return std::string("Expression: \xA7Y") + lhs_s + "\xA7! " + std::string(op_s) +
               " \xA7Y" + rhs_s + "\xA7!";
    }

    if (zh) {
        return invert
            ? (std::string("不满足条件：\xA7Y") + trig->raw_expr + "\xA7!")
            : (std::string("满足条件：\xA7Y") + trig->raw_expr + "\xA7!");
    }
    return invert
        ? (std::string("Not: \xA7Y") + trig->raw_expr + "\xA7!")
        : (std::string("Condition: \xA7Y") + trig->raw_expr + "\xA7!");
}

inline void destroy_check_var_expr(void* compiled) {
    delete static_cast<CompiledCheckVarExprTrigger*>(compiled);
}

inline bool register_check_var_expr(TriggerEngine& engine, const std::atomic<bool>* module_suspended) {
    TriggerSpec spec;
    spec.key = "edg_check_var_expr";
    spec.accepts_block = true;
    spec.accepts_plain = true;
    spec.module_suspended = module_suspended;
    spec.compile = &compile_check_var_expr;
    spec.evaluate = &evaluate_check_var_expr;
    spec.describe = &describe_check_var_expr;
    spec.destroy = &destroy_check_var_expr;
    return engine.register_trigger(std::move(spec));
}

}  // namespace edg_script

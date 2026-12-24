#pragma once

// Shared runtime context for formula-based primitives (`edg_eval_var` and
// `edg_check_var_expr`): compiles `scopes = { ... }` aliases and `let = { ... }`
// local variable bindings, and builds runtime `FormulaResolver` callbacks.

#include "core/effect_engine.hpp"
#include "formula_expr.hpp"
#include "script_bridge.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace edg_script {

struct FormulaContext {
    ScopeAliasMap scopes;
    std::unordered_map<std::string, std::uint32_t> local_slots;
    std::vector<FormulaProgram> let_programs;

    void compile_scopes_subblock(const RawSubBlock& sub, std::string& warn) {
        for (const RawMember& m : sub.members) {
            const std::string alias = to_lower_ascii(trim_ascii(m.name));
            if (alias.empty()) continue;
            NativeScopeTarget tgt;
            if (!tgt.init_from_token(m.rhs_token) && !tgt.init_from_text(m.value)) {
                warn = "scopes." + alias + ": failed to parse scope '" + m.value + "'";
                continue;
            }
            scopes[alias] = tgt;
        }
    }

    void compile_let_subblock(const RawSubBlock& sub, std::string& warn) {
        for (const RawMember& m : sub.members) {
            const std::string lname = to_lower_ascii(trim_ascii(m.name));
            if (lname.empty()) continue;
            FormulaProgram prog;
            std::string err;
            if (!compile_formula(m.value, local_slots, prog, err)) {
                warn = "let." + lname + ": " + err;
                continue;
            }
            const std::uint32_t slot = static_cast<std::uint32_t>(let_programs.size());
            local_slots[lname] = slot;
            let_programs.push_back(std::move(prog));
        }
    }

    FormulaResolver make_resolver(const void* current_scope, const ScopeInfo& default_scope) const {
        FormulaResolver r;
        r.read = [this, current_scope, default_scope](const ValueRef& ref) -> std::optional<std::int64_t> {
            if (ref.kind == ValueRefKind::Literal) return ref.literal_milli;
            const ScopeInfo sc = resolve_scope_chain(current_scope, default_scope, ref.scope_prefix, &scopes);
            if (ref.kind == ValueRefKind::Variable) {
                return read_scope_variable(sc, ref.key);
            }
            if (ref.kind == ValueRefKind::Export) {
                return read_scope_export(sc, current_scope, ref.key);
            }
            return std::nullopt;
        };
        r.exists = [this, current_scope, default_scope](const ValueRef& ref) -> bool {
            if (ref.kind == ValueRefKind::Literal) return true;
            const ScopeInfo sc = resolve_scope_chain(current_scope, default_scope, ref.scope_prefix, &scopes);
            if (ref.kind == ValueRefKind::Variable) {
                return read_scope_variable(sc, ref.key).has_value();
            }
            if (ref.kind == ValueRefKind::Export) {
                return read_scope_export(sc, current_scope, ref.key).has_value();
            }
            return false;
        };
        return r;
    }

    void eval_locals(const FormulaResolver& resolver, std::vector<std::int64_t>& out_locals,
                     bool& out_div_zero) const {
        out_locals.clear();
        out_locals.reserve(let_programs.size());
        for (const auto& prog : let_programs) {
            const FormulaEvalResult res = evaluate_formula(prog, resolver, out_locals, false);
            if (res.div_by_zero) out_div_zero = true;
            out_locals.push_back(res.ok ? res.value_milli : 0);
        }
    }
};

inline std::int32_t clamp_to_var_i32(std::int64_t v) noexcept {
    if (v < kFixedMin32) v = kFixedMin32;
    if (v > kFixedMax32) v = kFixedMax32;
    return static_cast<std::int32_t>(v);
}

inline std::optional<std::int64_t> eval_optional_bound(const std::optional<ValueRef>& bound,
                                                       const void* current_scope,
                                                       const ScopeInfo& default_scope,
                                                       const ScopeAliasMap* aliases) {
    if (!bound.has_value()) return std::nullopt;
    const ValueRef& ref = *bound;
    if (ref.kind == ValueRefKind::Literal) return ref.literal_milli;
    const ScopeInfo sc = resolve_scope_chain(current_scope, default_scope, ref.scope_prefix, aliases);
    if (ref.kind == ValueRefKind::Variable) return read_scope_variable(sc, ref.key);
    if (ref.kind == ValueRefKind::Export) return read_scope_export(sc, current_scope, ref.key);
    return std::nullopt;
}

}  // namespace edg_script

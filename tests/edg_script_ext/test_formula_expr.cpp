#include "formula_expr.hpp"

#include <cassert>
#include <iostream>
#include <unordered_map>

using namespace edg_script;

namespace {

int g_passed = 0;

void check_eq(std::int64_t got, std::int64_t expected, const char* label) {
    if (got != expected) {
        std::cerr << "[FAIL] " << label << ": got=" << got << " expected=" << expected << "\n";
        std::abort();
    }
    ++g_passed;
}

void check_true(bool cond, const char* label) {
    if (!cond) {
        std::cerr << "[FAIL] " << label << "\n";
        std::abort();
    }
    ++g_passed;
}

FormulaEvalResult eval_str(std::string_view expr,
                           const FormulaResolver& resolver,
                           const std::unordered_map<std::string, std::uint32_t>& local_map = {},
                           const std::vector<std::int64_t>& locals = {},
                           bool compare_parts = false) {
    FormulaProgram prog;
    std::string err;
    const bool ok = compile_formula(expr, local_map, prog, err);
    if (!ok) {
        std::cerr << "[FAIL] compile '" << expr << "' failed: " << err << "\n";
        std::abort();
    }
    return evaluate_formula(prog, resolver, locals, compare_parts);
}

}  // namespace

int main() {
    std::unordered_map<std::string, std::int64_t> vars = {
        {"a", 12500},                // 12.5
        {"b", 4000},                 // 4.0
        {"zero", 0},                 // 0.0
        {"ROOT.bonus", 3000},        // 3.0
        {"ROOT.overlord.tax", 2500}, // 2.5
        {"event_target:tgt.dev", 40000}, // 40.0
    };
    std::unordered_map<std::string, std::int64_t> exports = {
        {"monthly_income", 20000},          // 20.0
        {"ROOT.modifier:discipline", 1050}, // 1.05
        {"owner.gov_power:mech/bar", 65000}, // 65.0
    };

    FormulaResolver resolver;
    resolver.read = [&](const ValueRef& ref) -> std::optional<std::int64_t> {
        const std::string full = ref.scope_prefix.empty() ? ref.key : (ref.scope_prefix + "." + ref.key);
        if (ref.kind == ValueRefKind::Variable) {
            const auto it = vars.find(full);
            if (it != vars.end()) return it->second;
            return std::nullopt;
        }
        if (ref.kind == ValueRefKind::Export) {
            const auto it = exports.find(full);
            if (it != exports.end()) return it->second;
            return std::nullopt;
        }
        return ref.literal_milli;
    };

    // 1. Basic arithmetic & operator precedence
    check_eq(eval_str("2 + 3 * 4", resolver).value_milli, 14000, "precedence 2+3*4");
    check_eq(eval_str("(2 + 3) * 4", resolver).value_milli, 20000, "parens (2+3)*4");
    check_eq(eval_str("10 - 3 - 2", resolver).value_milli, 5000, "left assoc sub");
    check_eq(eval_str("-5 + 12.5", resolver).value_milli, 7500, "unary minus");
    check_eq(eval_str("15 / 4", resolver).value_milli, 3750, "fixed div 15/4=3.75");
    check_eq(eval_str("5.5 % 2", resolver).value_milli, 1500, "fixed mod 5.5%2=1.5");

    // 2. Variable & export scope chains
    check_eq(eval_str("var:a + var:ROOT.bonus", resolver).value_milli, 15500, "var + scoped var");
    check_eq(eval_str("var:ROOT.overlord.tax * 2", resolver).value_milli, 5000, "chained scope var");
    check_eq(eval_str("var:event_target:tgt.dev / 4", resolver).value_milli, 10000, "event_target scope var");
    check_eq(eval_str("export:monthly_income * export:ROOT.modifier:discipline", resolver).value_milli, 21000, "export modifier");
    check_eq(eval_str("export:owner.gov_power:mech/bar - 5", resolver).value_milli, 60000, "export gov_power with slash");
    check_eq(eval_str("var:missing_var + 7", resolver).value_milli, 7000, "missing var defaults to 0");

    // 3. Built-in functions
    check_eq(eval_str("floor(3.9)", resolver).value_milli, 3000, "floor pos");
    check_eq(eval_str("floor(-1.2)", resolver).value_milli, -2000, "floor neg");
    check_eq(eval_str("ceil(3.1)", resolver).value_milli, 4000, "ceil pos");
    check_eq(eval_str("round(3.5)", resolver).value_milli, 4000, "round half up");
    check_eq(eval_str("trunc(-3.9)", resolver).value_milli, -3000, "trunc neg");
    check_eq(eval_str("abs(-12.5)", resolver).value_milli, 12500, "abs neg");
    check_eq(eval_str("min(10, 3, 7.5)", resolver).value_milli, 3000, "variadic min");
    check_eq(eval_str("max(10, 3, 27.5)", resolver).value_milli, 27500, "variadic max");
    check_eq(eval_str("clamp(150, 0, 100)", resolver).value_milli, 100000, "clamp hi");
    check_eq(eval_str("clamp(-5, 0, 100)", resolver).value_milli, 0, "clamp lo");
    check_eq(eval_str("exists(var:zero)", resolver).value_milli, 1000, "exists(zero) is true");
    check_eq(eval_str("exists(var:no_such)", resolver).value_milli, 0, "exists(missing) is false");
    check_eq(eval_str("default(var:no_such, 42)", resolver).value_milli, 42000, "default missing");
    check_eq(eval_str("default(var:zero, 42)", resolver).value_milli, 0, "default existing zero");

    // 4. Comparisons, logic, short-circuit, ternary, if()
    check_eq(eval_str("var:a > 10 && var:b == 4", resolver).value_milli, 1000, "logical && true");
    check_eq(eval_str("var:a < 10 || var:b == 4", resolver).value_milli, 1000, "logical || true");
    check_eq(eval_str("!(var:a < 10)", resolver).value_milli, 1000, "logical ! true");
    check_eq(eval_str("var:a > 10 ? 100 : 200", resolver).value_milli, 100000, "ternary true");
    check_eq(eval_str("var:a < 10 ? 100 : 200", resolver).value_milli, 200000, "ternary false");
    check_eq(eval_str("if(var:b >= 4, 7, 9)", resolver).value_milli, 7000, "if() true");

    // Short-circuit prevents div-by-zero
    {
        const auto r = eval_str("var:zero != 0 && (10 / var:zero) > 1", resolver);
        check_eq(r.value_milli, 0, "short-circuit && false");
        check_true(!r.div_by_zero, "short-circuit avoided div_by_zero");
    }

    // Direct div-by-zero is safe and flags div_by_zero
    {
        const auto r = eval_str("10 / var:zero", resolver);
        check_eq(r.value_milli, 0, "div by zero returns 0");
        check_true(r.div_by_zero, "div by zero flagged");
    }

    // 5. Local variables (let)
    {
        std::unordered_map<std::string, std::uint32_t> lmap = {{"base", 0}, {"mult", 1}};
        std::vector<std::int64_t> lvals = {15000, 2500}; // 15.0, 2.5
        check_eq(eval_str("base * mult + 1", resolver, lmap, lvals).value_milli, 38500, "locals eval");
    }

    // 6. Top-level comparison metadata for trigger tooltips
    {
        const auto r = eval_str("var:a + 2.5 >= export:monthly_income * 0.5", resolver, {}, {}, true);
        check_eq(r.value_milli, 1000, "top compare true");
        check_true(r.has_compare_parts, "top compare captured parts");
        check_eq(r.lhs_milli, 15000, "top compare lhs");
        check_eq(r.rhs_milli, 10000, "top compare rhs");
    }

    // 7. Compile error handling
    {
        FormulaProgram prog;
        std::string err;
        check_true(!compile_formula("1 + * 2", prog, err), "reject syntax error");
        check_true(!compile_formula("unknown_fn(1)", prog, err), "reject unknown fn");
        check_true(!compile_formula("bare_var + 1", prog, err), "reject bare unknown ident");
        check_true(!compile_formula("(1 + 2", prog, err), "reject unclosed paren");
    }

    std::cout << "test_formula_expr: all " << g_passed << " checks passed!\n";
    return 0;
}

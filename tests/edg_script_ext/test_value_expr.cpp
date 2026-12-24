// Standalone unit tests for edg_script::ValuePipeline (value_expr.hpp).

#include "value_expr.hpp"

#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>

using namespace edg_script;

namespace {

int g_failed = 0;

void check_impl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
        ++g_failed;
    }
}

#define CHECK(x) check_impl((x), #x, __LINE__)

void test_fixed_parsing_and_formatting() {
    std::int64_t v = 0;
    CHECK(parse_fixed_milli("42", v) && v == 42000);
    CHECK(parse_fixed_milli("-3.5", v) && v == -3500);
    CHECK(parse_fixed_milli("+0.125", v) && v == 125);
    CHECK(parse_fixed_milli(".25", v) && v == 250);
    CHECK(parse_fixed_milli("1.2346", v) && v == 1235);
    CHECK(parse_fixed_milli("-1.2346", v) && v == -1235);
    CHECK(!parse_fixed_milli("", v));
    CHECK(!parse_fixed_milli("abc", v));
    CHECK(!parse_fixed_milli("1.2.3", v));

    CHECK(format_fixed_milli(45000, true) == "+45");
    CHECK(format_fixed_milli(-12500, true) == "-12.5");
    CHECK(format_fixed_milli(125, false) == "0.125");
    CHECK(format_fixed_milli(0, true) == "0");
}

void test_mul_div_large_numbers() {
    // 2,000,000.000 * 3,000.000 / 1,000 = 6,000,000,000.000 (exceeds 64-bit before divide if scaled)
    const std::int64_t a = 2000000LL * kFixedScale;
    const std::int64_t b = 3000000LL * kFixedScale;
    const std::int64_t r = mul_div_i64(a, b, kFixedScale);
    CHECK(r == 6000000000000LL * kFixedScale);

    CHECK(mul_div_i64(-15000, 500, kFixedScale) == -7500);
    CHECK(mul_div_i64(10000, -3000, kFixedScale) == -30000);
    CHECK(mul_div_i64(10000, 1000, 0) == 0);
}

void test_pipeline_order_and_final_bounds() {
    std::map<std::string, std::int64_t> vars = {
        {"score", 80000},        // 80
        {"ROOT.bonus", 20000},   // 20
        {"factor", 1500},        // 1.5
        {"cap", 120000},         // 120
    };
    std::map<std::string, std::int64_t> exports = {
        {"legitimacy", 95000},   // 95
        {"FRA.prestige", 50000}, // 50
    };

    ValueResolver resolver;
    resolver.read_var = [&](std::string_view sc, std::string_view key) -> std::optional<std::int64_t> {
        std::string full = sc.empty() ? std::string(key) : (std::string(sc) + "." + std::string(key));
        auto it = vars.find(full);
        return it == vars.end() ? std::nullopt : std::optional<std::int64_t>(it->second);
    };
    resolver.read_export = [&](std::string_view sc, std::string_view key) -> std::optional<std::int64_t> {
        std::string full = sc.empty() ? std::string(key) : (std::string(sc) + "." + std::string(key));
        auto it = exports.find(full);
        return it == exports.end() ? std::nullopt : std::optional<std::int64_t>(it->second);
    };

    // Case 1: var + add(ROOT.bonus) * mult(factor) with min/max declared BEFORE arithmetic
    {
        ValuePipeline p;
        std::string err;
        CHECK(consume_pipeline_member(p, "var", "score", err) && err.empty());
        CHECK(consume_pipeline_member(p, "min", "10", err) && err.empty());
        CHECK(consume_pipeline_member(p, "max", "var:cap", err) && err.empty());
        CHECK(consume_pipeline_member(p, "add", "var:ROOT.bonus", err) && err.empty());
        CHECK(consume_pipeline_member(p, "mult", "var:factor", err) && err.empty());
        // (80 + 20) * 1.5 = 150 -> clamped by final max 120 -> 120
        const EvalResult r = evaluate_pipeline(p, resolver);
        CHECK(r.base_found && !r.div_by_zero && !r.missing_operand);
        CHECK(r.value_milli == 120000);
    }

    // Case 2: export base (legitimacy = 95) + FRA.prestige (50) / 3 -> floor
    {
        ValuePipeline p;
        std::string err;
        CHECK(consume_pipeline_member(p, "export", "legitimacy", err) && err.empty());
        CHECK(consume_pipeline_member(p, "add", "export:FRA.prestige", err) && err.empty());
        CHECK(consume_pipeline_member(p, "div", "3", err) && err.empty());
        CHECK(consume_pipeline_member(p, "round", "floor", err) && err.empty());
        // (95 + 50) / 3 = 48.333 -> floor -> 48
        const EvalResult r = evaluate_pipeline(p, resolver);
        CHECK(r.base_found && !r.div_by_zero);
        CHECK(r.value_milli == 48000);
    }

    // Case 3: missing variable falls back to default, negate + abs + div-by-zero safety
    {
        ValuePipeline p;
        std::string err;
        CHECK(consume_pipeline_member(p, "var", "nonexistent", err) && err.empty());
        CHECK(consume_pipeline_member(p, "default", "25.5", err) && err.empty());
        CHECK(consume_pipeline_member(p, "div", "0", err) && err.empty());
        CHECK(consume_pipeline_member(p, "negate", "yes", err) && err.empty());
        const EvalResult r = evaluate_pipeline(p, resolver);
        CHECK(!r.base_found && r.div_by_zero);
        CHECK(r.value_milli == -25500);
    }

    // Case 4: rounding modes on negative numbers
    CHECK(apply_round_milli(-1200, RoundMode::Floor) == -2000);
    CHECK(apply_round_milli(-1200, RoundMode::Ceil) == -1000);
    CHECK(apply_round_milli(-1200, RoundMode::Trunc) == -1000);
    CHECK(apply_round_milli(-1500, RoundMode::Nearest) == -2000);
    CHECK(apply_round_milli(1500, RoundMode::Nearest) == 2000);
}

}  // namespace

int main() {
    test_fixed_parsing_and_formatting();
    test_mul_div_large_numbers();
    test_pipeline_order_and_final_bounds();
    if (g_failed == 0) {
        std::printf("ALL VALUE_EXPR TESTS PASSED\n");
        return 0;
    }
    std::fprintf(stderr, "%d TEST(S) FAILED\n", g_failed);
    return 1;
}

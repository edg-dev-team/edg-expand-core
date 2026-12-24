#pragma once

// Pure C++20 fixed-point (x1000) value expression pipeline for edg_script_ext.
// Zero EU4/Windows dependencies so it can be unit-tested natively.

#include "core/text_utils.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace edg_script {

using edg::core::format_fixed_milli;
using edg::core::kFixedMax32;
using edg::core::kFixedMin32;
using edg::core::kFixedScale;

inline std::string to_lower_ascii(std::string_view s) {
    return edg::core::ascii_lower(s);
}

inline std::string_view trim_ascii(std::string_view s) noexcept {
    return edg::core::trim_ascii_view(s);
}

inline bool parse_bool_yes_no(std::string_view s, bool& out) noexcept {
    if (const auto parsed = edg::core::parse_bool_literal(s)) {
        out = *parsed;
        return true;
    }
    return false;
}

inline bool parse_fixed_milli(std::string_view raw, std::int64_t& out) noexcept {
    if (const auto parsed = edg::core::parse_fixed_milli(raw, true)) {
        out = *parsed;
        return true;
    }
    return false;
}

// Exact portable 64x64->128 signed multiply-divide: (a * b) / denom, truncating toward zero.
// Deterministic across all x64 CPUs with saturation to int64 limits on overflow.
inline std::int64_t mul_div_i64(std::int64_t a, std::int64_t b, std::int64_t denom) noexcept {
    if (denom == 0 || a == 0 || b == 0) return 0;

    bool neg = false;
    auto abs_u64 = [&](std::int64_t v) -> std::uint64_t {
        if (v < 0) {
            neg = !neg;
            return static_cast<std::uint64_t>(-(v + 1)) + 1ULL;
        }
        return static_cast<std::uint64_t>(v);
    };

    const std::uint64_t ua = abs_u64(a);
    const std::uint64_t ub = abs_u64(b);
    const std::uint64_t ud = abs_u64(denom);

    // Fast path when ua * ub fits in uint64_t
    if (ua <= std::numeric_limits<std::uint64_t>::max() / ub) {
        const std::uint64_t q = (ua * ub) / ud;
        constexpr std::uint64_t kMaxPos = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
        if (q >= kMaxPos) {
            return neg ? std::numeric_limits<std::int64_t>::min() : std::numeric_limits<std::int64_t>::max();
        }
        return neg ? -static_cast<std::int64_t>(q) : static_cast<std::int64_t>(q);
    }

    // 128-bit product via 32-bit limbs: ua = a1*2^32 + a0, ub = b1*2^32 + b0
    const std::uint64_t a0 = ua & 0xFFFFFFFFULL;
    const std::uint64_t a1 = ua >> 32;
    const std::uint64_t b0 = ub & 0xFFFFFFFFULL;
    const std::uint64_t b1 = ub >> 32;

    const std::uint64_t p00 = a0 * b0;
    const std::uint64_t p01 = a0 * b1;
    const std::uint64_t p10 = a1 * b0;
    const std::uint64_t p11 = a1 * b1;

    const std::uint64_t mid = (p00 >> 32) + (p01 & 0xFFFFFFFFULL) + (p10 & 0xFFFFFFFFULL);
    const std::uint64_t lo = (p00 & 0xFFFFFFFFULL) | (mid << 32);
    const std::uint64_t hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);

    if (hi >= ud) {
        return neg ? std::numeric_limits<std::int64_t>::min() : std::numeric_limits<std::int64_t>::max();
    }

    // Binary long division of (hi:lo) by ud (64 iterations, branchless-safe)
    std::uint64_t rem = hi;
    std::uint64_t q = 0;
    for (int bit = 63; bit >= 0; --bit) {
        const std::uint64_t top = rem >> 63;
        rem = (rem << 1) | ((lo >> bit) & 1ULL);
        if (top || rem >= ud) {
            rem -= ud;
            q |= (1ULL << bit);
        }
    }

    constexpr std::uint64_t kMaxPos = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    if (q >= kMaxPos) {
        return neg ? std::numeric_limits<std::int64_t>::min() : std::numeric_limits<std::int64_t>::max();
    }
    return neg ? -static_cast<std::int64_t>(q) : static_cast<std::int64_t>(q);
}

inline std::int64_t sat_add_i64(std::int64_t a, std::int64_t b) noexcept {
    if (b > 0 && a > std::numeric_limits<std::int64_t>::max() - b) return std::numeric_limits<std::int64_t>::max();
    if (b < 0 && a < std::numeric_limits<std::int64_t>::min() - b) return std::numeric_limits<std::int64_t>::min();
    return a + b;
}

inline std::int64_t sat_sub_i64(std::int64_t a, std::int64_t b) noexcept {
    if (b < 0 && a > std::numeric_limits<std::int64_t>::max() + b) return std::numeric_limits<std::int64_t>::max();
    if (b > 0 && a < std::numeric_limits<std::int64_t>::min() + b) return std::numeric_limits<std::int64_t>::min();
    return a - b;
}

enum class ValueRefKind : std::uint8_t {
    Literal = 0,
    Variable = 1,
    Export = 2,
};

struct ValueRef {
    ValueRefKind kind = ValueRefKind::Literal;
    std::int64_t literal_milli = 0;
    std::string scope_prefix;  // optional inline scope e.g. "ROOT" in "var:ROOT.my_var"
    std::string key;           // variable name or export key (may include "modifier:xxx" / "gov_power:xxx")
};

// Splits optional "<scope>.<key>" prefix unless key itself is a decimal/modifier without scope.
inline void split_optional_scope(std::string_view expr, std::string& out_scope, std::string& out_key) {
    out_scope.clear();
    const std::size_t dot = expr.find('.');
    const std::size_t colon = expr.find(':');
    // Only treat '.' as scope separator if it comes before any ':' (or no ':' exists)
    // and the left side is a non-empty identifier/tag (not a number).
    if (dot != std::string_view::npos && dot > 0 && (colon == std::string_view::npos || dot < colon)) {
        const std::string_view left = expr.substr(0, dot);
        const std::string_view right = expr.substr(dot + 1);
        if (!right.empty()) {
            out_scope.assign(left);
            out_key.assign(right);
            return;
        }
    }
    out_key.assign(expr);
}

// Parses a unified value operand:
//   - "var:<name>" or "var:<SCOPE>.<name>" -> Variable
//   - "export:<key>" or "export:<SCOPE>.<key>" -> Export
//   - numeric literal ("10", "-2.5") -> Literal
//   - bare non-numeric identifier when fallback_kind != Literal -> fallback_kind
inline bool parse_value_ref(std::string_view raw, ValueRef& out,
                            ValueRefKind bare_fallback = ValueRefKind::Literal) {
    const std::string_view s = trim_ascii(raw);
    if (s.empty()) return false;

    out = ValueRef{};
    const std::string low = to_lower_ascii(s);

    if (low.starts_with("var:")) {
        const std::string_view rest = trim_ascii(s.substr(4));
        if (rest.empty()) return false;
        out.kind = ValueRefKind::Variable;
        split_optional_scope(rest, out.scope_prefix, out.key);
        return !out.key.empty();
    }
    if (low.starts_with("export:")) {
        const std::string_view rest = trim_ascii(s.substr(7));
        if (rest.empty()) return false;
        out.kind = ValueRefKind::Export;
        split_optional_scope(rest, out.scope_prefix, out.key);
        return !out.key.empty();
    }

    std::int64_t num = 0;
    if (parse_fixed_milli(s, num)) {
        out.kind = ValueRefKind::Literal;
        out.literal_milli = num;
        return true;
    }

    if (bare_fallback != ValueRefKind::Literal) {
        out.kind = bare_fallback;
        split_optional_scope(s, out.scope_prefix, out.key);
        return !out.key.empty();
    }
    return false;
}

enum class RoundMode : std::uint8_t {
    None = 0,
    Floor = 1,
    Ceil = 2,
    Nearest = 3,
    Trunc = 4,
};

inline bool parse_round_mode(std::string_view raw, RoundMode& out) noexcept {
    const std::string low = to_lower_ascii(trim_ascii(raw));
    if (low == "none" || low == "no" || low == "false") {
        out = RoundMode::None;
        return true;
    }
    if (low == "floor" || low == "down") {
        out = RoundMode::Floor;
        return true;
    }
    if (low == "ceil" || low == "ceiling" || low == "up") {
        out = RoundMode::Ceil;
        return true;
    }
    if (low == "round" || low == "nearest" || low == "yes" || low == "true") {
        out = RoundMode::Nearest;
        return true;
    }
    if (low == "trunc" || low == "truncate" || low == "int") {
        out = RoundMode::Trunc;
        return true;
    }
    return false;
}

inline std::int64_t apply_round_milli(std::int64_t v, RoundMode mode) noexcept {
    switch (mode) {
    case RoundMode::None:
        return v;
    case RoundMode::Trunc:
        return (v / kFixedScale) * kFixedScale;
    case RoundMode::Floor: {
        const std::int64_t q = v / kFixedScale;
        const std::int64_t r = v % kFixedScale;
        return (r < 0 ? q - 1 : q) * kFixedScale;
    }
    case RoundMode::Ceil: {
        const std::int64_t q = v / kFixedScale;
        const std::int64_t r = v % kFixedScale;
        return (r > 0 ? q + 1 : q) * kFixedScale;
    }
    case RoundMode::Nearest: {
        const std::int64_t q = v / kFixedScale;
        const std::int64_t r = v % kFixedScale;
        if (r >= 500) return (q + 1) * kFixedScale;
        if (r <= -500) return (q - 1) * kFixedScale;
        return q * kFixedScale;
    }
    }
    return v;
}

enum class OpKind : std::uint8_t {
    Add,
    Sub,
    Mult,
    Div,
    ClampMin,
    ClampMax,
    Abs,
    Negate,
    Round,
};

struct PipelineStep {
    OpKind op = OpKind::Add;
    ValueRef operand;
    RoundMode round_mode = RoundMode::None;
};

struct ValuePipeline {
    bool has_base = false;
    ValueRef base;
    std::int64_t default_milli = 0;

    std::vector<PipelineStep> steps;

    // Final bounds applied at the end of the pipeline so `min`/`max` work
    // intuitively regardless of where they are written in the block.
    bool has_final_min = false;
    ValueRef final_min;
    bool has_final_max = false;
    ValueRef final_max;
};

struct ValueResolver {
    // Returns std::nullopt if the variable/export could not be resolved.
    std::function<std::optional<std::int64_t>(std::string_view scope_prefix, std::string_view var_name)> read_var;
    std::function<std::optional<std::int64_t>(std::string_view scope_prefix, std::string_view export_key)> read_export;
};

struct EvalResult {
    std::int64_t value_milli = 0;
    bool base_found = true;
    bool div_by_zero = false;
    bool missing_operand = false;
};

inline std::optional<std::int64_t> resolve_ref(const ValueRef& ref, const ValueResolver& resolver) {
    switch (ref.kind) {
    case ValueRefKind::Literal:
        return ref.literal_milli;
    case ValueRefKind::Variable:
        return resolver.read_var ? resolver.read_var(ref.scope_prefix, ref.key) : std::nullopt;
    case ValueRefKind::Export:
        return resolver.read_export ? resolver.read_export(ref.scope_prefix, ref.key) : std::nullopt;
    }
    return std::nullopt;
}

inline EvalResult evaluate_pipeline(const ValuePipeline& pipe, const ValueResolver& resolver) {
    EvalResult res;
    std::int64_t acc = pipe.default_milli;

    if (pipe.has_base) {
        if (const auto base_v = resolve_ref(pipe.base, resolver)) {
            acc = *base_v;
        } else {
            res.base_found = false;
            acc = pipe.default_milli;
        }
    }

    auto read_op = [&](const ValueRef& ref, std::int64_t fallback) -> std::int64_t {
        if (const auto v = resolve_ref(ref, resolver)) return *v;
        res.missing_operand = true;
        return fallback;
    };

    for (const PipelineStep& step : pipe.steps) {
        switch (step.op) {
        case OpKind::Add:
            acc = sat_add_i64(acc, read_op(step.operand, 0));
            break;
        case OpKind::Sub:
            acc = sat_sub_i64(acc, read_op(step.operand, 0));
            break;
        case OpKind::Mult:
            acc = mul_div_i64(acc, read_op(step.operand, 0), kFixedScale);
            break;
        case OpKind::Div: {
            const std::int64_t d = read_op(step.operand, 0);
            if (d == 0) {
                res.div_by_zero = true;
            } else {
                acc = mul_div_i64(acc, kFixedScale, d);
            }
            break;
        }
        case OpKind::ClampMin:
            if (const auto v = resolve_ref(step.operand, resolver)) {
                acc = std::max(acc, *v);
            } else {
                res.missing_operand = true;
            }
            break;
        case OpKind::ClampMax:
            if (const auto v = resolve_ref(step.operand, resolver)) {
                acc = std::min(acc, *v);
            } else {
                res.missing_operand = true;
            }
            break;
        case OpKind::Abs:
            if (acc == std::numeric_limits<std::int64_t>::min()) {
                acc = std::numeric_limits<std::int64_t>::max();
            } else if (acc < 0) {
                acc = -acc;
            }
            break;
        case OpKind::Negate:
            if (acc == std::numeric_limits<std::int64_t>::min()) {
                acc = std::numeric_limits<std::int64_t>::max();
            } else {
                acc = -acc;
            }
            break;
        case OpKind::Round:
            acc = apply_round_milli(acc, step.round_mode);
            break;
        }
    }

    if (pipe.has_final_min) {
        if (const auto v = resolve_ref(pipe.final_min, resolver)) {
            acc = std::max(acc, *v);
        } else {
            res.missing_operand = true;
        }
    }
    if (pipe.has_final_max) {
        if (const auto v = resolve_ref(pipe.final_max, resolver)) {
            acc = std::min(acc, *v);
        } else {
            res.missing_operand = true;
        }
    }

    res.value_milli = acc;
    return res;
}

// Consumes one member of a value-pipeline block. Returns true if recognized.
inline bool consume_pipeline_member(ValuePipeline& pipe, std::string_view raw_key, std::string_view raw_val,
                                    std::string& out_error) {
    const std::string k = to_lower_ascii(trim_ascii(raw_key));
    const std::string_view v = trim_ascii(raw_val);

    auto need_ref = [&](ValueRef& dst, ValueRefKind fallback) -> bool {
        if (!parse_value_ref(v, dst, fallback)) {
            out_error = "invalid value '" + std::string(v) + "' for '" + k + "'";
            return false;
        }
        return true;
    };

    if (k == "var" || k == "which") {
        ValueRef ref;
        if (!need_ref(ref, ValueRefKind::Variable)) return true;
        pipe.has_base = true;
        pipe.base = std::move(ref);
        return true;
    }
    if (k == "export" || k == "export_value") {
        ValueRef ref;
        if (!need_ref(ref, ValueRefKind::Export)) return true;
        pipe.has_base = true;
        pipe.base = std::move(ref);
        return true;
    }
    if (k == "base" || k == "value") {
        ValueRef ref;
        if (!need_ref(ref, ValueRefKind::Variable)) return true;
        pipe.has_base = true;
        pipe.base = std::move(ref);
        return true;
    }
    if (k == "default") {
        std::int64_t def = 0;
        if (!parse_fixed_milli(v, def)) {
            out_error = "invalid numeric default '" + std::string(v) + "'";
            return true;
        }
        pipe.default_milli = def;
        return true;
    }

    auto push_op = [&](OpKind op, ValueRefKind fallback) {
        ValueRef ref;
        if (!need_ref(ref, fallback)) return;
        pipe.steps.push_back(PipelineStep{op, std::move(ref), RoundMode::None});
    };

    if (k == "add") { push_op(OpKind::Add, ValueRefKind::Variable); return true; }
    if (k == "add_var") { push_op(OpKind::Add, ValueRefKind::Variable); return true; }
    if (k == "add_export") { push_op(OpKind::Add, ValueRefKind::Export); return true; }

    if (k == "sub" || k == "subtract") { push_op(OpKind::Sub, ValueRefKind::Variable); return true; }
    if (k == "sub_var" || k == "subtract_var") { push_op(OpKind::Sub, ValueRefKind::Variable); return true; }
    if (k == "sub_export" || k == "subtract_export") { push_op(OpKind::Sub, ValueRefKind::Export); return true; }

    if (k == "mult" || k == "multiply") { push_op(OpKind::Mult, ValueRefKind::Variable); return true; }
    if (k == "mult_var" || k == "multiply_var") { push_op(OpKind::Mult, ValueRefKind::Variable); return true; }
    if (k == "mult_export" || k == "multiply_export") { push_op(OpKind::Mult, ValueRefKind::Export); return true; }

    if (k == "div" || k == "divide") { push_op(OpKind::Div, ValueRefKind::Variable); return true; }
    if (k == "div_var" || k == "divide_var") { push_op(OpKind::Div, ValueRefKind::Variable); return true; }
    if (k == "div_export" || k == "divide_export") { push_op(OpKind::Div, ValueRefKind::Export); return true; }

    if (k == "clamp_min") { push_op(OpKind::ClampMin, ValueRefKind::Variable); return true; }
    if (k == "clamp_max") { push_op(OpKind::ClampMax, ValueRefKind::Variable); return true; }

    if (k == "min" || k == "min_var" || k == "min_export") {
        ValueRef ref;
        const ValueRefKind fb = (k == "min_export") ? ValueRefKind::Export : ValueRefKind::Variable;
        if (!need_ref(ref, fb)) return true;
        pipe.has_final_min = true;
        pipe.final_min = std::move(ref);
        return true;
    }
    if (k == "max" || k == "max_var" || k == "max_export") {
        ValueRef ref;
        const ValueRefKind fb = (k == "max_export") ? ValueRefKind::Export : ValueRefKind::Variable;
        if (!need_ref(ref, fb)) return true;
        pipe.has_final_max = true;
        pipe.final_max = std::move(ref);
        return true;
    }

    if (k == "abs") {
        bool flag = false;
        if (!parse_bool_yes_no(v, flag)) {
            out_error = "invalid boolean '" + std::string(v) + "' for 'abs'";
            return true;
        }
        if (flag) pipe.steps.push_back(PipelineStep{OpKind::Abs, {}, RoundMode::None});
        return true;
    }
    if (k == "negate" || k == "neg") {
        bool flag = false;
        if (!parse_bool_yes_no(v, flag)) {
            out_error = "invalid boolean '" + std::string(v) + "' for '" + k + "'";
            return true;
        }
        if (flag) pipe.steps.push_back(PipelineStep{OpKind::Negate, {}, RoundMode::None});
        return true;
    }
    if (k == "round") {
        RoundMode rm = RoundMode::None;
        if (!parse_round_mode(v, rm)) {
            out_error = "invalid round mode '" + std::string(v) + "'";
            return true;
        }
        if (rm != RoundMode::None) {
            pipe.steps.push_back(PipelineStep{OpKind::Round, {}, rm});
        }
        return true;
    }

    return false;
}

}  // namespace edg_script

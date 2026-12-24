#pragma once

// Pure C++20 deterministic diplomatic upkeep & monthly monarch power rule math.
// Zero Windows/EU4 dependencies so it can be unit-tested standalone with MSVC /W4 /WX.

#include "core/text_utils.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace edg_power {

enum class FloorMode : std::uint8_t {
    RelationsOnly = 0,  // Trim only excess diplomatic relations penalty to uphold floor
    TotalNet = 1,       // Trim total monthly DIP expenses (including policies/annex/naval leaders) to uphold floor
};

// Bitmask stored in __edg_pr_dip_flags (multiplied by 1000 in EU4 CVariables)
inline constexpr std::uint32_t kFlagActive = 1u << 0;
inline constexpr std::uint32_t kFlagHasMultiplier = 1u << 1;
inline constexpr std::uint32_t kFlagHasMaxPenalty = 1u << 2;
inline constexpr std::uint32_t kFlagHasMinMonthlyDip = 1u << 3;
inline constexpr std::uint32_t kFlagFloorTotalNet = 1u << 4;
inline constexpr std::uint32_t kFlagHasTooltipHash = 1u << 5;

struct DipUpkeepRule {
    bool active = false;
    bool has_multiplier = false;
    std::int32_t multiplier_milli = 1000;  // x1000 fixed-point (0 = exempt, 500 = 0.5x, 1000 = 1.0x)
    bool has_max_penalty = false;
    std::int32_t max_penalty = -1;         // >= 0 when active
    bool has_min_monthly_dip = false;
    std::int32_t min_monthly_dip = 0;      // minimum net monthly DIP gain floor
    FloorMode floor_mode = FloorMode::RelationsOnly;
    std::uint32_t tooltip_key_hash = 0;    // 29-bit FNV-1a hash (0 = use built-in default loc key)

    [[nodiscard]] std::uint32_t pack_flags() const noexcept {
        if (!active) return 0;
        std::uint32_t f = kFlagActive;
        if (has_multiplier) f |= kFlagHasMultiplier;
        if (has_max_penalty && max_penalty >= 0) f |= kFlagHasMaxPenalty;
        if (has_min_monthly_dip) f |= kFlagHasMinMonthlyDip;
        if (floor_mode == FloorMode::TotalNet) f |= kFlagFloorTotalNet;
        if (tooltip_key_hash != 0) f |= kFlagHasTooltipHash;
        return f;
    }

    static DipUpkeepRule unpack(std::uint32_t flags, std::int32_t mult_milli, std::int32_t max_pen_int,
                                std::int32_t min_dip_int, std::uint32_t tt_hash) noexcept {
        DipUpkeepRule r{};
        if ((flags & kFlagActive) == 0) return r;
        r.active = true;
        if ((flags & kFlagHasMultiplier) != 0) {
            r.has_multiplier = true;
            r.multiplier_milli = mult_milli < 0 ? 0 : mult_milli;
        }
        if ((flags & kFlagHasMaxPenalty) != 0 && max_pen_int >= 0) {
            r.has_max_penalty = true;
            r.max_penalty = max_pen_int;
        }
        if ((flags & kFlagHasMinMonthlyDip) != 0) {
            r.has_min_monthly_dip = true;
            r.min_monthly_dip = min_dip_int;
        }
        r.floor_mode = ((flags & kFlagFloorTotalNet) != 0) ? FloorMode::TotalNet : FloorMode::RelationsOnly;
        if ((flags & kFlagHasTooltipHash) != 0 && tt_hash != 0) {
            r.tooltip_key_hash = tt_hash;
        }
        return r;
    }

    [[nodiscard]] bool is_exempt() const noexcept {
        return active && has_multiplier && multiplier_milli == 0;
    }
};

// Patch payload compiled from `edg_set_dip_upkeep_rule = { ... }`.
struct DipUpkeepRulePatch {
    bool clear = false;
    bool reset = false;
    std::optional<std::int32_t> multiplier_milli;
    std::optional<std::int32_t> max_penalty;       // negative disables max_penalty
    std::optional<std::int32_t> min_monthly_dip;   // <= -999 disables min_monthly_dip
    std::optional<FloorMode> floor_mode;
    std::optional<std::uint32_t> tooltip_key_hash; // 0 clears custom tooltip key
    std::string tooltip_key_text;                  // original key text for registration/describe
};

struct DipUpkeepEval {
    std::int32_t raw_rel_penalty = 0;
    std::int32_t effective_rel_penalty = 0;
    std::int32_t other_expenses = 0;
    std::int32_t final_total_expenses = 0;
    std::int32_t relief = 0;  // orig_total_expenses - final_total_expenses (>0 saves DIP, <0 costs extra DIP)
};

// Stable 29-bit FNV-1a hash in [1, 536870911].
// Fits losslessly as a raw int32 fixed-point millivalue (0.001..536870.911) in EU4 savegames.
[[nodiscard]] inline std::uint32_t hash_tooltip_key(std::string_view key) noexcept {
    if (key.empty()) return 0;
    std::uint32_t h = 2166136261u;
    for (unsigned char c : key) {
        h ^= static_cast<std::uint32_t>(c);
        h *= 16777619u;
    }
    h &= 0x1FFFFFFFu;
    if (h == 0) h = 1;
    return h;
}

[[nodiscard]] inline std::string trim_ascii(std::string_view s) {
    return edg::core::trim_ascii_copy(s);
}

[[nodiscard]] inline std::string to_lower_ascii(std::string_view s) {
    return edg::core::ascii_lower(s);
}

[[nodiscard]] inline std::optional<bool> parse_bool_literal(std::string_view raw) noexcept {
    return edg::core::parse_bool_literal(raw);
}

// Parses a decimal literal into exact fixed-point thousandths (e.g. "0.5" -> 500, "-3" -> -3000).
[[nodiscard]] inline std::optional<std::int64_t> parse_fixed_milli(std::string_view raw) noexcept {
    const auto parsed = edg::core::parse_fixed_milli(raw, false);
    if (!parsed.has_value()) return std::nullopt;
    if (*parsed < -1000000999LL || *parsed > 1000000999LL) return std::nullopt;
    return parsed;
}

[[nodiscard]] inline std::optional<std::int32_t> parse_int_literal(std::string_view raw) noexcept {
    const auto fp = parse_fixed_milli(raw);
    if (!fp.has_value()) return std::nullopt;
    return static_cast<std::int32_t>(*fp / 1000LL);
}

[[nodiscard]] inline DipUpkeepRule apply_rule_patch(const DipUpkeepRule& current,
                                                    const DipUpkeepRulePatch& patch) noexcept {
    if (patch.clear) {
        return DipUpkeepRule{};
    }

    DipUpkeepRule next = patch.reset ? DipUpkeepRule{} : current;
    next.active = true;

    if (patch.multiplier_milli.has_value()) {
        const std::int32_t m = *patch.multiplier_milli < 0 ? 0 : *patch.multiplier_milli;
        if (m == 1000) {
            next.has_multiplier = false;
            next.multiplier_milli = 1000;
        } else {
            next.has_multiplier = true;
            next.multiplier_milli = m;
        }
    }

    if (patch.max_penalty.has_value()) {
        if (*patch.max_penalty < 0) {
            next.has_max_penalty = false;
            next.max_penalty = -1;
        } else {
            next.has_max_penalty = true;
            next.max_penalty = *patch.max_penalty;
        }
    }

    if (patch.min_monthly_dip.has_value()) {
        if (*patch.min_monthly_dip <= -999) {
            next.has_min_monthly_dip = false;
            next.min_monthly_dip = 0;
        } else {
            next.has_min_monthly_dip = true;
            next.min_monthly_dip = *patch.min_monthly_dip;
        }
    }

    if (patch.floor_mode.has_value()) {
        next.floor_mode = *patch.floor_mode;
    }

    if (patch.tooltip_key_hash.has_value()) {
        next.tooltip_key_hash = *patch.tooltip_key_hash;
    }

    // If every modifier has been turned back to vanilla defaults, deactivate cleanly.
    if (!next.has_multiplier && !next.has_max_penalty && !next.has_min_monthly_dip) {
        return DipUpkeepRule{};
    }
    return next;
}

[[nodiscard]] inline DipUpkeepEval evaluate_dip_upkeep_rule(const DipUpkeepRule& rule,
                                                            std::int32_t raw_rel_penalty,
                                                            std::int32_t orig_total_expenses,
                                                            std::int32_t gross_income) noexcept {
    DipUpkeepEval out{};
    out.raw_rel_penalty = raw_rel_penalty > 0 ? raw_rel_penalty : 0;
    out.other_expenses = orig_total_expenses - out.raw_rel_penalty;
    if (out.other_expenses < 0) out.other_expenses = 0;
    out.effective_rel_penalty = out.raw_rel_penalty;
    out.final_total_expenses = orig_total_expenses;
    out.relief = 0;

    if (!rule.active) return out;

    // 1. Scaling (floor division toward zero for non-negative raw_rel_penalty)
    std::int64_t scaled = out.raw_rel_penalty;
    if (rule.has_multiplier) {
        const std::int64_t mult = rule.multiplier_milli < 0 ? 0 : rule.multiplier_milli;
        scaled = (scaled * mult) / 1000LL;
    }

    // 2. Absolute penalty cap
    if (rule.has_max_penalty && rule.max_penalty >= 0) {
        if (scaled > rule.max_penalty) scaled = rule.max_penalty;
    }

    std::int32_t eff_rel = static_cast<std::int32_t>(std::clamp<std::int64_t>(scaled, 0, 1000000LL));
    std::int32_t final_exp = out.other_expenses + eff_rel;

    // 3. Minimum monthly DIP gain floor
    if (rule.has_min_monthly_dip) {
        if (rule.floor_mode == FloorMode::RelationsOnly) {
            // Trim only excess-relations penalty so that excess relations alone cannot
            // drag net monthly DIP below min_monthly_dip. Does not subsidize annexation/policies.
            const std::int32_t budget =
                std::max<std::int32_t>(0, (gross_income - out.other_expenses) - rule.min_monthly_dip);
            if (eff_rel > budget) eff_rel = budget;
            final_exp = out.other_expenses + eff_rel;
        } else {
            // TotalNet: cap total monthly DIP expenses (staying >= 0) so net monthly DIP
            // stays at or above min_monthly_dip whenever gross_income permits.
            const std::int32_t total_budget =
                std::max<std::int32_t>(0, gross_income - rule.min_monthly_dip);
            if (final_exp > total_budget) {
                final_exp = total_budget;
                const std::int32_t rel_cap =
                    std::max<std::int32_t>(0, final_exp - out.other_expenses);
                if (eff_rel > rel_cap) eff_rel = rel_cap;
            }
        }
    }

    out.effective_rel_penalty = eff_rel;
    out.final_total_expenses = final_exp;
    out.relief = orig_total_expenses - final_exp;
    return out;
}

}  // namespace edg_power

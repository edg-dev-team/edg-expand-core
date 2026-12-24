#pragma once

// Persistent per-country storage for DipUpkeepRule backed by EU4 native country
// variables (CCountry + 0x330) plus a parse-time tooltip-key registry.
//
// Benefits:
//   - Zero custom savegame serialization (automatically saved/loaded by EU4)
//   - Automatically preserved across change_tag (same CCountry instance)
//   - Automatically covered by EU4 multiplayer gamestate checksum (OOS-safe)
//   - Fast-path skip (~1 short scan) for countries without any active rule

#include "core/game_bridge.hpp"
#include "power_rule_math.hpp"

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace edg_power {

using namespace edg::core;

inline constexpr std::string_view kVarDipFlags = "__edg_pr_dip_flags";
inline constexpr std::string_view kVarDipMult = "__edg_pr_dip_mult";
inline constexpr std::string_view kVarDipMax = "__edg_pr_dip_max";
inline constexpr std::string_view kVarDipFloor = "__edg_pr_dip_floor";
inline constexpr std::string_view kVarDipTooltip = "__edg_pr_dip_tt";

class TooltipKeyRegistry {
public:
    static TooltipKeyRegistry& instance() noexcept {
        static TooltipKeyRegistry reg;
        return reg;
    }

    std::uint32_t register_key(std::string_view key) {
        if (key.empty()) return 0;
        const std::uint32_t h = hash_tooltip_key(key);
        std::lock_guard lock(mu_);
        keys_[h] = std::string(key);
        return h;
    }

    std::optional<std::string> lookup(std::uint32_t h) const {
        if (h == 0) return std::nullopt;
        std::lock_guard lock(mu_);
        const auto it = keys_.find(h);
        if (it == keys_.end()) return std::nullopt;
        return it->second;
    }

private:
    mutable std::mutex mu_;
    std::unordered_map<std::uint32_t, std::string> keys_;
};

// Fast-path read: returns std::nullopt immediately if __edg_pr_dip_flags is absent or inactive.
inline std::optional<DipUpkeepRule> read_dip_upkeep_rule(const void* country) noexcept {
    if (country == nullptr) return std::nullopt;
    const std::uintptr_t c = reinterpret_cast<std::uintptr_t>(country);

    const auto flags_raw = read_country_var_raw(c, kVarDipFlags);
    if (!flags_raw.has_value() || *flags_raw <= 0) return std::nullopt;

    const std::uint32_t flags = static_cast<std::uint32_t>(*flags_raw / 1000);
    if ((flags & kFlagActive) == 0) return std::nullopt;

    std::int32_t mult_milli = 1000;
    if ((flags & kFlagHasMultiplier) != 0) {
        if (const auto v = read_country_var_raw(c, kVarDipMult)) {
            mult_milli = *v;
        }
    }

    std::int32_t max_pen = -1;
    if ((flags & kFlagHasMaxPenalty) != 0) {
        if (const auto v = read_country_var_raw(c, kVarDipMax)) {
            max_pen = *v / 1000;
        }
    }

    std::int32_t min_dip = 0;
    if ((flags & kFlagHasMinMonthlyDip) != 0) {
        if (const auto v = read_country_var_raw(c, kVarDipFloor)) {
            min_dip = *v / 1000;
        }
    }

    std::uint32_t tt_hash = 0;
    if ((flags & kFlagHasTooltipHash) != 0) {
        if (const auto v = read_country_var_raw(c, kVarDipTooltip); v && *v > 0) {
            tt_hash = static_cast<std::uint32_t>(*v);
        }
    }

    return DipUpkeepRule::unpack(flags, mult_milli, max_pen, min_dip, tt_hash);
}

inline bool write_dip_upkeep_rule(std::uintptr_t country, const DipUpkeepRule& rule) {
    if (country < 0x10000) return false;
    const std::uint32_t flags = rule.pack_flags();
    bool ok = write_country_var_raw(country, kVarDipFlags, static_cast<std::int32_t>(flags) * 1000);

    if (flags == 0) {
        // Clear auxiliary variables only if they already exist (keeps save files tidy).
        if (read_country_var_raw(country, kVarDipMult).has_value()) {
            write_country_var_raw(country, kVarDipMult, 1000);
        }
        if (read_country_var_raw(country, kVarDipMax).has_value()) {
            write_country_var_raw(country, kVarDipMax, -1000);
        }
        if (read_country_var_raw(country, kVarDipFloor).has_value()) {
            write_country_var_raw(country, kVarDipFloor, 0);
        }
        if (read_country_var_raw(country, kVarDipTooltip).has_value()) {
            write_country_var_raw(country, kVarDipTooltip, 0);
        }
        return ok;
    }

    if ((flags & kFlagHasMultiplier) != 0) {
        ok = write_country_var_raw(country, kVarDipMult, rule.multiplier_milli) && ok;
    }
    if ((flags & kFlagHasMaxPenalty) != 0) {
        ok = write_country_var_raw(country, kVarDipMax, rule.max_penalty * 1000) && ok;
    }
    if ((flags & kFlagHasMinMonthlyDip) != 0) {
        ok = write_country_var_raw(country, kVarDipFloor, rule.min_monthly_dip * 1000) && ok;
    }
    if ((flags & kFlagHasTooltipHash) != 0) {
        ok = write_country_var_raw(country, kVarDipTooltip, static_cast<std::int32_t>(rule.tooltip_key_hash)) && ok;
    } else if (read_country_var_raw(country, kVarDipTooltip).has_value()) {
        write_country_var_raw(country, kVarDipTooltip, 0);
    }
    return ok;
}

}  // namespace edg_power

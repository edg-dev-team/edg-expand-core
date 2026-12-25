#pragma once

// Pure C++20 deterministic logic for P1~P5 script primitives (zero Anvil / Windows
// dependencies so standalone unit tests compile directly under `cl /std:c++20 /W4`).

#include "core/text_utils.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace edg_script {

// --- P2: Dynamic '#' Pattern Interpolation & Tier / Binary Decomposition ---

inline bool format_indexed_pattern(std::string_view pattern, std::int64_t index, std::string& out) {
    out.clear();
    const std::string_view trimmed = edg::core::trim_ascii_view(pattern);
    if (trimmed.empty() || trimmed.size() > 240) return false;

    const std::string idx_str = std::to_string(index);
    bool replaced = false;
    out.reserve(trimmed.size() + idx_str.size() + 4);
    for (char ch : trimmed) {
        if (ch == '#') {
            out.append(idx_str);
            replaced = true;
        } else {
            out.push_back(ch);
        }
    }
    if (!replaced) {
        if (out.back() != '_') out.push_back('_');
        out.append(idx_str);
    }
    return out.size() <= 255;
}

inline void compute_binary_decomposition(std::int64_t value,
                                         std::int64_t max_bit,
                                         bool clamp_overflow,
                                         std::vector<std::int64_t>& out_all_bits,
                                         std::vector<std::int64_t>& out_active_bits) {
    out_all_bits.clear();
    out_active_bits.clear();
    if (max_bit < 1) return;

    std::int64_t sum_bits = 0;
    for (std::int64_t bit = 1; bit <= max_bit && bit <= (1LL << 30); bit <<= 1) {
        out_all_bits.push_back(bit);
        sum_bits += bit;
    }

    if (value <= 0) return;
    if (clamp_overflow && value > sum_bits) {
        value = sum_bits;
    }

    for (std::int64_t bit : out_all_bits) {
        if ((value & bit) != 0) {
            out_active_bits.push_back(bit);
        }
    }
}

// --- P1: Province Raze Deterministic Calculation Engine ---

enum class RazeCoreGrant : std::uint8_t {
    None = 0,
    Territorial = 1,
    Full = 2,
};

struct RazeMathInput {
    std::int32_t base_tax_milli = 1000;
    std::int32_t base_prod_milli = 1000;
    std::int32_t base_mp_milli = 1000;

    std::int32_t raze_power_gain_mod_milli = 0;  // e.g. +200 = +20.0%
    std::int32_t mil_tech_level = 3;
    bool respect_mil_tech_decay = true;

    std::int64_t power_multiplier_milli = 1000;  // 1.0 = 1000
    std::int64_t dev_reduce_ratio_milli = 333;   // <=0 uses vanilla (dev + 1) / 3 integer rule
    bool use_vanilla_third_rounding = true;

    std::int64_t base_power_per_dev_milli = 25000;  // 25 monarch points per razed dev
    std::int64_t unity_per_dev_milli = 500;         // +0.5 horde unity / legitimacy per razed dev
    std::int64_t gold_per_dev_milli = 0;            // optional bonus ducats per razed dev
};

struct RazeMathOutput {
    std::int32_t tax_lost_int = 0;
    std::int32_t prod_lost_int = 0;
    std::int32_t mp_lost_int = 0;
    std::int32_t total_lost_int = 0;

    std::int32_t adm_gained = 0;
    std::int32_t dip_gained = 0;
    std::int32_t mil_gained = 0;

    std::int32_t unity_gained_milli = 0;
    std::int32_t gold_gained_milli = 0;
};

inline std::int32_t compute_single_dev_raze_loss(std::int32_t cur_dev_milli,
                                                 bool use_vanilla_third,
                                                 std::int64_t ratio_milli) noexcept {
    const std::int32_t cur_int = cur_dev_milli / 1000;
    if (cur_int <= 1) return 0;

    std::int32_t loss = 0;
    if (use_vanilla_third) {
        // Vanilla EU4 & SHY standard rule: 1 -> 0, 2..4 -> 1, 5..7 -> 2, 8..10 -> 3 => (cur_int + 1) / 3
        loss = (cur_int + 1) / 3;
    } else {
        const std::int64_t clamped_ratio = std::clamp<std::int64_t>(ratio_milli, 0, 1000);
        loss = static_cast<std::int32_t>((static_cast<std::int64_t>(cur_int) * clamped_ratio + 500) / 1000);
    }
    if (cur_int - loss < 1) {
        loss = cur_int - 1;
    }
    return loss > 0 ? loss : 0;
}

inline RazeMathOutput compute_raze_math(const RazeMathInput& in) noexcept {
    RazeMathOutput out;
    out.tax_lost_int = compute_single_dev_raze_loss(in.base_tax_milli, in.use_vanilla_third_rounding, in.dev_reduce_ratio_milli);
    out.prod_lost_int = compute_single_dev_raze_loss(in.base_prod_milli, in.use_vanilla_third_rounding, in.dev_reduce_ratio_milli);
    out.mp_lost_int = compute_single_dev_raze_loss(in.base_mp_milli, in.use_vanilla_third_rounding, in.dev_reduce_ratio_milli);
    out.total_lost_int = out.tax_lost_int + out.prod_lost_int + out.mp_lost_int;

    if (out.total_lost_int <= 0) return out;

    // Effective factor = (1.0 + raze_power_gain) * tech_factor * power_multiplier
    std::int64_t mod_factor_milli = 1000 + static_cast<std::int64_t>(in.raze_power_gain_mod_milli);
    if (mod_factor_milli < 0) mod_factor_milli = 0;

    std::int64_t tech_factor_milli = 1000;
    if (in.respect_mil_tech_decay && in.mil_tech_level > 3) {
        // Vanilla EU4 NDefines: -4% per mil tech above 3, max -80% reduction (floor 20% at tech >= 23)
        const std::int64_t penalty = static_cast<std::int64_t>(in.mil_tech_level - 3) * 40;
        tech_factor_milli = std::max<std::int64_t>(200, 1000 - penalty);
    }

    const std::int64_t mult_milli = std::max<std::int64_t>(0, in.power_multiplier_milli);

    // per_dev_power_milli = base_power_per_dev_milli * mod_factor * tech_factor * mult / 1000^3
    std::int64_t per_dev_milli = (in.base_power_per_dev_milli * mod_factor_milli) / 1000;
    per_dev_milli = (per_dev_milli * tech_factor_milli) / 1000;
    per_dev_milli = (per_dev_milli * mult_milli) / 1000;

    out.adm_gained = static_cast<std::int32_t>((static_cast<std::int64_t>(out.tax_lost_int) * per_dev_milli) / 1000);
    out.dip_gained = static_cast<std::int32_t>((static_cast<std::int64_t>(out.prod_lost_int) * per_dev_milli) / 1000);
    out.mil_gained = static_cast<std::int32_t>((static_cast<std::int64_t>(out.mp_lost_int) * per_dev_milli) / 1000);

    const std::int64_t unity64 = static_cast<std::int64_t>(out.total_lost_int) * in.unity_per_dev_milli;
    const std::int64_t gold64 = static_cast<std::int64_t>(out.total_lost_int) * in.gold_per_dev_milli;
    out.unity_gained_milli = static_cast<std::int32_t>(std::clamp<std::int64_t>(unity64, -100000, 100000));
    out.gold_gained_milli = static_cast<std::int32_t>(std::clamp<std::int64_t>(gold64, edg::core::kFixedMin32, edg::core::kFixedMax32));
    return out;
}

// --- P3: Construction Category Bitmask Parser (EU4 vtable[0x70/8] enum 2..11) ---

inline constexpr std::uint32_t kConstBitArmy = (1u << 2);
inline constexpr std::uint32_t kConstBitNavy = (1u << 3);
inline constexpr std::uint32_t kConstBitBuilding = (1u << 4);
inline constexpr std::uint32_t kConstBitMissionary = (1u << 5);
inline constexpr std::uint32_t kConstBitCore = (1u << 6);
inline constexpr std::uint32_t kConstBitCulture = (1u << 7);
inline constexpr std::uint32_t kConstBitGreatProject = (1u << 8);  // covers great_project & canal
inline constexpr std::uint32_t kConstBitSiberian = (1u << 9);
inline constexpr std::uint32_t kConstBitColonist = (1u << 10);
inline constexpr std::uint32_t kConstBitCentralize = (1u << 11);

inline constexpr std::uint32_t kConstMaskMilitary = kConstBitArmy | kConstBitNavy;
inline constexpr std::uint32_t kConstMaskCivil =
    kConstBitBuilding | kConstBitMissionary | kConstBitCore | kConstBitCulture |
    kConstBitGreatProject | kConstBitSiberian | kConstBitColonist | kConstBitCentralize;
inline constexpr std::uint32_t kConstMaskAll = kConstMaskMilitary | kConstMaskCivil;

inline std::uint32_t parse_single_construction_token(std::string_view raw) noexcept {
    const std::string low = edg::core::ascii_lower(edg::core::trim_ascii_view(raw));
    if (low.empty() || low == "none") return 0u;
    if (low == "all" || low == "any" || low == "yes") return kConstMaskAll;
    if (low == "civil" || low == "non_military") return kConstMaskCivil;
    if (low == "military") return kConstMaskMilitary;
    if (low == "army" || low == "regiment" || low == "land") return kConstBitArmy;
    if (low == "navy" || low == "ship") return kConstBitNavy;
    if (low == "building" || low == "state_house" || low == "manufactory") return kConstBitBuilding;
    if (low == "missionary" || low == "religion") return kConstBitMissionary;
    if (low == "core") return kConstBitCore;
    if (low == "culture") return kConstBitCulture;
    if (low == "great_project" || low == "monument" || low == "canal") return kConstBitGreatProject;
    if (low == "siberian" || low == "frontier") return kConstBitSiberian;
    if (low == "colonist" || low == "colony") return kConstBitColonist;
    if (low == "centralize_state" || low == "centralize") return kConstBitCentralize;
    return 0u;
}

inline std::uint32_t parse_construction_mask(std::string_view list_str, bool& out_ok) noexcept {
    out_ok = true;
    std::uint32_t mask = 0u;
    std::size_t i = 0;
    const std::size_t n = list_str.size();
    while (i < n) {
        while (i < n && (list_str[i] == ' ' || list_str[i] == '\t' || list_str[i] == ',' || list_str[i] == ';' || list_str[i] == '|')) {
            ++i;
        }
        if (i >= n) break;
        const std::size_t start = i;
        while (i < n && list_str[i] != ' ' && list_str[i] != '\t' && list_str[i] != ',' && list_str[i] != ';' && list_str[i] != '|') {
            ++i;
        }
        const std::string_view tok = list_str.substr(start, i - start);
        const std::uint32_t bits = parse_single_construction_token(tok);
        if (bits == 0u && !edg::core::iequals_ascii(tok, "none")) {
            out_ok = false;
        }
        mask |= bits;
    }
    return mask;
}

// --- P5: Unit Branch & Action Mode Parsing ---

enum class UnitManipMode : std::uint8_t {
    Invalid = 0,
    Spawn = 1,
    Kill = 2,
    Refit = 3,
    Capture = 4,
};

// EU4 internal unit branch indices: 0..2 land, 3..6 naval; 7=any, 8=all_land, 9=all_navy
inline int parse_unit_branch_selector(std::string_view raw) noexcept {
    const std::string low = edg::core::ascii_lower(edg::core::trim_ascii_view(raw));
    if (low == "infantry" || low == "inf") return 0;
    if (low == "cavalry" || low == "cav") return 1;
    if (low == "artillery" || low == "art") return 2;
    if (low == "heavy_ship" || low == "heavy" || low == "big_ship") return 3;
    if (low == "light_ship" || low == "light") return 4;
    if (low == "galley") return 5;
    if (low == "transport" || low == "cog") return 6;
    if (low == "any" || low == "all") return 7;
    if (low == "land" || low == "all_land" || low == "army") return 8;
    if (low == "navy" || low == "all_navy" || low == "ships" || low == "fleet") return 9;
    return -1;
}

inline bool branch_matches_selector(int unit_branch, int selector) noexcept {
    if (unit_branch < 0 || unit_branch > 6) return false;
    if (selector == 7) return true;
    if (selector == 8) return unit_branch <= 2;
    if (selector == 9) return unit_branch >= 3;
    return unit_branch == selector;
}

}  // namespace edg_script

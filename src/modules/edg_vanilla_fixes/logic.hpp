#pragma once

// Pure C++20 decision and safety-guard helpers for `edg_vanilla_fixes`.
// Zero Anvil / Windows dependencies so unit tests compile standalone under /W4.

#include <cstddef>
#include <cstdint>
#include <optional>

namespace edg_vanilla_fixes {

// Hard cap on top-level peace treaties parsed from a single file to prevent
// runaway loops on malformed token streams.
inline constexpr std::size_t kMaxPeaceTreatiesPerFile = 4096;

// EU4 Clausewitz lexer token type for opening brace '{'.
inline constexpr std::int32_t kTokenOpenBrace = 3;

// EU4 1.37.5 token IDs for braced blocks inside `powers = { <power_id> = { ... } }`.
// Pass 1 PowerPreReader::ReadMember (0x7B7FE0) skips 0x3D1E..0x3D21 via 0x7BEA50,
// but omits 0x3E9D (`range_modifier`) and returns without consuming `{ ... }`.
inline constexpr std::int32_t kGovPowerScaledModifier = 0x3D1E;
inline constexpr std::int32_t kGovPowerReverseScaledModifier = 0x3D1F;
inline constexpr std::int32_t kGovPowerOnMaxReached = 0x3D20;
inline constexpr std::int32_t kGovPowerOnMinReached = 0x3D21;
inline constexpr std::int32_t kGovPowerRangeModifier = 0x3E9D;

// Computes the element count of `std::vector<std::unique_ptr<CScriptedPeaceTreaty>>`
// given raw [begin, end) pointers. Returns std::nullopt if the range looks corrupt.
inline std::optional<std::size_t> peace_treaty_vec_count(std::uintptr_t begin,
                                                         std::uintptr_t end) noexcept {
    if (begin == 0 && end == 0) {
        return std::size_t{0};
    }
    if (begin < 0x10000u || end < begin) {
        return std::nullopt;
    }
    const std::uintptr_t bytes = end - begin;
    if ((bytes & 0x7u) != 0) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(bytes >> 3);
}

// Returns true when `CPeaceTreatyDataBase::Read` made forward progress on the
// previous single-treaty call and should be invoked again for the next entry.
inline bool should_continue_peace_treaty_loop(std::optional<std::size_t> before,
                                              std::optional<std::size_t> after,
                                              std::size_t completed_iterations) noexcept {
    if (!before.has_value() || !after.has_value()) {
        return false;
    }
    if (*after <= *before) {
        return false;
    }
    return completed_iterations < kMaxPeaceTreatiesPerFile;
}

// True for the four braced-block tokens that vanilla Pass 1 PowerPreReader
// already skips via 0x7BEA50.
inline constexpr bool is_vanilla_handled_gov_power_block(std::int32_t token) noexcept {
    return token >= kGovPowerScaledModifier && token <= kGovPowerOnMinReached;
}

// True when Pass 1 PowerPreReader encounters a braced block `{ ... }` that
// vanilla fails to consume (specifically `range_modifier` 0x3E9D, or any other
// unrecognized braced block inside a government power definition).
inline constexpr bool should_skip_unhandled_gov_power_block(std::int32_t token,
                                                            std::int32_t rhs_token_type) noexcept {
    return rhs_token_type == kTokenOpenBrace && !is_vanilla_handled_gov_power_block(token);
}

}  // namespace edg_vanilla_fixes

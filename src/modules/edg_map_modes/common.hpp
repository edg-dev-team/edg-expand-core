#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace edg_map {

constexpr std::uint32_t rgb(std::uint8_t r, std::uint8_t g, std::uint8_t b) noexcept {
    return (static_cast<std::uint32_t>(r) << 16) | (static_cast<std::uint32_t>(g) << 8) |
           static_cast<std::uint32_t>(b);
}

constexpr std::uint32_t kNoColor = 0xFF000000u;
constexpr std::uint32_t kUnrelatedGrey = rgb(95, 95, 95);

// --- Core Map classification & colours --------------------------------------

enum class CoreCategory : std::uint8_t {
    Unrelated = 0,
    StateCore = 1,       // 全核心：纯绿
    TerritorialCore = 2, // 自治核心：深绿
    ForeignHeldCore = 3, // 被他人占领的核心：红
    PermanentClaim = 4,  // 永久宣称：黄
    TemporaryClaim = 5,  // 临时宣称：米黄
};

constexpr std::uint32_t kColorStateCore = rgb(40, 210, 60);
constexpr std::uint32_t kColorTerritorialCore = rgb(20, 120, 48);
constexpr std::uint32_t kColorForeignHeldCore = rgb(215, 45, 45);
constexpr std::uint32_t kColorPermanentClaim = rgb(240, 205, 35);
constexpr std::uint32_t kColorTemporaryClaim = rgb(240, 228, 165);

// Strict priority classifier:
//   Tier 1 (mutually exclusive): StateCore / TerritorialCore / ForeignHeldCore
//   Tier 2 (lower priority):     PermanentClaim / TemporaryClaim
//   Tier 3:                      Unrelated
constexpr CoreCategory classify_core(bool owned_by_root, bool is_state_core, bool is_core,
                                     bool is_permanent_claim, bool is_claim) noexcept {
    if (owned_by_root && is_state_core) return CoreCategory::StateCore;
    if (owned_by_root && is_core) return CoreCategory::TerritorialCore;
    if (!owned_by_root && is_core) return CoreCategory::ForeignHeldCore;
    if (is_permanent_claim) return CoreCategory::PermanentClaim;
    if (is_claim) return CoreCategory::TemporaryClaim;
    return CoreCategory::Unrelated;
}

constexpr std::uint32_t core_category_color(CoreCategory cat, bool unrelated_grey) noexcept {
    switch (cat) {
        case CoreCategory::StateCore: return kColorStateCore;
        case CoreCategory::TerritorialCore: return kColorTerritorialCore;
        case CoreCategory::ForeignHeldCore: return kColorForeignHeldCore;
        case CoreCategory::PermanentClaim: return kColorPermanentClaim;
        case CoreCategory::TemporaryClaim: return kColorTemporaryClaim;
        case CoreCategory::Unrelated:
        default: return unrelated_grey ? kUnrelatedGrey : kNoColor;
    }
}

constexpr const char* core_category_loc_key(CoreCategory cat) noexcept {
    switch (cat) {
        case CoreCategory::StateCore: return "EDG_MAP_CORE_STATE";
        case CoreCategory::TerritorialCore: return "EDG_MAP_CORE_TERRITORIAL";
        case CoreCategory::ForeignHeldCore: return "EDG_MAP_CORE_FOREIGN";
        case CoreCategory::PermanentClaim: return "EDG_MAP_CORE_PERM_CLAIM";
        case CoreCategory::TemporaryClaim: return "EDG_MAP_CORE_TEMP_CLAIM";
        case CoreCategory::Unrelated:
        default: return "EDG_MAP_CORE_UNRELATED";
    }
}

constexpr const char* core_category_label(CoreCategory cat, bool zh = true) noexcept {
    switch (cat) {
        case CoreCategory::StateCore: return zh ? "全核心" : "Full Core";
        case CoreCategory::TerritorialCore: return zh ? "自治核心" : "Territorial Core";
        case CoreCategory::ForeignHeldCore: return zh ? "被他人占领的核心" : "Foreign-Held Core";
        case CoreCategory::PermanentClaim: return zh ? "永久宣称" : "Permanent Claim";
        case CoreCategory::TemporaryClaim: return zh ? "临时宣称" : "Claim";
        case CoreCategory::Unrelated:
        default: return zh ? "无关省份" : "Unrelated";
    }
}

// --- Development Clicks colour gradient -------------------------------------

constexpr std::uint32_t kDevClicksZeroColor = rgb(175, 175, 175);
constexpr std::uint32_t kDevClicksLowGreen = rgb(190, 240, 190);
constexpr std::uint32_t kDevClicksHighGreen = rgb(0, 100, 28);
constexpr std::uint32_t kDevClicksLowRed = rgb(245, 168, 168);
constexpr std::uint32_t kDevClicksHighRed = rgb(145, 12, 12);

inline std::int32_t dev_clicks_neg_cap(std::int32_t max_scale) noexcept {
    return std::max<std::int32_t>(10, max_scale / 2);
}

inline std::uint32_t lerp_rgb(std::uint32_t from, std::uint32_t to, double t) noexcept {
    const double clamped = std::clamp(t, 0.0, 1.0);
    std::uint32_t out = 0;
    for (int shift = 16; shift >= 0; shift -= 8) {
        const double a = static_cast<double>((from >> shift) & 0xFFu);
        const double b = static_cast<double>((to >> shift) & 0xFFu);
        const auto ch = static_cast<std::uint32_t>(std::lround(a + (b - a) * clamped));
        out |= std::min<std::uint32_t>(ch, 255u) << shift;
    }
    return out;
}

inline std::uint32_t dev_clicks_color(std::int32_t clicks, std::int32_t max_scale) noexcept {
    if (clicks == 0) return kDevClicksZeroColor;
    if (clicks < 0) {
        const std::int32_t neg_cap = dev_clicks_neg_cap(max_scale);
        const double t = static_cast<double>((-clicks) - 1) / static_cast<double>(neg_cap - 1);
        return lerp_rgb(kDevClicksLowRed, kDevClicksHighRed, t);
    }
    const std::int32_t cap = std::max<std::int32_t>(max_scale, 2);
    const double t = static_cast<double>(clicks - 1) / static_cast<double>(cap - 1);
    return lerp_rgb(kDevClicksLowGreen, kDevClicksHighGreen, t);
}

}  // namespace edg_map

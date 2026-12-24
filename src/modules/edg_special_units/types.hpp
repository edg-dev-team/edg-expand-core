#pragma once

// Pure domain types, constants, enums, and value parsers for edg_special_units.
// Zero EU4 memory or Anvil runtime dependency.

#include "core/text_utils.hpp"

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace edg::special_units::detail {

constexpr std::int32_t kCustomCatBase = 1000;
constexpr std::int32_t kFieldRegimentId = 0x0B;
constexpr std::int32_t kFieldRegimentCat = 0x3CED;
constexpr std::uint32_t kMacroTagMask = 0xFFFF0000u;
constexpr std::uint32_t kMacroTagMagic = 0xED600000u;

constexpr std::uint32_t kFlagOffset = 0x154;  // ModifierDefinition: vanilla special unit group flag
constexpr std::uint32_t kNameOffset = 0x158;  // ModifierDefinition: script name std::string
constexpr std::uint32_t kTypeKey = 0x60;      // UnitType: script key std::string
constexpr std::uint32_t kReaderKey = 0x34;    // modifier reader: left-hand key inline text
constexpr std::uint32_t kReaderValue = 0x440; // modifier reader: right-hand token (id + inline text at +4)
constexpr std::uint32_t kCountryModifiers = 0x1f0;
constexpr std::uint32_t kCountryModifierCount = 0x200;
constexpr std::uint32_t kInstanceDefinition = 0x30;
constexpr std::uint32_t kInstanceNext = 0x10;
constexpr std::size_t kMaxModifierStorage = 0x400;
constexpr std::size_t kMaxDefinitionFileBytes = 0x100000;
constexpr std::size_t kMaxFlagKeyBytes = 96;
constexpr std::int32_t kThousand = 1000;
constexpr std::uint64_t kTooltipColor = 0x2d2d2d;

// The 23 vanilla categories in the engine's order (0xAE1D20's table).
constexpr const char* kCategoryNames[23] = {
    "normal", "mercenary", "banner", "streltsy", "cossacks", "janissaries", "rajput", "marines", "revolutionary_guard",
    "hussars", "carolean", "cawa", "tercio", "musketeer", "samurai", "geobukseon", "man_of_war", "galleon", "galleass",
    "caravel", "voc_indiamen", "qizilbash", "mamluks"};

inline std::int32_t category_id(std::string_view name) noexcept {
    for (std::int32_t i = 0; i < 23; ++i) {
        if (name == kCategoryNames[i]) return i;
    }
    return -1;
}

// The 7 unit branches at UnitType +0x10 (verified at 0xADF39A: movsxd rax, dword ptr [rax + 0x10], 0..6).
constexpr const char* kBranchNames[7] = {
    "infantry", "cavalry", "artillery", "heavy_ship", "light_ship", "galley", "transport"};

inline std::int32_t branch_id(std::string_view name) noexcept {
    for (std::int32_t i = 0; i < 7; ++i) {
        if (edg::core::iequals_ascii(name, kBranchNames[i])) return i;
    }
    return -1;
}

using edg::core::TransparentStringHash;

enum class RecruitResourceKind : std::uint8_t {
    AdmPower = 0,
    DipPower,
    MilPower,
    Prestige,
    Legitimacy,
    Devotion,
    Meritocracy,
    ArmyTradition,
    NavyTradition,
    Corruption,     // penalty: adds corruption on recruit
    WarExhaustion,  // penalty: adds war exhaustion on recruit
    PatriarchAuthority,
    Piety,
    Stability,
    CountryVariable,  // arbitrary EU4 country variable (`variable:<name>`)
};

struct RecruitCostEntry {
    RecruitResourceKind kind = RecruitResourceKind::MilPower;
    std::string key;       // display/canonical key (or variable name for CountryVariable)
    std::int32_t amount_milli = 0;  // fixed-point x1000 (positive)
};

inline bool parse_recruit_cost_key(std::string_view raw_key, RecruitResourceKind& out_kind, std::string& out_name) {
    if (raw_key.size() > 9 && edg::core::iequals_ascii(raw_key.substr(0, 9), "variable:")) {
        const std::string_view vname = raw_key.substr(9);
        if (vname.empty()) return false;
        out_kind = RecruitResourceKind::CountryVariable;
        out_name.assign(vname);
        return true;
    }
    const std::string k = edg::core::ascii_lower(raw_key);
    if (k == "adm_power" || k == "admin_power" || k == "adm") { out_kind = RecruitResourceKind::AdmPower; out_name = "adm_power"; return true; }
    if (k == "dip_power" || k == "diplomatic_power" || k == "dip") { out_kind = RecruitResourceKind::DipPower; out_name = "dip_power"; return true; }
    if (k == "mil_power" || k == "military_power" || k == "mil") { out_kind = RecruitResourceKind::MilPower; out_name = "mil_power"; return true; }
    if (k == "prestige") { out_kind = RecruitResourceKind::Prestige; out_name = "prestige"; return true; }
    if (k == "legitimacy" || k == "republican_tradition" || k == "horde_unity") { out_kind = RecruitResourceKind::Legitimacy; out_name = k; return true; }
    if (k == "devotion") { out_kind = RecruitResourceKind::Devotion; out_name = "devotion"; return true; }
    if (k == "meritocracy") { out_kind = RecruitResourceKind::Meritocracy; out_name = "meritocracy"; return true; }
    if (k == "army_tradition") { out_kind = RecruitResourceKind::ArmyTradition; out_name = "army_tradition"; return true; }
    if (k == "navy_tradition") { out_kind = RecruitResourceKind::NavyTradition; out_name = "navy_tradition"; return true; }
    if (k == "corruption") { out_kind = RecruitResourceKind::Corruption; out_name = "corruption"; return true; }
    if (k == "war_exhaustion") { out_kind = RecruitResourceKind::WarExhaustion; out_name = "war_exhaustion"; return true; }
    if (k == "patriarch_authority") { out_kind = RecruitResourceKind::PatriarchAuthority; out_name = "patriarch_authority"; return true; }
    if (k == "piety") { out_kind = RecruitResourceKind::Piety; out_name = "piety"; return true; }
    if (k == "stability") { out_kind = RecruitResourceKind::Stability; out_name = "stability"; return true; }
    return false;
}

inline bool parse_positive_milli(std::string_view s, std::int32_t& out_milli) noexcept {
    out_milli = 0;
    const auto parsed = edg::core::parse_fixed_milli(s, false);
    if (!parsed.has_value() || *parsed <= 0 || *parsed > 1000000000LL) return false;
    out_milli = static_cast<std::int32_t>(*parsed);
    return true;
}

inline bool parse_bool_yes(std::string_view s) noexcept {
    return edg::core::parse_bool_literal(s).value_or(false);
}

struct UnitDefinition {
    std::string id;
    std::vector<std::string> unit_types;  // optional explicit custom model list
    std::vector<std::string> branches;    // allowed branches for independent spawning (e.g. infantry, cavalry, artillery)
    std::uint32_t branches_mask = 0;
    std::string static_modifier;
    std::string modifier_flag;
    std::string band;
    std::string army_band_gfx;
    std::string reorg_band_gfx;
    std::string title_key;
    std::string macro_name_key;
    std::string affects_only_key;
    std::string unlock_modifier;
    std::string allow_country_modifier;
    std::string allow_province_modifier;
    std::string capacity_modifier;
    std::string force_limit_fraction_modifier;
    bool macro_recruit = true;
    bool recruit_zero_ducats = false;
    std::vector<RecruitCostEntry> recruit_costs;
    std::string source;
    std::int32_t band_id = -1;

    bool has_cap_modifiers() const noexcept { return !capacity_modifier.empty() || !force_limit_fraction_modifier.empty(); }
    bool has_custom_band_gfx() const noexcept { return !army_band_gfx.empty() || !reorg_band_gfx.empty(); }
};

struct ParsedUnitBlock {
    std::string id;
    std::vector<std::string> unit_types;
    std::vector<std::string> branches;
    std::string static_modifier;
    std::string modifier_flag;
    std::string band;
    std::string army_band_gfx;
    std::string reorg_band_gfx;
    std::string title_key;
    std::string macro_name_key;
    std::string affects_only_key;
    std::string unlock_modifier;
    std::string allow_country_modifier;
    std::string allow_province_modifier;
    std::string capacity_modifier;
    std::string force_limit_fraction_modifier;
    bool macro_recruit = true;
    bool recruit_zero_ducats = false;
    std::vector<RecruitCostEntry> recruit_costs;
    bool has_unit_types = false;
    bool has_branches = false;
    bool has_static_modifier = false;
    bool has_modifier_flag = false;
    bool has_band = false;
    bool has_army_band_gfx = false;
    bool has_reorg_band_gfx = false;
    bool has_title_key = false;
    bool has_macro_name_key = false;
    bool has_affects_only_key = false;
    bool has_unlock_modifier = false;
    bool has_allow_country_modifier = false;
    bool has_allow_province_modifier = false;
    bool has_capacity_modifier = false;
    bool has_force_limit_fraction_modifier = false;
    bool has_macro_recruit = false;
    bool has_recruit_zero_ducats = false;
    bool has_recruit_costs = false;

    bool has_any_field() const noexcept {
        return has_unit_types || has_branches || has_static_modifier || has_modifier_flag || has_band || has_army_band_gfx ||
               has_reorg_band_gfx || has_title_key || has_macro_name_key || has_affects_only_key || has_unlock_modifier ||
               has_allow_country_modifier || has_allow_province_modifier || has_capacity_modifier || has_force_limit_fraction_modifier ||
               has_macro_recruit || has_recruit_zero_ducats || has_recruit_costs;
    }
};

struct CachedTypeInfo {
    std::int32_t exact_unit_idx = -1;
    std::int32_t branch = -1;
};

struct RecruitAssessment {
    bool country_allowed = true;
    bool province_allowed = true;
    bool has_cap = false;
    std::int32_t active = 0;
    std::int32_t queued = 0;
    std::int32_t cap = 0;
    std::int32_t remaining = 0;
};

struct MacroEntryDesc {
    const void* model = nullptr;   // +0x00
    std::int32_t category = 0;     // +0x08 (kept at 0 for engine safety)
    std::uint32_t tag = 0;         // +0x0C (kMacroTagMagic | unit_idx)
};
static_assert(sizeof(MacroEntryDesc) == 16);

}  // namespace edg::special_units::detail

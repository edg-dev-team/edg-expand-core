#pragma once

// Shared EU4 1.37.5 Steam x64 memory layout offsets initialized once at load
// from verified symbols.toml entries.

#include <anvil/anvil.hpp>

#include <cstddef>
#include <cstdint>

namespace edg::core {

struct GameLayout {
    std::uintptr_t image_base = 0;

    // Reader & CEffect layout
    std::size_t reader_lhs = 0x30;
    std::size_t reader_rhs = 0x440;
    std::size_t effect_children = 0x10;
    std::size_t effect_token = 0x28;
    std::size_t effect_assign_slot = 9;

    // CEventScope layout
    std::size_t scope_province = 0x28;
    std::size_t scope_tag = 0x2C;
    std::size_t scope_override = 0x44;
    std::size_t scope_override_valid = 0x4B;

    // Global roots
    std::uintptr_t country_table_slot = 0;
    std::uintptr_t root_slot = 0;
    std::uintptr_t modifier_defs_begin_slot = 0;
    std::uintptr_t modifier_defs_end_slot = 0;
    std::size_t modifier_def_size = 0x60;

    // Province layout
    std::size_t root_provinces_begin = 0x1C90;
    std::size_t root_provinces_end = 0x1C98;
    std::size_t root_province_array = 0x1CA8;
    std::size_t province_stride = 0x2E10;
    std::size_t province_owner = 0x468;
    std::size_t province_controller = 0x470;
    std::size_t province_vars = 0x238;
    std::size_t province_modifier = 0x998;

    // Special global tags in CGameState
    std::size_t root_emperor = 0x15E0;
    std::size_t root_rev_target = 0x1B50;

    // Country fields
    std::size_t country_vars = 0x330;
    std::size_t var_list_head = 0x18;
    std::size_t var_node_value = 0x30;
    std::size_t country_cached_mod = 0x28C0;
    std::size_t country_mod_total = 0x8;
    std::size_t country_treasury = 0xBB0;
    std::size_t country_monarch_power = 0x260;
    std::size_t country_prestige = 0xCF8;
    std::size_t country_legitimacy = 0x1090;
    std::size_t country_reform_progress = 0x9A68;
    std::size_t country_gov_mechanics = 0x1420;
    std::size_t country_stability = 0xBD8;
    std::size_t country_devotion = 0x1430;
    std::size_t country_meritocracy = 0x1434;
    std::size_t country_army_tradition = 0xE40;
    std::size_t country_navy_tradition = 0xE44;
    std::size_t country_corruption = 0xED0;
    std::size_t country_war_exhaustion = 0xD10;
    std::size_t country_patriarch_authority = 0xF88;
    std::size_t country_piety = 0xF9C;
    std::size_t country_manpower = 0xDB8;
    std::size_t country_monthly_income = 0xE38;
    std::size_t country_absolutism = 0x4C;

    // Diplomatic relations upkeep fields (edg_power_rules)
    std::size_t country_dip_excess = 0x98C4;
    std::size_t country_dip_unused = 0x98C8;
};

inline GameLayout g_layout{};

void init_game_layout(anvil::Host& host);

}  // namespace edg::core

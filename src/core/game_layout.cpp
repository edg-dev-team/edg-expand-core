#include "core/game_layout.hpp"

#include "symbols.gen.hpp"

namespace edg::core {

void init_game_layout(anvil::Host& host) {
    g_layout.image_base = host.game().image_base;

    g_layout.reader_lhs = static_cast<std::size_t>(host.value(sym::effect_lhs_site, "lhs"));
    g_layout.reader_rhs = static_cast<std::size_t>(host.value(sym::effect_assign_site, "rhs"));
    g_layout.effect_children = static_cast<std::size_t>(host.value(sym::effect_assign_site, "children"));
    g_layout.effect_assign_slot =
        static_cast<std::size_t>(host.value(sym::effect_assign_site, "assign")) / sizeof(void*);
    g_layout.effect_token = static_cast<std::size_t>(host.value(sym::effect_set_token, "token"));

    g_layout.scope_province = static_cast<std::size_t>(host.value(sym::scope_province_site, "province"));
    g_layout.scope_tag = static_cast<std::size_t>(host.value(sym::scope_country_site, "tag"));
    g_layout.scope_override = static_cast<std::size_t>(host.value(sym::scope_country_site, "override"));
    g_layout.scope_override_valid = static_cast<std::size_t>(host.value(sym::scope_country_site, "override_valid"));

    g_layout.country_table_slot =
        g_layout.image_base + static_cast<std::uintptr_t>(host.value(sym::country_table_ref, "table"));
    g_layout.root_slot =
        g_layout.image_base + static_cast<std::uintptr_t>(host.value(sym::root_and_date, "root"));
    g_layout.modifier_defs_begin_slot =
        g_layout.image_base + static_cast<std::uintptr_t>(host.value(sym::recruit_modifier_definitions, "definitions"));
    g_layout.modifier_defs_end_slot =
        g_layout.image_base + static_cast<std::uintptr_t>(host.value(sym::recruit_modifier_definitions, "definitions_end"));
    g_layout.modifier_def_size =
        static_cast<std::size_t>(host.value(sym::recruit_modifier_definitions, "definition_size"));

    g_layout.root_provinces_begin = static_cast<std::size_t>(host.value(sym::province_count, "provinces"));
    g_layout.root_provinces_end = static_cast<std::size_t>(host.value(sym::province_count, "provinces_end"));
    g_layout.root_province_array = static_cast<std::size_t>(host.value(sym::province_layout, "province_array"));
    g_layout.province_stride = static_cast<std::size_t>(host.value(sym::province_layout, "province_size"));
    g_layout.province_owner = static_cast<std::size_t>(host.value(sym::country_owner_site, "owner"));
    g_layout.province_controller = static_cast<std::size_t>(host.value(sym::country_controller_site, "controller"));
    g_layout.province_vars = static_cast<std::size_t>(host.value(sym::province_vars_site, "variables"));
    g_layout.province_modifier = static_cast<std::size_t>(host.value(sym::recruit_province_modifier_total, "modifier"));

    g_layout.root_emperor = static_cast<std::size_t>(host.value(sym::root_emperor_site, "emperor"));
    g_layout.root_rev_target = static_cast<std::size_t>(host.value(sym::root_rev_target_site, "rev_target"));

    g_layout.country_vars = static_cast<std::size_t>(host.value(sym::country_variables, "variables"));
    g_layout.var_list_head = static_cast<std::size_t>(host.value(sym::variable_list, "head"));
    g_layout.var_node_value = static_cast<std::size_t>(host.value(sym::variable_list, "fixed_point"));
    g_layout.country_cached_mod = static_cast<std::size_t>(host.value(sym::recruit_country_modifier_total, "cached"));
    g_layout.country_mod_total = static_cast<std::size_t>(host.value(sym::recruit_country_modifier_total, "total"));

    g_layout.country_treasury = static_cast<std::size_t>(host.value(sym::country_treasury, "treasury"));
    g_layout.country_monarch_power = static_cast<std::size_t>(host.value(sym::country_monarch_power, "base"));
    g_layout.country_prestige = static_cast<std::size_t>(host.value(sym::country_prestige, "prestige"));
    g_layout.country_legitimacy = static_cast<std::size_t>(host.value(sym::country_legitimacy_field, "legitimacy"));
    g_layout.country_reform_progress =
        static_cast<std::size_t>(host.value(sym::country_reform_progress_site, "reform_progress"));
    g_layout.country_gov_mechanics =
        static_cast<std::size_t>(host.value(sym::country_gov_mechanics_site, "gov_mechanics"));
    g_layout.country_stability = static_cast<std::size_t>(host.value(sym::country_stability, "stability"));
    g_layout.country_devotion = static_cast<std::size_t>(host.value(sym::country_devotion_field, "devotion"));
    g_layout.country_meritocracy = static_cast<std::size_t>(host.value(sym::country_meritocracy_field, "meritocracy"));
    g_layout.country_army_tradition = static_cast<std::size_t>(host.value(sym::country_army_tradition, "army_tradition"));
    g_layout.country_navy_tradition = static_cast<std::size_t>(host.value(sym::country_navy_tradition, "navy_tradition"));
    g_layout.country_corruption = static_cast<std::size_t>(host.value(sym::country_corruption, "corruption"));
    g_layout.country_war_exhaustion = static_cast<std::size_t>(host.value(sym::country_war_exhaustion, "war_exhaustion"));
    g_layout.country_patriarch_authority =
        static_cast<std::size_t>(host.value(sym::country_patriarch_authority, "patriarch_authority"));
    g_layout.country_piety = static_cast<std::size_t>(host.value(sym::country_piety, "piety"));
    g_layout.country_manpower = static_cast<std::size_t>(host.value(sym::country_manpower, "manpower"));
    g_layout.country_monthly_income = static_cast<std::size_t>(host.value(sym::country_monthly_income, "monthly_income"));
    g_layout.country_absolutism = static_cast<std::size_t>(host.value(sym::country_absolutism_site, "absolutism"));

    g_layout.country_dip_excess = static_cast<std::size_t>(host.value(sym::dip_rel_excess_site, "excess"));
    g_layout.country_dip_unused = static_cast<std::size_t>(host.value(sym::dip_rel_excess_site, "unused"));
}

}  // namespace edg::core

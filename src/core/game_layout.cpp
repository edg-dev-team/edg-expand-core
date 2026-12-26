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
    g_layout.root_current_date = static_cast<std::size_t>(host.value(sym::root_date_site, "date"));

    g_layout.country_flags = static_cast<std::size_t>(host.value(sym::country_flags_site, "flags"));
    g_layout.province_flags = static_cast<std::size_t>(host.value(sym::province_flags_site, "flags"));
    g_layout.flags_vec_begin = static_cast<std::size_t>(host.value(sym::flags_vector_site, "begin"));
    g_layout.flags_vec_end = static_cast<std::size_t>(host.value(sym::flags_vector_site, "end"));

    g_layout.province_base_mp = static_cast<std::size_t>(host.value(sym::province_base_mp_site, "mp"));
    g_layout.province_base_tax = static_cast<std::size_t>(host.value(sym::province_base_tax_site, "tax"));
    g_layout.province_base_prod = static_cast<std::size_t>(host.value(sym::province_base_prod_site, "prod"));
    g_layout.province_autonomy = static_cast<std::size_t>(host.value(sym::province_autonomy_site, "autonomy"));
    g_layout.province_devastation = static_cast<std::size_t>(host.value(sym::province_devastation_site, "devastation"));
    g_layout.province_cores_begin = static_cast<std::size_t>(host.value(sym::province_cores_site, "cores_begin"));
    g_layout.province_cores_end = static_cast<std::size_t>(host.value(sym::province_cores_site, "cores_end"));
    g_layout.province_tcores_begin = static_cast<std::size_t>(host.value(sym::province_terr_cores_site, "tcores_begin"));
    g_layout.province_tcores_end = static_cast<std::size_t>(host.value(sym::province_terr_cores_site, "tcores_end"));
    g_layout.province_constructions = static_cast<std::size_t>(host.value(sym::province_construction_list, "head"));
    g_layout.province_units = static_cast<std::size_t>(host.value(sym::province_units_site, "units"));
    g_layout.province_loot = static_cast<std::size_t>(host.value(sym::province_loot_site, "loot"));
    g_layout.province_last_razed = static_cast<std::size_t>(host.value(sym::province_raze_fields_site, "last_razed"));
    g_layout.province_razed_by = static_cast<std::size_t>(host.value(sym::province_raze_fields_site, "razed_by"));

    g_layout.country_capital = static_cast<std::size_t>(host.value(sym::country_and_province, "capital"));
    g_layout.country_overlord = static_cast<std::size_t>(host.value(sym::country_overlord_site, "overlord"));
    g_layout.subject_type_non_sov_a = static_cast<std::size_t>(host.value(sym::subject_type_non_sovereign_site, "flag_a"));
    g_layout.subject_type_non_sov_b = static_cast<std::size_t>(host.value(sym::subject_type_non_sovereign_site, "flag_b"));
    g_layout.country_owned_provs_data = static_cast<std::size_t>(host.value(sym::country_owned_provs_site, "data"));
    g_layout.country_owned_provs_count = static_cast<std::size_t>(host.value(sym::country_owned_provs_site, "count"));
    g_layout.country_preferred_units = static_cast<std::size_t>(host.value(sym::country_preferred_units_site, "models"));
    g_layout.unit_subunits_begin = static_cast<std::size_t>(host.value(sym::unit_strength, "begin"));
    g_layout.unit_subunits_end = static_cast<std::size_t>(host.value(sym::unit_strength, "end"));
    g_layout.unit_combat = static_cast<std::size_t>(host.value(sym::unit_combat_site, "combat"));
    g_layout.unit_owner = static_cast<std::size_t>(host.value(sym::unit_owner_site, "owner"));
    g_layout.subunit_def = static_cast<std::size_t>(host.value(sym::regiment_branch, "definition"));
    g_layout.subunit_branch = static_cast<std::size_t>(host.value(sym::regiment_branch, "branch"));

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

    g_layout.custom_gui_db_slot =
        g_layout.image_base + static_cast<std::uintptr_t>(host.value(sym::custom_gui_db_ref, "db"));
    g_layout.root_idler = static_cast<std::size_t>(host.value(sym::session_get_slot_site, "idler_off"));
    g_layout.idler_get_session_slot =
        static_cast<std::size_t>(host.value(sym::session_get_slot_site, "get_session_slot"));
    g_layout.root_player_tag = static_cast<std::size_t>(host.value(sym::player_country, "player"));
    g_layout.root_player_kind = static_cast<std::size_t>(host.value(sym::player_country, "player_kind"));
    g_layout.observer_kind = static_cast<std::uint8_t>(host.value(sym::player_country, "observer_kind"));
    g_layout.session_server = static_cast<std::size_t>(host.value(sym::command_post, "server"));
    g_layout.session_dummy = static_cast<std::size_t>(host.value(sym::command_post, "dummy"));
    g_layout.session_allowed = static_cast<std::size_t>(host.value(sym::command_post, "allowed"));
}

}  // namespace edg::core

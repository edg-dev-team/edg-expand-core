// EDG Special Units (`edg_special_units` module of `edg-expand-core`):
// Independent instance-level special unit framework for Europa Universalis IV
// (Steam 1.37.5, Anvil API 2).
//
// Module layout:
//   - types.hpp              : Pure domain types, constants, enums, and value parsers
//   - state.hpp              : Internal shared state, verified offsets, hooks, and SEH helpers
//   - definitions.hpp/.cpp   : Multi-unit definition parser & VFS/mod discovery
//   - runtime_store.hpp/.cpp : Regiment instance map, flagged modifiers, cap/license evaluation, queue maps
//   - script_hooks.hpp/.cpp  : Native save/load `cat=`, spawn/recruit effects, `num_of_special_units`, FL%
//   - ui_combat_hooks.hpp/.cpp : Combat modifiers, scoped flag gate, DDS band sprites, tooltips
//   - macro_queue_hooks.hpp/.cpp : Custom recruit costs, Macro Builder rows/map checks, build queue lifecycle

#include "modules/edg_special_units/module.hpp"

#include "core/game_layout.hpp"
#include "modules/edg_special_units/definitions.hpp"
#include "modules/edg_special_units/macro_queue_hooks.hpp"
#include "modules/edg_special_units/runtime_store.hpp"
#include "modules/edg_special_units/script_hooks.hpp"
#include "modules/edg_special_units/state.hpp"
#include "modules/edg_special_units/ui_combat_hooks.hpp"

namespace edg::special_units {
namespace {

using namespace detail;

void init_verified_offsets(anvil::Host& host) {
    const auto& layout = edg::core::g_layout;
    g_image = layout.image_base;
    if (g_image == 0) {
        throw anvil::Error(ANVIL_ERROR_INTERNAL, "edg-special-units: host.game().image_base is null");
    }

    // Shared offsets initialized once in edg::core::init_game_layout()
    g_root_slot = layout.root_slot;
    g_country_table = layout.country_table_slot;
    g_label_format = g_image + static_cast<std::uintptr_t>(host.value(sym::modifier_label_format_ref, "format"));
    g_mod_defs_begin_slot = layout.modifier_defs_begin_slot;
    g_mod_defs_end_slot = layout.modifier_defs_end_slot;
    g_mod_def_size = static_cast<std::uint32_t>(layout.modifier_def_size);

    g_off_owner = static_cast<std::uint32_t>(host.value(sym::regiment_modifier_country, "owner"));
    g_off_category = static_cast<std::uint32_t>(host.value(sym::regiment_modifier_country, "category"));
    g_off_type = static_cast<std::uint32_t>(host.value(sym::regiment_branch, "definition"));
    g_off_branch = static_cast<std::uint32_t>(host.value(sym::regiment_branch, "branch"));
    g_off_reg_id = static_cast<std::uint32_t>(host.value(sym::regiment_identity, "identity"));
    g_off_cat_rhs = static_cast<std::uint32_t>(host.value(sym::read_cat_fields, "rhs"));
    g_off_stored_cat = static_cast<std::uint32_t>(host.value(sym::read_cat_fields, "stored"));
    (void)host.value(sym::read_cat_fields, "effective");

    g_off_provinces = static_cast<std::uint32_t>(layout.root_provinces_begin);
    g_off_provinces_end = static_cast<std::uint32_t>(layout.root_provinces_end);
    g_prov_ptr_shift = static_cast<std::uint32_t>(host.value(sym::province_count, "pointer_shift"));
    g_prov_stride = static_cast<std::uint32_t>(layout.province_stride);
    g_off_prov_array = static_cast<std::uint32_t>(layout.root_province_array);
    g_off_prov_map_data = static_cast<std::uint32_t>(host.value(sym::province_layout, "map_data"));
    g_off_prov_land_flags = static_cast<std::uint32_t>(host.value(sym::province_layout, "flags"));
    g_prov_land_bit = static_cast<std::uint32_t>(host.value(sym::province_layout, "bit"));
    g_off_prov_waste_flags = static_cast<std::uint32_t>(host.value(sym::province_wasteland, "flags"));
    g_prov_waste_bit = static_cast<std::uint32_t>(host.value(sym::province_wasteland, "bit"));
    g_off_prov_owner = static_cast<std::uint32_t>(host.value(sym::country_and_province, "owner"));
    g_off_country_capital = static_cast<std::uint32_t>(host.value(sym::country_and_province, "capital"));
    g_off_country_units = static_cast<std::uint32_t>(host.value(sym::country_unit_list, "units"));
    g_off_army_begin = static_cast<std::uint32_t>(host.value(sym::unit_strength, "begin"));
    g_off_army_end = static_cast<std::uint32_t>(host.value(sym::unit_strength, "end"));
    g_off_pref_a = static_cast<std::uint32_t>(host.value(sym::land_preference_a, "model"));
    g_off_pref_b = static_cast<std::uint32_t>(host.value(sym::land_preference_b, "model"));
    g_off_pref_art = static_cast<std::uint32_t>(host.value(sym::artillery_preference, "model"));
    g_off_count_cat = static_cast<std::uint32_t>(host.value(sym::count_trigger_fields, "category"));
    g_off_count_branch = static_cast<std::uint32_t>(host.value(sym::count_trigger_fields, "branch"));
    g_off_country_mod_cached = static_cast<std::uint32_t>(layout.country_cached_mod);
    g_off_country_mod_total = static_cast<std::uint32_t>(layout.country_mod_total);
    g_off_country_mod_state = static_cast<std::uint32_t>(host.value(sym::recruit_country_modifier_state, "modifiers"));
    g_country_mod_calculating = static_cast<std::uint32_t>(host.value(sym::recruit_country_modifier_state, "calculating"));
    g_off_prov_mod_total = static_cast<std::uint32_t>(layout.province_modifier);
    g_icon_sprite_get_slot = static_cast<std::uint32_t>(host.value(sym::icon_sprite_get, "slot"));
    g_icon_sprite_set_slot = static_cast<std::uint32_t>(host.value(sym::icon_sprite_set, "slot"));

    // Stage 3 verified offsets (macro builder, training queue, country resources & variables)
    g_off_session = static_cast<std::uint32_t>(host.value(sym::session_of_root, "session"));
    g_off_player = static_cast<std::uint32_t>(host.value(sym::player_country, "player"));
    g_off_player_kind = static_cast<std::uint32_t>(host.value(sym::player_country, "player_kind"));
    g_observer_kind = static_cast<std::uint8_t>(host.value(sym::player_country, "observer_kind"));

    g_off_macro_begin = static_cast<std::uint32_t>(host.value(sym::macro_rebuild_fields, "begin"));
    g_off_macro_end = static_cast<std::uint32_t>(host.value(sym::macro_rebuild_fields, "end"));
    g_off_macro_group = static_cast<std::uint32_t>(host.value(sym::macro_window_fields, "group"));
    g_off_macro_parent = static_cast<std::uint32_t>(host.value(sym::macro_window_fields, "parent"));
    g_macro_row_alloc = static_cast<std::uint32_t>(host.value(sym::macro_window_fields, "allocation"));
    g_off_macro_input = static_cast<std::uint32_t>(host.value(sym::macro_input_field, "input"));
    g_off_macro_paint = static_cast<std::uint32_t>(host.value(sym::macro_row_layout, "paint"));
    g_off_macro_entry = static_cast<std::uint32_t>(host.value(sym::macro_row_layout, "entry"));
    g_off_macro_tooltip = static_cast<std::uint32_t>(host.value(sym::macro_tooltip_layout, "tooltip"));
    g_off_macro_paint_win = static_cast<std::uint32_t>(host.value(sym::macro_paint_layout, "window"));
    g_off_macro_textbox_slot = static_cast<std::uint32_t>(host.value(sym::macro_stock_textbox, "lookup"));
    g_off_macro_sel_slot = static_cast<std::uint32_t>(host.value(sym::macro_selection_slot, "slot"));
    g_off_macro_sel_active = static_cast<std::uint32_t>(host.value(sym::macro_selection_fields, "active"));
    g_off_macro_sel_entry = static_cast<std::uint32_t>(host.value(sym::macro_selection_fields, "entry"));
    g_off_cmd_owner = static_cast<std::uint32_t>(host.value(sym::macro_command_owner, "tag"));
    g_off_mc_tooltip_cat = static_cast<std::uint32_t>(host.value(sym::military_queue_tooltip_layout, "offset"));
    g_off_mc_full_cat = static_cast<std::uint32_t>(host.value(sym::military_queue_category, "offset"));
    g_off_prov_constructions = static_cast<std::uint32_t>(host.value(sym::province_construction_list, "head"));
    g_off_con_type = static_cast<std::uint32_t>(host.value(sym::construction_classifier, "type_offset"));
    g_con_type_military = static_cast<std::uint32_t>(host.value(sym::construction_classifier, "military"));
    g_off_con_owner = static_cast<std::uint32_t>(host.value(sym::construction_classifier, "owner"));

    // Country variables & resources (single source of truth in edg::core::g_layout)
    g_off_country_vars = static_cast<std::uint32_t>(layout.country_vars);
    g_off_var_head = static_cast<std::uint32_t>(layout.var_list_head);
    g_off_var_value = static_cast<std::uint32_t>(layout.var_node_value);
    g_off_monarch_power_base = static_cast<std::uint32_t>(layout.country_monarch_power);
    g_off_prestige = static_cast<std::uint32_t>(layout.country_prestige);
    g_off_stability = static_cast<std::uint32_t>(layout.country_stability);
    g_off_legitimacy = static_cast<std::uint32_t>(layout.country_legitimacy);
    g_off_devotion = static_cast<std::uint32_t>(layout.country_devotion);
    g_off_meritocracy = static_cast<std::uint32_t>(layout.country_meritocracy);
    g_off_army_tradition = static_cast<std::uint32_t>(layout.country_army_tradition);
    g_off_navy_tradition = static_cast<std::uint32_t>(layout.country_navy_tradition);
    g_off_corruption = static_cast<std::uint32_t>(layout.country_corruption);
    g_off_war_exhaustion = static_cast<std::uint32_t>(layout.country_war_exhaustion);
    g_off_patriarch_authority = static_cast<std::uint32_t>(layout.country_patriarch_authority);
    g_off_piety = static_cast<std::uint32_t>(layout.country_piety);

    g_modifier_size = static_cast<std::size_t>(host.value(sym::modifier_storage, "size"));
    if (g_modifier_size == 0 || g_modifier_size > kMaxModifierStorage) {
        throw anvil::Error(ANVIL_ERROR_INVALID_ARGUMENT, "edg-special-units: modifier_storage.size out of range");
    }
}

void bind_native_functions(anvil::Host& host) {
    g_static_db = host.function(sym::static_modifier_db);
    g_static_find = host.function(sym::static_modifier_find);
    g_static_add = host.function(sym::modifier_accumulator_add);
    g_flagged_apply = host.function(sym::flagged_modifiers_apply);
    g_modifier_create = host.function(sym::modifier_create);
    g_modifier_destroy = host.function(sym::modifier_destroy);
    g_describe = host.function(sym::modifier_describe);
    g_localise = host.function(sym::localise_text);
    g_line_layout = host.function(sym::tooltip_line_layout);
    g_append = host.function(sym::tooltip_append);
    g_string_destroy = host.function(sym::string_free);
    g_file_open = host.function(sym::file_open_read);
    g_file_length = host.function(sym::file_length);
    g_file_read = host.function(sym::file_read_bytes);
    g_file_close = host.function(sym::file_close);
    g_write_literal = host.function(sym::write_literal);
    g_find_country_tag = host.function(sym::find_country_tag);
    g_spawn_unit = host.function(sym::spawn_unit);
    g_country_mod_refresh = host.function(sym::country_modifier_refresh);
    g_modifier_value = host.function(sym::modifier_value);
    g_country_land_fl = host.function(sym::country_land_force_limit);
    g_allocate_macro_row = host.function(sym::allocate_macro_row);
    g_new_macro_row = host.function(sym::new_macro_row);
    g_adopt_macro_row = host.function(sym::adopt_macro_row);
    g_set_macro_text = host.function(sym::set_macro_text);
    g_write_special_field_name = host.function(sym::write_special_field_name);
}

void install_all_hooks(anvil::Host& host) {
    // Combat modifiers, scoped flag gate, unit/reorg bands, tooltips
    host.hook(g_hook_modifiers, sym::regiment_modifiers, &detour_regiment_modifiers);
    host.hook(g_hook_reader, sym::read_scoped_modifier, &detour_read_scoped);
    host.hook(g_hook_gate, sym::modifier_gate, &detour_gate);
    host.redirect(g_hook_tooltip, sym::panel_tooltip_title, &detour_tooltip_title);
    g_changes.push_back(host.replace_block(sym::panel_band_compare, &on_panel_band));
    g_changes.push_back(host.replace_block(sym::reorg_band_compare, &on_reorg_band));
    g_changes.push_back(host.replace_block(sym::army_band_show, &on_army_band_show));
    g_changes.push_back(host.replace_block(sym::reorg_band_show, &on_reorg_band_show));
    g_changes.push_back(host.replace_block(sym::modifier_affects_only, &on_affects_only));

    // Native save/load `cat=<unit_id>` hooks
    g_changes.push_back(host.replace_block(sym::save_regiment_cat_check, &on_save_regiment_cat_check));
    host.redirect(g_hook_format_cat, sym::format_regiment_cat, &detour_format_regiment_cat);
    host.redirect(g_hook_emit_cat, sym::emit_regiment_cat, &detour_emit_regiment_cat);
    host.hook(g_hook_read_regiment, sym::read_regiment, &detour_read_regiment);

    // Native `num_of_special_units` trigger & `create_unit_forcelimit_percentage` effect hooks
    host.redirect(g_hook_parse_count_cat, sym::parse_count_category, &detour_parse_count_category);
    host.hook(g_hook_count_special, sym::count_special_units, &detour_count_special_units);
    host.redirect(g_hook_parse_flp_cat, sym::parse_create_unit_flp_cat, &detour_parse_flp_category);
    host.redirect(g_hook_spawn_flp, sym::spawn_create_unit_flp, &detour_spawn_flp);

    // Stage 3: Macro Builder dynamic rows, map eligibility, custom costs, and training queue
    host.hook(g_hook_cat_title, sym::category_title, &detour_category_title);
    host.hook(g_hook_macro_rebuild, sym::macro_rebuild_rows, &detour_macro_rebuild_rows);
    host.hook(g_hook_macro_row_update, sym::macro_row_update, &detour_macro_row_update);
    host.hook(g_hook_macro_row_tooltip, sym::macro_row_tooltip, &detour_macro_row_tooltip);
    host.hook(g_hook_macro_recruit, sym::macro_recruit_in_province, &detour_macro_recruit_in_province);
    host.redirect(g_hook_submit_cmd, sym::submit_macro_command, &detour_submit_macro_command);
    host.redirect(g_hook_macro_prov_colour, sym::macro_province_colour, &detour_macro_prov_colour);
    host.redirect(g_hook_macro_subj_colour, sym::macro_subject_province_colour, &detour_macro_subj_colour);
    host.redirect(g_hook_macro_prov_cursor, sym::macro_province_cursor, &detour_macro_prov_cursor);
    host.redirect(g_hook_macro_prov_button, sym::macro_province_button, &detour_macro_prov_button);
    host.hook(g_hook_cmd_copy, sym::build_command_copy, &detour_build_command_copy);
    host.hook(g_hook_cmd_destroy, sym::build_command_destroy, &detour_build_command_destroy);
    host.hook(g_hook_cmd_write, sym::build_command_write, &detour_build_command_write);
    host.hook(g_hook_cmd_read, sym::build_command_read, &detour_build_command_read);
    host.hook(g_hook_cmd_validate, sym::build_command_validate, &detour_build_command_validate);
    host.hook(g_hook_cmd_execute, sym::build_command_execute, &detour_build_command_execute);
    g_changes.push_back(host.replace_block(sym::military_created_by_command, &on_military_created_by_command));
    host.redirect(g_hook_mil_payment, sym::native_military_payment_call, &detour_native_military_payment);
    g_changes.push_back(host.replace_block(sym::recruit_quote_cash_dispatch, &on_recruit_quote_cash_dispatch));
    g_changes.push_back(host.replace_block(sym::military_construction_finished, &on_military_construction_finished));
    g_changes.push_back(host.replace_block(sym::military_queue_title_category, &on_military_queue_title_category));
    host.hook(g_hook_mc_write, sym::military_construction_write, &detour_mc_write);
    host.hook(g_hook_mc_read, sym::military_construction_read, &detour_mc_read);
}

void subscribe_lifecycle_events(anvil::Host& host) {
    host.subscribe(ANVIL_GAME_EVENT_SESSION, [](const void* payload) {
        if (payload == nullptr) return;
        const auto* s = static_cast<const AnvilGameSession*>(payload);
        if (s->size < offsetof(AnvilGameSession, change) + sizeof(s->change)) return;
        if (s->change == ANVIL_GAME_SESSION_ENDED) {
            clear_regiment_instances();
            clear_stage3_maps();
            reset_session_caches();
            anvil::Host{}.info("edg-special-units: session ended; regiment instances, queue maps, and caches cleared");
            return;
        }
        if (s->change != ANVIL_GAME_SESSION_STARTED) return;
        reset_session_caches();
        ensure_definitions();
        prune_dead_regiments();
        std::size_t active_instances = 0;
        {
            std::shared_lock lock(g_regiments_mutex);
            active_instances = g_regiment_instances.size();
        }
        anvil::Host{}.info(
            "edg-special-units: session {} started ({} special unit(s), {} tracked regiment instance(s))",
            s->size >= offsetof(AnvilGameSession, number) + sizeof(s->number) ? s->number : 0,
            g_units.size(), active_instances);
    });

    host.subscribe(ANVIL_GAME_EVENT_MAIN_MENU, []() {
        const auto* game = anvil::Host{}.service<AnvilGameService>(ANVIL_GAME_SERVICE, ANVIL_GAME_SERVICE_VERSION);
        if (game != nullptr && ANVIL_GAME_HAS(game, main_menu) && game->main_menu != nullptr && game->main_menu() != 0) {
            clear_regiment_instances();
            clear_stage3_maps();
            reset_session_caches();
        }
    });

    host.subscribe(ANVIL_EVENT_SUSPENDED, []() {
        g_module_suspended.store(true, std::memory_order_release);
    });

    host.subscribe(ANVIL_EVENT_RESUMED, []() {
        g_module_suspended.store(false, std::memory_order_release);
        reset_session_caches();
        anvil::Host{}.info("edg-expand-core [edg_special_units]: resumed; session caches cleared");
    });
}

}  // namespace

bool init(edg::core::ModuleContext& ctx) {
    auto mod = ctx.open_module("edg_special_units");
    if (!mod) return false;

    anvil::Host& host = *mod;
    g_definition_dir = cfg::special_units_definition_dir.get();
    g_dump = cfg::special_units_dump.get();

    init_verified_offsets(host);
    bind_native_functions(host);
    install_all_hooks(host);
    register_unit_script_effects();
    subscribe_lifecycle_events(host);

    host.info(
        "edg-expand-core [edg_special_units]: initialized (definition_dir=\"{}\", macro_builder=on, native_flp=on, effects=edg_special_units_spawn|edg_special_units_recruit)",
        g_definition_dir);
    return true;
}

}  // namespace edg::special_units

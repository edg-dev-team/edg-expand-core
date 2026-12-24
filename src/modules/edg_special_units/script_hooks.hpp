#pragma once

// Native save/load `cat=<id>` hooks, spawn/recruit script effects & EffectEngine
// registration, localisation helpers, and `num_of_special_units` /
// `create_unit_forcelimit_percentage` hooks for edg_special_units.

#include "modules/edg_special_units/state.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace edg::special_units::detail {

// Native save/load hooks (`cat=<unit_id>`)
void on_save_regiment_cat_check(anvil::Cpu& cpu) noexcept;
std::int32_t detour_format_regiment_cat(std::int32_t category) noexcept;
void detour_emit_regiment_cat(void* writer, std::int32_t token) noexcept;
void detour_read_regiment(void* regiment, void* reader, std::int32_t field) noexcept;

// Preferred unit model lookup (shared with macro builder)
std::uintptr_t preferred_model_for_branch(std::uintptr_t country, std::int32_t want_branch) noexcept;

// Localisation & display-name helpers (shared with macro builder tooltips)
bool should_use_zh() noexcept;
bool localise_key_raw(const char* key, char* out_buf, std::size_t out_cap, std::size_t& out_len) noexcept;
std::string strip_eu4_colour_codes(std::string_view sv);
std::string resolve_localised_utf8(const char* key, bool strip_colours);
std::string unit_display_name(std::string_view unit_id, bool strip_colours);
std::string_view branch_display_name(std::string_view branch_str, bool zh) noexcept;
std::string recruit_resource_display_name(const RecruitCostEntry& cost, bool zh);

// num_of_special_units & create_unit_forcelimit_percentage hooks
std::int32_t detour_parse_count_category(const void* name_std_string) noexcept;
std::int32_t detour_parse_flp_category(const void* name_std_string) noexcept;
void* detour_spawn_flp(void* country, std::int32_t category, const void* definition, void* province, std::int32_t count,
                       bool full_strength, bool costs_manpower) noexcept;
std::int32_t detour_count_special_units(const void* condition, const void* country) noexcept;

// Registers `edg_special_units_spawn` & `edg_special_units_recruit` on core::EffectEngine.
void register_unit_script_effects();

}  // namespace edg::special_units::detail

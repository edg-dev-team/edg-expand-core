#pragma once

// Game memory lookups, regiment instance registry, flagged modifier map,
// estates_preload modifier/cap/license evaluation, Stage 3 command/queue maps,
// and session cache management for edg_special_units.

#include "modules/edg_special_units/state.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace edg::special_units::detail {

// Game memory & lookup helpers
std::uintptr_t country_of(std::uint64_t owner) noexcept;
std::uint64_t find_country_tag_safe(void* table, const char* tag3) noexcept;
std::uintptr_t country_from_tag(const char* tag3) noexcept;
std::uintptr_t province_from_id(std::int32_t id) noexcept;
bool province_is_valid_land(std::uintptr_t province) noexcept;
std::uintptr_t country_from_province(std::uintptr_t province) noexcept;
bool game_string_read(std::uintptr_t string_at, char* buf, std::size_t cap, std::size_t& out_len) noexcept;
bool game_string_is(std::uintptr_t string_at, const char* want, std::size_t want_len) noexcept;
bool definition_name(std::uintptr_t at, char* buf, std::size_t cap) noexcept;
bool country_has_modifier(std::uintptr_t country, const char* want, std::size_t want_len) noexcept;

// Regiment instance map (permanent 64-bit reg_id -> unit_idx)
bool read_regiment_id(std::uintptr_t regiment, std::uint64_t& out_id) noexcept;
std::int32_t lookup_regiment_instance(std::uintptr_t regiment) noexcept;
void set_regiment_instance(std::uint64_t reg_id, std::size_t unit_idx) noexcept;
void erase_regiment_instance(std::uint64_t reg_id) noexcept;
void clear_regiment_instances() noexcept;
void prune_dead_regiments() noexcept;

template <class Fn>
inline void for_each_country_regiment(std::uintptr_t country, Fn&& fn) noexcept {
    if (country < 0x10000) return;
    std::uintptr_t node = 0;
    if (!fast_read(country + g_off_country_units, node) || node < 0x10000) return;
    for (int guard = 0; guard < 8192 && node >= 0x10000; ++guard) {
        std::uintptr_t army = 0;
        if (fast_read(node, army) && army >= 0x10000) {
            std::uintptr_t begin = 0, end = 0;
            if (fast_read(army + g_off_army_begin, begin) && fast_read(army + g_off_army_end, end) && begin >= 0x10000 && end >= begin &&
                (end - begin) <= 4096 * sizeof(std::uintptr_t)) {
                for (std::uintptr_t p = begin; p < end; p += sizeof(std::uintptr_t)) {
                    std::uintptr_t reg = 0;
                    if (fast_read(p, reg) && reg >= 0x10000) fn(reg);
                }
            }
        }
        std::uintptr_t next = 0;
        if (!fast_read(node + kInstanceNext, next) || next == node) break;
        node = next;
    }
}

CachedTypeInfo lookup_type_info(std::uintptr_t type) noexcept;
bool raised_for_regiment(std::uintptr_t regiment, const UnitDefinition& u) noexcept;
std::int32_t match_ours(std::uintptr_t regiment) noexcept;

// Plugin-side flagged modifier definition map & guarded fill
std::int32_t lookup_flagged_unit(void* definition_address) noexcept;
bool own_flagged(void* definition_address) noexcept;
void call_flagged_apply_guarded(void* accumulator, void* country, std::int32_t unit_idx) noexcept;
bool fill_modifier_raw(void* accumulator, std::uintptr_t regiment, std::size_t unit_idx) noexcept;
bool fill_modifier_guarded(void* accumulator, std::uintptr_t regiment, std::size_t unit_idx) noexcept;

// Stage 2: estates_preload modifier lookup & cap/license evaluation
std::int32_t resolve_modifier_id(const std::string& key) noexcept;
void* refresh_country_mod_safe(void* cached) noexcept;
const void* country_modifier_total(std::uintptr_t country) noexcept;
const void* province_modifier_total(std::uintptr_t province) noexcept;
bool read_modifier_milli(const void* mod_total, std::int32_t mod_id, std::int32_t& out_milli) noexcept;
bool read_country_land_fl_milli(std::uintptr_t country, std::int32_t& out_milli) noexcept;
std::int32_t count_country_unit_regiments(std::uintptr_t country, std::size_t unit_idx) noexcept;

// Stage 3: in-flight build commands & training constructions
std::int32_t lookup_command_unit(std::uintptr_t cmd) noexcept;
void set_command_unit(std::uintptr_t cmd, std::size_t unit_idx) noexcept;
void erase_command_unit(std::uintptr_t cmd) noexcept;
std::int32_t lookup_construction_unit(std::uintptr_t con) noexcept;
void set_construction_unit(std::uintptr_t con, std::size_t unit_idx) noexcept;
std::int32_t take_construction_unit(std::uintptr_t con) noexcept;
void clear_stage3_maps() noexcept;
std::int32_t count_country_unit_queued(std::uintptr_t country, std::size_t unit_idx) noexcept;
RecruitAssessment assess_recruitment(std::size_t unit_idx, std::uintptr_t country, std::uintptr_t province) noexcept;

// Session cache reset
void reset_session_caches() noexcept;

}  // namespace edg::special_units::detail

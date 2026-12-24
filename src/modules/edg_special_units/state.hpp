#pragma once

// Internal shared runtime state, verified offsets, Anvil hooks, SEH-isolated
// memory helpers, and UTF-8/path utilities for edg_special_units.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <anvil/anvil.hpp>
#include <anvil/anvil_game.h>
#include <anvil/anvil_panel.h>
#include <anvil/anvil_script.h>

#include "modules/edg_special_units/types.hpp"
#include "settings.gen.hpp"
#include "symbols.gen.hpp"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace edg::special_units::detail {

// Trivially destructible MSVC std::string storage layout (safe inside SEH __try/__finally).
struct GameString {
    alignas(8) std::uint8_t b[0x20] = {};

    void init_empty() noexcept {
        std::memset(b, 0, sizeof b);
        capacity() = 15;
    }
    void* get() noexcept { return b; }
    std::uint64_t& length() noexcept { return *reinterpret_cast<std::uint64_t*>(b + 0x10); }
    std::uint64_t& capacity() noexcept { return *reinterpret_cast<std::uint64_t*>(b + 0x18); }
    std::uint64_t length() const noexcept { return *reinterpret_cast<const std::uint64_t*>(b + 0x10); }
    std::uint64_t capacity() const noexcept { return *reinterpret_cast<const std::uint64_t*>(b + 0x18); }
    const char* data() const noexcept {
        return capacity() < 16 ? reinterpret_cast<const char*>(b) : reinterpret_cast<const char* const*>(b)[0];
    }
};

// ---- plugin configuration & loaded definitions (immutable after call_once) ----
inline std::string g_definition_dir;
inline bool g_dump = false;
inline std::once_flag g_defs_once;
inline std::atomic<bool> g_defs_ready{false};

inline std::vector<UnitDefinition> g_units;
inline std::unordered_map<std::string, std::size_t, TransparentStringHash, std::equal_to<>> g_id_to_unit;
inline std::unordered_map<std::string, std::size_t, TransparentStringHash, std::equal_to<>> g_type_name_to_unit;
inline std::unordered_map<std::string, std::size_t, TransparentStringHash, std::equal_to<>> g_flag_name_to_unit;
inline std::size_t g_max_flag_len = 0;
inline std::uint32_t g_used_bands_mask = 0;
inline std::unique_ptr<std::atomic<std::uintptr_t>[]> g_unit_static_defs;

// ---- runtime caches ----
inline std::shared_mutex g_type_cache_mutex;
inline std::unordered_map<std::uintptr_t, CachedTypeInfo> g_type_cache;

// ---- dynamic modifier key -> engine modifier ID cache (estates_preload keys) ----
inline std::shared_mutex g_mod_id_mutex;
inline std::unordered_map<std::string, std::int32_t, TransparentStringHash, std::equal_to<>> g_mod_id_cache;

// ---- cached stock band sprites for restoration (0 = army panel, 1 = reorg window) ----
inline std::mutex g_band_sprite_mutex;
inline std::string g_stock_band_sprites[2][23];
inline bool g_stock_band_cached[2][23] = {};

// ---- plugin-side regiment instance table: permanent 64-bit reg_id -> unit_idx ----
inline std::shared_mutex g_regiments_mutex;
inline std::unordered_map<std::uint64_t, std::size_t> g_regiment_instances;

// ---- Stage 3: in-flight build command & training construction unit maps ----
inline std::mutex g_commands_mutex;
inline std::unordered_map<std::uintptr_t, std::size_t> g_command_units;

inline std::shared_mutex g_constructions_mutex;
inline std::unordered_map<std::uintptr_t, std::size_t> g_construction_units;

// Pending cat= seen before id= during hand-edited save parsing (same thread).
inline thread_local std::uintptr_t t_pending_reg_ptr = 0;
inline thread_local std::int32_t t_pending_unit_idx = -1;

// Stage 3 per-call context flags (main thread)
inline thread_local bool t_zero_ducats = false;
inline thread_local std::int32_t t_recruiting_unit = -1;
inline thread_local std::int32_t t_executing_cmd_unit = -1;

struct ScopedZeroDucats {
    bool prev;
    explicit ScopedZeroDucats(bool enable) noexcept : prev(t_zero_ducats) { t_zero_ducats = enable; }
    ~ScopedZeroDucats() noexcept { t_zero_ducats = prev; }
};

struct ScopedInt32 {
    std::int32_t& slot;
    std::int32_t prev;
    ScopedInt32(std::int32_t& s, std::int32_t v) noexcept : slot(s), prev(s) { slot = v; }
    ~ScopedInt32() noexcept { slot = prev; }
};

// ---- plugin-side modifier definition flag map (never writes +0x154) ----
inline std::shared_mutex g_flagged_mutex;
inline std::unordered_map<std::uintptr_t, std::size_t> g_flagged_defs;

// ---- current unit during fill_modifier -> own_flagged callback ----
inline thread_local std::int32_t t_active_unit = -1;

// ---- verified game addresses and offsets ----
inline std::uintptr_t g_image = 0;
inline std::uintptr_t g_root_slot = 0;
inline std::uintptr_t g_country_table = 0;
inline std::uintptr_t g_label_format = 0;
inline std::uintptr_t g_mod_defs_begin_slot = 0;
inline std::uintptr_t g_mod_defs_end_slot = 0;
inline std::uint32_t g_mod_def_size = 0x60;

inline std::uint32_t g_off_owner = 0x50;
inline std::uint32_t g_off_category = 0x64;
inline std::uint32_t g_off_stored_cat = 0x60;
inline std::uint32_t g_off_type = 0x20;
inline std::uint32_t g_off_branch = 0x10;
inline std::uint32_t g_off_reg_id = 0x10;
inline std::uint32_t g_off_cat_rhs = 0x440;
inline std::size_t g_modifier_size = 0x178;

inline std::uint32_t g_off_provinces = 0x1c90;
inline std::uint32_t g_off_provinces_end = 0x1c98;
inline std::uint32_t g_prov_ptr_shift = 3;
inline std::uint32_t g_prov_stride = 0x2e10;
inline std::uint32_t g_off_prov_array = 0x1ca8;
inline std::uint32_t g_off_prov_map_data = 0x28;
inline std::uint32_t g_off_prov_land_flags = 0x228;
inline std::uint32_t g_prov_land_bit = 3;
inline std::uint32_t g_off_prov_waste_flags = 0x229;
inline std::uint32_t g_prov_waste_bit = 3;
inline std::uint32_t g_off_prov_owner = 0x468;
inline std::uint32_t g_off_country_capital = 0x14b8;
inline std::uint32_t g_off_country_units = 0xd18;
inline std::uint32_t g_off_army_begin = 0x30;
inline std::uint32_t g_off_army_end = 0x38;
inline std::uint32_t g_off_pref_a = 0xd50;
inline std::uint32_t g_off_pref_b = 0xd48;
inline std::uint32_t g_off_pref_art = 0xd58;
inline std::uint32_t g_off_count_cat = 0x70;
inline std::uint32_t g_off_count_branch = 0x78;
inline std::uint32_t g_off_country_mod_cached = 0x28c0;
inline std::uint32_t g_off_country_mod_total = 0x8;
inline std::uint32_t g_off_country_mod_state = 0x8;
inline std::uint32_t g_country_mod_calculating = 0x1;
inline std::uint32_t g_off_prov_mod_total = 0x998;
inline std::uint32_t g_icon_sprite_get_slot = 0x2b8;
inline std::uint32_t g_icon_sprite_set_slot = 0x2b0;

// Stage 3 offsets (macro builder, training queue, country resources & variables)
inline std::uint32_t g_off_session = 0x1e00;
inline std::uint32_t g_off_player = 0x1e60;
inline std::uint32_t g_off_player_kind = 0x1e66;
inline std::uint8_t g_observer_kind = 0x7;

inline std::uint32_t g_off_macro_begin = 0x80;
inline std::uint32_t g_off_macro_end = 0x88;
inline std::uint32_t g_off_macro_group = 0x70;
inline std::uint32_t g_off_macro_parent = 0x58;
inline std::uint32_t g_macro_row_alloc = 0xe0;
inline std::uint32_t g_off_macro_input = 0x78;
inline std::uint32_t g_off_macro_paint = 0x38;
inline std::uint32_t g_off_macro_entry = 0x60;
inline std::uint32_t g_off_macro_tooltip = 0x50;
inline std::uint32_t g_off_macro_paint_win = 0x8;
inline std::uint32_t g_off_macro_textbox_slot = 0x98;
inline std::uint32_t g_off_macro_sel_slot = 0x178;
inline std::uint32_t g_off_macro_sel_active = 0x48;
inline std::uint32_t g_off_macro_sel_entry = 0x50;
inline std::uint32_t g_off_cmd_owner = 0x50;
inline std::uint32_t g_off_mc_tooltip_cat = 0x98;
inline std::uint32_t g_off_mc_full_cat = 0xa8;
inline std::uint32_t g_off_prov_constructions = 0x4d8;
inline std::uint32_t g_off_con_type = 0x8;
inline std::uint32_t g_con_type_military = 0x28c8;
inline std::uint32_t g_off_con_owner = 0x40;

inline std::uint32_t g_off_country_vars = 0x330;
inline std::uint32_t g_off_var_head = 0x18;
inline std::uint32_t g_off_var_value = 0x30;
inline std::uint32_t g_off_monarch_power_base = 0x260;
inline std::uint32_t g_off_prestige = 0xcf8;
inline std::uint32_t g_off_stability = 0xbd8;
inline std::uint32_t g_off_legitimacy = 0x1090;
inline std::uint32_t g_off_devotion = 0x1430;
inline std::uint32_t g_off_meritocracy = 0x1434;
inline std::uint32_t g_off_army_tradition = 0xe40;
inline std::uint32_t g_off_navy_tradition = 0xe44;
inline std::uint32_t g_off_corruption = 0xed0;
inline std::uint32_t g_off_war_exhaustion = 0xd10;
inline std::uint32_t g_off_patriarch_authority = 0xf88;
inline std::uint32_t g_off_piety = 0xf9c;

inline void* (*g_static_db)() = nullptr;
inline void* (*g_static_find)(void*, const char*) = nullptr;
inline void (*g_static_add)(void*, void*) = nullptr;
inline void (*g_flagged_apply)(void*, void*, void*) = nullptr;
inline void* (*g_modifier_create)(void*) = nullptr;
inline void (*g_modifier_destroy)(void*, std::uint32_t) = nullptr;
inline void* (*g_describe)(const void*, void*, std::int32_t, std::int32_t, bool, std::uint64_t, bool, const void*) = nullptr;
inline void* (*g_localise)(void*, const char*, void*, void*) = nullptr;
inline void* (*g_line_layout)(void*, void*, void*) = nullptr;
inline void (*g_append)(void*, const char*, std::uint64_t) = nullptr;
inline void (*g_string_destroy)(void*) = nullptr;
inline void* (*g_file_open)(const char*) = nullptr;
inline std::int64_t (*g_file_length)(void*) = nullptr;
inline std::int64_t (*g_file_read)(void*, void*, std::uint64_t) = nullptr;
inline std::int32_t (*g_file_close)(void*) = nullptr;
inline void (*g_write_literal)(void*, const char*, bool, bool) = nullptr;
inline std::uint64_t* (*g_find_country_tag)(void*, std::uint64_t*, const char*, bool) = nullptr;
inline void* (*g_spawn_unit)(void*, std::int32_t, const void*, void*, std::int32_t, bool, bool) = nullptr;
inline void* (*g_country_mod_refresh)(void*) = nullptr;
inline std::int32_t* (*g_modifier_value)(const void*, std::int32_t*, std::int32_t) = nullptr;
inline std::int32_t* (*g_country_land_fl)(const void*, std::int32_t*, void*) = nullptr;
inline void* (*g_allocate_macro_row)(std::size_t) = nullptr;
inline void* (*g_new_macro_row)(void*, void*, void*, const void*) = nullptr;
inline void (*g_adopt_macro_row)(void*, void**) = nullptr;
inline void (*g_set_macro_text)(void*, const void*, bool) = nullptr;
inline void (*g_write_special_field_name)(void*, std::int32_t) = nullptr;

// ---- diagnostic counters ----
inline std::atomic<std::uint64_t> g_fills{0};
inline std::atomic<std::uint32_t> g_l_type{0}, g_l_band{0}, g_l_band_gfx{0}, g_l_tooltip{0}, g_l_flag{0}, g_l_affects{0}, g_l_raised{0},
    g_l_lowered{0}, g_l_missing{0}, g_l_error{0}, g_l_save{0}, g_l_load{0}, g_l_macro{0}, g_dumped{0};

// ---- hooks ----
using NativeEligibilityFn = bool(const void*, const void*, const void*, std::int32_t, std::uint8_t, std::uint8_t, const void*, std::uint8_t,
                                 std::uint8_t, std::uint8_t);

inline anvil::HookOf<sym::regiment_modifiers> g_hook_modifiers;
inline anvil::HookOf<sym::read_scoped_modifier> g_hook_reader;
inline anvil::HookOf<sym::modifier_gate> g_hook_gate;
inline anvil::HookOf<sym::read_regiment> g_hook_read_regiment;
inline anvil::HookOf<sym::count_special_units> g_hook_count_special;
inline anvil::HookOf<sym::category_title> g_hook_cat_title;
inline anvil::HookOf<sym::macro_rebuild_rows> g_hook_macro_rebuild;
inline anvil::HookOf<sym::macro_row_update> g_hook_macro_row_update;
inline anvil::HookOf<sym::macro_row_tooltip> g_hook_macro_row_tooltip;
inline anvil::HookOf<sym::macro_recruit_in_province> g_hook_macro_recruit;
inline anvil::HookOf<sym::build_command_destroy> g_hook_cmd_destroy;
inline anvil::HookOf<sym::build_command_validate> g_hook_cmd_validate;
inline anvil::HookOf<sym::build_command_execute> g_hook_cmd_execute;
inline anvil::HookOf<sym::build_command_copy> g_hook_cmd_copy;
inline anvil::HookOf<sym::build_command_write> g_hook_cmd_write;
inline anvil::HookOf<sym::build_command_read> g_hook_cmd_read;
inline anvil::HookOf<sym::military_construction_read> g_hook_mc_read;
inline anvil::HookOf<sym::military_construction_write> g_hook_mc_write;
inline anvil::FunctionHook<void*(const void*, void*)> g_hook_tooltip;
inline anvil::FunctionHook<std::int32_t(std::int32_t)> g_hook_format_cat;
inline anvil::FunctionHook<void(void*, std::int32_t)> g_hook_emit_cat;
inline anvil::FunctionHook<std::int32_t(const void*)> g_hook_parse_count_cat;
inline anvil::FunctionHook<std::int32_t(const void*)> g_hook_parse_flp_cat;
inline anvil::FunctionHook<void*(void*, std::int32_t, const void*, void*, std::int32_t, bool, bool)> g_hook_spawn_flp;
inline anvil::FunctionHook<bool(void*, void**)> g_hook_submit_cmd;
inline anvil::FunctionHook<NativeEligibilityFn> g_hook_macro_prov_colour;
inline anvil::FunctionHook<NativeEligibilityFn> g_hook_macro_subj_colour;
inline anvil::FunctionHook<NativeEligibilityFn> g_hook_macro_prov_cursor;
inline anvil::FunctionHook<NativeEligibilityFn> g_hook_macro_prov_button;
inline anvil::FunctionHook<void(void*, std::int32_t)> g_hook_mil_payment;

// Process-lifetime replace_block handles and per-module suspension flag.
inline std::vector<anvil::Change> g_changes;
inline std::atomic<bool> g_module_suspended{false};

// ---- guarded memory helpers (pure POD: safe with MSVC SEH) ----
inline bool copy_memory(std::uintptr_t at, void* out, std::size_t n) noexcept {
    if (at < 0x10000) return false;
    __try {
        std::memcpy(out, reinterpret_cast<const void*>(at), n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

template <class T>
inline bool fast_read(std::uintptr_t at, T& out) noexcept {
    return copy_memory(at, &out, sizeof(T));
}

inline bool write_memory(std::uintptr_t at, const void* src, std::size_t n) noexcept {
    if (at < 0x10000) return false;
    __try {
        std::memcpy(reinterpret_cast<void*>(at), src, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

template <class T>
inline bool fast_write(std::uintptr_t at, const T& val) noexcept {
    return write_memory(at, &val, sizeof(T));
}

inline bool read_cstr_prefix(std::uintptr_t at, char* out, std::size_t max_bytes, std::size_t& out_len) noexcept {
    if (at < 0x10000 || max_bytes == 0) return false;
    if (copy_memory(at, out, max_bytes)) {
        for (std::size_t i = 0; i < max_bytes; ++i) {
            if (out[i] == '\0') {
                out_len = i;
                return true;
            }
        }
        return false;
    }
    for (std::size_t i = 0; i < max_bytes; ++i) {
        if (!fast_read(at + i, out[i])) return false;
        if (out[i] == '\0') {
            out_len = i;
            return true;
        }
    }
    return false;
}

inline bool first(std::atomic<std::uint32_t>& counter, std::uint32_t limit) noexcept {
    return counter.fetch_add(1, std::memory_order_relaxed) < limit;
}

// ---- UTF-8 / path helpers (delegated to edg::core::text_utils) ----
using edg::core::ascii_lower;
using edg::core::iequals_ascii;
using edg::core::path_from_utf8;

inline std::string utf8_from_path(const std::filesystem::path& p) {
    return edg::core::utf8_from_path(p, true);
}

inline std::string trim_ascii(std::string_view s) {
    return edg::core::trim_ascii_copy(s);
}

inline std::string normalize_rel_dir(std::string dir) {
    std::replace(dir.begin(), dir.end(), '\\', '/');
    while (!dir.empty() && dir.front() == '/') dir.erase(dir.begin());
    while (!dir.empty() && dir.back() == '/') dir.pop_back();
    return dir;
}

}  // namespace edg::special_units::detail

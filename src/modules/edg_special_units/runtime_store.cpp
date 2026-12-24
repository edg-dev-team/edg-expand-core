#include "modules/edg_special_units/runtime_store.hpp"

#include "modules/edg_special_units/definitions.hpp"

#include <algorithm>
#include <unordered_set>

namespace edg::special_units::detail {

// ---- game memory & lookup helpers ----
std::uintptr_t country_of(std::uint64_t owner) noexcept {
    std::uintptr_t table = 0, countries = 0, country = 0;
    if (g_country_table == 0 || !fast_read(g_country_table, table) || table < 0x10000) return 0;
    if (!fast_read(table + 0x118, countries) || countries < 0x10000) return 0;
    const std::int16_t signed_index = static_cast<std::int16_t>(static_cast<std::uint16_t>(owner >> 32));
    if (signed_index < 0 || signed_index > 8192) return 0;
    const std::uint64_t index = static_cast<std::uint64_t>(signed_index);
    if (!fast_read(countries + index * 8, country) || country < 0x10000) return 0;
    return country;
}

std::uint64_t find_country_tag_safe(void* table, const char* tag3) noexcept {
    if (table == nullptr || tag3 == nullptr || g_find_country_tag == nullptr) return 0;
    std::uint64_t out = 0;
    __try {
        (void)g_find_country_tag(table, &out, tag3, true);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out = 0;
    }
    return out;
}

std::uintptr_t country_from_tag(const char* tag3) noexcept {
    if (tag3 == nullptr || tag3[0] == '\0' || g_country_table == 0) return 0;
    std::uintptr_t table = 0;
    if (!fast_read(g_country_table, table) || table < 0x10000) return 0;
    const std::uint64_t tag = find_country_tag_safe(reinterpret_cast<void*>(table), tag3);
    return tag != 0 ? country_of(tag) : 0;
}

std::uintptr_t province_from_id(std::int32_t id) noexcept {
    if (id <= 0 || g_root_slot == 0) return 0;
    std::uintptr_t root = 0, begin = 0, end = 0, array = 0;
    if (!fast_read(g_root_slot, root) || root < 0x10000) return 0;
    if (!fast_read(root + g_off_provinces, begin) || !fast_read(root + g_off_provinces_end, end) || end <= begin) return 0;
    const std::uint64_t limit = (end - begin) >> g_prov_ptr_shift;
    if (static_cast<std::uint64_t>(id) >= limit) return 0;
    if (!fast_read(root + g_off_prov_array, array) || array < 0x10000) return 0;
    return array + static_cast<std::uintptr_t>(id) * static_cast<std::uintptr_t>(g_prov_stride);
}

bool province_is_valid_land(std::uintptr_t province) noexcept {
    std::uintptr_t map_data = 0;
    std::uint8_t land_flags = 0, waste_flags = 0;
    if (province < 0x10000 || !fast_read(province + g_off_prov_map_data, map_data) || map_data < 0x10000) return false;
    if (!fast_read(map_data + g_off_prov_land_flags, land_flags)) return false;
    if (!fast_read(map_data + g_off_prov_waste_flags, waste_flags)) return false;
    const bool is_land = ((land_flags >> g_prov_land_bit) & 1u) != 0;
    const bool is_wasteland = ((waste_flags >> g_prov_waste_bit) & 1u) != 0;
    return is_land && !is_wasteland;
}

std::uintptr_t country_from_province(std::uintptr_t province) noexcept {
    std::uint64_t owner = 0;
    if (province < 0x10000 || !fast_read(province + g_off_prov_owner, owner)) return 0;
    return country_of(owner);
}

bool game_string_read(std::uintptr_t string_at, char* buf, std::size_t cap, std::size_t& out_len) noexcept {
    std::uint64_t len = 0;
    if (!fast_read(string_at + 0x10, len) || len == 0 || len >= cap) return false;
    std::uintptr_t at = string_at;
    if (len >= 16 && !fast_read(string_at, at)) return false;
    if (at < 0x10000 || !copy_memory(at, buf, static_cast<std::size_t>(len))) return false;
    buf[len] = '\0';
    out_len = static_cast<std::size_t>(len);
    return true;
}

bool game_string_is(std::uintptr_t string_at, const char* want, std::size_t want_len) noexcept {
    std::uint64_t len = 0;
    char buf[256] = {};
    if (want_len == 0 || want_len >= sizeof buf || !fast_read(string_at + 0x10, len) || len != want_len) return false;
    std::uintptr_t at = string_at;
    if (len >= 16 && !fast_read(string_at, at)) return false;
    return at >= 0x10000 && copy_memory(at, buf, static_cast<std::size_t>(len)) && std::memcmp(buf, want, want_len) == 0;
}

bool definition_name(std::uintptr_t at, char* buf, std::size_t cap) noexcept {
    std::size_t len = 0;
    return game_string_read(at + kNameOffset, buf, cap, len);
}

bool country_has_modifier(std::uintptr_t country, const char* want, std::size_t want_len) noexcept {
    std::uintptr_t node = 0, instance = 0, definition = 0;
    std::int32_t count = 0;
    if (country == 0 || !fast_read(country + kCountryModifiers, node) || node < 0x10000) return false;
    if (!fast_read(country + kCountryModifierCount, count) || count <= 0) return false;
    if (count > 4096) count = 4096;
    for (std::int32_t i = 0; i < count && node >= 0x10000; ++i) {
        if (fast_read(node, instance) && instance >= 0x10000 && fast_read(instance + kInstanceDefinition, definition) &&
            game_string_is(definition + kNameOffset, want, want_len)) {
            return true;
        }
        if (!fast_read(node + kInstanceNext, node)) break;
    }
    return false;
}

// ---- regiment instance map (permanent 64-bit reg_id -> unit_idx) ----
bool read_regiment_id(std::uintptr_t regiment, std::uint64_t& out_id) noexcept {
    out_id = 0;
    return regiment >= 0x10000 && fast_read(regiment + g_off_reg_id, out_id) && out_id != 0;
}

std::int32_t lookup_regiment_instance(std::uintptr_t regiment) noexcept {
    std::uint64_t reg_id = 0;
    if (!read_regiment_id(regiment, reg_id)) return -1;
    std::shared_lock lock(g_regiments_mutex);
    const auto it = g_regiment_instances.find(reg_id);
    return it != g_regiment_instances.end() ? static_cast<std::int32_t>(it->second) : -1;
}

void set_regiment_instance(std::uint64_t reg_id, std::size_t unit_idx) noexcept {
    if (reg_id == 0) return;
    try {
        std::unique_lock lock(g_regiments_mutex);
        g_regiment_instances[reg_id] = unit_idx;
    } catch (...) {
    }
}

void erase_regiment_instance(std::uint64_t reg_id) noexcept {
    if (reg_id == 0) return;
    try {
        std::unique_lock lock(g_regiments_mutex);
        g_regiment_instances.erase(reg_id);
    } catch (...) {
    }
}

void clear_regiment_instances() noexcept {
    try {
        std::unique_lock lock(g_regiments_mutex);
        g_regiment_instances.clear();
    } catch (...) {
    }
}

void prune_dead_regiments() noexcept {
    try {
        {
            std::shared_lock lock(g_regiments_mutex);
            if (g_regiment_instances.empty()) return;
        }
        std::uintptr_t table = 0, countries = 0;
        if (g_country_table == 0 || !fast_read(g_country_table, table) || table < 0x10000) return;
        if (!fast_read(table + 0x118, countries) || countries < 0x10000) return;

        std::unordered_set<std::uint64_t> live;
        for (std::uint64_t idx = 0; idx < 4096; ++idx) {
            std::uintptr_t c = 0;
            if (!fast_read(countries + idx * 8, c) || c < 0x10000) continue;
            for_each_country_regiment(c, [&](std::uintptr_t reg) noexcept {
                std::uint64_t rid = 0;
                if (read_regiment_id(reg, rid)) live.insert(rid);
            });
        }
        if (live.empty()) return;  // world not populated yet; avoid accidental wipe

        std::size_t removed = 0;
        {
            std::unique_lock lock(g_regiments_mutex);
            for (auto it = g_regiment_instances.begin(); it != g_regiment_instances.end();) {
                if (live.find(it->first) == live.end()) {
                    it = g_regiment_instances.erase(it);
                    ++removed;
                } else {
                    ++it;
                }
            }
        }
        if (removed > 0) {
            anvil::Host{}.info("edg-special-units: pruned {} dead/stale regiment instance(s)", removed);
        }
    } catch (...) {
    }
}

CachedTypeInfo lookup_type_info(std::uintptr_t type) noexcept {
    {
        std::shared_lock lock(g_type_cache_mutex);
        const auto it = g_type_cache.find(type);
        if (it != g_type_cache.end()) return it->second;
    }

    CachedTypeInfo info;
    std::int32_t b = -1;
    if (fast_read(type + g_off_branch, b) && b >= 0 && b < 7) info.branch = b;

    if (!g_type_name_to_unit.empty()) {
        char key_buf[256] = {};
        std::size_t key_len = 0;
        if (game_string_read(type + kTypeKey, key_buf, sizeof key_buf, key_len)) {
            const auto it = g_type_name_to_unit.find(std::string_view(key_buf, key_len));
            if (it != g_type_name_to_unit.end()) info.exact_unit_idx = static_cast<std::int32_t>(it->second);
        }
    }

    try {
        std::unique_lock lock(g_type_cache_mutex);
        g_type_cache[type] = info;
    } catch (...) {
    }
    return info;
}

bool raised_for_regiment(std::uintptr_t regiment, const UnitDefinition& u) noexcept {
    if (u.unlock_modifier.empty()) return true;
    std::uint64_t owner = 0;
    const std::uintptr_t country = fast_read(regiment + g_off_owner, owner) ? country_of(owner) : 0;
    const bool yes = country_has_modifier(country, u.unlock_modifier.c_str(), u.unlock_modifier.size());
    if (yes) {
        if (first(g_l_raised, 4)) {
            anvil::Host{}.info("edg-special-units: unit \"{}\" raised for country {:#x} (holds \"{}\", regiment {:#x})", u.id, country,
                               u.unlock_modifier, regiment);
        }
    } else if (first(g_l_lowered, 4)) {
        anvil::Host{}.info("edg-special-units: regiment {:#x} of unit \"{}\" is ordinary (country {:#x} lacks \"{}\")", regiment, u.id, country,
                           u.unlock_modifier);
    }
    return yes;
}

// Returns the matched special unit index, or -1 if ordinary.
// Ordinary infantry/cavalry/artillery are NEVER matched unless either:
//   1. The regiment's permanent ID is registered in g_regiment_instances (spawned
//      via edg_special_units_spawn or loaded via cat=<id>), OR
//   2. Its unit_type explicitly appears in a unit's optional `unit_types` list.
// Always enforces category == 0 (normal) to protect vanilla special units.
std::int32_t match_ours(std::uintptr_t regiment) noexcept {
    ensure_definitions();
    if (regiment < 0x10000 || g_units.empty()) return -1;

    std::int32_t cat = -1;
    if (!fast_read(regiment + g_off_category, cat) || cat != 0) return -1;

    std::int32_t matched = lookup_regiment_instance(regiment);
    if (matched < 0 && !g_type_name_to_unit.empty()) {
        std::uintptr_t type = 0;
        if (fast_read(regiment + g_off_type, type) && type >= 0x10000) {
            matched = lookup_type_info(type).exact_unit_idx;
        }
    }
    if (matched < 0 || static_cast<std::size_t>(matched) >= g_units.size()) return -1;

    const UnitDefinition& u = g_units[static_cast<std::size_t>(matched)];
    if (!raised_for_regiment(regiment, u)) return -1;

    if (first(g_l_type, 8)) {
        std::uint64_t rid = 0;
        (void)read_regiment_id(regiment, rid);
        anvil::Host{}.info("edg-special-units: matched regiment {:#x} (id {:#x}) as unit \"{}\"", regiment, rid, u.id);
    }
    if (g_dump && first(g_dumped, 64)) {
        anvil::Host{}.info("edg-special-units: [dump] regiment {:#x} -> unit \"{}\"", regiment, u.id);
    }
    return matched;
}

// ---- plugin-side flagged modifier definition map ----
std::int32_t lookup_flagged_unit(void* definition_address) noexcept {
    if (definition_address == nullptr) return -1;
    const std::uintptr_t addr = reinterpret_cast<std::uintptr_t>(definition_address);
    std::shared_lock lock(g_flagged_mutex);
    const auto it = g_flagged_defs.find(addr);
    return it != g_flagged_defs.end() ? static_cast<std::int32_t>(it->second) : -1;
}

bool own_flagged(void* definition_address) noexcept {
    const std::int32_t active = t_active_unit;
    return active >= 0 && lookup_flagged_unit(definition_address) == active;
}

void call_flagged_apply_guarded(void* accumulator, void* country, std::int32_t unit_idx) noexcept {
    const std::int32_t prev = t_active_unit;
    __try {
        t_active_unit = unit_idx;
        g_flagged_apply(accumulator, country, reinterpret_cast<void*>(&own_flagged));
    } __finally {
        t_active_unit = prev;
    }
}

bool fill_modifier_raw(void* accumulator, std::uintptr_t regiment, std::size_t unit_idx) noexcept {
    const UnitDefinition& u = g_units[unit_idx];
    if (!u.static_modifier.empty() && g_static_find != nullptr && g_static_add != nullptr && g_static_db != nullptr && g_unit_static_defs) {
        std::uintptr_t found = g_unit_static_defs[unit_idx].load(std::memory_order_acquire);
        if (found == 0) {
            void* db = g_static_db();
            void* def = db != nullptr ? g_static_find(db, u.static_modifier.c_str()) : nullptr;
            if (def != nullptr) {
                found = reinterpret_cast<std::uintptr_t>(def);
                g_unit_static_defs[unit_idx].store(found, std::memory_order_release);
            } else if (first(g_l_missing, 8)) {
                anvil::Host{}.warn("edg-special-units: unit \"{}\" static modifier \"{}\" not found in game database", u.id, u.static_modifier);
            }
        }
        if (found != 0) g_static_add(accumulator, reinterpret_cast<void*>(found));
    }
    std::uint64_t owner = 0;
    if (g_flagged_apply != nullptr && fast_read(regiment + g_off_owner, owner)) {
        const std::uintptr_t country = country_of(owner);
        if (country != 0) call_flagged_apply_guarded(accumulator, reinterpret_cast<void*>(country), static_cast<std::int32_t>(unit_idx));
    }
    return true;
}

bool fill_modifier_guarded(void* accumulator, std::uintptr_t regiment, std::size_t unit_idx) noexcept {
    __try {
        return fill_modifier_raw(accumulator, regiment, unit_idx);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// ---- Stage 2: dynamic estates_preload modifier lookup & cap/license evaluation ----
std::int32_t resolve_modifier_id(const std::string& key) noexcept {
    if (key.empty() || g_mod_defs_begin_slot == 0 || g_mod_defs_end_slot == 0 || g_mod_def_size < 0x20) return -1;
    {
        std::shared_lock lock(g_mod_id_mutex);
        const auto it = g_mod_id_cache.find(key);
        if (it != g_mod_id_cache.end()) return it->second;
    }

    std::uintptr_t begin = 0, end = 0;
    if (!fast_read(g_mod_defs_begin_slot, begin) || !fast_read(g_mod_defs_end_slot, end)) return -1;
    if (begin < 0x10000 || end <= begin) return -1;
    const std::uint64_t bytes = end - begin;
    const std::uint64_t count = bytes / g_mod_def_size;
    if (count == 0 || count > 16384) return -1;

    std::int32_t found = -1;
    char buf[256] = {};
    for (std::uint64_t idx = 0; idx < count; ++idx) {
        std::size_t len = 0;
        const std::uintptr_t entry = begin + idx * g_mod_def_size;
        if (game_string_read(entry, buf, sizeof buf, len) && iequals_ascii(std::string_view(buf, len), key)) {
            found = static_cast<std::int32_t>(idx);
            break;
        }
    }

    try {
        std::unique_lock lock(g_mod_id_mutex);
        g_mod_id_cache[key] = found;
    } catch (...) {
    }
    if (found < 0 && first(g_l_missing, 8)) {
        anvil::Host{}.warn("edg-special-units: modifier key \"{}\" not found in EU4 modifier definitions (check common/estates_preload/)", key);
    }
    return found;
}

void* refresh_country_mod_safe(void* cached) noexcept {
    if (cached == nullptr || g_country_mod_refresh == nullptr) return nullptr;
    __try {
        return g_country_mod_refresh(cached);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

const void* country_modifier_total(std::uintptr_t country) noexcept {
    if (country < 0x10000) return nullptr;
    const std::uintptr_t cached = country + g_off_country_mod_cached;
    if (void* state_ptr = refresh_country_mod_safe(reinterpret_cast<void*>(cached))) {
        return reinterpret_cast<const void*>(reinterpret_cast<std::uintptr_t>(state_ptr) + g_off_country_mod_total);
    }
    std::uint32_t state = g_country_mod_calculating;
    if (fast_read(cached + g_off_country_mod_state, state) && state != g_country_mod_calculating) {
        return reinterpret_cast<const void*>(cached + g_off_country_mod_state + g_off_country_mod_total);
    }
    return nullptr;
}

const void* province_modifier_total(std::uintptr_t province) noexcept {
    if (province < 0x10000) return nullptr;
    return reinterpret_cast<const void*>(province + g_off_prov_mod_total);
}

bool read_modifier_milli(const void* mod_total, std::int32_t mod_id, std::int32_t& out_milli) noexcept {
    out_milli = 0;
    if (mod_total == nullptr || mod_id < 0 || g_modifier_value == nullptr) return false;
    __try {
        (void)g_modifier_value(mod_total, &out_milli, mod_id);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_milli = 0;
        return false;
    }
}

bool read_country_land_fl_milli(std::uintptr_t country, std::int32_t& out_milli) noexcept {
    out_milli = 0;
    if (country < 0x10000 || g_country_land_fl == nullptr) return false;
    __try {
        (void)g_country_land_fl(reinterpret_cast<const void*>(country), &out_milli, nullptr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_milli = 0;
        return false;
    }
}

std::int32_t count_country_unit_regiments(std::uintptr_t country, std::size_t unit_idx) noexcept {
    std::int32_t total = 0;
    const std::int32_t target = static_cast<std::int32_t>(unit_idx);
    for_each_country_regiment(country, [&](std::uintptr_t reg) noexcept {
        std::int32_t rcat = -1;
        if (!fast_read(reg + g_off_category, rcat) || rcat != 0) return;
        std::int32_t matched = lookup_regiment_instance(reg);
        if (matched < 0 && !g_type_name_to_unit.empty()) {
            std::uintptr_t type = 0;
            if (fast_read(reg + g_off_type, type) && type >= 0x10000) matched = lookup_type_info(type).exact_unit_idx;
        }
        if (matched == target) ++total;
    });
    return total;
}

// ---- Stage 3: in-flight build commands & training constructions ----
std::int32_t lookup_command_unit(std::uintptr_t cmd) noexcept {
    if (cmd < 0x10000) return -1;
    std::lock_guard lock(g_commands_mutex);
    const auto it = g_command_units.find(cmd);
    return it != g_command_units.end() ? static_cast<std::int32_t>(it->second) : -1;
}

void set_command_unit(std::uintptr_t cmd, std::size_t unit_idx) noexcept {
    if (cmd < 0x10000) return;
    try {
        std::lock_guard lock(g_commands_mutex);
        g_command_units[cmd] = unit_idx;
    } catch (...) {
    }
}

void erase_command_unit(std::uintptr_t cmd) noexcept {
    if (cmd < 0x10000) return;
    try {
        std::lock_guard lock(g_commands_mutex);
        g_command_units.erase(cmd);
    } catch (...) {
    }
}

std::int32_t lookup_construction_unit(std::uintptr_t con) noexcept {
    if (con < 0x10000) return -1;
    std::shared_lock lock(g_constructions_mutex);
    const auto it = g_construction_units.find(con);
    return it != g_construction_units.end() ? static_cast<std::int32_t>(it->second) : -1;
}

void set_construction_unit(std::uintptr_t con, std::size_t unit_idx) noexcept {
    if (con < 0x10000) return;
    try {
        std::unique_lock lock(g_constructions_mutex);
        g_construction_units[con] = unit_idx;
    } catch (...) {
    }
}

std::int32_t take_construction_unit(std::uintptr_t con) noexcept {
    if (con < 0x10000) return -1;
    try {
        std::unique_lock lock(g_constructions_mutex);
        const auto it = g_construction_units.find(con);
        if (it == g_construction_units.end()) return -1;
        const std::int32_t idx = static_cast<std::int32_t>(it->second);
        g_construction_units.erase(it);
        return idx;
    } catch (...) {
        return -1;
    }
}

void clear_stage3_maps() noexcept {
    try {
        std::lock_guard lock(g_commands_mutex);
        g_command_units.clear();
    } catch (...) {
    }
    try {
        std::unique_lock lock(g_constructions_mutex);
        g_construction_units.clear();
    } catch (...) {
    }
}

std::int32_t count_country_unit_queued(std::uintptr_t country, std::size_t unit_idx) noexcept {
    if (country < 0x10000 || g_root_slot == 0) return 0;
    {
        std::shared_lock lock(g_constructions_mutex);
        if (g_construction_units.empty()) return 0;
    }
    std::uintptr_t root = 0, begin = 0, end = 0, prov_array = 0;
    if (!fast_read(g_root_slot, root) || root < 0x10000) return 0;
    if (!fast_read(root + g_off_provinces, begin) || !fast_read(root + g_off_provinces_end, end) || end <= begin) return 0;
    if (!fast_read(root + g_off_prov_array, prov_array) || prov_array < 0x10000) return 0;
    const std::uint64_t limit = std::min<std::uint64_t>((end - begin) >> g_prov_ptr_shift, 16384u);

    std::int32_t queued = 0;
    const std::int32_t target = static_cast<std::int32_t>(unit_idx);
    for (std::uint64_t id = 1; id < limit; ++id) {
        const std::uintptr_t prov = prov_array + static_cast<std::uintptr_t>(id) * static_cast<std::uintptr_t>(g_prov_stride);
        std::uintptr_t node = 0;
        if (!fast_read(prov + g_off_prov_constructions, node) || node < 0x10000) continue;
        for (int guard = 0; guard < 128 && node >= 0x10000; ++guard) {
            std::uintptr_t con = 0;
            if (fast_read(node, con) && con >= 0x10000) {
                std::uint32_t ctype = 0;
                if (fast_read(con + g_off_con_type, ctype) && ctype == g_con_type_military) {
                    std::uint64_t owner_tag = 0;
                    if (fast_read(con + g_off_con_owner, owner_tag) && country_of(owner_tag) == country &&
                        lookup_construction_unit(con) == target) {
                        ++queued;
                    }
                }
            }
            std::uintptr_t next = 0;
            if (!fast_read(node + 0x10, next) || next == node) break;
            node = next;
        }
    }
    return queued;
}

RecruitAssessment assess_recruitment(std::size_t unit_idx, std::uintptr_t country, std::uintptr_t province) noexcept {
    RecruitAssessment a;
    if (unit_idx >= g_units.size() || country < 0x10000) return a;
    const UnitDefinition& u = g_units[unit_idx];
    a.active = count_country_unit_regiments(country, unit_idx);
    a.queued = count_country_unit_queued(country, unit_idx);

    const void* c_total = country_modifier_total(country);
    if (!u.allow_country_modifier.empty()) {
        std::int32_t val = 0;
        const std::int32_t mid = resolve_modifier_id(u.allow_country_modifier);
        a.country_allowed = (mid >= 0 && read_modifier_milli(c_total, mid, val) && val > 0);
    }

    if (!u.allow_province_modifier.empty()) {
        std::int32_t val = 0;
        const std::int32_t mid = resolve_modifier_id(u.allow_province_modifier);
        const void* p_total = province_modifier_total(province);
        a.province_allowed = (mid >= 0 && read_modifier_milli(p_total, mid, val) && val > 0);
    }

    if (u.has_cap_modifiers()) {
        a.has_cap = true;
        std::int32_t cap_milli = 0;
        std::int32_t frac_milli = 0;
        std::int32_t fl_milli = 0;
        if (!u.capacity_modifier.empty()) {
            const std::int32_t mid = resolve_modifier_id(u.capacity_modifier);
            if (mid >= 0) (void)read_modifier_milli(c_total, mid, cap_milli);
        }
        if (!u.force_limit_fraction_modifier.empty()) {
            const std::int32_t mid = resolve_modifier_id(u.force_limit_fraction_modifier);
            if (mid >= 0 && read_modifier_milli(c_total, mid, frac_milli) && frac_milli != 0) {
                (void)read_country_land_fl_milli(country, fl_milli);
            }
        }
        const std::int64_t total_micro =
            static_cast<std::int64_t>(cap_milli) * 1000 + static_cast<std::int64_t>(fl_milli) * static_cast<std::int64_t>(frac_milli);
        a.cap = total_micro <= 0 ? 0 : static_cast<std::int32_t>(total_micro / 1000000);
        a.remaining = std::max<std::int32_t>(0, a.cap - (a.active + a.queued));
    }
    return a;
}

void reset_session_caches() noexcept {
    try {
        std::unique_lock lock(g_type_cache_mutex);
        g_type_cache.clear();
    } catch (...) {
    }
    try {
        std::unique_lock lock(g_mod_id_mutex);
        g_mod_id_cache.clear();
    } catch (...) {
    }
    if (g_unit_static_defs) {
        for (std::size_t i = 0; i < g_units.size(); ++i) g_unit_static_defs[i].store(0, std::memory_order_release);
    }
    for (std::atomic<std::uint32_t>* c : {&g_l_type, &g_l_band, &g_l_band_gfx, &g_l_tooltip, &g_l_flag, &g_l_affects, &g_l_raised, &g_l_lowered,
                                          &g_l_missing, &g_l_error, &g_l_save, &g_l_load, &g_l_macro, &g_dumped}) {
        c->store(0, std::memory_order_relaxed);
    }
}

}  // namespace edg::special_units::detail

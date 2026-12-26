#include "modules/edg_special_units/script_hooks.hpp"

#include "core/effect_engine.hpp"
#include "core/localisation.hpp"
#include "modules/edg_special_units/definitions.hpp"
#include "modules/edg_special_units/runtime_store.hpp"

#include <algorithm>
#include <cstdio>
#include <unordered_set>

namespace edg::special_units::detail {

// ---- native save/load hooks (`cat=<unit_id>`, zero +0x60/+0x64 mutation) ----
void on_save_regiment_cat_check(anvil::Cpu& cpu) noexcept {
    ensure_definitions();
    std::int32_t stored = 0;
    (void)fast_read(cpu.rsi + g_off_stored_cat, stored);
    if (stored == 0) {
        const std::int32_t unit_idx = lookup_regiment_instance(cpu.rsi);
        if (unit_idx >= 0 && static_cast<std::size_t>(unit_idx) < g_units.size()) {
            stored = kCustomCatBase + unit_idx;
            if (first(g_l_save, 8)) {
                anvil::Host{}.info("edg-special-units: saving regiment {:#x} as cat={}", cpu.rsi, g_units[static_cast<std::size_t>(unit_idx)].id);
            }
        }
    }
    cpu.rbx = static_cast<std::uint64_t>(static_cast<std::uint32_t>(stored));
    cpu.rip = g_image + (stored != 0 ? 0xADCAE3 : 0xADCB09);
}

std::int32_t detour_format_regiment_cat(std::int32_t category) noexcept {
    if (category >= kCustomCatBase && static_cast<std::size_t>(category - kCustomCatBase) < g_units.size()) {
        return category;
    }
    return g_hook_format_cat.next(category);
}

void detour_emit_regiment_cat(void* writer, std::int32_t token) noexcept {
    if (token >= kCustomCatBase && static_cast<std::size_t>(token - kCustomCatBase) < g_units.size()) {
        const std::size_t idx = static_cast<std::size_t>(token - kCustomCatBase);
        if (g_write_literal != nullptr && writer != nullptr) {
            g_write_literal(writer, g_units[idx].id.c_str(), true, false);
            return;
        }
    }
    g_hook_emit_cat.next(writer, token);
}

void detour_read_regiment(void* regiment, void* reader, std::int32_t field) noexcept {
    const std::uintptr_t reg_addr = reinterpret_cast<std::uintptr_t>(regiment);
    if (field == kFieldRegimentId) {
        g_hook_read_regiment.next(regiment, reader, field);
        std::uint64_t reg_id = 0;
        if (read_regiment_id(reg_addr, reg_id)) {
            if (t_pending_reg_ptr == reg_addr && t_pending_unit_idx >= 0) {
                set_regiment_instance(reg_id, static_cast<std::size_t>(t_pending_unit_idx));
                t_pending_reg_ptr = 0;
                t_pending_unit_idx = -1;
            } else {
                erase_regiment_instance(reg_id);
            }
        }
        return;
    }

    if (field == kFieldRegimentCat && regiment != nullptr && reader != nullptr) {
        ensure_definitions();
        char val_buf[kMaxFlagKeyBytes] = {};
        std::size_t val_len = 0;
        if (!g_id_to_unit.empty() &&
            read_cstr_prefix(reinterpret_cast<std::uintptr_t>(reader) + g_off_cat_rhs + 4, val_buf, sizeof val_buf, val_len)) {
            const auto it = g_id_to_unit.find(std::string_view(val_buf, val_len));
            if (it != g_id_to_unit.end()) {
                const std::size_t unit_idx = it->second;
                std::uint64_t reg_id = 0;
                if (read_regiment_id(reg_addr, reg_id)) {
                    set_regiment_instance(reg_id, unit_idx);
                } else {
                    t_pending_reg_ptr = reg_addr;
                    t_pending_unit_idx = static_cast<std::int32_t>(unit_idx);
                }
                if (first(g_l_load, 8)) {
                    anvil::Host{}.info("edg-special-units: loaded regiment {:#x} (id {:#x}) with cat={}", reg_addr, reg_id,
                                       g_units[unit_idx].id);
                }
                return;  // leave engine +0x60 and +0x64 at 0 (normal)
            }
        }
    }

    g_hook_read_regiment.next(regiment, reader, field);
}

// ---- anvil-script v1 effect: edg_special_units_spawn = "<unit_id> <branch> <count>" ----
bool parse_spawn_args(const char* raw, std::string& out_unit, std::string& out_branch, std::int32_t& out_count) {
    out_unit.clear();
    out_branch.clear();
    out_count = 1;
    if (raw == nullptr) return false;
    std::vector<std::string> toks;
    std::string cur;
    for (const char* p = raw; *p != '\0'; ++p) {
        if (static_cast<unsigned char>(*p) <= ' ') {
            if (!cur.empty()) {
                toks.push_back(std::move(cur));
                cur.clear();
            }
        } else {
            cur.push_back(*p);
        }
    }
    if (!cur.empty()) toks.push_back(std::move(cur));
    if (toks.empty() || toks.size() > 3) return false;

    out_unit = toks[0];
    if (toks.size() >= 2) out_branch = toks[1];
    if (toks.size() == 3) {
        std::int32_t val = 0;
        for (char c : toks[2]) {
            if (c < '0' || c > '9') return false;
            val = val * 10 + (c - '0');
            if (val > 100) return false;
        }
        if (val <= 0) return false;
        out_count = val;
    }
    return true;
}

std::uintptr_t preferred_model_for_branch(std::uintptr_t country, std::int32_t want_branch) noexcept {
    const std::uint32_t slots[3] = {g_off_pref_b, g_off_pref_a, g_off_pref_art};
    for (std::uint32_t off : slots) {
        std::uintptr_t model = 0;
        if (!fast_read(country + off, model) || model < 0x10000) continue;
        std::int32_t b = -1;
        if (fast_read(model + g_off_branch, b) && b == want_branch) return model;
    }
    return 0;
}

void* spawn_unit_safe(void* country, const void* model, void* province, std::int32_t count) noexcept {
    if (g_spawn_unit == nullptr || country == nullptr || model == nullptr || province == nullptr || count <= 0) return nullptr;
    __try {
        return g_spawn_unit(country, 0, model, province, count, true, false);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

bool resolve_call_scope(const AnvilScriptCall* call, std::uintptr_t& out_country, std::uintptr_t& out_province) noexcept {
    out_country = 0;
    out_province = 0;
    if (call == nullptr) return false;
    if (call->scope.province > 0) {
        out_province = province_from_id(call->scope.province);
        out_country = call->scope.country[0] != '\0' ? country_from_tag(call->scope.country) : country_from_province(out_province);
    } else if (call->scope.country[0] != '\0') {
        out_country = country_from_tag(call->scope.country);
        std::int32_t capital_id = 0;
        if (out_country >= 0x10000 && fast_read(out_country + g_off_country_capital, capital_id) && capital_id > 0) {
            out_province = province_from_id(capital_id);
        }
    }
    return out_country >= 0x10000 && out_province >= 0x10000 && province_is_valid_land(out_province);
}

std::int32_t spawn_regiments_for_unit(std::size_t unit_idx, std::int32_t b_id, std::uintptr_t country, std::uintptr_t province,
                                      std::int32_t count) {
    const std::uintptr_t model = preferred_model_for_branch(country, b_id);
    if (model < 0x10000) {
        anvil::Host{}.warn("edg-special-units: country {:#x} has no unlocked preferred model for branch \"{}\"", country, kBranchNames[b_id]);
        return 0;
    }

    std::unordered_set<std::uint64_t> before_ids;
    for_each_country_regiment(country, [&](std::uintptr_t reg) noexcept {
        std::uint64_t rid = 0;
        if (read_regiment_id(reg, rid)) before_ids.insert(rid);
    });

    void* army = spawn_unit_safe(reinterpret_cast<void*>(country), reinterpret_cast<const void*>(model), reinterpret_cast<void*>(province), count);

    std::int32_t registered = 0;
    auto mark_new = [&](std::uintptr_t reg) noexcept {
        std::int32_t cat = -1;
        if (!fast_read(reg + g_off_category, cat) || cat != 0) return;
        std::uint64_t rid = 0;
        if (read_regiment_id(reg, rid) && before_ids.find(rid) == before_ids.end()) {
            set_regiment_instance(rid, unit_idx);
            before_ids.insert(rid);
            ++registered;
        }
    };

    if (army != nullptr) {
        const std::uintptr_t army_addr = reinterpret_cast<std::uintptr_t>(army);
        std::uintptr_t begin = 0, end = 0;
        if (fast_read(army_addr + g_off_army_begin, begin) && fast_read(army_addr + g_off_army_end, end) && begin >= 0x10000 && end >= begin &&
            (end - begin) <= 4096 * sizeof(std::uintptr_t)) {
            for (std::uintptr_t p = begin; p < end; p += sizeof(std::uintptr_t)) {
                std::uintptr_t reg = 0;
                if (fast_read(p, reg) && reg >= 0x10000) mark_new(reg);
            }
        }
    }
    if (registered < count) {
        for_each_country_regiment(country, mark_new);
    }
    return registered;
}

void on_spawn_execute(void*, const AnvilScriptCall* call) noexcept {
    try {
        if (call == nullptr || call->value == nullptr) return;
        ensure_definitions();

        std::string unit_id, branch_str;
        std::int32_t count = 1;
        if (!parse_spawn_args(call->value, unit_id, branch_str, count)) {
            anvil::Host{}.warn("edg-special-units: invalid edg_special_units_spawn value \"{}\"", call->value);
            return;
        }

        const auto it = g_id_to_unit.find(unit_id);
        if (it == g_id_to_unit.end()) {
            anvil::Host{}.warn("edg-special-units: edg_special_units_spawn unknown unit \"{}\"", unit_id);
            return;
        }
        const std::size_t unit_idx = it->second;
        const UnitDefinition& u = g_units[unit_idx];

        std::int32_t b_id = -1;
        if (!branch_str.empty()) {
            b_id = branch_id(branch_str);
        } else if (u.branches.size() == 1) {
            b_id = branch_id(u.branches[0]);
        }
        // Unconditional script spawn allows any land branch (infantry/cavalry/artillery),
        // matching vanilla `create_unit_forcelimit_percentage` cross-branch behavior.
        if (b_id < 0 || b_id > 2) {
            anvil::Host{}.warn("edg-special-units: edg_special_units_spawn invalid land branch \"{}\" for unit \"{}\"", branch_str, u.id);
            return;
        }

        std::uintptr_t country = 0, province = 0;
        if (!resolve_call_scope(call, country, province)) {
            anvil::Host{}.warn("edg-special-units: edg_special_units_spawn invalid target scope (province {}, country \"{}\")",
                               call->scope.province, call->scope.country);
            return;
        }

        const std::int32_t registered = spawn_regiments_for_unit(unit_idx, b_id, country, province, count);
        anvil::Host{}.info("edg-special-units: spawned {} \"{}\" {} regiment(s) in province {} (registered {})", count, u.id, kBranchNames[b_id],
                           call->scope.province, registered);
    } catch (...) {
    }
}

void on_recruit_execute(void*, const AnvilScriptCall* call) noexcept {
    try {
        if (call == nullptr || call->value == nullptr) return;
        ensure_definitions();

        std::string unit_id, branch_str;
        std::int32_t count = 1;
        if (!parse_spawn_args(call->value, unit_id, branch_str, count)) {
            anvil::Host{}.warn("edg-special-units: invalid edg_special_units_recruit value \"{}\"", call->value);
            return;
        }

        const auto it = g_id_to_unit.find(unit_id);
        if (it == g_id_to_unit.end()) {
            anvil::Host{}.warn("edg-special-units: edg_special_units_recruit unknown unit \"{}\"", unit_id);
            return;
        }
        const std::size_t unit_idx = it->second;
        const UnitDefinition& u = g_units[unit_idx];

        std::int32_t b_id = -1;
        if (!branch_str.empty()) {
            b_id = branch_id(branch_str);
        } else if (u.branches.size() == 1) {
            b_id = branch_id(u.branches[0]);
        }
        if (b_id < 0 || b_id > 2 || (u.branches_mask & (1u << static_cast<std::uint32_t>(b_id))) == 0) {
            anvil::Host{}.warn("edg-special-units: unit \"{}\" does not allow recruiting land branch \"{}\"", u.id, branch_str);
            return;
        }

        std::uintptr_t country = 0, province = 0;
        if (!resolve_call_scope(call, country, province)) {
            anvil::Host{}.warn("edg-special-units: edg_special_units_recruit invalid target scope (province {}, country \"{}\")",
                               call->scope.province, call->scope.country);
            return;
        }

        const RecruitAssessment a = assess_recruitment(unit_idx, country, province);
        if (!a.country_allowed || !a.province_allowed) {
            anvil::Host{}.info("edg-special-units: blocked recruit of \"{}\" (country_allowed={}, province_allowed={})", u.id, a.country_allowed,
                               a.province_allowed);
            return;
        }

        std::int32_t to_spawn = count;
        if (a.has_cap) {
            to_spawn = std::min(count, a.remaining);
            if (to_spawn <= 0) {
                anvil::Host{}.info("edg-special-units: blocked recruit of \"{}\" (at cap {}/{})", u.id, a.active, a.cap);
                return;
            }
        }

        const std::int32_t registered = spawn_regiments_for_unit(unit_idx, b_id, country, province, to_spawn);
        anvil::Host{}.info("edg-special-units: recruited {} of {} requested \"{}\" {} regiment(s) in province {} (registered {}, cap {}/{})",
                           to_spawn, count, u.id, kBranchNames[b_id], call->scope.province, registered, a.active + registered,
                           a.has_cap ? a.cap : -1);
    } catch (...) {
    }
}

std::uint32_t copy_utf8_result(const char* src, int n, char* utf8, std::uint32_t capacity) noexcept {
    if (n <= 0) return 0;
    const std::uint32_t len = static_cast<std::uint32_t>(n);
    if (utf8 != nullptr && capacity > 0) {
        const std::uint32_t copy_n = std::min(len, capacity - 1);
        std::memcpy(utf8, src, copy_n);
        utf8[copy_n] = '\0';
    }
    return len;
}

bool should_use_zh() noexcept {
    return edg::core::should_use_zh_game_text();
}

std::string resolve_localised_utf8(const char* key, bool strip_colours) {
    return edg::core::try_localise_utf8(key, strip_colours).value_or(std::string{});
}

std::string unit_display_name(std::string_view unit_id, bool strip_colours) {
    const auto it = g_id_to_unit.find(unit_id);
    if (it != g_id_to_unit.end()) {
        const UnitDefinition& u = g_units[it->second];
        const char* loc_key = !u.title_key.empty() ? u.title_key.c_str() : (!u.macro_name_key.empty() ? u.macro_name_key.c_str() : "");
        std::string loc = resolve_localised_utf8(loc_key, strip_colours);
        if (!loc.empty()) return loc;
    }
    return std::string(unit_id);
}

std::string branch_display_name(std::string_view branch_str) {
    using namespace edg::core;
    if (branch_str.empty() || iequals_ascii(branch_str, "regiment")) return lookup_game_ui_text(i18n_key::special_units_branch_regiment);
    if (iequals_ascii(branch_str, "infantry")) return lookup_game_ui_text(i18n_key::special_units_branch_infantry);
    if (iequals_ascii(branch_str, "cavalry")) return lookup_game_ui_text(i18n_key::special_units_branch_cavalry);
    if (iequals_ascii(branch_str, "artillery")) return lookup_game_ui_text(i18n_key::special_units_branch_artillery);
    if (iequals_ascii(branch_str, "heavy_ship")) return lookup_game_ui_text(i18n_key::special_units_branch_heavy_ship);
    if (iequals_ascii(branch_str, "light_ship")) return lookup_game_ui_text(i18n_key::special_units_branch_light_ship);
    if (iequals_ascii(branch_str, "galley")) return lookup_game_ui_text(i18n_key::special_units_branch_galley);
    if (iequals_ascii(branch_str, "transport")) return lookup_game_ui_text(i18n_key::special_units_branch_transport);
    return std::string(branch_str);
}

std::string recruit_resource_display_name(const RecruitCostEntry& cost) {
    using namespace edg::core;
    switch (cost.kind) {
    case RecruitResourceKind::AdmPower: return lookup_game_ui_text(i18n_key::special_units_res_adm_power);
    case RecruitResourceKind::DipPower: return lookup_game_ui_text(i18n_key::special_units_res_dip_power);
    case RecruitResourceKind::MilPower: return lookup_game_ui_text(i18n_key::special_units_res_mil_power);
    case RecruitResourceKind::Prestige: return lookup_game_ui_text(i18n_key::special_units_res_prestige);
    case RecruitResourceKind::Legitimacy:
        if (cost.key == "republican_tradition") return lookup_game_ui_text(i18n_key::special_units_res_republican_tradition);
        if (cost.key == "horde_unity") return lookup_game_ui_text(i18n_key::special_units_res_horde_unity);
        return lookup_game_ui_text(i18n_key::special_units_res_legitimacy);
    case RecruitResourceKind::Devotion: return lookup_game_ui_text(i18n_key::special_units_res_devotion);
    case RecruitResourceKind::Meritocracy: return lookup_game_ui_text(i18n_key::special_units_res_meritocracy);
    case RecruitResourceKind::ArmyTradition: return lookup_game_ui_text(i18n_key::special_units_res_army_tradition);
    case RecruitResourceKind::NavyTradition: return lookup_game_ui_text(i18n_key::special_units_res_navy_tradition);
    case RecruitResourceKind::Corruption: return lookup_game_ui_text(i18n_key::special_units_res_corruption);
    case RecruitResourceKind::WarExhaustion: return lookup_game_ui_text(i18n_key::special_units_res_war_exhaustion);
    case RecruitResourceKind::PatriarchAuthority: return lookup_game_ui_text(i18n_key::special_units_res_patriarch_authority);
    case RecruitResourceKind::Piety: return lookup_game_ui_text(i18n_key::special_units_res_piety);
    case RecruitResourceKind::Stability: return lookup_game_ui_text(i18n_key::special_units_res_stability);
    case RecruitResourceKind::CountryVariable: {
        std::string loc = resolve_localised_utf8(cost.key.c_str(), true);
        if (!loc.empty()) return loc;
        return cost.key;
    }
    }
    return cost.key;
}

std::uint32_t on_spawn_describe(void*, const AnvilScriptCall* call, char* utf8, std::uint32_t capacity) noexcept {
    try {
        if (call == nullptr || call->value == nullptr) return 0;
        ensure_definitions();
        std::string unit_id, branch_str;
        std::int32_t count = 1;
        if (!parse_spawn_args(call->value, unit_id, branch_str, count)) return 0;
        const std::string uname = unit_display_name(unit_id, true);
        const std::string bname = branch_display_name(branch_str);
        const std::string count_s = std::to_string(count);
        const std::string text = edg::core::format_game_ui_text(
            edg::core::i18n_key::special_units_spawn_desc,
            {{"count", count_s}, {"unit", uname}, {"branch", bname}});
        return copy_utf8_result(text.c_str(), static_cast<int>(text.size()), utf8, capacity);
    } catch (...) {
        return 0;
    }
}

std::uint32_t on_recruit_describe(void*, const AnvilScriptCall* call, char* utf8, std::uint32_t capacity) noexcept {
    try {
        if (call == nullptr || call->value == nullptr) return 0;
        ensure_definitions();
        std::string unit_id, branch_str;
        std::int32_t count = 1;
        if (!parse_spawn_args(call->value, unit_id, branch_str, count)) return 0;
        const std::string uname = unit_display_name(unit_id, true);
        const std::string bname = branch_display_name(branch_str);
        const std::string count_s = std::to_string(count);

        std::string text;
        const auto it = g_id_to_unit.find(unit_id);
        std::uintptr_t country = 0, province = 0;
        if (it != g_id_to_unit.end() && resolve_call_scope(call, country, province)) {
            const RecruitAssessment a = assess_recruitment(it->second, country, province);
            if (!a.country_allowed) {
                text = edg::core::format_game_ui_text(
                    edg::core::i18n_key::special_units_recruit_no_country, {{"unit", uname}, {"branch", bname}});
            } else if (!a.province_allowed) {
                text = edg::core::format_game_ui_text(
                    edg::core::i18n_key::special_units_recruit_no_province, {{"unit", uname}, {"branch", bname}});
            } else if (a.has_cap && a.remaining <= 0) {
                const std::string active_s = std::to_string(a.active);
                const std::string cap_s = std::to_string(a.cap);
                text = edg::core::format_game_ui_text(
                    edg::core::i18n_key::special_units_recruit_at_cap,
                    {{"unit", uname}, {"branch", bname}, {"active", active_s}, {"cap", cap_s}});
            } else if (a.has_cap && a.remaining < count) {
                const std::string rem_s = std::to_string(a.remaining);
                const std::string active_s = std::to_string(a.active);
                const std::string cap_s = std::to_string(a.cap);
                text = edg::core::format_game_ui_text(
                    edg::core::i18n_key::special_units_recruit_partial,
                    {{"remaining", rem_s}, {"count", count_s}, {"unit", uname}, {"branch", bname},
                     {"active", active_s}, {"cap", cap_s}});
            } else if (a.has_cap) {
                const std::string active_s = std::to_string(a.active);
                const std::string cap_s = std::to_string(a.cap);
                text = edg::core::format_game_ui_text(
                    edg::core::i18n_key::special_units_recruit_capped,
                    {{"count", count_s}, {"unit", uname}, {"branch", bname}, {"active", active_s}, {"cap", cap_s}});
            } else {
                text = edg::core::format_game_ui_text(
                    edg::core::i18n_key::special_units_recruit_uncapped,
                    {{"count", count_s}, {"unit", uname}, {"branch", bname}});
            }
        } else {
            text = edg::core::format_game_ui_text(
                edg::core::i18n_key::special_units_recruit_uncapped,
                {{"count", count_s}, {"unit", uname}, {"branch", bname}});
        }
        return copy_utf8_result(text.c_str(), static_cast<int>(text.size()), utf8, capacity);
    } catch (...) {
        return 0;
    }
}

// ---- num_of_special_units & create_unit_forcelimit_percentage hooks ----
std::int32_t resolve_custom_cat_from_game_string(const void* name_std_string) noexcept {
    ensure_definitions();
    if (name_std_string != nullptr && !g_id_to_unit.empty()) {
        char buf[kMaxFlagKeyBytes] = {};
        std::size_t len = 0;
        if (game_string_read(reinterpret_cast<std::uintptr_t>(name_std_string), buf, sizeof buf, len)) {
            const auto it = g_id_to_unit.find(std::string_view(buf, len));
            if (it != g_id_to_unit.end()) return kCustomCatBase + static_cast<std::int32_t>(it->second);
        }
    }
    return -1;
}

std::int32_t detour_parse_count_category(const void* name_std_string) noexcept {
    const std::int32_t custom = resolve_custom_cat_from_game_string(name_std_string);
    return custom >= 0 ? custom : g_hook_parse_count_cat.next(name_std_string);
}

std::int32_t detour_parse_flp_category(const void* name_std_string) noexcept {
    const std::int32_t custom = resolve_custom_cat_from_game_string(name_std_string);
    return custom >= 0 ? custom : g_hook_parse_flp_cat.next(name_std_string);
}

void* detour_spawn_flp(void* country, std::int32_t category, const void* definition, void* province, std::int32_t count, bool full_strength,
                       bool costs_manpower) noexcept {
    if (category < kCustomCatBase || static_cast<std::size_t>(category - kCustomCatBase) >= g_units.size() || country == nullptr) {
        return g_hook_spawn_flp.next(country, category, definition, province, count, full_strength, costs_manpower);
    }
    const std::size_t unit_idx = static_cast<std::size_t>(category - kCustomCatBase);
    const std::uintptr_t c_addr = reinterpret_cast<std::uintptr_t>(country);
    try {
        std::unordered_set<std::uint64_t> before_ids;
        for_each_country_regiment(c_addr, [&](std::uintptr_t reg) noexcept {
            std::uint64_t rid = 0;
            if (read_regiment_id(reg, rid)) before_ids.insert(rid);
        });

        void* army = g_hook_spawn_flp.next(country, 0, definition, province, count, full_strength, costs_manpower);

        std::int32_t registered = 0;
        auto mark_new = [&](std::uintptr_t reg) noexcept {
            std::int32_t cat = -1;
            if (!fast_read(reg + g_off_category, cat) || cat != 0) return;
            std::uint64_t rid = 0;
            if (read_regiment_id(reg, rid) && before_ids.find(rid) == before_ids.end()) {
                set_regiment_instance(rid, unit_idx);
                before_ids.insert(rid);
                ++registered;
            }
        };

        if (army != nullptr) {
            const std::uintptr_t army_addr = reinterpret_cast<std::uintptr_t>(army);
            std::uintptr_t begin = 0, end = 0;
            if (fast_read(army_addr + g_off_army_begin, begin) && fast_read(army_addr + g_off_army_end, end) && begin >= 0x10000 && end >= begin &&
                (end - begin) <= 4096 * sizeof(std::uintptr_t)) {
                for (std::uintptr_t p = begin; p < end; p += sizeof(std::uintptr_t)) {
                    std::uintptr_t reg = 0;
                    if (fast_read(p, reg) && reg >= 0x10000) mark_new(reg);
                }
            }
        }
        if (registered < count) {
            for_each_country_regiment(c_addr, mark_new);
        }
        anvil::Host{}.info("edg-special-units: create_unit_forcelimit_percentage spawned {} \"{}\" regiment(s) (registered {})", count,
                           g_units[unit_idx].id, registered);
        return army;
    } catch (...) {
        return g_hook_spawn_flp.next(country, 0, definition, province, count, full_strength, costs_manpower);
    }
}

std::int32_t detour_count_special_units(const void* condition, const void* country) noexcept {
    if (condition != nullptr && country != nullptr) {
        std::int32_t cat = -1;
        std::int32_t want_branch = -1;
        const std::uintptr_t cond_addr = reinterpret_cast<std::uintptr_t>(condition);
        if (fast_read(cond_addr + g_off_count_cat, cat) && cat >= kCustomCatBase &&
            static_cast<std::size_t>(cat - kCustomCatBase) < g_units.size()) {
            (void)fast_read(cond_addr + g_off_count_branch, want_branch);
            const std::int32_t target_idx = cat - kCustomCatBase;
            std::int32_t total = 0;
            for_each_country_regiment(reinterpret_cast<std::uintptr_t>(country), [&](std::uintptr_t reg) noexcept {
                std::int32_t rcat = -1;
                if (!fast_read(reg + g_off_category, rcat) || rcat != 0) return;
                if (lookup_regiment_instance(reg) != target_idx) return;
                if (want_branch >= 0 && want_branch < 7) {
                    std::uintptr_t type = 0;
                    if (!fast_read(reg + g_off_type, type) || type < 0x10000) return;
                    if (lookup_type_info(type).branch != want_branch) return;
                }
                ++total;
            });
            return total;
        }
    }
    return g_hook_count_special.next(condition, country);
}

// ---- Native EffectEngine adapter for edg_special_units_spawn / edg_special_units_recruit ----

AnvilScriptCall make_native_script_call(const std::string& val, void* scope) noexcept {
    AnvilScriptCall call{};
    call.size = sizeof(AnvilScriptCall);
    call.value = val.c_str();
    const edg::core::ScopeInfo info = edg::core::inspect_scope(scope);
    call.scope.province = info.province_id;
    if (edg::core::tag_is_valid(info.country_tag)) {
        for (int i = 0; i < 3; ++i) {
            const char c = static_cast<char>((info.country_tag >> (i * 8)) & 0xFFu);
            call.scope.country[i] = (c >= 0x20 && c < 0x7F) ? c : '\0';
        }
        call.scope.country[3] = '\0';
    }
    return call;
}

void* compile_plain_unit_effect(const edg::core::RawBlock& block) {
    return new std::string(block.plain_value);
}

void destroy_plain_unit_effect(void* compiled) {
    delete static_cast<std::string*>(compiled);
}

void execute_native_spawn(void* compiled, void* scope) {
    const auto* val = static_cast<const std::string*>(compiled);
    if (val == nullptr) return;
    const AnvilScriptCall call = make_native_script_call(*val, scope);
    on_spawn_execute(nullptr, &call);
}

std::string describe_native_spawn(void* compiled, void* scope) {
    const auto* val = static_cast<const std::string*>(compiled);
    if (val == nullptr) return {};
    const AnvilScriptCall call = make_native_script_call(*val, scope);
    char buf[512] = {};
    const std::uint32_t n = on_spawn_describe(nullptr, &call, buf, static_cast<std::uint32_t>(sizeof(buf)));
    return n > 0 ? std::string(buf, n) : std::string{};
}

void execute_native_recruit(void* compiled, void* scope) {
    const auto* val = static_cast<const std::string*>(compiled);
    if (val == nullptr) return;
    const AnvilScriptCall call = make_native_script_call(*val, scope);
    on_recruit_execute(nullptr, &call);
}

std::string describe_native_recruit(void* compiled, void* scope) {
    const auto* val = static_cast<const std::string*>(compiled);
    if (val == nullptr) return {};
    const AnvilScriptCall call = make_native_script_call(*val, scope);
    char buf[512] = {};
    const std::uint32_t n = on_recruit_describe(nullptr, &call, buf, static_cast<std::uint32_t>(sizeof(buf)));
    return n > 0 ? std::string(buf, n) : std::string{};
}

void register_unit_script_effects() {
    auto& effect_engine = edg::core::EffectEngine::instance();
    {
        edg::core::EffectSpec spawn_spec;
        spawn_spec.key = "edg_special_units_spawn";
        spawn_spec.accepts_block = false;
        spawn_spec.accepts_plain = true;
        spawn_spec.module_suspended = &g_module_suspended;
        spawn_spec.compile = &compile_plain_unit_effect;
        spawn_spec.execute = &execute_native_spawn;
        spawn_spec.describe = &describe_native_spawn;
        spawn_spec.destroy = &destroy_plain_unit_effect;
        if (!effect_engine.register_effect(std::move(spawn_spec))) {
            throw anvil::Error(ANVIL_ERROR_INTERNAL, "edg-expand-core: failed to register edg_special_units_spawn");
        }
    }
    {
        edg::core::EffectSpec recruit_spec;
        recruit_spec.key = "edg_special_units_recruit";
        recruit_spec.accepts_block = false;
        recruit_spec.accepts_plain = true;
        recruit_spec.module_suspended = &g_module_suspended;
        recruit_spec.compile = &compile_plain_unit_effect;
        recruit_spec.execute = &execute_native_recruit;
        recruit_spec.describe = &describe_native_recruit;
        recruit_spec.destroy = &destroy_plain_unit_effect;
        if (!effect_engine.register_effect(std::move(recruit_spec))) {
            throw anvil::Error(ANVIL_ERROR_INTERNAL, "edg-expand-core: failed to register edg_special_units_recruit");
        }
    }
}

}  // namespace edg::special_units::detail

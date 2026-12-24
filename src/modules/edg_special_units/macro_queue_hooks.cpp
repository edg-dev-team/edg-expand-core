#include "modules/edg_special_units/macro_queue_hooks.hpp"

#include "modules/edg_special_units/definitions.hpp"
#include "modules/edg_special_units/runtime_store.hpp"
#include "modules/edg_special_units/script_hooks.hpp"
#include "modules/edg_special_units/ui_combat_hooks.hpp"

#include <algorithm>
#include <cstdio>

namespace edg::special_units::detail {

std::int32_t decode_macro_tag(std::uint32_t tag) noexcept {
    if ((tag & kMacroTagMask) != kMacroTagMagic) return -1;
    const std::uint32_t idx = tag & 0xFFFFu;
    return idx < g_units.size() ? static_cast<std::int32_t>(idx) : -1;
}

std::uintptr_t active_player_country() noexcept {
    if (g_root_slot == 0) return 0;
    std::uintptr_t root = 0;
    if (!fast_read(g_root_slot, root) || root < 0x10000) return 0;
    std::uint8_t kind = 0;
    std::uint8_t obs_valid = 0;
    std::uint64_t tag = 0;
    if (fast_read(root + g_off_player_kind, kind) && kind == g_observer_kind &&
        fast_read(root + g_off_player + 0xF, obs_valid) && obs_valid != 0) {
        (void)fast_read(root + g_off_player + 0x8, tag);
    } else {
        (void)fast_read(root + g_off_player, tag);
    }
    return tag != 0 ? country_of(tag) : 0;
}

// ---- custom multi-resource & arbitrary country variable cost helpers ----
std::uintptr_t find_country_variable_node(std::uintptr_t country, std::string_view var_name) noexcept {
    if (country < 0x10000 || var_name.empty()) return 0;
    std::uintptr_t sentinel = 0;
    if (!fast_read(country + g_off_country_vars + g_off_var_head, sentinel) || sentinel < 0x10000) return 0;
    std::uintptr_t node = 0;
    if (!fast_read(sentinel, node) || node < 0x10000) return 0;
    for (int guard = 0; guard < 8192 && node >= 0x10000 && node != sentinel; ++guard) {
        if (game_string_is(node + 0x10, var_name.data(), var_name.size())) return node;
        std::uintptr_t next = 0;
        if (!fast_read(node, next) || next == node) break;
        node = next;
    }
    return 0;
}

bool read_recruit_resource_milli(std::uintptr_t country, const RecruitCostEntry& cost, std::int32_t& out_milli) noexcept {
    out_milli = 0;
    if (country < 0x10000) return false;
    auto read_int_scaled = [&](std::uint32_t off) -> bool {
        std::int32_t raw = 0;
        if (!fast_read(country + off, raw)) return false;
        out_milli = raw * 1000;
        return true;
    };
    switch (cost.kind) {
    case RecruitResourceKind::AdmPower: return read_int_scaled(g_off_monarch_power_base);
    case RecruitResourceKind::DipPower: return read_int_scaled(g_off_monarch_power_base + 4);
    case RecruitResourceKind::MilPower: return read_int_scaled(g_off_monarch_power_base + 8);
    case RecruitResourceKind::Prestige: return fast_read(country + g_off_prestige, out_milli);
    case RecruitResourceKind::Legitimacy: return fast_read(country + g_off_legitimacy, out_milli);
    case RecruitResourceKind::Devotion: return fast_read(country + g_off_devotion, out_milli);
    case RecruitResourceKind::Meritocracy: return fast_read(country + g_off_meritocracy, out_milli);
    case RecruitResourceKind::ArmyTradition: return fast_read(country + g_off_army_tradition, out_milli);
    case RecruitResourceKind::NavyTradition: return fast_read(country + g_off_navy_tradition, out_milli);
    case RecruitResourceKind::Corruption: return fast_read(country + g_off_corruption, out_milli);
    case RecruitResourceKind::WarExhaustion: return fast_read(country + g_off_war_exhaustion, out_milli);
    case RecruitResourceKind::PatriarchAuthority: return fast_read(country + g_off_patriarch_authority, out_milli);
    case RecruitResourceKind::Piety: return fast_read(country + g_off_piety, out_milli);
    case RecruitResourceKind::Stability: return fast_read(country + g_off_stability, out_milli);
    case RecruitResourceKind::CountryVariable: {
        const std::uintptr_t node = find_country_variable_node(country, cost.key);
        if (node == 0) {
            out_milli = 0;
            return true;
        }
        return fast_read(node + g_off_var_value, out_milli);
    }
    }
    return false;
}

bool can_afford_single_cost(std::uintptr_t country, const RecruitCostEntry& cost, std::int32_t& out_have_milli) noexcept {
    if (!read_recruit_resource_milli(country, cost, out_have_milli)) return false;
    switch (cost.kind) {
    case RecruitResourceKind::Corruption:
        return static_cast<std::int64_t>(out_have_milli) + cost.amount_milli <= 100000;
    case RecruitResourceKind::WarExhaustion:
        return static_cast<std::int64_t>(out_have_milli) + cost.amount_milli <= 20000;
    case RecruitResourceKind::Stability:
        return static_cast<std::int64_t>(out_have_milli) - cost.amount_milli >= -3000;
    case RecruitResourceKind::AdmPower:
    case RecruitResourceKind::DipPower:
    case RecruitResourceKind::MilPower: {
        const std::int32_t req = (cost.amount_milli / 1000) * 1000;
        return out_have_milli >= req;
    }
    default:
        return out_have_milli >= cost.amount_milli;
    }
}

bool can_afford_recruit_costs(std::uintptr_t country, const UnitDefinition& u) noexcept {
    if (u.recruit_costs.empty()) return true;
    for (const RecruitCostEntry& c : u.recruit_costs) {
        std::int32_t have = 0;
        if (!can_afford_single_cost(country, c, have)) return false;
    }
    return true;
}

void deduct_recruit_costs(std::uintptr_t country, const UnitDefinition& u) noexcept {
    if (country < 0x10000 || u.recruit_costs.empty()) return;
    auto sub_int_clamped = [&](std::uint32_t off, std::int32_t cost_milli, std::int32_t min_v) {
        std::int32_t cur = 0;
        if (!fast_read(country + off, cur)) return;
        const std::int32_t delta = cost_milli / 1000;
        const std::int32_t next = std::max(min_v, cur - delta);
        (void)fast_write(country + off, next);
    };
    auto add_fixed_clamped = [&](std::uint32_t off, std::int32_t delta_milli, std::int32_t min_v, std::int32_t max_v) {
        std::int32_t cur = 0;
        if (!fast_read(country + off, cur)) return;
        const std::int64_t next = std::clamp<std::int64_t>(static_cast<std::int64_t>(cur) + delta_milli, min_v, max_v);
        const std::int32_t val = static_cast<std::int32_t>(next);
        (void)fast_write(country + off, val);
    };

    for (const RecruitCostEntry& c : u.recruit_costs) {
        switch (c.kind) {
        case RecruitResourceKind::AdmPower: sub_int_clamped(g_off_monarch_power_base, c.amount_milli, -100); break;
        case RecruitResourceKind::DipPower: sub_int_clamped(g_off_monarch_power_base + 4, c.amount_milli, -100); break;
        case RecruitResourceKind::MilPower: sub_int_clamped(g_off_monarch_power_base + 8, c.amount_milli, -100); break;
        case RecruitResourceKind::Prestige: add_fixed_clamped(g_off_prestige, -c.amount_milli, -100000, 100000); break;
        case RecruitResourceKind::Legitimacy: add_fixed_clamped(g_off_legitimacy, -c.amount_milli, 0, 100000); break;
        case RecruitResourceKind::Devotion: add_fixed_clamped(g_off_devotion, -c.amount_milli, 0, 100000); break;
        case RecruitResourceKind::Meritocracy: add_fixed_clamped(g_off_meritocracy, -c.amount_milli, 0, 100000); break;
        case RecruitResourceKind::ArmyTradition: add_fixed_clamped(g_off_army_tradition, -c.amount_milli, 0, 100000); break;
        case RecruitResourceKind::NavyTradition: add_fixed_clamped(g_off_navy_tradition, -c.amount_milli, 0, 100000); break;
        case RecruitResourceKind::Corruption: add_fixed_clamped(g_off_corruption, c.amount_milli, 0, 100000); break;
        case RecruitResourceKind::WarExhaustion: add_fixed_clamped(g_off_war_exhaustion, c.amount_milli, 0, 20000); break;
        case RecruitResourceKind::PatriarchAuthority: add_fixed_clamped(g_off_patriarch_authority, -c.amount_milli, 0, 100000); break;
        case RecruitResourceKind::Piety: add_fixed_clamped(g_off_piety, -c.amount_milli, -100000, 100000); break;
        case RecruitResourceKind::Stability: add_fixed_clamped(g_off_stability, -c.amount_milli, -3000, 3000); break;
        case RecruitResourceKind::CountryVariable: {
            const std::uintptr_t node = find_country_variable_node(country, c.key);
            if (node != 0) {
                std::int32_t cur = 0;
                if (fast_read(node + g_off_var_value, cur)) {
                    const std::int32_t next = cur - c.amount_milli;
                    (void)fast_write(node + g_off_var_value, next);
                }
            }
            break;
        }
        }
    }
}

// ---- macro builder helpers ----
void* allocate_macro_row_safe(std::size_t sz) noexcept {
    if (g_allocate_macro_row == nullptr) return nullptr;
    __try {
        return g_allocate_macro_row(sz);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

void* new_macro_row_safe(void* store, void* parent, void* input, const MacroEntryDesc* desc) noexcept {
    if (g_new_macro_row == nullptr || store == nullptr || parent == nullptr || input == nullptr || desc == nullptr) return nullptr;
    __try {
        return g_new_macro_row(store, parent, input, desc);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

void adopt_macro_row_safe(void* list, void** row) noexcept {
    if (g_adopt_macro_row == nullptr || list == nullptr || row == nullptr || *row == nullptr) return;
    __try {
        g_adopt_macro_row(list, row);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void* lookup_macro_textbox_safe(std::uintptr_t win, const char* name) noexcept {
    if (win < 0x10000 || name == nullptr) return nullptr;
    std::uintptr_t vtable = 0, fn_addr = 0;
    if (!fast_read(win, vtable) || vtable < 0x10000) return nullptr;
    if (!fast_read(vtable + g_off_macro_textbox_slot, fn_addr) || fn_addr < 0x10000) return nullptr;
    using LookupFn = void* (*)(void*, const char*);
    __try {
        return reinterpret_cast<LookupFn>(fn_addr)(reinterpret_cast<void*>(win), name);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

void set_textbox_localised_safe(void* textbox, const char* key, bool is_loc_key) noexcept {
    if (textbox == nullptr || key == nullptr || key[0] == '\0' || g_set_macro_text == nullptr || g_string_destroy == nullptr) return;
    GameString gs;
    gs.init_empty();
    __try {
        __try {
            if (is_loc_key && g_localise != nullptr) {
                g_localise(gs.get(), key, nullptr, nullptr);
            } else if (g_append != nullptr) {
                g_append(gs.get(), key, std::strlen(key));
            }
            g_set_macro_text(textbox, gs.get(), false);
        } __finally {
            g_string_destroy(gs.get());
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

bool build_country_modifier_effects_string(std::uintptr_t country, std::size_t unit_idx, GameString* out_effects) noexcept {
    if (g_modifier_create == nullptr || g_modifier_destroy == nullptr || g_describe == nullptr || g_string_destroy == nullptr) return false;
    if (g_modifier_size == 0 || g_modifier_size > kMaxModifierStorage) return false;
    const UnitDefinition& u = g_units[unit_idx];
    alignas(16) std::uint8_t storage[kMaxModifierStorage] = {};
    void* modifier = nullptr;
    bool ok = false;
    __try {
        modifier = g_modifier_create(storage);
        if (modifier != nullptr) {
            __try {
                if (!u.static_modifier.empty() && g_static_db != nullptr && g_static_find != nullptr && g_static_add != nullptr && g_unit_static_defs) {
                    std::uintptr_t found = g_unit_static_defs[unit_idx].load(std::memory_order_acquire);
                    if (found == 0) {
                        void* db = g_static_db();
                        void* def = db != nullptr ? g_static_find(db, u.static_modifier.c_str()) : nullptr;
                        if (def != nullptr) {
                            found = reinterpret_cast<std::uintptr_t>(def);
                            g_unit_static_defs[unit_idx].store(found, std::memory_order_release);
                        }
                    }
                    if (found != 0) g_static_add(modifier, reinterpret_cast<void*>(found));
                }
                if (g_flagged_apply != nullptr && country >= 0x10000) {
                    call_flagged_apply_guarded(modifier, reinterpret_cast<void*>(country), static_cast<std::int32_t>(unit_idx));
                }
                g_describe(modifier, out_effects->get(), 0, 0, false, kTooltipColor, false, &kThousand);
                ok = true;
            } __finally {
                g_modifier_destroy(modifier, 0);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    return ok;
}

void append_localised_line_safe(void* tooltip_str, const char* prefix, const char* key, const char* suffix) noexcept {
    if (tooltip_str == nullptr || key == nullptr || g_append == nullptr || g_string_destroy == nullptr) return;
    GameString loc;
    loc.init_empty();
    __try {
        __try {
            if (prefix != nullptr && prefix[0] != '\0') g_append(tooltip_str, prefix, std::strlen(prefix));
            if (g_localise != nullptr) {
                g_localise(loc.get(), key, nullptr, nullptr);
                const std::uint64_t len = loc.length();
                if (len != 0 && len < kMaxDefinitionFileBytes) g_append(tooltip_str, loc.data(), len);
            } else {
                g_append(tooltip_str, key, std::strlen(key));
            }
            if (suffix != nullptr && suffix[0] != '\0') g_append(tooltip_str, suffix, std::strlen(suffix));
        } __finally {
            g_string_destroy(loc.get());
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void destroy_game_string_safe(GameString* gs) noexcept {
    if (gs == nullptr || g_string_destroy == nullptr) return;
    __try {
        g_string_destroy(gs->get());
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void append_cstr_safe(void* tooltip_str, const char* text, std::size_t len) noexcept {
    if (tooltip_str == nullptr || text == nullptr || len == 0 || g_append == nullptr) return;
    __try {
        g_append(tooltip_str, text, len);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

std::string format_milli_compact(std::int32_t milli) {
    char buf[48] = {};
    const bool neg = milli < 0;
    const std::int64_t abs_m = neg ? -static_cast<std::int64_t>(milli) : static_cast<std::int64_t>(milli);
    const std::int64_t whole = abs_m / 1000;
    const std::int64_t frac = abs_m % 1000;
    if (frac == 0) {
        std::snprintf(buf, sizeof buf, "%s%lld", neg ? "-" : "", static_cast<long long>(whole));
    } else if (frac % 100 == 0) {
        std::snprintf(buf, sizeof buf, "%s%lld.%lld", neg ? "-" : "", static_cast<long long>(whole), static_cast<long long>(frac / 100));
    } else if (frac % 10 == 0) {
        std::snprintf(buf, sizeof buf, "%s%lld.%02lld", neg ? "-" : "", static_cast<long long>(whole), static_cast<long long>(frac / 10));
    } else {
        std::snprintf(buf, sizeof buf, "%s%lld.%03lld", neg ? "-" : "", static_cast<long long>(whole), static_cast<long long>(frac));
    }
    return buf;
}

std::uintptr_t read_macro_selection_obj() noexcept {
    if (g_root_slot == 0) return 0;
    std::uintptr_t root = 0, session = 0, vtable = 0, fn_addr = 0;
    if (!fast_read(g_root_slot, root) || root < 0x10000) return 0;
    if (!fast_read(root + g_off_session, session) || session < 0x10000) return 0;
    if (!fast_read(session, vtable) || vtable < 0x10000) return 0;
    if (!fast_read(vtable + g_off_macro_sel_slot, fn_addr) || fn_addr < 0x10000) return 0;
    using SelFn = void* (*)(void*);
    __try {
        return reinterpret_cast<std::uintptr_t>(reinterpret_cast<SelFn>(fn_addr)(reinterpret_cast<void*>(session)));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

std::int32_t get_selected_macro_unit(const void*& out_model) noexcept {
    out_model = nullptr;
    const std::uintptr_t sel = read_macro_selection_obj();
    if (sel < 0x10000) return -1;
    std::uint8_t active = 0;
    if (!fast_read(sel + g_off_macro_sel_active, active) || active == 0) return -1;
    MacroEntryDesc desc{};
    if (!copy_memory(sel + g_off_macro_sel_entry, &desc, sizeof desc)) return -1;
    const std::int32_t unit_idx = decode_macro_tag(desc.tag);
    if (unit_idx < 0 || desc.category != 0 || desc.model == nullptr) return -1;
    out_model = desc.model;
    return unit_idx;
}

// ---- Stage 3 hooks ----
bool detour_macro_rebuild_rows(void* list) noexcept {
    const bool res = g_hook_macro_rebuild.next(list);
    try {
        ensure_definitions();
        if (list == nullptr || g_units.empty()) return res;
        const std::uintptr_t list_addr = reinterpret_cast<std::uintptr_t>(list);
        const std::uintptr_t country = active_player_country();
        if (country < 0x10000) return res;

        // Verify this list is the Land Units macro list (at least one land branch model in [begin, end)).
        std::uintptr_t begin = 0, end = 0;
        if (!fast_read(list_addr + g_off_macro_begin, begin) || !fast_read(list_addr + g_off_macro_end, end) || begin < 0x10000 || end <= begin ||
            (end - begin) > 256 * sizeof(MacroEntryDesc)) {
            return res;
        }
        bool is_land_list = false;
        for (std::uintptr_t p = begin; p + sizeof(MacroEntryDesc) <= end; p += sizeof(MacroEntryDesc)) {
            std::uintptr_t model = 0;
            if (fast_read(p, model) && model >= 0x10000) {
                const std::int32_t br = lookup_type_info(model).branch;
                if (br >= 0 && br <= 2) {
                    is_land_list = true;
                    break;
                }
            }
        }
        if (!is_land_list) return res;

        std::uintptr_t group = 0, parent = 0, input = 0;
        if (!fast_read(list_addr + g_off_macro_group, group) || group < 0x10000) return res;
        if (!fast_read(group + g_off_macro_parent, parent) || parent < 0x10000) return res;
        if (!fast_read(list_addr + g_off_macro_input, input) || input < 0x10000) return res;

        std::int32_t added = 0;
        for (std::size_t idx = 0; idx < g_units.size(); ++idx) {
            const UnitDefinition& u = g_units[idx];
            if (!u.macro_recruit || (u.branches_mask & 0x7u) == 0) continue;

            const RecruitAssessment a = assess_recruitment(idx, country, 0);
            if (!u.allow_country_modifier.empty() && !a.country_allowed) continue;
            if (u.allow_country_modifier.empty() && u.has_cap_modifiers() && a.cap <= 0) continue;

            for (std::int32_t b = 0; b <= 2; ++b) {
                if ((u.branches_mask & (1u << static_cast<std::uint32_t>(b))) == 0) continue;
                const std::uintptr_t model = preferred_model_for_branch(country, b);
                if (model < 0x10000) continue;

                MacroEntryDesc desc{};
                desc.model = reinterpret_cast<const void*>(model);
                desc.category = 0;
                desc.tag = kMacroTagMagic | static_cast<std::uint32_t>(idx);

                void* raw = allocate_macro_row_safe(g_macro_row_alloc);
                if (raw == nullptr) continue;
                void* built = new_macro_row_safe(raw, reinterpret_cast<void*>(parent), reinterpret_cast<void*>(input), &desc);
                if (built == nullptr) continue;
                adopt_macro_row_safe(list, &built);
                ++added;
            }
        }
        if (added > 0 && first(g_l_macro, 4)) {
            anvil::Host{}.info("edg-special-units: injected {} custom macro builder row(s)", added);
        }
    } catch (...) {
    }
    return res;
}

void detour_macro_row_update(void* content) noexcept {
    std::int32_t unit_idx = -1;
    const std::uintptr_t content_addr = reinterpret_cast<std::uintptr_t>(content);
    if (content_addr >= 0x10000) {
        std::uint32_t tag = 0;
        const std::uint32_t desc_off = g_off_macro_entry - g_off_macro_paint;
        if (fast_read(content_addr + desc_off + 0x0C, tag)) unit_idx = decode_macro_tag(tag);
    }

    if (unit_idx < 0) {
        g_hook_macro_row_update.next(content);
        return;
    }

    const UnitDefinition& u = g_units[static_cast<std::size_t>(unit_idx)];
    {
        ScopedZeroDucats zero_guard(u.recruit_zero_ducats);
        g_hook_macro_row_update.next(content);
    }

    std::uintptr_t win = 0;
    if (fast_read(content_addr + g_off_macro_paint_win, win) && win >= 0x10000) {
        if (void* textbox = lookup_macro_textbox_safe(win, "unit_name")) {
            if (!u.macro_name_key.empty()) {
                set_textbox_localised_safe(textbox, u.macro_name_key.c_str(), true);
            } else if (!u.title_key.empty()) {
                set_textbox_localised_safe(textbox, u.title_key.c_str(), true);
            } else {
                set_textbox_localised_safe(textbox, u.id.c_str(), false);
            }
        }
    }
}

bool detour_macro_row_tooltip(void* kind, void* context, void* tooltip) noexcept {
    std::int32_t unit_idx = -1;
    const std::uintptr_t kind_addr = reinterpret_cast<std::uintptr_t>(kind);
    if (kind_addr >= 0x10000) {
        std::uint32_t tag = 0;
        const std::uint32_t desc_off = g_off_macro_entry - g_off_macro_tooltip;
        if (fast_read(kind_addr + desc_off + 0x0C, tag)) unit_idx = decode_macro_tag(tag);
    }

    if (unit_idx < 0) return g_hook_macro_row_tooltip.next(kind, context, tooltip);

    const std::size_t idx = static_cast<std::size_t>(unit_idx);
    const UnitDefinition& u = g_units[idx];
    bool ok = false;
    {
        ScopedZeroDucats zero_guard(u.recruit_zero_ducats);
        ok = g_hook_macro_row_tooltip.next(kind, context, tooltip);
    }
    if (!ok || tooltip == nullptr) return ok;

    try {
        const std::uintptr_t country = active_player_country();
        const char* title_k = !u.title_key.empty() ? u.title_key.c_str() : (!u.macro_name_key.empty() ? u.macro_name_key.c_str() : u.id.c_str());
        append_localised_line_safe(tooltip, "\n\xA7Y", title_k, "\xA7!");

        GameString effects;
        effects.init_empty();
        if (build_country_modifier_effects_string(country, idx, &effects)) {
            (void)append_effects_to_string(tooltip, &effects);
        }
        destroy_game_string_safe(&effects);

        if (country >= 0x10000) {
            const bool zh = should_use_zh();
            const RecruitAssessment a = assess_recruitment(idx, country, 0);
            if (a.has_cap) {
                char buf[384] = {};
                const std::int32_t used = a.active + a.queued;
                const char* col = used < a.cap ? "\xA7G" : "\xA7R";
                const int n = zh
                    ? std::snprintf(buf, sizeof buf, "\n%s特殊兵种上限：%d / %d\xA7!（现役：\xA7Y%d\xA7!，训练中：\xA7Y%d\xA7!）", col, used,
                                    a.cap, a.active, a.queued)
                    : std::snprintf(buf, sizeof buf, "\n%sSpecial Unit Cap: %d / %d\xA7! (Active: \xA7Y%d\xA7!, Training: \xA7Y%d\xA7!)", col,
                                    used, a.cap, a.active, a.queued);
                if (n > 0) append_cstr_safe(tooltip, buf, static_cast<std::size_t>(n));
            }
            for (const RecruitCostEntry& c : u.recruit_costs) {
                std::int32_t have = 0;
                const bool afford = can_afford_single_cost(country, c, have);
                const std::string cost_s = format_milli_compact(c.amount_milli);
                const std::string have_s = format_milli_compact(have);
                const std::string rname = recruit_resource_display_name(c, zh);
                const bool is_penalty =
                    (c.kind == RecruitResourceKind::Corruption || c.kind == RecruitResourceKind::WarExhaustion);
                const char* col = afford ? "\xA7G" : "\xA7R";
                char buf[384] = {};
                const int n = zh
                    ? std::snprintf(buf, sizeof buf, "\n%s招募消耗（\xA7Y%s\xA7!%s）：%s%s\xA7!（当前：\xA7Y%s\xA7!）", col, rname.c_str(), col,
                                    is_penalty ? "+" : "-", cost_s.c_str(), have_s.c_str())
                    : std::snprintf(buf, sizeof buf, "\n%sRecruit Cost (\xA7Y%s\xA7!%s): %s%s\xA7! (Current: \xA7Y%s\xA7!)", col, rname.c_str(),
                                    col, is_penalty ? "+" : "-", cost_s.c_str(), have_s.c_str());
                if (n > 0) append_cstr_safe(tooltip, buf, static_cast<std::size_t>(n));
            }
        }
    } catch (...) {
    }
    return ok;
}

bool eval_macro_eligibility_common(anvil::FunctionHook<NativeEligibilityFn>& hook, bool is_subject, const void* country, const void* province,
                                   const void* model, std::int32_t category, std::uint8_t a5, std::uint8_t a6, const void* a7, std::uint8_t a8,
                                   std::uint8_t a9, std::uint8_t a10) noexcept {
    const void* sel_model = nullptr;
    const std::int32_t sel_unit = get_selected_macro_unit(sel_model);
    if (sel_unit >= 0 && category == 0 && model == sel_model) {
        if (is_subject) return false;
        const std::size_t idx = static_cast<std::size_t>(sel_unit);
        const UnitDefinition& u = g_units[idx];
        bool base_ok = false;
        {
            ScopedZeroDucats zero_guard(u.recruit_zero_ducats);
            base_ok = hook.next(country, province, model, category, a5, a6, a7, a8, a9, a10);
        }
        if (!base_ok) return false;
        const std::uintptr_t c_addr = reinterpret_cast<std::uintptr_t>(country);
        const std::uintptr_t p_addr = reinterpret_cast<std::uintptr_t>(province);
        const RecruitAssessment a = assess_recruitment(idx, c_addr, p_addr);
        if (!a.country_allowed || !a.province_allowed) return false;
        if (a.has_cap && a.remaining <= 0) return false;
        if (!can_afford_recruit_costs(c_addr, u)) return false;
        return true;
    }
    return hook.next(country, province, model, category, a5, a6, a7, a8, a9, a10);
}

bool detour_macro_prov_colour(const void* c, const void* p, const void* m, std::int32_t cat, std::uint8_t a5, std::uint8_t a6, const void* a7,
                              std::uint8_t a8, std::uint8_t a9, std::uint8_t a10) noexcept {
    return eval_macro_eligibility_common(g_hook_macro_prov_colour, false, c, p, m, cat, a5, a6, a7, a8, a9, a10);
}

bool detour_macro_subj_colour(const void* c, const void* p, const void* m, std::int32_t cat, std::uint8_t a5, std::uint8_t a6, const void* a7,
                              std::uint8_t a8, std::uint8_t a9, std::uint8_t a10) noexcept {
    return eval_macro_eligibility_common(g_hook_macro_subj_colour, true, c, p, m, cat, a5, a6, a7, a8, a9, a10);
}

bool detour_macro_prov_cursor(const void* c, const void* p, const void* m, std::int32_t cat, std::uint8_t a5, std::uint8_t a6, const void* a7,
                              std::uint8_t a8, std::uint8_t a9, std::uint8_t a10) noexcept {
    return eval_macro_eligibility_common(g_hook_macro_prov_cursor, false, c, p, m, cat, a5, a6, a7, a8, a9, a10);
}

bool detour_macro_prov_button(const void* c, const void* p, const void* m, std::int32_t cat, std::uint8_t a5, std::uint8_t a6, const void* a7,
                              std::uint8_t a8, std::uint8_t a9, std::uint8_t a10) noexcept {
    return eval_macro_eligibility_common(g_hook_macro_prov_button, false, c, p, m, cat, a5, a6, a7, a8, a9, a10);
}

bool detour_macro_recruit_in_province(const void* definition, const void* province) noexcept {
    std::int32_t unit_idx = -1;
    if (definition != nullptr) {
        MacroEntryDesc desc{};
        if (copy_memory(reinterpret_cast<std::uintptr_t>(definition), &desc, sizeof desc) && desc.category == 0) {
            unit_idx = decode_macro_tag(desc.tag);
        }
    }
    if (unit_idx < 0) return g_hook_macro_recruit.next(definition, province);

    const std::size_t idx = static_cast<std::size_t>(unit_idx);
    const UnitDefinition& u = g_units[idx];
    const std::uintptr_t country = active_player_country();
    const std::uintptr_t prov = reinterpret_cast<std::uintptr_t>(province);
    if (country < 0x10000 || prov < 0x10000) return false;
    const RecruitAssessment a = assess_recruitment(idx, country, prov);
    if (!a.country_allowed || !a.province_allowed) return false;
    if (a.has_cap && a.remaining <= 0) return false;
    if (!can_afford_recruit_costs(country, u)) return false;

    if (first(g_l_macro, 12)) {
        anvil::Host{}.info("edg-special-units: macro recruit click accepted for \"{}\" (active={}, queued={}, cap={})", u.id, a.active, a.queued,
                           a.has_cap ? a.cap : -1);
    }

    ScopedInt32 recruit_guard(t_recruiting_unit, unit_idx);
    ScopedZeroDucats zero_guard(u.recruit_zero_ducats);
    return g_hook_macro_recruit.next(definition, province);
}

bool detour_submit_macro_command(void* receiver, void** cmd_slot) noexcept {
    if (t_recruiting_unit >= 0 && cmd_slot != nullptr && *cmd_slot != nullptr) {
        set_command_unit(reinterpret_cast<std::uintptr_t>(*cmd_slot), static_cast<std::size_t>(t_recruiting_unit));
    }
    return g_hook_submit_cmd.next(receiver, cmd_slot);
}

void* detour_build_command_copy(const void* command, void* label) noexcept {
    void* copy = g_hook_cmd_copy.next(command, label);
    if (copy != nullptr && command != nullptr) {
        const std::int32_t unit_idx = lookup_command_unit(reinterpret_cast<std::uintptr_t>(command));
        if (unit_idx >= 0) set_command_unit(reinterpret_cast<std::uintptr_t>(copy), static_cast<std::size_t>(unit_idx));
    }
    return copy;
}

void* detour_build_command_destroy(void* command, std::uint32_t flags) noexcept {
    if (command != nullptr) erase_command_unit(reinterpret_cast<std::uintptr_t>(command));
    return g_hook_cmd_destroy.next(command, flags);
}

void detour_build_command_write(const void* command, void* writer) noexcept {
    g_hook_cmd_write.next(command, writer);
    if (command == nullptr || writer == nullptr || g_write_special_field_name == nullptr || g_write_literal == nullptr) return;
    const std::int32_t unit_idx = lookup_command_unit(reinterpret_cast<std::uintptr_t>(command));
    if (unit_idx >= 0 && static_cast<std::size_t>(unit_idx) < g_units.size()) {
        __try {
            g_write_special_field_name(writer, kFieldRegimentCat);
            g_write_literal(writer, g_units[static_cast<std::size_t>(unit_idx)].id.c_str(), false, false);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
}

void detour_build_command_read(void* command, void* reader, std::int32_t member) noexcept {
    if (member == kFieldRegimentCat && command != nullptr && reader != nullptr) {
        ensure_definitions();
        char val_buf[kMaxFlagKeyBytes] = {};
        std::size_t val_len = 0;
        if (!g_id_to_unit.empty() &&
            read_cstr_prefix(reinterpret_cast<std::uintptr_t>(reader) + g_off_cat_rhs + 4, val_buf, sizeof val_buf, val_len)) {
            const auto it = g_id_to_unit.find(std::string_view(val_buf, val_len));
            if (it != g_id_to_unit.end()) {
                set_command_unit(reinterpret_cast<std::uintptr_t>(command), it->second);
                if (first(g_l_macro, 12)) {
                    anvil::Host{}.info("edg-special-units: deserialized build command for \"{}\"", g_units[it->second].id);
                }
                return;
            }
        }
    }
    g_hook_cmd_read.next(command, reader, member);
}

bool command_passes_custom_checks(std::uintptr_t cmd_addr, std::size_t idx) noexcept {
    std::uint64_t owner_tag = 0;
    std::int32_t prov_id = 0;
    if (!fast_read(cmd_addr + g_off_cmd_owner, owner_tag)) return false;
    (void)fast_read(cmd_addr + g_off_cmd_owner + 0x10, prov_id);
    const std::uintptr_t country = country_of(owner_tag);
    const std::uintptr_t province = prov_id > 0 ? province_from_id(prov_id) : 0;
    if (country < 0x10000) return false;

    const UnitDefinition& u = g_units[idx];
    const RecruitAssessment a = assess_recruitment(idx, country, province);
    if (!a.country_allowed || !a.province_allowed) return false;
    if (a.has_cap && a.remaining <= 0) return false;
    if (!can_afford_recruit_costs(country, u)) return false;
    return true;
}

bool detour_build_command_validate(const void* command) noexcept {
    const std::uintptr_t cmd_addr = reinterpret_cast<std::uintptr_t>(command);
    std::int32_t unit_idx = lookup_command_unit(cmd_addr);
    if (unit_idx < 0) unit_idx = t_recruiting_unit;
    if (unit_idx < 0 || static_cast<std::size_t>(unit_idx) >= g_units.size()) return g_hook_cmd_validate.next(command);

    const std::size_t idx = static_cast<std::size_t>(unit_idx);
    const UnitDefinition& u = g_units[idx];
    bool ok = false;
    {
        ScopedZeroDucats zero_guard(u.recruit_zero_ducats);
        ok = g_hook_cmd_validate.next(command);
    }
    if (!ok) return false;
    return command_passes_custom_checks(cmd_addr, idx);
}

void detour_build_command_execute(void* command) noexcept {
    const std::uintptr_t cmd_addr = reinterpret_cast<std::uintptr_t>(command);
    const std::int32_t unit_idx = lookup_command_unit(cmd_addr);
    if (unit_idx < 0 || static_cast<std::size_t>(unit_idx) >= g_units.size()) {
        g_hook_cmd_execute.next(command);
        return;
    }
    const std::size_t idx = static_cast<std::size_t>(unit_idx);
    if (!command_passes_custom_checks(cmd_addr, idx)) {
        anvil::Host{}.info("edg-special-units: blocked queued build command for \"{}\" at execute (cap/license/cost exhausted)", g_units[idx].id);
        return;
    }
    const UnitDefinition& u = g_units[idx];
    if (first(g_l_macro, 12)) {
        anvil::Host{}.info("edg-special-units: executing macro build command for \"{}\" (zero_ducats={}, custom_costs={})", u.id,
                           u.recruit_zero_ducats, u.recruit_costs.size());
    }
    ScopedInt32 exec_guard(t_executing_cmd_unit, unit_idx);
    ScopedZeroDucats zero_guard(u.recruit_zero_ducats);
    g_hook_cmd_execute.next(command);
}

void on_military_created_by_command(anvil::Cpu& cpu) noexcept {
    std::int32_t unit_idx = lookup_command_unit(cpu.rsi);
    if (unit_idx < 0) unit_idx = t_executing_cmd_unit;
    if (unit_idx >= 0 && cpu.rax >= 0x10000) {
        set_construction_unit(cpu.rax, static_cast<std::size_t>(unit_idx));
    }
    cpu.r14 = cpu.rax;
    std::uint32_t edx = 0;
    (void)fast_read(cpu.rsi + 0x8C, edx);
    cpu.rdx = edx;
    cpu.rip = g_image + 0x26D019;
}

void detour_native_military_payment(void* country, std::int32_t category) noexcept {
    g_hook_mil_payment.next(country, category);
    const std::int32_t unit_idx = t_executing_cmd_unit;
    if (unit_idx >= 0 && static_cast<std::size_t>(unit_idx) < g_units.size() && country != nullptr) {
        deduct_recruit_costs(reinterpret_cast<std::uintptr_t>(country), g_units[static_cast<std::size_t>(unit_idx)]);
    }
}

void on_recruit_quote_cash_dispatch(anvil::Cpu& cpu) noexcept {
    if (t_zero_ducats) {
        cpu.rip = g_image + 0x34837E;
        return;
    }
    const std::uint32_t cat = static_cast<std::uint32_t>(cpu.r8);
    cpu.rip = g_image + (cat > 0xBu ? 0x348389 : 0x348373);
}

void on_military_construction_finished(anvil::Cpu& cpu) noexcept {
    const std::int32_t unit_idx = take_construction_unit(cpu.rdi);
    if (unit_idx >= 0 && static_cast<std::size_t>(unit_idx) < g_units.size() && cpu.rsi >= 0x10000) {
        std::uint64_t reg_id = 0;
        if (read_regiment_id(cpu.rsi, reg_id)) {
            set_regiment_instance(reg_id, static_cast<std::size_t>(unit_idx));
            if (first(g_l_macro, 8)) {
                anvil::Host{}.info("edg-special-units: trained regiment {:#x} (id {:#x}) delivered as unit \"{}\"", cpu.rsi, reg_id,
                                   g_units[static_cast<std::size_t>(unit_idx)].id);
            }
        }
    }
    (void)fast_write(cpu.rbp + 0x2C0, cpu.rsi);
    cpu.rip = g_image + 0x2522E5;
}

void on_military_queue_title_category(anvil::Cpu& cpu) noexcept {
    std::uint32_t cat = static_cast<std::uint32_t>(cpu.rdx);
    if (cat == 0 && cpu.rsi >= 0x10000 && g_off_mc_full_cat >= g_off_mc_tooltip_cat) {
        const std::uintptr_t full_con = cpu.rsi - static_cast<std::uintptr_t>(g_off_mc_full_cat - g_off_mc_tooltip_cat);
        const std::int32_t unit_idx = lookup_construction_unit(full_con);
        if (unit_idx >= 0 && static_cast<std::size_t>(unit_idx) < g_units.size()) {
            cat = static_cast<std::uint32_t>(kCustomCatBase + unit_idx);
            cpu.rdx = cat;
        }
    }
    cpu.rip = g_image + (cat != 0 ? 0x250F45 : 0x25100B);
}

void* detour_category_title(void* out, std::int32_t category) noexcept {
    if (category >= kCustomCatBase && static_cast<std::size_t>(category - kCustomCatBase) < g_units.size() && out != nullptr) {
        const UnitDefinition& u = g_units[static_cast<std::size_t>(category - kCustomCatBase)];
        const char* key = !u.title_key.empty() ? u.title_key.c_str() : (!u.macro_name_key.empty() ? u.macro_name_key.c_str() : u.id.c_str());
        if (g_localise != nullptr) {
            __try {
                return g_localise(out, key, nullptr, nullptr);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
        }
    }
    return g_hook_cat_title.next(out, category);
}

void detour_mc_write(const void* construction, void* writer) noexcept {
    g_hook_mc_write.next(construction, writer);
    if (construction == nullptr || writer == nullptr || g_write_special_field_name == nullptr || g_write_literal == nullptr) return;
    const std::int32_t unit_idx = lookup_construction_unit(reinterpret_cast<std::uintptr_t>(construction));
    if (unit_idx >= 0 && static_cast<std::size_t>(unit_idx) < g_units.size()) {
        __try {
            g_write_special_field_name(writer, kFieldRegimentCat);
            g_write_literal(writer, g_units[static_cast<std::size_t>(unit_idx)].id.c_str(), false, false);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
}

void detour_mc_read(void* construction, void* reader, std::int32_t member) noexcept {
    if (member == kFieldRegimentCat && construction != nullptr && reader != nullptr) {
        ensure_definitions();
        char val_buf[kMaxFlagKeyBytes] = {};
        std::size_t val_len = 0;
        if (!g_id_to_unit.empty() &&
            read_cstr_prefix(reinterpret_cast<std::uintptr_t>(reader) + g_off_cat_rhs + 4, val_buf, sizeof val_buf, val_len)) {
            const auto it = g_id_to_unit.find(std::string_view(val_buf, val_len));
            if (it != g_id_to_unit.end()) {
                set_construction_unit(reinterpret_cast<std::uintptr_t>(construction), it->second);
                return;  // leave engine +0xA8 at 0
            }
        }
    }
    g_hook_mc_read.next(construction, reader, member);
}

}  // namespace edg::special_units::detail

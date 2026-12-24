#include "modules/edg_special_units/ui_combat_hooks.hpp"

#include "modules/edg_special_units/definitions.hpp"
#include "modules/edg_special_units/runtime_store.hpp"

#include <cstdio>

namespace edg::special_units::detail {

// ---- regiment modifiers, scoped flag reader, gate ----
void* detour_regiment_modifiers(const void* regiment, void* out) noexcept {
    void* result = g_hook_modifiers.next(regiment, out);
    if (out == nullptr || regiment == nullptr) return result;
    const std::int32_t unit_idx = match_ours(reinterpret_cast<std::uintptr_t>(regiment));
    if (unit_idx < 0) return result;

    if (fill_modifier_guarded(out, reinterpret_cast<std::uintptr_t>(regiment), static_cast<std::size_t>(unit_idx))) {
        if (g_fills.fetch_add(1, std::memory_order_relaxed) == 0) {
            anvil::Host{}.info("edg-special-units: first modifier fill applied (unit \"{}\", regiment {:#x})",
                               g_units[static_cast<std::size_t>(unit_idx)].id, reinterpret_cast<std::uint64_t>(regiment));
        }
    } else if (first(g_l_error, 4)) {
        anvil::Host{}.error("edg-special-units: adding modifiers failed for unit \"{}\"", g_units[static_cast<std::size_t>(unit_idx)].id);
    }
    return result;
}

bool reader_value_is_yes(std::uintptr_t reader) noexcept {
    char text[8] = {};
    std::size_t len = 0;
    if (!read_cstr_prefix(reader + kReaderValue + 4, text, sizeof text, len)) return false;
    return iequals_ascii(std::string_view(text, len), "yes");
}

void set_flagged_def(std::uintptr_t mod_addr, std::size_t unit_idx, bool yes) noexcept {
    try {
        std::unique_lock lock(g_flagged_mutex);
        if (yes) g_flagged_defs[mod_addr] = unit_idx;
        else g_flagged_defs.erase(mod_addr);
    } catch (...) {
    }
}

void detour_read_scoped(void* modifier, void* reader, std::int32_t member) noexcept {
    ensure_definitions();
    if (modifier != nullptr && reader != nullptr && g_max_flag_len > 0) {
        char key_buf[kMaxFlagKeyBytes] = {};
        std::size_t key_len = 0;
        const std::size_t read_limit = std::min(g_max_flag_len + 1, kMaxFlagKeyBytes);
        if (read_cstr_prefix(reinterpret_cast<std::uintptr_t>(reader) + kReaderKey, key_buf, read_limit, key_len)) {
            const auto it = g_flag_name_to_unit.find(std::string_view(key_buf, key_len));
            if (it != g_flag_name_to_unit.end()) {
                const bool yes = reader_value_is_yes(reinterpret_cast<std::uintptr_t>(reader));
                const std::size_t unit_idx = it->second;
                set_flagged_def(reinterpret_cast<std::uintptr_t>(modifier), unit_idx, yes);
                if (first(g_l_flag, 8)) {
                    char name[96] = {};
                    const char* shown =
                        definition_name(reinterpret_cast<std::uintptr_t>(modifier), name, sizeof name) ? name : "(name not read yet)";
                    anvil::Host{}.info("edg-special-units: modifier \"{}\" {} as unit \"{}\" own (flag key \"{}\", engine +0x154 untouched)",
                                       shown, yes ? "registered" : "unregistered", g_units[unit_idx].id, std::string_view(key_buf, key_len));
                }
                return;
            }
        }
    }
    g_hook_reader.next(modifier, reader, member);
}

bool detour_gate(void* definition_address) noexcept {
    return lookup_flagged_unit(definition_address) >= 0 || g_hook_gate.next(definition_address);
}

// ---- unit panel & reorganize window bands ----
void on_panel_band(anvil::Cpu& cpu) noexcept {
    ensure_definitions();
    const std::int32_t loop_cat = static_cast<std::int32_t>(cpu.rbx);
    std::int32_t category = -1;
    bool match = fast_read(cpu.rax + g_off_category, category) && category == loop_cat;
    if (!match && loop_cat >= 0 && loop_cat < 23 && (g_used_bands_mask & (1u << static_cast<std::uint32_t>(loop_cat))) != 0) {
        const std::int32_t unit_idx = match_ours(cpu.rax);
        if (unit_idx >= 0 && g_units[static_cast<std::size_t>(unit_idx)].band_id == loop_cat) {
            match = true;
            if (first(g_l_band, 4)) {
                anvil::Host{}.info("edg-special-units: unit \"{}\" band shown in unit panel (regiment {:#x})",
                                   g_units[static_cast<std::size_t>(unit_idx)].id, cpu.rax);
            }
        }
    }
    cpu.rip = g_image + (match ? 0x144BE57 : 0x144BE72);
}

void on_reorg_band(anvil::Cpu& cpu) noexcept {
    ensure_definitions();
    const std::int32_t loop_cat = static_cast<std::int32_t>(cpu.rsi);
    std::int32_t category = -1;
    bool match = fast_read(cpu.rax + g_off_category, category) && category == loop_cat;
    if (!match && loop_cat >= 0 && loop_cat < 23 && (g_used_bands_mask & (1u << static_cast<std::uint32_t>(loop_cat))) != 0) {
        const std::int32_t unit_idx = match_ours(cpu.rax);
        if (unit_idx >= 0 && g_units[static_cast<std::size_t>(unit_idx)].band_id == loop_cat) match = true;
    }
    cpu.rip = g_image + (match ? 0x1457674 : 0x145768D);
}

// ---- Stage 2: custom DDS band sprite swap & stock sprite restoration ----
bool read_icon_sprite_raw(std::uintptr_t icon, char* out_buf, std::size_t out_cap, std::size_t& out_len) noexcept {
    out_len = 0;
    if (icon < 0x10000 || out_buf == nullptr || out_cap == 0) return false;
    std::uintptr_t vtable = 0, fn_addr = 0;
    if (!fast_read(icon, vtable) || vtable < 0x10000) return false;
    if (!fast_read(vtable + g_icon_sprite_get_slot, fn_addr) || fn_addr < 0x10000) return false;
    using GetterFn = const void* (*)(void*);
    const void* str_ptr = nullptr;
    __try {
        str_ptr = reinterpret_cast<GetterFn>(fn_addr)(reinterpret_cast<void*>(icon));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        str_ptr = nullptr;
    }
    if (str_ptr == nullptr) return false;
    return game_string_read(reinterpret_cast<std::uintptr_t>(str_ptr), out_buf, out_cap, out_len);
}

bool set_icon_sprite_raw(std::uintptr_t icon, const char* name, std::size_t name_len) noexcept {
    if (icon < 0x10000 || name == nullptr || name_len == 0 || g_append == nullptr || g_string_destroy == nullptr) return false;
    std::uintptr_t vtable = 0, fn_addr = 0;
    if (!fast_read(icon, vtable) || vtable < 0x10000) return false;
    if (!fast_read(vtable + g_icon_sprite_set_slot, fn_addr) || fn_addr < 0x10000) return false;
    using SetterFn = void (*)(void*, const void*);
    GameString gs;
    gs.init_empty();
    bool ok = false;
    __try {
        __try {
            g_append(gs.get(), name, name_len);
            reinterpret_cast<SetterFn>(fn_addr)(reinterpret_cast<void*>(icon), gs.get());
            ok = true;
        } __finally {
            g_string_destroy(gs.get());
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    return ok;
}

void call_icon_show_raw(std::uintptr_t icon) noexcept {
    if (icon < 0x10000) return;
    std::uintptr_t vtable = 0, fn_addr = 0;
    if (!fast_read(icon, vtable) || vtable < 0x10000) return;
    if (!fast_read(vtable + 0x300, fn_addr) || fn_addr < 0x10000) return;
    using ShowFn = void (*)(void*);
    __try {
        reinterpret_cast<ShowFn>(fn_addr)(reinterpret_cast<void*>(icon));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void apply_band_sprite(std::uintptr_t icon, std::uintptr_t regiment, std::int32_t loop_cat, bool is_reorg) noexcept {
    if (icon < 0x10000 || loop_cat < 0 || loop_cat >= 23) return;
    ensure_definitions();

    const int kind = is_reorg ? 1 : 0;
    const std::int32_t unit_idx = match_ours(regiment);
    const std::string* custom_gfx = nullptr;
    if (unit_idx >= 0 && static_cast<std::size_t>(unit_idx) < g_units.size()) {
        const UnitDefinition& u = g_units[static_cast<std::size_t>(unit_idx)];
        const std::string& candidate = is_reorg ? u.reorg_band_gfx : u.army_band_gfx;
        if (!candidate.empty()) custom_gfx = &candidate;
    }

    char cur_buf[256] = {};
    std::size_t cur_len = 0;
    const bool has_cur = read_icon_sprite_raw(icon, cur_buf, sizeof cur_buf, cur_len);
    const std::string_view cur_sv(cur_buf, has_cur ? cur_len : 0);

    if (custom_gfx != nullptr) {
        try {
            std::lock_guard lock(g_band_sprite_mutex);
            if (!g_stock_band_cached[kind][loop_cat] && has_cur && !cur_sv.empty() && cur_sv != *custom_gfx) {
                g_stock_band_sprites[kind][loop_cat].assign(cur_sv);
                g_stock_band_cached[kind][loop_cat] = true;
            }
        } catch (...) {
        }
        if (!has_cur || cur_sv != *custom_gfx) {
            if (set_icon_sprite_raw(icon, custom_gfx->data(), custom_gfx->size()) && first(g_l_band_gfx, 8)) {
                anvil::Host{}.info("edg-special-units: applied custom {} band sprite \"{}\" for unit \"{}\"",
                                   is_reorg ? "reorg" : "army", *custom_gfx, g_units[static_cast<std::size_t>(unit_idx)].id);
            }
        }
        return;
    }

    std::string stock;
    try {
        std::lock_guard lock(g_band_sprite_mutex);
        if (g_stock_band_cached[kind][loop_cat]) stock = g_stock_band_sprites[kind][loop_cat];
    } catch (...) {
    }
    if (!stock.empty() && (!has_cur || cur_sv != stock)) {
        (void)set_icon_sprite_raw(icon, stock.data(), stock.size());
    }
}

void on_army_band_show(anvil::Cpu& cpu) noexcept {
    apply_band_sprite(cpu.rsi, cpu.rax, static_cast<std::int32_t>(cpu.rbx), false);
    call_icon_show_raw(cpu.rsi);
    cpu.rip = g_image + 0x144BE72;
}

void on_reorg_band_show(anvil::Cpu& cpu) noexcept {
    apply_band_sprite(cpu.rbx, cpu.rax, static_cast<std::int32_t>(cpu.rsi), true);
    call_icon_show_raw(cpu.rbx);
    cpu.rip = g_image + 0x1457680;
}

// ---- regiment tooltip (call redirect at 0x144CEBA: mov rcx, r14; call 0x140AE5630) ----
bool build_modifier_effects_string(std::uintptr_t regiment, std::size_t unit_idx, GameString* out_effects) noexcept {
    if (g_modifier_create == nullptr || g_modifier_destroy == nullptr || g_describe == nullptr || g_string_destroy == nullptr) return false;
    if (g_modifier_size == 0 || g_modifier_size > kMaxModifierStorage) return false;
    alignas(16) std::uint8_t storage[kMaxModifierStorage] = {};
    void* modifier = nullptr;
    bool ok = false;
    __try {
        modifier = g_modifier_create(storage);
        if (modifier != nullptr) {
            __try {
                (void)fill_modifier_raw(modifier, regiment, unit_idx);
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

bool append_effects_to_string(void* out_str, const GameString* effects) noexcept {
    if (out_str == nullptr || effects == nullptr || g_append == nullptr) return false;
    __try {
        g_append(out_str, "\n", 1);
        const std::uint64_t len = effects->length();
        if (len != 0 && len < kMaxDefinitionFileBytes) g_append(out_str, effects->data(), len);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool build_full_tooltip_string(void* out_str, std::uintptr_t regiment, std::size_t unit_idx) noexcept {
    const UnitDefinition& u = g_units[unit_idx];
    if (g_localise == nullptr || g_append == nullptr || g_string_destroy == nullptr) return false;

    GameString effects;
    effects.init_empty();
    if (!build_modifier_effects_string(regiment, unit_idx, &effects)) {
        __try {
            g_string_destroy(effects.get());
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        return false;
    }

    GameString built;
    built.init_empty();
    bool transferred = false;
    __try {
        __try {
            g_localise(built.get(), u.title_key.c_str(), nullptr, nullptr);
            g_append(built.get(), "\n", 1);
            const std::uint64_t len = effects.length();
            if (len != 0 && len < kMaxDefinitionFileBytes) g_append(built.get(), effects.data(), len);
            std::memcpy(out_str, built.b, sizeof built.b);
            transferred = true;
        } __finally {
            if (!transferred) g_string_destroy(built.get());
            g_string_destroy(effects.get());
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        transferred = false;
    }
    return transferred;
}

void* detour_tooltip_title(const void* regiment, void* out) noexcept {
    const std::uintptr_t reg = reinterpret_cast<std::uintptr_t>(regiment);
    const std::int32_t unit_idx = match_ours(reg);
    if (unit_idx < 0 || out == nullptr) return g_hook_tooltip.next(regiment, out);

    const std::size_t idx = static_cast<std::size_t>(unit_idx);
    const UnitDefinition& u = g_units[idx];

    if (u.title_key.empty()) {
        void* res = g_hook_tooltip.next(regiment, out);
        if (res == nullptr) return nullptr;
        GameString effects;
        effects.init_empty();
        if (build_modifier_effects_string(reg, idx, &effects)) {
            (void)append_effects_to_string(res, &effects);
        }
        __try {
            g_string_destroy(effects.get());
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        if (first(g_l_tooltip, 4)) {
            anvil::Host{}.info("edg-special-units: unit \"{}\" tooltip appended to stock title (regiment {:#x})", u.id, reg);
        }
        return res;
    }

    if (build_full_tooltip_string(out, reg, idx)) {
        if (first(g_l_tooltip, 4)) {
            anvil::Host{}.info("edg-special-units: unit \"{}\" tooltip written (regiment {:#x})", u.id, reg);
        }
        return out;
    }
    return g_hook_tooltip.next(regiment, out);
}

// ---- modifier tooltip "affects only" line (using local stack GameStrings) ----
bool affects_line(const char* key, std::uintptr_t tooltip) noexcept {
    if (key == nullptr || key[0] == '\0' || tooltip == 0 || g_label_format == 0 || g_localise == nullptr || g_line_layout == nullptr ||
        g_append == nullptr || g_string_destroy == nullptr) {
        return false;
    }
    GameString line;
    GameString layout;
    line.init_empty();
    layout.init_empty();
    bool ok = false;
    __try {
        __try {
            g_localise(line.get(), key, nullptr, nullptr);
            const std::uintptr_t laid = reinterpret_cast<std::uintptr_t>(
                g_line_layout(layout.get(), reinterpret_cast<void*>(g_label_format), line.get()));
            std::uint64_t length = 0, capacity = 0;
            std::uintptr_t text = 0;
            if (laid != 0 && fast_read(laid + 0x10, length) && fast_read(laid + 0x18, capacity) && length < kMaxDefinitionFileBytes) {
                text = capacity < 16 ? laid : (fast_read(laid, text) ? text : 0);
            }
            if (text != 0 && length != 0) g_append(reinterpret_cast<void*>(tooltip), reinterpret_cast<const char*>(text), length);
            ok = true;
        } __finally {
            g_string_destroy(layout.get());
            g_string_destroy(line.get());
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    return ok;
}

void on_affects_only(anvil::Cpu& cpu) noexcept {
    ensure_definitions();
    const std::int32_t unit_idx = lookup_flagged_unit(reinterpret_cast<void*>(cpu.rsi));
    if (unit_idx < 0) {
        std::int32_t stock_flag = -1;
        (void)fast_read(cpu.rsi + kFlagOffset, stock_flag);
        cpu.rcx = static_cast<std::uint64_t>(static_cast<std::uint32_t>(stock_flag));
        cpu.rip = g_image + 0x8EC630;
        return;
    }

    const UnitDefinition& u = g_units[static_cast<std::size_t>(unit_idx)];
    if (!u.affects_only_key.empty()) {
        if (affects_line(u.affects_only_key.c_str(), cpu.rdi) && first(g_l_affects, 8)) {
            anvil::Host{}.info("edg-special-units: modifier tooltip got \"affects only\" line for unit \"{}\" (definition {:#x})", u.id, cpu.rsi);
        }
    }
    cpu.rip = g_image + 0x8ECE32;
}

}  // namespace edg::special_units::detail

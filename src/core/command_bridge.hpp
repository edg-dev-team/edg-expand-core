#pragma once

// Shared SEH-isolated bridge for EU4's CCustomGuiDatabase and native MP-safe
// CClickCustomButtonCommand submission (EU4 1.37.5 Steam x64).
//
// All SEH blocks live strictly inside POD-only leaf functions so MSVC /W4 never
// emits C2712/C2713 unwind warnings.

#include "core/game_bridge.hpp"
#include "symbols.gen.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace edg::core {

// Verified CCustomGuiDatabase & CCustomButton / CCustomWindow offsets on EU4 1.37.5 Steam x64
inline constexpr std::size_t kCustomGuiButtonsDataOff = 0x08;
inline constexpr std::size_t kCustomGuiButtonsCountOff = 0x14;
inline constexpr std::size_t kCustomGuiWindowsDataOff = 0x50;
inline constexpr std::size_t kCustomGuiWindowsCountOff = 0x5C;

inline constexpr std::size_t kCustomObjNameOff = 0x10;           // std::string
inline constexpr std::size_t kCustomObjPotentialVecOff = 0x38;   // CTrigger**
inline constexpr std::size_t kCustomObjPotentialCountOff = 0x44; // int32_t
inline constexpr std::size_t kCustomBtnTooltipKeyOff = 0xA8;     // std::string
inline constexpr std::size_t kCustomBtnTriggerListOff = 0x100;   // CAndTrigger base
inline constexpr std::size_t kCustomBtnTriggerVecOff = 0x108;    // CTrigger**
inline constexpr std::size_t kCustomBtnTriggerCountOff = 0x114;  // int32_t
inline constexpr std::size_t kCustomBtnEffectOff = 0x178;        // CEffect
inline constexpr std::size_t kClickCustomButtonCmdSize = 0x88;

inline constexpr std::size_t kScopeFromPtrOff = 0x18;            // CEventScope* FROM

inline std::uintptr_t custom_gui_database_ptr() noexcept {
    if (g_layout.custom_gui_db_slot == 0) return 0;
    std::uintptr_t db = 0;
    if (!safe_read(g_layout.custom_gui_db_slot, db) || db < 0x10000) return 0;
    return db;
}

// Quietly searches a CCustomGuiDatabase pointer array by exact script name
// without invoking EU4's error-logging GetCustomButton/GetCustomWindow.
inline const void* find_custom_gui_entry(std::size_t data_off, std::size_t count_off,
                                         std::string_view name) noexcept {
    if (name.empty()) return nullptr;
    const std::uintptr_t db = custom_gui_database_ptr();
    if (db == 0) return nullptr;

    std::uintptr_t data_ptr = 0;
    std::int32_t count = 0;
    if (!safe_read(db + data_off, data_ptr) || data_ptr < 0x10000 ||
        !safe_read(db + count_off, count) || count <= 0 || count > 65536) {
        return nullptr;
    }

    for (std::int32_t i = 0; i < count; ++i) {
        std::uintptr_t entry = 0;
        if (!safe_read(data_ptr + static_cast<std::size_t>(i) * 8, entry) || entry < 0x10000) continue;
        if (game_string_equals(entry + kCustomObjNameOff, name)) {
            return reinterpret_cast<const void*>(entry);
        }
    }
    return nullptr;
}

inline const void* find_custom_button_ptr(std::string_view name) noexcept {
    return find_custom_gui_entry(kCustomGuiButtonsDataOff, kCustomGuiButtonsCountOff, name);
}

inline const void* find_custom_window_ptr(std::string_view name) noexcept {
    return find_custom_gui_entry(kCustomGuiWindowsDataOff, kCustomGuiWindowsCountOff, name);
}

// Evaluates a CTrigger** vector inside a CCustomWindow or CCustomButton under SEH.
// When province_id > 0: THIS/ROOT = province_id, FROM = player_tag.
// When province_id <= 0: THIS/ROOT = player_tag, FROM = player_tag.
inline bool eval_custom_trigger_vec_seh(const void* obj, std::size_t vec_off, std::size_t count_off,
                                        std::uint64_t player_tag, std::int32_t province_id) noexcept {
    if (obj == nullptr || !tag_is_valid(player_tag)) return false;
    auto scope_ctor = anvil::Host{}.function<sym::Types::scope_ctor>(sym::scope_ctor);
    auto scope_dtor = anvil::Host{}.function<sym::Types::scope_dtor>(sym::scope_dtor);
    if (!scope_ctor || !scope_dtor) return false;

    const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(obj);
    std::uintptr_t vec_ptr = 0;
    std::int32_t count = 0;
    if (!safe_read(base + vec_off, vec_ptr) || !safe_read(base + count_off, count)) return false;
    if (count <= 0) return true;
    if (vec_ptr < 0x10000 || count > 4096) return false;

    alignas(16) std::uint8_t from_buf[kScopeBytes]{};
    alignas(16) std::uint8_t main_buf[kScopeBytes]{};
    bool result = true;
    __try {
        scope_ctor(from_buf, player_tag, 0, 0);
        if (province_id > 0) {
            scope_ctor(main_buf, kInvalidTag, province_id, 0);
        } else {
            scope_ctor(main_buf, player_tag, 0, 0);
        }

        void* orig_from = nullptr;
        std::memcpy(&orig_from, main_buf + kScopeFromPtrOff, sizeof(orig_from));
        void* from_ptr = from_buf;
        std::memcpy(main_buf + kScopeFromPtrOff, &from_ptr, sizeof(from_ptr));

        using EvalFn = bool (*)(void*, void*);
        for (std::int32_t i = 0; i < count; ++i) {
            void* trig = reinterpret_cast<void* const*>(vec_ptr)[i];
            if (trig == nullptr) continue;
            void** vt = *reinterpret_cast<void***>(trig);
            if (vt == nullptr || vt[6] == nullptr) continue;
            if (!reinterpret_cast<EvalFn>(vt[6])(trig, main_buf)) {
                result = false;
                break;
            }
        }

        std::memcpy(main_buf + kScopeFromPtrOff, &orig_from, sizeof(orig_from));
        scope_dtor(main_buf);
        scope_dtor(from_buf);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        result = false;
    }
    return result;
}

inline bool eval_custom_window_potential(const void* win, std::uint64_t player_tag, std::int32_t province_id) noexcept {
    if (win == nullptr) return true;
    return eval_custom_trigger_vec_seh(win, kCustomObjPotentialVecOff, kCustomObjPotentialCountOff,
                                       player_tag, province_id);
}

inline bool eval_custom_button_potential(const void* btn, std::uint64_t player_tag, std::int32_t province_id) noexcept {
    if (btn == nullptr) return false;
    return eval_custom_trigger_vec_seh(btn, kCustomObjPotentialVecOff, kCustomObjPotentialCountOff,
                                       player_tag, province_id);
}

inline bool eval_custom_button_trigger(const void* btn, std::uint64_t player_tag, std::int32_t province_id) noexcept {
    if (btn == nullptr) return false;
    return eval_custom_trigger_vec_seh(btn, kCustomBtnTriggerVecOff, kCustomBtnTriggerCountOff,
                                       player_tag, province_id);
}

// POD SEH leaf extracting trigger description and effect description into GameString buffers.
inline bool call_custom_button_desc_seh(const void* btn, std::uint64_t player_tag, std::int32_t province_id,
                                        void* out_trig_gs, void* out_eff_gs) noexcept {
    if (btn == nullptr || !tag_is_valid(player_tag)) return false;
    auto scope_ctor = anvil::Host{}.function<sym::Types::scope_ctor>(sym::scope_ctor);
    auto scope_dtor = anvil::Host{}.function<sym::Types::scope_dtor>(sym::scope_dtor);
    auto trig_desc = anvil::Host{}.function<sym::Types::trigger_list_describe>(sym::trigger_list_describe);
    if (!scope_ctor || !scope_dtor) return false;

    alignas(16) std::uint8_t from_buf[kScopeBytes]{};
    alignas(16) std::uint8_t main_buf[kScopeBytes]{};
    bool ok = false;
    __try {
        scope_ctor(from_buf, player_tag, 0, 0);
        if (province_id > 0) {
            scope_ctor(main_buf, kInvalidTag, province_id, 0);
        } else {
            scope_ctor(main_buf, player_tag, 0, 0);
        }
        void* orig_from = nullptr;
        std::memcpy(&orig_from, main_buf + kScopeFromPtrOff, sizeof(orig_from));
        void* from_ptr = from_buf;
        std::memcpy(main_buf + kScopeFromPtrOff, &from_ptr, sizeof(from_ptr));

        const auto* bytes = reinterpret_cast<const std::uint8_t*>(btn);

        if (out_trig_gs != nullptr && trig_desc != nullptr) {
            // Note: CAndTrigger::GetDesc writes into a returned stack/output GameString
            alignas(16) std::uint8_t tmp_gs[32]{};
            std::uint64_t cap = 15;
            std::memcpy(tmp_gs + 0x18, &cap, sizeof(cap));
            trig_desc(bytes + kCustomBtnTriggerListOff, tmp_gs, main_buf, false, 0, false);
            std::memcpy(out_trig_gs, tmp_gs, sizeof(tmp_gs));
            // Do not free tmp_gs — ownership moved to caller's GameString
        }

        if (out_eff_gs != nullptr) {
            void* eff = const_cast<std::uint8_t*>(bytes + kCustomBtnEffectOff);
            void** vt = *reinterpret_cast<void***>(eff);
            if (vt != nullptr && vt[11] != nullptr) {
                // Verified against 0x149b31f..0x149b38a: 7 args, callee takes ownership of prefix_gs.
                using EffDescFn = void* (*)(void*, void*, void*, bool, void*, std::int32_t, bool);
                alignas(16) std::uint8_t empty_prefix[32]{};
                alignas(16) std::uint8_t tmp_gs[32]{};
                std::uint64_t cap = 15;
                std::memcpy(empty_prefix + 0x18, &cap, sizeof(cap));
                reinterpret_cast<EffDescFn>(vt[11])(eff, tmp_gs, main_buf, false, empty_prefix, 0, false);
                std::memcpy(out_eff_gs, tmp_gs, sizeof(tmp_gs));
            }
        }

        std::memcpy(main_buf + kScopeFromPtrOff, &orig_from, sizeof(orig_from));
        scope_dtor(main_buf);
        scope_dtor(from_buf);
        ok = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    return ok;
}

inline void describe_custom_button_raw(const void* btn, std::uint64_t player_tag, std::int32_t province_id,
                                       std::string& out_title, std::string& out_trigger, std::string& out_effect) {
    out_title.clear();
    out_trigger.clear();
    out_effect.clear();
    if (btn == nullptr) return;

    const std::string tkey = copy_game_string(reinterpret_cast<std::uintptr_t>(btn) + kCustomBtnTooltipKeyOff);
    if (!tkey.empty()) {
        if (auto loc = try_localise_key(tkey.c_str())) {
            out_title = std::move(*loc);
        } else {
            out_title = tkey;
        }
    }

    GameString trig_gs;
    GameString eff_gs;
    if (call_custom_button_desc_seh(btn, player_tag, province_id, trig_gs.raw(), eff_gs.raw())) {
        out_trigger = trig_gs.to_string();
        out_effect = eff_gs.to_string();
    }
}

// Obtains active CSession* via (*(g_root + 0x1E00))->vtable[+0x80]().
inline void* current_session_ptr_seh() noexcept {
    const std::uintptr_t root = game_root_ptr();
    if (root == 0) return nullptr;
    std::uintptr_t idler = 0;
    if (!safe_read(root + g_layout.root_idler, idler) || idler < 0x10000) return nullptr;
    std::uintptr_t vt = 0;
    std::uintptr_t fn_addr = 0;
    if (!safe_read(idler, vt) || vt < 0x10000) return nullptr;
    if (!safe_read(vt + g_layout.idler_get_session_slot, fn_addr) || fn_addr < 0x10000) return nullptr;
    using GetSessionFn = void* (*)(void*);
    __try {
        return reinterpret_cast<GetSessionFn>(fn_addr)(reinterpret_cast<void*>(idler));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

inline bool session_can_post_commands(void* session) noexcept {
    if (session == nullptr) return false;
    const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(session);
    std::uintptr_t server = 0;
    std::uint8_t dummy = 0;
    std::uint8_t allowed = 0;
    if (!safe_read(s + g_layout.session_server, server) || server == 0) return false;
    (void)safe_read(s + g_layout.session_dummy, dummy);
    (void)safe_read(s + g_layout.session_allowed, allowed);
    return dummy != 0 || allowed != 0;
}

// Posts a native MP-safe CClickCustomButtonCommand (token 0x3EAF) to EU4's session queue.
// When province_id > 0: province-scoped click (target_tag = "---", province = province_id).
// When province_id <= 0: country-scoped click (target_tag = player_tag, province = -1).
inline bool post_click_custom_button_seh(std::uint64_t player_tag, const char* button_name,
                                         std::int32_t province_id) noexcept {
    if (!tag_is_valid(player_tag) || button_name == nullptr || button_name[0] == '\0') return false;

    void* session = current_session_ptr_seh();
    if (!session_can_post_commands(session)) return false;

    auto cmd_new = anvil::Host{}.function<sym::Types::allocate_macro_row>(sym::allocate_macro_row);
    auto cmd_ctor = anvil::Host{}.function<sym::Types::click_custom_button_ctor>(sym::click_custom_button_ctor);
    auto cmd_post = anvil::Host{}.function<sym::Types::command_post>(sym::command_post);
    auto str_from = anvil::Host{}.function<sym::Types::cstring_from_text>(sym::cstring_from_text);
    if (!cmd_new || !cmd_ctor || !cmd_post || !str_from) return false;

    bool posted = false;
    __try {
        void* raw_cmd = cmd_new(kClickCustomButtonCmdSize);
        if (raw_cmd == nullptr) return false;

        // CClickCustomButtonCommand::ctor takes ownership of name_gs and calls string_free(name_gs).
        alignas(16) std::uint8_t name_gs[32]{};
        const std::uint64_t init_cap = 15;
        std::memcpy(name_gs + 0x18, &init_cap, sizeof(init_cap));
        str_from(name_gs, button_name);

        const std::uint64_t target_tag = (province_id > 0) ? kInvalidTag : player_tag;
        const std::int32_t prov_arg = (province_id > 0) ? province_id : -1;
        void* built = cmd_ctor(raw_cmd, player_tag, name_gs, target_tag, prov_arg);
        if (built == nullptr) return false;

        posted = cmd_post(session, built);
        if (!posted) {
            // Session refused the command: invoke its virtual deleting destructor (vtable slot 0).
            void** vt = *reinterpret_cast<void***>(built);
            if (vt != nullptr && vt[0] != nullptr) {
                using DtorFn = void* (*)(void*, std::uint32_t);
                reinterpret_cast<DtorFn>(vt[0])(built, 1u);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        posted = false;
    }
    return posted;
}

}  // namespace edg::core

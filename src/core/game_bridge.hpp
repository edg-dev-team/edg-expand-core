#pragma once

// Shared EU4 1.37.5 Steam x64 native memory & call bridge for EDG Expand Core:
//   - SEH-isolated POD memory helpers (pure leaf functions, no unwindable C++ objects)
//   - GameString RAII using EU4's native CRT heap (cstring_from_text / string_free)
//   - Localisation lookup & EU4 CString append
//   - CEventScope -> CCountry* / CProvince* resolution
//   - Native country/province CVariables lookup & write
//   - Diplomatic relations excess reads & monthly power income wrapper

#include <anvil/anvil.hpp>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "core/game_layout.hpp"
#include "core/text_utils.hpp"
#include "symbols.gen.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>

namespace edg::core {

inline constexpr std::size_t kTokenBytes = 0x208;
inline constexpr std::size_t kScopeTargetBytes = 0x218;
inline constexpr std::size_t kScopeBytes = 0xD0;
inline constexpr std::size_t kTokenTextOffset = 4;

// Invalid EU4 CCountryTag ("---", valid byte at +7 == 0)
inline constexpr std::uint64_t kInvalidTag = 0x00000000002D2D2DULL;

// --- SEH-safe POD memory helpers (no C++ unwinding objects allowed) ---

template <class T>
inline bool safe_read(std::uintptr_t addr, T& out) noexcept {
    if (addr < 0x10000) return false;
    __try {
        std::memcpy(&out, reinterpret_cast<const void*>(addr), sizeof(T));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

template <class T>
inline bool safe_write(std::uintptr_t addr, const T& val) noexcept {
    if (addr < 0x10000) return false;
    __try {
        std::memcpy(reinterpret_cast<void*>(addr), &val, sizeof(T));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline bool safe_memeq(std::uintptr_t addr, const char* ref, std::size_t len) noexcept {
    if (addr < 0x10000) return false;
    __try {
        return std::memcmp(reinterpret_cast<const void*>(addr), ref, len) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline bool safe_copy_bytes(std::uintptr_t addr, void* dst, std::size_t len) noexcept {
    if (addr < 0x10000) return false;
    __try {
        std::memcpy(dst, reinterpret_cast<const void*>(addr), len);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline bool read_game_string_raw(std::uintptr_t gs_addr, const char*& out_ptr, std::size_t& out_len) noexcept {
    out_ptr = nullptr;
    out_len = 0;
    if (gs_addr < 0x10000) return false;
    std::uint64_t len = 0;
    std::uint64_t cap = 0;
    if (!safe_read(gs_addr + 0x10, len) || !safe_read(gs_addr + 0x18, cap)) return false;
    if (len > 4096 || cap < len) return false;
    std::uintptr_t buf = gs_addr;
    if (cap >= 16) {
        if (!safe_read(gs_addr, buf) || buf < 0x10000) return false;
    }
    out_ptr = reinterpret_cast<const char*>(buf);
    out_len = static_cast<std::size_t>(len);
    return true;
}

inline bool game_string_equals(std::uintptr_t gs_addr, std::string_view expected) noexcept {
    const char* ptr = nullptr;
    std::size_t len = 0;
    if (!read_game_string_raw(gs_addr, ptr, len) || len != expected.size()) return false;
    if (len == 0) return true;
    return safe_memeq(reinterpret_cast<std::uintptr_t>(ptr), expected.data(), len);
}

inline std::string copy_game_string(std::uintptr_t gs_addr) {
    const char* ptr = nullptr;
    std::size_t len = 0;
    if (!read_game_string_raw(gs_addr, ptr, len) || len == 0) return {};
    std::string out(len, '\0');
    if (!safe_copy_bytes(reinterpret_cast<std::uintptr_t>(ptr), out.data(), len)) return {};
    return out;
}

inline bool game_string_ends_with_newline(std::uintptr_t gs_addr) noexcept {
    const char* ptr = nullptr;
    std::size_t len = 0;
    if (!read_game_string_raw(gs_addr, ptr, len) || len == 0) return true;
    char last = '\0';
    if (!safe_read(reinterpret_cast<std::uintptr_t>(ptr + len - 1), last)) return true;
    return last == '\n';
}

// --- Native EU4 SEH-protected call wrappers ---

inline bool call_cstring_from_text_seh(void* dst, const char* text) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::cstring_from_text>(sym::cstring_from_text);
    if (!fn || !dst || !text) return false;
    __try {
        fn(dst, text);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline bool call_cstring_append_seh(void* dst, const char* text, std::size_t len) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::cstring_append>(sym::cstring_append);
    if (!fn || !dst || !text) return false;
    __try {
        fn(dst, text, len);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline bool call_string_free_seh(void* gs) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::string_free>(sym::string_free);
    if (!fn || !gs) return false;
    __try {
        fn(gs);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline bool call_localise_text_seh(void* out_gs, const char* key) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::localise_text>(sym::localise_text);
    if (!fn || !out_gs || !key) return false;
    __try {
        fn(out_gs, key, nullptr, nullptr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline bool call_variables_set_seh(void* vars, const void* gs_name, std::int32_t value_milli) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::variables_set>(sym::variables_set);
    if (!fn || !vars || !gs_name) return false;
    __try {
        fn(vars, gs_name, &value_milli);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline bool call_scope_target_ctor_seh(void* target_out, const void* token) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::scope_target_ctor>(sym::scope_target_ctor);
    if (!fn || !target_out || !token) return false;
    __try {
        fn(target_out, token);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline bool call_scope_resolve_seh(void* scope_out, const void* cur_scope, const void* target) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::scope_resolve>(sym::scope_resolve);
    if (!fn || !scope_out || !cur_scope || !target) return false;
    __try {
        fn(scope_out, cur_scope, target);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline void call_scope_dtor_seh(void* scope_buf) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::scope_dtor>(sym::scope_dtor);
    if (!fn || !scope_buf) return;
    __try {
        fn(scope_buf);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline std::uint64_t call_find_country_tag_seh(void* country_table, const char* tag_str) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::find_country_tag>(sym::find_country_tag);
    if (!fn || !country_table || !tag_str) return kInvalidTag;
    std::uint64_t out = kInvalidTag;
    __try {
        fn(country_table, &out, tag_str, true);
        return out;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return kInvalidTag;
    }
}

inline const void* call_token_to_string_seh(std::int32_t token_id) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::token_to_string>(sym::token_to_string);
    if (!fn) return nullptr;
    __try {
        return fn(token_id);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

inline bool call_calc_monthly_power_income_seh(const void* country, std::int32_t power_type,
                                               bool include_gp, std::int32_t& out) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::calc_monthly_power_income>(sym::calc_monthly_power_income);
    if (!fn || !country) return false;
    __try {
        out = fn(country, power_type, include_gp);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// RAII wrapper for an EU4 MSVC std::string (32 bytes, game CRT heap).
class GameString {
public:
    GameString() noexcept { init_empty(); }
    explicit GameString(const char* text) noexcept {
        init_empty();
        if (text != nullptr && text[0] != '\0') {
            assign(text);
        }
    }
    explicit GameString(std::string_view sv) {
        init_empty();
        if (!sv.empty()) {
            const std::string tmp(sv);
            assign(tmp.c_str());
        }
    }
    ~GameString() noexcept { destroy(); }

    GameString(const GameString&) = delete;
    GameString& operator=(const GameString&) = delete;

    void* raw() noexcept { return storage_; }
    const void* raw() const noexcept { return storage_; }

    void assign(const char* text) noexcept {
        destroy();
        init_empty();
        if (text == nullptr) return;
        call_cstring_from_text_seh(storage_, text);
    }

    std::string to_string() const {
        return copy_game_string(reinterpret_cast<std::uintptr_t>(storage_));
    }

private:
    alignas(16) std::uint8_t storage_[32]{};

    void init_empty() noexcept {
        std::memset(storage_, 0, sizeof(storage_));
        const std::uint64_t cap = 15;
        std::memcpy(storage_ + 0x18, &cap, sizeof(cap));
    }

    void destroy() noexcept {
        call_string_free_seh(storage_);
        init_empty();
    }
};

// Localizes a key via EU4's native localisation table. Returns std::nullopt if missing/unlocalized.
inline std::optional<std::string> try_localise_key(const char* key) {
    if (key == nullptr || key[0] == '\0') return std::nullopt;
    GameString gs;
    if (!call_localise_text_seh(gs.raw(), key)) return std::nullopt;
    std::string text = gs.to_string();
    if (text.empty() || text == key) return std::nullopt;
    return text;
}

inline bool append_game_string(void* gs, std::string_view text) noexcept {
    if (gs == nullptr || text.empty()) return false;
    return call_cstring_append_seh(gs, text.data(), text.size());
}

// --- Tag, Country, Province & Scope helpers ---

inline bool tag_is_valid(std::uint64_t tag) noexcept {
    return ((tag >> 56) & 0xFFu) != 0;
}

inline std::int16_t tag_index(std::uint64_t tag) noexcept {
    return static_cast<std::int16_t>((tag >> 32) & 0xFFFFu);
}

inline std::string tag_to_text(std::uint64_t tag) {
    if (!tag_is_valid(tag)) return "---";
    char buf[4] = {};
    for (int i = 0; i < 3; ++i) {
        const char c = static_cast<char>((tag >> (i * 8)) & 0xFFu);
        buf[i] = (c >= 0x20 && c < 0x7F) ? c : '?';
    }
    return std::string(buf);
}

inline std::uintptr_t country_table_ptr() noexcept {
    std::uintptr_t tbl = 0;
    if (g_layout.country_table_slot == 0) return 0;
    if (!safe_read(g_layout.country_table_slot, tbl) || tbl < 0x10000) return 0;
    return tbl;
}

inline std::uintptr_t game_root_ptr() noexcept {
    std::uintptr_t root = 0;
    if (g_layout.root_slot == 0) return 0;
    if (!safe_read(g_layout.root_slot, root) || root < 0x10000) return 0;
    return root;
}

inline std::uintptr_t country_of_tag(std::uint64_t tag) noexcept {
    if (!tag_is_valid(tag)) return 0;
    const std::int16_t idx = tag_index(tag);
    if (idx < 0) return 0;
    const std::uintptr_t tbl = country_table_ptr();
    if (tbl == 0) return 0;
    std::uintptr_t arr = 0;
    if (!safe_read(tbl + 0x118, arr) || arr < 0x10000) return 0;
    std::uintptr_t country = 0;
    if (!safe_read(arr + static_cast<std::size_t>(idx) * 8, country) || country < 0x10000) return 0;
    return country;
}

inline std::int32_t province_limit() noexcept {
    const std::uintptr_t root = game_root_ptr();
    if (root == 0) return 0;
    std::uintptr_t begin = 0, end = 0;
    if (!safe_read(root + g_layout.root_provinces_begin, begin) ||
        !safe_read(root + g_layout.root_provinces_end, end) ||
        end <= begin) {
        return 0;
    }
    const std::size_t count = (end - begin) >> 3;
    return count > 0x10000 ? 0 : static_cast<std::int32_t>(count);
}

inline std::uintptr_t province_of_id(std::int32_t id) noexcept {
    if (id <= 0 || id >= province_limit()) return 0;
    const std::uintptr_t root = game_root_ptr();
    if (root == 0) return 0;
    std::uintptr_t base = 0;
    if (!safe_read(root + g_layout.root_province_array, base) || base < 0x10000) return 0;
    return base + static_cast<std::size_t>(id) * g_layout.province_stride;
}

struct ScopeInfo {
    std::uint64_t country_tag = kInvalidTag;
    std::uintptr_t country = 0;
    std::int32_t province_id = 0;
    std::uintptr_t province = 0;
};

inline ScopeInfo inspect_scope(const void* scope) noexcept {
    ScopeInfo info;
    if (scope == nullptr) return info;
    const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(scope);

    std::uint8_t ov_valid = 0;
    (void)safe_read(s + g_layout.scope_override_valid, ov_valid);
    std::uint64_t tag = kInvalidTag;
    (void)safe_read(s + (ov_valid != 0 ? g_layout.scope_override : g_layout.scope_tag), tag);
    if (tag_is_valid(tag)) {
        info.country_tag = tag;
        info.country = country_of_tag(tag);
    }

    std::int32_t pid = 0;
    if (safe_read(s + g_layout.scope_province, pid) && pid > 0) {
        info.province_id = pid;
        info.province = province_of_id(pid);
    }
    return info;
}

inline std::uintptr_t country_from_scope(const void* scope) noexcept {
    return inspect_scope(scope).country;
}

// --- Native Country Variables (+0x330) ---

inline std::uintptr_t find_variable_node(std::uintptr_t vars_addr, std::string_view name) noexcept {
    if (vars_addr < 0x10000 || name.empty()) return 0;
    std::uintptr_t sentinel = 0;
    if (!safe_read(vars_addr + g_layout.var_list_head, sentinel) || sentinel < 0x10000) return 0;
    std::uintptr_t node = 0;
    if (!safe_read(sentinel, node) || node < 0x10000) return 0;
    for (int guard = 0; guard < 16384 && node >= 0x10000 && node != sentinel; ++guard) {
        if (game_string_equals(node + 0x10, name)) return node;
        std::uintptr_t next = 0;
        if (!safe_read(node, next) || next == node) break;
        node = next;
    }
    return 0;
}

inline std::optional<std::int32_t> read_country_var_raw(std::uintptr_t country, std::string_view name) noexcept {
    if (country < 0x10000 || name.empty()) return std::nullopt;
    const std::uintptr_t node = find_variable_node(country + g_layout.country_vars, name);
    if (node == 0) return std::nullopt;
    std::int32_t raw = 0;
    if (!safe_read(node + g_layout.var_node_value, raw)) return std::nullopt;
    return raw;
}

inline bool write_country_var_raw(std::uintptr_t country, std::string_view name, std::int32_t value_milli) {
    if (country < 0x10000 || name.empty()) return false;
    GameString gs(name);
    return call_variables_set_seh(reinterpret_cast<void*>(country + g_layout.country_vars), gs.raw(), value_milli);
}

// Reads raw diplomatic relations excess = max(0, [country + 0x98C4] - [country + 0x98C8]).
inline std::int32_t read_raw_excess_dip_relations(const void* country) noexcept {
    if (country == nullptr) return 0;
    const std::uintptr_t c = reinterpret_cast<std::uintptr_t>(country);
    std::int32_t excess = 0;
    std::int32_t unused = 0;
    if (!safe_read(c + g_layout.country_dip_excess, excess) ||
        !safe_read(c + g_layout.country_dip_unused, unused)) {
        return 0;
    }
    const std::int32_t diff = excess - unused;
    return diff > 0 ? diff : 0;
}

}  // namespace edg::core

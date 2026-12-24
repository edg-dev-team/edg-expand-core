#pragma once

// edg_script_ext-specific scope resolution, export_to_variable readers, and
// native resource writers layered on top of edg::core::game_bridge.

#include "core/game_bridge.hpp"
#include "core/localisation.hpp"
#include "value_expr.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace edg_script {

using namespace edg::core;

// Resolves a country pointer from ScopeInfo, falling back to province owner if only province is set.
inline std::uintptr_t scope_country_or_owner(const ScopeInfo& s, std::uint64_t* out_tag = nullptr) noexcept {
    if (s.country != 0) {
        if (out_tag) *out_tag = s.country_tag;
        return s.country;
    }
    if (s.province != 0) {
        std::uint64_t owner_tag = kInvalidTag;
        if (safe_read(s.province + g_layout.province_owner, owner_tag) && tag_is_valid(owner_tag)) {
            if (out_tag) *out_tag = owner_tag;
            return country_of_tag(owner_tag);
        }
    }
    if (out_tag) *out_tag = kInvalidTag;
    return 0;
}

// POD target parsed via EU4's native CTokenScopeTarget constructor (0x6FDA10).
struct NativeScopeTarget {
    alignas(8) std::uint8_t data[kScopeTargetBytes]{};
    bool valid = false;

    bool init_from_token(const void* raw_token) noexcept {
        valid = false;
        std::memset(data, 0, sizeof(data));
        if (raw_token == nullptr) return false;
        valid = call_scope_target_ctor_seh(data, raw_token);
        return valid;
    }

    bool init_from_text(std::string_view text) noexcept {
        valid = false;
        std::memset(data, 0, sizeof(data));
        const std::string_view trimmed = trim_ascii(text);
        if (trimmed.empty() || trimmed.size() >= kTokenBytes - kTokenTextOffset) return false;
        alignas(8) std::uint8_t tok[kTokenBytes]{};
        std::int32_t tok_id = 0xF;  // kUnknownToken
        if (auto find_tok = anvil::Host{}.function<sym::Types::lexer_find_token>(sym::lexer_find_token)) {
            char buf[512]{};
            const std::size_t n = std::min<std::size_t>(trimmed.size(), sizeof(buf) - 1);
            std::memcpy(buf, trimmed.data(), n);
            buf[n] = '\0';
            const std::int32_t found = find_tok(buf);
            if (found > 0 && found != 0xC) tok_id = found;
        }
        std::memcpy(tok, &tok_id, sizeof(tok_id));
        std::memcpy(tok + kTokenTextOffset, trimmed.data(), trimmed.size());
        tok[kTokenTextOffset + trimmed.size()] = '\0';
        return init_from_token(tok);
    }

    ScopeInfo resolve(const void* current_scope) const noexcept {
        if (!valid || current_scope == nullptr) return {};
        alignas(16) std::uint8_t scope_buf[kScopeBytes]{};
        if (!call_scope_resolve_seh(scope_buf, current_scope, data)) return {};
        const ScopeInfo info = inspect_scope(scope_buf);
        call_scope_dtor_seh(scope_buf);
        return info;
    }
};

using ScopeAliasMap = std::unordered_map<std::string, NativeScopeTarget>;

inline bool resolve_single_scope_step_buf(const void* in_scope, std::string_view step,
                                          const ScopeAliasMap* aliases,
                                          std::uint8_t (&out_scope_buf)[kScopeBytes]) noexcept {
    if (in_scope == nullptr) return false;
    const std::string_view trimmed = trim_ascii(step);
    if (trimmed.empty()) return false;
    const std::string low = to_lower_ascii(trimmed);

    if (aliases != nullptr) {
        const auto it = aliases->find(low);
        if (it != aliases->end() && it->second.valid) {
            return call_scope_resolve_seh(out_scope_buf, in_scope, it->second.data);
        }
    }

    NativeScopeTarget target;
    if (target.init_from_text(trimmed)) {
        return call_scope_resolve_seh(out_scope_buf, in_scope, target.data);
    }
    return false;
}

// Lightweight inline scope resolver for dotted operand prefixes like "ROOT.my_var",
// "FROM.legitimacy", "FRA.my_var", "owner.my_var", "emperor.prestige".
inline ScopeInfo resolve_inline_scope(const void* current_scope, const ScopeInfo& fallback_scope,
                                      std::string_view prefix) noexcept {
    if (prefix.empty()) return fallback_scope;
    const std::string low = to_lower_ascii(trim_ascii(prefix));
    if (low == "this") return inspect_scope(current_scope);
    if (low == "from_scope" || low == "default") return fallback_scope;

    if (current_scope != nullptr) {
        const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(current_scope);
        std::uintptr_t linked = 0;
        if (low == "root" && safe_read(s + 0x10, linked) && linked >= 0x10000) {
            return inspect_scope(reinterpret_cast<const void*>(linked));
        }
        if (low == "from" && safe_read(s + 0x18, linked) && linked >= 0x10000) {
            return inspect_scope(reinterpret_cast<const void*>(linked));
        }
        if (low == "prev" && safe_read(s + 0x20, linked) && linked >= 0x10000) {
            return inspect_scope(reinterpret_cast<const void*>(linked));
        }
    }

    const ScopeInfo cur = inspect_scope(current_scope);
    if (low == "owner" && cur.province != 0) {
        ScopeInfo out;
        if (safe_read(cur.province + g_layout.province_owner, out.country_tag) && tag_is_valid(out.country_tag)) {
            out.country = country_of_tag(out.country_tag);
        }
        return out;
    }
    if (low == "controller" && cur.province != 0) {
        ScopeInfo out;
        if (safe_read(cur.province + g_layout.province_controller, out.country_tag) && tag_is_valid(out.country_tag)) {
            out.country = country_of_tag(out.country_tag);
        }
        return out;
    }
    if (low == "emperor") {
        const std::uintptr_t root = game_root_ptr();
        ScopeInfo out;
        if (root != 0 && safe_read(root + g_layout.root_emperor, out.country_tag) && tag_is_valid(out.country_tag)) {
            out.country = country_of_tag(out.country_tag);
        }
        return out;
    }
    if (low == "revolution_target") {
        const std::uintptr_t root = game_root_ptr();
        ScopeInfo out;
        if (root != 0 && safe_read(root + g_layout.root_rev_target, out.country_tag) && tag_is_valid(out.country_tag)) {
            out.country = country_of_tag(out.country_tag);
        }
        return out;
    }

    // 3-character country tag (e.g. FRA, HAB, MNG)
    if (prefix.size() == 3) {
        char tag_buf[4] = {
            static_cast<char>(std::toupper(static_cast<unsigned char>(prefix[0]))),
            static_cast<char>(std::toupper(static_cast<unsigned char>(prefix[1]))),
            static_cast<char>(std::toupper(static_cast<unsigned char>(prefix[2]))),
            '\0',
        };
        if (const std::uintptr_t tbl = country_table_ptr()) {
            ScopeInfo out;
            out.country_tag = call_find_country_tag_seh(reinterpret_cast<void*>(tbl), tag_buf);
            if (tag_is_valid(out.country_tag)) {
                out.country = country_of_tag(out.country_tag);
            }
            return out;
        }
    }

    return fallback_scope;
}

// Full chained scope resolver supporting:
//   - empty prefix -> fallback_scope
//   - alias from `scopes = { ... }` (e.g. "ov", "ov.capital_scope")
//   - single-hop fast path (THIS/ROOT/FROM/PREV/owner/controller/emperor/revolution_target/TAG)
//   - arbitrary EU4 scopes & multi-hop chains via NativeScopeTarget (overlord, capital_scope,
//     event_target:xxx, ROOT.overlord, owner.capital_scope, etc.)
inline ScopeInfo resolve_scope_chain(const void* current_scope, const ScopeInfo& fallback_scope,
                                     std::string_view chain,
                                     const ScopeAliasMap* aliases = nullptr) noexcept {
    const std::string_view trimmed = trim_ascii(chain);
    if (trimmed.empty()) return fallback_scope;

    // Fast path for single-hop (no '.')
    if (trimmed.find('.') == std::string_view::npos) {
        const std::string low = to_lower_ascii(trimmed);
        if (aliases != nullptr) {
            const auto it = aliases->find(low);
            if (it != aliases->end() && it->second.valid) {
                return it->second.resolve(current_scope);
            }
        }
        if (low == "this" || low == "root" || low == "from" || low == "prev" ||
            low == "from_scope" || low == "default" ||
            low == "owner" || low == "controller" ||
            low == "emperor" || low == "revolution_target" ||
            trimmed.size() == 3) {
            const ScopeInfo fast = resolve_inline_scope(current_scope, fallback_scope, trimmed);
            if (fast.country != 0 || fast.province != 0) return fast;
        }
        if (current_scope != nullptr) {
            alignas(16) std::uint8_t buf[kScopeBytes]{};
            if (resolve_single_scope_step_buf(current_scope, trimmed, aliases, buf)) {
                const ScopeInfo info = inspect_scope(buf);
                call_scope_dtor_seh(buf);
                return info;
            }
        }
        return fallback_scope;
    }

    // Multi-hop dotted chain: resolve step-by-step through CEventScope buffers
    if (current_scope == nullptr) return fallback_scope;
    alignas(16) std::uint8_t buf_a[kScopeBytes]{};
    alignas(16) std::uint8_t buf_b[kScopeBytes]{};
    bool has_a = false;
    bool has_b = false;
    const void* cur = current_scope;

    std::size_t pos = 0;
    int hops = 0;
    while (pos < trimmed.size() && hops < 8) {
        const std::size_t dot = trimmed.find('.', pos);
        const std::string_view part = (dot == std::string_view::npos)
            ? trimmed.substr(pos)
            : trimmed.substr(pos, dot - pos);
        pos = (dot == std::string_view::npos) ? trimmed.size() : (dot + 1);
        if (part.empty()) continue;

        auto& next_buf = (hops % 2 == 0) ? buf_a : buf_b;
        bool& next_owned = (hops % 2 == 0) ? has_a : has_b;
        if (next_owned) {
            call_scope_dtor_seh(next_buf);
            next_owned = false;
        }
        // Only apply alias map on hop 0
        if (!resolve_single_scope_step_buf(cur, part, (hops == 0) ? aliases : nullptr, next_buf)) {
            if (has_a) call_scope_dtor_seh(buf_a);
            if (has_b) call_scope_dtor_seh(buf_b);
            return fallback_scope;
        }
        next_owned = true;
        cur = next_buf;
        ++hops;
    }

    const ScopeInfo result = (hops > 0) ? inspect_scope(cur) : fallback_scope;
    if (has_a) call_scope_dtor_seh(buf_a);
    if (has_b) call_scope_dtor_seh(buf_b);
    return result;
}

// --- Variable read/write (supports both Country +0x330 and Province +0x238) ---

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

inline std::optional<std::int64_t> read_scope_variable(const ScopeInfo& scope, std::string_view var_name) noexcept {
    if (var_name.empty()) return std::nullopt;
    std::uintptr_t vars_addr = 0;
    if (scope.country != 0) {
        vars_addr = scope.country + g_layout.country_vars;
    } else if (scope.province != 0) {
        vars_addr = scope.province + g_layout.province_vars;
    } else {
        return std::nullopt;
    }

    const std::uintptr_t node = find_variable_node(vars_addr, var_name);
    if (node == 0) return std::nullopt;
    std::int32_t raw = 0;
    if (!safe_read(node + g_layout.var_node_value, raw)) return std::nullopt;
    return static_cast<std::int64_t>(raw);
}

inline bool write_scope_variable(const ScopeInfo& scope, std::string_view var_name, std::int32_t value_milli) {
    if (var_name.empty()) return false;
    std::uintptr_t vars_addr = 0;
    if (scope.country != 0) {
        vars_addr = scope.country + g_layout.country_vars;
    } else if (scope.province != 0) {
        vars_addr = scope.province + g_layout.province_vars;
    } else {
        return false;
    }
    GameString gs(var_name);
    return call_variables_set_seh(reinterpret_cast<void*>(vars_addr), gs.raw(), value_milli);
}

// --- Government Mechanic Power lookup (by script names, supports modded mechanics!) ---

inline std::uintptr_t find_gov_power_instance(std::uintptr_t country, std::string_view mechanic_name,
                                              std::string_view power_name) noexcept {
    if (country < 0x10000 || (mechanic_name.empty() && power_name.empty())) return 0;

    std::uintptr_t gov_mechs = 0;
    if (!safe_read(country + g_layout.country_gov_mechanics, gov_mechs) || gov_mechs < 0x10000) return 0;

    std::uintptr_t begin = 0, end = 0;
    if (!safe_read(gov_mechs + 0x20, begin) || !safe_read(gov_mechs + 0x28, end) ||
        begin < 0x10000 || end < begin || (end - begin) > 1024 * 8) {
        return 0;
    }

    const std::string want_mech = to_lower_ascii(trim_ascii(mechanic_name));
    const std::string want_power = to_lower_ascii(trim_ascii(power_name));

    for (std::uintptr_t it = begin; it < end; it += 8) {
        std::uintptr_t inst = 0;
        if (!safe_read(it, inst) || inst < 0x10000) continue;

        if (!want_mech.empty()) {
            std::uintptr_t def = 0;
            std::int32_t mech_tok = 0;
            if (!safe_read(inst + 0x10, def) || def < 0x10000 || !safe_read(def + 0x8, mech_tok)) continue;
            const void* tok_gs = call_token_to_string_seh(mech_tok);
            if (!tok_gs) continue;
            const std::string got_mech = to_lower_ascii(copy_game_string(reinterpret_cast<std::uintptr_t>(tok_gs)));
            if (got_mech != want_mech) continue;
        }

        // Open-addressed hash table of CGovPowerInstance inside CGovMechanicInstance:
        // buckets ptr at +0x28, mask int32 at +0x34, extra uint8 at +0x38, stride 0x100.
        std::uintptr_t buckets = 0;
        std::int32_t mask = 0;
        std::uint8_t extra = 0;
        if (!safe_read(inst + 0x28, buckets) || buckets < 0x10000 ||
            !safe_read(inst + 0x34, mask) || !safe_read(inst + 0x38, extra)) {
            continue;
        }
        if (mask < 0 || mask > 4096) continue;
        const std::size_t total_slots = static_cast<std::size_t>(mask) + 1u + static_cast<std::size_t>(extra);
        std::uintptr_t single_candidate = 0;
        std::size_t occupied_count = 0;

        for (std::size_t slot = 0; slot < total_slots; ++slot) {
            const std::uintptr_t entry = buckets + slot * 0x100;
            std::uint8_t dist = 0;
            if (!safe_read(entry + 4, dist) || dist == 0) continue;
            ++occupied_count;
            const std::uintptr_t power_inst = entry + 0x10;
            single_candidate = power_inst;

            if (!want_power.empty()) {
                std::int32_t ptok = 0;
                if (!safe_read(entry + 8, ptok)) continue;
                const void* tok_gs = call_token_to_string_seh(ptok);
                if (!tok_gs) continue;
                const std::string got_power = to_lower_ascii(copy_game_string(reinterpret_cast<std::uintptr_t>(tok_gs)));
                if (got_power == want_power) return power_inst;
            }
        }

        // If caller specified mechanic without power_type and the mechanic has exactly 1 power bar, return it.
        if (want_power.empty() && occupied_count == 1) {
            return single_candidate;
        }
    }
    // Fallback: if both mechanic and power_type were given and mechanic did not match,
    // search all active mechanics by power_type alone (power_type keys are globally unique in EU4).
    if (!want_mech.empty() && !want_power.empty()) {
        return find_gov_power_instance(country, {}, power_name);
    }
    return 0;
}

// --- Modifier lookup & read ---

inline std::optional<std::int32_t> find_modifier_id(std::string_view key) {
    if (key.empty() || g_layout.modifier_defs_begin_slot == 0 || g_layout.modifier_defs_end_slot == 0) {
        return std::nullopt;
    }
    std::uintptr_t begin = 0, end = 0;
    if (!safe_read(g_layout.modifier_defs_begin_slot, begin) ||
        !safe_read(g_layout.modifier_defs_end_slot, end) ||
        begin < 0x10000 || end <= begin) {
        return std::nullopt;
    }
    const std::size_t stride = g_layout.modifier_def_size;
    const std::size_t count = (end - begin) / stride;
    for (std::size_t i = 0; i < count && i < 16384; ++i) {
        if (game_string_equals(begin + i * stride, key)) {
            return static_cast<std::int32_t>(i);
        }
    }
    return std::nullopt;
}

inline bool call_read_country_modifier_seh(std::uintptr_t country, std::int32_t mod_id, std::int32_t& out_milli) noexcept {
    auto refresh = anvil::Host{}.function<sym::Types::country_modifier_refresh>(sym::country_modifier_refresh);
    auto read_val = anvil::Host{}.function<sym::Types::modifier_value>(sym::modifier_value);
    if (!refresh || !read_val || country < 0x10000) return false;
    __try {
        void* refreshed = refresh(reinterpret_cast<void*>(country + g_layout.country_cached_mod));
        if (!refreshed) return false;
        void* total = reinterpret_cast<std::uint8_t*>(refreshed) + g_layout.country_mod_total;
        std::int32_t tmp = 0;
        std::int32_t* res = read_val(total, &tmp, mod_id);
        out_milli = res ? *res : tmp;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline bool call_read_province_modifier_seh(std::uintptr_t province, std::int32_t mod_id, std::int32_t& out_milli) noexcept {
    auto read_val = anvil::Host{}.function<sym::Types::modifier_value>(sym::modifier_value);
    if (!read_val || province < 0x10000) return false;
    __try {
        void* total = reinterpret_cast<void*>(province + g_layout.province_modifier);
        std::int32_t tmp = 0;
        std::int32_t* res = read_val(total, &tmp, mod_id);
        out_milli = res ? *res : tmp;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// --- Native EU4 export_to_variable evaluator invocation (0x6A7AF0 / 0x6A87D0) ---

inline bool call_native_country_export_seh(const void* gs_key, void* country, std::uint64_t from_tag,
                                           std::int32_t& out_milli) noexcept {
    auto get_map = anvil::Host{}.function<sym::Types::export_country_map>(sym::export_country_map);
    auto map_find = anvil::Host{}.function<sym::Types::export_map_find>(sym::export_map_find);
    if (!get_map || !map_find || !gs_key || !country) return false;
    __try {
        void* map = get_map();
        if (!map) return false;
        void* node = nullptr;
        map_find(map, &node, gs_key);
        void* end_node = *reinterpret_cast<void* const*>(reinterpret_cast<const std::uint8_t*>(map) + 8);
        if (node == nullptr || node == end_node) return false;
        void* fn_obj = *reinterpret_cast<void* const*>(reinterpret_cast<const std::uint8_t*>(node) + 0x68);
        if (!fn_obj) return false;
        void** vtable = *reinterpret_cast<void***>(fn_obj);
        if (!vtable || !vtable[2]) return false;

        using ExportFn = std::int32_t* (*)(void*, std::int32_t*, void*, const std::uint64_t*, std::uint8_t*);
        auto invoke = reinterpret_cast<ExportFn>(vtable[2]);
        std::int32_t result = 0;
        std::uint8_t ok = 1;
        invoke(fn_obj, &result, country, &from_tag, &ok);
        if (ok == 0) return false;
        out_milli = result;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline bool call_native_province_export_seh(const void* gs_key, void* province, const void* current_scope,
                                            std::int32_t& out_milli) noexcept {
    auto get_map = anvil::Host{}.function<sym::Types::export_province_map>(sym::export_province_map);
    auto map_find = anvil::Host{}.function<sym::Types::export_map_find>(sym::export_map_find);
    if (!get_map || !map_find || !gs_key || !province || !current_scope) return false;
    __try {
        void* map = get_map();
        if (!map) return false;
        void* node = nullptr;
        map_find(map, &node, gs_key);
        void* end_node = *reinterpret_cast<void* const*>(reinterpret_cast<const std::uint8_t*>(map) + 8);
        if (node == nullptr || node == end_node) return false;
        void* fn_obj = *reinterpret_cast<void* const*>(reinterpret_cast<const std::uint8_t*>(node) + 0x68);
        if (!fn_obj) return false;
        void** vtable = *reinterpret_cast<void***>(fn_obj);
        if (!vtable || !vtable[2]) return false;

        using ExportFn = std::int32_t* (*)(void*, std::int32_t*, void*, const void*, std::uint8_t*);
        auto invoke = reinterpret_cast<ExportFn>(vtable[2]);
        std::int32_t result = 0;
        std::uint8_t ok = 1;
        invoke(fn_obj, &result, province, current_scope, &ok);
        if (ok == 0) return false;
        out_milli = result;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline bool call_eval_trigger_value_seh(const char* trig_name, std::uint64_t tag, std::int32_t province_id,
                                        std::int32_t& out_milli) noexcept {
    auto find_tok = anvil::Host{}.function<sym::Types::lexer_find_token>(sym::lexer_find_token);
    auto create_trig = anvil::Host{}.function<sym::Types::trigger_create_by_token>(sym::trigger_create_by_token);
    auto eval_tv = anvil::Host{}.function<sym::Types::eval_trigger_value>(sym::eval_trigger_value);
    auto scope_ctor = anvil::Host{}.function<sym::Types::scope_ctor>(sym::scope_ctor);
    auto scope_dtor = anvil::Host{}.function<sym::Types::scope_dtor>(sym::scope_dtor);
    if (!find_tok || !create_trig || !eval_tv || !scope_ctor || !scope_dtor || !trig_name) return false;
    __try {
        const std::int32_t tok = find_tok(trig_name);
        if (tok <= 0 || tok == 0xC) return false;
        void* trig = nullptr;
        create_trig(&trig, tok);
        if (!trig) return false;

        alignas(16) std::uint8_t scope_buf[kScopeBytes]{};
        scope_ctor(scope_buf, tag, province_id, 0);
        std::int32_t tmp = 0;
        std::int32_t* res = eval_tv(&tmp, trig, scope_buf);
        out_milli = res ? *res : tmp;
        scope_dtor(scope_buf);

        using DtorFn = void* (*)(void*, std::uint32_t);
        void** vt = *reinterpret_cast<void***>(trig);
        if (vt && vt[0]) reinterpret_cast<DtorFn>(vt[0])(trig, 1u);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline std::optional<std::int64_t> read_direct_country_export(std::uintptr_t country, std::string_view low) noexcept {
    if (country < 0x10000) return std::nullopt;
    auto read_fixed = [&](std::size_t off) -> std::optional<std::int64_t> {
        std::int32_t v = 0;
        if (!safe_read(country + off, v)) return std::nullopt;
        return static_cast<std::int64_t>(v);
    };
    auto read_int_scaled = [&](std::size_t off) -> std::optional<std::int64_t> {
        std::int32_t v = 0;
        if (!safe_read(country + off, v)) return std::nullopt;
        return static_cast<std::int64_t>(v) * kFixedScale;
    };

    if (low == "legitimacy" || low == "republican_tradition" || low == "horde_unity") {
        return read_fixed(g_layout.country_legitimacy);
    }
    if (low == "devotion") return read_fixed(g_layout.country_devotion);
    if (low == "meritocracy") return read_fixed(g_layout.country_meritocracy);
    if (low == "absolutism") return read_fixed(g_layout.country_absolutism);
    if (low == "monthly_income") return read_fixed(g_layout.country_monthly_income);
    if (low == "treasury" || low == "ducats" || low == "cash" || low == "gold") {
        return read_fixed(g_layout.country_treasury);
    }
    if (low == "prestige") return read_fixed(g_layout.country_prestige);
    if (low == "stability") return read_fixed(g_layout.country_stability);
    if (low == "manpower") return read_fixed(g_layout.country_manpower);
    if (low == "reform_progress" || low == "government_reform_progress") {
        return read_fixed(g_layout.country_reform_progress);
    }
    if (low == "adm_power" || low == "adm") return read_int_scaled(g_layout.country_monarch_power);
    if (low == "dip_power" || low == "dip") return read_int_scaled(g_layout.country_monarch_power + 4);
    if (low == "mil_power" || low == "mil") return read_int_scaled(g_layout.country_monarch_power + 8);
    if (low == "army_tradition") return read_fixed(g_layout.country_army_tradition);
    if (low == "navy_tradition") return read_fixed(g_layout.country_navy_tradition);
    if (low == "corruption") return read_fixed(g_layout.country_corruption);
    if (low == "war_exhaustion") return read_fixed(g_layout.country_war_exhaustion);
    return std::nullopt;
}

// Evaluates any export key on `scope` (direct country fields + native export_to_variable +
// trigger_value: + modifier: + gov_power:).
inline std::optional<std::int64_t> read_scope_export(const ScopeInfo& scope, const void* current_scope,
                                                     std::string_view export_key,
                                                     std::string_view default_mechanic = {},
                                                     std::string_view default_power_type = {}) {
    const std::string_view trimmed = trim_ascii(export_key);
    if (trimmed.empty()) return std::nullopt;
    const std::string low = to_lower_ascii(trimmed);

    // 1. modifier:<key>
    if (low.starts_with("modifier:")) {
        const std::string_view mkey = trim_ascii(trimmed.substr(9));
        const auto mod_id = find_modifier_id(mkey);
        if (!mod_id) return std::nullopt;
        std::int32_t val = 0;
        if (scope.country != 0) {
            if (call_read_country_modifier_seh(scope.country, *mod_id, val)) return static_cast<std::int64_t>(val);
        } else if (scope.province != 0) {
            if (call_read_province_modifier_seh(scope.province, *mod_id, val)) return static_cast<std::int64_t>(val);
        }
        return std::nullopt;
    }

    // 2. gov_power:<power_type> or gov_power:<mechanic>/<power_type> or government_power
    if (low.starts_with("gov_power:") || low == "government_power") {
        const std::uintptr_t country = scope_country_or_owner(scope);
        if (country == 0) return std::nullopt;
        std::string_view mech = default_mechanic;
        std::string_view ptype = default_power_type;
        if (low.starts_with("gov_power:")) {
            const std::string_view rest = trim_ascii(trimmed.substr(10));
            std::size_t sep = rest.find('/');
            if (sep == std::string_view::npos) sep = rest.find(':');
            if (sep != std::string_view::npos) {
                mech = rest.substr(0, sep);
                ptype = rest.substr(sep + 1);
            } else {
                mech = {};
                ptype = rest;
            }
        }
        const std::uintptr_t pinst = find_gov_power_instance(country, mech, ptype);
        if (pinst == 0) return std::nullopt;
        std::int32_t cur = 0;
        if (!safe_read(pinst + 0x20, cur)) return std::nullopt;
        return static_cast<std::int64_t>(cur);
    }

    // 3. Explicit trigger_value:<name>
    if (low.starts_with("trigger_value:")) {
        const std::string trig_name = to_lower_ascii(trim_ascii(trimmed.substr(14)));
        if (trig_name.empty()) return std::nullopt;
        std::uint64_t ctag = scope.country_tag;
        if (!tag_is_valid(ctag) && scope.province != 0) (void)scope_country_or_owner(scope, &ctag);
        std::int32_t out_milli = 0;
        if (call_eval_trigger_value_seh(trig_name.c_str(), ctag, scope.province_id, out_milli)) {
            return static_cast<std::int64_t>(out_milli);
        }
        return std::nullopt;
    }

    // 4. Direct fast-path country getters (legitimacy, absolutism, monthly_income, reform_progress, adm/dip/mil, etc.)
    const std::uintptr_t eff_country = scope_country_or_owner(scope);
    if (eff_country != 0) {
        if (const auto direct = read_direct_country_export(eff_country, low)) {
            return direct;
        }
    }

    // 5. Native EU4 country export_to_variable map (34+ built-in keys such as manpower_percentage,
    //    states_development, liberty_desire, average_autonomy, land_forcelimit, num_of_cities, ADM/DIP/MIL...)
    const ScopeInfo cur_info = inspect_scope(current_scope);
    if (scope.country != 0) {
        GameString gs(trimmed);
        std::int32_t out_milli = 0;
        if (call_native_country_export_seh(gs.raw(), reinterpret_cast<void*>(scope.country),
                                           cur_info.country_tag, out_milli)) {
            return static_cast<std::int64_t>(out_milli);
        }
        if (low != trimmed) {
            GameString gs_low(low);
            if (call_native_country_export_seh(gs_low.raw(), reinterpret_cast<void*>(scope.country),
                                               cur_info.country_tag, out_milli)) {
                return static_cast<std::int64_t>(out_milli);
            }
        }
    }

    // 6. Native EU4 province export_to_variable map
    if (scope.province != 0 && current_scope != nullptr) {
        GameString gs(low);
        std::int32_t out_milli = 0;
        if (call_native_province_export_seh(gs.raw(), reinterpret_cast<void*>(scope.province), current_scope, out_milli)) {
            return static_cast<std::int64_t>(out_milli);
        }
    }

    // 7. Native EU4 trigger_value fallback for bare numeric trigger names (total_development, splendor,
    //    army_size, imperial_authority, papal_influence, harmony, karma, etc.)
    {
        std::uint64_t ctag = scope.country_tag;
        if (!tag_is_valid(ctag) && scope.province != 0) (void)scope_country_or_owner(scope, &ctag);
        std::int32_t out_milli = 0;
        if (call_eval_trigger_value_seh(low.c_str(), ctag, scope.province_id, out_milli)) {
            return static_cast<std::int64_t>(out_milli);
        }
    }

    // 8. Auto-match active government mechanic power bar by bare power_type name (e.g. EDG_FRA_government_power_1)
    if (eff_country != 0) {
        if (const std::uintptr_t pinst = find_gov_power_instance(eff_country, default_mechanic, trimmed)) {
            std::int32_t cur = 0;
            if (safe_read(pinst + 0x20, cur)) return static_cast<std::int64_t>(cur);
        }
    }

    return std::nullopt;
}

// --- Native Resource Writers (SEH-protected) ---

inline void call_add_income_seh(void* country, std::int32_t amount_milli) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::country_add_income>(sym::country_add_income);
    if (!fn || !country || amount_milli <= 0) return;
    __try {
        fn(country, 0xB, &amount_milli, false);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline void call_add_expense_seh(void* country, std::int32_t positive_milli) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::country_add_expense>(sym::country_add_expense);
    if (!fn || !country || positive_milli <= 0) return;
    __try {
        fn(country, 0x13, &positive_milli, false);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline void call_add_power_seh(void* country, std::int32_t power_type, std::int32_t delta_int) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::country_add_power>(sym::country_add_power);
    if (!fn || !country || delta_int == 0) return;
    __try {
        fn(country, power_type, delta_int, false);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline void call_add_prestige_seh(void* country, std::int32_t delta_milli) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::country_add_prestige>(sym::country_add_prestige);
    if (!fn || !country || delta_milli == 0) return;
    __try {
        fn(country, &delta_milli, "edg_script_ext", 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline void call_add_legitimacy_seh(void* country, std::int32_t delta_milli) noexcept {
    auto add_fn = anvil::Host{}.function<sym::Types::country_add_legitimacy>(sym::country_add_legitimacy);
    auto recalc_fn = anvil::Host{}.function<sym::Types::country_recalc_modifiers>(sym::country_recalc_modifiers);
    if (!add_fn || !country || delta_milli == 0) return;
    __try {
        add_fn(country, &delta_milli);
        if (recalc_fn) recalc_fn(country, "edg_script_ext", false);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline void call_set_reform_progress_seh(void* country, std::int32_t next_milli) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::country_set_reform_progress>(sym::country_set_reform_progress);
    if (!fn || !country) return;
    __try {
        fn(country, &next_milli);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline void call_set_gov_power_seh(void* power_inst, std::int32_t next_milli) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::gov_power_set>(sym::gov_power_set);
    if (!fn || !power_inst) return;
    __try {
        fn(power_inst, &next_milli);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline void call_add_absolutism_seh(void* country, std::int32_t delta_milli) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::country_add_absolutism>(sym::country_add_absolutism);
    if (!fn || !country || delta_milli == 0) return;
    __try {
        fn(country, &delta_milli);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline void call_recalc_modifiers_seh(void* country) noexcept {
    auto recalc_fn = anvil::Host{}.function<sym::Types::country_recalc_modifiers>(sym::country_recalc_modifiers);
    if (!recalc_fn || !country) return;
    __try {
        recalc_fn(country, "edg_script_ext", false);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// --- Mei UTF-8 detection & localisation helper (delegated to edg::core) ---

using edg::core::game_text_is_utf8;

inline std::string localise_key(const char* key) {
    return edg::core::localise_key_or_empty(key);
}

}  // namespace edg_script

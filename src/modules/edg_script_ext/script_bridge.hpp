#pragma once

// edg_script_ext-specific scope resolution, export_to_variable readers, and
// native resource writers layered on top of edg::core::game_bridge.

#include "core/game_bridge.hpp"
#include "core/localisation.hpp"
#include "core/on_action_engine.hpp"
#include "primitive_logic.hpp"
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

    // P4: Fast owned-province development aggregates via CCountry owned province ID vector (+0x1338)
    if (low == "owned_base_tax" || low == "owned_base_production" ||
        low == "owned_base_manpower" || low == "owned_development") {
        std::uintptr_t data_ptr = 0;
        std::int32_t count = 0;
        if (!safe_read(country + g_layout.country_owned_provs_data, data_ptr) ||
            !safe_read(country + g_layout.country_owned_provs_count, count) ||
            count < 0 || count > 16384) {
            return 0;
        }
        std::int64_t sum = 0;
        for (std::int32_t i = 0; i < count; ++i) {
            std::int32_t pid = 0;
            if (!safe_read(data_ptr + static_cast<std::size_t>(i) * 4, pid) || pid <= 0) continue;
            const std::uintptr_t p = province_of_id(pid);
            if (p == 0) continue;
            std::int32_t v = 0;
            if (low == "owned_base_tax" || low == "owned_development") {
                if (safe_read(p + g_layout.province_base_tax, v)) sum += v;
            }
            if (low == "owned_base_production" || low == "owned_development") {
                if (safe_read(p + g_layout.province_base_prod, v)) sum += v;
            }
            if (low == "owned_base_manpower" || low == "owned_development") {
                if (safe_read(p + g_layout.province_base_mp, v)) sum += v;
            }
        }
        return sum;
    }

    // P4: Fast occupied-enemy-province development aggregates (controller == country && owner != country)
    if (low == "occupied_enemy_base_tax" || low == "occupied_enemy_base_production" ||
        low == "occupied_enemy_base_manpower" || low == "occupied_enemy_development" ||
        low == "occupied_enemy_provinces") {
        // Resolve country's own tag index from [country + 0x20]
        std::uint64_t self_tag = kInvalidTag;
        if (!safe_read(country + 0x20, self_tag) || !tag_is_valid(self_tag)) return std::nullopt;
        const std::int16_t self_idx = tag_index(self_tag);
        const std::int32_t limit = province_limit();
        std::int64_t sum = 0;
        for (std::int32_t pid = 1; pid < limit; ++pid) {
            const std::uintptr_t p = province_of_id(pid);
            if (p == 0) continue;
            std::uint64_t ctrl_tag = kInvalidTag;
            std::uint64_t own_tag = kInvalidTag;
            if (!safe_read(p + g_layout.province_controller, ctrl_tag) || !tag_is_valid(ctrl_tag)) continue;
            if (tag_index(ctrl_tag) != self_idx) continue;
            if (!safe_read(p + g_layout.province_owner, own_tag) || !tag_is_valid(own_tag)) continue;
            if (tag_index(own_tag) == self_idx) continue;

            if (low == "occupied_enemy_provinces") {
                sum += kFixedScale;
                continue;
            }
            std::int32_t v = 0;
            if (low == "occupied_enemy_base_tax" || low == "occupied_enemy_development") {
                if (safe_read(p + g_layout.province_base_tax, v)) sum += v;
            }
            if (low == "occupied_enemy_base_production" || low == "occupied_enemy_development") {
                if (safe_read(p + g_layout.province_base_prod, v)) sum += v;
            }
            if (low == "occupied_enemy_base_manpower" || low == "occupied_enemy_development") {
                if (safe_read(p + g_layout.province_base_mp, v)) sum += v;
            }
        }
        return sum;
    }

    return std::nullopt;
}

inline std::optional<std::int64_t> read_direct_province_export(std::uintptr_t province, std::string_view low) noexcept {
    if (province < 0x10000) return std::nullopt;
    auto rf = [&](std::size_t off) -> std::optional<std::int64_t> {
        std::int32_t v = 0;
        if (!safe_read(province + off, v)) return std::nullopt;
        return static_cast<std::int64_t>(v);
    };
    if (low == "base_tax") return rf(g_layout.province_base_tax);
    if (low == "base_production") return rf(g_layout.province_base_prod);
    if (low == "base_manpower") return rf(g_layout.province_base_mp);
    if (low == "development") {
        std::int32_t t = 0, p = 0, m = 0;
        if (!safe_read(province + g_layout.province_base_tax, t) ||
            !safe_read(province + g_layout.province_base_prod, p) ||
            !safe_read(province + g_layout.province_base_mp, m)) {
            return std::nullopt;
        }
        return static_cast<std::int64_t>(t) + p + m;
    }
    if (low == "local_autonomy") return rf(g_layout.province_autonomy);
    if (low == "devastation") return rf(g_layout.province_devastation);
    if (low == "loot" || low == "remaining_loot") return rf(g_layout.province_loot);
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

    // 3b. Direct fast-path province getters (base_tax, base_production, base_manpower, development, local_autonomy, devastation, loot)
    if (scope.province != 0 && scope.country == 0) {
        if (const auto pdir = read_direct_province_export(scope.province, low)) {
            return pdir;
        }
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

// --- P1-P5 Extended SEH-Protected Native Bridges (pure POD leaf functions) ---

inline const void* call_find_valid_static_modifier_seh(const char* mod_name) noexcept {
    auto get_db = anvil::Host{}.function<sym::Types::static_modifier_db>(sym::static_modifier_db);
    auto find_fn = anvil::Host{}.function<sym::Types::static_modifier_find>(sym::static_modifier_find);
    if (!get_db || !find_fn || !mod_name || mod_name[0] == '\0') return nullptr;
    __try {
        void* db = get_db();
        if (!db) return nullptr;
        void* def = find_fn(db, mod_name);
        if (!def) return nullptr;
        void** vt = *reinterpret_cast<void***>(def);
        if (!vt || !vt[0x90 / 8]) return nullptr;
        using IsValidFn = bool (*)(const void*);
        if (!reinterpret_cast<IsValidFn>(vt[0x90 / 8])(def)) return nullptr;
        return def;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

inline void call_country_add_timed_mod_seh(void* country, const void* mod_def, std::int32_t duration_days, bool hidden) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::country_add_timed_modifier>(sym::country_add_timed_modifier);
    if (!fn || !country || !mod_def) return;
    __try {
        fn(country, mod_def, duration_days, false, hidden, true);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline void call_country_remove_timed_mod_seh(void* country, const void* mod_def) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::country_remove_timed_modifier>(sym::country_remove_timed_modifier);
    if (!fn || !country || !mod_def) return;
    __try {
        fn(country, mod_def);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline void call_province_add_timed_mod_seh(void* prov, const void* mod_def, std::int32_t duration_days,
                                            bool is_permanent, bool hidden) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::province_add_timed_modifier>(sym::province_add_timed_modifier);
    auto recalc = anvil::Host{}.function<sym::Types::province_recalc_modifiers>(sym::province_recalc_modifiers);
    auto refresh = anvil::Host{}.function<sym::Types::province_refresh_modifiers>(sym::province_refresh_modifiers);
    if (!fn || !prov || !mod_def) return;
    __try {
        fn(prov, mod_def, duration_days, is_permanent, hidden);
        if (recalc) recalc(prov, 0, true);
        if (refresh) refresh(prov);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline void call_province_remove_timed_mod_seh(void* prov, const void* mod_def) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::province_remove_timed_modifier>(sym::province_remove_timed_modifier);
    auto refresh = anvil::Host{}.function<sym::Types::province_refresh_modifiers>(sym::province_refresh_modifiers);
    if (!fn || !prov || !mod_def) return;
    __try {
        fn(prov, mod_def);
        if (refresh) refresh(prov);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline bool call_flag_intern_seh(const void* gs_raw, std::uint16_t& out_id) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::flag_intern>(sym::flag_intern);
    if (!fn || !gs_raw) return false;
    __try {
        out_id = fn(gs_raw);
        return out_id != 0xFFFFu;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline void call_flags_set_seh(void* flags_ptr, std::uint16_t flag_id) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::flags_set>(sym::flags_set);
    if (!fn || !flags_ptr || flag_id == 0xFFFFu) return;
    __try {
        fn(flags_ptr, flag_id, 0x29C77F8);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline void call_flags_clear_seh(void* flags_ptr, std::uint16_t flag_id) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::flags_clear>(sym::flags_clear);
    if (!fn || !flags_ptr || flag_id == 0xFFFFu) return;
    __try {
        fn(flags_ptr, flag_id);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline std::optional<std::uint16_t> intern_flag_name(std::string_view name) {
    if (name.empty()) return std::nullopt;
    GameString gs(name);
    std::uint16_t id = 0xFFFFu;
    if (!call_flag_intern_seh(gs.raw(), id)) return std::nullopt;
    return id;
}

inline bool has_flag_id_in_container(std::uintptr_t flags_addr, std::uint16_t flag_id) noexcept {
    if (flags_addr < 0x10000 || flag_id == 0xFFFFu) return false;
    std::uintptr_t begin = 0, end = 0;
    if (!safe_read(flags_addr + g_layout.flags_vec_begin, begin) ||
        !safe_read(flags_addr + g_layout.flags_vec_end, end) ||
        end <= begin) {
        return false;
    }
    const std::size_t count = (end - begin) / sizeof(std::uint16_t);
    if (count > 32768) return false;
    for (std::size_t i = 0; i < count; ++i) {
        std::uint16_t cur = 0xFFFFu;
        if (safe_read(begin + i * sizeof(std::uint16_t), cur) && cur == flag_id) {
            return true;
        }
    }
    return false;
}

// Note: 0xA0E500 / 0xA110C0 / 0xA0E6C0 are CProvince::SetBaseTax / SetBaseProduction / SetBaseManpower
// and expect the NEW absolute fixed-point value (milli, >= 1000), NOT a relative delta.
inline void call_prov_set_base_tax_seh(void* prov, std::int32_t next_milli) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::province_add_base_tax>(sym::province_add_base_tax);
    if (!fn || !prov) return;
    if (next_milli < 1000) next_milli = 1000;
    __try {
        fn(prov, &next_milli, true);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline void call_prov_set_base_prod_seh(void* prov, std::int32_t next_milli) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::province_add_base_production>(sym::province_add_base_production);
    if (!fn || !prov) return;
    if (next_milli < 1000) next_milli = 1000;
    __try {
        fn(prov, &next_milli, true);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline void call_prov_set_base_mp_seh(void* prov, std::int32_t next_milli) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::province_add_base_manpower>(sym::province_add_base_manpower);
    if (!fn || !prov) return;
    if (next_milli < 1000) next_milli = 1000;
    __try {
        fn(prov, &next_milli, true);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline void call_prov_add_autonomy_seh(void* prov, std::int32_t delta_milli) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::province_add_local_autonomy>(sym::province_add_local_autonomy);
    if (!fn || !prov || delta_milli == 0) return;
    __try {
        fn(prov, &delta_milli, true, false, false);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline void call_prov_set_autonomy_seh(void* prov, std::int32_t val_milli) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::province_set_local_autonomy>(sym::province_set_local_autonomy);
    if (!fn || !prov) return;
    __try {
        fn(prov, &val_milli, true);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline void call_prov_refresh_modifiers_seh(void* prov) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::province_refresh_modifiers>(sym::province_refresh_modifiers);
    if (!fn || !prov) return;
    __try {
        fn(prov);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline bool tag_vec_contains(std::uintptr_t prov_addr, std::size_t begin_off, std::size_t end_off,
                             std::int16_t target_idx) noexcept {
    std::uintptr_t begin = 0, end = 0;
    if (!safe_read(prov_addr + begin_off, begin) || !safe_read(prov_addr + end_off, end) || end <= begin) {
        return false;
    }
    const std::size_t n = (end - begin) / sizeof(std::uint64_t);
    if (n > 2048) return false;
    for (std::size_t i = 0; i < n; ++i) {
        std::uint64_t t = kInvalidTag;
        if (safe_read(begin + i * 8, t) && tag_is_valid(t) && tag_index(t) == target_idx) {
            return true;
        }
    }
    return false;
}

inline bool province_has_any_core_of(std::uintptr_t prov_addr, std::uint64_t tag) noexcept {
    if (prov_addr < 0x10000 || !tag_is_valid(tag)) return false;
    return tag_vec_contains(prov_addr, g_layout.province_cores_begin, g_layout.province_cores_end, tag_index(tag));
}

inline bool province_has_full_core_of(std::uintptr_t prov_addr, std::uint64_t tag) noexcept {
    if (!province_has_any_core_of(prov_addr, tag)) return false;
    return !tag_vec_contains(prov_addr, g_layout.province_tcores_begin, g_layout.province_tcores_end, tag_index(tag));
}

inline void call_grant_province_core_seh(std::uintptr_t prov_addr, std::uint64_t tag, bool full_core) noexcept {
    auto add_core_fn = anvil::Host{}.function<sym::Types::province_add_core>(sym::province_add_core);
    auto rem_tc_fn = anvil::Host{}.function<sym::Types::tag_vec_remove>(sym::tag_vec_remove);
    auto emp_tc_fn = anvil::Host{}.function<sym::Types::tag_vec_emplace>(sym::tag_vec_emplace);
    auto on_upd_fn = anvil::Host{}.function<sym::Types::province_on_core_updated>(sym::province_on_core_updated);
    auto notify_fn = anvil::Host{}.function<sym::Types::session_notify_core>(sym::session_notify_core);
    if (!add_core_fn || prov_addr < 0x10000 || !tag_is_valid(tag)) return;

    const bool already_any = province_has_any_core_of(prov_addr, tag);
    const bool already_terr = tag_vec_contains(prov_addr, g_layout.province_tcores_begin, g_layout.province_tcores_end, tag_index(tag));
    if (already_any && !already_terr) return;  // Already has full core!
    if (!full_core && already_any) return;     // Already has territorial (or full) core!

    void* prov = reinterpret_cast<void*>(prov_addr);
    void* tvec = reinterpret_cast<void*>(prov_addr + g_layout.province_tcores_begin);
    std::uint64_t owner_tag = kInvalidTag;
    (void)safe_read(prov_addr + g_layout.province_owner, owner_tag);

    __try {
        if (!already_any) {
            add_core_fn(prov, tag, true, false);
        }
        if (full_core) {
            if (already_terr && rem_tc_fn) {
                (void)rem_tc_fn(tvec, &tag);
            }
        } else if (!already_terr && emp_tc_fn) {
            void* end_pos = *reinterpret_cast<void**>(prov_addr + g_layout.province_tcores_end);
            emp_tc_fn(tvec, end_pos, &tag);
        }
        if (tag_is_valid(owner_tag) && tag_index(owner_tag) == tag_index(tag) && on_upd_fn) {
            on_upd_fn(prov);
        }
        if (tag_is_valid(owner_tag) && notify_fn) {
            notify_fn(owner_tag);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline void call_take_province_loot_seh(std::uintptr_t prov_addr, std::uintptr_t receiver_country,
                                        std::uint64_t receiver_tag) noexcept {
    auto take_fn = anvil::Host{}.function<sym::Types::province_take_loot>(sym::province_take_loot);
    auto inc_fn = anvil::Host{}.function<sym::Types::country_add_income>(sym::country_add_income);
    if (!take_fn || !inc_fn || prov_addr < 0x10000 || receiver_country < 0x10000) return;
    std::int32_t rem_loot = 0;
    if (!safe_read(prov_addr + g_layout.province_loot, rem_loot) || rem_loot <= 0) return;
    __try {
        take_fn(reinterpret_cast<void*>(prov_addr), &rem_loot, receiver_tag);
        inc_fn(reinterpret_cast<void*>(receiver_country), 0x12, &rem_loot, false);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline bool call_province_can_raze_native_seh(const void* prov, std::uint64_t country_tag) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::province_can_raze>(sym::province_can_raze);
    if (!fn || !prov || !tag_is_valid(country_tag)) return false;
    __try {
        return fn(prov, country_tag, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline void call_fire_province_on_action_seh(std::int32_t prov_id, const char* action_name) noexcept {
    auto s_ctor = anvil::Host{}.function<sym::Types::scope_ctor>(sym::scope_ctor);
    auto s_dtor = anvil::Host{}.function<sym::Types::scope_dtor>(sym::scope_dtor);
    if (!s_ctor || !s_dtor || prov_id <= 0 || !action_name) return;
    alignas(16) std::uint8_t scope_buf[kScopeBytes]{};
    __try {
        s_ctor(scope_buf, kInvalidTag, prov_id, 0);
        (void)edg::core::OnActionEngine::instance().fire_by_name(action_name, scope_buf);
        s_dtor(scope_buf);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline const void* call_get_subject_type_seh(const void* country) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::country_get_subject_type>(sym::country_get_subject_type);
    if (!fn || !country) return nullptr;
    __try {
        return fn(country);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

inline bool is_country_in_subject_chain(std::uint64_t candidate_tag, std::uint64_t target_overlord_tag,
                                        int max_depth, bool include_self, bool include_tributary) noexcept {
    if (!tag_is_valid(candidate_tag) || !tag_is_valid(target_overlord_tag)) return false;
    const std::int16_t target_idx = tag_index(target_overlord_tag);
    std::int16_t cur_idx = tag_index(candidate_tag);
    if (cur_idx == target_idx) return include_self;
    if (max_depth <= 0) return false;
    if (max_depth > 16) max_depth = 16;

    std::array<std::int16_t, 18> visited{};
    std::size_t vis_n = 0;
    visited[vis_n++] = cur_idx;

    std::uint64_t cur_tag = candidate_tag;
    for (int depth = 0; depth < max_depth; ++depth) {
        const std::uintptr_t cur_country = country_of_tag(cur_tag);
        if (cur_country == 0) return false;

        std::uint64_t ov_tag = kInvalidTag;
        if (!safe_read(cur_country + g_layout.country_overlord, ov_tag) || !tag_is_valid(ov_tag)) {
            return false;
        }

        if (!include_tributary) {
            const void* st = call_get_subject_type_seh(reinterpret_cast<const void*>(cur_country));
            if (!st) return false;
            const std::uintptr_t st_addr = reinterpret_cast<std::uintptr_t>(st);
            std::uint8_t fa = 0, fb = 0;
            (void)safe_read(st_addr + g_layout.subject_type_non_sov_a, fa);
            (void)safe_read(st_addr + g_layout.subject_type_non_sov_b, fb);
            if (fa == 0 && fb == 0) return false;
        }

        const std::int16_t ov_idx = tag_index(ov_tag);
        if (ov_idx == target_idx) return true;

        for (std::size_t i = 0; i < vis_n; ++i) {
            if (visited[i] == ov_idx) return false;  // cycle guard
        }
        if (vis_n < visited.size()) visited[vis_n++] = ov_idx;
        cur_tag = ov_tag;
    }
    return false;
}

inline bool call_construction_get_type_seh(void* construction, std::uint8_t& out_type) noexcept {
    if (!construction) return false;
    __try {
        void** vt = *reinterpret_cast<void***>(construction);
        if (!vt || !vt[0x70 / 8]) return false;
        using GetTypeFn = std::uint8_t (*)(void*);
        out_type = reinterpret_cast<GetTypeFn>(vt[0x70 / 8])(construction);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline std::int32_t call_parse_special_unit_cat_seh(const void* gs_raw) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::parse_special_unit_category>(sym::parse_special_unit_category);
    if (!fn || !gs_raw) return 23;
    __try {
        return fn(gs_raw);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 23;
    }
}

inline bool call_spawn_unit_seh(void* country, std::int32_t special_cat, const void* unit_def,
                                void* province, std::int32_t count, bool costs_manpower) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::spawn_unit>(sym::spawn_unit);
    if (!fn || !country || !unit_def || !province || count <= 0) return false;
    __try {
        // 6th arg is apply_starting_damage (false = spawn at full normal strength, matching 0x62B059)
        (void)fn(country, special_cat, unit_def, province, count, false, costs_manpower);
        call_recalc_modifiers_seh(country);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline void call_destroy_single_subunit_seh(void* unit, void* subunit) noexcept {
    auto detach_fn = anvil::Host{}.function<sym::Types::unit_detach_subunit>(sym::unit_detach_subunit);
    if (!detach_fn || !unit || !subunit) return;
    __try {
        const std::uintptr_t u_addr = reinterpret_cast<std::uintptr_t>(unit);
        void* combat = *reinterpret_cast<void**>(u_addr + g_layout.unit_combat);
        if (combat != nullptr) {
            const std::uintptr_t c_addr = reinterpret_cast<std::uintptr_t>(combat);
            using SideDetachFn = void (*)(void*, void*);
            void* side_a = *reinterpret_cast<void**>(c_addr + 0x20);
            if (side_a) {
                void** vta = *reinterpret_cast<void***>(side_a);
                if (vta && vta[0x70 / 8]) reinterpret_cast<SideDetachFn>(vta[0x70 / 8])(side_a, subunit);
            }
            combat = *reinterpret_cast<void**>(u_addr + g_layout.unit_combat);
            if (combat) {
                void* side_b = *reinterpret_cast<void**>(reinterpret_cast<std::uintptr_t>(combat) + 0x28);
                if (side_b) {
                    void** vtb = *reinterpret_cast<void***>(side_b);
                    if (vtb && vtb[0x70 / 8]) reinterpret_cast<SideDetachFn>(vtb[0x70 / 8])(side_b, subunit);
                }
            }
        }
        detach_fn(unit, subunit);
        void** sub_vt = *reinterpret_cast<void***>(subunit);
        if (sub_vt && sub_vt[0]) {
            using DelDtorFn = void* (*)(void*, std::uint32_t);
            (void)reinterpret_cast<DelDtorFn>(sub_vt[0])(subunit, 1u);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline void call_disband_empty_unit_seh(void* unit) noexcept {
    auto fn = anvil::Host{}.function<sym::Types::game_disband_unit>(sym::game_disband_unit);
    const std::uintptr_t root = game_root_ptr();
    if (!fn || !unit || root == 0) return;
    __try {
        fn(reinterpret_cast<void*>(root), unit, "edg_script_ext");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// --- Mei UTF-8 detection & localisation helper (delegated to edg::core) ---

using edg::core::game_text_is_utf8;

inline std::string localise_key(const char* key) {
    return edg::core::localise_key_or_empty(key);
}

}  // namespace edg_script

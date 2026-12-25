#pragma once

// P3: Fast Native Province / Subject Chain Query Triggers:
//   - `edg_subject_chain_holds`: arbitrary-depth recursive overlord pointer-walk
//     (works on both Province scope and Country scope, eliminating 321x macro expansions).
//   - `edg_has_any_construction`: O(1) province active construction category mask check
//     with configurable `include` / `exclude` category filters.

#include "core/trigger_engine.hpp"
#include "primitive_logic.hpp"
#include "script_bridge.hpp"

#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>

namespace edg_script {

struct CompiledSubjectChainHoldsTrigger {
    std::string who_text;
    NativeScopeTarget who_target;
    int max_depth = 8;
    bool include_self = true;
    bool include_tributary = false;
    bool require_controlled = false;
    bool hidden = false;
    std::string custom_tooltip_key;
};

inline void* compile_subject_chain_holds(const RawBlock& block) {
    auto* t = new CompiledSubjectChainHoldsTrigger();
    if (!block.is_block) {
        t->who_text = std::string(trim_ascii(block.plain_value));
        (void)t->who_target.init_from_text(t->who_text);
        return t;
    }

    for (const RawMember& m : block.members) {
        const std::string k = to_lower_ascii(trim_ascii(m.name));
        const std::string_view v = trim_ascii(m.value);
        if (k == "who" || k == "country" || k == "overlord") {
            t->who_text.assign(v);
            (void)(t->who_target.init_from_token(m.rhs_token) || t->who_target.init_from_text(v));
        } else if (k == "max_depth" || k == "depth") {
            std::int64_t dv = 8000;
            if (parse_fixed_milli(v, dv)) t->max_depth = static_cast<int>(dv / 1000);
        } else if (k == "include_self") {
            (void)parse_bool_yes_no(v, t->include_self);
        } else if (k == "include_tributary") {
            (void)parse_bool_yes_no(v, t->include_tributary);
        } else if (k == "require_controlled") {
            (void)parse_bool_yes_no(v, t->require_controlled);
        } else if (k == "hidden") {
            (void)parse_bool_yes_no(v, t->hidden);
        } else if (k == "tooltip" || k == "custom_tooltip") {
            t->custom_tooltip_key.assign(v);
        }
    }
    return t;
}

inline bool evaluate_subject_chain_holds(void* compiled, void* scope) {
    const auto* t = static_cast<const CompiledSubjectChainHoldsTrigger*>(compiled);
    if (!t || !scope) return false;

    const ScopeInfo cur = inspect_scope(scope);
    ScopeInfo who_sc = t->who_target.resolve(scope);
    if (who_sc.country == 0 && !t->who_text.empty()) {
        who_sc = resolve_scope_chain(scope, cur, t->who_text, nullptr);
    }
    std::uint64_t target_tag = who_sc.country_tag;
    if (!tag_is_valid(target_tag)) {
        (void)scope_country_or_owner(who_sc, &target_tag);
    }
    if (!tag_is_valid(target_tag)) return false;

    // Province scope: check province owner (and optionally controller)
    if (cur.province != 0 && cur.country == 0) {
        std::uint64_t own_tag = kInvalidTag;
        if (!safe_read(cur.province + g_layout.province_owner, own_tag) || !tag_is_valid(own_tag)) {
            return false;
        }
        if (!is_country_in_subject_chain(own_tag, target_tag, t->max_depth, t->include_self, t->include_tributary)) {
            return false;
        }
        if (t->require_controlled) {
            std::uint64_t ctrl_tag = kInvalidTag;
            if (!safe_read(cur.province + g_layout.province_controller, ctrl_tag) || !tag_is_valid(ctrl_tag)) {
                return false;
            }
            if (!is_country_in_subject_chain(ctrl_tag, target_tag, t->max_depth, t->include_self, t->include_tributary)) {
                return false;
            }
        }
        return true;
    }

    // Country scope: check if scoped country is in `who`'s subject chain
    if (tag_is_valid(cur.country_tag)) {
        return is_country_in_subject_chain(cur.country_tag, target_tag, t->max_depth, t->include_self, t->include_tributary);
    }
    return false;
}

inline std::string describe_subject_chain_holds(void* compiled, void* scope, bool invert) {
    const auto* t = static_cast<const CompiledSubjectChainHoldsTrigger*>(compiled);
    if (!t || t->hidden) return {};
    if (!t->custom_tooltip_key.empty()) {
        const std::string loc = localise_key(t->custom_tooltip_key.c_str());
        return loc.empty() ? t->custom_tooltip_key : loc;
    }

    std::string who_label = t->who_text;
    if (scope != nullptr) {
        const ScopeInfo cur = inspect_scope(scope);
        ScopeInfo who_sc = t->who_target.resolve(scope);
        if (who_sc.country == 0 && !t->who_text.empty()) {
            who_sc = resolve_scope_chain(scope, cur, t->who_text, nullptr);
        }
        if (tag_is_valid(who_sc.country_tag)) {
            const std::string tag_str = tag_to_text(who_sc.country_tag);
            const std::string loc_name = localise_key(tag_str.c_str());
            who_label = loc_name.empty() ? tag_str : loc_name;
        }
    }

    const bool zh = game_text_is_utf8();
    if (zh) {
        return invert ? ("非由\xA7Y" + who_label + "\xA7!或其任意层级非朝贡属国持有")
                      : ("由\xA7Y" + who_label + "\xA7!或其任意层级非朝贡属国持有");
    }
    return invert ? ("NOT owned by \xA7Y" + who_label + "\xA7! or its subject chain")
                  : ("Owned by \xA7Y" + who_label + "\xA7! or its subject chain");
}

inline void destroy_subject_chain_holds(void* compiled) {
    delete static_cast<CompiledSubjectChainHoldsTrigger*>(compiled);
}

// --- `edg_has_any_construction` ---

struct CompiledHasAnyConstructionTrigger {
    std::uint32_t active_mask = kConstMaskCivil;
    bool by_owner_only = true;
    bool expect_yes = true;
    bool hidden = false;
    std::string custom_tooltip_key;
};

inline void* compile_has_any_construction(const RawBlock& block) {
    auto* t = new CompiledHasAnyConstructionTrigger();
    if (!block.is_block) {
        const std::string low = to_lower_ascii(trim_ascii(block.plain_value));
        if (low == "no") {
            t->expect_yes = false;
        } else if (low == "yes" || low == "civil") {
            t->active_mask = kConstMaskCivil;
        } else {
            bool ok = true;
            const std::uint32_t m = parse_construction_mask(low, ok);
            if (m != 0) t->active_mask = m;
        }
        return t;
    }

    std::uint32_t include_mask = kConstMaskCivil;
    std::uint32_t exclude_mask = 0u;
    for (const RawMember& m : block.members) {
        const std::string k = to_lower_ascii(trim_ascii(m.name));
        const std::string_view v = trim_ascii(m.value);
        if (k == "include" || k == "only" || k == "types") {
            bool ok = true;
            include_mask = parse_construction_mask(v, ok);
        } else if (k == "exclude" || k == "ignore") {
            bool ok = true;
            exclude_mask |= parse_construction_mask(v, ok);
        } else if (k == "include_military") {
            bool b = false;
            if (parse_bool_yes_no(v, b)) {
                if (b) include_mask |= kConstMaskMilitary;
                else exclude_mask |= kConstMaskMilitary;
            }
        } else if (k == "by_owner_only") {
            (void)parse_bool_yes_no(v, t->by_owner_only);
        } else if (k == "hidden") {
            (void)parse_bool_yes_no(v, t->hidden);
        } else if (k == "tooltip" || k == "custom_tooltip") {
            t->custom_tooltip_key.assign(v);
        }
    }
    t->active_mask = include_mask & (~exclude_mask);
    return t;
}

inline bool evaluate_has_any_construction(void* compiled, void* scope) {
    const auto* t = static_cast<const CompiledHasAnyConstructionTrigger*>(compiled);
    if (!t || !scope) return false;

    const ScopeInfo cur = inspect_scope(scope);
    if (cur.province == 0) return false;

    std::uint64_t owner_tag = kInvalidTag;
    (void)safe_read(cur.province + g_layout.province_owner, owner_tag);
    const std::int16_t owner_idx = tag_is_valid(owner_tag) ? tag_index(owner_tag) : -1;

    std::uintptr_t node = 0;
    if (!safe_read(cur.province + g_layout.province_constructions, node)) return !t->expect_yes;

    bool found = false;
    for (int guard = 0; guard < 128 && node >= 0x10000; ++guard) {
        std::uintptr_t c_ptr = 0;
        if (safe_read(node, c_ptr) && c_ptr >= 0x10000) {
            bool owner_ok = true;
            if (t->by_owner_only && owner_idx >= 0) {
                std::uint64_t c_owner = kInvalidTag;
                if (safe_read(c_ptr + 0x40, c_owner) && tag_is_valid(c_owner)) {
                    owner_ok = (tag_index(c_owner) == owner_idx);
                }
            }
            if (owner_ok) {
                std::uint8_t ctype = 0;
                if (call_construction_get_type_seh(reinterpret_cast<void*>(c_ptr), ctype) &&
                    ctype >= 2 && ctype <= 11) {
                    if ((t->active_mask & (1u << ctype)) != 0u) {
                        found = true;
                        break;
                    }
                }
            }
        }
        std::uintptr_t next = 0;
        if (!safe_read(node + 0x10, next) || next == node) break;
        node = next;
    }

    return t->expect_yes ? found : !found;
}

inline std::string describe_has_any_construction(void* compiled, void*, bool invert) {
    const auto* t = static_cast<const CompiledHasAnyConstructionTrigger*>(compiled);
    if (!t || t->hidden) return {};
    if (!t->custom_tooltip_key.empty()) {
        const std::string loc = localise_key(t->custom_tooltip_key.c_str());
        return loc.empty() ? t->custom_tooltip_key : loc;
    }
    const bool eff_inv = t->expect_yes ? invert : !invert;
    const bool zh = game_text_is_utf8();
    return eff_inv ? (zh ? "省份当前没有任何进行中的建造或行政项目" : "Province has NO ongoing construction")
                   : (zh ? "省份当前有正在进行的建造或行政项目" : "Province has an ongoing construction");
}

inline void destroy_has_any_construction(void* compiled) {
    delete static_cast<CompiledHasAnyConstructionTrigger*>(compiled);
}

inline bool register_province_query_triggers(edg::core::TriggerEngine& triggers,
                                             const std::atomic<bool>* suspended_flag) {
    edg::core::TriggerSpec s1;
    s1.key = "edg_subject_chain_holds";
    s1.accepts_block = true;
    s1.accepts_plain = true;
    s1.module_suspended = suspended_flag;
    s1.compile = &compile_subject_chain_holds;
    s1.evaluate = &evaluate_subject_chain_holds;
    s1.describe = &describe_subject_chain_holds;
    s1.destroy = &destroy_subject_chain_holds;

    edg::core::TriggerSpec s2;
    s2.key = "edg_has_any_construction";
    s2.accepts_block = true;
    s2.accepts_plain = true;
    s2.module_suspended = suspended_flag;
    s2.compile = &compile_has_any_construction;
    s2.evaluate = &evaluate_has_any_construction;
    s2.describe = &describe_has_any_construction;
    s2.destroy = &destroy_has_any_construction;

    return triggers.register_trigger(std::move(s1)) && triggers.register_trigger(std::move(s2));
}

}  // namespace edg_script

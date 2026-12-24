#pragma once
// Patch syntax parser, domain-aware key resolver (missions, events, decisions,
// common/*), and single-pass AST applier for edg-mod-patcher.

#include "clausewitz_ast.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace edg_patcher {

enum class DomainKind : std::uint8_t {
    Missions,   // missions/ : 2-level (series -> mission), auto-drill
    Events,     // events/   : attribute-keyed (*_event with id = ns.num)
    Decisions,  // decisions/: 2-level (country_decisions -> decision), auto-drill
    OnActions,  // common/on_actions: multi-file additive fixed-key domain (requires explicit target file for edits)
    Common,     // common/*  : standard 1-level top-level key
};

[[nodiscard]] inline std::string to_lower_ascii_copy(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

[[nodiscard]] inline DomainKind classify_domain(std::string_view rel_dir) noexcept {
    // Normalize leading slash if present.
    while (!rel_dir.empty() && (rel_dir.front() == '/' || rel_dir.front() == '\\')) {
        rel_dir.remove_prefix(1);
    }
    const std::string low = to_lower_ascii_copy(rel_dir);
    if (low == "missions" || low.rfind("missions/", 0) == 0) return DomainKind::Missions;
    if (low == "events" || low.rfind("events/", 0) == 0) return DomainKind::Events;
    if (low == "decisions" || low.rfind("decisions/", 0) == 0) return DomainKind::Decisions;
    if (low == "common/on_actions" || low.rfind("common/on_actions/", 0) == 0) return DomainKind::OnActions;
    return DomainKind::Common;
}

[[nodiscard]] inline bool is_glob_pattern(std::string_view pattern) noexcept {
    return pattern.find('*') != std::string_view::npos || pattern.find('?') != std::string_view::npos;
}

// Case-insensitive glob matcher supporting '*' and '?'.
[[nodiscard]] inline bool wildcard_match_ci(std::string_view pattern, std::string_view text) noexcept {
    std::size_t p = 0;
    std::size_t t = 0;
    std::size_t star_p = std::string_view::npos;
    std::size_t star_t = 0;
    while (t < text.size()) {
        if (p < pattern.size() &&
            (pattern[p] == '?' ||
             std::tolower(static_cast<unsigned char>(pattern[p])) ==
                 std::tolower(static_cast<unsigned char>(text[t])))) {
            ++p;
            ++t;
        } else if (p < pattern.size() && pattern[p] == '*') {
            star_p = p++;
            star_t = t;
        } else if (star_p != std::string_view::npos) {
            p = star_p + 1;
            t = ++star_t;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') ++p;
    return p == pattern.size();
}

// Normalizes a target file spec relative to domain_dir:
//   - "EDG_H04OnActions.txt" -> "<domain_dir>/EDG_H04OnActions.txt"
//   - "*"                    -> "<domain_dir>/*"
//   - "common/on_actions/00_on_actions.txt" -> unchanged (slashes normalized)
[[nodiscard]] inline std::string resolve_target_file_spec(std::string_view domain_dir, std::string_view raw_spec) {
    std::string spec(raw_spec);
    std::replace(spec.begin(), spec.end(), '\\', '/');
    while (!spec.empty() && spec.front() == '/') spec.erase(spec.begin());
    if (spec.empty()) return {};
    if (spec.find('/') != std::string::npos) return spec;
    std::string base(domain_dir);
    std::replace(base.begin(), base.end(), '\\', '/');
    while (!base.empty() && base.front() == '/') base.erase(base.begin());
    while (!base.empty() && base.back() == '/') base.pop_back();
    if (base.empty()) return spec;
    return base + "/" + spec;
}

enum class PatchOpKind : std::uint8_t {
    Replace,
    TryReplace,
    ReplaceOrCreate,
    Inject,
    TryInject,
    Prepend,
    TryPrepend,
    Patch,
    TryPatch,
    Remove,
    TryRemove,
    RemoveValue,
    TryRemoveValue,
};

[[nodiscard]] inline bool is_try_op(PatchOpKind op) noexcept {
    switch (op) {
        case PatchOpKind::TryReplace:
        case PatchOpKind::TryInject:
        case PatchOpKind::TryPrepend:
        case PatchOpKind::TryPatch:
        case PatchOpKind::TryRemove:
        case PatchOpKind::TryRemoveValue:
            return true;
        default:
            return false;
    }
}

[[nodiscard]] inline std::optional<std::pair<PatchOpKind, std::string_view>> parse_op_prefix(
    std::string_view key) noexcept {
    const std::size_t colon = key.find(':');
    if (colon == std::string_view::npos || colon == 0 || colon + 1 >= key.size()) {
        return std::nullopt;
    }
    const std::string_view prefix = key.substr(0, colon);
    const std::string_view sel = key.substr(colon + 1);

    if (prefix == "REPLACE") return std::make_pair(PatchOpKind::Replace, sel);
    if (prefix == "TRY_REPLACE") return std::make_pair(PatchOpKind::TryReplace, sel);
    if (prefix == "REPLACE_OR_CREATE") return std::make_pair(PatchOpKind::ReplaceOrCreate, sel);
    if (prefix == "INJECT") return std::make_pair(PatchOpKind::Inject, sel);
    if (prefix == "TRY_INJECT") return std::make_pair(PatchOpKind::TryInject, sel);
    if (prefix == "PREPEND") return std::make_pair(PatchOpKind::Prepend, sel);
    if (prefix == "TRY_PREPEND") return std::make_pair(PatchOpKind::TryPrepend, sel);
    if (prefix == "PATCH") return std::make_pair(PatchOpKind::Patch, sel);
    if (prefix == "TRY_PATCH") return std::make_pair(PatchOpKind::TryPatch, sel);
    if (prefix == "REMOVE" || prefix == "DELETE") return std::make_pair(PatchOpKind::Remove, sel);
    if (prefix == "TRY_REMOVE" || prefix == "TRY_DELETE") return std::make_pair(PatchOpKind::TryRemove, sel);
    if (prefix == "REMOVE_VALUE") return std::make_pair(PatchOpKind::RemoveValue, sel);
    if (prefix == "TRY_REMOVE_VALUE") return std::make_pair(PatchOpKind::TryRemoveValue, sel);
    return std::nullopt;
}

struct PatchDirective {
    PatchOpKind op = PatchOpKind::Replace;
    std::string selector;
    std::string target_file;      // Optional directive-level [file=...] extracted from root selector
    std::uint32_t line = 0;

    // Raw value text from the patch file (for REPLACE / REPLACE_OR_CREATE:
    // scalar or "{ ... }"; for INJECT / PREPEND: inner body without outer braces).
    std::string raw_value;
    std::string inner_body;
    bool value_is_block = false;

    // For REMOVE_VALUE: list of scalar values to remove from the target list block.
    std::vector<std::string> remove_values;

    // For PATCH / TRY_PATCH: recursive child directives.
    std::vector<PatchDirective> children;
};

struct PatchFile {
    std::string mod_name;
    std::string source_path;      // Diagnostic display path
    std::string domain_dir;       // e.g. "missions", "events", "decisions", "common/on_actions"
    DomainKind domain_kind = DomainKind::Common;

    // Optional file-header directives
    std::string target_file;      // @target = "missions/00EDG_BOHMissions.txt"
    std::vector<std::string> require_mods;       // @if_mod = "..."
    std::vector<std::string> require_workshops;  // @if_workshop = "..."

    std::vector<PatchDirective> directives;
    std::vector<std::string> parse_errors;
};

// Selector segment after splitting a path like:
//   "option[name=EDG_BOH.10.a]"
//   "on_monthly_pulse[file=EDG_H04OnActions.txt][1]"
//   "if[has=EDG_H04_base_dip_power_flag]"
struct SelectorSegment {
    std::string key;
    std::optional<int> ordinal;          // 1-based positive, or negative from end (-1 = last)
    std::string pred_attr;               // e.g. "name" in option[name=EDG_BOH.10.a]
    std::string pred_value;              // e.g. "EDG_BOH.10.a"
    std::string file_filter;             // e.g. "EDG_H04OnActions.txt" or "*" from [file=...]
    std::vector<std::string> has_tokens; // e.g. ["EDG_H04_base_dip_power_flag"] from [has=...]
};

[[nodiscard]] inline std::string_view trim_ws(std::string_view sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    return sv;
}

[[nodiscard]] inline SelectorSegment parse_selector_segment(std::string_view seg) {
    SelectorSegment out;
    const std::size_t first_lb = seg.find('[');
    if (first_lb == std::string_view::npos) {
        out.key = std::string(seg);
        return out;
    }

    out.key = std::string(seg.substr(0, first_lb));
    std::size_t pos = first_lb;
    while (pos < seg.size() && seg[pos] == '[') {
        const std::size_t rb = seg.find(']', pos + 1);
        if (rb == std::string_view::npos) break;
        const std::string_view inside = trim_ws(seg.substr(pos + 1, rb - pos - 1));
        pos = rb + 1;

        const std::size_t eq = inside.find('=');
        if (eq != std::string_view::npos) {
            const std::string_view lhs = trim_ws(inside.substr(0, eq));
            const std::string_view rhs = unquote(trim_ws(inside.substr(eq + 1)));
            const std::string lhs_low = to_lower_ascii_copy(lhs);
            if (lhs_low == "file") {
                out.file_filter = std::string(rhs);
            } else if (lhs_low == "has") {
                if (!rhs.empty()) out.has_tokens.emplace_back(rhs);
            } else {
                out.pred_attr = std::string(lhs);
                out.pred_value = std::string(rhs);
            }
            continue;
        }

        // Check 1-based ordinal inside brackets, e.g. option[1] or option[-1].
        if (!inside.empty()) {
            int sign = 1;
            std::size_t i = 0;
            if (inside[0] == '-') {
                sign = -1;
                i = 1;
            }
            int val = 0;
            bool valid = (i < inside.size());
            for (; i < inside.size(); ++i) {
                if (!std::isdigit(static_cast<unsigned char>(inside[i]))) {
                    valid = false;
                    break;
                }
                val = val * 10 + (inside[i] - '0');
            }
            if (valid && val != 0) {
                out.ordinal = sign * val;
            }
        }
    }

    return out;
}

// Split a selector string on '.' outside [...] brackets.
[[nodiscard]] inline std::vector<std::string> split_selector_raw(std::string_view selector) {
    std::vector<std::string> parts;
    std::size_t start = 0;
    int bracket_depth = 0;
    for (std::size_t i = 0; i < selector.size(); ++i) {
        const char c = selector[i];
        if (c == '[') {
            ++bracket_depth;
        } else if (c == ']' && bracket_depth > 0) {
            --bracket_depth;
        } else if (c == '.' && bracket_depth == 0) {
            parts.emplace_back(selector.substr(start, i - start));
            start = i + 1;
        }
    }
    if (start <= selector.size()) {
        parts.emplace_back(selector.substr(start));
    }
    return parts;
}

// Helper: parse a single AST node inside a patch file into a PatchDirective.
inline bool parse_patch_node(
    const Document& pdoc,
    const Node& n,
    PatchDirective& out,
    std::vector<std::string>& errors) {
    std::string_view key_sv;
    if (n.kind == NodeKind::Statement) {
        key_sv = pdoc.key_text(n);
    } else if (n.kind == NodeKind::BareValue && !n.is_block) {
        key_sv = pdoc.val_text(n);
    } else {
        errors.push_back("line " + std::to_string(n.line) + ": unexpected anonymous block in patch file");
        return false;
    }

    const auto parsed = parse_op_prefix(key_sv);
    if (!parsed.has_value()) {
        errors.push_back("line " + std::to_string(n.line) + ": unknown patch directive '" + std::string(key_sv) + "'");
        return false;
    }

    out.op = parsed->first;
    out.selector = std::string(parsed->second);
    out.line = n.line;

    if (out.op == PatchOpKind::Remove || out.op == PatchOpKind::TryRemove) {
        return true;
    }

    if (n.kind != NodeKind::Statement) {
        errors.push_back("line " + std::to_string(n.line) + ": directive '" + std::string(key_sv) + "' requires '= <value>'");
        return false;
    }

    out.value_is_block = n.is_block;
    out.raw_value = std::string(pdoc.val_raw(n));
    if (n.is_block) {
        out.inner_body = std::string(trim_ws(pdoc.inner_raw(n)));
    }

    if (out.op == PatchOpKind::Inject || out.op == PatchOpKind::TryInject ||
        out.op == PatchOpKind::Prepend || out.op == PatchOpKind::TryPrepend) {
        if (!n.is_block) {
            errors.push_back("line " + std::to_string(n.line) + ": INJECT/PREPEND requires a '{ ... }' block");
            return false;
        }
        return true;
    }

    if (out.op == PatchOpKind::RemoveValue || out.op == PatchOpKind::TryRemoveValue) {
        if (!n.is_block) {
            out.remove_values.emplace_back(pdoc.val_text(n));
        } else {
            for (const auto& ch : n.children) {
                if (ch.kind == NodeKind::BareValue && !ch.is_block) {
                    out.remove_values.emplace_back(pdoc.val_text(ch));
                }
            }
        }
        return true;
    }

    if (out.op == PatchOpKind::Patch || out.op == PatchOpKind::TryPatch) {
        if (!n.is_block) {
            errors.push_back("line " + std::to_string(n.line) + ": PATCH requires a '{ ... }' block");
            return false;
        }
        for (const auto& ch : n.children) {
            PatchDirective child_dir;
            if (parse_patch_node(pdoc, ch, child_dir, errors)) {
                out.children.push_back(std::move(child_dir));
            }
        }
        return true;
    }

    return true;
}

// Extract optional directive-level [file=...] from the root segment of a selector
// (handles both `on_monthly_pulse[file=foo.txt]` and `EDG_BOH.10[file=foo.txt]`).
[[nodiscard]] inline std::string extract_selector_file_filter(DomainKind domain, std::string_view selector) {
    const auto parts = split_selector_raw(selector);
    if (parts.empty()) return {};
    const SelectorSegment seg0 = parse_selector_segment(parts[0]);
    if (!seg0.file_filter.empty()) return seg0.file_filter;
    if (domain == DomainKind::Events && parts.size() >= 2) {
        const SelectorSegment seg1 = parse_selector_segment(parts[1]);
        bool all_digits = !seg1.key.empty();
        for (char c : seg1.key) {
            if (!std::isdigit(static_cast<unsigned char>(c))) {
                all_digits = false;
                break;
            }
        }
        if (all_digits && !seg1.file_filter.empty()) return seg1.file_filter;
    }
    return {};
}

// True when selector targets a bare top-level key (no sub-path, no ordinal, no attr/has predicates).
[[nodiscard]] inline bool is_pure_top_level_selector(std::string_view selector) {
    const auto parts = split_selector_raw(selector);
    if (parts.size() != 1) return false;
    const SelectorSegment seg = parse_selector_segment(parts[0]);
    return !seg.key.empty() && !seg.ordinal.has_value() && seg.pred_attr.empty() && seg.has_tokens.empty();
}

// Extract the root lookup key(s) for pre-filtering candidate game files.
[[nodiscard]] inline std::string extract_root_lookup_key(DomainKind domain, std::string_view selector) {
    const auto parts = split_selector_raw(selector);
    if (parts.empty()) return {};
    const SelectorSegment seg0 = parse_selector_segment(parts[0]);
    if (domain == DomainKind::Events && parts.size() >= 2) {
        // Event IDs are <namespace>.<num> (e.g. EDG_BOH.10 or EDG_BOH.10[file=...]).
        const SelectorSegment seg1 = parse_selector_segment(parts[1]);
        bool all_digits = !seg1.key.empty();
        for (char c : seg1.key) {
            if (!std::isdigit(static_cast<unsigned char>(c))) {
                all_digits = false;
                break;
            }
        }
        if (all_digits) {
            return seg0.key + "." + seg1.key;
        }
    }
    return seg0.key;
}

[[nodiscard]] inline std::string effective_directive_target(const PatchFile& pf, const PatchDirective& dir) {
    if (!dir.target_file.empty()) return dir.target_file;
    return pf.target_file;
}

enum class TargetRouteStatus : std::uint8_t {
    Resolved,
    MissingTargetRequired,  // DomainKind::OnActions non-additive op without explicit [file=...] / @target
    NotFound,
};

struct TargetRouteResult {
    TargetRouteStatus status = TargetRouteStatus::NotFound;
    std::vector<std::string> vpaths;
    bool is_new_file = false;
    bool allow_create_on_inject = false;
};

// Pure domain-aware target file routing used by both edg_mod_patcher runtime and unit tests.
// `key_to_vpaths` maps root lookup key -> all active candidate vpaths in alphabetical order.
template <class MapType>
[[nodiscard]] inline TargetRouteResult resolve_directive_targets(
    DomainKind dkind,
    std::string_view domain_dir,
    const PatchFile& pf,
    const PatchDirective& dir,
    MapType& key_to_vpaths) {
    TargetRouteResult out;
    const std::string eff = effective_directive_target(pf, dir);
    const std::string rk = extract_root_lookup_key(dkind, dir.selector);

    if (!eff.empty()) {
        if (is_glob_pattern(eff)) {
            const auto it = key_to_vpaths.find(rk);
            if (it != key_to_vpaths.end()) {
                for (const auto& vp : it->second) {
                    if (wildcard_match_ci(eff, vp)) {
                        out.vpaths.push_back(vp);
                    }
                }
            }
            if (!out.vpaths.empty()) {
                out.status = TargetRouteStatus::Resolved;
            }
            return out;
        }
        out.status = TargetRouteStatus::Resolved;
        out.vpaths.push_back(eff);
        return out;
    }

    // No explicit target file specified ([file=...] or @target):
    if (dkind == DomainKind::OnActions) {
        // Pure top-level INJECT / TRY_INJECT leverages EU4's native additive on_actions merge
        // via a dedicated virtual file without mutating any existing game/mod file.
        if ((dir.op == PatchOpKind::Inject || dir.op == PatchOpKind::TryInject) &&
            is_pure_top_level_selector(dir.selector)) {
            out.status = TargetRouteStatus::Resolved;
            out.vpaths.push_back(resolve_target_file_spec(domain_dir, "zz_edg_patcher_on_actions.txt"));
            out.is_new_file = true;
            out.allow_create_on_inject = true;
            return out;
        }
        // All overwrite / patch / remove / prepend / nested ops on on_actions MUST explicitly
        // name the target file ([file=...] or @target); otherwise refuse execution.
        out.status = TargetRouteStatus::MissingTargetRequired;
        return out;
    }

    const auto it = key_to_vpaths.find(rk);
    if (it != key_to_vpaths.end() && !it->second.empty()) {
        out.status = TargetRouteStatus::Resolved;
        out.vpaths.push_back(it->second.back());
        return out;
    }

    if (dir.op == PatchOpKind::ReplaceOrCreate) {
        const std::string created_vpath = resolve_target_file_spec(domain_dir, "zz_edg_patcher_created.txt");
        out.status = TargetRouteStatus::Resolved;
        out.vpaths.push_back(created_vpath);
        out.is_new_file = true;
        key_to_vpaths[rk].push_back(created_vpath);
        return out;
    }

    out.status = TargetRouteStatus::NotFound;
    return out;
}

[[nodiscard]] inline PatchFile parse_patch_file(
    std::string source,
    std::string mod_name,
    std::string source_path,
    std::string domain_dir) {
    PatchFile pf;
    pf.mod_name = std::move(mod_name);
    pf.source_path = std::move(source_path);
    pf.domain_dir = std::move(domain_dir);
    pf.domain_kind = classify_domain(pf.domain_dir);

    LexOptions opts;
    opts.allow_bracket_selectors = true;
    const Document pdoc = Document::parse(std::move(source), opts);
    for (const auto& d : pdoc.diagnostics) {
        pf.parse_errors.push_back("line " + std::to_string(d.line) + ": " + d.message);
    }

    for (const auto& n : pdoc.roots) {
        if (n.kind == NodeKind::Statement) {
            const std::string_view k = pdoc.key_text(n);
            if (k == "@target") {
                pf.target_file = resolve_target_file_spec(pf.domain_dir, pdoc.val_text(n));
                continue;
            }
            if (k == "@if_mod") {
                pf.require_mods.emplace_back(pdoc.val_text(n));
                continue;
            }
            if (k == "@if_workshop") {
                pf.require_workshops.emplace_back(pdoc.val_text(n));
                continue;
            }
        }
        PatchDirective dir;
        if (parse_patch_node(pdoc, n, dir, pf.parse_errors)) {
            const std::string file_filter = extract_selector_file_filter(pf.domain_kind, dir.selector);
            if (!file_filter.empty()) {
                dir.target_file = resolve_target_file_spec(pf.domain_dir, file_filter);
            }
            pf.directives.push_back(std::move(dir));
        }
    }

    return pf;
}

// Check whether a node is an EU4 event container block.
[[nodiscard]] inline bool is_event_block_key(std::string_view key) noexcept {
    return key == "country_event" || key == "province_event" || key == "unit_event";
}

// Find child statement matching `attr = val` inside a block node.
[[nodiscard]] inline bool block_has_attr(
    const Document& doc,
    const Node& block,
    std::string_view attr,
    std::string_view val) noexcept {
    if (!block.is_block) return false;
    for (const auto& ch : block.children) {
        if (!ch.deleted && ch.kind == NodeKind::Statement && !ch.is_block &&
            doc.key_text(ch) == attr && doc.val_text(ch) == val) {
            return true;
        }
    }
    return false;
}

// Find an event block in `doc.roots` whose child `id = <event_id>`.
[[nodiscard]] inline Node* find_event_by_id(Document& doc, std::string_view event_id) noexcept {
    for (auto it = doc.roots.rbegin(); it != doc.roots.rend(); ++it) {
        if (!it->deleted && it->kind == NodeKind::Statement && it->is_block &&
            is_event_block_key(doc.key_text(*it)) &&
            block_has_attr(doc, *it, "id", event_id)) {
            return &(*it);
        }
    }
    return nullptr;
}

// Recursively check whether a block AST contains an exact key or scalar value token
// (ignores deleted nodes and comments; works on both original and patched ASTs).
[[nodiscard]] inline bool block_contains_token(
    const Document& doc,
    const Node& block,
    std::string_view needle) noexcept {
    if (!block.is_block || needle.empty()) return false;
    for (const auto& ch : block.children) {
        if (ch.deleted) continue;
        if (ch.kind == NodeKind::Statement) {
            if (doc.key_text(ch) == needle) return true;
            if (!ch.is_block && doc.val_text(ch) == needle) return true;
            if (ch.is_block && block_contains_token(doc, ch, needle)) return true;
        } else if (ch.kind == NodeKind::BareValue) {
            if (!ch.is_block && doc.val_text(ch) == needle) return true;
            if (ch.is_block && block_contains_token(doc, ch, needle)) return true;
        }
    }
    return false;
}

// Find a child node matching a SelectorSegment inside `list`.
[[nodiscard]] inline Node* find_child_matching(
    const Document& doc,
    std::vector<Node>& list,
    const SelectorSegment& seg) noexcept {
    std::vector<Node*> matches;
    for (auto& ch : list) {
        if (ch.deleted || ch.kind != NodeKind::Statement) continue;
        if (doc.key_text(ch) != seg.key) continue;
        if (!seg.pred_attr.empty()) {
            if (!block_has_attr(doc, ch, seg.pred_attr, seg.pred_value)) continue;
        }
        if (!seg.has_tokens.empty()) {
            bool all_found = true;
            for (const auto& tok : seg.has_tokens) {
                if (!block_contains_token(doc, ch, tok)) {
                    all_found = false;
                    break;
                }
            }
            if (!all_found) continue;
        }
        matches.push_back(&ch);
    }
    if (matches.empty()) return nullptr;
    if (seg.ordinal.has_value()) {
        const int ord = *seg.ordinal;
        if (ord > 0) {
            const auto idx = static_cast<std::size_t>(ord - 1);
            return idx < matches.size() ? matches[idx] : nullptr;
        }
        const int idx = static_cast<int>(matches.size()) + ord;
        return (idx >= 0 && idx < static_cast<int>(matches.size()))
                   ? matches[static_cast<std::size_t>(idx)]
                   : nullptr;
    }
    // Default without ordinal: return last matching definition (EU4 last-wins),
    // except for predicates where first/unique match is expected (same if unique).
    return matches.back();
}

// Check if a Document contains a given root lookup key for a domain (used during
// Stage 2/3 target file discovery).
[[nodiscard]] inline bool document_contains_key(
    Document& doc,
    DomainKind domain,
    std::string_view lookup_key) noexcept {
    if (lookup_key.empty()) return false;
    if (domain == DomainKind::Events) {
        return find_event_by_id(doc, lookup_key) != nullptr;
    }
    // Level 1 check
    for (const auto& n : doc.roots) {
        if (!n.deleted && n.kind == NodeKind::Statement && doc.key_text(n) == lookup_key) {
            return true;
        }
    }
    // Level 2 auto-drill check for Missions and Decisions
    if (domain == DomainKind::Missions || domain == DomainKind::Decisions) {
        for (const auto& series : doc.roots) {
            if (series.deleted || series.kind != NodeKind::Statement || !series.is_block) continue;
            for (const auto& ch : series.children) {
                if (!ch.deleted && ch.kind == NodeKind::Statement && ch.is_block &&
                    doc.key_text(ch) == lookup_key) {
                    return true;
                }
            }
        }
    }
    return false;
}

struct ApplyLogEntry {
    bool is_warning = false;
    std::string message;
};

struct ApplyReport {
    std::size_t applied_ops = 0;
    std::size_t skipped_try_ops = 0;
    std::size_t warnings = 0;
    std::vector<ApplyLogEntry> logs;
};

class PatchApplier {
public:
    static bool apply_directive(
        Document& doc,
        DomainKind domain,
        const PatchDirective& dir,
        const std::string& patch_source,
        ApplyReport& report,
        bool allow_create_on_inject = false) {
        std::vector<Node*> ancestors;
        Node* target = nullptr;
        std::vector<Node>* parent_list = &doc.roots;
        std::string leaf_key;

        if (!resolve_root_path(doc, domain, dir.selector, target, parent_list, ancestors, leaf_key)) {
            return handle_missing(
                doc, domain, dir, parent_list, ancestors, leaf_key, patch_source, report, allow_create_on_inject);
        }
        return apply_to_target(doc, domain, dir, *target, ancestors, patch_source, report);
    }

private:
    static void mark_ancestors_dirty(const std::vector<Node*>& ancestors) noexcept {
        for (Node* a : ancestors) {
            if (a != nullptr) a->dirty = true;
        }
    }

    static bool resolve_nested_path(
        Document& doc,
        Node& start_block,
        const std::vector<std::string>& parts,
        std::size_t start_idx,
        Node*& out_target,
        std::vector<Node>*& out_parent_list,
        std::vector<Node*>& ancestors,
        std::string& out_leaf_key) {
        Node* cur = &start_block;
        for (std::size_t i = start_idx; i < parts.size(); ++i) {
            if (!cur->is_block) {
                out_target = nullptr;
                out_parent_list = nullptr;
                return false;
            }
            const SelectorSegment seg = parse_selector_segment(parts[i]);
            Node* next = find_child_matching(doc, cur->children, seg);
            if (next == nullptr) {
                if (i + 1 == parts.size() && seg.pred_attr.empty() && seg.has_tokens.empty() && !seg.ordinal.has_value()) {
                    ancestors.push_back(cur);
                    out_parent_list = &cur->children;
                    out_leaf_key = seg.key;
                } else {
                    out_parent_list = nullptr;
                }
                out_target = nullptr;
                return false;
            }
            if (i + 1 < parts.size()) {
                ancestors.push_back(cur);
                cur = next;
            } else {
                ancestors.push_back(cur);
                out_parent_list = &cur->children;
                out_leaf_key = seg.key;
                out_target = next;
                return true;
            }
        }
        out_target = cur;
        return true;
    }

    static bool resolve_root_path(
        Document& doc,
        DomainKind domain,
        std::string_view selector,
        Node*& out_target,
        std::vector<Node>*& out_parent_list,
        std::vector<Node*>& ancestors,
        std::string& out_leaf_key) {
        const auto parts = split_selector_raw(selector);
        if (parts.empty()) return false;

        // Events: match <ns>.<num> event ID first!
        if (domain == DomainKind::Events) {
            std::string event_id;
            std::size_t next_idx = 1;
            const SelectorSegment seg0 = parse_selector_segment(parts[0]);
            if (parts.size() >= 2) {
                const SelectorSegment seg1 = parse_selector_segment(parts[1]);
                bool digits = !seg1.key.empty();
                for (char c : seg1.key) {
                    if (!std::isdigit(static_cast<unsigned char>(c))) {
                        digits = false;
                        break;
                    }
                }
                if (digits) {
                    event_id = seg0.key + "." + seg1.key;
                    next_idx = 2;
                }
            }
            if (event_id.empty()) {
                event_id = seg0.key;
            }
            Node* ev = find_event_by_id(doc, event_id);
            if (ev == nullptr) {
                out_target = nullptr;
                out_parent_list = (next_idx == parts.size()) ? &doc.roots : nullptr;
                out_leaf_key = event_id;
                return false;
            }
            if (next_idx >= parts.size()) {
                out_target = ev;
                out_parent_list = &doc.roots;
                out_leaf_key = event_id;
                return true;
            }
            return resolve_nested_path(doc, *ev, parts, next_idx, out_target, out_parent_list, ancestors, out_leaf_key);
        }

        // Standard level-1 match
        const SelectorSegment seg0 = parse_selector_segment(parts[0]);
        Node* first = find_child_matching(doc, doc.roots, seg0);
        if (first != nullptr) {
            if (parts.size() == 1) {
                out_target = first;
                out_parent_list = &doc.roots;
                out_leaf_key = seg0.key;
                return true;
            }
            return resolve_nested_path(doc, *first, parts, 1, out_target, out_parent_list, ancestors, out_leaf_key);
        }

        // Missions / Decisions: auto-drill into level-2 blocks!
        if (domain == DomainKind::Missions || domain == DomainKind::Decisions) {
            for (auto it = doc.roots.rbegin(); it != doc.roots.rend(); ++it) {
                if (it->deleted || it->kind != NodeKind::Statement || !it->is_block) continue;
                Node* child = find_child_matching(doc, it->children, seg0);
                if (child != nullptr) {
                    ancestors.push_back(&(*it));
                    if (parts.size() == 1) {
                        out_target = child;
                        out_parent_list = &it->children;
                        out_leaf_key = seg0.key;
                        return true;
                    }
                    return resolve_nested_path(doc, *child, parts, 1, out_target, out_parent_list, ancestors, out_leaf_key);
                }
            }
        }

        out_target = nullptr;
        out_parent_list = (parts.size() == 1 && seg0.pred_attr.empty() && seg0.has_tokens.empty() && !seg0.ordinal.has_value())
                              ? &doc.roots
                              : nullptr;
        out_leaf_key = seg0.key;
        return false;
    }

    static bool handle_missing(
        Document& doc,
        DomainKind domain,
        const PatchDirective& dir,
        std::vector<Node>* parent_list,
        const std::vector<Node*>& ancestors,
        const std::string& leaf_key,
        const std::string& patch_source,
        ApplyReport& report,
        bool allow_create_on_inject = false) {
        const bool can_create =
            (dir.op == PatchOpKind::ReplaceOrCreate) ||
            (allow_create_on_inject && ancestors.empty() &&
             (dir.op == PatchOpKind::Inject || dir.op == PatchOpKind::TryInject));
        if (can_create && parent_list != nullptr && !leaf_key.empty()) {
            std::string stmt;
            if (domain == DomainKind::Events && ancestors.empty()) {
                stmt = "country_event = " + dir.raw_value;
            } else {
                stmt = leaf_key + " = " + dir.raw_value;
            }
            auto created = doc.parse_fragment(std::move(stmt));
            for (auto& n : created) {
                parent_list->push_back(std::move(n));
            }
            mark_ancestors_dirty(ancestors);
            ++report.applied_ops;
            return true;
        }

        if (is_try_op(dir.op)) {
            ++report.skipped_try_ops;
            return false;
        }

        ++report.warnings;
        report.logs.push_back(ApplyLogEntry{
            true,
            patch_source + ":" + std::to_string(dir.line) +
                ": target '" + dir.selector + "' not found; skipped",
        });
        return false;
    }

    static bool apply_nested_directive(
        Document& doc,
        Node& scope_block,
        const PatchDirective& dir,
        std::vector<Node*>& ancestors,
        const std::string& patch_source,
        ApplyReport& report) {
        const auto parts = split_selector_raw(dir.selector);
        if (parts.empty()) return false;

        Node* target = nullptr;
        std::vector<Node>* parent_list = nullptr;
        std::string leaf_key;
        const std::size_t saved_depth = ancestors.size();

        if (!resolve_nested_path(doc, scope_block, parts, 0, target, parent_list, ancestors, leaf_key)) {
            const bool ok = handle_missing(
                doc, DomainKind::Common, dir, parent_list, ancestors, leaf_key, patch_source, report);
            ancestors.resize(saved_depth);
            return ok;
        }

        const bool ok = apply_to_target(doc, DomainKind::Common, dir, *target, ancestors, patch_source, report);
        ancestors.resize(saved_depth);
        return ok;
    }

    static bool apply_to_target(
        Document& doc,
        DomainKind /*domain*/,
        const PatchDirective& dir,
        Node& target,
        std::vector<Node*>& ancestors,
        const std::string& patch_source,
        ApplyReport& report) {
        switch (dir.op) {
            case PatchOpKind::Replace:
            case PatchOpKind::TryReplace:
            case PatchOpKind::ReplaceOrCreate: {
                doc.replace_node_value_parsed(target, dir.raw_value);
                mark_ancestors_dirty(ancestors);
                ++report.applied_ops;
                return true;
            }
            case PatchOpKind::Remove:
            case PatchOpKind::TryRemove: {
                target.deleted = true;
                target.dirty = true;
                mark_ancestors_dirty(ancestors);
                ++report.applied_ops;
                return true;
            }
            case PatchOpKind::Inject:
            case PatchOpKind::TryInject: {
                if (!target.is_block) {
                    ++report.warnings;
                    report.logs.push_back(ApplyLogEntry{
                        true,
                        patch_source + ":" + std::to_string(dir.line) +
                            ": INJECT target '" + dir.selector + "' is not a block",
                    });
                    return false;
                }
                auto frag = doc.parse_fragment(dir.inner_body);
                for (auto& n : frag) {
                    target.children.push_back(std::move(n));
                }
                target.dirty = true;
                mark_ancestors_dirty(ancestors);
                ++report.applied_ops;
                return true;
            }
            case PatchOpKind::Prepend:
            case PatchOpKind::TryPrepend: {
                if (!target.is_block) {
                    ++report.warnings;
                    report.logs.push_back(ApplyLogEntry{
                        true,
                        patch_source + ":" + std::to_string(dir.line) +
                            ": PREPEND target '" + dir.selector + "' is not a block",
                    });
                    return false;
                }
                auto frag = doc.parse_fragment(dir.inner_body);
                target.children.insert(
                    target.children.begin(),
                    std::make_move_iterator(frag.begin()),
                    std::make_move_iterator(frag.end()));
                target.dirty = true;
                mark_ancestors_dirty(ancestors);
                ++report.applied_ops;
                return true;
            }
            case PatchOpKind::RemoveValue:
            case PatchOpKind::TryRemoveValue: {
                if (!target.is_block) {
                    ++report.warnings;
                    report.logs.push_back(ApplyLogEntry{
                        true,
                        patch_source + ":" + std::to_string(dir.line) +
                            ": REMOVE_VALUE target '" + dir.selector + "' is not a block",
                    });
                    return false;
                }
                std::size_t removed = 0;
                for (auto& ch : target.children) {
                    if (ch.deleted || ch.kind != NodeKind::BareValue || ch.is_block) continue;
                    const std::string_view v = doc.val_text(ch);
                    for (const auto& needle : dir.remove_values) {
                        if (v == needle) {
                            ch.deleted = true;
                            ch.dirty = true;
                            ++removed;
                            break;
                        }
                    }
                }
                if (removed > 0) {
                    target.dirty = true;
                    mark_ancestors_dirty(ancestors);
                    ++report.applied_ops;
                    return true;
                }
                if (is_try_op(dir.op)) {
                    ++report.skipped_try_ops;
                } else {
                    ++report.warnings;
                    report.logs.push_back(ApplyLogEntry{
                        true,
                        patch_source + ":" + std::to_string(dir.line) +
                            ": REMOVE_VALUE found none of the specified values in '" + dir.selector + "'",
                    });
                }
                return false;
            }
            case PatchOpKind::Patch:
            case PatchOpKind::TryPatch: {
                if (!target.is_block) {
                    ++report.warnings;
                    report.logs.push_back(ApplyLogEntry{
                        true,
                        patch_source + ":" + std::to_string(dir.line) +
                            ": PATCH target '" + dir.selector + "' is not a block",
                    });
                    return false;
                }
                bool any_ok = false;
                for (const auto& child_dir : dir.children) {
                    if (apply_nested_directive(doc, target, child_dir, ancestors, patch_source, report)) {
                        any_ok = true;
                    }
                }
                return any_ok;
            }
        }
        return false;
    }
};

}  // namespace edg_patcher

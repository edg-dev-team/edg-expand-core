#pragma once

// Pure C++20 declarative DSL parser for `edg_macro_actions/*.txt`.
// Zero Anvil or Windows dependencies so standalone unit tests can include this directly.

#include "core/text_utils.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace edg_macro {

enum class MacroScopeKind : std::uint8_t {
    Owned = 0,
    OwnedAndSubjects = 1,
    AllLand = 2,
};

enum class MacroColumnKind : std::uint8_t {
    Province = 0,
    Area,
    TradeGood,
    BaseTax,
    BaseProduction,
    BaseManpower,
    Development,
    Autonomy,
    Devastation,
    Core,
    Religion,
    Culture,
    Owner,
    ProvinceVar,
};

struct MacroColumnSpec {
    MacroColumnKind kind = MacroColumnKind::Province;
    std::string key;        // For ProvinceVar: variable name
    std::string label_key;  // Optional custom header loc key
    std::string label;      // Optional fallback header text
    std::string icon;       // Optional GFX sprite override for column header
};

struct MacroHeaderStat {
    std::string id;
    std::string label_key;
    std::string label_fallback;
    std::string source;  // e.g. gov_power:mech/power | var:name | adm_power | dip_power | mil_power | treasury | manpower
    std::string icon;    // Optional GFX sprite (e.g. GFX_icon_font_gold)
    std::int32_t max_value = 0;       // > 0 renders a progress bar (whole units)
    std::uint32_t color = 0xD8B669u;  // 0x00RRGGBB
};

struct MacroTierDef {
    std::string id;
    std::string label_key;
    std::string label;
    bool is_default = false;
};

struct MacroToolbarAction {
    std::string id;
    std::string custom_button;
    std::string label_key;
    std::string label;
    std::string icon;  // Optional GFX sprite
    std::uint32_t color = 0x8F7648u;
};

struct MacroQuickFilter {
    std::string id;
    std::string label_key;
    std::string label;
    std::string icon;          // Optional GFX sprite shown next to checkbox
    std::string trigger_text;  // Raw Clausewitz trigger body
    bool default_on = false;
};

struct MacroRowAction {
    std::string id;
    std::string group;            // Actions sharing a group sit side-by-side (e.g. "tax": [+T][-T])
    std::string label_key;
    std::string label;
    std::string short_label_key;
    std::string short_label;
    std::string icon;             // Optional GFX sprite for icon-only row button (e.g. GFX_development_button_tax)
    std::uint32_t color = 0x4BA86Au;
    bool allow_map_paint = true;
    bool allow_batch = true;

    std::string custom_button;                      // Single-button binding (when not tiered)
    std::map<std::string, std::string> tier_buttons;  // tier_id -> headless custom_button name
    std::string fallback_button;                    // Fallback when tier_button is not loaded in CCustomGuiDatabase

    // Optional auto-switch pre-action for unmodified main-mod stateful toggles (e.g. EDG_BOH_province_control_button)
    std::string pre_action_button;
    std::string pre_action_flag;
    bool pre_action_want_set = true;

    std::string resolve_button_name(std::string_view tier_id) const {
        if (!tier_id.empty()) {
            if (const auto it = tier_buttons.find(std::string(tier_id)); it != tier_buttons.end() && !it->second.empty()) {
                return it->second;
            }
        }
        if (!custom_button.empty()) return custom_button;
        return fallback_button;
    }
};

struct MacroPageDef {
    std::string id;
    std::string title_key;
    std::string title_fallback;
    std::int32_t priority = 0;

    std::string country_potential;   // Raw Clausewitz trigger body (country scope)
    MacroScopeKind scope = MacroScopeKind::Owned;
    std::string parent_window;       // Optional CCustomWindow name whose potential must also hold
    std::string province_potential;  // Optional extra raw Clausewitz trigger body (province scope, ROOT=player)

    std::vector<MacroHeaderStat> header_stats;
    std::vector<MacroTierDef> tiers;
    std::vector<MacroToolbarAction> toolbar_actions;
    std::vector<MacroQuickFilter> quick_filters;
    std::vector<MacroColumnSpec> columns;
    MacroColumnKind default_sort_column = MacroColumnKind::Development;
    bool default_sort_descending = true;
    std::vector<MacroRowAction> row_actions;
};

namespace detail {

struct Token {
    enum class Kind { Ident, String, LBrace, RBrace, Equals } kind = Kind::Ident;
    std::string text;
    std::size_t line = 1;
    std::size_t start_offset = 0;
    std::size_t end_offset = 0;
};

inline std::vector<Token> tokenize_dsl(std::string_view input) {
    std::vector<Token> out;
    std::size_t i = 0;
    std::size_t line = 1;
    // Strip UTF-8 BOM if present
    if (input.size() >= 3 &&
        static_cast<unsigned char>(input[0]) == 0xEFu &&
        static_cast<unsigned char>(input[1]) == 0xBBu &&
        static_cast<unsigned char>(input[2]) == 0xBFu) {
        i = 3;
    }

    while (i < input.size()) {
        const char c = input[i];
        if (c == '\n') {
            ++line;
            ++i;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r') {
            ++i;
            continue;
        }
        if (c == '#') {
            while (i < input.size() && input[i] != '\n') ++i;
            continue;
        }
        if (c == '{') {
            out.push_back(Token{Token::Kind::LBrace, "{", line, i, i + 1});
            ++i;
            continue;
        }
        if (c == '}') {
            out.push_back(Token{Token::Kind::RBrace, "}", line, i, i + 1});
            ++i;
            continue;
        }
        if (c == '=') {
            out.push_back(Token{Token::Kind::Equals, "=", line, i, i + 1});
            ++i;
            continue;
        }
        if (c == '"') {
            const std::size_t start = i;
            const std::size_t tok_line = line;
            ++i;
            std::string val;
            while (i < input.size() && input[i] != '"') {
                if (input[i] == '\\' && i + 1 < input.size()) {
                    const char nxt = input[i + 1];
                    if (nxt == 'n') val.push_back('\n');
                    else if (nxt == '"' || nxt == '\\') val.push_back(nxt);
                    else {
                        val.push_back('\\');
                        val.push_back(nxt);
                    }
                    i += 2;
                } else {
                    if (input[i] == '\n') ++line;
                    val.push_back(input[i]);
                    ++i;
                }
            }
            if (i < input.size() && input[i] == '"') ++i;
            out.push_back(Token{Token::Kind::String, std::move(val), tok_line, start, i});
            continue;
        }
        const std::size_t start = i;
        while (i < input.size()) {
            const char ch = input[i];
            if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' ||
                ch == '{' || ch == '}' || ch == '=' || ch == '#' || ch == '"') {
                break;
            }
            ++i;
        }
        out.push_back(Token{Token::Kind::Ident, std::string(input.substr(start, i - start)), line, start, i});
    }
    return out;
}

// Extracts raw text inside `{ ... }` when tokens[pos] is LBrace; advances pos past matching RBrace.
inline std::string extract_raw_block_body(std::string_view src, const std::vector<Token>& toks, std::size_t& pos) {
    if (pos >= toks.size() || toks[pos].kind != Token::Kind::LBrace) return {};
    const std::size_t body_start = toks[pos].end_offset;
    int depth = 1;
    ++pos;
    std::size_t body_end = body_start;
    while (pos < toks.size() && depth > 0) {
        if (toks[pos].kind == Token::Kind::LBrace) {
            ++depth;
        } else if (toks[pos].kind == Token::Kind::RBrace) {
            --depth;
            if (depth == 0) {
                body_end = toks[pos].start_offset;
                ++pos;
                break;
            }
        }
        ++pos;
    }
    return edg::core::trim_ascii_copy(src.substr(body_start, body_end > body_start ? body_end - body_start : 0));
}

inline void skip_value(const std::vector<Token>& toks, std::size_t& pos) {
    if (pos >= toks.size()) return;
    if (toks[pos].kind == Token::Kind::LBrace) {
        int depth = 1;
        ++pos;
        while (pos < toks.size() && depth > 0) {
            if (toks[pos].kind == Token::Kind::LBrace) ++depth;
            else if (toks[pos].kind == Token::Kind::RBrace) --depth;
            ++pos;
        }
    } else {
        ++pos;
    }
}

inline bool parse_rgb_block(const std::vector<Token>& toks, std::size_t& pos, std::uint32_t& out_rgb) {
    if (pos >= toks.size() || toks[pos].kind != Token::Kind::LBrace) {
        skip_value(toks, pos);
        return false;
    }
    ++pos;
    int comps[3] = {0, 0, 0};
    int count = 0;
    while (pos < toks.size() && toks[pos].kind != Token::Kind::RBrace) {
        if (count < 3) {
            try {
                comps[count] = std::clamp(std::stoi(toks[pos].text), 0, 255);
            } catch (...) {
                comps[count] = 0;
            }
            ++count;
        }
        ++pos;
    }
    if (pos < toks.size() && toks[pos].kind == Token::Kind::RBrace) ++pos;
    if (count < 3) return false;
    out_rgb = (static_cast<std::uint32_t>(comps[0]) << 16) |
              (static_cast<std::uint32_t>(comps[1]) << 8) |
              static_cast<std::uint32_t>(comps[2]);
    return true;
}

inline bool parse_column_token(std::string_view raw, MacroColumnSpec& out) {
    const std::string low = edg::core::ascii_lower(edg::core::trim_ascii_view(raw));
    if (low == "province" || low == "name") { out.kind = MacroColumnKind::Province; return true; }
    if (low == "area" || low == "state") { out.kind = MacroColumnKind::Area; return true; }
    if (low == "trade_good" || low == "trade_goods" || low == "goods") { out.kind = MacroColumnKind::TradeGood; return true; }
    if (low == "base_tax" || low == "tax") { out.kind = MacroColumnKind::BaseTax; return true; }
    if (low == "base_production" || low == "production" || low == "prod") { out.kind = MacroColumnKind::BaseProduction; return true; }
    if (low == "base_manpower" || low == "manpower" || low == "mp") { out.kind = MacroColumnKind::BaseManpower; return true; }
    if (low == "development" || low == "dev") { out.kind = MacroColumnKind::Development; return true; }
    if (low == "autonomy" || low == "local_autonomy") { out.kind = MacroColumnKind::Autonomy; return true; }
    if (low == "devastation") { out.kind = MacroColumnKind::Devastation; return true; }
    if (low == "core" || low == "is_core") { out.kind = MacroColumnKind::Core; return true; }
    if (low == "religion") { out.kind = MacroColumnKind::Religion; return true; }
    if (low == "culture") { out.kind = MacroColumnKind::Culture; return true; }
    if (low == "owner") { out.kind = MacroColumnKind::Owner; return true; }
    if (low.starts_with("var:")) {
        out.kind = MacroColumnKind::ProvinceVar;
        out.key = std::string(edg::core::trim_ascii_view(raw.substr(4)));
        return !out.key.empty();
    }
    return false;
}

inline MacroHeaderStat parse_header_stat(const std::vector<Token>& toks, std::size_t& pos) {
    MacroHeaderStat st;
    if (pos >= toks.size() || toks[pos].kind != Token::Kind::LBrace) {
        skip_value(toks, pos);
        return st;
    }
    ++pos;
    while (pos < toks.size() && toks[pos].kind != Token::Kind::RBrace) {
        const std::string key = edg::core::ascii_lower(toks[pos].text);
        ++pos;
        if (pos >= toks.size() || toks[pos].kind != detail::Token::Kind::Equals) continue;
        ++pos;
        if (pos >= toks.size()) break;
        if (key == "id") { st.id = toks[pos++].text; }
        else if (key == "label_key") { st.label_key = toks[pos++].text; }
        else if (key == "label" || key == "label_fallback") { st.label_fallback = toks[pos++].text; }
        else if (key == "source") { st.source = toks[pos++].text; }
        else if (key == "icon" || key == "sprite") { st.icon = toks[pos++].text; }
        else if (key == "max") {
            try { st.max_value = std::stoi(toks[pos].text); } catch (...) {}
            ++pos;
        } else if (key == "color") {
            (void)parse_rgb_block(toks, pos, st.color);
        } else {
            skip_value(toks, pos);
        }
    }
    if (pos < toks.size() && toks[pos].kind == Token::Kind::RBrace) ++pos;
    return st;
}

inline MacroTierDef parse_tier(const std::vector<Token>& toks, std::size_t& pos) {
    MacroTierDef t;
    if (pos >= toks.size() || toks[pos].kind != Token::Kind::LBrace) {
        skip_value(toks, pos);
        return t;
    }
    ++pos;
    while (pos < toks.size() && toks[pos].kind != Token::Kind::RBrace) {
        const std::string key = edg::core::ascii_lower(toks[pos].text);
        ++pos;
        if (pos >= toks.size() || toks[pos].kind != detail::Token::Kind::Equals) continue;
        ++pos;
        if (pos >= toks.size()) break;
        if (key == "id") { t.id = toks[pos++].text; }
        else if (key == "label_key") { t.label_key = toks[pos++].text; }
        else if (key == "label") { t.label = toks[pos++].text; }
        else if (key == "default") {
            if (const auto b = edg::core::parse_bool_literal(toks[pos].text)) t.is_default = *b;
            ++pos;
        } else {
            skip_value(toks, pos);
        }
    }
    if (pos < toks.size() && toks[pos].kind == Token::Kind::RBrace) ++pos;
    return t;
}

inline MacroToolbarAction parse_toolbar_action(const std::vector<Token>& toks, std::size_t& pos) {
    MacroToolbarAction a;
    if (pos >= toks.size() || toks[pos].kind != Token::Kind::LBrace) {
        skip_value(toks, pos);
        return a;
    }
    ++pos;
    while (pos < toks.size() && toks[pos].kind != Token::Kind::RBrace) {
        const std::string key = edg::core::ascii_lower(toks[pos].text);
        ++pos;
        if (pos >= toks.size() || toks[pos].kind != detail::Token::Kind::Equals) continue;
        ++pos;
        if (pos >= toks.size()) break;
        if (key == "id") { a.id = toks[pos++].text; }
        else if (key == "custom_button" || key == "button") { a.custom_button = toks[pos++].text; }
        else if (key == "label_key") { a.label_key = toks[pos++].text; }
        else if (key == "label") { a.label = toks[pos++].text; }
        else if (key == "icon" || key == "sprite") { a.icon = toks[pos++].text; }
        else if (key == "color") { (void)parse_rgb_block(toks, pos, a.color); }
        else { skip_value(toks, pos); }
    }
    if (pos < toks.size() && toks[pos].kind == Token::Kind::RBrace) ++pos;
    return a;
}

inline MacroQuickFilter parse_quick_filter(std::string_view src, const std::vector<Token>& toks, std::size_t& pos) {
    MacroQuickFilter f;
    if (pos >= toks.size() || toks[pos].kind != Token::Kind::LBrace) {
        skip_value(toks, pos);
        return f;
    }
    ++pos;
    while (pos < toks.size() && toks[pos].kind != Token::Kind::RBrace) {
        const std::string key = edg::core::ascii_lower(toks[pos].text);
        ++pos;
        if (pos >= toks.size() || toks[pos].kind != detail::Token::Kind::Equals) continue;
        ++pos;
        if (pos >= toks.size()) break;
        if (key == "id") { f.id = toks[pos++].text; }
        else if (key == "label_key") { f.label_key = toks[pos++].text; }
        else if (key == "label") { f.label = toks[pos++].text; }
        else if (key == "icon" || key == "sprite") { f.icon = toks[pos++].text; }
        else if (key == "trigger") { f.trigger_text = extract_raw_block_body(src, toks, pos); }
        else if (key == "default") {
            if (const auto b = edg::core::parse_bool_literal(toks[pos].text)) f.default_on = *b;
            ++pos;
        } else {
            skip_value(toks, pos);
        }
    }
    if (pos < toks.size() && toks[pos].kind == Token::Kind::RBrace) ++pos;
    return f;
}

inline MacroRowAction parse_row_action(const std::vector<Token>& toks, std::size_t& pos) {
    MacroRowAction a;
    if (pos >= toks.size() || toks[pos].kind != Token::Kind::LBrace) {
        skip_value(toks, pos);
        return a;
    }
    ++pos;
    while (pos < toks.size() && toks[pos].kind != Token::Kind::RBrace) {
        const std::string key = edg::core::ascii_lower(toks[pos].text);
        ++pos;
        if (pos >= toks.size() || toks[pos].kind != detail::Token::Kind::Equals) continue;
        ++pos;
        if (pos >= toks.size()) break;
        if (key == "id") { a.id = toks[pos++].text; }
        else if (key == "group") { a.group = toks[pos++].text; }
        else if (key == "label_key") { a.label_key = toks[pos++].text; }
        else if (key == "label") { a.label = toks[pos++].text; }
        else if (key == "short_label_key") { a.short_label_key = toks[pos++].text; }
        else if (key == "short_label") { a.short_label = toks[pos++].text; }
        else if (key == "icon" || key == "sprite") { a.icon = toks[pos++].text; }
        else if (key == "custom_button" || key == "button") { a.custom_button = toks[pos++].text; }
        else if (key == "fallback_button") { a.fallback_button = toks[pos++].text; }
        else if (key == "pre_action_button") { a.pre_action_button = toks[pos++].text; }
        else if (key == "pre_action_flag") { a.pre_action_flag = toks[pos++].text; }
        else if (key == "pre_action_want_set") {
            if (const auto b = edg::core::parse_bool_literal(toks[pos].text)) a.pre_action_want_set = *b;
            ++pos;
        } else if (key == "allow_map_paint") {
            if (const auto b = edg::core::parse_bool_literal(toks[pos].text)) a.allow_map_paint = *b;
            ++pos;
        } else if (key == "allow_batch") {
            if (const auto b = edg::core::parse_bool_literal(toks[pos].text)) a.allow_batch = *b;
            ++pos;
        } else if (key == "color" || key == "map_color") {
            (void)parse_rgb_block(toks, pos, a.color);
        } else if (key == "tier_buttons" && toks[pos].kind == Token::Kind::LBrace) {
            ++pos;
            while (pos < toks.size() && toks[pos].kind != Token::Kind::RBrace) {
                const std::string tid = toks[pos++].text;
                if (pos < toks.size() && toks[pos].kind == Token::Kind::Equals) {
                    ++pos;
                    if (pos < toks.size()) {
                        a.tier_buttons[tid] = toks[pos++].text;
                    }
                }
            }
            if (pos < toks.size() && toks[pos].kind == Token::Kind::RBrace) ++pos;
        } else {
            skip_value(toks, pos);
        }
    }
    if (pos < toks.size() && toks[pos].kind == Token::Kind::RBrace) ++pos;
    return a;
}

inline MacroPageDef parse_page_block(std::string_view src, const std::vector<Token>& toks, std::size_t& pos,
                                     std::string_view source_name, std::vector<std::string>& warnings) {
    MacroPageDef p;
    if (pos >= toks.size() || toks[pos].kind != Token::Kind::LBrace) {
        skip_value(toks, pos);
        return p;
    }
    ++pos;
    while (pos < toks.size() && toks[pos].kind != Token::Kind::RBrace) {
        const std::string key = edg::core::ascii_lower(toks[pos].text);
        const std::size_t kline = toks[pos].line;
        ++pos;
        if (pos >= toks.size() || toks[pos].kind != detail::Token::Kind::Equals) continue;
        ++pos;
        if (pos >= toks.size()) break;

        if (key == "id") { p.id = toks[pos++].text; }
        else if (key == "title_key") { p.title_key = toks[pos++].text; }
        else if (key == "title" || key == "title_fallback") { p.title_fallback = toks[pos++].text; }
        else if (key == "priority") {
            try { p.priority = std::stoi(toks[pos].text); } catch (...) {}
            ++pos;
        } else if (key == "country_potential") {
            p.country_potential = extract_raw_block_body(src, toks, pos);
        } else if (key == "province_potential") {
            p.province_potential = extract_raw_block_body(src, toks, pos);
        } else if (key == "parent_window") {
            p.parent_window = toks[pos++].text;
        } else if (key == "scope") {
            const std::string sc = edg::core::ascii_lower(toks[pos++].text);
            if (sc == "owned_and_subjects" || sc == "subjects") p.scope = MacroScopeKind::OwnedAndSubjects;
            else if (sc == "all" || sc == "all_land" || sc == "all_known") p.scope = MacroScopeKind::AllLand;
            else p.scope = MacroScopeKind::Owned;
        } else if (key == "header_stats" && toks[pos].kind == Token::Kind::LBrace) {
            ++pos;
            while (pos < toks.size() && toks[pos].kind != Token::Kind::RBrace) {
                if (toks[pos].kind == Token::Kind::LBrace) {
                    p.header_stats.push_back(parse_header_stat(toks, pos));
                } else {
                    ++pos;
                    if (pos < toks.size() && toks[pos].kind == Token::Kind::Equals) {
                        ++pos;
                        p.header_stats.push_back(parse_header_stat(toks, pos));
                    }
                }
            }
            if (pos < toks.size() && toks[pos].kind == Token::Kind::RBrace) ++pos;
        } else if (key == "tiers" && toks[pos].kind == Token::Kind::LBrace) {
            ++pos;
            while (pos < toks.size() && toks[pos].kind != Token::Kind::RBrace) {
                if (toks[pos].kind == Token::Kind::LBrace) {
                    p.tiers.push_back(parse_tier(toks, pos));
                } else {
                    ++pos;
                    if (pos < toks.size() && toks[pos].kind == Token::Kind::Equals) {
                        ++pos;
                        p.tiers.push_back(parse_tier(toks, pos));
                    }
                }
            }
            if (pos < toks.size() && toks[pos].kind == Token::Kind::RBrace) ++pos;
        } else if (key == "toolbar_actions" && toks[pos].kind == Token::Kind::LBrace) {
            ++pos;
            while (pos < toks.size() && toks[pos].kind != Token::Kind::RBrace) {
                if (toks[pos].kind == Token::Kind::LBrace) {
                    p.toolbar_actions.push_back(parse_toolbar_action(toks, pos));
                } else {
                    ++pos;
                    if (pos < toks.size() && toks[pos].kind == Token::Kind::Equals) {
                        ++pos;
                        p.toolbar_actions.push_back(parse_toolbar_action(toks, pos));
                    }
                }
            }
            if (pos < toks.size() && toks[pos].kind == Token::Kind::RBrace) ++pos;
        } else if (key == "quick_filters" && toks[pos].kind == Token::Kind::LBrace) {
            ++pos;
            while (pos < toks.size() && toks[pos].kind != Token::Kind::RBrace) {
                if (toks[pos].kind == Token::Kind::LBrace) {
                    p.quick_filters.push_back(parse_quick_filter(src, toks, pos));
                } else {
                    ++pos;
                    if (pos < toks.size() && toks[pos].kind == Token::Kind::Equals) {
                        ++pos;
                        p.quick_filters.push_back(parse_quick_filter(src, toks, pos));
                    }
                }
            }
            if (pos < toks.size() && toks[pos].kind == Token::Kind::RBrace) ++pos;
        } else if (key == "columns" && toks[pos].kind == Token::Kind::LBrace) {
            ++pos;
            while (pos < toks.size() && toks[pos].kind != Token::Kind::RBrace) {
                // Supports both plain column tokens (`base_tax`) and block syntax
                // (`column = { kind = base_tax icon = "GFX_..." label = "..." }`).
                if (pos + 2 < toks.size() && toks[pos + 1].kind == Token::Kind::Equals &&
                    toks[pos + 2].kind == Token::Kind::LBrace) {
                    const std::size_t cline = toks[pos].line;
                    pos += 3;
                    MacroColumnSpec col;
                    bool kind_ok = false;
                    while (pos < toks.size() && toks[pos].kind != Token::Kind::RBrace) {
                        const std::string ck = edg::core::ascii_lower(toks[pos++].text);
                        if (pos >= toks.size() || toks[pos].kind != Token::Kind::Equals) continue;
                        ++pos;
                        if (pos >= toks.size()) break;
                        if (ck == "kind" || ck == "id" || ck == "type") {
                            kind_ok = parse_column_token(toks[pos++].text, col);
                        } else if (ck == "label_key") {
                            col.label_key = toks[pos++].text;
                        } else if (ck == "label") {
                            col.label = toks[pos++].text;
                        } else if (ck == "icon" || ck == "sprite") {
                            col.icon = toks[pos++].text;
                        } else {
                            skip_value(toks, pos);
                        }
                    }
                    if (pos < toks.size() && toks[pos].kind == Token::Kind::RBrace) ++pos;
                    if (kind_ok) {
                        p.columns.push_back(std::move(col));
                    } else {
                        warnings.push_back(std::string(source_name) + ":" + std::to_string(cline) +
                                           ": invalid column block in columns");
                    }
                } else {
                    MacroColumnSpec col;
                    if (parse_column_token(toks[pos].text, col)) {
                        p.columns.push_back(std::move(col));
                    } else {
                        warnings.push_back(std::string(source_name) + ":" + std::to_string(toks[pos].line) +
                                           ": unknown column '" + toks[pos].text + "'");
                    }
                    ++pos;
                }
            }
            if (pos < toks.size() && toks[pos].kind == Token::Kind::RBrace) ++pos;
        } else if (key == "default_sort" && toks[pos].kind == Token::Kind::LBrace) {
            ++pos;
            while (pos < toks.size() && toks[pos].kind != Token::Kind::RBrace) {
                const std::string sk = edg::core::ascii_lower(toks[pos++].text);
                if (pos < toks.size() && toks[pos].kind == Token::Kind::Equals) {
                    ++pos;
                    if (pos < toks.size()) {
                        if (sk == "column") {
                            MacroColumnSpec tmp;
                            if (parse_column_token(toks[pos].text, tmp)) p.default_sort_column = tmp.kind;
                        } else if (sk == "descending") {
                            if (const auto b = edg::core::parse_bool_literal(toks[pos].text)) p.default_sort_descending = *b;
                        }
                        ++pos;
                    }
                }
            }
            if (pos < toks.size() && toks[pos].kind == Token::Kind::RBrace) ++pos;
        } else if (key == "row_actions" && toks[pos].kind == Token::Kind::LBrace) {
            ++pos;
            while (pos < toks.size() && toks[pos].kind != Token::Kind::RBrace) {
                if (toks[pos].kind == Token::Kind::LBrace) {
                    p.row_actions.push_back(parse_row_action(toks, pos));
                } else {
                    ++pos;
                    if (pos < toks.size() && toks[pos].kind == Token::Kind::Equals) {
                        ++pos;
                        p.row_actions.push_back(parse_row_action(toks, pos));
                    }
                }
            }
            if (pos < toks.size() && toks[pos].kind == Token::Kind::RBrace) ++pos;
        } else {
            warnings.push_back(std::string(source_name) + ":" + std::to_string(kline) +
                               ": unknown key '" + key + "' in edg_macro_page");
            skip_value(toks, pos);
        }
    }
    if (pos < toks.size() && toks[pos].kind == Token::Kind::RBrace) ++pos;
    return p;
}

}  // namespace detail

// Parses a single `edg_macro_actions/*.txt` file and merges pages by `id` into `pages`.
inline void parse_macro_config(std::string_view text, std::string_view source_name,
                               std::vector<MacroPageDef>& pages,
                               std::vector<std::string>& warnings) {
    const auto toks = detail::tokenize_dsl(text);
    std::size_t pos = 0;
    while (pos < toks.size()) {
        const std::string key = edg::core::ascii_lower(toks[pos].text);
        const std::size_t line = toks[pos].line;
        ++pos;
        if (pos >= toks.size() || toks[pos].kind != detail::Token::Kind::Equals) continue;
        ++pos;
        if (pos >= toks.size()) break;

        if (key == "edg_macro_page" || key == "macro_page") {
            MacroPageDef page = detail::parse_page_block(text, toks, pos, source_name, warnings);
            if (page.id.empty()) {
                warnings.push_back(std::string(source_name) + ":" + std::to_string(line) +
                                   ": edg_macro_page missing 'id', skipped");
                continue;
            }
            if (page.columns.empty()) {
                page.columns = {
                    {MacroColumnKind::Province, {}, {}, {}},
                    {MacroColumnKind::Area, {}, {}, {}},
                    {MacroColumnKind::BaseTax, {}, {}, {}},
                    {MacroColumnKind::BaseProduction, {}, {}, {}},
                    {MacroColumnKind::BaseManpower, {}, {}, {}},
                    {MacroColumnKind::Development, {}, {}, {}},
                };
            }
            if (page.row_actions.empty()) {
                warnings.push_back(std::string(source_name) + ":" + std::to_string(line) +
                                   ": edg_macro_page '" + page.id + "' has no row_actions");
            }
            auto it = std::find_if(pages.begin(), pages.end(), [&](const MacroPageDef& x) {
                return x.id == page.id;
            });
            if (it != pages.end()) {
                *it = std::move(page);
            } else {
                pages.push_back(std::move(page));
            }
        } else {
            detail::skip_value(toks, pos);
        }
    }
}

inline void sort_macro_pages(std::vector<MacroPageDef>& pages) {
    std::stable_sort(pages.begin(), pages.end(), [](const MacroPageDef& a, const MacroPageDef& b) {
        if (a.priority != b.priority) return a.priority > b.priority;
        return a.id < b.id;
    });
}

}  // namespace edg_macro

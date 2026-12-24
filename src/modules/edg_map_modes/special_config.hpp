#pragma once

#include "common.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace edg_map {

enum class SpecialEntryKind : std::uint8_t {
    Building = 0,
    Modifier = 1,
    Trigger = 2,
};

struct SpecialEntryConfig {
    std::string id;
    SpecialEntryKind kind = SpecialEntryKind::Modifier;
    std::string key;
    std::string trigger_text;
    std::string label;
    std::string label_key;
    std::uint32_t color = rgb(235, 205, 40);
    std::string source;
    int line = 0;
};

struct SpecialEntryState {
    SpecialEntryConfig config;
    bool enabled = true;
    std::uint32_t owned_count = 0;
    std::uint32_t world_count = 0;
    std::string resolved_label;
};

inline bool looks_like_loc_key(std::string_view text) noexcept {
    if (text.empty() || text.size() > 256) return false;
    for (const char c : text) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' || c == ':';
        if (!ok) return false;
    }
    return true;
}

inline const std::string& entry_display_label(const SpecialEntryState& entry) noexcept {
    if (!entry.resolved_label.empty()) return entry.resolved_label;
    if (!entry.config.label.empty()) return entry.config.label;
    if (!entry.config.label_key.empty()) return entry.config.label_key;
    return entry.config.id;
}

inline std::vector<SpecialEntryConfig> default_special_entries() {
    std::vector<SpecialEntryConfig> out;
    out.push_back({
        "EDG_road_network",
        SpecialEntryKind::Building,
        "EDG_road_network",
        "has_building = EDG_road_network",
        "Road Network",
        "building_EDG_road_network",
        rgb(235, 205, 40),
        "builtin",
        1,
    });
    out.push_back({
        "EDG_FOI_ADU_path_of_gold_province_modifier",
        SpecialEntryKind::Modifier,
        "EDG_FOI_ADU_path_of_gold_province_modifier",
        "has_province_modifier = EDG_FOI_ADU_path_of_gold_province_modifier",
        "Path of Gold (Province)",
        "EDG_FOI_ADU_path_of_gold_province_modifier",
        rgb(235, 205, 40),
        "builtin",
        2,
    });
    out.push_back({
        "EDG_FOI_ADU_path_of_gold_trade_goods_modifier",
        SpecialEntryKind::Modifier,
        "EDG_FOI_ADU_path_of_gold_trade_goods_modifier",
        "has_province_modifier = EDG_FOI_ADU_path_of_gold_trade_goods_modifier",
        "Path of Gold (Trade Goods)",
        "EDG_FOI_ADU_path_of_gold_trade_goods_modifier",
        rgb(235, 130, 30),
        "builtin",
        3,
    });
    return out;
}

inline bool is_entry_visible_in_panel(const SpecialEntryState& entry, bool owned_only_list) noexcept {
    return !owned_only_list || entry.owned_count > 0;
}

inline bool is_entry_active_on_map(const SpecialEntryState& entry, bool owned_only_list) noexcept {
    return entry.enabled && is_entry_visible_in_panel(entry, owned_only_list);
}

inline std::uint32_t pick_special_color(const std::vector<SpecialEntryState>& entries,
                                        const std::vector<std::uint16_t>& matched_indices,
                                        bool owned_only_list, bool province_is_owned_by_player,
                                        bool highlight_owned_only, bool unrelated_grey) noexcept {
    if (highlight_owned_only && !province_is_owned_by_player) {
        return unrelated_grey ? kUnrelatedGrey : kNoColor;
    }
    for (const std::uint16_t idx : matched_indices) {
        if (idx < entries.size() && is_entry_active_on_map(entries[idx], owned_only_list)) {
            return entries[idx].config.color;
        }
    }
    return unrelated_grey ? kUnrelatedGrey : kNoColor;
}

inline std::vector<std::uint16_t> active_special_matches(const std::vector<SpecialEntryState>& entries,
                                                         const std::vector<std::uint16_t>& matched_indices,
                                                         bool owned_only_list, bool province_is_owned_by_player,
                                                         bool highlight_owned_only) {
    std::vector<std::uint16_t> out;
    if (highlight_owned_only && !province_is_owned_by_player) return out;
    for (const std::uint16_t idx : matched_indices) {
        if (idx < entries.size() && is_entry_active_on_map(entries[idx], owned_only_list)) {
            out.push_back(idx);
        }
    }
    return out;
}

// --- Clausewitz-like external config parser ---------------------------------

namespace detail {

struct CfgToken {
    enum Kind { Word, String, Open, Close, Equals, End } kind = End;
    std::string text;
    int line = 1;
};

class CfgLexer {
public:
    explicit CfgLexer(std::string_view text) : text_(text) {
        if (text_.starts_with("\xEF\xBB\xBF")) at_ = 3;
    }

    CfgToken next() {
        skip();
        CfgToken t;
        t.line = line_;
        if (at_ >= text_.size()) return t;
        const char c = text_[at_];
        if (c == '{') {
            ++at_;
            ++depth_;
            t.kind = CfgToken::Open;
        } else if (c == '}') {
            ++at_;
            if (depth_ > 0) --depth_;
            t.kind = CfgToken::Close;
        } else if (c == '=') {
            ++at_;
            t.kind = CfgToken::Equals;
        } else if (c == '"') {
            const std::size_t end = text_.find_first_of("\"\n", at_ + 1);
            if (end == std::string_view::npos || text_[end] != '"') {
                at_ = end == std::string_view::npos ? text_.size() : end;
                t.kind = CfgToken::End;
                return t;
            }
            t.kind = CfgToken::String;
            t.text = std::string(text_.substr(at_ + 1, end - at_ - 1));
            at_ = end + 1;
        } else {
            const std::size_t start = at_;
            while (at_ < text_.size() && !std::isspace(static_cast<unsigned char>(text_[at_])) &&
                   std::string_view("{}=\"#").find(text_[at_]) == std::string_view::npos) {
                ++at_;
            }
            t.kind = CfgToken::Word;
            t.text = std::string(text_.substr(start, at_ - start));
        }
        return t;
    }

    bool read_block_raw(std::string& out) {
        const int outer = depth_ - 1;
        out.clear();
        while (at_ < text_.size()) {
            const char c = text_[at_];
            if (c == '#') {
                while (at_ < text_.size() && text_[at_] != '\n') ++at_;
                continue;
            }
            if (c == '"') {
                const std::size_t end = text_.find_first_of("\"\n", at_ + 1);
                if (end == std::string_view::npos || text_[end] != '"') return false;
                out.append(text_.substr(at_, end + 1 - at_));
                at_ = end + 1;
                continue;
            }
            ++at_;
            if (c == '\n') ++line_;
            if (c == '{') ++depth_;
            if (c == '}' && --depth_ == outer) return true;
            out.push_back(c);
        }
        return false;
    }

    void skip_to_depth(int target_depth) {
        while (depth_ > target_depth && at_ < text_.size()) {
            skip();
            if (at_ >= text_.size()) return;
            const char c = text_[at_++];
            if (c == '{') ++depth_;
            else if (c == '}') --depth_;
            else if (c == '"') {
                while (at_ < text_.size() && text_[at_] != '"' && text_[at_] != '\n') ++at_;
                if (at_ < text_.size() && text_[at_] == '"') ++at_;
            }
        }
    }

private:
    void skip() {
        while (at_ < text_.size()) {
            const char c = text_[at_];
            if (c == '\n') {
                ++line_;
                ++at_;
            } else if (std::isspace(static_cast<unsigned char>(c))) {
                ++at_;
            } else if (c == '#') {
                while (at_ < text_.size() && text_[at_] != '\n') ++at_;
            } else {
                break;
            }
        }
    }

    std::string_view text_;
    std::size_t at_ = 0;
    int line_ = 1;
    int depth_ = 0;
};

inline bool valid_script_key(std::string_view key) noexcept {
    if (key.empty() || key.size() > 128) return false;
    for (const char c : key) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
        if (!ok) return false;
    }
    return true;
}

inline bool valid_ascii_trigger(std::string_view text) noexcept {
    if (text.empty() || text.size() > 16384) return false;
    bool has_non_space = false;
    for (const char c : text) {
        if (c == '\t' || c == '\n' || c == '\r' || (c >= 0x20 && c <= 0x7E)) {
            if (!std::isspace(static_cast<unsigned char>(c))) has_non_space = true;
        } else {
            return false;
        }
    }
    return has_non_space;
}

}  // namespace detail

// Parses `entry = { ... }` blocks and appends/updates entries in `out`.
inline void parse_special_config(std::string_view raw, std::string_view source,
                                 std::vector<SpecialEntryConfig>& out,
                                 std::vector<std::string>& warnings) {
    detail::CfgLexer lex(raw);
    for (;;) {
        const detail::CfgToken head = lex.next();
        if (head.kind == detail::CfgToken::End) break;
        if (head.kind != detail::CfgToken::Word || head.text != "entry") {
            warnings.push_back(std::string(source) + ":" + std::to_string(head.line) +
                               ": expected 'entry = { ... }', got '" + head.text + "'");
            lex.skip_to_depth(0);
            continue;
        }
        if (lex.next().kind != detail::CfgToken::Equals || lex.next().kind != detail::CfgToken::Open) {
            warnings.push_back(std::string(source) + ":" + std::to_string(head.line) +
                               ": expected '= {' after entry");
            lex.skip_to_depth(0);
            continue;
        }

        SpecialEntryConfig cfg;
        cfg.source = std::string(source);
        cfg.line = head.line;
        bool has_type = false;
        bool has_color = false;
        bool has_label = false;
        bool has_label_key = false;
        bool ok = true;

        for (;;) {
            const detail::CfgToken k = lex.next();
            if (k.kind == detail::CfgToken::Close) break;
            if (k.kind != detail::CfgToken::Word) {
                warnings.push_back(std::string(source) + ":" + std::to_string(k.line) +
                                   ": expected key or '}' in entry");
                ok = false;
                lex.skip_to_depth(0);
                break;
            }
            if (lex.next().kind != detail::CfgToken::Equals) {
                warnings.push_back(std::string(source) + ":" + std::to_string(k.line) +
                                   ": expected '=' after " + k.text);
                ok = false;
                lex.skip_to_depth(0);
                break;
            }
            if (k.text == "id") {
                const detail::CfgToken v = lex.next();
                if (v.kind != detail::CfgToken::String && v.kind != detail::CfgToken::Word) {
                    ok = false;
                    warnings.push_back(std::string(source) + ":" + std::to_string(v.line) + ": id needs text");
                    lex.skip_to_depth(0);
                    break;
                }
                cfg.id = v.text;
            } else if (k.text == "type") {
                const detail::CfgToken v = lex.next();
                if (v.text == "building") {
                    cfg.kind = SpecialEntryKind::Building;
                    has_type = true;
                } else if (v.text == "modifier") {
                    cfg.kind = SpecialEntryKind::Modifier;
                    has_type = true;
                } else if (v.text == "trigger") {
                    cfg.kind = SpecialEntryKind::Trigger;
                    has_type = true;
                } else {
                    ok = false;
                    warnings.push_back(std::string(source) + ":" + std::to_string(v.line) +
                                       ": type must be building, modifier, or trigger");
                    lex.skip_to_depth(0);
                    break;
                }
            } else if (k.text == "key") {
                const detail::CfgToken v = lex.next();
                if (v.kind != detail::CfgToken::String && v.kind != detail::CfgToken::Word) {
                    ok = false;
                    warnings.push_back(std::string(source) + ":" + std::to_string(v.line) + ": key needs text");
                    lex.skip_to_depth(0);
                    break;
                }
                cfg.key = v.text;
            } else if (k.text == "label") {
                const detail::CfgToken v = lex.next();
                if (v.kind != detail::CfgToken::String && v.kind != detail::CfgToken::Word) {
                    ok = false;
                    warnings.push_back(std::string(source) + ":" + std::to_string(v.line) + ": label needs text");
                    lex.skip_to_depth(0);
                    break;
                }
                cfg.label = v.text;
                has_label = true;
            } else if (k.text == "label_key") {
                const detail::CfgToken v = lex.next();
                if (v.kind != detail::CfgToken::String && v.kind != detail::CfgToken::Word) {
                    ok = false;
                    warnings.push_back(std::string(source) + ":" + std::to_string(v.line) + ": label_key needs text");
                    lex.skip_to_depth(0);
                    break;
                }
                if (!looks_like_loc_key(v.text)) {
                    ok = false;
                    warnings.push_back(std::string(source) + ":" + std::to_string(v.line) +
                                       ": label_key must be a valid ASCII localisation key");
                    lex.skip_to_depth(0);
                    break;
                }
                cfg.label_key = v.text;
                has_label_key = true;
            } else if (k.text == "color") {
                if (lex.next().kind != detail::CfgToken::Open) {
                    ok = false;
                    warnings.push_back(std::string(source) + ":" + std::to_string(k.line) +
                                       ": color needs { r g b }");
                    lex.skip_to_depth(0);
                    break;
                }
                int comps[3] = {-1, -1, -1};
                for (int i = 0; i < 3; ++i) {
                    const detail::CfgToken ctok = lex.next();
                    if (ctok.kind == detail::CfgToken::Word && !ctok.text.empty() && ctok.text.size() <= 3 &&
                        std::all_of(ctok.text.begin(), ctok.text.end(),
                                    [](char ch) { return ch >= '0' && ch <= '9'; })) {
                        comps[i] = std::stoi(ctok.text);
                    }
                }
                const detail::CfgToken close = lex.next();
                if (close.kind != detail::CfgToken::Close || comps[0] < 0 || comps[0] > 255 || comps[1] < 0 ||
                    comps[1] > 255 || comps[2] < 0 || comps[2] > 255) {
                    ok = false;
                    warnings.push_back(std::string(source) + ":" + std::to_string(k.line) +
                                       ": color must be three integers 0..255");
                    lex.skip_to_depth(0);
                    break;
                }
                cfg.color = rgb(static_cast<std::uint8_t>(comps[0]), static_cast<std::uint8_t>(comps[1]),
                                static_cast<std::uint8_t>(comps[2]));
                has_color = true;
            } else if (k.text == "trigger") {
                if (lex.next().kind != detail::CfgToken::Open || !lex.read_block_raw(cfg.trigger_text)) {
                    ok = false;
                    warnings.push_back(std::string(source) + ":" + std::to_string(k.line) +
                                       ": trigger needs balanced { ... }");
                    lex.skip_to_depth(0);
                    break;
                }
            } else {
                warnings.push_back(std::string(source) + ":" + std::to_string(k.line) +
                                   ": unknown entry key '" + k.text + "'");
                ok = false;
                lex.skip_to_depth(0);
                break;
            }
        }

        if (!ok) continue;

        if (!has_type) {
            warnings.push_back(std::string(source) + ":" + std::to_string(cfg.line) + ": missing type");
            continue;
        }
        if (!has_color) {
            warnings.push_back(std::string(source) + ":" + std::to_string(cfg.line) + ": missing color");
            continue;
        }

        if (cfg.kind == SpecialEntryKind::Building) {
            if (!detail::valid_script_key(cfg.key)) {
                warnings.push_back(std::string(source) + ":" + std::to_string(cfg.line) + ": invalid building key");
                continue;
            }
            cfg.trigger_text = "has_building = " + cfg.key;
        } else if (cfg.kind == SpecialEntryKind::Modifier) {
            if (!detail::valid_script_key(cfg.key)) {
                warnings.push_back(std::string(source) + ":" + std::to_string(cfg.line) + ": invalid modifier key");
                continue;
            }
            cfg.trigger_text = "has_province_modifier = " + cfg.key;
        } else {
            if (!detail::valid_ascii_trigger(cfg.trigger_text)) {
                warnings.push_back(std::string(source) + ":" + std::to_string(cfg.line) +
                                   ": trigger must be non-empty ASCII");
                continue;
            }
        }

        if (cfg.id.empty()) cfg.id = cfg.key.empty() ? ("trigger_" + std::to_string(cfg.line)) : cfg.key;
        if (!has_label_key && (!has_label || cfg.label.empty())) {
            if (cfg.kind == SpecialEntryKind::Building && !cfg.key.empty()) {
                cfg.label_key = "building_" + cfg.key;
            } else if (cfg.kind == SpecialEntryKind::Modifier && !cfg.key.empty()) {
                cfg.label_key = cfg.key;
            }
        }
        if ((!has_label || cfg.label.empty()) && cfg.label_key.empty()) cfg.label = cfg.id;

        auto it = std::find_if(out.begin(), out.end(),
                               [&](const SpecialEntryConfig& existing) { return existing.id == cfg.id; });
        if (it != out.end()) {
            *it = std::move(cfg);
        } else {
            out.push_back(std::move(cfg));
        }
    }
}

}  // namespace edg_map

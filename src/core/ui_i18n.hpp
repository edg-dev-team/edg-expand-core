#pragma once

// Pure C++20 external UI localization catalog (`i18n/<lang>.toml`) parser,
// safe named-placeholder formatter (`{name}`), and automatic EU4 `.yml` override
// key derivation (`section.key` -> `EDG_UI_<SECTION>_<KEY>`).
//
// Zero Anvil or Windows dependencies so standalone unit tests can include this directly.

#include "core/text_utils.hpp"

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace edg::core {

// Parses a flat or `[section]`-grouped UTF-8 TOML string table (`key = "value"`).
// Supports UTF-8 BOM, `#` comments, basic quoted strings with `\n`/`\r`/`\t`/`\"`/`\\`
// escapes, and literal single-quoted `'...'` strings.
inline void parse_i18n_toml(std::string_view text,
                            std::unordered_map<std::string, std::string>& out) {
    std::size_t pos = 0;
    if (text.size() >= 3 &&
        static_cast<std::uint8_t>(text[0]) == 0xEFu &&
        static_cast<std::uint8_t>(text[1]) == 0xBBu &&
        static_cast<std::uint8_t>(text[2]) == 0xBFu) {
        pos = 3;
    }

    std::string section;
    while (pos < text.size()) {
        // Read one line
        const std::size_t nl = text.find('\n', pos);
        const std::size_t line_end = (nl == std::string_view::npos) ? text.size() : nl;
        std::string_view line = trim_ascii_view(text.substr(pos, line_end - pos));
        pos = (nl == std::string_view::npos) ? text.size() : (nl + 1);

        if (line.empty() || line.front() == '#') continue;

        // Section header: [macro] or [map.dev_clicks]
        if (line.front() == '[') {
            const std::size_t close = line.find(']');
            if (close != std::string_view::npos && close > 1) {
                section = std::string(trim_ascii_view(line.substr(1, close - 1)));
            }
            continue;
        }

        // Key = Value
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        std::string_view raw_key = trim_ascii_view(line.substr(0, eq));
        std::string_view raw_val = trim_ascii_view(line.substr(eq + 1));
        if (raw_key.size() >= 2 && raw_key.front() == '"' && raw_key.back() == '"') {
            raw_key = raw_key.substr(1, raw_key.size() - 2);
        }
        if (raw_key.empty() || raw_val.empty()) continue;

        std::string value;
        if (raw_val.front() == '"') {
            value.reserve(raw_val.size());
            bool closed = false;
            for (std::size_t i = 1; i < raw_val.size(); ++i) {
                const char c = raw_val[i];
                if (c == '\\' && i + 1 < raw_val.size()) {
                    const char nxt = raw_val[++i];
                    switch (nxt) {
                        case 'n': value.push_back('\n'); break;
                        case 'r': value.push_back('\r'); break;
                        case 't': value.push_back('\t'); break;
                        case '"': value.push_back('"'); break;
                        case '\\': value.push_back('\\'); break;
                        default:
                            value.push_back('\\');
                            value.push_back(nxt);
                            break;
                    }
                } else if (c == '"') {
                    closed = true;
                    break;
                } else {
                    value.push_back(c);
                }
            }
            if (!closed) continue;
        } else if (raw_val.front() == '\'') {
            const std::size_t close = raw_val.find('\'', 1);
            if (close == std::string_view::npos) continue;
            value.assign(raw_val.substr(1, close - 1));
        } else {
            continue;
        }

        std::string full_key = section.empty() ? std::string(raw_key) : (section + "." + std::string(raw_key));
        out[std::move(full_key)] = std::move(value);
    }
}

// Derives the automatic EU4 `.yml` override key from a semantic i18n ID:
//   "macro.window_title" -> "EDG_UI_MACRO_WINDOW_TITLE"
inline std::string yml_key_for_i18n_id(std::string_view id) {
    std::string out = "EDG_UI_";
    out.reserve(out.size() + id.size());
    for (char c : id) {
        if (c == '.' || c == '-' || c == '/') {
            out.push_back('_');
        } else if (c >= 'a' && c <= 'z') {
            out.push_back(static_cast<char>(c - 'a' + 'A'));
        } else {
            out.push_back(c);
        }
    }
    return out;
}

// Safe named-placeholder formatter: replaces `{name}` occurrences with matching values.
// Never uses printf/snprintf, so external translators reordering, duplicating, or omitting
// placeholders can NEVER crash or corrupt memory.
inline std::string format_i18n_template(std::string_view tmpl,
                                        std::initializer_list<std::pair<std::string_view, std::string_view>> args) {
    std::string out;
    out.reserve(tmpl.size() + 32);
    std::size_t pos = 0;
    while (pos < tmpl.size()) {
        const std::size_t lb = tmpl.find('{', pos);
        if (lb == std::string_view::npos) {
            out.append(tmpl.substr(pos));
            break;
        }
        out.append(tmpl.substr(pos, lb - pos));
        const std::size_t rb = tmpl.find('}', lb + 1);
        if (rb == std::string_view::npos) {
            out.append(tmpl.substr(lb));
            break;
        }
        const std::string_view name = tmpl.substr(lb + 1, rb - (lb + 1));
        bool matched = false;
        for (const auto& [k, v] : args) {
            if (k == name) {
                out.append(v);
                matched = true;
                break;
            }
        }
        if (!matched) {
            out.append(tmpl.substr(lb, rb - lb + 1));
        }
        pos = rb + 1;
    }
    return out;
}

// Converts UTF-8 section sign `§` (0xC2 0xA7) into EU4's native single-byte
// colour-code prefix `\xA7` (0xA7) for strings passed to EU4's native engine UI
// (`CEffect::GetDesc`, `CTrigger::GetDesc`, native `GameString` tooltips).
// Leaves all other UTF-8 multi-byte codepoints (including CJK characters whose
// continuation bytes equal 0xA7, such as '产' = E4 BA A7) completely intact.
inline std::string utf8_section_sign_to_eu4_byte(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (static_cast<std::uint8_t>(text[i]) == 0xC2u &&
            i + 1 < text.size() &&
            static_cast<std::uint8_t>(text[i + 1]) == 0xA7u) {
            out.push_back('\xA7');
            ++i;
        } else {
            out.push_back(text[i]);
        }
    }
    return out;
}

// Pure C++20 in-memory i18n lookup store supporting external file overlay over baked fallbacks.
class UiI18nStore {
public:
    void clear_external() {
        ext_lang_.clear();
        ext_en_.clear();
    }

    void set_baked(std::string_view key, std::string_view en_val, std::string_view zh_val) {
        const std::string k(key);
        baked_en_[k] = std::string(en_val);
        baked_zh_[k] = std::string(zh_val);
    }

    void load_external_en(std::string_view toml_text) {
        ext_en_.clear();
        parse_i18n_toml(toml_text, ext_en_);
    }

    void load_external_lang(std::string_view toml_text) {
        ext_lang_.clear();
        parse_i18n_toml(toml_text, ext_lang_);
    }

    // Lookup order (within plugin i18n layer):
    //   1. external i18n/<lang>.toml (when prefer_lang is true)
    //   2. baked zh-Hans (when prefer_lang && prefer_zh)
    //   3. external i18n/en.toml
    //   4. baked en
    //   5. key itself
    std::string lookup(std::string_view key, bool prefer_zh, bool allow_ext_lang = true) const {
        const std::string k(key);
        if (allow_ext_lang) {
            if (const auto it = ext_lang_.find(k); it != ext_lang_.end() && !it->second.empty()) {
                return it->second;
            }
        }
        if (prefer_zh) {
            if (const auto it = baked_zh_.find(k); it != baked_zh_.end() && !it->second.empty()) {
                return it->second;
            }
        }
        if (const auto it = ext_en_.find(k); it != ext_en_.end() && !it->second.empty()) {
            return it->second;
        }
        if (const auto it = baked_en_.find(k); it != baked_en_.end() && !it->second.empty()) {
            return it->second;
        }
        return k;
    }

    // Strict English lookup (never returns external zh-Hans or baked zh-Hans).
    // Used as non-Mei fallback for EU4 native GameString surfaces.
    std::string lookup_english(std::string_view key) const {
        return lookup(key, false, false);
    }

private:
    std::unordered_map<std::string, std::string> baked_en_;
    std::unordered_map<std::string, std::string> baked_zh_;
    std::unordered_map<std::string, std::string> ext_en_;
    std::unordered_map<std::string, std::string> ext_lang_;
};

}  // namespace edg::core

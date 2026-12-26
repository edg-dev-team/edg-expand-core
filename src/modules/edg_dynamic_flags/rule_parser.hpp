#pragma once

// Pure C++20 parser for `common/edg_dynamic_flags/*.txt`.
// Zero Anvil / Windows dependencies so unit tests can include it directly.

#include "core/text_utils.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace edg::dynamic_flags {

inline constexpr std::size_t kMaxTriggerTextBytes = 16384;

struct FlagRule {
    std::string id;
    std::vector<std::string> tags;  // Uppercase 3-char tags; empty means global rule (all countries).
    std::string flag_path;          // Normalized VFS path (e.g. "gfx/dynamic_flags/foo.tga").
    std::int32_t priority = 100;
    bool override_revolutionary = false;
    bool override_custom_flag = false;
    std::string trigger_text;       // Comment-stripped raw trigger body (ASCII, balanced braces).
    std::string source_label;       // "<file>:<line>" for diagnostics.
    std::uint32_t load_order = 0;   // Tie-breaker: higher wins on equal priority.
};

inline bool is_valid_country_tag_literal(std::string_view tag) noexcept {
    if (tag.size() != 3) return false;
    for (const char ch : tag) {
        const auto u = static_cast<unsigned char>(ch);
        if (!((u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || (u >= '0' && u <= '9'))) return false;
    }
    return true;
}

inline std::string ascii_upper_tag(std::string_view tag) {
    std::string out(tag);
    for (char& ch : out) {
        if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
    }
    return out;
}

inline std::string normalize_flag_vfs_path(std::string_view raw,
                                           std::string_view default_dir = "gfx/dynamic_flags") {
    std::string s = edg::core::trim_ascii_copy(raw);
    if (s.empty()) return {};
    for (char& ch : s) {
        if (ch == '\\') ch = '/';
    }
    while (!s.empty() && s.front() == '/') s.erase(s.begin());
    if (s.empty()) return {};

    const bool has_slash = s.find('/') != std::string::npos;
    if (!has_slash && !default_dir.empty()) {
        std::string dir(default_dir);
        for (char& ch : dir) {
            if (ch == '\\') ch = '/';
        }
        while (!dir.empty() && dir.back() == '/') dir.pop_back();
        if (!dir.empty()) s = dir + "/" + s;
    }

    const std::size_t slash = s.find_last_of('/');
    const std::size_t dot = s.find_last_of('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) {
        s += ".tga";
    }
    return s;
}

// Strips Clausewitz `# ...` comments outside quotes and normalizes line endings to `\n`.
// Keeps line numbers intact so EU4's error.log lines stay aligned with the source.
inline std::string strip_trigger_comments_preserve_lines(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    bool in_quote = false;
    bool in_comment = false;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const char ch = raw[i];
        if (ch == '\r') continue;
        if (in_comment) {
            if (ch == '\n') {
                in_comment = false;
                out.push_back('\n');
            }
            continue;
        }
        if (ch == '"') {
            in_quote = !in_quote;
            out.push_back(ch);
            continue;
        }
        if (!in_quote && ch == '#') {
            in_comment = true;
            continue;
        }
        out.push_back(ch);
    }
    return out;
}

inline bool is_trigger_ascii_valid(std::string_view text) noexcept {
    for (const char ch : text) {
        const auto u = static_cast<unsigned char>(ch);
        if (u == '\t' || u == '\n' || u == '\r' || (u >= 0x20 && u <= 0x7E)) continue;
        return false;
    }
    return true;
}

namespace detail {

class ClausewitzScanner {
public:
    ClausewitzScanner(std::string_view text) : text_(text) {
        if (text_.size() >= 3 && static_cast<unsigned char>(text_[0]) == 0xEF &&
            static_cast<unsigned char>(text_[1]) == 0xBB && static_cast<unsigned char>(text_[2]) == 0xBF) {
            pos_ = 3;
        }
    }

    std::size_t line() const noexcept { return line_; }
    bool eof() const noexcept { return pos_ >= text_.size(); }

    void skip_ws_and_comments() noexcept {
        while (pos_ < text_.size()) {
            const unsigned char c = static_cast<unsigned char>(text_[pos_]);
            if (c == '#') {
                while (pos_ < text_.size() && text_[pos_] != '\n') ++pos_;
            } else if (c <= ' ') {
                if (c == '\n') ++line_;
                ++pos_;
            } else {
                break;
            }
        }
    }

    bool consume_char(char expected) noexcept {
        skip_ws_and_comments();
        if (pos_ < text_.size() && text_[pos_] == expected) {
            if (expected == '\n') ++line_;
            ++pos_;
            return true;
        }
        return false;
    }

    char peek_char() noexcept {
        skip_ws_and_comments();
        return pos_ < text_.size() ? text_[pos_] : '\0';
    }

    bool read_token(std::string& out, bool& was_quoted) {
        skip_ws_and_comments();
        out.clear();
        was_quoted = false;
        if (pos_ >= text_.size()) return false;

        if (text_[pos_] == '"') {
            was_quoted = true;
            ++pos_;
            while (pos_ < text_.size() && text_[pos_] != '"') {
                if (text_[pos_] == '\n') ++line_;
                out.push_back(text_[pos_++]);
            }
            if (pos_ >= text_.size() || text_[pos_] != '"') return false;
            ++pos_;
            return true;
        }

        const char c0 = text_[pos_];
        if (c0 == '{' || c0 == '}' || c0 == '=') return false;

        const std::size_t start = pos_;
        while (pos_ < text_.size()) {
            const unsigned char c = static_cast<unsigned char>(text_[pos_]);
            if (c <= ' ' || c == '#' || c == '=' || c == '{' || c == '}' || c == '"') break;
            ++pos_;
        }
        out.assign(text_.substr(start, pos_ - start));
        return !out.empty();
    }

    // Reads `{ ... }` and returns the raw inner substring (excluding outer braces).
    bool read_raw_braced_block(std::string& out_inner, std::size_t& out_start_line) {
        skip_ws_and_comments();
        out_inner.clear();
        out_start_line = line_;
        if (pos_ >= text_.size() || text_[pos_] != '{') return false;
        ++pos_;
        const std::size_t inner_start = pos_;
        int depth = 1;
        bool in_quote = false;
        bool in_comment = false;
        while (pos_ < text_.size() && depth > 0) {
            const char ch = text_[pos_];
            if (ch == '\n') {
                ++line_;
                in_comment = false;
                ++pos_;
                continue;
            }
            if (in_comment) {
                ++pos_;
                continue;
            }
            if (ch == '"') {
                in_quote = !in_quote;
                ++pos_;
                continue;
            }
            if (!in_quote) {
                if (ch == '#') {
                    in_comment = true;
                    ++pos_;
                    continue;
                }
                if (ch == '{') {
                    ++depth;
                } else if (ch == '}') {
                    --depth;
                    if (depth == 0) {
                        out_inner.assign(text_.substr(inner_start, pos_ - inner_start));
                        ++pos_;
                        return true;
                    }
                }
            }
            ++pos_;
        }
        return false;
    }

    bool skip_value() {
        const char p = peek_char();
        if (p == '{') {
            std::string dummy;
            std::size_t ln = 0;
            return read_raw_braced_block(dummy, ln);
        }
        std::string tok;
        bool q = false;
        return read_token(tok, q);
    }

private:
    std::string_view text_;
    std::size_t pos_ = 0;
    std::size_t line_ = 1;
};

inline bool parse_int32_literal(std::string_view raw, std::int32_t& out) noexcept {
    const std::string_view s = edg::core::trim_ascii_view(raw);
    if (s.empty()) return false;
    std::size_t i = 0;
    bool neg = false;
    if (s[i] == '-') {
        neg = true;
        ++i;
    } else if (s[i] == '+') {
        ++i;
    }
    if (i >= s.size()) return false;
    std::int64_t val = 0;
    for (; i < s.size(); ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
        val = val * 10 + (s[i] - '0');
        if (val > 1000000000LL) return false;
    }
    out = static_cast<std::int32_t>(neg ? -val : val);
    return true;
}

}  // namespace detail

// Parses one or more top-level dynamic flag rules from `text` and merges them by ID into `rules`.
// Later definitions with the same `id` replace earlier ones (standard Paradox override semantics).
inline bool parse_flag_rules_text(std::string_view text,
                                  std::string_view source_file,
                                  std::vector<FlagRule>& rules,
                                  std::vector<std::string>& errors,
                                  std::uint32_t& next_load_order,
                                  std::string_view default_flag_dir = "gfx/dynamic_flags") {
    detail::ClausewitzScanner sc(text);
    bool all_ok = true;

    std::unordered_map<std::string, std::size_t> by_id;
    by_id.reserve(rules.size() + 16);
    for (std::size_t idx = 0; idx < rules.size(); ++idx) {
        by_id[rules[idx].id] = idx;
    }

    auto record_err = [&](std::size_t ln, const std::string& msg) {
        all_ok = false;
        errors.push_back(std::string(source_file) + ":" + std::to_string(ln) + ": " + msg);
    };

    while (true) {
        sc.skip_ws_and_comments();
        if (sc.eof()) break;

        const std::size_t rule_line = sc.line();
        std::string id;
        bool id_quoted = false;
        if (!sc.read_token(id, id_quoted)) {
            record_err(rule_line, "unexpected token at top level");
            break;
        }
        sc.consume_char('=');
        if (!sc.consume_char('{')) {
            record_err(rule_line, "expected '{' to start rule '" + id + "'");
            break;
        }

        FlagRule rule{};
        rule.id = id;
        rule.source_label = std::string(source_file) + ":" + std::to_string(rule_line);
        rule.load_order = next_load_order++;

        bool has_trigger = false;
        bool block_ok = true;
        std::size_t trigger_line = rule_line;

        while (true) {
            sc.skip_ws_and_comments();
            if (sc.eof()) {
                record_err(rule_line, "unterminated rule block '" + id + "'");
                block_ok = false;
                break;
            }
            if (sc.consume_char('}')) break;

            const std::size_t key_line = sc.line();
            std::string key;
            bool key_quoted = false;
            if (!sc.read_token(key, key_quoted)) {
                record_err(key_line, "unexpected token inside rule '" + id + "'");
                block_ok = false;
                break;
            }
            sc.consume_char('=');

            if (edg::core::iequals_ascii(key, "tag")) {
                std::string tag_tok;
                bool q = false;
                if (!sc.read_token(tag_tok, q) || !is_valid_country_tag_literal(tag_tok)) {
                    record_err(key_line, "invalid tag in rule '" + id + "'");
                    block_ok = false;
                } else {
                    const std::string up = ascii_upper_tag(tag_tok);
                    if (std::find(rule.tags.begin(), rule.tags.end(), up) == rule.tags.end()) {
                        rule.tags.push_back(up);
                    }
                }
            } else if (edg::core::iequals_ascii(key, "tags")) {
                if (!sc.consume_char('{')) {
                    record_err(key_line, "expected '{' after 'tags =' in rule '" + id + "'");
                    block_ok = false;
                } else {
                    while (!sc.eof()) {
                        sc.skip_ws_and_comments();
                        if (sc.consume_char('}')) break;
                        std::string tag_tok;
                        bool q = false;
                        if (!sc.read_token(tag_tok, q)) {
                            record_err(sc.line(), "invalid token inside tags list of rule '" + id + "'");
                            block_ok = false;
                            break;
                        }
                        if (!is_valid_country_tag_literal(tag_tok)) {
                            record_err(sc.line(), "invalid 3-char tag '" + tag_tok + "' in rule '" + id + "'");
                            block_ok = false;
                        } else {
                            const std::string up = ascii_upper_tag(tag_tok);
                            if (std::find(rule.tags.begin(), rule.tags.end(), up) == rule.tags.end()) {
                                rule.tags.push_back(up);
                            }
                        }
                    }
                }
            } else if (edg::core::iequals_ascii(key, "flag") || edg::core::iequals_ascii(key, "texture")) {
                std::string path_tok;
                bool q = false;
                if (!sc.read_token(path_tok, q)) {
                    record_err(key_line, "missing flag path in rule '" + id + "'");
                    block_ok = false;
                } else {
                    rule.flag_path = normalize_flag_vfs_path(path_tok, default_flag_dir);
                }
            } else if (edg::core::iequals_ascii(key, "priority")) {
                std::string num_tok;
                bool q = false;
                std::int32_t prio = 100;
                if (!sc.read_token(num_tok, q) || !detail::parse_int32_literal(num_tok, prio)) {
                    record_err(key_line, "invalid priority integer in rule '" + id + "'");
                    block_ok = false;
                } else {
                    rule.priority = prio;
                }
            } else if (edg::core::iequals_ascii(key, "override_revolutionary")) {
                std::string bool_tok;
                bool q = false;
                if (!sc.read_token(bool_tok, q)) {
                    record_err(key_line, "invalid override_revolutionary boolean in rule '" + id + "'");
                    block_ok = false;
                } else if (const auto val = edg::core::parse_bool_literal(bool_tok); !val.has_value()) {
                    record_err(key_line, "invalid override_revolutionary boolean in rule '" + id + "'");
                    block_ok = false;
                } else {
                    rule.override_revolutionary = *val;
                }
            } else if (edg::core::iequals_ascii(key, "override_custom_flag")) {
                std::string bool_tok;
                bool q = false;
                if (!sc.read_token(bool_tok, q)) {
                    record_err(key_line, "invalid override_custom_flag boolean in rule '" + id + "'");
                    block_ok = false;
                } else if (const auto val = edg::core::parse_bool_literal(bool_tok); !val.has_value()) {
                    record_err(key_line, "invalid override_custom_flag boolean in rule '" + id + "'");
                    block_ok = false;
                } else {
                    rule.override_custom_flag = *val;
                }
            } else if (edg::core::iequals_ascii(key, "trigger")) {
                std::string raw_trig;
                if (!sc.read_raw_braced_block(raw_trig, trigger_line)) {
                    record_err(key_line, "unterminated or missing '{ ... }' for trigger in rule '" + id + "'");
                    block_ok = false;
                } else {
                    std::string cleaned = strip_trigger_comments_preserve_lines(raw_trig);
                    const std::string trimmed = edg::core::trim_ascii_copy(cleaned);
                    if (trimmed.empty()) {
                        record_err(trigger_line, "empty trigger block in rule '" + id + "'");
                        block_ok = false;
                    } else if (trimmed.size() > kMaxTriggerTextBytes) {
                        record_err(trigger_line, "trigger text exceeds 16384-byte limit in rule '" + id + "'");
                        block_ok = false;
                    } else if (!is_trigger_ascii_valid(trimmed)) {
                        record_err(trigger_line, "trigger block contains non-ASCII bytes outside comments in rule '" + id + "'");
                        block_ok = false;
                    } else {
                        rule.trigger_text = std::move(trimmed);
                        rule.source_label = std::string(source_file) + ":" + std::to_string(trigger_line);
                        has_trigger = true;
                    }
                }
            } else {
                // Unknown key: skip safely for forward compatibility (e.g. future overlay fields).
                if (!sc.skip_value()) {
                    record_err(key_line, "failed to skip unknown field '" + key + "' in rule '" + id + "'");
                    block_ok = false;
                    break;
                }
            }
        }

        if (!block_ok) continue;
        if (rule.flag_path.empty()) {
            record_err(rule_line, "rule '" + id + "' is missing required 'flag' field");
            continue;
        }
        if (!has_trigger) {
            record_err(rule_line, "rule '" + id + "' is missing required 'trigger = { ... }' block");
            continue;
        }

        const auto it = by_id.find(rule.id);
        if (it != by_id.end()) {
            rules[it->second] = std::move(rule);
        } else {
            by_id.emplace(rule.id, rules.size());
            rules.push_back(std::move(rule));
        }
    }

    return all_ok;
}

}  // namespace edg::dynamic_flags

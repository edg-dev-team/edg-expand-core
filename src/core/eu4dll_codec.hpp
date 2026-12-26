#pragma once

// Pure C++20 EU4DLL double-byte Chinese escape -> UTF-8 decoder and EU4 colour
// code (§Y/§G/§R/§! or \xA7*) span parser for ImGui rendering.
// Zero Anvil or Windows dependencies so unit tests can include this directly.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace edg::core {

inline constexpr std::uint32_t kDefaultTextRgb = 0xE8DEC8u;

inline void append_utf8_codepoint(std::string& out, std::uint32_t cp) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

inline std::uint32_t cp1252_to_unicode(std::uint8_t b) noexcept {
    switch (b) {
        case 0x80: return 0x20ACu;
        case 0x82: return 0x201Au;
        case 0x83: return 0x0192u;
        case 0x84: return 0x201Eu;
        case 0x85: return 0x2026u;
        case 0x86: return 0x2020u;
        case 0x87: return 0x2021u;
        case 0x88: return 0x02C6u;
        case 0x89: return 0x2030u;
        case 0x8A: return 0x0160u;
        case 0x8B: return 0x2039u;
        case 0x8C: return 0x0152u;
        case 0x8E: return 0x017Du;
        case 0x91: return 0x2018u;
        case 0x92: return 0x2019u;
        case 0x93: return 0x201Cu;
        case 0x94: return 0x201Du;
        case 0x95: return 0x2022u;
        case 0x96: return 0x2013u;
        case 0x97: return 0x2014u;
        case 0x98: return 0x02DCu;
        case 0x99: return 0x2122u;
        case 0x9A: return 0x0161u;
        case 0x9B: return 0x203Au;
        case 0x9C: return 0x0153u;
        case 0x9E: return 0x017Eu;
        case 0x9F: return 0x0178u;
        default: return static_cast<std::uint32_t>(b);
    }
}

inline std::uint8_t unicode_to_cp1252_byte(std::uint32_t cp, bool& ok) noexcept {
    ok = true;
    if (cp <= 0xFFu) return static_cast<std::uint8_t>(cp);
    switch (cp) {
        case 0x20ACu: return 0x80u;
        case 0x201Au: return 0x82u;
        case 0x0192u: return 0x83u;
        case 0x201Eu: return 0x84u;
        case 0x2026u: return 0x85u;
        case 0x2020u: return 0x86u;
        case 0x2021u: return 0x87u;
        case 0x02C6u: return 0x88u;
        case 0x2030u: return 0x89u;
        case 0x0160u: return 0x8Au;
        case 0x2039u: return 0x8Bu;
        case 0x0152u: return 0x8Cu;
        case 0x017Du: return 0x8Eu;
        case 0x2018u: return 0x91u;
        case 0x2019u: return 0x92u;
        case 0x201Cu: return 0x93u;
        case 0x201Du: return 0x94u;
        case 0x2022u: return 0x95u;
        case 0x2013u: return 0x96u;
        case 0x2014u: return 0x97u;
        case 0x02DCu: return 0x98u;
        case 0x2122u: return 0x99u;
        case 0x0161u: return 0x9Au;
        case 0x203Au: return 0x9Bu;
        case 0x0153u: return 0x9Cu;
        case 0x017Eu: return 0x9Eu;
        case 0x0178u: return 0x9Fu;
        default:
            ok = false;
            return 0;
    }
}

// Decodes one UTF-8 codepoint at `pos`; returns length (0 if invalid).
inline std::size_t decode_utf8_at(std::string_view s, std::size_t pos, std::uint32_t& out_cp) noexcept {
    if (pos >= s.size()) return 0;
    const auto b0 = static_cast<std::uint8_t>(s[pos]);
    if (b0 < 0x80u) {
        out_cp = b0;
        return 1;
    }
    if ((b0 & 0xE0u) == 0xC0u && pos + 1 < s.size()) {
        const auto b1 = static_cast<std::uint8_t>(s[pos + 1]);
        if ((b1 & 0xC0u) == 0x80u) {
            const std::uint32_t cp = ((b0 & 0x1Fu) << 6) | (b1 & 0x3Fu);
            if (cp >= 0x80u) {
                out_cp = cp;
                return 2;
            }
        }
        return 0;
    }
    if ((b0 & 0xF0u) == 0xE0u && pos + 2 < s.size()) {
        const auto b1 = static_cast<std::uint8_t>(s[pos + 1]);
        const auto b2 = static_cast<std::uint8_t>(s[pos + 2]);
        if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u) {
            const std::uint32_t cp = ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
            if (cp >= 0x800u && !(cp >= 0xD800u && cp <= 0xDFFFu)) {
                out_cp = cp;
                return 3;
            }
        }
        return 0;
    }
    if ((b0 & 0xF8u) == 0xF0u && pos + 3 < s.size()) {
        const auto b1 = static_cast<std::uint8_t>(s[pos + 1]);
        const auto b2 = static_cast<std::uint8_t>(s[pos + 2]);
        const auto b3 = static_cast<std::uint8_t>(s[pos + 3]);
        if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u && (b3 & 0xC0u) == 0x80u) {
            const std::uint32_t cp =
                ((b0 & 0x07u) << 18) | ((b1 & 0x3Fu) << 12) | ((b2 & 0x3Fu) << 6) | (b3 & 0x3Fu);
            if (cp >= 0x10000u && cp <= 0x10FFFFu) {
                out_cp = cp;
                return 4;
            }
        }
        return 0;
    }
    return 0;
}

inline bool contains_eu4dll_marker(std::string_view s) noexcept {
    for (unsigned char c : s) {
        if (c >= 0x10u && c <= 0x13u) return true;
    }
    return false;
}

// Converts EU4 raw game text (either Mei UTF-8, Windows-1252, or EU4DLL double-byte
// escape sequences) into clean UTF-8 suitable for Dear ImGui.
inline std::string decode_game_text_to_utf8(std::string_view raw, bool game_is_utf8) {
    if (raw.empty()) return {};

    // Fast path: Mei active and no EU4DLL 0x10..0x13 markers; normalize any stray
    // single-byte 0xA7 color markers to UTF-8 § so the span parser sees valid UTF-8.
    const bool has_marker = contains_eu4dll_marker(raw);
    if (game_is_utf8 && !has_marker) {
        bool all_valid_utf8 = true;
        std::size_t i = 0;
        while (i < raw.size()) {
            std::uint32_t cp = 0;
            const std::size_t n = decode_utf8_at(raw, i, cp);
            if (n == 0) {
                all_valid_utf8 = false;
                break;
            }
            i += n;
        }
        if (all_valid_utf8) return std::string(raw);
    }

    std::string out;
    out.reserve(raw.size() + raw.size() / 2);

    std::size_t i = 0;
    while (i < raw.size()) {
        const auto b = static_cast<std::uint8_t>(raw[i]);
        // EU4DLL double-byte escape: [flag 0x10..0x13][lo][hi]
        // Note: anvil-game.world may have already CP1252->UTF-8 widened lo/hi when
        // Mei is off, so read each payload byte either as raw byte or CP1252-decoded UTF-8.
        if (b >= 0x10u && b <= 0x13u) {
            auto read_payload_byte = [&](std::size_t& cursor, std::uint8_t& out_byte) -> bool {
                if (cursor >= raw.size()) return false;
                if (game_is_utf8) {
                    std::uint32_t cp = 0;
                    const std::size_t n = decode_utf8_at(raw, cursor, cp);
                    if (n > 0) {
                        bool ok = false;
                        const std::uint8_t mapped = unicode_to_cp1252_byte(cp, ok);
                        if (ok) {
                            out_byte = mapped;
                            cursor += n;
                            return true;
                        }
                    }
                }
                out_byte = static_cast<std::uint8_t>(raw[cursor]);
                ++cursor;
                return true;
            };

            std::size_t next = i + 1;
            std::uint8_t lo = 0;
            std::uint8_t hi = 0;
            if (read_payload_byte(next, lo) && read_payload_byte(next, hi)) {
                if ((b & 0x01u) != 0) lo = static_cast<std::uint8_t>((static_cast<int>(lo) - 14) & 0xFF);
                if ((b & 0x02u) != 0) hi = static_cast<std::uint8_t>((static_cast<int>(hi) + 9) & 0xFF);
                const std::uint32_t ucs2 = (static_cast<std::uint32_t>(hi) << 8) | static_cast<std::uint32_t>(lo);
                if (ucs2 != 0 && !(ucs2 >= 0xD800u && ucs2 <= 0xDFFFu)) {
                    append_utf8_codepoint(out, ucs2);
                    i = next;
                    continue;
                }
            }
            ++i;
            continue;
        }

        if (b < 0x80u) {
            out.push_back(static_cast<char>(b));
            ++i;
            continue;
        }

        if (game_is_utf8) {
            std::uint32_t cp = 0;
            const std::size_t n = decode_utf8_at(raw, i, cp);
            if (n > 0) {
                out.append(raw.data() + i, n);
                i += n;
                continue;
            }
        }

        // Single-byte CP1252 / Latin-1 fallback (also handles raw 0xA7 '§' byte cleanly)
        append_utf8_codepoint(out, cp1252_to_unicode(b));
        ++i;
    }

    return out;
}

struct ColoredSpan {
    std::string text;
    std::uint32_t rgb = kDefaultTextRgb;
    bool is_default = true;
};

inline std::uint32_t eu4_colour_code_rgb(char code, bool& is_reset) noexcept {
    is_reset = false;
    switch (code) {
        case '!':
        case 'W':
        case 'w':
            is_reset = (code == '!');
            return 0xF2ECE0u;
        case 'Y': return 0xF2C94Cu;  // gold / yellow
        case 'G': return 0x52D17Au;  // green
        case 'R': return 0xEE645Cu;  // red
        case 'B': return 0x62B0F5u;  // blue
        case 'C':
        case 'c': return 0x67D5E8u;  // cyan
        case 'O': return 0xF2994Au;  // orange
        case 'M': return 0xD182F0u;  // magenta
        case 'P': return 0xF09BB8u;  // pink
        case 'T': return 0x73D9BEu;  // teal
        case 'g': return 0xA6A096u;  // grey
        case 'l': return 0xA5D96Au;  // lime
        case 'b': return 0x4C525Au;  // dark
        default:
            is_reset = true;
            return kDefaultTextRgb;
    }
}

struct RichTextToken {
    bool is_icon = false;
    // When is_icon == false: UTF-8 text (may contain '\n').
    // When is_icon == true:  raw EU4 icon token name (e.g. "yes", "adm", "icon_manpower_in_text").
    std::string text;
    std::uint32_t rgb = kDefaultTextRgb;
    bool is_default = true;
};

inline bool is_icon_ident_start(char c) noexcept {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

inline bool is_icon_ident_char(char c) noexcept {
    return is_icon_ident_start(c) || (c >= '0' && c <= '9');
}

inline std::size_t pound_marker_len(std::string_view text, std::size_t pos) noexcept {
    if (pos >= text.size()) return 0;
    const auto b = static_cast<std::uint8_t>(text[pos]);
    if (b == 0xC2u && pos + 1 < text.size() && static_cast<std::uint8_t>(text[pos + 1]) == 0xA3u) return 2;
    if (b == 0xA3u) return 1;
    return 0;
}

// Parses UTF-8 (or raw \xA7 / \xA3 / \xA4) EU4 rich text into color spans and inline icon tokens.
// Steps strictly by full UTF-8 codepoints (`decode_utf8_at`) so multi-byte UTF-8 CJK characters
// whose continuation bytes equal 0xA3 / 0xA4 / 0xA7 (e.g. '产' = E4 BA A7, '交' = E4 BA A4,
// '代' = E4 BB A3) are NEVER misparsed as single-byte control markers!
// Supports BOTH EU4 inline icon forms:
//   - Closed: £<name>£  (e.g. £icon_manpower_in_text£, £adm£)
//   - Open:   £<name>   (e.g. EU4 CTrigger::GetDesc's "£yes " / "£no ", terminated by any non-[A-Za-z0-9_])
//   - Hardcoded EU4 gold/tax glyph: ¤ (U+00A4) -> icon token "icon_font_gold" (GFX_icon_font_gold)
inline std::vector<RichTextToken> parse_eu4_rich_text(std::string_view text) {
    std::vector<RichTextToken> out;
    std::uint32_t cur_rgb = kDefaultTextRgb;
    bool cur_default = true;
    std::string buf;

    auto flush = [&]() {
        if (!buf.empty()) {
            out.push_back(RichTextToken{false, std::move(buf), cur_rgb, cur_default});
            buf.clear();
        }
    };

    for (std::size_t i = 0; i < text.size();) {
        std::uint32_t cp = 0;
        const std::size_t cp_len = decode_utf8_at(text, i, cp);

        if (cp_len > 0) {
            // Color code: '§' (U+00A7, UTF-8 0xC2 0xA7) + ASCII code char
            if (cp == 0x00A7u && i + cp_len < text.size()) {
                flush();
                bool is_reset = false;
                const std::uint32_t rgb = eu4_colour_code_rgb(text[i + cp_len], is_reset);
                cur_default = is_reset;
                cur_rgb = is_reset ? kDefaultTextRgb : rgb;
                i += cp_len + 1;
                continue;
            }
            // Inline icon token: '£' (U+00A3, UTF-8 0xC2 0xA3) + <ident>[£]
            if (cp == 0x00A3u) {
                const std::size_t start = i + cp_len;
                if (start < text.size() && is_icon_ident_start(text[start])) {
                    std::size_t end = start + 1;
                    while (end < text.size() && (end - start) < 64u && is_icon_ident_char(text[end])) {
                        ++end;
                    }
                    const std::string_view icon = text.substr(start, end - start);
                    const std::size_t close_len = pound_marker_len(text, end);
                    flush();
                    out.push_back(RichTextToken{true, std::string(icon), cur_rgb, cur_default});
                    i = end + close_len;
                    continue;
                }
            }
            // Hardcoded EU4 gold/tax inline icon glyph: '¤' (U+00A4, UTF-8 0xC2 0xA4)
            if (cp == 0x00A4u) {
                flush();
                out.push_back(RichTextToken{true, "icon_font_gold", cur_rgb, cur_default});
                i += cp_len;
                continue;
            }

            // Copy the entire valid UTF-8 codepoint verbatim (never split multi-byte UTF-8!).
            buf.append(text.data() + i, cp_len);
            i += cp_len;
            continue;
        }

        // Invalid UTF-8 lead byte: handle legacy raw single-byte EU4 markers safely.
        const auto b = static_cast<std::uint8_t>(text[i]);
        if (b == 0xA7u && i + 1 < text.size()) {
            flush();
            bool is_reset = false;
            const std::uint32_t rgb = eu4_colour_code_rgb(text[i + 1], is_reset);
            cur_default = is_reset;
            cur_rgb = is_reset ? kDefaultTextRgb : rgb;
            i += 2;
            continue;
        }
        if (b == 0xA3u) {
            const std::size_t start = i + 1;
            if (start < text.size() && is_icon_ident_start(text[start])) {
                std::size_t end = start + 1;
                while (end < text.size() && (end - start) < 64u && is_icon_ident_char(text[end])) {
                    ++end;
                }
                const std::string_view icon = text.substr(start, end - start);
                const std::size_t close_len = pound_marker_len(text, end);
                flush();
                out.push_back(RichTextToken{true, std::string(icon), cur_rgb, cur_default});
                i = end + close_len;
                continue;
            }
        }
        if (b == 0xA4u) {
            flush();
            out.push_back(RichTextToken{true, "icon_font_gold", cur_rgb, cur_default});
            ++i;
            continue;
        }
        buf.push_back(text[i]);
        ++i;
    }
    flush();
    return out;
}

// Human-readable colored fallback when an inline EU4 icon texture is unavailable.
inline std::string fallback_eu4_icon_label(std::string_view icon_name, bool chinese_ui,
                                           std::uint32_t& out_rgb, bool& out_has_color) {
    out_rgb = kDefaultTextRgb;
    out_has_color = false;

    std::string low;
    low.reserve(icon_name.size());
    for (char c : icon_name) {
        low.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
    }

    if (low == "yes") {
        out_rgb = 0x52D17Au;
        out_has_color = true;
        return "\xE2\x88\x9A";  // √ (supported by all Latin/CJK fonts)
    }
    if (low == "no") {
        out_rgb = 0xEE645Cu;
        out_has_color = true;
        return "\xC3\x97";  // ×
    }
    if (low == "adm") {
        out_rgb = 0xF2C94Cu;
        out_has_color = true;
        return chinese_ui ? "[\xE8\xA1\x8C\xE6\x94\xBF]" : "[ADM]";
    }
    if (low == "dip") {
        out_rgb = 0x62B0F5u;
        out_has_color = true;
        return chinese_ui ? "[\xE5\xA4\x96\xE4\xBA\xA4]" : "[DIP]";
    }
    if (low == "mil") {
        out_rgb = 0xEE645Cu;
        out_has_color = true;
        return chinese_ui ? "[\xE5\x86\x9B\xE4\xBA\x8B]" : "[MIL]";
    }
    if (low == "icon_manpower" || low == "icon_manpower_in_text" || low == "manpower") {
        return chinese_ui ? "[\xE4\xBA\xBA\xE5\x8A\x9B]" : "[MP]";
    }
    if (low == "icon_production_in_text" || low == "production") {
        return chinese_ui ? "[\xE7\x94\x9F\xE4\xBA\xA7]" : "[Prod]";
    }
    if (low == "icon_development_in_text" || low == "development") {
        return chinese_ui ? "[\xE5\x8F\x91\xE5\xB1\x95]" : "[Dev]";
    }
    if (low == "icon_tax" || low == "tax") {
        return chinese_ui ? "[\xE7\xA8\x8E\xE6\x94\xB6]" : "[Tax]";
    }
    if (low == "icon_gold" || low == "icon_font_gold" || low == "icon_gold_font_medium" || low == "gold" ||
        low == "ducats") {
        out_rgb = 0xF2C94Cu;
        out_has_color = true;
        return chinese_ui ? "[\xE9\x87\x91\xE5\xB8\x81]" : "[Gold]";
    }
    if (low == "stability") {
        return chinese_ui ? "[\xE7\xA8\xB3\xE5\xAE\x9A]" : "[Stab]";
    }
    if (low == "prestige") {
        return chinese_ui ? "[\xE5\xA8\x81\xE6\x9C\x9B]" : "[Prest]";
    }

    std::string_view clean = icon_name;
    if (clean.size() > 5 && (clean.substr(0, 5) == "icon_" || clean.substr(0, 5) == "ICON_")) {
        clean.remove_prefix(5);
    }
    if (clean.size() > 8 && clean.substr(clean.size() - 8) == "_in_text") {
        clean.remove_suffix(8);
    }
    std::string res;
    res.reserve(clean.size() + 2);
    res.push_back('[');
    res.append(clean);
    res.push_back(']');
    return res;
}

// Parses UTF-8 (or raw \xA7) EU4 text with colour codes into colored spans (icons flattened to ASCII fallback).
// Preserves '\n' inside spans so callers can wrap or split by line.
inline std::vector<ColoredSpan> parse_eu4_colored_text(std::string_view text) {
    const auto tokens = parse_eu4_rich_text(text);
    std::vector<ColoredSpan> out;
    out.reserve(tokens.size());
    for (const auto& tok : tokens) {
        std::string piece;
        std::uint32_t rgb = tok.rgb;
        bool is_default = tok.is_default;
        if (!tok.is_icon) {
            piece = tok.text;
        } else {
            std::uint32_t fb_rgb = kDefaultTextRgb;
            bool has_col = false;
            piece = fallback_eu4_icon_label(tok.text, false, fb_rgb, has_col);
            if (has_col && is_default) {
                rgb = fb_rgb;
                is_default = false;
            }
        }
        if (!out.empty() && out.back().is_default == is_default && out.back().rgb == rgb) {
            out.back().text += piece;
        } else {
            out.push_back(ColoredSpan{std::move(piece), rgb, is_default});
        }
    }
    return out;
}

// --- Pure C++20 EU4 `.gfx` sprite index parser (for inline text icon resolution) ---

struct GfxSpriteEntry {
    std::string texture_path;  // Canonical PhysFS relative path (forward slashes, no "//", no leading "/")
    std::int32_t num_frames = 1;
};

inline std::string normalize_vfs_asset_path(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    bool prev_slash = false;
    for (char c : raw) {
        if (c == '\\') c = '/';
        if (c == '/') {
            if (out.empty() || prev_slash) continue;
            prev_slash = true;
            out.push_back('/');
        } else {
            prev_slash = false;
            out.push_back(c);
        }
    }
    while (out.size() >= 2 && out[0] == '.' && out[1] == '/') {
        out.erase(0, 2);
    }
    while (!out.empty() && out.back() == '/') {
        out.pop_back();
    }
    return out;
}

// Parses `spriteType` / `textSpriteType` / `corneredTileSpriteType` definitions from an EU4 `.gfx`
// text buffer into `out_by_lower_name` (lowercased sprite name -> normalized VFS path + frame count).
inline void parse_gfx_sprites(std::string_view text,
                              std::unordered_map<std::string, GfxSpriteEntry>& out_by_lower_name) {
    auto lower_ascii = [](std::string_view sv) {
        std::string r;
        r.reserve(sv.size());
        for (char c : sv) r.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
        return r;
    };

    enum class TokKind { Word, String, Equals, LBrace, RBrace, Eof };
    struct Tok {
        TokKind kind = TokKind::Eof;
        std::string val;
    };

    std::size_t pos = 0;
    // Skip UTF-8 BOM if present
    if (text.size() >= 3 && static_cast<std::uint8_t>(text[0]) == 0xEFu &&
        static_cast<std::uint8_t>(text[1]) == 0xBBu && static_cast<std::uint8_t>(text[2]) == 0xBFu) {
        pos = 3;
    }

    auto next_tok = [&]() -> Tok {
        while (pos < text.size()) {
            const char c = text[pos];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos;
                continue;
            }
            if (c == '#') {
                while (pos < text.size() && text[pos] != '\n') ++pos;
                continue;
            }
            if (c == '=') {
                ++pos;
                return Tok{TokKind::Equals, "="};
            }
            if (c == '{') {
                ++pos;
                return Tok{TokKind::LBrace, "{"};
            }
            if (c == '}') {
                ++pos;
                return Tok{TokKind::RBrace, "}"};
            }
            if (c == '"') {
                ++pos;
                std::string s;
                while (pos < text.size() && text[pos] != '"') {
                    if (text[pos] == '\r' || text[pos] == '\n') break;
                    s.push_back(text[pos++]);
                }
                if (pos < text.size() && text[pos] == '"') ++pos;
                return Tok{TokKind::String, std::move(s)};
            }
            const std::size_t start = pos;
            while (pos < text.size()) {
                const char w = text[pos];
                if (w == ' ' || w == '\t' || w == '\r' || w == '\n' || w == '=' || w == '{' || w == '}' || w == '#' ||
                    w == '"') {
                    break;
                }
                ++pos;
            }
            return Tok{TokKind::Word, std::string(text.substr(start, pos - start))};
        }
        return Tok{TokKind::Eof, {}};
    };

    auto skip_block = [&]() {
        int depth = 1;
        while (depth > 0) {
            Tok t = next_tok();
            if (t.kind == TokKind::Eof) break;
            if (t.kind == TokKind::LBrace) ++depth;
            else if (t.kind == TokKind::RBrace) --depth;
        }
    };

    while (true) {
        Tok t = next_tok();
        if (t.kind == TokKind::Eof) break;
        if (t.kind != TokKind::Word) continue;
        const std::string low = lower_ascii(t.val);
        if (low == "spritetype" || low == "textspritetype" || low == "corneredtilespritetype") {
            Tok eq = next_tok();
            if (eq.kind != TokKind::Equals) continue;
            Tok lb = next_tok();
            if (lb.kind != TokKind::LBrace) continue;

            std::string sprite_name;
            std::string tex_path;
            std::int32_t num_frames = 1;

            while (true) {
                Tok k = next_tok();
                if (k.kind == TokKind::Eof || k.kind == TokKind::RBrace) break;
                if (k.kind == TokKind::LBrace) {
                    skip_block();
                    continue;
                }
                if (k.kind != TokKind::Word && k.kind != TokKind::String) continue;
                const std::string kl = lower_ascii(k.val);
                Tok eq2 = next_tok();
                if (eq2.kind != TokKind::Equals) {
                    if (eq2.kind == TokKind::LBrace) skip_block();
                    else if (eq2.kind == TokKind::RBrace) break;
                    continue;
                }
                Tok v = next_tok();
                if (v.kind == TokKind::LBrace) {
                    skip_block();
                    continue;
                }
                if (v.kind == TokKind::Eof || v.kind == TokKind::RBrace) break;
                if (kl == "name") {
                    sprite_name = v.val;
                } else if (kl == "texturefile") {
                    tex_path = normalize_vfs_asset_path(v.val);
                } else if (kl == "noofframes") {
                    int parsed = 0;
                    bool ok = !v.val.empty();
                    for (char ch : v.val) {
                        if (ch < '0' || ch > '9') {
                            ok = false;
                            break;
                        }
                        parsed = parsed * 10 + (ch - '0');
                        if (parsed > 1024) {
                            ok = false;
                            break;
                        }
                    }
                    if (ok && parsed >= 1) num_frames = parsed;
                }
            }

            if (!sprite_name.empty() && !tex_path.empty()) {
                out_by_lower_name[lower_ascii(sprite_name)] = GfxSpriteEntry{std::move(tex_path), num_frames};
            }
        }
    }
}

// Resolves an EU4 inline icon token name (from £<name>£ or £<name>) following
// EU4's native priority order: GFX_text_<name> -> GFX_<name> -> <name>.
inline const GfxSpriteEntry* resolve_eu4_text_icon_sprite(
    const std::unordered_map<std::string, GfxSpriteEntry>& sprites_by_lower_name,
    std::string_view icon_name) noexcept {
    if (icon_name.empty() || sprites_by_lower_name.empty()) return nullptr;
    std::string low;
    low.reserve(icon_name.size());
    for (char c : icon_name) {
        low.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
    }

    if (const auto it = sprites_by_lower_name.find("gfx_text_" + low); it != sprites_by_lower_name.end()) {
        return &it->second;
    }
    if (const auto it = sprites_by_lower_name.find("gfx_" + low); it != sprites_by_lower_name.end()) {
        return &it->second;
    }
    if (const auto it = sprites_by_lower_name.find(low); it != sprites_by_lower_name.end()) {
        return &it->second;
    }
    return nullptr;
}

// Parses top-level `trade_good_key = { ... }` order from an EU4 `common/tradegoods/*.txt`
// file into a 0-based sprite frame index matching `GFX_resource_icon_small`.
inline void parse_tradegoods_order(std::string_view text,
                                   std::unordered_map<std::string, std::int32_t>& out_lower_to_frame,
                                   std::int32_t& next_index) {
    std::size_t pos = 0;
    if (text.size() >= 3 && static_cast<std::uint8_t>(text[0]) == 0xEFu &&
        static_cast<std::uint8_t>(text[1]) == 0xBBu && static_cast<std::uint8_t>(text[2]) == 0xBFu) {
        pos = 3;
    }

    int depth = 0;
    std::string pending_key;
    bool saw_equals = false;

    while (pos < text.size()) {
        const char c = text[pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            ++pos;
            continue;
        }
        if (c == '#') {
            while (pos < text.size() && text[pos] != '\n') ++pos;
            continue;
        }
        if (c == '"') {
            ++pos;
            const std::size_t start = pos;
            while (pos < text.size() && text[pos] != '"') ++pos;
            if (depth == 0 && !saw_equals) {
                pending_key.assign(text.substr(start, pos - start));
            }
            if (pos < text.size() && text[pos] == '"') ++pos;
            continue;
        }
        if (c == '=') {
            if (depth == 0 && !pending_key.empty()) saw_equals = true;
            ++pos;
            continue;
        }
        if (c == '{') {
            if (depth == 0 && saw_equals && !pending_key.empty()) {
                std::string low;
                low.reserve(pending_key.size());
                for (char ch : pending_key) {
                    low.push_back((ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch);
                }
                if (out_lower_to_frame.find(low) == out_lower_to_frame.end()) {
                    out_lower_to_frame.emplace(std::move(low), next_index++);
                }
            }
            pending_key.clear();
            saw_equals = false;
            ++depth;
            ++pos;
            continue;
        }
        if (c == '}') {
            if (depth > 0) --depth;
            pending_key.clear();
            saw_equals = false;
            ++pos;
            continue;
        }
        const std::size_t start = pos;
        while (pos < text.size()) {
            const char w = text[pos];
            if (w == ' ' || w == '\t' || w == '\r' || w == '\n' || w == '=' || w == '{' || w == '}' || w == '#' ||
                w == '"') {
                break;
            }
            ++pos;
        }
        if (depth == 0) {
            if (!saw_equals) {
                pending_key.assign(text.substr(start, pos - start));
            } else {
                // Top-level scalar assignment (not a trade good block)
                pending_key.clear();
                saw_equals = false;
            }
        }
    }
}

// Parses `common/religions/*.txt` (`<group> = { <religion> = { icon = <1-based> ... } }`)
// into a lower-case religion key -> 0-based sprite frame index for `GFX_icon_religion_small`.
inline void parse_religions_icons(std::string_view text,
                                  std::unordered_map<std::string, std::int32_t>& out_lower_to_frame) {
    std::size_t pos = 0;
    if (text.size() >= 3 && static_cast<std::uint8_t>(text[0]) == 0xEFu &&
        static_cast<std::uint8_t>(text[1]) == 0xBBu && static_cast<std::uint8_t>(text[2]) == 0xBFu) {
        pos = 3;
    }

    auto lower_ascii = [](std::string_view s) {
        std::string r;
        r.reserve(s.size());
        for (char c : s) {
            r.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
        }
        return r;
    };

    int depth = 0;
    std::string depth1_key;
    std::string pending_key;
    bool saw_equals = false;

    auto handle_word = [&](std::string_view word) {
        if (saw_equals) {
            if (depth == 2 && !depth1_key.empty() && lower_ascii(pending_key) == "icon") {
                int parsed = 0;
                bool ok = !word.empty();
                for (char ch : word) {
                    if (ch < '0' || ch > '9') {
                        ok = false;
                        break;
                    }
                    parsed = parsed * 10 + (ch - '0');
                    if (parsed > 1024) {
                        ok = false;
                        break;
                    }
                }
                if (ok && parsed >= 1) {
                    out_lower_to_frame[depth1_key] = static_cast<std::int32_t>(parsed - 1);
                }
            }
            pending_key.clear();
            saw_equals = false;
        } else {
            pending_key.assign(word);
        }
    };

    while (pos < text.size()) {
        const char c = text[pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            ++pos;
            continue;
        }
        if (c == '#') {
            while (pos < text.size() && text[pos] != '\n') ++pos;
            continue;
        }
        if (c == '"') {
            ++pos;
            const std::size_t start = pos;
            while (pos < text.size() && text[pos] != '"') ++pos;
            const std::string_view val = text.substr(start, pos - start);
            if (pos < text.size() && text[pos] == '"') ++pos;
            handle_word(val);
            continue;
        }
        if (c == '=') {
            if (!pending_key.empty()) saw_equals = true;
            ++pos;
            continue;
        }
        if (c == '{') {
            if (depth == 1 && saw_equals && !pending_key.empty()) {
                depth1_key = lower_ascii(pending_key);
            }
            pending_key.clear();
            saw_equals = false;
            ++depth;
            ++pos;
            continue;
        }
        if (c == '}') {
            if (depth > 0) --depth;
            if (depth < 2) depth1_key.clear();
            pending_key.clear();
            saw_equals = false;
            ++pos;
            continue;
        }
        const std::size_t start = pos;
        while (pos < text.size()) {
            const char w = text[pos];
            if (w == ' ' || w == '\t' || w == '\r' || w == '\n' || w == '=' || w == '{' || w == '}' || w == '#' ||
                w == '"') {
                break;
            }
            ++pos;
        }
        handle_word(text.substr(start, pos - start));
    }
}

}  // namespace edg::core

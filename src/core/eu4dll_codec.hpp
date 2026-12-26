#pragma once

// Pure C++20 EU4DLL double-byte Chinese escape -> UTF-8 decoder and EU4 colour
// code (§Y/§G/§R/§! or \xA7*) span parser for ImGui rendering.
// Zero Anvil or Windows dependencies so unit tests can include this directly.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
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

// Parses UTF-8 (or raw \xA7) EU4 text with colour codes into colored spans.
// Preserves '\n' inside spans so callers can wrap or split by line.
inline std::vector<ColoredSpan> parse_eu4_colored_text(std::string_view text) {
    std::vector<ColoredSpan> out;
    std::uint32_t cur_rgb = kDefaultTextRgb;
    bool cur_default = true;
    std::string buf;

    auto flush = [&]() {
        if (!buf.empty()) {
            out.push_back(ColoredSpan{std::move(buf), cur_rgb, cur_default});
            buf.clear();
        }
    };

    for (std::size_t i = 0; i < text.size();) {
        const auto b = static_cast<std::uint8_t>(text[i]);
        // UTF-8 '§' (0xC2 0xA7) + code char
        if (b == 0xC2u && i + 2 < text.size() && static_cast<std::uint8_t>(text[i + 1]) == 0xA7u) {
            flush();
            bool is_reset = false;
            const std::uint32_t rgb = eu4_colour_code_rgb(text[i + 2], is_reset);
            cur_default = is_reset;
            cur_rgb = is_reset ? kDefaultTextRgb : rgb;
            i += 3;
            continue;
        }
        // Single-byte 0xA7 + code char
        if (b == 0xA7u && i + 1 < text.size()) {
            flush();
            bool is_reset = false;
            const std::uint32_t rgb = eu4_colour_code_rgb(text[i + 1], is_reset);
            cur_default = is_reset;
            cur_rgb = is_reset ? kDefaultTextRgb : rgb;
            i += 2;
            continue;
        }
        // Strip EU4 inline icon tokens like £adm£ -> [ADM] / readable ASCII tag so no raw £ noise shows
        if (b == 0xC2u && i + 1 < text.size() && static_cast<std::uint8_t>(text[i + 1]) == 0xA3u) {
            const std::size_t close = text.find("\xC2\xA3", i + 2);
            if (close != std::string_view::npos && close > i + 2 && (close - (i + 2)) <= 24) {
                const std::string_view icon = text.substr(i + 2, close - (i + 2));
                if (icon == "adm") buf += "[ADM]";
                else if (icon == "dip") buf += "[DIP]";
                else if (icon == "mil") buf += "[MIL]";
                else if (icon == "icon_gold" || icon == "gold") buf += "¤";
                else if (icon == "yes") buf += "[v]";
                else if (icon == "no") buf += "[x]";
                else {
                    buf.push_back('[');
                    buf.append(icon);
                    buf.push_back(']');
                }
                i = close + 2;
                continue;
            }
        }
        buf.push_back(text[i]);
        ++i;
    }
    flush();
    return out;
}

}  // namespace edg::core

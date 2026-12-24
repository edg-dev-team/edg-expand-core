#pragma once

// Pure C++20 shared text, ASCII case-folding, fixed-point (x1000), colour-code,
// and UTF-8 filesystem path utilities for EDG Expand Core.
//
// Zero Anvil/Windows/EU4 dependencies so standalone module unit tests can
// include this header directly without linking the game SDK.

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

namespace edg::core {

inline constexpr std::int64_t kFixedScale = 1000;
inline constexpr std::int64_t kFixedMin32 = std::numeric_limits<std::int32_t>::min();
inline constexpr std::int64_t kFixedMax32 = std::numeric_limits<std::int32_t>::max();

struct TransparentStringHash {
    using is_transparent = void;
    std::size_t operator()(std::string_view sv) const noexcept { return std::hash<std::string_view>{}(sv); }
    std::size_t operator()(const std::string& s) const noexcept { return std::hash<std::string_view>{}(s); }
    std::size_t operator()(const char* s) const noexcept { return std::hash<std::string_view>{}(s); }
};

[[nodiscard]] inline char ascii_lower_char(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

[[nodiscard]] inline std::string ascii_lower(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const char c : s) {
        out.push_back(ascii_lower_char(c));
    }
    return out;
}

[[nodiscard]] inline bool iequals_ascii(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (ascii_lower_char(a[i]) != ascii_lower_char(b[i])) return false;
    }
    return true;
}

[[nodiscard]] inline std::string_view trim_ascii_view(std::string_view s) noexcept {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

[[nodiscard]] inline std::string trim_ascii_copy(std::string_view s) {
    return std::string(trim_ascii_view(s));
}

[[nodiscard]] inline std::optional<bool> parse_bool_literal(std::string_view raw) noexcept {
    const std::string_view s = trim_ascii_view(raw);
    if (s.empty()) return std::nullopt;
    if (iequals_ascii(s, "yes") || iequals_ascii(s, "true") || s == "1") return true;
    if (iequals_ascii(s, "no") || iequals_ascii(s, "false") || s == "0") return false;
    return std::nullopt;
}

// Parses a decimal string (e.g. "42", "-3.5", "+0.125", ".25") into exact
// fixed-point thousandths (x1000). Deterministic integer-only parsing with
// half-up rounding on the 4th fractional digit when `round_fourth_digit` is true.
[[nodiscard]] inline std::optional<std::int64_t> parse_fixed_milli(std::string_view raw,
                                                                   bool round_fourth_digit = true) noexcept {
    std::string_view s = trim_ascii_view(raw);
    if (s.empty()) return std::nullopt;

    bool neg = false;
    if (s.front() == '-') {
        neg = true;
        s.remove_prefix(1);
    } else if (s.front() == '+') {
        s.remove_prefix(1);
    }
    if (s.empty()) return std::nullopt;

    bool saw_digit = false;
    bool in_frac = false;
    std::uint64_t int_part = 0;
    std::uint64_t frac_part = 0;
    int frac_digits = 0;
    bool round_up = false;

    constexpr std::uint64_t kMaxInt = 9000000000000000ULL;

    for (const char c : s) {
        if (c == '.') {
            if (in_frac) return std::nullopt;
            in_frac = true;
            continue;
        }
        if (c < '0' || c > '9') return std::nullopt;
        saw_digit = true;
        const std::uint64_t d = static_cast<std::uint64_t>(c - '0');
        if (!in_frac) {
            if (int_part > kMaxInt / 10) return std::nullopt;
            int_part = int_part * 10 + d;
        } else {
            if (frac_digits < 3) {
                frac_part = frac_part * 10 + d;
                ++frac_digits;
            } else if (frac_digits == 3) {
                if (round_fourth_digit && d >= 5) round_up = true;
                ++frac_digits;
            }
        }
    }
    if (!saw_digit) return std::nullopt;

    while (frac_digits < 3) {
        frac_part *= 10;
        ++frac_digits;
    }
    if (round_up) {
        ++frac_part;
    }

    if (int_part > (static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) - frac_part) / kFixedScale) {
        return std::nullopt;
    }
    const std::int64_t mag = static_cast<std::int64_t>(int_part * kFixedScale + frac_part);
    return neg ? -mag : mag;
}

// Formats fixed-point x1000 deterministically (e.g. 45000 -> "+45", -12500 -> "-12.5").
[[nodiscard]] inline std::string format_fixed_milli(std::int64_t milli, bool show_plus = false,
                                                    bool trim_trailing_zeros = true) {
    std::string out;
    std::uint64_t mag = 0;
    if (milli < 0) {
        out.push_back('-');
        mag = static_cast<std::uint64_t>(-(milli + 1)) + 1ULL;
    } else {
        if (show_plus && milli > 0) out.push_back('+');
        mag = static_cast<std::uint64_t>(milli);
    }

    const std::uint64_t whole = mag / 1000ULL;
    const std::uint64_t frac = mag % 1000ULL;
    out += std::to_string(whole);

    if (frac != 0 || !trim_trailing_zeros) {
        char buf[4];
        buf[0] = static_cast<char>('0' + (frac / 100ULL) % 10ULL);
        buf[1] = static_cast<char>('0' + (frac / 10ULL) % 10ULL);
        buf[2] = static_cast<char>('0' + (frac % 10ULL));
        buf[3] = '\0';
        int len = 3;
        if (trim_trailing_zeros) {
            while (len > 0 && buf[len - 1] == '0') --len;
        }
        if (len > 0) {
            out.push_back('.');
            out.append(buf, static_cast<std::size_t>(len));
        }
    }
    return out;
}

// Strips EU4 colour escape sequences (both single-byte 0xA7 X and UTF-8 0xC2 0xA7 X).
[[nodiscard]] inline std::string strip_eu4_colour_codes(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (std::size_t i = 0; i < sv.size(); ++i) {
        const unsigned char b = static_cast<unsigned char>(sv[i]);
        if (b == 0xA7) {
            if (i + 1 < sv.size()) ++i;
            continue;
        }
        if (b == 0xC2 && i + 1 < sv.size() && static_cast<unsigned char>(sv[i + 1]) == 0xA7) {
            i += (i + 2 < sv.size()) ? 2 : 1;
            continue;
        }
        out.push_back(sv[i]);
    }
    return out;
}

[[nodiscard]] inline std::filesystem::path path_from_utf8(std::string_view utf8) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

[[nodiscard]] inline std::string utf8_from_path(const std::filesystem::path& p, bool generic = true) {
    const std::u8string u8 = generic ? p.generic_u8string() : p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

}  // namespace edg::core

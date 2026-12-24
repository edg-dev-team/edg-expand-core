#pragma once

// Shared runtime language detection (Anvil panel + Mei UTF-8) and native EU4
// localisation helpers for EDG Expand Core.

#include <anvil/anvil.hpp>
#include <anvil/anvil_panel.h>

#include "core/game_bridge.hpp"
#include "core/text_utils.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>

namespace edg::core {

struct MeiTextService {
    std::uint32_t size;
    int (*game_text_utf8)(void);
};

// Returns true if Anvil's UI language is Chinese (zh*).
// When `panels` is null, looks up AnvilPanelService via anvil::Host{}.
inline bool is_chinese_ui_language(const AnvilPanelService* panels = nullptr,
                                   bool fallback_when_unavailable = false) noexcept {
    try {
        if (panels == nullptr) {
            panels = anvil::Host{}.service<AnvilPanelService>(ANVIL_PANEL_SERVICE, ANVIL_PANEL_SERVICE_VERSION);
        }
        if (panels == nullptr || !ANVIL_PANEL_HAS(panels, language) || panels->language == nullptr) {
            return fallback_when_unavailable;
        }
        const char* code = panels->language();
        return code != nullptr && std::strncmp(code, "zh", 2) == 0;
    } catch (...) {
        return fallback_when_unavailable;
    }
}

// Returns true when Mei (UTF-8 CJK text plugin) is active and game strings are UTF-8.
inline bool game_text_is_utf8() noexcept {
    try {
        const auto* mei = anvil::Host{}.service<MeiTextService>("mei.text", 1);
        if (mei == nullptr ||
            mei->size < offsetof(MeiTextService, game_text_utf8) + sizeof(mei->game_text_utf8) ||
            mei->game_text_utf8 == nullptr) {
            return false;
        }
        return mei->game_text_utf8() != 0;
    } catch (...) {
        return false;
    }
}

// Safe check for emitting Chinese directly into EU4 game text (tooltips/descriptions):
// requires both Chinese UI language and Mei UTF-8 support so non-CJK fonts never mojibake.
inline bool should_use_zh_game_text() noexcept {
    return is_chinese_ui_language(nullptr, false) && game_text_is_utf8();
}

// Localizes a key via EU4's native localisation table. Returns empty string on failure.
inline std::string localise_key_or_empty(const char* key) {
    if (key == nullptr || key[0] == '\0') return {};
    GameString out;
    if (!call_localise_text_seh(out.raw(), key)) return {};
    return out.to_string();
}

// Localizes a key only when game text is UTF-8 (Mei active); returns std::nullopt if
// missing/unlocalized or if game text is not UTF-8. Optionally strips EU4 colour codes.
inline std::optional<std::string> try_localise_utf8(const char* key, bool strip_colours = false) {
    if (key == nullptr || key[0] == '\0' || !game_text_is_utf8()) return std::nullopt;
    auto text = try_localise_key(key);
    if (!text.has_value()) return std::nullopt;
    if (strip_colours) {
        return strip_eu4_colour_codes(*text);
    }
    return text;
}

}  // namespace edg::core

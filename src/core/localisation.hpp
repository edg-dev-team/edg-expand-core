#pragma once

// Shared runtime language detection (Anvil panel + Mei UTF-8) and native EU4
// localisation helpers for EDG Expand Core.

#include <anvil/anvil.hpp>
#include <anvil/anvil_panel.h>

#include "core/game_bridge.hpp"
#include "core/text_utils.hpp"
#include "core/ui_i18n.hpp"
#include "ui_i18n.gen.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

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

// Returns Anvil UI language code (e.g. "zh-Hans", "en", "fr"), or "zh-Hans" / "en" fallback.
inline std::string current_ui_language_code(const AnvilPanelService* panels = nullptr,
                                            bool default_zh_when_unavailable = true) {
    try {
        if (panels == nullptr) {
            panels = anvil::Host{}.service<AnvilPanelService>(ANVIL_PANEL_SERVICE, ANVIL_PANEL_SERVICE_VERSION);
        }
        if (panels != nullptr && ANVIL_PANEL_HAS(panels, language) && panels->language != nullptr) {
            if (const char* code = panels->language(); code != nullptr && *code != '\0') {
                return std::string(code);
            }
        }
    } catch (...) {
    }
    return default_zh_when_unavailable ? "zh-Hans" : "en";
}

// Returns the directory containing edg_expand_core.dll (where `i18n/*.toml` is staged).
inline std::filesystem::path plugin_dll_directory() {
    HMODULE mod = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&plugin_dll_directory), &mod) ||
        mod == nullptr) {
        return {};
    }
    wchar_t buf[MAX_PATH * 4]{};
    const DWORD len = GetModuleFileNameW(mod, buf, static_cast<DWORD>(std::size(buf)));
    if (len == 0 || len >= std::size(buf)) return {};
    return std::filesystem::path(buf, buf + len).parent_path();
}

// Shared runtime manager for external `i18n/<lang>.toml` + baked-in `ui_i18n.gen.hpp` fallbacks.
// Safe for live hot-reload from disk without restarting EU4 or recompiling the DLL.
class PluginUiI18n {
public:
    PluginUiI18n() {
        for (const auto& e : i18n_gen::kBakedEntries) {
            store_.set_baked(e.key, e.en, e.zh_hans);
        }
    }

    void reload(const AnvilPanelService* panels = nullptr, bool default_zh_when_unavailable = true) {
        const std::string lang = current_ui_language_code(panels, default_zh_when_unavailable);
        const std::filesystem::path i18n_dir = plugin_dll_directory() / L"i18n";

        auto read_file_utf8 = [](const std::filesystem::path& p, std::string& out) -> bool {
            std::error_code ec;
            if (!std::filesystem::is_regular_file(p, ec)) return false;
            const auto sz = std::filesystem::file_size(p, ec);
            if (ec || sz == 0 || sz > 4u * 1024u * 1024u) return false;
            std::ifstream in(p, std::ios::binary);
            if (!in) return false;
            std::ostringstream ss;
            ss << in.rdbuf();
            out = ss.str();
            return !out.empty();
        };

        std::lock_guard lock(mutex_);
        loaded_lang_ = lang;
        prefer_zh_ = (lang.size() >= 2 && lang[0] == 'z' && lang[1] == 'h');
        store_.clear_external();

        std::string en_text;
        if (read_file_utf8(i18n_dir / L"en.toml", en_text)) {
            store_.load_external_en(en_text);
        }

        if (lang != "en") {
            std::string lang_text;
            const std::filesystem::path exact = i18n_dir / path_from_utf8(lang + ".toml");
            if (read_file_utf8(exact, lang_text)) {
                store_.load_external_lang(lang_text);
            } else if (prefer_zh_ && read_file_utf8(i18n_dir / L"zh-Hans.toml", lang_text)) {
                store_.load_external_lang(lang_text);
            }
        }
        initialized_ = true;
    }

    void ensure_loaded(const AnvilPanelService* panels = nullptr, bool default_zh_when_unavailable = true) {
        const std::string lang = current_ui_language_code(panels, default_zh_when_unavailable);
        {
            std::lock_guard lock(mutex_);
            if (initialized_ && loaded_lang_ == lang) return;
        }
        reload(panels, default_zh_when_unavailable);
    }

    std::string lookup(std::string_view key, const AnvilPanelService* panels = nullptr,
                       bool default_zh_when_unavailable = true) {
        ensure_loaded(panels, default_zh_when_unavailable);
        std::lock_guard lock(mutex_);
        return store_.lookup(key, prefer_zh_);
    }

private:
    std::mutex mutex_;
    UiI18nStore store_;
    std::string loaded_lang_;
    bool prefer_zh_ = true;
    bool initialized_ = false;
};

inline PluginUiI18n& plugin_ui_i18n() {
    static PluginUiI18n inst;
    return inst;
}

}  // namespace edg::core

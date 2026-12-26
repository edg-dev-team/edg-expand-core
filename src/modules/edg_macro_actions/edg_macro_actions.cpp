#include "modules/edg_macro_actions/module.hpp"

#include "core/command_bridge.hpp"
#include "core/eu4dll_codec.hpp"
#include "core/game_bridge.hpp"
#include "core/game_layout.hpp"
#include "core/localisation.hpp"
#include "core/text_utils.hpp"
#include "modules/edg_macro_actions/dsl_parser.hpp"
#include "modules/edg_macro_actions/imgui_backend.hpp"
#include "modules/edg_macro_actions/shared_state.hpp"
#include "modules/edg_macro_actions/table_model.hpp"
#include "settings.gen.hpp"
#include "symbols.gen.hpp"

#include <anvil/anvil.hpp>
#include <anvil/anvil_game.h>
#include <anvil/anvil_input.h>
#include <anvil/anvil_map.h>
#include <anvil/anvil_modset.h>
#include <anvil/anvil_panel.h>
#include <anvil/anvil_script.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace edg::macro_actions {

namespace detail {

SharedState& shared() noexcept {
    static SharedState s;
    return s;
}

}  // namespace detail

namespace {

using namespace edg::core;
using namespace edg_macro;
using detail::RenderSnapshot;
using detail::SharedState;
using detail::UiActionMeta;
using detail::UiIntent;
using detail::UiIntentKind;
using detail::UiPageMeta;
using detail::UiQuickFilterMeta;
using detail::UiTierMeta;
using detail::UiToolbarMeta;
using detail::UiTooltipData;

// ---- Services & handles -----------------------------------------------------

anvil::Host g_host{};
const AnvilGameService* g_game = nullptr;
const AnvilGameWorldService* g_world = nullptr;
const AnvilMapModesService* g_map = nullptr;
const AnvilScriptTriggersService* g_triggers = nullptr;
const AnvilPanelService* g_panels = nullptr;
const AnvilInputService* g_input = nullptr;

const AnvilMapMode* g_brush_mode = nullptr;
AnvilInputBinding* g_hotkey_binding = nullptr;

anvil::HookOf<sym::province_selection_select> g_hook_prov_select;
void* g_last_selection_obj = nullptr;
thread_local bool g_bypass_select_hook = false;

bool g_game_ready = false;
bool g_mod_folders_read = false;
std::vector<std::filesystem::path> g_mod_folders;

// Compiled runtime structures per page
struct CompiledPage {
    MacroPageDef def;
    AnvilScriptTrigger* country_trig = nullptr;
    AnvilScriptTrigger* province_trig = nullptr;
    std::vector<AnvilScriptTrigger*> quick_filter_trigs;
    std::string selected_tier_id;
};

std::vector<CompiledPage> g_pages;
std::string g_selected_page_id;

// Map paint armed state (main thread owns strings; shared().map_paint_armed mirrors active flag)
struct ArmedPaint {
    bool active = false;
    std::string page_id;
    std::string action_id;
    std::string tier_id;
    std::uint32_t color = 0x32D258u;
    std::vector<ActionAvailability> prov_avail_cache;
};
ArmedPaint g_paint;

BatchDispatcher g_batch;

// Refresh timing
std::uint64_t g_snapshot_version = 0;
std::chrono::steady_clock::time_point g_last_refresh{};
int g_dirty_frames = 0;
std::string g_last_status_banner;

// Localisation cache (cleared on session change / reload)
std::unordered_map<std::string, std::string> g_loc_utf8_cache;

// Lazily-built EU4 interface/*.gfx sprite index, common/tradegoods & common/religions frame indices (main thread only)
bool g_gfx_index_loaded = false;
std::unordered_map<std::string, GfxSpriteEntry> g_gfx_sprites;
bool g_tradegoods_loaded = false;
std::unordered_map<std::string, std::int32_t> g_tradegood_frames;
bool g_religions_loaded = false;
std::unordered_map<std::string, std::int32_t> g_religion_frames;

bool physfs_read_file_bytes(const char* vfs_path, std::vector<std::uint8_t>& out) {
    out.clear();
    if (vfs_path == nullptr || *vfs_path == '\0') return false;
    auto open_read = g_host.function(sym::physfs_open_read);
    auto file_len = g_host.function(sym::physfs_file_length);
    auto read_bytes = g_host.function(sym::physfs_read_bytes);
    auto close_fn = g_host.function(sym::physfs_close);
    if (!open_read || !file_len || !read_bytes || !close_fn) return false;

    void* fh = open_read(vfs_path);
    if (fh == nullptr) return false;

    const std::int64_t len = file_len(fh);
    if (len <= 0 || len > 16 * 1024 * 1024) {
        close_fn(fh);
        return false;
    }
    out.resize(static_cast<std::size_t>(len));
    const std::int64_t got = read_bytes(fh, out.data(), static_cast<std::uint64_t>(len));
    close_fn(fh);
    if (got != len) {
        out.clear();
        return false;
    }
    return true;
}

void scan_gfx_dir_physfs(const std::string& dir, int depth) {
    auto enum_fn = g_host.function(sym::physfs_enumerate_files);
    auto free_fn = g_host.function(sym::physfs_free_list);
    if (!enum_fn || !free_fn) return;

    char** list = enum_fn(dir.c_str());
    if (list == nullptr) return;

    std::vector<std::string> gfx_files;
    std::vector<std::string> subdirs;
    for (char** p = list; *p != nullptr; ++p) {
        const std::string name(*p);
        if (name.empty()) continue;
        const std::string low = ascii_lower(name);
        if (low.size() >= 4 && low.ends_with(".gfx")) {
            gfx_files.push_back(name);
        } else if (depth == 0 && low != "assets" && name.find('.') == std::string::npos) {
            subdirs.push_back(name);
        }
    }
    free_fn(list);

    std::sort(gfx_files.begin(), gfx_files.end(), [](const std::string& a, const std::string& b) {
        return ascii_lower(a) < ascii_lower(b);
    });

    std::vector<std::uint8_t> bytes;
    for (const auto& f : gfx_files) {
        const std::string full = dir + "/" + f;
        if (physfs_read_file_bytes(full.c_str(), bytes) && !bytes.empty()) {
            const std::string_view sv(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            parse_gfx_sprites(sv, g_gfx_sprites);
        }
    }

    if (depth == 0) {
        std::sort(subdirs.begin(), subdirs.end(), [](const std::string& a, const std::string& b) {
            return ascii_lower(a) < ascii_lower(b);
        });
        for (const auto& sd : subdirs) {
            scan_gfx_dir_physfs(dir + "/" + sd, depth + 1);
        }
    }
}

void ensure_gfx_sprite_index_loaded() {
    if (g_gfx_index_loaded || !g_game_ready) return;
    g_gfx_index_loaded = true;
    g_gfx_sprites.clear();
    scan_gfx_dir_physfs("interface", 0);
    if (detail::shared().debug_log.load(std::memory_order_relaxed)) {
        g_host.info("edg_macro_actions: indexed {} interface/*.gfx sprite definitions for inline icons",
                    g_gfx_sprites.size());
    }
}

void ensure_tradegoods_index_loaded() {
    if (g_tradegoods_loaded || !g_game_ready) return;
    g_tradegoods_loaded = true;
    g_tradegood_frames.clear();
    auto enum_fn = g_host.function(sym::physfs_enumerate_files);
    auto free_fn = g_host.function(sym::physfs_free_list);
    if (!enum_fn || !free_fn) return;

    char** list = enum_fn("common/tradegoods");
    if (list == nullptr) return;
    std::vector<std::string> files;
    for (char** p = list; *p != nullptr; ++p) {
        const std::string name(*p);
        const std::string low = ascii_lower(name);
        if (low.size() >= 4 && low.ends_with(".txt")) files.push_back(name);
    }
    free_fn(list);
    std::sort(files.begin(), files.end(), [](const std::string& a, const std::string& b) {
        return ascii_lower(a) < ascii_lower(b);
    });

    std::int32_t next_idx = 0;
    std::vector<std::uint8_t> bytes;
    for (const auto& f : files) {
        const std::string full = "common/tradegoods/" + f;
        if (physfs_read_file_bytes(full.c_str(), bytes) && !bytes.empty()) {
            const std::string_view sv(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            parse_tradegoods_order(sv, g_tradegood_frames, next_idx);
        }
    }
    if (detail::shared().debug_log.load(std::memory_order_relaxed)) {
        g_host.info("edg_macro_actions: indexed {} trade goods for GFX_resource_icon_small", g_tradegood_frames.size());
    }
}

void ensure_religions_index_loaded() {
    if (g_religions_loaded || !g_game_ready) return;
    g_religions_loaded = true;
    g_religion_frames.clear();
    auto enum_fn = g_host.function(sym::physfs_enumerate_files);
    auto free_fn = g_host.function(sym::physfs_free_list);
    if (!enum_fn || !free_fn) return;

    char** list = enum_fn("common/religions");
    if (list == nullptr) return;
    std::vector<std::string> files;
    for (char** p = list; *p != nullptr; ++p) {
        const std::string name(*p);
        const std::string low = ascii_lower(name);
        if (low.size() >= 4 && low.ends_with(".txt")) files.push_back(name);
    }
    free_fn(list);
    std::sort(files.begin(), files.end(), [](const std::string& a, const std::string& b) {
        return ascii_lower(a) < ascii_lower(b);
    });

    std::vector<std::uint8_t> bytes;
    for (const auto& f : files) {
        const std::string full = "common/religions/" + f;
        if (physfs_read_file_bytes(full.c_str(), bytes) && !bytes.empty()) {
            const std::string_view sv(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            parse_religions_icons(sv, g_religion_frames);
        }
    }
    if (detail::shared().debug_log.load(std::memory_order_relaxed)) {
        g_host.info("edg_macro_actions: indexed {} religions for GFX_icon_religion_small", g_religion_frames.size());
    }
}

std::string default_column_icon(const MacroColumnSpec& col) {
    if (!col.icon.empty()) return col.icon;
    switch (col.kind) {
        case MacroColumnKind::TradeGood: return "GFX_sort_goods";
        case MacroColumnKind::BaseTax: return "GFX_sort_macro_tax";
        case MacroColumnKind::BaseProduction: return "GFX_sort_macro_production";
        case MacroColumnKind::BaseManpower: return "GFX_sort_macro_manpower";
        case MacroColumnKind::Development: return "GFX_sort_total_s";
        case MacroColumnKind::Autonomy: return "GFX_sort_autonomy_s";
        case MacroColumnKind::Devastation: return "GFX_sort_state_devastation";
        case MacroColumnKind::Core: return "GFX_sort_state_core";
        case MacroColumnKind::Religion: return "GFX_sort_state_religion";
        default: return {};
    }
}

std::string default_header_stat_icon(const MacroHeaderStat& hs) {
    if (!hs.icon.empty()) return hs.icon;
    const std::string low = ascii_lower(trim_ascii_view(hs.source));
    if (low == "adm_power" || low == "adm") return "GFX_text_adm";
    if (low == "dip_power" || low == "dip") return "GFX_text_dip";
    if (low == "mil_power" || low == "mil") return "GFX_text_mil";
    if (low == "treasury" || low == "ducats" || low == "gold") return "GFX_icon_font_gold";
    if (low == "manpower") return "GFX_text_icon_manpower_in_text";
    return {};
}

bool read_texture_with_ext_fallback(const std::string& vfs_path, std::vector<std::uint8_t>& out) {
    if (physfs_read_file_bytes(vfs_path.c_str(), out)) return true;
    // EU4's texticons.gfx often specifies legacy ".tga" paths whose shipped file is ".dds" (and vice versa).
    if (vfs_path.size() > 4) {
        const std::string low_ext = ascii_lower(std::string_view(vfs_path).substr(vfs_path.size() - 4));
        if (low_ext == ".tga") {
            const std::string alt = vfs_path.substr(0, vfs_path.size() - 4) + ".dds";
            if (physfs_read_file_bytes(alt.c_str(), out)) return true;
        } else if (low_ext == ".dds") {
            const std::string alt = vfs_path.substr(0, vfs_path.size() - 4) + ".tga";
            if (physfs_read_file_bytes(alt.c_str(), out)) return true;
        }
    }
    return false;
}

void ensure_icon_decoded_main_thread(std::string_view icon_name) {
    if (icon_name.empty()) return;
    const std::string key = ascii_lower(icon_name);
    SharedState& s = detail::shared();
    if (s.has_decoded_icon(key)) return;

    ensure_gfx_sprite_index_loaded();
    detail::DecodedIconAsset asset{};

    if (const GfxSpriteEntry* sp = resolve_eu4_text_icon_sprite(g_gfx_sprites, key)) {
        std::vector<std::uint8_t> bytes;
        if (read_texture_with_ext_fallback(sp->texture_path, bytes)) {
            std::string dec_err;
            if (decode_image(bytes.data(), bytes.size(), asset.image, dec_err) && asset.image.valid()) {
                asset.num_frames = std::max<std::int32_t>(1, sp->num_frames);
                asset.found = true;
            }
        }
    }

    s.store_decoded_icon(key, std::move(asset));
}

void predecode_rich_text_icons(std::string_view utf8_text) {
    if (utf8_text.empty()) return;
    const auto tokens = parse_eu4_rich_text(utf8_text);
    for (const auto& tok : tokens) {
        if (tok.is_icon) {
            ensure_icon_decoded_main_thread(tok.text);
        }
    }
}

// ---- Helpers ----------------------------------------------------------------

bool is_zh_ui() noexcept {
    return is_chinese_ui_language(g_panels, true);
}

bool valid_tag(const AnvilGameTag& t) noexcept {
    return t.text[0] != '\0' && t.text[0] != '-' && t.text[1] != '\0' && t.text[2] != '\0';
}

std::string decode_game_utf8(std::string_view raw) {
    return decode_game_text_to_utf8(raw, game_text_is_utf8());
}

std::string loc_utf8_key_only(std::string_view key) {
    if (key.empty()) return {};
    const std::string k(key);
    if (const auto it = g_loc_utf8_cache.find(k); it != g_loc_utf8_cache.end()) {
        return it->second;
    }
    std::string resolved;
    if (g_world != nullptr && ANVIL_GAME_WORLD_HAS(g_world, localised) &&
        detail::shared().in_session.load(std::memory_order_acquire)) {
        std::array<char, 512> buf{};
        std::uint32_t len = 0;
        if (g_world->localised(k.c_str(), buf.data(), static_cast<std::uint32_t>(buf.size()), &len) == ANVIL_OK &&
            len > 0) {
            const std::size_t n = std::min<std::size_t>(len, buf.size() - 1);
            resolved = decode_game_utf8(std::string_view(buf.data(), n));
        }
    }
    if (resolved.empty()) {
        if (auto native = try_localise_key(k.c_str())) {
            resolved = decode_game_utf8(*native);
        }
    }
    g_loc_utf8_cache.emplace(k, resolved);
    return resolved;
}

std::string loc_utf8(std::string_view key, std::string_view zh_fallback, std::string_view en_fallback) {
    if (const std::string resolved = loc_utf8_key_only(key); !resolved.empty()) {
        return resolved;
    }
    if (is_zh_ui() && !zh_fallback.empty()) return std::string(zh_fallback);
    if (!en_fallback.empty()) return std::string(en_fallback);
    return std::string(key);
}

// 3-tier UI localization lookup:
//   1. EU4 `.yml` override (`EDG_UI_<SECTION>_<KEY>`)
//   2. External plugin `i18n/<lang>.toml` (hot-reloadable without recompiling)
//   3. Baked-in build-time fallback from `ui_i18n.gen.hpp`
std::string ui_tr(std::string_view i18n_id) {
    const std::string yml_key = yml_key_for_i18n_id(i18n_id);
    if (const std::string from_yml = loc_utf8_key_only(yml_key); !from_yml.empty()) {
        return from_yml;
    }
    return plugin_ui_i18n().lookup(i18n_id, g_panels, true);
}

detail::UiTextTable build_ui_text_table() {
    detail::UiTextTable t;
    t.window_title = ui_tr(i18n_key::macro_window_title);
    t.toggle_pill = ui_tr(i18n_key::macro_toggle_pill);
    t.toggle_pill_tooltip = ui_tr(i18n_key::macro_toggle_pill_tooltip);
    t.btn_refresh = ui_tr(i18n_key::macro_btn_refresh);
    t.btn_reload = ui_tr(i18n_key::macro_btn_reload);
    t.btn_reload_external = ui_tr(i18n_key::macro_btn_reload_external);
    t.stats_summary = ui_tr(i18n_key::macro_stats_summary);
    t.empty_no_configs = ui_tr(i18n_key::macro_empty_no_configs);
    t.empty_potential_unmet = ui_tr(i18n_key::macro_empty_potential_unmet);
    t.batch_tier_label = ui_tr(i18n_key::macro_batch_tier_label);
    t.map_paint_label = ui_tr(i18n_key::macro_map_paint_label);
    t.map_paint_off = ui_tr(i18n_key::macro_map_paint_off);
    t.map_paint_arm_tooltip = ui_tr(i18n_key::macro_map_paint_arm_tooltip);
    t.batch_checked_label = ui_tr(i18n_key::macro_batch_checked_label);
    t.batch_filtered_label = ui_tr(i18n_key::macro_batch_filtered_label);
    t.batch_btn_tooltip = ui_tr(i18n_key::macro_batch_btn_tooltip);
    t.batch_progress = ui_tr(i18n_key::macro_batch_progress);
    t.btn_stop_batch = ui_tr(i18n_key::macro_btn_stop_batch);
    t.hud_paint_armed = ui_tr(i18n_key::macro_hud_paint_armed);
    t.hud_paint_hint = ui_tr(i18n_key::macro_hud_paint_hint);
    t.hud_paint_exit = ui_tr(i18n_key::macro_hud_paint_exit);
    t.search_hint = ui_tr(i18n_key::macro_search_hint);
    t.all_areas = ui_tr(i18n_key::macro_all_areas);
    t.all_goods = ui_tr(i18n_key::macro_all_goods);
    t.goods_selected_summary = ui_tr(i18n_key::macro_goods_selected_summary);
    t.goods_select_all = ui_tr(i18n_key::macro_goods_select_all);
    t.goods_clear = ui_tr(i18n_key::macro_goods_clear);
    t.goods_empty = ui_tr(i18n_key::macro_goods_empty);
    t.only_ready = ui_tr(i18n_key::macro_only_ready);
    t.btn_check_visible = ui_tr(i18n_key::macro_btn_check_visible);
    t.btn_clear_checks = ui_tr(i18n_key::macro_btn_clear_checks);
    t.checked_count = ui_tr(i18n_key::macro_checked_count);
    t.col_actions = ui_tr(i18n_key::macro_col_actions);
    t.core_full = ui_tr(i18n_key::macro_core_full);
    t.core_terr = ui_tr(i18n_key::macro_core_terr);
    t.core_none = ui_tr(i18n_key::macro_core_none);
    t.province_row_tooltip = ui_tr(i18n_key::macro_province_row_tooltip);
    t.status_ready = ui_tr(i18n_key::macro_status_ready);
    t.status_blocked = ui_tr(i18n_key::macro_status_blocked);
    t.status_ineligible = ui_tr(i18n_key::macro_status_ineligible);
    t.tooltip_loading = ui_tr(i18n_key::macro_tooltip_loading);
    return t;
}

std::string world_province_name_utf8(std::int32_t pid) {
    if (g_world == nullptr || pid <= 0) return "#" + std::to_string(pid);
    std::array<char, 256> buf{};
    std::uint32_t len = 0;
    if (g_world->province_name(pid, buf.data(), static_cast<std::uint32_t>(buf.size()), &len) == ANVIL_OK && len > 0) {
        return decode_game_utf8(std::string_view(buf.data(), std::min<std::size_t>(len, buf.size() - 1)));
    }
    return "#" + std::to_string(pid);
}

std::string world_province_key_str(std::int32_t pid, std::uint32_t key_kind) {
    if (g_world == nullptr || !ANVIL_GAME_WORLD_HAS(g_world, province_key) || pid <= 0) return {};
    std::array<char, 128> buf{};
    std::uint32_t len = 0;
    if (g_world->province_key(pid, key_kind, buf.data(), static_cast<std::uint32_t>(buf.size()), &len) == ANVIL_OK &&
        len > 0) {
        return std::string(buf.data(), std::min<std::size_t>(len, buf.size() - 1));
    }
    return {};
}

AnvilScriptTrigger* compile_trigger_safe(const std::string& text, const std::string& src_name) {
    if (g_triggers == nullptr || !g_game_ready || trim_ascii_view(text).empty()) return nullptr;
    std::string clean_src = src_name;
    for (char& c : clean_src) {
        if (c < 0x20 || c > 0x7E) c = '?';
    }
    AnvilScriptTrigger* out = nullptr;
    const AnvilResult r = g_triggers->compile(g_host.self(), text.c_str(), clean_src.c_str(), &out);
    if (r != ANVIL_OK || out == nullptr) {
        g_host.warn("edg_macro_actions: trigger compile failed ({}): err {}", clean_src, static_cast<int>(r));
        return nullptr;
    }
    const std::uint32_t resolved_nodes = post_read_compiled_trigger_seh(out);
    if (detail::shared().debug_log.load(std::memory_order_relaxed)) {
        g_host.info("edg_macro_actions: compiled trigger '{}' (PostRead visited {} child node(s))",
                    clean_src, resolved_nodes);
    }
    return out;
}

void release_trigger_safe(AnvilScriptTrigger*& t) noexcept {
    if (t != nullptr && g_triggers != nullptr) {
        g_triggers->release(g_host.self(), t);
    }
    t = nullptr;
}

bool eval_country_trigger(const AnvilScriptTrigger* trig, const AnvilGameTag& tag) noexcept {
    if (trig == nullptr) return true;
    if (g_triggers == nullptr || !valid_tag(tag)) return false;
    AnvilScriptTriggerScope sc{};
    sc.size = sizeof(sc);
    std::memcpy(sc.country, tag.text, 3);
    // Leave sc.root empty so anvil-script constructs a direct root country scope
    // (THIS == ROOT == country) per script-triggers-v1 section 4.
    std::uint32_t out = 0;
    const AnvilResult r = g_triggers->evaluate(g_host.self(), trig, &sc, &out);
    return r == ANVIL_OK && out != 0;
}

bool eval_province_trigger(const AnvilScriptTrigger* trig, std::int32_t pid, const AnvilGameTag& root) noexcept {
    if (trig == nullptr) return true;
    if (g_triggers == nullptr || pid <= 0) return false;
    AnvilScriptTriggerScope sc{};
    sc.size = sizeof(sc);
    sc.province = pid;
    if (valid_tag(root)) std::memcpy(sc.root, root.text, 3);
    std::uint32_t out = 0;
    return g_triggers->evaluate(g_host.self(), trig, &sc, &out) == ANVIL_OK && out != 0;
}

std::string default_column_header(const MacroColumnSpec& col) {
    if (!col.label_key.empty() || !col.label.empty()) {
        return loc_utf8(col.label_key, col.label, col.label);
    }
    switch (col.kind) {
        case MacroColumnKind::Province: return ui_tr(i18n_key::macro_col_province);
        case MacroColumnKind::Area: return ui_tr(i18n_key::macro_col_area);
        case MacroColumnKind::TradeGood: return ui_tr(i18n_key::macro_col_trade_good);
        case MacroColumnKind::BaseTax: return ui_tr(i18n_key::macro_col_base_tax);
        case MacroColumnKind::BaseProduction: return ui_tr(i18n_key::macro_col_base_production);
        case MacroColumnKind::BaseManpower: return ui_tr(i18n_key::macro_col_base_manpower);
        case MacroColumnKind::Development: return ui_tr(i18n_key::macro_col_development);
        case MacroColumnKind::Autonomy: return ui_tr(i18n_key::macro_col_autonomy);
        case MacroColumnKind::Devastation: return ui_tr(i18n_key::macro_col_devastation);
        case MacroColumnKind::Core: return ui_tr(i18n_key::macro_col_core);
        case MacroColumnKind::Religion: return ui_tr(i18n_key::macro_col_religion);
        case MacroColumnKind::Culture: return ui_tr(i18n_key::macro_col_culture);
        case MacroColumnKind::Owner: return ui_tr(i18n_key::macro_col_owner);
        case MacroColumnKind::ProvinceVar: return col.key;
    }
    return "Col";
}

// ---- Mod DSL loading & trigger compilation ----------------------------------

void read_enabled_mod_folders() {
    if (g_mod_folders_read) return;
    g_mod_folders_read = true;
    const anvil::Host host;
    const auto modset = host.service_table<AnvilModsetService>(ANVIL_MODSET_SERVICE, ANVIL_MODSET_SERVICE_VERSION);
    if (!modset.has(&AnvilModsetService::folder)) return;
    const std::uint32_t count = modset.call(&AnvilModsetService::count);
    for (std::uint32_t i = 0; i < count; ++i) {
        const char* folder = nullptr;
        if (modset.call(&AnvilModsetService::folder, i, &folder) == ANVIL_OK && folder != nullptr && *folder != '\0') {
            g_mod_folders.push_back(path_from_utf8(folder));
        }
    }
}

void release_all_pages() {
    for (auto& p : g_pages) {
        release_trigger_safe(p.country_trig);
        release_trigger_safe(p.province_trig);
        for (auto*& qt : p.quick_filter_trigs) release_trigger_safe(qt);
        p.quick_filter_trigs.clear();
    }
    g_pages.clear();
}

void reload_macro_configs() {
    read_enabled_mod_folders();

    // Preserve previous selected tier per page id
    std::unordered_map<std::string, std::string> prev_tiers;
    for (const auto& p : g_pages) prev_tiers[p.def.id] = p.selected_tier_id;

    release_all_pages();
    g_loc_utf8_cache.clear();

    const std::string cfg_folder_name = trim_ascii_copy(cfg::macro_actions_config_dir.get());
    const std::string subdir = cfg_folder_name.empty() ? std::string("edg_macro_actions") : cfg_folder_name;

    // Later enabled mod overrides earlier mod's file with same lowercase filename.
    std::map<std::string, std::filesystem::path> by_name;
    for (const auto& mod_dir : g_mod_folders) {
        const std::filesystem::path dir = mod_dir / path_from_utf8(subdir);
        std::error_code ec;
        if (!std::filesystem::is_directory(dir, ec)) continue;
        for (const auto& de : std::filesystem::directory_iterator(dir, ec)) {
            if (!de.is_regular_file(ec)) continue;
            const auto fp = de.path();
            if (ascii_lower(utf8_from_path(fp.extension())) != ".txt") continue;
            by_name[ascii_lower(utf8_from_path(fp.filename()))] = fp;
        }
    }

    std::vector<MacroPageDef> parsed;
    std::vector<std::string> warnings;
    for (const auto& [fname, fpath] : by_name) {
        std::error_code ec;
        const auto sz = std::filesystem::file_size(fpath, ec);
        if (ec || sz > 2u * 1024u * 1024u) continue;
        std::ifstream in(fpath, std::ios::binary);
        std::ostringstream ss;
        ss << in.rdbuf();
        parse_macro_config(ss.str(), fname, parsed, warnings);
    }
    sort_macro_pages(parsed);

    const anvil::Host host;
    for (const auto& w : warnings) host.warn("edg_macro_actions: {}", w);

    g_pages.reserve(parsed.size());
    for (auto& def : parsed) {
        CompiledPage cp;
        cp.def = std::move(def);
        if (g_game_ready) {
            if (!cp.def.country_potential.empty()) {
                cp.country_trig = compile_trigger_safe(cp.def.country_potential, "edg_macro:country:" + cp.def.id);
            }
            if (!cp.def.province_potential.empty()) {
                cp.province_trig = compile_trigger_safe(cp.def.province_potential, "edg_macro:prov:" + cp.def.id);
            }
            cp.quick_filter_trigs.reserve(cp.def.quick_filters.size());
            for (const auto& qf : cp.def.quick_filters) {
                cp.quick_filter_trigs.push_back(
                    compile_trigger_safe(qf.trigger_text, "edg_macro:flt:" + cp.def.id + ":" + qf.id));
            }
        }
        if (const auto it = prev_tiers.find(cp.def.id); it != prev_tiers.end() && !it->second.empty()) {
            cp.selected_tier_id = it->second;
        } else if (!cp.def.tiers.empty()) {
            cp.selected_tier_id = cp.def.tiers.front().id;
            for (const auto& t : cp.def.tiers) {
                if (t.is_default) {
                    cp.selected_tier_id = t.id;
                    break;
                }
            }
        }
        g_pages.push_back(std::move(cp));
    }

    host.info("edg_macro_actions: loaded {} macro page(s) from {}/ across {} enabled mod(s)",
              g_pages.size(), subdir, g_mod_folders.size());
}

CompiledPage* find_page(std::string_view page_id) {
    for (auto& p : g_pages) {
        if (p.def.id == page_id) return &p;
    }
    return nullptr;
}

const MacroRowAction* find_row_action(const CompiledPage& p, std::string_view action_id) {
    for (const auto& a : p.def.row_actions) {
        if (a.id == action_id) return &a;
    }
    return nullptr;
}

// Resolves which CCustomButton name & pointer to use for `(act, tier_id)`.
// Prefers headless tier_buttons[tier_id] when present in CCustomGuiDatabase,
// else falls back to custom_button / fallback_button.
std::pair<std::string, const void*> resolve_live_button(const MacroRowAction& act, std::string_view tier_id,
                                                        bool& used_fallback) {
    used_fallback = false;
    if (!tier_id.empty()) {
        if (const auto it = act.tier_buttons.find(std::string(tier_id)); it != act.tier_buttons.end() && !it->second.empty()) {
            if (const void* ptr = find_custom_button_ptr(it->second)) {
                return {it->second, ptr};
            }
        }
    }
    if (!act.custom_button.empty()) {
        if (const void* ptr = find_custom_button_ptr(act.custom_button)) {
            return {act.custom_button, ptr};
        }
    }
    if (!act.fallback_button.empty()) {
        if (const void* ptr = find_custom_button_ptr(act.fallback_button)) {
            used_fallback = true;
            return {act.fallback_button, ptr};
        }
    }
    return {{}, nullptr};
}

// ---- Header stat reader -----------------------------------------------------

bool read_header_stat_milli(std::uintptr_t country, std::string_view source, std::int32_t& out_milli) noexcept {
    out_milli = 0;
    if (country < 0x10000 || source.empty()) return false;
    const std::string_view trimmed = trim_ascii_view(source);
    const std::string low = ascii_lower(trimmed);

    if (low.starts_with("gov_power:")) {
        const std::string_view rest = trim_ascii_view(trimmed.substr(10));
        std::size_t sep = rest.find('/');
        if (sep == std::string_view::npos) sep = rest.find(':');
        std::string_view mech;
        std::string_view ptype = rest;
        if (sep != std::string_view::npos) {
            mech = rest.substr(0, sep);
            ptype = rest.substr(sep + 1);
        }
        if (const auto v = read_country_gov_power_raw(country, mech, ptype)) {
            out_milli = *v;
            return true;
        }
        return false;
    }

    if (low.starts_with("var:")) {
        const std::string_view vname = trim_ascii_view(trimmed.substr(4));
        if (const auto v = read_country_var_raw(country, vname)) {
            out_milli = *v;
            return true;
        }
        out_milli = 0;
        return true;
    }

    auto read_int_scaled = [&](std::size_t off) -> bool {
        std::int32_t raw = 0;
        if (!safe_read(country + off, raw)) return false;
        out_milli = raw * 1000;
        return true;
    };

    if (low == "adm_power" || low == "adm") return read_int_scaled(g_layout.country_monarch_power);
    if (low == "dip_power" || low == "dip") return read_int_scaled(g_layout.country_monarch_power + 4);
    if (low == "mil_power" || low == "mil") return read_int_scaled(g_layout.country_monarch_power + 8);
    if (low == "treasury" || low == "ducats" || low == "gold") return safe_read(country + g_layout.country_treasury, out_milli);
    if (low == "manpower") return safe_read(country + g_layout.country_manpower, out_milli);
    if (low == "prestige") return safe_read(country + g_layout.country_prestige, out_milli);
    if (low == "legitimacy" || low == "republican_tradition" || low == "horde_unity") {
        return safe_read(country + g_layout.country_legitimacy, out_milli);
    }
    if (low == "devotion") return safe_read(country + g_layout.country_devotion, out_milli);
    if (low == "meritocracy") return safe_read(country + g_layout.country_meritocracy, out_milli);
    if (low == "stability") return safe_read(country + g_layout.country_stability, out_milli);
    if (low == "corruption") return safe_read(country + g_layout.country_corruption, out_milli);
    if (low == "war_exhaustion") return safe_read(country + g_layout.country_war_exhaustion, out_milli);
    if (low == "army_tradition") return safe_read(country + g_layout.country_army_tradition, out_milli);
    if (low == "navy_tradition") return safe_read(country + g_layout.country_navy_tradition, out_milli);
    if (low == "reform_progress") return safe_read(country + g_layout.country_reform_progress, out_milli);
    if (low == "absolutism") return safe_read(country + g_layout.country_absolutism, out_milli);
    if (low == "monthly_income") return safe_read(country + g_layout.country_monthly_income, out_milli);
    return false;
}

// ---- Action availability & execution ---------------------------------------

ActionAvailability evaluate_action_on_province(const CompiledPage& page, const MacroRowAction& act,
                                               std::string_view tier_id, std::uint64_t player_tag_u64,
                                               const AnvilGameTag& player_tag_str, std::int32_t province_id,
                                               const void* parent_win_ptr, bool parent_win_checked,
                                               bool parent_win_ok) {
    if (!tag_is_valid(player_tag_u64) || province_id <= 0) return ActionAvailability::Ineligible;

    if (!parent_win_checked && parent_win_ptr != nullptr) {
        parent_win_ok = eval_custom_window_potential(parent_win_ptr, player_tag_u64, province_id);
    }
    if (!parent_win_ok) return ActionAvailability::Ineligible;

    if (page.province_trig != nullptr && !eval_province_trigger(page.province_trig, province_id, player_tag_str)) {
        return ActionAvailability::Ineligible;
    }

    bool used_fallback = false;
    const auto [btn_name, btn_ptr] = resolve_live_button(act, tier_id, used_fallback);
    if (btn_ptr == nullptr) return ActionAvailability::Ineligible;

    const bool pot_ok = eval_custom_button_potential(btn_ptr, player_tag_u64, province_id);
    if (!pot_ok && !(used_fallback && !act.pre_action_button.empty())) {
        return ActionAvailability::Ineligible;
    }
    const bool trig_ok = eval_custom_button_trigger(btn_ptr, player_tag_u64, province_id);
    return trig_ok ? ActionAvailability::Ready : ActionAvailability::Blocked;
}

bool execute_province_action_now(std::string_view page_id, std::string_view action_id, std::string_view tier_id,
                                 std::int32_t province_id) {
    SharedState& s = detail::shared();
    if (s.module_suspended.load(std::memory_order_acquire) || !s.in_session.load(std::memory_order_acquire)) {
        return false;
    }
    const std::uint64_t player_u64 = active_player_tag(true);
    if (!tag_is_valid(player_u64)) return false;

    AnvilGameTag player_tag{};
    if (g_world == nullptr || g_world->player(&player_tag) != ANVIL_OK || !valid_tag(player_tag)) return false;

    const CompiledPage* page = find_page(page_id);
    if (page == nullptr) return false;
    const MacroRowAction* act = find_row_action(*page, action_id);
    if (act == nullptr) return false;

    if (page->country_trig != nullptr && !eval_country_trigger(page->country_trig, player_tag)) return false;

    const void* win_ptr = page->def.parent_window.empty() ? nullptr : find_custom_window_ptr(page->def.parent_window);
    if (win_ptr != nullptr && !eval_custom_window_potential(win_ptr, player_u64, province_id)) return false;
    if (page->province_trig != nullptr && !eval_province_trigger(page->province_trig, province_id, player_tag)) return false;

    bool used_fallback = false;
    const auto [btn_name, btn_ptr] = resolve_live_button(*act, tier_id, used_fallback);
    if (btn_ptr == nullptr || btn_name.empty()) return false;

    const bool pot_ok = eval_custom_button_potential(btn_ptr, player_u64, province_id);
    if (!pot_ok) {
        if (used_fallback && !act->pre_action_button.empty()) {
            (void)post_click_custom_button_seh(player_u64, act->pre_action_button.c_str(), province_id);
        } else {
            return false;
        }
    }
    if (!eval_custom_button_trigger(btn_ptr, player_u64, province_id)) return false;

    const bool posted = post_click_custom_button_seh(player_u64, btn_name.c_str(), province_id);
    if (posted) {
        g_dirty_frames = 3;
        if (s.debug_log.load(std::memory_order_relaxed)) {
            anvil::Host{}.info("edg_macro_actions: posted '{}' on prov {} (tier='{}')", btn_name, province_id, tier_id);
        }
    }
    return posted;
}

// ---- Dynamic anvil-map coloring & tooltip -----------------------------------

void repaint_brush_map() {
    if (!detail::shared().in_session.load(std::memory_order_acquire) || g_world == nullptr || g_map == nullptr ||
        g_brush_mode == nullptr) {
        return;
    }
    const std::int32_t limit = g_world->province_limit();
    if (limit <= 1) return;

    std::vector<std::uint32_t> colors(static_cast<std::size_t>(limit), ANVIL_MAP_NO_COLOR);
    g_paint.prov_avail_cache.assign(static_cast<std::size_t>(limit), ActionAvailability::Ineligible);

    if (!g_paint.active) {
        g_map->set_colors(g_brush_mode, colors.data(), static_cast<std::uint32_t>(colors.size()));
        return;
    }

    const CompiledPage* page = find_page(g_paint.page_id);
    const MacroRowAction* act = page ? find_row_action(*page, g_paint.action_id) : nullptr;
    const std::uint64_t player_u64 = active_player_tag(false);
    AnvilGameTag player_tag{};
    if (!page || !act || !tag_is_valid(player_u64) || g_world->player(&player_tag) != ANVIL_OK || !valid_tag(player_tag)) {
        g_map->set_colors(g_brush_mode, colors.data(), static_cast<std::uint32_t>(colors.size()));
        return;
    }

    const void* win_ptr = page->def.parent_window.empty() ? nullptr : find_custom_window_ptr(page->def.parent_window);

    // Build set of scope provinces so we only evaluate relevant provinces fast
    std::vector<std::int32_t> scope_provs;
    if (page->def.scope == MacroScopeKind::Owned || page->def.scope == MacroScopeKind::OwnedAndSubjects) {
        std::uint32_t cnt = 0;
        if (g_world->country_provinces(player_tag.text, nullptr, 0, &cnt) == ANVIL_OK && cnt > 0) {
            scope_provs.resize(cnt);
            g_world->country_provinces(player_tag.text, scope_provs.data(), cnt, &cnt);
            scope_provs.resize(cnt);
        }
        if (page->def.scope == MacroScopeKind::OwnedAndSubjects) {
            std::uint32_t scnt = 0;
            if (g_world->country_subjects(player_tag.text, nullptr, 0, &scnt) == ANVIL_OK && scnt > 0) {
                std::vector<AnvilGameTag> subs(scnt);
                g_world->country_subjects(player_tag.text, subs.data(), scnt, &scnt);
                for (std::uint32_t si = 0; si < scnt; ++si) {
                    std::uint32_t pcnt = 0;
                    if (g_world->country_provinces(subs[si].text, nullptr, 0, &pcnt) == ANVIL_OK && pcnt > 0) {
                        const std::size_t off = scope_provs.size();
                        scope_provs.resize(off + pcnt);
                        g_world->country_provinces(subs[si].text, scope_provs.data() + off, pcnt, &pcnt);
                        scope_provs.resize(off + pcnt);
                    }
                }
            }
        }
    } else {
        for (std::int32_t id = 1; id < limit; ++id) {
            AnvilGameProvince p{};
            p.size = sizeof(p);
            if (g_world->province(id, &p) == ANVIL_OK &&
                (p.flags & ANVIL_GAME_PROVINCE_LAND) != 0 && (p.flags & ANVIL_GAME_PROVINCE_WASTELAND) == 0) {
                scope_provs.push_back(id);
            }
        }
    }

    // Mute non-target land provinces to soft grey so target highlights pop clearly
    constexpr std::uint32_t kGrey = ANVIL_MAP_RGB(88, 88, 92);
    constexpr std::uint32_t kBlocked = ANVIL_MAP_RGB(215, 165, 52);
    const std::uint32_t kReady = g_paint.color & 0x00FFFFFFu;

    for (std::int32_t id = 1; id < limit; ++id) {
        AnvilGameProvince p{};
        p.size = sizeof(p);
        if (g_world->province(id, &p) == ANVIL_OK &&
            (p.flags & ANVIL_GAME_PROVINCE_LAND) != 0 && (p.flags & ANVIL_GAME_PROVINCE_WASTELAND) == 0) {
            colors[static_cast<std::size_t>(id)] = kGrey;
        }
    }

    for (std::int32_t pid : scope_provs) {
        if (pid <= 0 || pid >= limit) continue;
        const ActionAvailability av =
            evaluate_action_on_province(*page, *act, g_paint.tier_id, player_u64, player_tag, pid, win_ptr, false, true);
        g_paint.prov_avail_cache[static_cast<std::size_t>(pid)] = av;
        if (av == ActionAvailability::Ready) colors[static_cast<std::size_t>(pid)] = kReady;
        else if (av == ActionAvailability::Blocked) colors[static_cast<std::size_t>(pid)] = kBlocked;
    }

    g_map->set_colors(g_brush_mode, colors.data(), static_cast<std::uint32_t>(colors.size()));
}

std::size_t describe_brush_map(void*, const AnvilMapMode*, std::int32_t province, char* text, std::size_t capacity) {
    if (!detail::shared().in_session.load(std::memory_order_acquire) || !g_paint.active || province <= 0 ||
        text == nullptr || capacity == 0) {
        return 0;
    }
    const auto av = (static_cast<std::size_t>(province) < g_paint.prov_avail_cache.size())
                        ? g_paint.prov_avail_cache[static_cast<std::size_t>(province)]
                        : ActionAvailability::Ineligible;

    std::string out = ui_tr(i18n_key::macro_map_tip_prefix);
    const CompiledPage* page = find_page(g_paint.page_id);
    const MacroRowAction* act = page ? find_row_action(*page, g_paint.action_id) : nullptr;
    if (act != nullptr) {
        out += loc_utf8(act->label_key, act->label.empty() ? act->short_label : act->label,
                        act->label.empty() ? act->id : act->label);
    }
    out += "\n";
    if (av == ActionAvailability::Ready) out += ui_tr(i18n_key::macro_map_tip_ready);
    else if (av == ActionAvailability::Blocked) out += ui_tr(i18n_key::macro_map_tip_blocked);
    else out += ui_tr(i18n_key::macro_map_tip_ineligible);

    if (g_world != nullptr) {
        AnvilGameProvince p{};
        p.size = sizeof(p);
        if (g_world->province(province, &p) == ANVIL_OK && (p.flags & ANVIL_GAME_PROVINCE_LAND) != 0) {
            const int t = p.base_tax / 1000;
            const int pr = p.base_production / 1000;
            const int m = p.base_manpower / 1000;
            out += "\n" + ui_tr(i18n_key::macro_map_tip_dev) + std::to_string(t) + "/" + std::to_string(pr) + "/" +
                   std::to_string(m) + " (" + std::to_string(t + pr + m) + ")";
        }
    }

    const std::size_t n = std::min(out.size(), capacity - 1);
    std::memcpy(text, out.data(), n);
    text[n] = '\0';
    return n;
}

void arm_map_paint(const std::string& page_id, const std::string& action_id, const std::string& tier_id) {
    const CompiledPage* page = find_page(page_id);
    const MacroRowAction* act = page ? find_row_action(*page, action_id) : nullptr;
    if (!page || !act || !act->allow_map_paint) return;

    g_paint.active = true;
    g_paint.page_id = page_id;
    g_paint.action_id = action_id;
    g_paint.tier_id = tier_id;
    g_paint.color = act->color;
    detail::shared().map_paint_armed.store(true, std::memory_order_release);

    if (g_map != nullptr && g_brush_mode != nullptr && ANVIL_MAP_HAS(g_map, show)) {
        const std::string l_ready = ui_tr(i18n_key::macro_map_legend_ready);
        const std::string l_blocked = ui_tr(i18n_key::macro_map_legend_blocked);
        const std::string l_inelig = ui_tr(i18n_key::macro_map_legend_ineligible);
        if (ANVIL_MAP_HAS(g_map, set_legend)) {
            const AnvilMapLegendEntry entries[] = {
                {g_paint.color & 0x00FFFFFFu, 0, l_ready.c_str()},
                {ANVIL_MAP_RGB(215, 165, 52), 0, l_blocked.c_str()},
                {ANVIL_MAP_RGB(88, 88, 92), 0, l_inelig.c_str()},
            };
            g_map->set_legend(g_brush_mode, entries, 3, sizeof(AnvilMapLegendEntry));
        }
        g_map->show(g_brush_mode);
    }
    repaint_brush_map();
}

void disarm_map_paint() {
    g_paint.active = false;
    g_paint.page_id.clear();
    g_paint.action_id.clear();
    g_paint.tier_id.clear();
    detail::shared().map_paint_armed.store(false, std::memory_order_release);
}

// ---- World-map left-click intercept (CProvinceSelection::Select 0x139C830) --

void detour_province_select(void* selection, void* province) noexcept {
    g_last_selection_obj = selection;
    SharedState& s = detail::shared();
    if (!g_bypass_select_hook &&
        province != nullptr &&
        s.map_paint_armed.load(std::memory_order_acquire) &&
        !s.module_suspended.load(std::memory_order_acquire) &&
        !s.want_mouse.load(std::memory_order_acquire)) {
        std::int32_t pid = 0;
        if (safe_read(reinterpret_cast<std::uintptr_t>(province) + 0x20, pid) && pid > 0) {
            s.push_intent(UiIntent{UiIntentKind::ExecuteRowAction, g_paint.page_id, g_paint.action_id, g_paint.tier_id,
                                   pid, {}});
            // Swallow selection so provinceview does not open while painting the map!
            return;
        }
    }
    g_hook_prov_select.next(selection, province);
}

// ---- Render snapshot builder (main thread only) -----------------------------

void publish_render_snapshot(bool full_rows) {
    SharedState& s = detail::shared();
    auto snap = std::make_shared<RenderSnapshot>();
    snap->in_session = s.in_session.load(std::memory_order_acquire);
    snap->suspended = s.module_suspended.load(std::memory_order_acquire);
    snap->chinese_ui = is_zh_ui();
    snap->ui_text = build_ui_text_table();
    snap->batch_pending = g_batch.pending();
    snap->batch_processed = g_batch.processed();
    snap->batch_total = g_batch.total();
    snap->batch_succeeded = g_batch.succeeded();
    snap->total_loaded_pages = g_pages.size();
    snap->enabled_mod_count = g_mod_folders.size();
    snap->status_banner = g_last_status_banner;
    snap->version = ++g_snapshot_version;

    if (!snap->in_session || snap->suspended || g_world == nullptr) {
        s.has_active_pages.store(false, std::memory_order_release);
        s.store_snapshot(std::move(snap));
        return;
    }

    AnvilGameTag player_tag{};
    if (g_world->player(&player_tag) != ANVIL_OK || !valid_tag(player_tag)) {
        s.has_active_pages.store(false, std::memory_order_release);
        s.store_snapshot(std::move(snap));
        return;
    }
    snap->player_tag.assign(player_tag.text, strnlen(player_tag.text, 3));

    const std::uint64_t player_u64 = active_player_tag(false);
    const std::uintptr_t player_country = tag_is_valid(player_u64) ? country_of_tag(player_u64) : 0;

    // 1. Collect active pages whose country_potential holds
    std::vector<CompiledPage*> active_ptrs;
    for (auto& cp : g_pages) {
        if (!eval_country_trigger(cp.country_trig, player_tag)) continue;
        active_ptrs.push_back(&cp);

        UiPageMeta meta;
        meta.id = cp.def.id;
        meta.title = loc_utf8(cp.def.title_key, cp.def.title_fallback, cp.def.title_fallback.empty() ? cp.def.id : cp.def.title_fallback);
        meta.columns = cp.def.columns;
        meta.column_headers.reserve(cp.def.columns.size());
        meta.column_icons.reserve(cp.def.columns.size());
        for (const auto& c : cp.def.columns) {
            meta.column_headers.push_back(default_column_header(c));
            meta.column_icons.push_back(default_column_icon(c));
        }
        meta.default_sort_col = cp.def.default_sort_column;
        meta.default_sort_desc = cp.def.default_sort_descending;

        for (const auto& t : cp.def.tiers) {
            meta.tiers.push_back(UiTierMeta{t.id, loc_utf8(t.label_key, t.label, t.label.empty() ? t.id : t.label)});
        }
        for (const auto& tb : cp.def.toolbar_actions) {
            bool avail = false;
            if (const void* bptr = find_custom_button_ptr(tb.custom_button)) {
                avail = eval_custom_button_potential(bptr, player_u64, -1) &&
                        eval_custom_button_trigger(bptr, player_u64, -1);
            }
            meta.toolbar_actions.push_back(UiToolbarMeta{
                tb.id, loc_utf8(tb.label_key, tb.label, tb.label.empty() ? tb.id : tb.label), tb.icon, tb.color, avail});
        }
        for (const auto& qf : cp.def.quick_filters) {
            meta.quick_filters.push_back(UiQuickFilterMeta{
                qf.id, loc_utf8(qf.label_key, qf.label, qf.label.empty() ? qf.id : qf.label), qf.icon, qf.default_on});
        }
        for (const auto& a : cp.def.row_actions) {
            const std::string lbl = loc_utf8(a.label_key, a.label.empty() ? a.short_label : a.label,
                                             a.label.empty() ? a.id : a.label);
            const std::string slbl = !a.short_label_key.empty()
                                         ? loc_utf8(a.short_label_key, a.short_label, a.short_label.empty() ? lbl : a.short_label)
                                         : (a.short_label.empty() ? lbl : a.short_label);
            meta.row_actions.push_back(UiActionMeta{a.id, a.group, lbl, slbl, a.icon, a.color, a.allow_map_paint, a.allow_batch});
        }
        snap->active_pages.push_back(std::move(meta));
    }

    s.has_active_pages.store(!active_ptrs.empty(), std::memory_order_release);

    // Populate map paint HUD metadata
    snap->map_paint_armed = g_paint.active;
    if (g_paint.active) {
        if (const CompiledPage* pp = find_page(g_paint.page_id)) {
            snap->map_paint_page_title = loc_utf8(pp->def.title_key, pp->def.title_fallback, pp->def.id);
            snap->map_paint_action_id = g_paint.action_id;
            snap->map_paint_color = g_paint.color;
            if (const MacroRowAction* act = find_row_action(*pp, g_paint.action_id)) {
                snap->map_paint_action_label =
                    loc_utf8(act->label_key, act->label.empty() ? act->short_label : act->label, act->id);
            }
            for (const auto& t : pp->def.tiers) {
                if (t.id == g_paint.tier_id) {
                    snap->map_paint_tier_label = loc_utf8(t.label_key, t.label, t.id);
                    break;
                }
            }
        }
    }

    if (active_ptrs.empty()) {
        s.store_snapshot(std::move(snap));
        return;
    }

    // Resolve selected page
    CompiledPage* cur_page = nullptr;
    for (auto* p : active_ptrs) {
        if (p->def.id == g_selected_page_id) {
            cur_page = p;
            break;
        }
    }
    if (cur_page == nullptr) {
        cur_page = active_ptrs.front();
        g_selected_page_id = cur_page->def.id;
    }
    snap->selected_page_id = cur_page->def.id;
    snap->selected_tier_id = cur_page->selected_tier_id;

    if (!full_rows) {
        // Keep previous rows when window is closed (only active_pages & HUD need to be fresh)
        if (const auto prev = s.load_snapshot(); prev && prev->active_page_data.page_id == cur_page->def.id) {
            snap->active_page_data = prev->active_page_data;
        }
        s.store_snapshot(std::move(snap));
        return;
    }

    // 2. Build header stats & full province table snapshot for cur_page
    ensure_tradegoods_index_loaded();
    ensure_religions_index_loaded();
    ensure_icon_decoded_main_thread("GFX_resource_icon_small");
    ensure_icon_decoded_main_thread("GFX_icon_religion_small");
    ensure_icon_decoded_main_thread("GFX_text_yes");
    for (const auto& c : cur_page->def.columns) {
        const std::string ico = default_column_icon(c);
        if (!ico.empty()) ensure_icon_decoded_main_thread(ico);
    }
    for (const auto& qf : cur_page->def.quick_filters) {
        if (!qf.icon.empty()) ensure_icon_decoded_main_thread(qf.icon);
    }
    for (const auto& tb : cur_page->def.toolbar_actions) {
        if (!tb.icon.empty()) ensure_icon_decoded_main_thread(tb.icon);
    }
    for (const auto& a : cur_page->def.row_actions) {
        if (!a.icon.empty()) ensure_icon_decoded_main_thread(a.icon);
    }

    PageSnapshot& pdata = snap->active_page_data;
    pdata.page_id = cur_page->def.id;
    pdata.title = loc_utf8(cur_page->def.title_key, cur_page->def.title_fallback, cur_page->def.id);
    pdata.generation = snap->version;

    pdata.stats.reserve(cur_page->def.header_stats.size());
    for (const auto& hs : cur_page->def.header_stats) {
        HeaderStatSnapshot out;
        out.label = loc_utf8(hs.label_key, hs.label_fallback, hs.label_fallback.empty() ? hs.source : hs.label_fallback);
        out.icon = default_header_stat_icon(hs);
        if (!out.icon.empty()) ensure_icon_decoded_main_thread(out.icon);
        out.max_value = hs.max_value;
        out.color = hs.color;
        out.available = read_header_stat_milli(player_country, hs.source, out.value_milli);
        pdata.stats.push_back(std::move(out));
    }

    // Gather scope province IDs
    std::vector<std::int32_t> prov_ids;
    if (cur_page->def.scope == MacroScopeKind::Owned || cur_page->def.scope == MacroScopeKind::OwnedAndSubjects) {
        std::uint32_t cnt = 0;
        if (g_world->country_provinces(player_tag.text, nullptr, 0, &cnt) == ANVIL_OK && cnt > 0) {
            prov_ids.resize(cnt);
            g_world->country_provinces(player_tag.text, prov_ids.data(), cnt, &cnt);
            prov_ids.resize(cnt);
        }
        if (cur_page->def.scope == MacroScopeKind::OwnedAndSubjects) {
            std::uint32_t scnt = 0;
            if (g_world->country_subjects(player_tag.text, nullptr, 0, &scnt) == ANVIL_OK && scnt > 0) {
                std::vector<AnvilGameTag> subs(scnt);
                g_world->country_subjects(player_tag.text, subs.data(), scnt, &scnt);
                for (std::uint32_t si = 0; si < scnt; ++si) {
                    std::uint32_t pcnt = 0;
                    if (g_world->country_provinces(subs[si].text, nullptr, 0, &pcnt) == ANVIL_OK && pcnt > 0) {
                        const std::size_t off = prov_ids.size();
                        prov_ids.resize(off + pcnt);
                        g_world->country_provinces(subs[si].text, prov_ids.data() + off, pcnt, &pcnt);
                        prov_ids.resize(off + pcnt);
                    }
                }
            }
        }
    } else {
        const std::int32_t limit = g_world->province_limit();
        for (std::int32_t id = 1; id < limit; ++id) {
            AnvilGameProvince p{};
            p.size = sizeof(p);
            if (g_world->province(id, &p) == ANVIL_OK &&
                (p.flags & ANVIL_GAME_PROVINCE_LAND) != 0 && (p.flags & ANVIL_GAME_PROVINCE_WASTELAND) == 0) {
                prov_ids.push_back(id);
            }
        }
    }

    const void* win_ptr =
        cur_page->def.parent_window.empty() ? nullptr : find_custom_window_ptr(cur_page->def.parent_window);

    // Pre-resolve province-var column names
    std::vector<std::string> var_cols;
    for (const auto& c : cur_page->def.columns) {
        if (c.kind == MacroColumnKind::ProvinceVar) var_cols.push_back(c.key);
    }

    std::set<std::string> area_set;
    std::unordered_map<std::string, TradeGoodOption> tg_counts;
    pdata.rows.reserve(prov_ids.size());

    for (std::int32_t pid : prov_ids) {
        AnvilGameProvince gp{};
        gp.size = sizeof(gp);
        if (g_world->province(pid, &gp) != ANVIL_OK) continue;
        if ((gp.flags & ANVIL_GAME_PROVINCE_LAND) == 0 || (gp.flags & ANVIL_GAME_PROVINCE_WASTELAND) != 0) continue;

        if (cur_page->province_trig != nullptr && !eval_province_trigger(cur_page->province_trig, pid, player_tag)) {
            continue;
        }
        const bool win_ok = (win_ptr == nullptr) || eval_custom_window_potential(win_ptr, player_u64, pid);

        std::vector<ActionAvailability> states;
        states.reserve(cur_page->def.row_actions.size());
        bool any_non_ineligible = false;
        for (const auto& act : cur_page->def.row_actions) {
            const auto av = evaluate_action_on_province(*cur_page, act, cur_page->selected_tier_id, player_u64,
                                                        player_tag, pid, win_ptr, true, win_ok);
            if (av != ActionAvailability::Ineligible) any_non_ineligible = true;
            states.push_back(av);
        }
        if (cur_page->def.scope == MacroScopeKind::AllLand && !any_non_ineligible) continue;

        ProvinceRowSnapshot row;
        row.province_id = pid;
        row.name = world_province_name_utf8(pid);
        row.area_key = world_province_key_str(pid, ANVIL_GAME_KEY_AREA);
        row.area_name = row.area_key.empty() ? std::string() : loc_utf8(row.area_key, row.area_key, row.area_key);
        if (!row.area_name.empty()) area_set.insert(row.area_name);

        const std::string tg_key = world_province_key_str(pid, ANVIL_GAME_KEY_TRADE_GOODS);
        row.trade_good_key = ascii_lower(tg_key);
        row.trade_good = tg_key.empty() ? std::string() : loc_utf8(tg_key, tg_key, tg_key);
        if (!row.trade_good_key.empty()) {
            const auto tg_it = g_tradegood_frames.find(row.trade_good_key);
            if (tg_it != g_tradegood_frames.end()) row.trade_good_frame = tg_it->second;
            auto& opt = tg_counts[row.trade_good_key];
            if (opt.key.empty()) {
                opt.key = row.trade_good_key;
                opt.name = row.trade_good.empty() ? row.trade_good_key : row.trade_good;
                opt.frame = row.trade_good_frame;
            }
            ++opt.count;
        }
        const std::string rel_key = world_province_key_str(pid, ANVIL_GAME_KEY_RELIGION);
        row.religion_key = ascii_lower(rel_key);
        row.religion = rel_key.empty() ? std::string() : loc_utf8(rel_key, rel_key, rel_key);
        if (!row.religion_key.empty()) {
            const auto rel_it = g_religion_frames.find(row.religion_key);
            if (rel_it != g_religion_frames.end()) row.religion_frame = rel_it->second;
        }
        const std::string cul_key = world_province_key_str(pid, ANVIL_GAME_KEY_CULTURE);
        row.culture = cul_key.empty() ? std::string() : loc_utf8(cul_key, cul_key, cul_key);
        row.owner_tag.assign(gp.owner.text, strnlen(gp.owner.text, 3));

        row.base_tax = gp.base_tax / 1000;
        row.base_production = gp.base_production / 1000;
        row.base_manpower = gp.base_manpower / 1000;
        row.development = row.base_tax + row.base_production + row.base_manpower;
        row.autonomy_milli = gp.local_autonomy;
        row.devastation_milli = gp.devastation;

        // Core status for player
        std::array<AnvilGameTag, 16> cores{};
        std::uint32_t core_cnt = 0;
        if (g_world->province_cores(pid, cores.data(), static_cast<std::uint32_t>(cores.size()), &core_cnt) == ANVIL_OK) {
            const std::uint32_t n = std::min<std::uint32_t>(core_cnt, static_cast<std::uint32_t>(cores.size()));
            for (std::uint32_t ci = 0; ci < n; ++ci) {
                if (std::memcmp(cores[ci].text, player_tag.text, 3) == 0) {
                    row.is_core = true;
                    break;
                }
            }
        }
        row.is_state_core = row.is_core && ((gp.flags & ANVIL_GAME_PROVINCE_STATE) != 0);

        if (!var_cols.empty()) {
            row.custom_var_milli.reserve(var_cols.size());
            for (const auto& vk : var_cols) {
                std::int32_t val = 0;
                if (g_world->province_variable(pid, vk.c_str(), &val) != ANVIL_OK) val = 0;
                row.custom_var_milli.push_back(val);
            }
        }

        row.quick_filter_matches.reserve(cur_page->quick_filter_trigs.size());
        for (const auto* qtrig : cur_page->quick_filter_trigs) {
            row.quick_filter_matches.push_back(eval_province_trigger(qtrig, pid, player_tag) ? 1u : 0u);
        }

        row.action_states = std::move(states);
        pdata.rows.push_back(std::move(row));
    }

    pdata.area_options.assign(area_set.begin(), area_set.end());
    pdata.trade_good_options.reserve(tg_counts.size());
    for (auto& [k, opt] : tg_counts) {
        pdata.trade_good_options.push_back(std::move(opt));
    }
    std::sort(pdata.trade_good_options.begin(), pdata.trade_good_options.end(),
              [](const TradeGoodOption& a, const TradeGoodOption& b) {
                  if (a.count != b.count) return a.count > b.count;
                  return a.name < b.name;
              });
    s.store_snapshot(std::move(snap));
    g_last_refresh = std::chrono::steady_clock::now();
}

// ---- Intent processing (main thread) ----------------------------------------

void handle_intent(const UiIntent& intent) {
    SharedState& s = detail::shared();
    switch (intent.kind) {
        case UiIntentKind::ExecuteRowAction: {
            (void)execute_province_action_now(intent.page_id, intent.action_id, intent.tier_id, intent.province_id);
            break;
        }
        case UiIntentKind::ExecuteBatchAction: {
            std::vector<QueuedProvinceCommand> items;
            items.reserve(intent.batch_provinces.size());
            for (std::int32_t pid : intent.batch_provinces) {
                items.push_back(QueuedProvinceCommand{intent.page_id, intent.action_id, intent.tier_id, pid});
            }
            g_batch.enqueue_many(items);
            g_dirty_frames = 2;
            break;
        }
        case UiIntentKind::CancelBatch: {
            g_batch.cancel();
            g_dirty_frames = 1;
            break;
        }
        case UiIntentKind::ExecuteToolbarAction: {
            if (s.module_suspended.load(std::memory_order_acquire)) break;
            const std::uint64_t player_u64 = active_player_tag(true);
            if (!tag_is_valid(player_u64)) break;
            if (const CompiledPage* p = find_page(intent.page_id)) {
                for (const auto& tb : p->def.toolbar_actions) {
                    if (tb.id == intent.action_id) {
                        (void)post_click_custom_button_seh(player_u64, tb.custom_button.c_str(), -1);
                        g_dirty_frames = 3;
                        break;
                    }
                }
            }
            break;
        }
        case UiIntentKind::SelectPage: {
            g_selected_page_id = intent.page_id;
            g_dirty_frames = 1;
            break;
        }
        case UiIntentKind::SelectTier: {
            if (CompiledPage* p = find_page(intent.page_id)) {
                p->selected_tier_id = intent.tier_id;
                if (g_paint.active && g_paint.page_id == intent.page_id) {
                    g_paint.tier_id = intent.tier_id;
                    repaint_brush_map();
                }
                g_dirty_frames = 1;
            }
            break;
        }
        case UiIntentKind::ArmMapPaint: {
            arm_map_paint(intent.page_id, intent.action_id, intent.tier_id);
            g_dirty_frames = 1;
            break;
        }
        case UiIntentKind::DisarmMapPaint: {
            disarm_map_paint();
            g_dirty_frames = 1;
            break;
        }
        case UiIntentKind::FocusProvince: {
            if (g_last_selection_obj != nullptr && intent.province_id > 0) {
                const std::uintptr_t prov = province_of_id(intent.province_id);
                if (prov >= 0x10000) {
                    g_bypass_select_hook = true;
                    g_hook_prov_select.next(g_last_selection_obj, reinterpret_cast<void*>(prov));
                    g_bypass_select_hook = false;
                }
            }
            break;
        }
        case UiIntentKind::RequestTooltip: {
            UiTooltipData tip;
            tip.page_id = intent.page_id;
            tip.action_id = intent.action_id;
            tip.tier_id = intent.tier_id;
            tip.province_id = intent.province_id;

            const std::uint64_t player_u64 = active_player_tag(false);
            AnvilGameTag player_tag{};
            const CompiledPage* p = find_page(intent.page_id);
            const MacroRowAction* act = p ? find_row_action(*p, intent.action_id) : nullptr;
            if (p != nullptr && act != nullptr && tag_is_valid(player_u64) && g_world != nullptr &&
                g_world->player(&player_tag) == ANVIL_OK && valid_tag(player_tag)) {
                bool used_fb = false;
                const auto [bname, bptr] = resolve_live_button(*act, intent.tier_id, used_fb);
                if (bptr != nullptr) {
                    std::string raw_title, raw_trig, raw_eff;
                    describe_custom_button_raw(bptr, player_u64, intent.province_id, raw_title, raw_trig, raw_eff);
                    tip.title = decode_game_utf8(raw_title);
                    tip.trigger_text = decode_game_utf8(raw_trig);
                    tip.effect_text = decode_game_utf8(raw_eff);
                    predecode_rich_text_icons(tip.title);
                    predecode_rich_text_icons(tip.trigger_text);
                    predecode_rich_text_icons(tip.effect_text);
                    tip.ready = true;
                }
            }
            s.store_tooltip(std::move(tip));
            break;
        }
        case UiIntentKind::RequestIcon: {
            ensure_icon_decoded_main_thread(intent.action_id);
            break;
        }
        case UiIntentKind::ReloadConfigs: {
            plugin_ui_i18n().reload(g_panels, true);
            reload_macro_configs();
            g_last_status_banner = ui_tr(i18n_key::macro_status_reloaded);
            g_dirty_frames = 1;
            if (g_paint.active) repaint_brush_map();
            break;
        }
        case UiIntentKind::ForceRefresh: {
            g_dirty_frames = 1;
            break;
        }
    }
}

void on_hotkey_pressed(void*, const AnvilInputEvent*) {
    SharedState& s = detail::shared();
    if (!s.in_session.load(std::memory_order_acquire) || s.module_suspended.load(std::memory_order_acquire)) return;
    const bool next = !s.window_open.load(std::memory_order_acquire);
    s.window_open.store(next, std::memory_order_release);
    if (next) {
        g_dirty_frames = 1;
    }
}

void on_frame(const void*) {
    SharedState& s = detail::shared();
    if (!s.in_session.load(std::memory_order_acquire)) return;

    // 1. Drain UI intents from ImGui render thread
    const auto intents = s.drain_intents();
    for (const auto& it : intents) {
        handle_intent(it);
    }

    // 2. Step paced batch queue
    if (!g_batch.empty()) {
        if (s.module_suspended.load(std::memory_order_acquire)) {
            g_batch.cancel();
        } else {
            const auto budget = static_cast<std::size_t>(std::clamp(s.batch_per_frame.load(std::memory_order_relaxed), 1, 128));
            (void)g_batch.step(budget, [](const QueuedProvinceCommand& q) {
                return execute_province_action_now(q.page_id, q.action_id, q.tier_id, q.province_id);
            });
            g_dirty_frames = std::max(g_dirty_frames, 2);
            if (g_batch.empty()) {
                const std::string ok_s = std::to_string(g_batch.succeeded());
                const std::string tot_s = std::to_string(g_batch.total());
                g_last_status_banner = format_i18n_template(ui_tr(i18n_key::macro_status_batch_done),
                                                            {{"ok", ok_s}, {"total", tot_s}});
            }
        }
    }

    // 3. Refresh snapshot & brush map on dirty or periodic timer while visible
    const bool win_open = s.window_open.load(std::memory_order_acquire);
    const bool paint_on = g_paint.active;
    const auto now = std::chrono::steady_clock::now();
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - g_last_refresh).count();

    bool do_refresh = false;
    if (g_dirty_frames > 0) {
        --g_dirty_frames;
        if (g_dirty_frames == 0) do_refresh = true;
    } else if ((win_open || paint_on) && elapsed_ms >= 350) {
        do_refresh = true;
    } else if (!win_open && elapsed_ms >= 1500) {
        // Light check so floating toggle pill appears/disappears when player reforms into/out of BOH
        publish_render_snapshot(false);
    }

    if (do_refresh) {
        publish_render_snapshot(win_open);
        if (paint_on) repaint_brush_map();
    }
}

void on_plugins_loaded(anvil::Host& host) {
    SharedState& s = detail::shared();

    g_game = host.service<AnvilGameService>(ANVIL_GAME_SERVICE, ANVIL_GAME_SERVICE_VERSION);
    g_world = host.service<AnvilGameWorldService>(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION);
    g_map = host.service<AnvilMapModesService>(ANVIL_MAP_MODES_SERVICE, ANVIL_MAP_MODES_SERVICE_VERSION);
    g_triggers = host.service<AnvilScriptTriggersService>(ANVIL_SCRIPT_TRIGGERS_SERVICE, ANVIL_SCRIPT_TRIGGERS_SERVICE_VERSION);
    g_panels = host.service<AnvilPanelService>(ANVIL_PANEL_SERVICE, ANVIL_PANEL_SERVICE_VERSION);
    g_input = host.service<AnvilInputService>(ANVIL_INPUT_SERVICE, ANVIL_INPUT_SERVICE_VERSION);

    s.game_service = g_game;
    s.overlay_input = g_input;

    // Load external i18n/<lang>.toml now that anvil-overlay.panel is available
    plugin_ui_i18n().reload(g_panels, true);

    // Register 1 dynamic map mode for map-paint highlighting
    if (g_map != nullptr && ANVIL_MAP_HAS(g_map, register_mode)) {
        const std::string map_lbl = ui_tr(i18n_key::macro_map_mode_label);
        const std::string map_desc = ui_tr(i18n_key::macro_map_mode_desc);
        AnvilMapModeInfo info{};
        info.size = sizeof(info);
        info.tab = ANVIL_MAP_TAB_4;
        info.id = "edg-expand-core.macro_brush";
        info.label = map_lbl.c_str();
        info.description = map_desc.c_str();
        info.sprite = "GFX_mapmode_development";
        info.describe = &describe_brush_map;
        if (g_map->register_mode(&info, &g_brush_mode) != ANVIL_OK) {
            g_brush_mode = nullptr;
        }
    }

    // Bind configurable toggle hotkey via anvil-overlay.input
    if (g_input != nullptr && ANVIL_INPUT_HAS(g_input, bind)) {
        const std::int64_t code = cfg::macro_actions_hotkey.get().code;
        (void)g_input->bind(code, ANVIL_INPUT_CONSUME, &on_hotkey_pressed, nullptr, &g_hotkey_binding);
    }

    host.subscribe_setting(cfg::macro_actions_hotkey, [](anvil::Key key) {
        if (g_input != nullptr && g_hotkey_binding != nullptr) {
            (void)g_input->set_code(g_hotkey_binding, key.code);
        }
    });
    host.subscribe_setting(cfg::macro_actions_ui_scale, [](double v) {
        detail::shared().ui_scale.store(static_cast<float>(v), std::memory_order_release);
    });
    host.subscribe_setting(cfg::macro_actions_show_toggle_button, [](bool v) {
        detail::shared().show_floating_toggle.store(v, std::memory_order_release);
    });
    host.subscribe_setting(cfg::macro_actions_right_click_cancel_paint, [](bool v) {
        detail::shared().right_click_cancel_paint.store(v, std::memory_order_release);
    });
    host.subscribe_setting(cfg::macro_actions_batch_per_frame, [](std::int64_t v) {
        detail::shared().batch_per_frame.store(static_cast<std::int32_t>(v), std::memory_order_release);
    });
    host.subscribe_setting(cfg::macro_actions_debug_log, [](bool v) {
        detail::shared().debug_log.store(v, std::memory_order_release);
    });

    if (g_game != nullptr) {
        if (g_game->ready != nullptr && g_game->ready() != 0) {
            g_game_ready = true;
            reload_macro_configs();
        }
        if (ANVIL_GAME_HAS(g_game, main_menu)) {
            s.main_menu.store(g_game->main_menu() != 0, std::memory_order_release);
        }
        if (ANVIL_GAME_HAS(g_game, in_game_menu)) {
            s.in_game_menu.store(g_game->in_game_menu() != 0, std::memory_order_release);
        }
    }
}

}  // namespace

bool init(edg::core::ModuleContext& ctx) {
    auto mod = ctx.open_module("edg_macro_actions");
    if (!mod) return false;
    g_host = *mod;

    SharedState& s = detail::shared();
    s.ui_scale.store(static_cast<float>(cfg::macro_actions_ui_scale.get()), std::memory_order_release);
    s.show_floating_toggle.store(cfg::macro_actions_show_toggle_button.get(), std::memory_order_release);
    s.right_click_cancel_paint.store(cfg::macro_actions_right_click_cancel_paint.get(), std::memory_order_release);
    s.batch_per_frame.store(static_cast<std::int32_t>(cfg::macro_actions_batch_per_frame.get()), std::memory_order_release);
    s.debug_log.store(cfg::macro_actions_debug_log.get(), std::memory_order_release);

    // 1. Install D3D9 Dear ImGui hooks early (before EU4 creates its D3D9 device)
    anvil::Host host = *mod;
    (void)detail::install_imgui_backend(host);

    // 2. Hook CProvinceSelection::Select for world-map left-click paint mode
    host.hook(g_hook_prov_select, sym::province_selection_select, &detour_province_select);

    // 3. Subscribe to Anvil lifecycle events
    host.subscribe(ANVIL_EVENT_PLUGINS_LOADED, [host]() mutable {
        on_plugins_loaded(host);
    });

    mod->subscribe(ANVIL_GAME_EVENT_READY, []() {
        g_game_ready = true;
        reload_macro_configs();
    });

    mod->subscribe(ANVIL_GAME_EVENT_MAIN_MENU, []() {
        if (g_game != nullptr && ANVIL_GAME_HAS(g_game, main_menu)) {
            detail::shared().main_menu.store(g_game->main_menu() != 0, std::memory_order_release);
        }
    });

    mod->subscribe(ANVIL_GAME_EVENT_IN_GAME_MENU, []() {
        if (g_game != nullptr && ANVIL_GAME_HAS(g_game, in_game_menu)) {
            detail::shared().in_game_menu.store(g_game->in_game_menu() != 0, std::memory_order_release);
        }
    });

    mod->subscribe(ANVIL_GAME_EVENT_SESSION, [](const void* payload) {
        if (payload == nullptr) return;
        const auto* ev = static_cast<const AnvilGameSession*>(payload);
        SharedState& sh = detail::shared();
        const bool started = (ev->change == ANVIL_GAME_SESSION_STARTED);
        sh.in_session.store(started, std::memory_order_release);
        g_batch.cancel();
        disarm_map_paint();
        g_loc_utf8_cache.clear();
        g_last_status_banner.clear();
        if (!started) {
            sh.window_open.store(false, std::memory_order_release);
            g_last_selection_obj = nullptr;
            publish_render_snapshot(false);
        } else {
            g_dirty_frames = 2;
        }
    });

    mod->subscribe(ANVIL_GAME_EVENT_PLAYER, [](const void*) {
        g_batch.cancel();
        disarm_map_paint();
        g_dirty_frames = 2;
    });

    mod->subscribe(ANVIL_GAME_EVENT_DAY, [](const void*) {
        if (detail::shared().window_open.load(std::memory_order_acquire) || g_paint.active) {
            g_dirty_frames = std::max(g_dirty_frames, 1);
        }
    });

    mod->subscribe(ANVIL_GAME_EVENT_FRAME, &on_frame);

    mod->subscribe(ANVIL_MAP_EVENT_HIDDEN, [](const void* payload) {
        if (payload == nullptr || g_brush_mode == nullptr) return;
        const auto* ch = static_cast<const AnvilMapModeChange*>(payload);
        if (ch->mode == g_brush_mode && g_paint.active) {
            disarm_map_paint();
            g_dirty_frames = 1;
        }
    });

    mod->subscribe(ANVIL_EVENT_SUSPENDED, []() {
        detail::shared().module_suspended.store(true, std::memory_order_release);
        detail::shared().window_open.store(false, std::memory_order_release);
        g_batch.cancel();
        disarm_map_paint();
    });

    mod->subscribe(ANVIL_EVENT_RESUMED, []() {
        detail::shared().module_suspended.store(false, std::memory_order_release);
        g_dirty_frames = 2;
    });

    mod->info("edg-expand-core [edg_macro_actions]: initialized (D3D9 ImGui macro editor + CClickCustomButtonCommand + map paint)");
    return true;
}

}  // namespace edg::macro_actions

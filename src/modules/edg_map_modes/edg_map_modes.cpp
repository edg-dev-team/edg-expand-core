#include "modules/edg_map_modes/module.hpp"

// EDG Map Modes (edg-map-modes): read-only map mode expansion for EU4 1.37.5
// (Anvil API 2, 1.29+).
//
// Registers three custom map modes on anvil-map.modes:
//   1. edg-map-modes.cores      — 核心地图 (全核心/自治核心/他国持有核心/永久宣称/临时宣称 + 点选切国)
//   2. edg-map-modes.special    — 特有修正与建筑 (热重载外部配置 + 本国已拥有动态筛选浮窗)
//   3. edg-map-modes.dev_clicks — 提升发展度次数 (直读 CProvince 提升发展度数组 + 绿色梯度 + Tooltip)

#include <anvil/anvil.hpp>
#include <anvil/anvil_game.h>
#include <anvil/anvil_map.h>
#include <anvil/anvil_modset.h>
#include <anvil/anvil_panel.h>
#include <anvil/anvil_script.h>

#include "common.hpp"
#include "core/game_bridge.hpp"
#include "core/localisation.hpp"
#include "dev_clicks_reader.hpp"
#include "settings.gen.hpp"
#include "special_config.hpp"
#include "symbols.gen.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <vector>

namespace {

using namespace edg_map;

// --- Services & handles -----------------------------------------------------

const AnvilGameWorldService* g_world = nullptr;
const AnvilMapModesService* g_map = nullptr;
const AnvilScriptTriggersService* g_triggers = nullptr;
const AnvilPanelService* g_panels = nullptr;

bool g_panel_has_checkbox = false;
bool g_panel_has_heading = false;
bool g_panel_has_swatch = false;
bool g_panel_has_events = false;
bool g_world_has_country_name = false;
bool g_world_has_selected = false;
bool g_world_has_province_view = false;
bool g_world_has_localised = false;

const AnvilMapMode* g_mode_cores = nullptr;
const AnvilMapMode* g_mode_special = nullptr;
const AnvilMapMode* g_mode_dev_clicks = nullptr;

bool g_in_session = false;
bool g_game_ready = false;
DevClicksLayout g_dev_layout{};
std::unordered_map<std::string, std::optional<std::string>> g_loc_cache;

// --- Utility & localisation helpers -----------------------------------------

std::optional<std::string> try_world_localised(std::string_view key) {
    if (!g_in_session || g_world == nullptr || !g_world_has_localised || key.empty()) return std::nullopt;
    const std::string k(key);
    if (const auto it = g_loc_cache.find(k); it != g_loc_cache.end()) return it->second;

    std::array<char, 512> buf{};
    std::uint32_t len = 0;
    const AnvilResult r = g_world->localised(k.c_str(), buf.data(), static_cast<std::uint32_t>(buf.size()), &len);
    std::optional<std::string> res;
    if (r == ANVIL_OK && len > 0) {
        if (len < buf.size()) {
            res = std::string(buf.data(), len);
        } else {
            std::string big(len + 1, '\0');
            std::uint32_t len2 = 0;
            if (g_world->localised(k.c_str(), big.data(), static_cast<std::uint32_t>(big.size()), &len2) == ANVIL_OK &&
                len2 > 0) {
                big.resize(std::min<std::size_t>(len2, big.size() - 1));
                res = std::move(big);
            }
        }
    }
    g_loc_cache.emplace(k, res);
    return res;
}

std::string ui_tr(std::string_view i18n_id, const char* legacy_yml_key = nullptr) {
    if (legacy_yml_key != nullptr && *legacy_yml_key != '\0') {
        if (const auto v = try_world_localised(legacy_yml_key)) return *v;
    }
    const std::string std_yml = edg::core::yml_key_for_i18n_id(i18n_id);
    if (const auto v = try_world_localised(std_yml)) return *v;
    return edg::core::plugin_ui_i18n().lookup(i18n_id, g_panels, true);
}

std::string format_dev_clicks_value(const std::string& val_str) {
    if (const auto custom_unit = try_world_localised("EDG_MAP_DEV_CLICKS_UNIT")) {
        return custom_unit->empty() ? val_str : (val_str + " " + *custom_unit);
    }
    return edg::core::format_i18n_template(ui_tr(edg::core::i18n_key::map_dev_clicks_value), {{"value", val_str}});
}

bool valid_tag(const AnvilGameTag& tag) noexcept {
    return tag.text[0] != '\0' && tag.text[0] != '-' && tag.text[1] != '\0' && tag.text[2] != '\0';
}

bool same_tag(const AnvilGameTag& a, const AnvilGameTag& b) noexcept {
    return std::memcmp(a.text, b.text, 3) == 0;
}

std::string tag_to_string(const AnvilGameTag& tag) {
    return std::string(tag.text, strnlen(tag.text, 3));
}

std::string country_display_name(const AnvilGameTag& tag) {
    if (!valid_tag(tag)) return ui_tr(edg::core::i18n_key::map_none, "EDG_MAP_NONE");
    const std::string code = tag_to_string(tag);
    if (g_world != nullptr && g_world_has_country_name) {
        std::array<char, 128> buf{};
        std::uint32_t len = 0;
        if (g_world->country_name(code.c_str(), buf.data(), static_cast<std::uint32_t>(buf.size()), &len) ==
                ANVIL_OK &&
            len > 0) {
            return std::string(buf.data(), std::min<std::size_t>(len, buf.size() - 1));
        }
    }
    return code;
}

std::size_t write_tooltip_text(const std::string& text, char* out, std::size_t capacity) noexcept {
    if (out == nullptr || capacity == 0 || text.empty()) return 0;
    const std::size_t n = std::min(text.size(), capacity - 1);
    std::memcpy(out, text.data(), n);
    out[n] = '\0';
    return n;
}

bool eval_province_trigger(const AnvilScriptTrigger* trig, std::int32_t province_id, const AnvilGameTag& root) noexcept {
    if (g_triggers == nullptr || trig == nullptr || province_id <= 0) return false;
    AnvilScriptTriggerScope scope{};
    scope.size = sizeof(scope);
    scope.province = province_id;
    if (valid_tag(root)) std::memcpy(scope.root, root.text, 3);
    std::uint32_t result = 0;
    if (g_triggers->evaluate(anvil::Host{}.self(), trig, &scope, &result) != ANVIL_OK) return false;
    return result != 0;
}

AnvilScriptTrigger* compile_trigger(const std::string& text, const std::string& source) {
    if (g_triggers == nullptr || !g_game_ready) return nullptr;
    AnvilScriptTrigger* out = nullptr;
    const AnvilResult r = g_triggers->compile(anvil::Host{}.self(), text.c_str(), source.c_str(), &out);
    if (r != ANVIL_OK || out == nullptr) {
        anvil::Host{}.warn("trigger compile failed ({}): error {}", source, static_cast<int>(r));
        return nullptr;
    }
    (void)edg::core::post_read_compiled_trigger_seh(out);
    return out;
}

void release_trigger(AnvilScriptTrigger*& trig) noexcept {
    if (trig != nullptr && g_triggers != nullptr) {
        g_triggers->release(anvil::Host{}.self(), trig);
    }
    trig = nullptr;
}

// ============================================================================
// Mode 3: 提升发展度次数 (edg-map-modes.dev_clicks)
// ============================================================================

struct DevClicksModeState {
    std::vector<DevClicksResult> cache;
    std::uint64_t last_frame_refresh = 0;
    std::int32_t last_cap = 30;
};

DevClicksModeState g_dev_state;

void update_dev_clicks_legend() {
    if (g_map == nullptr || g_mode_dev_clicks == nullptr || !ANVIL_MAP_HAS(g_map, set_legend)) return;
    const std::int32_t cap = std::max<std::int32_t>(static_cast<std::int32_t>(cfg::map_modes_dev_clicks_max.get()), 5);
    g_dev_state.last_cap = cap;

    const std::int32_t neg_cap = dev_clicks_neg_cap(cap);
    const std::int32_t q1 = std::max<std::int32_t>(1, cap / 3);
    const std::int32_t q2 = std::max<std::int32_t>(q1 + 1, (cap * 2) / 3);

    const std::string neg_cap_s = std::to_string(neg_cap);
    std::string ln_max;
    if (const auto custom_neg = try_world_localised("EDG_MAP_DEV_CLICKS_NEG_SUFFIX")) {
        ln_max = format_dev_clicks_value("-" + neg_cap_s + "+") + *custom_neg;
    } else {
        ln_max = edg::core::format_i18n_template(ui_tr(edg::core::i18n_key::map_dev_clicks_neg_max),
                                                 {{"value", neg_cap_s}});
    }
    const std::string ln_1 = format_dev_clicks_value("-1");
    const std::string l0 = ui_tr(edg::core::i18n_key::map_dev_clicks_zero, "EDG_MAP_DEV_CLICKS_ZERO");
    const std::string l1 = format_dev_clicks_value("1");
    const std::string l2 = format_dev_clicks_value(std::to_string(q1));
    const std::string l3 = format_dev_clicks_value(std::to_string(q2));
    const std::string l4 = format_dev_clicks_value(std::to_string(cap) + "+");

    const AnvilMapLegendEntry entries[] = {
        {dev_clicks_color(-neg_cap, cap), 0, ln_max.c_str()},
        {dev_clicks_color(-1, cap), 0, ln_1.c_str()},
        {dev_clicks_color(0, cap), 0, l0.c_str()},
        {dev_clicks_color(1, cap), 0, l1.c_str()},
        {dev_clicks_color(q1, cap), 0, l2.c_str()},
        {dev_clicks_color(q2, cap), 0, l3.c_str()},
        {dev_clicks_color(cap, cap), 0, l4.c_str()},
    };
    g_map->set_legend(g_mode_dev_clicks, entries, static_cast<std::uint32_t>(std::size(entries)),
                      sizeof(AnvilMapLegendEntry));
}

void paint_dev_clicks() {
    if (!g_in_session || g_world == nullptr || g_map == nullptr || g_mode_dev_clicks == nullptr) return;
    const auto t0 = std::chrono::steady_clock::now();
    const std::int32_t limit = g_world->province_limit();
    if (limit <= 1) return;

    const std::int32_t cap = std::max<std::int32_t>(static_cast<std::int32_t>(cfg::map_modes_dev_clicks_max.get()), 5);
    if (cap != g_dev_state.last_cap) update_dev_clicks_legend();

    g_dev_state.cache.assign(static_cast<std::size_t>(limit), DevClicksResult{});
    std::vector<std::uint32_t> colors(static_cast<std::size_t>(limit), kNoColor);

    for (std::int32_t id = 1; id < limit; ++id) {
        AnvilGameProvince p{};
        p.size = sizeof(p);
        if (g_world->province(id, &p) != ANVIL_OK) continue;
        if ((p.flags & ANVIL_GAME_PROVINCE_LAND) == 0 || (p.flags & ANVIL_GAME_PROVINCE_WASTELAND) != 0) continue;

        DevClicksResult r{};
        read_province_dev_clicks_raw(&g_dev_layout, id, &r);
        g_dev_state.cache[static_cast<std::size_t>(id)] = r;
        colors[static_cast<std::size_t>(id)] = dev_clicks_color(r.total, cap);
    }

    g_map->set_colors(g_mode_dev_clicks, colors.data(), static_cast<std::uint32_t>(colors.size()));

    if (cfg::map_modes_debug_log.get()) {
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0);
        anvil::Host{}.info("dev_clicks painted {} provinces in {:.2f} ms", limit - 1,
                           static_cast<double>(us.count()) / 1000.0);
    }
}

std::size_t describe_dev_clicks(void*, const AnvilMapMode*, std::int32_t province, char* text, std::size_t capacity) {
    if (!g_in_session || g_world == nullptr || province <= 0) return 0;
    AnvilGameProvince p{};
    p.size = sizeof(p);
    if (g_world->province(province, &p) != ANVIL_OK) return 0;
    if ((p.flags & ANVIL_GAME_PROVINCE_LAND) == 0 || (p.flags & ANVIL_GAME_PROVINCE_WASTELAND) != 0) return 0;

    DevClicksResult live{};
    if (!read_province_dev_clicks_raw(&g_dev_layout, province, &live)) {
        if (static_cast<std::size_t>(province) < g_dev_state.cache.size()) {
            live = g_dev_state.cache[static_cast<std::size_t>(province)];
        }
    } else if (static_cast<std::size_t>(province) < g_dev_state.cache.size() &&
               g_dev_state.cache[static_cast<std::size_t>(province)].total != live.total) {
        // Immediate repaint if player just clicked dev while paused.
        paint_dev_clicks();
    }

    const std::string label = ui_tr(edg::core::i18n_key::map_dev_clicks_label, "EDG_MAP_DEV_CLICKS_LABEL");
    std::string line = label + ": " + format_dev_clicks_value(std::to_string(live.total));
    if (valid_tag(p.owner) && live.total != 0 && live.by_owner != live.total) {
        const std::string owner_label = ui_tr(edg::core::i18n_key::map_dev_clicks_owner, "EDG_MAP_DEV_CLICKS_OWNER");
        line += "\n" + owner_label + ": " + format_dev_clicks_value(std::to_string(live.by_owner));
    }
    return write_tooltip_text(line, text, capacity);
}

// ============================================================================
// Mode 2: 特有修正与建筑 (edg-map-modes.special)
// ============================================================================

constexpr std::uint64_t kSpecialRowOwnedOnlyList = 1;
constexpr std::uint64_t kSpecialRowHighlightOwnedOnly = 2;
constexpr std::uint64_t kSpecialRowSelectAll = 3;
constexpr std::uint64_t kSpecialRowSelectNone = 4;
constexpr std::uint64_t kSpecialRowReload = 5;
constexpr std::uint64_t kSpecialRowHeadingFilters = 6;
constexpr std::uint64_t kSpecialRowHeadingLegend = 7;
constexpr std::uint64_t kSpecialRowEntryBase = 1000;

struct FileStamp {
    std::filesystem::path path;
    std::uintmax_t size = 0;
    std::filesystem::file_time_type mtime{};
    bool operator==(const FileStamp&) const = default;
};

struct SpecialModeState {
    std::vector<SpecialEntryState> entries;
    std::vector<AnvilScriptTrigger*> compiled;
    std::vector<std::vector<std::uint16_t>> prov_matches;
    std::vector<std::uint8_t> prov_owned_by_player;
    std::vector<std::uint8_t> prov_is_paintable_land;

    std::vector<std::filesystem::path> mod_folders;
    std::vector<FileStamp> last_stamps;
    bool mod_folders_read = false;
    bool using_builtin_fallback = false;

    AnvilPanel* panel = nullptr;
    bool owned_only_list = true;
    bool highlight_owned_only = false;
    bool filters_open = true;
    bool legend_open = true;
};

SpecialModeState g_special;

std::string lower_ascii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

void read_enabled_mod_folders() {
    if (g_special.mod_folders_read) return;
    g_special.mod_folders_read = true;
    const anvil::Host host;
    const auto modset = host.service_table<AnvilModsetService>(ANVIL_MODSET_SERVICE, ANVIL_MODSET_SERVICE_VERSION);
    if (!modset.has(&AnvilModsetService::folder)) return;

    const std::uint32_t count = modset.call(&AnvilModsetService::count);
    for (std::uint32_t i = 0; i < count; ++i) {
        const char* folder = nullptr;
        if (modset.call(&AnvilModsetService::folder, i, &folder) == ANVIL_OK && folder != nullptr && *folder != '\0') {
            const std::string_view utf8(folder);
            g_special.mod_folders.emplace_back(std::u8string(utf8.begin(), utf8.end()));
        }
    }
}

std::vector<FileStamp> scan_special_config_files() {
    read_enabled_mod_folders();
    // Later mod overrides earlier mod's file with the same lowercase filename.
    std::map<std::string, std::filesystem::path> by_name;
    for (const auto& mod_dir : g_special.mod_folders) {
        const std::filesystem::path cfg_dir = mod_dir / "edg_map_modes";
        std::error_code ec;
        if (!std::filesystem::is_directory(cfg_dir, ec)) continue;
        for (const auto& de : std::filesystem::directory_iterator(cfg_dir, ec)) {
            if (!de.is_regular_file(ec)) continue;
            const std::filesystem::path p = de.path();
            if (lower_ascii(p.extension().string()) != ".txt") continue;
            by_name[lower_ascii(p.filename().string())] = p;
        }
    }

    std::vector<FileStamp> stamps;
    for (const auto& [name, path] : by_name) {
        std::error_code ec;
        FileStamp st;
        st.path = path;
        st.size = std::filesystem::file_size(path, ec);
        if (ec || st.size > (1024u * 1024u)) continue;
        st.mtime = std::filesystem::last_write_time(path, ec);
        if (ec) continue;
        stamps.push_back(std::move(st));
    }
    return stamps;
}

void release_special_triggers() {
    for (auto*& t : g_special.compiled) release_trigger(t);
    g_special.compiled.clear();
}

void compile_special_triggers() {
    release_special_triggers();
    g_special.compiled.resize(g_special.entries.size(), nullptr);
    if (!g_game_ready || g_triggers == nullptr) return;
    for (std::size_t i = 0; i < g_special.entries.size(); ++i) {
        const auto& cfg = g_special.entries[i].config;
        std::string src = "edg-map-modes:" + cfg.id;
        for (char& c : src) {
            if (c < 0x20 || c > 0x7E) c = '?';
        }
        g_special.compiled[i] = compile_trigger(cfg.trigger_text, src);
    }
}

void resolve_special_entry_label(SpecialEntryState& e) {
    if (!e.config.label_key.empty()) {
        if (const auto v = try_world_localised(e.config.label_key)) {
            e.resolved_label = *v;
            return;
        }
        if (e.config.kind == SpecialEntryKind::Building && !e.config.key.empty() &&
            e.config.label_key == "building_" + e.config.key) {
            if (const auto v = try_world_localised(e.config.key)) {
                e.resolved_label = *v;
                return;
            }
        }
    } else if (!e.config.label.empty() && looks_like_loc_key(e.config.label)) {
        if (const auto v = try_world_localised(e.config.label)) {
            e.resolved_label = *v;
            return;
        }
    }

    if (!e.config.label.empty()) e.resolved_label = e.config.label;
    else if (!e.config.label_key.empty()) e.resolved_label = e.config.label_key;
    else e.resolved_label = e.config.id;
}

void resolve_all_special_labels() {
    for (auto& e : g_special.entries) resolve_special_entry_label(e);
}

bool reload_special_configs(bool force) {
    const std::vector<FileStamp> now = scan_special_config_files();
    if (!force && !g_special.entries.empty() && now == g_special.last_stamps) return false;
    g_special.last_stamps = now;

    // Preserve previous checkbox states by entry id.
    std::map<std::string, bool> prev_enabled;
    for (const auto& e : g_special.entries) prev_enabled[e.config.id] = e.enabled;

    std::vector<SpecialEntryConfig> parsed;
    std::vector<std::string> warnings;
    if (now.empty()) {
        parsed = default_special_entries();
        g_special.using_builtin_fallback = true;
    } else {
        g_special.using_builtin_fallback = false;
        for (const auto& st : now) {
            std::ifstream in(st.path, std::ios::binary);
            std::ostringstream ss;
            ss << in.rdbuf();
            const std::u8string u8 = st.path.filename().u8string();
            const std::string src_name(reinterpret_cast<const char*>(u8.data()), u8.size());
            parse_special_config(ss.str(), src_name, parsed, warnings);
        }
        if (parsed.empty()) {
            parsed = default_special_entries();
            g_special.using_builtin_fallback = true;
        }
    }

    const anvil::Host host;
    for (const auto& w : warnings) host.warn("special config: {}", w);

    g_special.entries.clear();
    g_special.entries.reserve(parsed.size());
    for (auto& cfg : parsed) {
        bool en = true;
        if (const auto it = prev_enabled.find(cfg.id); it != prev_enabled.end()) en = it->second;
        SpecialEntryState st{std::move(cfg), en, 0, 0, {}};
        resolve_special_entry_label(st);
        g_special.entries.push_back(std::move(st));
    }

    compile_special_triggers();
    host.info("edg-map-modes: loaded {} special province entries ({})", g_special.entries.size(),
              g_special.using_builtin_fallback ? "builtin defaults" : "external config");
    return true;
}

void paint_special_from_cache();
void rebuild_special_panel();

void recompute_special_provinces() {
    if (!g_in_session || g_world == nullptr || g_map == nullptr || g_mode_special == nullptr) return;
    const auto t0 = std::chrono::steady_clock::now();
    reload_special_configs(false);
    resolve_all_special_labels();

    const std::int32_t limit = g_world->province_limit();
    if (limit <= 1) return;

    AnvilGameTag player{};
    const bool has_player = g_world->player(&player) == ANVIL_OK && valid_tag(player);

    g_special.prov_matches.assign(static_cast<std::size_t>(limit), {});
    g_special.prov_owned_by_player.assign(static_cast<std::size_t>(limit), 0);
    g_special.prov_is_paintable_land.assign(static_cast<std::size_t>(limit), 0);
    for (auto& e : g_special.entries) {
        e.owned_count = 0;
        e.world_count = 0;
    }

    for (std::int32_t id = 1; id < limit; ++id) {
        AnvilGameProvince p{};
        p.size = sizeof(p);
        if (g_world->province(id, &p) != ANVIL_OK) continue;
        if ((p.flags & ANVIL_GAME_PROVINCE_LAND) == 0 || (p.flags & ANVIL_GAME_PROVINCE_WASTELAND) != 0) continue;

        g_special.prov_is_paintable_land[static_cast<std::size_t>(id)] = 1;
        const bool is_owned = has_player && same_tag(p.owner, player);
        g_special.prov_owned_by_player[static_cast<std::size_t>(id)] = is_owned ? 1 : 0;

        auto& matches = g_special.prov_matches[static_cast<std::size_t>(id)];
        for (std::size_t ei = 0; ei < g_special.entries.size(); ++ei) {
            if (ei >= g_special.compiled.size() || g_special.compiled[ei] == nullptr) continue;
            if (eval_province_trigger(g_special.compiled[ei], id, player)) {
                matches.push_back(static_cast<std::uint16_t>(ei));
                ++g_special.entries[ei].world_count;
                if (is_owned) ++g_special.entries[ei].owned_count;
            }
        }
    }

    paint_special_from_cache();
    rebuild_special_panel();

    if (cfg::map_modes_debug_log.get()) {
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0);
        anvil::Host{}.info("special map evaluated {} entries across {} provinces in {:.2f} ms",
                           g_special.entries.size(), limit - 1, static_cast<double>(us.count()) / 1000.0);
    }
}

void paint_special_from_cache() {
    if (!g_in_session || g_map == nullptr || g_mode_special == nullptr) return;
    const std::size_t n = g_special.prov_matches.size();
    if (n <= 1) return;

    const bool grey = cfg::map_modes_unrelated_land_grey.get();
    std::vector<std::uint32_t> colors(n, kNoColor);
    for (std::size_t id = 1; id < n; ++id) {
        if (g_special.prov_is_paintable_land[id] == 0) continue;
        colors[id] = pick_special_color(g_special.entries, g_special.prov_matches[id], g_special.owned_only_list,
                                        g_special.prov_owned_by_player[id] != 0, g_special.highlight_owned_only, grey);
    }
    g_map->set_colors(g_mode_special, colors.data(), static_cast<std::uint32_t>(colors.size()));
}

void rebuild_special_panel() {
    if (g_panels == nullptr || g_special.panel == nullptr) return;

    std::vector<std::string> texts;
    texts.reserve(g_special.entries.size() * 3 + 16);
    std::vector<AnvilPanelRow> rows;
    rows.reserve(g_special.entries.size() * 2 + 16);

    auto push_text_buf = [&](std::string s) -> const char* {
        texts.push_back(std::move(s));
        return texts.back().c_str();
    };

    auto add_toggle = [&](std::uint64_t id, const std::string& label, bool checked, std::uint32_t indent = 0) {
        AnvilPanelRow r{};
        if (g_panel_has_checkbox) {
            r.kind = ANVIL_PANEL_CHECKBOX;
            r.label = push_text_buf(label);
            r.id = id;
            r.state = checked ? 1u : 0u;
            r.indent = indent;
        } else {
            r.kind = ANVIL_PANEL_BUTTON;
            r.label = push_text_buf((checked ? "[✓] " : "[ ] ") + label);
            r.id = id;
        }
        rows.push_back(r);
    };

    add_toggle(kSpecialRowOwnedOnlyList,
               ui_tr(edg::core::i18n_key::map_special_owned_only_list, "EDG_MAP_SPECIAL_OWNED_ONLY_LIST"),
               g_special.owned_only_list);
    add_toggle(kSpecialRowHighlightOwnedOnly,
               ui_tr(edg::core::i18n_key::map_special_highlight_owned, "EDG_MAP_SPECIAL_HIGHLIGHT_OWNED"),
               g_special.highlight_owned_only);

    {
        AnvilPanelRow b{};
        b.kind = ANVIL_PANEL_BUTTON;
        b.label = push_text_buf(ui_tr(edg::core::i18n_key::map_special_select_all, "EDG_MAP_SPECIAL_SELECT_ALL"));
        b.id = kSpecialRowSelectAll;
        rows.push_back(b);
    }
    {
        AnvilPanelRow b{};
        b.kind = ANVIL_PANEL_BUTTON;
        b.label = push_text_buf(ui_tr(edg::core::i18n_key::map_special_select_none, "EDG_MAP_SPECIAL_SELECT_NONE"));
        b.id = kSpecialRowSelectNone;
        rows.push_back(b);
    }
    {
        AnvilPanelRow b{};
        b.kind = ANVIL_PANEL_BUTTON;
        b.label = push_text_buf(ui_tr(edg::core::i18n_key::map_special_reload, "EDG_MAP_SPECIAL_RELOAD"));
        b.id = kSpecialRowReload;
        rows.push_back(b);
    }
    {
        AnvilPanelRow sep{};
        sep.kind = ANVIL_PANEL_SEPARATOR;
        rows.push_back(sep);
    }

    std::size_t visible_count = 0;
    for (const auto& e : g_special.entries) {
        if (is_entry_visible_in_panel(e, g_special.owned_only_list)) ++visible_count;
    }

    if (g_panel_has_heading) {
        AnvilPanelRow h{};
        h.kind = ANVIL_PANEL_HEADING;
        h.label = push_text_buf(ui_tr(edg::core::i18n_key::map_special_heading_filters, "EDG_MAP_SPECIAL_HEADING_FILTERS"));
        h.value = push_text_buf(std::to_string(visible_count) + " / " + std::to_string(g_special.entries.size()));
        h.id = kSpecialRowHeadingFilters;
        h.state = g_special.filters_open ? 1u : 0u;
        rows.push_back(h);
    }

    if (!g_panel_has_heading || g_special.filters_open) {
        if (visible_count == 0) {
            AnvilPanelRow msg{};
            msg.kind = ANVIL_PANEL_TEXT;
            msg.label = push_text_buf(
                g_special.owned_only_list
                    ? ui_tr(edg::core::i18n_key::map_special_empty_owned, "EDG_MAP_SPECIAL_EMPTY_OWNED")
                    : ui_tr(edg::core::i18n_key::map_special_empty_all, "EDG_MAP_SPECIAL_EMPTY_ALL"));
            rows.push_back(msg);
        } else {
            const std::string owned_tag = ui_tr(edg::core::i18n_key::map_special_owned_tag, "EDG_MAP_SPECIAL_OWNED_TAG");
            const std::string world_tag = ui_tr(edg::core::i18n_key::map_special_world_tag, "EDG_MAP_SPECIAL_WORLD_TAG");
            for (std::size_t i = 0; i < g_special.entries.size(); ++i) {
                const auto& e = g_special.entries[i];
                if (!is_entry_visible_in_panel(e, g_special.owned_only_list)) continue;
                const std::string caption = entry_display_label(e) + " (" + owned_tag + " " +
                                            std::to_string(e.owned_count) + " / " + world_tag + " " +
                                            std::to_string(e.world_count) + ")";
                add_toggle(kSpecialRowEntryBase + i, caption, e.enabled, g_panel_has_heading ? 1u : 0u);
            }
        }
    }

    if (visible_count > 0) {
        AnvilPanelRow sep{};
        sep.kind = ANVIL_PANEL_SEPARATOR;
        rows.push_back(sep);

        if (g_panel_has_heading) {
            AnvilPanelRow h{};
            h.kind = ANVIL_PANEL_HEADING;
            h.label = push_text_buf(ui_tr(edg::core::i18n_key::map_special_heading_legend, "EDG_MAP_SPECIAL_HEADING_LEGEND"));
            h.id = kSpecialRowHeadingLegend;
            h.state = g_special.legend_open ? 1u : 0u;
            rows.push_back(h);
        }

        if (!g_panel_has_heading || g_special.legend_open) {
            const std::string txt_on = ui_tr(edg::core::i18n_key::map_special_enabled, "EDG_MAP_SPECIAL_ENABLED");
            const std::string txt_off = ui_tr(edg::core::i18n_key::map_special_disabled, "EDG_MAP_SPECIAL_DISABLED");
            for (const auto& e : g_special.entries) {
                if (!is_entry_visible_in_panel(e, g_special.owned_only_list)) continue;
                AnvilPanelRow sw{};
                sw.kind = g_panel_has_swatch ? ANVIL_PANEL_SWATCH : ANVIL_PANEL_TEXT;
                sw.label = push_text_buf(entry_display_label(e));
                sw.value = push_text_buf(e.enabled ? txt_on : txt_off);
                sw.color = e.config.color;
                sw.indent = g_panel_has_heading ? 1u : 0u;
                rows.push_back(sw);
            }
        }
    }

    const std::uint32_t row_size =
        g_panel_has_checkbox ? static_cast<std::uint32_t>(ANVIL_PANEL_ROW_SIZE_2) : sizeof(AnvilPanelRow);
    g_panels->set_rows(g_special.panel, rows.data(), static_cast<std::uint32_t>(rows.size()), row_size);
}

void handle_special_action(std::uint64_t id, bool from_checkbox, std::uint32_t new_state) {
    if (id == kSpecialRowOwnedOnlyList) {
        g_special.owned_only_list = from_checkbox ? (new_state != 0) : !g_special.owned_only_list;
        paint_special_from_cache();
        rebuild_special_panel();
    } else if (id == kSpecialRowHighlightOwnedOnly) {
        g_special.highlight_owned_only = from_checkbox ? (new_state != 0) : !g_special.highlight_owned_only;
        paint_special_from_cache();
        rebuild_special_panel();
    } else if (id == kSpecialRowSelectAll) {
        for (auto& e : g_special.entries) {
            if (is_entry_visible_in_panel(e, g_special.owned_only_list)) e.enabled = true;
        }
        paint_special_from_cache();
        rebuild_special_panel();
    } else if (id == kSpecialRowSelectNone) {
        for (auto& e : g_special.entries) {
            if (is_entry_visible_in_panel(e, g_special.owned_only_list)) e.enabled = false;
        }
        paint_special_from_cache();
        rebuild_special_panel();
    } else if (id == kSpecialRowReload) {
        edg::core::plugin_ui_i18n().reload(g_panels, true);
        g_loc_cache.clear();
        update_dev_clicks_legend();
        reload_special_configs(true);
        recompute_special_provinces();
    } else if (id == kSpecialRowHeadingFilters && from_checkbox) {
        g_special.filters_open = new_state != 0;
        rebuild_special_panel();
    } else if (id == kSpecialRowHeadingLegend && from_checkbox) {
        g_special.legend_open = new_state != 0;
        rebuild_special_panel();
    } else if (id >= kSpecialRowEntryBase) {
        const std::size_t idx = static_cast<std::size_t>(id - kSpecialRowEntryBase);
        if (idx < g_special.entries.size()) {
            g_special.entries[idx].enabled = from_checkbox ? (new_state != 0) : !g_special.entries[idx].enabled;
            paint_special_from_cache();
            rebuild_special_panel();
        }
    }
}

void on_special_click(void*, std::uint64_t id) { handle_special_action(id, false, 0); }

void on_special_event(void*, const AnvilPanelEvent* ev) {
    if (ev == nullptr) return;
    if (ev->kind == ANVIL_PANEL_EVENT_CHANGED) {
        handle_special_action(ev->id, true, ev->state);
    }
}

std::size_t describe_special(void*, const AnvilMapMode*, std::int32_t province, char* text, std::size_t capacity) {
    if (!g_in_session || province <= 0 || static_cast<std::size_t>(province) >= g_special.prov_matches.size()) return 0;
    if (g_special.prov_is_paintable_land[static_cast<std::size_t>(province)] == 0) return 0;

    const auto active = active_special_matches(
        g_special.entries, g_special.prov_matches[static_cast<std::size_t>(province)], g_special.owned_only_list,
        g_special.prov_owned_by_player[static_cast<std::size_t>(province)] != 0, g_special.highlight_owned_only);
    if (active.empty()) return 0;

    std::string out;
    for (std::size_t i = 0; i < active.size(); ++i) {
        if (i > 0) out += '\n';
        out += entry_display_label(g_special.entries[active[i]]);
    }
    return write_tooltip_text(out, text, capacity);
}

// ============================================================================
// Mode 1: 核心地图 (edg-map-modes.cores) + 选定国家动态展示
// ============================================================================

constexpr std::uint64_t kCoreRowFollowSelection = 1;
constexpr std::uint64_t kCoreRowResetPlayer = 2;

struct CoreModeState {
    AnvilScriptTrigger* trig_state_core = nullptr;
    AnvilScriptTrigger* trig_core = nullptr;
    AnvilScriptTrigger* trig_perm_claim = nullptr;
    AnvilScriptTrigger* trig_claim = nullptr;

    AnvilGameTag target_tag{};
    bool target_explicit = false;
    bool follow_selection = true;
    std::int32_t last_selected_prov = 0;

    std::vector<CoreCategory> cache;
    std::array<std::uint32_t, 6> counts{};

    AnvilPanel* panel = nullptr;
};

CoreModeState g_cores;

void compile_core_triggers() {
    if (!g_game_ready || g_triggers == nullptr) return;
    if (g_cores.trig_state_core == nullptr) {
        g_cores.trig_state_core = compile_trigger("is_state_core = ROOT", "edg-map-modes:is_state_core");
    }
    if (g_cores.trig_core == nullptr) {
        g_cores.trig_core = compile_trigger("is_core = ROOT", "edg-map-modes:is_core");
    }
    if (g_cores.trig_perm_claim == nullptr) {
        g_cores.trig_perm_claim = compile_trigger("is_permanent_claim = ROOT", "edg-map-modes:is_permanent_claim");
    }
    if (g_cores.trig_claim == nullptr) {
        g_cores.trig_claim = compile_trigger("is_claim = ROOT", "edg-map-modes:is_claim");
    }
}

void rebuild_core_panel() {
    if (g_panels == nullptr || g_cores.panel == nullptr) return;

    std::vector<std::string> texts;
    texts.reserve(20);
    std::vector<AnvilPanelRow> rows;
    rows.reserve(16);

    auto push_text = [&](std::string s) -> const char* {
        texts.push_back(std::move(s));
        return texts.back().c_str();
    };

    const std::string target_disp =
        valid_tag(g_cores.target_tag) ? (country_display_name(g_cores.target_tag) + " (" + tag_to_string(g_cores.target_tag) + ")")
                                      : ui_tr(edg::core::i18n_key::map_none, "EDG_MAP_NONE");

    {
        AnvilPanelRow r{};
        r.kind = ANVIL_PANEL_TEXT;
        r.label = push_text(ui_tr(edg::core::i18n_key::map_core_target_country, "EDG_MAP_CORE_TARGET_COUNTRY"));
        r.value = push_text(target_disp);
        rows.push_back(r);
    }
    {
        const std::string follow_lbl =
            ui_tr(edg::core::i18n_key::map_core_follow_select, "EDG_MAP_CORE_FOLLOW_SELECT");
        AnvilPanelRow r{};
        if (g_panel_has_checkbox) {
            r.kind = ANVIL_PANEL_CHECKBOX;
            r.label = push_text(follow_lbl);
            r.id = kCoreRowFollowSelection;
            r.state = g_cores.follow_selection ? 1u : 0u;
        } else {
            r.kind = ANVIL_PANEL_BUTTON;
            r.label = push_text(std::string(g_cores.follow_selection ? "[✓] " : "[ ] ") + follow_lbl);
            r.id = kCoreRowFollowSelection;
        }
        rows.push_back(r);
    }
    {
        AnvilPanelRow b{};
        b.kind = ANVIL_PANEL_BUTTON;
        b.label = push_text(ui_tr(edg::core::i18n_key::map_core_reset_player, "EDG_MAP_CORE_RESET_PLAYER"));
        b.id = kCoreRowResetPlayer;
        rows.push_back(b);
    }
    {
        AnvilPanelRow sep{};
        sep.kind = ANVIL_PANEL_SEPARATOR;
        rows.push_back(sep);
    }

    const CoreCategory order[] = {
        CoreCategory::StateCore,       CoreCategory::TerritorialCore, CoreCategory::ForeignHeldCore,
        CoreCategory::PermanentClaim,  CoreCategory::TemporaryClaim,
    };
    const std::string unit_prov = ui_tr(edg::core::i18n_key::map_unit_provinces, "EDG_MAP_UNIT_PROVINCES");
    for (const CoreCategory cat : order) {
        AnvilPanelRow sw{};
        sw.kind = g_panel_has_swatch ? ANVIL_PANEL_SWATCH : ANVIL_PANEL_TEXT;
        sw.label = push_text(ui_tr(core_category_i18n_id(cat), core_category_loc_key(cat)));
        sw.value = push_text(std::to_string(g_cores.counts[static_cast<std::size_t>(cat)]) + " " + unit_prov);
        sw.color = core_category_color(cat, true);
        rows.push_back(sw);
    }

    const std::uint32_t row_size =
        g_panel_has_checkbox ? static_cast<std::uint32_t>(ANVIL_PANEL_ROW_SIZE_2) : sizeof(AnvilPanelRow);
    g_panels->set_rows(g_cores.panel, rows.data(), static_cast<std::uint32_t>(rows.size()), row_size);
}

void resolve_core_target_to_player() {
    AnvilGameTag player{};
    if (g_world != nullptr && g_world->player(&player) == ANVIL_OK && valid_tag(player)) {
        g_cores.target_tag = player;
    } else {
        g_cores.target_tag = AnvilGameTag{};
    }
    g_cores.target_explicit = false;
}

void paint_cores() {
    if (!g_in_session || g_world == nullptr || g_map == nullptr || g_mode_cores == nullptr) return;
    const auto t0 = std::chrono::steady_clock::now();
    compile_core_triggers();

    if (!valid_tag(g_cores.target_tag)) resolve_core_target_to_player();
    const std::int32_t limit = g_world->province_limit();
    if (limit <= 1) return;

    g_cores.cache.assign(static_cast<std::size_t>(limit), CoreCategory::Unrelated);
    g_cores.counts.fill(0);
    std::vector<std::uint32_t> colors(static_cast<std::size_t>(limit), kNoColor);

    const bool has_target = valid_tag(g_cores.target_tag);
    const bool grey = cfg::map_modes_unrelated_land_grey.get();

    for (std::int32_t id = 1; id < limit; ++id) {
        AnvilGameProvince p{};
        p.size = sizeof(p);
        if (g_world->province(id, &p) != ANVIL_OK) continue;
        if ((p.flags & ANVIL_GAME_PROVINCE_LAND) == 0 || (p.flags & ANVIL_GAME_PROVINCE_WASTELAND) != 0) continue;

        CoreCategory cat = CoreCategory::Unrelated;
        if (has_target) {
            const bool owned_by_root = same_tag(p.owner, g_cores.target_tag);
            bool is_state_core = false;
            bool is_core = false;
            if (owned_by_root) {
                is_state_core = eval_province_trigger(g_cores.trig_state_core, id, g_cores.target_tag);
                if (is_state_core) {
                    is_core = true;
                } else {
                    is_core = eval_province_trigger(g_cores.trig_core, id, g_cores.target_tag);
                }
            } else {
                is_core = eval_province_trigger(g_cores.trig_core, id, g_cores.target_tag);
            }

            bool is_perm_claim = false;
            bool is_claim = false;
            if (!is_core) {
                is_perm_claim = eval_province_trigger(g_cores.trig_perm_claim, id, g_cores.target_tag);
                if (!is_perm_claim) {
                    is_claim = eval_province_trigger(g_cores.trig_claim, id, g_cores.target_tag);
                }
            }

            cat = classify_core(owned_by_root, is_state_core, is_core, is_perm_claim, is_claim);
        }

        g_cores.cache[static_cast<std::size_t>(id)] = cat;
        ++g_cores.counts[static_cast<std::size_t>(cat)];
        colors[static_cast<std::size_t>(id)] = core_category_color(cat, grey);
    }

    g_map->set_colors(g_mode_cores, colors.data(), static_cast<std::uint32_t>(colors.size()));
    rebuild_core_panel();

    if (cfg::map_modes_debug_log.get()) {
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0);
        anvil::Host{}.info("core map painted for {} across {} provinces in {:.2f} ms",
                           tag_to_string(g_cores.target_tag), limit - 1, static_cast<double>(us.count()) / 1000.0);
    }
}

void poll_core_selected_country() {
    if (!g_in_session || g_world == nullptr || !g_cores.follow_selection) return;
    std::int32_t sel = 0;
    bool got = false;
    if (g_world_has_selected && g_world->selected_province(&sel) == ANVIL_OK && sel > 0) {
        got = true;
    } else if (g_world_has_province_view && g_world->province_view(&sel) == ANVIL_OK && sel > 0) {
        got = true;
    }
    if (!got || sel == g_cores.last_selected_prov) return;
    g_cores.last_selected_prov = sel;

    AnvilGameProvince p{};
    p.size = sizeof(p);
    if (g_world->province(sel, &p) != ANVIL_OK || !valid_tag(p.owner)) return;
    if (same_tag(p.owner, g_cores.target_tag)) return;

    g_cores.target_tag = p.owner;
    g_cores.target_explicit = true;
    paint_cores();
}

void handle_core_action(std::uint64_t id, bool from_checkbox, std::uint32_t new_state) {
    if (id == kCoreRowFollowSelection) {
        g_cores.follow_selection = from_checkbox ? (new_state != 0) : !g_cores.follow_selection;
        rebuild_core_panel();
    } else if (id == kCoreRowResetPlayer) {
        resolve_core_target_to_player();
        paint_cores();
    }
}

void on_core_click(void*, std::uint64_t id) { handle_core_action(id, false, 0); }

void on_core_event(void*, const AnvilPanelEvent* ev) {
    if (ev == nullptr) return;
    if (ev->kind == ANVIL_PANEL_EVENT_CHANGED) {
        handle_core_action(ev->id, true, ev->state);
    }
}

std::size_t describe_cores(void*, const AnvilMapMode*, std::int32_t province, char* text, std::size_t capacity) {
    if (!g_in_session || g_world == nullptr || province <= 0 ||
        static_cast<std::size_t>(province) >= g_cores.cache.size()) {
        return 0;
    }
    AnvilGameProvince p{};
    p.size = sizeof(p);
    if (g_world->province(province, &p) != ANVIL_OK) return 0;
    if ((p.flags & ANVIL_GAME_PROVINCE_LAND) == 0 || (p.flags & ANVIL_GAME_PROVINCE_WASTELAND) != 0) return 0;
    if (!valid_tag(g_cores.target_tag)) return 0;

    const CoreCategory cat = g_cores.cache[static_cast<std::size_t>(province)];
    const std::string cat_label = ui_tr(core_category_i18n_id(cat), core_category_loc_key(cat));
    std::string line = country_display_name(g_cores.target_tag) + ": " + cat_label;
    if (cat == CoreCategory::ForeignHeldCore && valid_tag(p.owner)) {
        const std::string held_by = ui_tr(edg::core::i18n_key::map_core_held_by, "EDG_MAP_CORE_HELD_BY");
        const std::string owner_disp = country_display_name(p.owner);
        line += edg::core::format_i18n_template(ui_tr(edg::core::i18n_key::map_core_held_by_clause),
                                                {{"label", held_by}, {"owner", owner_disp}});
    }
    return write_tooltip_text(line, text, capacity);
}

// ============================================================================
// Panel visibility & plugin lifecycle
// ============================================================================

void ensure_panels_created() {
    if (g_panels == nullptr) return;
    if (g_special.panel == nullptr) {
        const std::string title = ui_tr(edg::core::i18n_key::map_special_panel_title);
        if (g_panels->create(title.c_str(), &g_special.panel) == ANVIL_OK &&
            g_special.panel != nullptr) {
            g_panels->on_click(g_special.panel, &on_special_click, nullptr);
            if (g_panel_has_events) g_panels->on_event(g_special.panel, &on_special_event, nullptr);
        }
    }
    if (g_cores.panel == nullptr) {
        const std::string title = ui_tr(edg::core::i18n_key::map_core_panel_title);
        if (g_panels->create(title.c_str(), &g_cores.panel) == ANVIL_OK &&
            g_cores.panel != nullptr) {
            g_panels->on_click(g_cores.panel, &on_core_click, nullptr);
            if (g_panel_has_events) g_panels->on_event(g_cores.panel, &on_core_event, nullptr);
        }
    }
}

void hide_all_panels() {
    if (g_panels == nullptr) return;
    if (g_special.panel != nullptr) g_panels->show(g_special.panel, 0);
    if (g_cores.panel != nullptr) g_panels->show(g_cores.panel, 0);
}

void init_dev_layout(anvil::Host& host) {
    g_dev_layout.root = host.data(sym::root);
    g_dev_layout.provinces = static_cast<std::uint32_t>(sym::prov_lookup.provinces);
    g_dev_layout.stride = static_cast<std::uint32_t>(sym::prov_lookup.stride);
    g_dev_layout.own_id = static_cast<std::uint32_t>(sym::prov_lookup.own_id);
    g_dev_layout.owner = static_cast<std::uint32_t>(sym::prov_owner_improved.owner);
    g_dev_layout.improved_data = static_cast<std::uint32_t>(sym::prov_owner_improved.improved_data);
    g_dev_layout.improved_size = static_cast<std::uint32_t>(sym::prov_owner_improved.improved_size);
}

void bind_map_services_and_register(anvil::Host& host) {
    const auto world = host.service_table<AnvilGameWorldService>(ANVIL_GAME_WORLD_SERVICE,
                                                                 ANVIL_GAME_WORLD_SERVICE_VERSION);
    const auto map = host.service_table<AnvilMapModesService>(ANVIL_MAP_MODES_SERVICE,
                                                              ANVIL_MAP_MODES_SERVICE_VERSION);
    if (!world || !map) {
        host.warn("edg-expand-core [edg_map_modes]: anvil-game.world or anvil-map.modes unavailable; map modes disabled");
        return;
    }
    if (!world.has(&AnvilGameWorldService::player) || !world.has(&AnvilGameWorldService::province_limit) ||
        !world.has(&AnvilGameWorldService::province) || !map.has(&AnvilMapModesService::register_mode) ||
        !map.has(&AnvilMapModesService::set_colors) || !map.has(&AnvilMapModesService::shown)) {
        host.warn("edg-expand-core [edg_map_modes]: anvil-game.world or anvil-map.modes missing required functions");
        return;
    }

    g_world = world.data();
    g_map = map.data();
    g_world_has_country_name = world.has(&AnvilGameWorldService::country_name);
    g_world_has_selected = world.has(&AnvilGameWorldService::selected_province);
    g_world_has_province_view = world.has(&AnvilGameWorldService::province_view);
    g_world_has_localised = world.has(&AnvilGameWorldService::localised);

    g_triggers = host.service_table<AnvilScriptTriggersService>(ANVIL_SCRIPT_TRIGGERS_SERVICE,
                                                                ANVIL_SCRIPT_TRIGGERS_SERVICE_VERSION)
                     .get();
    if (g_triggers == nullptr) {
        host.warn("edg-expand-core [edg_map_modes]: anvil-script.triggers unavailable; Core Map and Special Map will stay empty");
    }

    g_panels = host.service<AnvilPanelService>(ANVIL_PANEL_SERVICE, ANVIL_PANEL_SERVICE_VERSION);
    if (g_panels != nullptr && !ANVIL_PANEL_HAS(g_panels, shown)) g_panels = nullptr;
    if (g_panels != nullptr) {
        g_panel_has_events = ANVIL_PANEL_HAS(g_panels, on_event);
        g_panel_has_checkbox = ANVIL_PANEL_SUPPORTS(g_panels, ANVIL_PANEL_CAN_CHECKBOX);
        g_panel_has_heading = ANVIL_PANEL_SUPPORTS(g_panels, ANVIL_PANEL_CAN_HEADING);
        g_panel_has_swatch = ANVIL_PANEL_SUPPORTS(g_panels, ANVIL_PANEL_CAN_SWATCH) || g_panel_has_events;
    }

    // Register Mode 1: 核心地图 / Core Map
    {
        const std::string lbl = ui_tr(edg::core::i18n_key::map_core_mode_label);
        const std::string desc = ui_tr(edg::core::i18n_key::map_core_mode_desc);
        AnvilMapModeInfo info{};
        info.size = sizeof(info);
        info.tab = ANVIL_MAP_TAB_4;
        info.id = "edg-expand-core.cores";
        info.label = lbl.c_str();
        info.description = desc.c_str();
        info.sprite = "GFX_mapmode_states_territories";
        info.describe = &describe_cores;
        if (const AnvilResult r = g_map->register_mode(&info, &g_mode_cores); r != ANVIL_OK) {
            host.warn("edg-expand-core [edg_map_modes]: register_mode cores failed: {}", static_cast<int>(r));
        }
    }

    // Register Mode 2: 特有修正与建筑 / Special Modifiers & Buildings
    {
        const std::string lbl = ui_tr(edg::core::i18n_key::map_special_mode_label);
        const std::string desc = ui_tr(edg::core::i18n_key::map_special_mode_desc);
        AnvilMapModeInfo info{};
        info.size = sizeof(info);
        info.tab = ANVIL_MAP_TAB_4;
        info.id = "edg-expand-core.special";
        info.label = lbl.c_str();
        info.description = desc.c_str();
        info.sprite = "GFX_mapmode_buildings";
        info.describe = &describe_special;
        if (const AnvilResult r = g_map->register_mode(&info, &g_mode_special); r != ANVIL_OK) {
            host.warn("edg-expand-core [edg_map_modes]: register_mode special failed: {}", static_cast<int>(r));
        }
    }

    // Register Mode 3: 提升发展度次数 / Development Clicks
    {
        const std::string lbl = ui_tr(edg::core::i18n_key::map_dev_clicks_mode_label);
        const std::string desc = ui_tr(edg::core::i18n_key::map_dev_clicks_mode_desc);
        AnvilMapModeInfo info{};
        info.size = sizeof(info);
        info.tab = ANVIL_MAP_TAB_4;
        info.id = "edg-expand-core.dev_clicks";
        info.label = lbl.c_str();
        info.description = desc.c_str();
        info.sprite = "GFX_mapmode_economical";
        info.describe = &describe_dev_clicks;
        if (const AnvilResult r = g_map->register_mode(&info, &g_mode_dev_clicks); r != ANVIL_OK) {
            host.warn("edg-expand-core [edg_map_modes]: register_mode dev_clicks failed: {}", static_cast<int>(r));
        } else {
            update_dev_clicks_legend();
        }
    }

    host.info("edg-expand-core [edg_map_modes]: registered 3 map modes (triggers={}, panel_v2={})",
              g_triggers != nullptr ? "yes" : "no", g_panel_has_checkbox ? "yes" : "no");
}

}  // namespace

namespace edg::map_modes {

bool init(edg::core::ModuleContext& ctx) {
    auto mod = ctx.open_module("edg_map_modes");
    if (!mod) return false;

    anvil::Host host = *mod;
    init_dev_layout(host);

    // Defer anvil-map service binding until all main-phase plugins finish loading.
    host.subscribe(ANVIL_EVENT_PLUGINS_LOADED, [host]() mutable {
        bind_map_services_and_register(host);
    });

    host.subscribe(ANVIL_GAME_EVENT_READY, [] {
        g_game_ready = true;
        if (g_map == nullptr) return;
        compile_core_triggers();
        reload_special_configs(true);
        ensure_panels_created();
    });

    host.subscribe(ANVIL_GAME_EVENT_SESSION, [](const void* payload) {
        if (g_map == nullptr) return;
        const auto* s = static_cast<const AnvilGameSession*>(payload);
        if (s == nullptr) return;
        if (s->change == ANVIL_GAME_SESSION_STARTED) {
            g_in_session = true;
            g_loc_cache.clear();
            g_cores.last_selected_prov = 0;
            resolve_core_target_to_player();
            resolve_all_special_labels();
            update_dev_clicks_legend();
            return;
        }
        g_in_session = false;
        g_loc_cache.clear();
        g_cores.cache.clear();
        g_special.prov_matches.clear();
        g_dev_state.cache.clear();
        hide_all_panels();
    });

    host.subscribe(ANVIL_MAP_EVENT_SHOWN, [](const void* payload) {
        if (g_map == nullptr) return;
        const auto* ch = static_cast<const AnvilMapModeChange*>(payload);
        if (ch == nullptr) return;
        ensure_panels_created();
        if (ch->mode == g_mode_cores) {
            if (!g_cores.target_explicit) resolve_core_target_to_player();
            paint_cores();
            if (g_panels != nullptr && g_cores.panel != nullptr) g_panels->show(g_cores.panel, 1);
        } else if (ch->mode == g_mode_special) {
            recompute_special_provinces();
            if (g_panels != nullptr && g_special.panel != nullptr) g_panels->show(g_special.panel, 1);
        } else if (ch->mode == g_mode_dev_clicks) {
            update_dev_clicks_legend();
            paint_dev_clicks();
        }
    });

    host.subscribe(ANVIL_MAP_EVENT_HIDDEN, [](const void* payload) {
        const auto* ch = static_cast<const AnvilMapModeChange*>(payload);
        if (ch == nullptr || g_panels == nullptr) return;
        if (ch->mode == g_mode_cores && g_cores.panel != nullptr) {
            g_panels->show(g_cores.panel, 0);
        } else if (ch->mode == g_mode_special && g_special.panel != nullptr) {
            g_panels->show(g_special.panel, 0);
        }
    });

    host.subscribe(ANVIL_GAME_EVENT_MONTH, [] {
        if (!g_in_session || g_map == nullptr) return;
        const AnvilMapMode* shown = g_map->shown();
        if (shown == g_mode_cores) paint_cores();
        else if (shown == g_mode_special) recompute_special_provinces();
        else if (shown == g_mode_dev_clicks) paint_dev_clicks();
    });

    host.subscribe(ANVIL_GAME_EVENT_PLAYER, [] {
        if (!g_in_session || g_map == nullptr) return;
        resolve_core_target_to_player();
        const AnvilMapMode* shown = g_map->shown();
        if (shown == g_mode_cores) paint_cores();
        else if (shown == g_mode_special) recompute_special_provinces();
    });

    host.subscribe(ANVIL_GAME_EVENT_FRAME, [](const void* payload) {
        if (!g_in_session || g_map == nullptr) return;
        const AnvilMapMode* shown = g_map->shown();
        if (shown == g_mode_cores) {
            poll_core_selected_country();
        } else if (shown == g_mode_dev_clicks) {
            const auto* f = static_cast<const AnvilGameFrame*>(payload);
            const std::uint64_t num = f != nullptr ? f->number : 0;
            if (num == 0 || num >= g_dev_state.last_frame_refresh + 20) {
                g_dev_state.last_frame_refresh = num;
                paint_dev_clicks();
            }
        }
    });

    host.subscribe_setting(cfg::map_modes_dev_clicks_max, [](std::int64_t) {
        update_dev_clicks_legend();
        if (g_in_session && g_map != nullptr && g_map->shown() == g_mode_dev_clicks) {
            paint_dev_clicks();
        }
    });

    host.subscribe_setting(cfg::map_modes_unrelated_land_grey, [](bool) {
        if (!g_in_session || g_map == nullptr) return;
        const AnvilMapMode* shown = g_map->shown();
        if (shown == g_mode_cores) paint_cores();
        else if (shown == g_mode_special) paint_special_from_cache();
    });

    host.info("edg-expand-core [edg_map_modes]: initialized (deferred anvil-map binding queued)");
    return true;
}

}  // namespace edg::map_modes

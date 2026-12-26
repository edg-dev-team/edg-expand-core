#pragma once

// Thread-safe shared snapshot and intent queue between the EU4 main thread
// (world/trigger/command execution) and the D3D9 render thread (Dear ImGui).

#include "core/image_codec.hpp"
#include "modules/edg_macro_actions/dsl_parser.hpp"
#include "modules/edg_macro_actions/table_model.hpp"

#include <anvil/anvil_game.h>
#include <anvil/anvil_input.h>

#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace edg::macro_actions::detail {

struct UiActionMeta {
    std::string id;
    std::string group;
    std::string label;
    std::string short_label;
    std::string icon;
    std::uint32_t color = 0x4BA86Au;
    bool allow_map_paint = true;
    bool allow_batch = true;
};

struct UiTierMeta {
    std::string id;
    std::string label;
};

struct UiToolbarMeta {
    std::string id;
    std::string label;
    std::string icon;
    std::uint32_t color = 0x8F7648u;
    bool available = true;
};

struct UiQuickFilterMeta {
    std::string id;
    std::string label;
    std::string icon;
    bool default_on = false;
};

struct UiPageMeta {
    std::string id;
    std::string title;
    std::vector<edg_macro::MacroColumnSpec> columns;
    std::vector<std::string> column_headers;
    std::vector<std::string> column_icons;
    std::vector<UiTierMeta> tiers;
    std::vector<UiToolbarMeta> toolbar_actions;
    std::vector<UiQuickFilterMeta> quick_filters;
    std::vector<UiActionMeta> row_actions;
    edg_macro::MacroColumnKind default_sort_col = edg_macro::MacroColumnKind::Development;
    bool default_sort_desc = true;
};

struct UiTooltipData {
    std::string page_id;
    std::string action_id;
    std::string tier_id;
    std::int32_t province_id = 0;
    std::string title;
    std::string trigger_text;
    std::string effect_text;
    edg_macro::ActionAvailability availability = edg_macro::ActionAvailability::Ineligible;
    bool ready = false;
};

struct UiTextTable {
    std::string window_title;
    std::string toggle_pill;
    std::string toggle_pill_tooltip;
    std::string btn_refresh;
    std::string btn_reload;
    std::string btn_reload_external;
    std::string stats_summary;
    std::string empty_no_configs;
    std::string empty_potential_unmet;
    std::string batch_tier_label;
    std::string map_paint_label;
    std::string map_paint_off;
    std::string map_paint_arm_tooltip;
    std::string batch_checked_label;
    std::string batch_filtered_label;
    std::string batch_btn_tooltip;
    std::string batch_progress;
    std::string btn_stop_batch;
    std::string hud_paint_armed;
    std::string hud_paint_hint;
    std::string hud_paint_exit;
    std::string search_hint;
    std::string all_areas;
    std::string all_goods;
    std::string goods_selected_summary;
    std::string goods_select_all;
    std::string goods_clear;
    std::string goods_empty;
    std::string only_ready;
    std::string btn_check_visible;
    std::string btn_clear_checks;
    std::string checked_count;
    std::string col_actions;
    std::string core_full;
    std::string core_terr;
    std::string core_none;
    std::string province_row_tooltip;
    std::string status_ready;
    std::string status_blocked;
    std::string status_ineligible;
    std::string tooltip_loading;
};

struct RenderSnapshot {
    bool in_session = false;
    bool suspended = false;
    bool chinese_ui = true;
    UiTextTable ui_text;
    std::string player_tag;
    std::string selected_page_id;
    std::string selected_tier_id;
    std::size_t total_loaded_pages = 0;
    std::size_t enabled_mod_count = 0;
    std::vector<UiPageMeta> active_pages;
    edg_macro::PageSnapshot active_page_data;

    // Map paint HUD status
    bool map_paint_armed = false;
    std::string map_paint_page_title;
    std::string map_paint_action_id;
    std::string map_paint_action_label;
    std::string map_paint_tier_label;
    std::uint32_t map_paint_color = 0x4BA86Au;

    // Batch execution status
    std::size_t batch_pending = 0;
    std::size_t batch_processed = 0;
    std::size_t batch_total = 0;
    std::size_t batch_succeeded = 0;

    std::string status_banner;
    std::uint64_t version = 0;
};

enum class UiIntentKind : std::uint8_t {
    ExecuteRowAction = 1,
    ExecuteBatchAction = 2,
    CancelBatch = 3,
    ExecuteToolbarAction = 4,
    SelectPage = 5,
    SelectTier = 6,
    ArmMapPaint = 7,
    DisarmMapPaint = 8,
    FocusProvince = 9,
    RequestTooltip = 10,
    ReloadConfigs = 11,
    ForceRefresh = 12,
    RequestIcon = 13,
};

struct DecodedIconAsset {
    edg::core::ImageRgba image;
    std::int32_t num_frames = 1;
    bool found = false;
};

struct UiIntent {
    UiIntentKind kind = UiIntentKind::ForceRefresh;
    std::string page_id;
    std::string action_id;
    std::string tier_id;
    std::int32_t province_id = 0;
    std::vector<std::int32_t> batch_provinces;
};

struct SharedState {
    // Lifecycle & visibility flags (atomics readable from both D3D9 render thread & WndProc)
    std::atomic<bool> in_session{false};
    std::atomic<bool> main_menu{true};
    std::atomic<bool> in_game_menu{false};
    std::atomic<bool> module_suspended{false};
    std::atomic<bool> window_open{false};
    std::atomic<bool> map_paint_armed{false};
    std::atomic<bool> has_active_pages{false};

    // Input capture flags written by ImGui render thread, read by WndProc
    std::atomic<bool> want_mouse{false};
    std::atomic<bool> want_keyboard{false};

    // Configurable settings mirrored as atomics for zero-lock render thread reads
    std::atomic<float> ui_scale{1.0f};
    std::atomic<bool> show_floating_toggle{true};
    std::atomic<bool> right_click_cancel_paint{true};
    std::atomic<std::int32_t> batch_per_frame{32};
    std::atomic<bool> debug_log{false};

    // Anvil services (set during PLUGINS_LOADED, immutable thereafter)
    const AnvilInputService* overlay_input = nullptr;
    const AnvilGameService* game_service = nullptr;

    // Published immutable render snapshot (main thread writes, render thread reads copy)
    std::mutex snapshot_mutex;
    std::shared_ptr<const RenderSnapshot> snapshot = std::make_shared<RenderSnapshot>();

    // Published hovered tooltip cache
    std::mutex tooltip_mutex;
    UiTooltipData tooltip;

    // Main-thread decoded EU4 icon assets (lowercase icon name -> RGBA pixels)
    std::mutex icon_mutex;
    std::unordered_map<std::string, DecodedIconAsset> decoded_icons;

    // Render thread -> Main thread intent queue
    std::mutex intent_mutex;
    std::deque<UiIntent> intents;

    void push_intent(UiIntent intent) {
        std::lock_guard lock(intent_mutex);
        if (intents.size() < 256) {
            intents.push_back(std::move(intent));
        }
    }

    std::vector<UiIntent> drain_intents() {
        std::vector<UiIntent> out;
        std::lock_guard lock(intent_mutex);
        out.reserve(intents.size());
        while (!intents.empty()) {
            out.push_back(std::move(intents.front()));
            intents.pop_front();
        }
        return out;
    }

    std::shared_ptr<const RenderSnapshot> load_snapshot() {
        std::lock_guard lock(snapshot_mutex);
        return snapshot;
    }

    void store_snapshot(std::shared_ptr<const RenderSnapshot> next) {
        std::lock_guard lock(snapshot_mutex);
        snapshot = std::move(next);
    }

    UiTooltipData load_tooltip() {
        std::lock_guard lock(tooltip_mutex);
        return tooltip;
    }

    void store_tooltip(UiTooltipData next) {
        std::lock_guard lock(tooltip_mutex);
        tooltip = std::move(next);
    }

    bool has_decoded_icon(const std::string& lower_name) {
        std::lock_guard lock(icon_mutex);
        return decoded_icons.find(lower_name) != decoded_icons.end();
    }

    void store_decoded_icon(std::string lower_name, DecodedIconAsset asset) {
        std::lock_guard lock(icon_mutex);
        decoded_icons[std::move(lower_name)] = std::move(asset);
    }

    bool try_get_decoded_icon(const std::string& lower_name, DecodedIconAsset& out) {
        std::lock_guard lock(icon_mutex);
        const auto it = decoded_icons.find(lower_name);
        if (it == decoded_icons.end()) return false;
        out = it->second;
        return true;
    }

    void clear_decoded_icons() {
        std::lock_guard lock(icon_mutex);
        decoded_icons.clear();
    }

    bool should_draw_overlay() const noexcept {
        if (!in_session.load(std::memory_order_acquire)) return false;
        if (main_menu.load(std::memory_order_acquire)) return false;
        if (in_game_menu.load(std::memory_order_acquire)) return false;
        if (module_suspended.load(std::memory_order_acquire)) return false;
        if (window_open.load(std::memory_order_acquire)) return true;
        if (map_paint_armed.load(std::memory_order_acquire)) return true;
        return show_floating_toggle.load(std::memory_order_acquire) &&
               has_active_pages.load(std::memory_order_acquire);
    }
};

SharedState& shared() noexcept;

}  // namespace edg::macro_actions::detail

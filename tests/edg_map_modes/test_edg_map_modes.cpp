// Pure C++20 unit tests for edg-map-modes (zero game dependency).
// Tests:
//   1. Core Map 5-category priority & mutual exclusivity
//   2. Development Clicks green gradient & clamping
//   3. Special Provinces config parser (building/modifier/trigger, BOM, comments, override, errors)
//   4. Special Provinces owned-only filter visibility, checkbox toggling, priority & multi-match tooltip

#include "common.hpp"
#include "special_config.hpp"

#include <cassert>
#include <iostream>
#include <string>
#include <vector>

using namespace edg_map;

static void test_core_classification() {
    // Tier 1: StateCore, TerritorialCore, ForeignHeldCore are strictly mutually exclusive
    // and ALWAYS beat claims (Tier 2).
    assert(classify_core(true, true, true, true, true) == CoreCategory::StateCore);
    assert(classify_core(true, false, true, true, true) == CoreCategory::TerritorialCore);
    assert(classify_core(false, false, true, true, true) == CoreCategory::ForeignHeldCore);
    // Even if engine somehow reported state_core on unowned province, owned_by=false -> ForeignHeldCore.
    assert(classify_core(false, true, true, false, false) == CoreCategory::ForeignHeldCore);

    // Tier 2: Claims only appear when no core exists.
    assert(classify_core(false, false, false, true, true) == CoreCategory::PermanentClaim);
    assert(classify_core(true, false, false, true, true) == CoreCategory::PermanentClaim);
    assert(classify_core(false, false, false, false, true) == CoreCategory::TemporaryClaim);
    assert(classify_core(true, false, false, false, true) == CoreCategory::TemporaryClaim);

    // Tier 3: Unrelated
    assert(classify_core(false, false, false, false, false) == CoreCategory::Unrelated);
    assert(classify_core(true, false, false, false, false) == CoreCategory::Unrelated);

    // Colours
    assert(core_category_color(CoreCategory::StateCore, true) == kColorStateCore);
    assert(core_category_color(CoreCategory::TerritorialCore, true) == kColorTerritorialCore);
    assert(core_category_color(CoreCategory::ForeignHeldCore, true) == kColorForeignHeldCore);
    assert(core_category_color(CoreCategory::PermanentClaim, true) == kColorPermanentClaim);
    assert(core_category_color(CoreCategory::TemporaryClaim, true) == kColorTemporaryClaim);
    assert(core_category_color(CoreCategory::Unrelated, true) == kUnrelatedGrey);
    assert(core_category_color(CoreCategory::Unrelated, false) == kNoColor);
}

static void test_dev_clicks_gradient() {
    assert(dev_clicks_color(0, 30) == kDevClicksZeroColor);
    assert(dev_clicks_color(1, 30) == kDevClicksLowGreen);
    assert(dev_clicks_color(30, 30) == kDevClicksHighGreen);
    assert(dev_clicks_color(99, 30) == kDevClicksHighGreen);

    // Negative clicks: red gradient (-1 -> -neg_cap)
    const std::int32_t neg_cap = dev_clicks_neg_cap(30);
    assert(neg_cap == 15);
    assert(dev_clicks_color(-1, 30) == kDevClicksLowRed);
    assert(dev_clicks_color(-neg_cap, 30) == kDevClicksHighRed);
    assert(dev_clicks_color(-99, 30) == kDevClicksHighRed);

    const auto r1 = dev_clicks_color(-1, 30);
    const auto r8 = dev_clicks_color(-8, 30);
    const auto r15 = dev_clicks_color(-15, 30);
    assert(((r1 >> 16) & 0xFFu) > ((r8 >> 16) & 0xFFu) && ((r8 >> 16) & 0xFFu) > ((r15 >> 16) & 0xFFu));
    assert(((r1 >> 8) & 0xFFu) > ((r8 >> 8) & 0xFFu) && ((r8 >> 8) & 0xFFu) > ((r15 >> 8) & 0xFFu));

    // Monotonic darkening of green & red/blue channels as positive clicks increase
    const auto c1 = dev_clicks_color(1, 30);
    const auto c15 = dev_clicks_color(15, 30);
    const auto c30 = dev_clicks_color(30, 30);
    const auto g1 = (c1 >> 8) & 0xFFu;
    const auto g15 = (c15 >> 8) & 0xFFu;
    const auto g30 = (c30 >> 8) & 0xFFu;
    assert(g1 > g15 && g15 > g30);
}

static void test_special_config_parser() {
    const std::string raw =
        "\xEF\xBB\xBF# Comment line\n"
        "entry = {\n"
        "    id = \"EDG_road_network\"\n"
        "    type = building\n"
        "    key = \"EDG_road_network\"\n"
        "    label = \"道路网\"\n"
        "    color = { 235 205 40 }\n"
        "}\n"
        "entry = {\n"
        "    type = modifier\n"
        "    key = EDG_FOI_ADU_path_of_gold_province_modifier\n"
        "    label = \"黄金之路修正\"\n"
        "    color = { 235 205 40 }\n"
        "}\n"
        "entry = {\n"
        "    id = \"custom_gold\"\n"
        "    type = trigger\n"
        "    trigger = { trade_goods = gold development = 15 }\n"
        "    label = \"高发展度金矿\"\n"
        "    color = { 255 215 0 }\n"
        "}\n"
        "# Faulty entry should produce a warning without breaking valid entries\n"
        "entry = {\n"
        "    type = building\n"
        "    key = \"bad\"\n"
        "    color = { 300 0 0 }\n"
        "}\n"
        "# Override existing id\n"
        "entry = {\n"
        "    id = \"EDG_road_network\"\n"
        "    type = building\n"
        "    key = \"EDG_road_network\"\n"
        "    label = \"帝国道路网\"\n"
        "    color = { 240 210 50 }\n"
        "}\n";

    std::vector<SpecialEntryConfig> entries;
    std::vector<std::string> warnings;
    parse_special_config(raw, "test.txt", entries, warnings);

    assert(entries.size() == 3);
    assert(warnings.size() == 1);

    // Override preserved position 0 and updated label/color
    assert(entries[0].id == "EDG_road_network");
    assert(entries[0].label == "帝国道路网");
    assert(entries[0].color == rgb(240, 210, 50));
    assert(entries[0].trigger_text == "has_building = EDG_road_network");

    assert(entries[1].id == "EDG_FOI_ADU_path_of_gold_province_modifier");
    assert(entries[1].trigger_text == "has_province_modifier = EDG_FOI_ADU_path_of_gold_province_modifier");

    assert(entries[2].id == "custom_gold");
    assert(entries[2].kind == SpecialEntryKind::Trigger);
    assert(entries[2].trigger_text.find("trade_goods = gold") != std::string::npos);

    // Localisation key detection & label_key auto-derivation
    assert(looks_like_loc_key("building_EDG_road_network"));
    assert(looks_like_loc_key("EDG_MAP_CORE_STATE"));
    assert(!looks_like_loc_key("道路网 (EDG_road_network)"));
    assert(!looks_like_loc_key("Road Network"));
    assert(!looks_like_loc_key(""));

    const std::string loc_cfg =
        "entry = {\n"
        "    id = \"road_auto\"\n"
        "    type = building\n"
        "    key = \"EDG_road_network\"\n"
        "    color = { 235 205 40 }\n"
        "}\n"
        "entry = {\n"
        "    id = \"mod_explicit\"\n"
        "    type = modifier\n"
        "    key = \"my_mod\"\n"
        "    label_key = \"MY_MOD_LOC_KEY\"\n"
        "    label = \"备用名称\"\n"
        "    color = { 200 100 50 }\n"
        "}\n";
    std::vector<SpecialEntryConfig> loc_entries;
    std::vector<std::string> loc_warnings;
    parse_special_config(loc_cfg, "loc.txt", loc_entries, loc_warnings);
    assert(loc_entries.size() == 2);
    assert(loc_warnings.empty());
    assert(loc_entries[0].label_key == "building_EDG_road_network");
    assert(loc_entries[0].label.empty());
    assert(loc_entries[1].label_key == "MY_MOD_LOC_KEY");
    assert(loc_entries[1].label == "备用名称");

    SpecialEntryState st_auto{loc_entries[0], true, 0, 0, {}};
    assert(entry_display_label(st_auto) == "building_EDG_road_network");
    st_auto.resolved_label = "Road Network";
    assert(entry_display_label(st_auto) == "Road Network");
}

static void test_special_owned_filter_and_priority() {
    auto defaults = default_special_entries();
    assert(defaults.size() == 3);

    std::vector<SpecialEntryState> states;
    for (auto& cfg : defaults) states.push_back({cfg, true, 0, 0});
    states[0].owned_count = 0;  // player does NOT own road_network
    states[0].world_count = 5;
    states[1].owned_count = 3;  // player owns path_of_gold_province_modifier
    states[1].world_count = 3;
    states[2].owned_count = 2;  // player owns path_of_gold_trade_goods_modifier
    states[2].world_count = 2;

    // Owned-only list hides entry 0
    assert(!is_entry_visible_in_panel(states[0], true));
    assert(is_entry_visible_in_panel(states[1], true));
    assert(is_entry_visible_in_panel(states[2], true));
    assert(is_entry_visible_in_panel(states[0], false));

    // Province matches entries 0, 1, 2
    const std::vector<std::uint16_t> matched = {0, 1, 2};

    // With owned_only_list=true, entry 0 is inactive -> picks entry 1 (yellow)
    assert(pick_special_color(states, matched, true, true, false, true) == rgb(235, 205, 40));
    auto active = active_special_matches(states, matched, true, true, false);
    assert(active.size() == 2 && active[0] == 1 && active[1] == 2);

    // Uncheck entry 1 -> reveals entry 2 (orange)!
    states[1].enabled = false;
    assert(pick_special_color(states, matched, true, true, false, true) == rgb(235, 130, 30));
    active = active_special_matches(states, matched, true, true, false);
    assert(active.size() == 1 && active[0] == 2);

    // highlight_owned_only=true hides foreign provinces
    assert(pick_special_color(states, matched, true, false, true, true) == kUnrelatedGrey);
    assert(pick_special_color(states, matched, true, false, true, false) == kNoColor);
    assert(active_special_matches(states, matched, true, false, true).empty());
}

int main() {
    test_core_classification();
    test_dev_clicks_gradient();
    test_special_config_parser();
    test_special_owned_filter_and_priority();
    std::cout << "All edg-map-modes unit tests passed!\n";
    return 0;
}

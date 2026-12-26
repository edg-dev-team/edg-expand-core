#include "core/eu4dll_codec.hpp"
#include "core/ui_i18n.hpp"
#include "dsl_parser.hpp"
#include "table_model.hpp"

#include <cassert>
#include <iostream>
#include <string>
#include <vector>

namespace {

// Helper that encodes a BMP codepoint using EU4DLL double-byte rules (mirrors transcode_edg.py)
std::string encode_eu4dll_char(std::uint16_t ucs2) {
    auto is_internal = [](std::uint8_t b) {
        switch (b) {
            case 0x00: case 0x0A: case 0x0D: case 0x22: case 0x24: case 0x40:
            case 0x5B: case 0x5C: case 0x7B: case 0x7D: case 0x7E: case 0x80:
            case 0xA3: case 0xA4: case 0xA7: case 0xBD: case 0x20: case 0x2F:
            case 0x3B: case 0x5D: case 0x5F: case 0x3D: case 0x23:
                return true;
            default:
                return false;
        }
    };
    std::uint8_t lo = static_cast<std::uint8_t>(ucs2 & 0xFFu);
    std::uint8_t hi = static_cast<std::uint8_t>((ucs2 >> 8) & 0xFFu);
    std::uint8_t flag = 0x10u;
    if (is_internal(lo)) {
        flag |= 0x01u;
        lo = static_cast<std::uint8_t>((static_cast<int>(lo) + 14) & 0xFF);
    }
    if (is_internal(hi)) {
        flag |= 0x02u;
        hi = static_cast<std::uint8_t>((static_cast<int>(hi) - 9) & 0xFF);
    }
    std::string s;
    s.push_back(static_cast<char>(flag));
    s.push_back(static_cast<char>(lo));
    s.push_back(static_cast<char>(hi));
    return s;
}

void test_eu4dll_codec() {
    using namespace edg::core;

    // 1. Plain Mei UTF-8 passes through unchanged
    const std::string utf8_in = "布拉格 (Praha) §Y+5§!";
    assert(decode_game_text_to_utf8(utf8_in, true) == utf8_in);

    // 2. EU4DLL double-byte encoded Chinese ("布拉格" = U+5E03 U+62C9 U+683C)
    std::string raw_eu4dll = encode_eu4dll_char(0x5E03) + encode_eu4dll_char(0x62C9) + encode_eu4dll_char(0x683C);
    assert(decode_game_text_to_utf8(raw_eu4dll, false) == "布拉格");

    // 3. EU4DLL byte that triggers internal-char escape (e.g. U+4E2D "中": lo=0x2D ok, U+5C0F "小": hi=0x5C internal!)
    std::string raw_escaped = encode_eu4dll_char(0x5C0F) + encode_eu4dll_char(0x4E2D) + encode_eu4dll_char(0x56FD);
    assert(decode_game_text_to_utf8(raw_escaped, false) == "小中国");

    // 4. Rich text parsing: color codes (UTF-8 § and raw \xA7) + closed £name£ & open £name icons
    const std::string colored = "Cost: \xA7R-10\xA7! \xC2\xA3" "adm\xC2\xA3 -> \xC2\xA7G+1 Tax\xC2\xA7!";
    const auto rich = parse_eu4_rich_text(colored);
    assert(rich.size() == 6);
    assert(!rich[0].is_icon && rich[0].text == "Cost: " && rich[0].is_default);
    assert(!rich[1].is_icon && rich[1].text == "-10" && !rich[1].is_default && rich[1].rgb == 0xEE645Cu);
    assert(!rich[2].is_icon && rich[2].text == " " && rich[2].is_default);
    assert(rich[3].is_icon && rich[3].text == "adm");
    assert(!rich[4].is_icon && rich[4].text == " -> " && rich[4].is_default);
    assert(!rich[5].is_icon && rich[5].text == "+1 Tax" && !rich[5].is_default && rich[5].rgb == 0x52D17Au);

    // 5. Real EU4 CTrigger::GetDesc output: open £yes / £no (space-terminated) + closed £icon_manpower_in_text£
    const std::string trig_desc =
        "\xC2\xA3yes \xE6\xB3\xA2\xE5\xB8\x8C\xE7\xB1\xB3\xE4\xBA\x9A:\n"
        "\xC2\xA3no \xE5\x9F\xBA\xE7\xA1\x80\xE4\xBA\xBA\xE5\x8A\x9B\xE8\x87\xB3\xE5\xB0\x91\xE4\xB8\xBA\xC2\xA7Y2\xC2\xA7!\xC2\xA3icon_manpower_in_text\xC2\xA3";
    const auto t_toks = parse_eu4_rich_text(trig_desc);
    assert(t_toks.size() == 6);
    assert(t_toks[0].is_icon && t_toks[0].text == "yes");
    assert(!t_toks[1].is_icon && t_toks[1].text == " \xE6\xB3\xA2\xE5\xB8\x8C\xE7\xB1\xB3\xE4\xBA\x9A:\n");
    assert(t_toks[2].is_icon && t_toks[2].text == "no");
    assert(!t_toks[3].is_icon && t_toks[3].text == " \xE5\x9F\xBA\xE7\xA1\x80\xE4\xBA\xBA\xE5\x8A\x9B\xE8\x87\xB3\xE5\xB0\x91\xE4\xB8\xBA");
    assert(!t_toks[4].is_icon && t_toks[4].text == "2" && t_toks[4].rgb == 0xF2C94Cu);
    assert(t_toks[5].is_icon && t_toks[5].text == "icon_manpower_in_text");

    // 6. Long mod icon name (>24 chars), raw single-byte 0xA3, and literal £50 preserved
    const std::string mixed_icons = "Pay \xC2\xA3" "50 for \xA3icon_EDG_icon_hre_emperor\xA3!";
    const auto m_toks = parse_eu4_rich_text(mixed_icons);
    assert(m_toks.size() == 3);
    assert(!m_toks[0].is_icon && m_toks[0].text == "Pay \xC2\xA3" "50 for ");
    assert(m_toks[1].is_icon && m_toks[1].text == "icon_EDG_icon_hre_emperor");
    assert(!m_toks[2].is_icon && m_toks[2].text == "!");

    // 7. .gfx sprite parser & EU4 text-icon resolution priority (GFX_text_ -> GFX_ -> raw)
    const std::string sample_gfx = R"(
        spriteTypes = {
            # Comment line
            spriteType = {
                name = "GFX_text_yes"
                texturefile = "gfx/interface/icon_trigger_yes.dds"
            }
            spriteType = {
                name = "GFX_text_icon_manpower_in_text"
                texturefile = "gfx//interface\\icon_manpower_in_text.tga"
                animation = {
                    animationmaskfile = "gfx/interface/mask.tga"
                }
                noOfFrames = 2
            }
            textSpriteType = {
                name = "GFX_icon_sailors"
                texturefile = "./gfx/interface/icon_sailors.tga"
            }
        }
    )";
    std::unordered_map<std::string, GfxSpriteEntry> sprites;
    parse_gfx_sprites(sample_gfx, sprites);
    const GfxSpriteEntry* s_yes = resolve_eu4_text_icon_sprite(sprites, "YES");
    assert(s_yes != nullptr && s_yes->texture_path == "gfx/interface/icon_trigger_yes.dds" && s_yes->num_frames == 1);
    const GfxSpriteEntry* s_mp = resolve_eu4_text_icon_sprite(sprites, "icon_manpower_in_text");
    assert(s_mp != nullptr && s_mp->texture_path == "gfx/interface/icon_manpower_in_text.tga" && s_mp->num_frames == 2);
    const GfxSpriteEntry* s_sail = resolve_eu4_text_icon_sprite(sprites, "icon_sailors");
    assert(s_sail != nullptr && s_sail->texture_path == "gfx/interface/icon_sailors.tga");
    assert(resolve_eu4_text_icon_sprite(sprites, "does_not_exist") == nullptr);

    // 8. Fallback icon labels
    std::uint32_t fb_rgb = 0;
    bool has_col = false;
    assert(fallback_eu4_icon_label("yes", true, fb_rgb, has_col) == "\xE2\x88\x9A" && has_col && fb_rgb == 0x52D17Au);
    assert(fallback_eu4_icon_label("icon_manpower_in_text", false, fb_rgb, has_col) == "[MP]");
    assert(fallback_eu4_icon_label("icon_custom_foo_in_text", false, fb_rgb, has_col) == "[custom_foo]");
    assert(fallback_eu4_icon_label("icon_font_gold", false, fb_rgb, has_col) == "[Gold]" && has_col && fb_rgb == 0xF2C94Cu);

    // 9. UTF-8 multi-byte CJK whose continuation bytes equal 0xA7 / 0xA4 / 0xA3 ('产' E4 BA A7, '交' E4 BA A4, '代' E4 BB A3)
    //    must NEVER be misparsed as single-byte § / ¤ / £ markers, AND real ¤ (U+00A4) must emit "icon_font_gold".
    const std::string cjk_tricky =
        "\xC2\xA7G\xE7\x94\x9F\xE4\xBA\xA7\xE8\xB5\x84\xE6\xBA\x90\xC2\xA7! \xE5\xA4\x96\xE4\xBA\xA4\xE4\xBB\xA3\xE4\xBB\xB7 "
        "\xE5\x9F\xBA\xE7\xA1\x80\xE7\xA8\x8E\xE6\x94\xB6\xE8\x87\xB3\xE5\xB0\x91\xE4\xB8\xBA\xC2\xA7Y2\xC2\xA7!\xC2\xA4";
    const auto cjk_toks = parse_eu4_rich_text(cjk_tricky);
    assert(cjk_toks.size() == 4);
    assert(!cjk_toks[0].is_icon && cjk_toks[0].text == "\xE7\x94\x9F\xE4\xBA\xA7\xE8\xB5\x84\xE6\xBA\x90" && cjk_toks[0].rgb == 0x52D17Au);
    assert(!cjk_toks[1].is_icon && cjk_toks[1].text == " \xE5\xA4\x96\xE4\xBA\xA4\xE4\xBB\xA3\xE4\xBB\xB7 \xE5\x9F\xBA\xE7\xA1\x80\xE7\xA8\x8E\xE6\x94\xB6\xE8\x87\xB3\xE5\xB0\x91\xE4\xB8\xBA");
    assert(!cjk_toks[2].is_icon && cjk_toks[2].text == "2" && cjk_toks[2].rgb == 0xF2C94Cu);
    assert(cjk_toks[3].is_icon && cjk_toks[3].text == "icon_font_gold");

    // 10. common/tradegoods/*.txt frame order parser
    const std::string tg_sample = R"(
        # Trade goods sample
        grain = { color = { 0.9 0.8 0.2 } }
        wine = { color = { 0.5 0.1 0.2 } }
        cloth = { color = { 0.8 0.1 0.1 } }
    )";
    std::unordered_map<std::string, std::int32_t> tg_map;
    std::int32_t tg_next = 0;
    parse_tradegoods_order(tg_sample, tg_map, tg_next);
    assert(tg_next == 3);
    assert(tg_map["grain"] == 0 && tg_map["wine"] == 1 && tg_map["cloth"] == 2);

    // 11. common/religions/*.txt icon index parser (1-based -> 0-based frame in GFX_icon_religion_small)
    const std::string rel_sample =
        "\xEF\xBB\xBF"
        "# Religions sample\n"
        "christian = {\n"
        "    defender_of_faith = yes\n"
        "    flag_emblem_index_range = { 1 57 }\n"
        "    catholic = {\n"
        "        color = { 204 204 0 }\n"
        "        heretic = { BOGOMILIST WALDENSIAN }\n"
        "        papacy = {\n"
        "            icon = 99\n"
        "        }\n"
        "        icon = 1\n"
        "    }\n"
        "    EDG_Bogomili = {\n"
        "        color = { 120 40 90 }\n"
        "        icon = 40\n"
        "    }\n"
        "    hussite = {\n"
        "        icon = 22\n"
        "    }\n"
        "}\n"
        "muslim = {\n"
        "    religious_schools = {\n"
        "        hanafi_school = { icon = 88 }\n"
        "    }\n"
        "    sunni = { icon = 5 }\n"
        "}\n";
    std::unordered_map<std::string, std::int32_t> rel_map;
    parse_religions_icons(rel_sample, rel_map);
    assert(rel_map.size() == 4);
    assert(rel_map["catholic"] == 0);
    assert(rel_map["edg_bogomili"] == 39);
    assert(rel_map["hussite"] == 21);
    assert(rel_map["sunni"] == 4);
    assert(rel_map.find("papacy") == rel_map.end());
    assert(rel_map.find("hanafi_school") == rel_map.end());
}

void test_dsl_parser() {
    const std::string cfg = R"(
        edg_macro_page = {
            id = "EDG_BOH_dev"
            title_key = "EDG_MACRO_BOH_DEV_TITLE"
            title_fallback = "Bohemia Dev"
            priority = 100
            country_potential = {
                OR = {
                    has_reform = EDG_BOH_commune_of_tabor
                    has_reform = EDG_BOH_prague_clause
                }
            }
            scope = owned
            parent_window = "EDG_BOH_province_window"
            header_stats = {
                stat = { label_key = "TAX_POOL" icon = "GFX_icon_font_gold" source = "gov_power:mech/tax" max = 5000 color = { 215 175 65 } }
            }
            tiers = {
                tier = { id = "t1" label = "x1" default = yes }
                tier = { id = "t5" label = "x5" }
                tier = { id = "tmax" label = "Max" }
            }
            quick_filters = {
                filter = { id = "core" label = "Core" icon = "GFX_sort_state_core" trigger = { is_core = ROOT } }
            }
            columns = { province area base_tax base_production base_manpower development autonomy }
            default_sort = { column = development descending = yes }
            row_actions = {
                action = {
                    id = "add_tax"
                    group = "tax"
                    short_label = "+T"
                    icon = "GFX_development_button_tax"
                    color = { 55 175 95 }
                    allow_map_paint = yes
                    allow_batch = yes
                    tier_buttons = {
                        t1 = "EDG_EXPAND_BOH_macro_add_tax_1"
                        t5 = "EDG_EXPAND_BOH_macro_add_tax_5"
                        tmax = "EDG_EXPAND_BOH_macro_add_tax_max"
                    }
                    fallback_button = "EDG_BOH_button_add_tax"
                }
                action = {
                    id = "sub_tax"
                    group = "tax"
                    short_label = "-T"
                    custom_button = "EDG_BOH_button_remove_tax"
                }
            }
        }
    )";

    std::vector<edg_macro::MacroPageDef> pages;
    std::vector<std::string> warnings;
    edg_macro::parse_macro_config(cfg, "test.txt", pages, warnings);
    assert(warnings.empty());
    assert(pages.size() == 1);
    const auto& p = pages[0];
    assert(p.id == "EDG_BOH_dev");
    assert(p.priority == 100);
    assert(p.parent_window == "EDG_BOH_province_window");
    assert(p.country_potential.find("EDG_BOH_commune_of_tabor") != std::string::npos);
    assert(p.header_stats.size() == 1 && p.header_stats[0].max_value == 5000 && p.header_stats[0].icon == "GFX_icon_font_gold");
    assert(p.tiers.size() == 3 && p.tiers[0].is_default && p.tiers[2].id == "tmax");
    assert(p.quick_filters.size() == 1 && p.quick_filters[0].trigger_text == "is_core = ROOT" && p.quick_filters[0].icon == "GFX_sort_state_core");
    assert(p.columns.size() == 7);
    assert(p.row_actions.size() == 2 && p.row_actions[0].icon == "GFX_development_button_tax");
    assert(p.row_actions[0].resolve_button_name("t5") == "EDG_EXPAND_BOH_macro_add_tax_5");
    assert(p.row_actions[0].resolve_button_name("unknown") == "EDG_BOH_button_add_tax");
    assert(p.row_actions[1].resolve_button_name("t5") == "EDG_BOH_button_remove_tax");

    // Multi-file override by same id
    const std::string cfg2 = R"(
        edg_macro_page = {
            id = "EDG_BOH_dev"
            title_fallback = "Overridden"
            row_actions = { action = { id = "only" custom_button = "BTN_X" } }
        }
    )";
    edg_macro::parse_macro_config(cfg2, "override.txt", pages, warnings);
    assert(pages.size() == 1);
    assert(pages[0].title_fallback == "Overridden");
    assert(pages[0].row_actions.size() == 1);
}

void test_table_model_and_batch_dispatcher() {
    using namespace edg_macro;

    std::vector<ProvinceRowSnapshot> rows;
    {
        ProvinceRowSnapshot r;
        r.province_id = 266;
        r.name = "Praha";
        r.area_name = "Bohemia";
        r.trade_good_key = "cloth";
        r.trade_good = "Cloth";
        r.base_tax = 10; r.base_production = 10; r.base_manpower = 8; r.development = 28;
        r.is_core = true; r.is_state_core = true;
        r.quick_filter_matches = {1};
        r.action_states = {ActionAvailability::Ready, ActionAvailability::Blocked};
        rows.push_back(r);
    }
    {
        ProvinceRowSnapshot r;
        r.province_id = 265;
        r.name = "Brno";
        r.area_name = "Moravia";
        r.trade_good_key = "iron";
        r.trade_good = "Iron";
        r.base_tax = 4; r.base_production = 5; r.base_manpower = 4; r.development = 13;
        r.is_core = true; r.is_state_core = false;
        r.quick_filter_matches = {1};
        r.action_states = {ActionAvailability::Ready, ActionAvailability::Ready};
        rows.push_back(r);
    }
    {
        ProvinceRowSnapshot r;
        r.province_id = 134;
        r.name = "Wien";
        r.area_name = "Austria";
        r.trade_good_key = "gold";
        r.trade_good = "Gold";
        r.base_tax = 12; r.base_production = 12; r.base_manpower = 10; r.development = 34;
        r.is_core = false; r.is_state_core = false;
        r.quick_filter_matches = {0};
        r.action_states = {ActionAvailability::Ineligible, ActionAvailability::Ineligible};
        rows.push_back(r);
    }

    TableFilterState flt;
    TableSortState sort{MacroColumnKind::Development, 0, true};
    auto idx = build_filtered_sorted_indices(rows, flt, sort);
    assert(idx.size() == 3 && rows[idx[0]].province_id == 134 && rows[idx[2]].province_id == 265);

    flt.only_any_ready = true;
    idx = build_filtered_sorted_indices(rows, flt, sort);
    assert(idx.size() == 2 && rows[idx[0]].province_id == 266);

    flt.only_action_ready_index = 1;
    idx = build_filtered_sorted_indices(rows, flt, sort);
    assert(idx.size() == 1 && rows[idx[0]].province_id == 265);

    flt.only_action_ready_index = -1;
    flt.search_text = "prah";
    idx = build_filtered_sorted_indices(rows, flt, sort);
    assert(idx.size() == 1 && rows[idx[0]].province_id == 266);

    // Multi-select trade goods filter (empty = all, single, multi union iron+gold)
    flt = TableFilterState{};
    flt.selected_trade_goods = {"iron"};
    idx = build_filtered_sorted_indices(rows, flt, sort);
    assert(idx.size() == 1 && rows[idx[0]].province_id == 265);

    flt.selected_trade_goods = {"iron", "gold"};
    idx = build_filtered_sorted_indices(rows, flt, sort);
    assert(idx.size() == 2 && rows[idx[0]].province_id == 134 && rows[idx[1]].province_id == 265);

    flt.selected_trade_goods.clear();
    idx = build_filtered_sorted_indices(rows, flt, sort);
    assert(idx.size() == 3);

    // Paced batch dispatcher
    BatchDispatcher disp;
    std::vector<QueuedProvinceCommand> batch;
    for (int i = 1; i <= 10; ++i) {
        batch.push_back(QueuedProvinceCommand{"p", "a", "t1", i});
    }
    disp.enqueue_many(batch);
    assert(disp.pending() == 10 && disp.total() == 10);

    std::vector<int> executed;
    const std::size_t n1 = disp.step(4, [&](const QueuedProvinceCommand& c) {
        executed.push_back(c.province_id);
        return (c.province_id % 2) == 1;
    });
    assert(n1 == 4 && disp.pending() == 6 && disp.processed() == 4 && disp.succeeded() == 2);

    disp.cancel();
    assert(disp.empty() && disp.total() == 0);
}

void test_ui_i18n() {
    using namespace edg::core;

    // 1. TOML parser with BOM, comments, sections, and escapes
    const std::string toml_zh =
        "\xEF\xBB\xBF# Comment\n"
        "[macro]\n"
        "window_title = \"EDG 省份宏编辑器\"\n"
        "row_tip = \"{name} (ID {id})\\n右键选中\"\n";
    UiI18nStore store;
    store.set_baked("macro.window_title", "EDG Province Macro Editor", "EDG 默认标题");
    store.set_baked("macro.row_tip", "{name} (ID {id})\nRight-click", "{name}");
    store.set_baked("macro.only_baked", "Only Baked EN", "仅内置中文");

    assert(store.lookup("macro.window_title", true) == "EDG 默认标题");
    assert(store.lookup("macro.window_title", false) == "EDG Province Macro Editor");

    // External TOML overrides baked entries
    store.load_external_lang(toml_zh);
    assert(store.lookup("macro.window_title", true) == "EDG 省份宏编辑器");
    assert(store.lookup("macro.row_tip", true) == "{name} (ID {id})\n右键选中");
    assert(store.lookup("macro.only_baked", true) == "仅内置中文");
    // Strict English lookup must NEVER return external zh-Hans or baked zh-Hans (non-Mei safety)
    assert(store.lookup_english("macro.window_title") == "EDG Province Macro Editor");
    assert(store.lookup_english("macro.only_baked") == "Only Baked EN");

    // 2. Automatic EU4 .yml key derivation
    assert(yml_key_for_i18n_id("macro.window_title") == "EDG_UI_MACRO_WINDOW_TITLE");
    assert(yml_key_for_i18n_id("map.dev_clicks.label") == "EDG_UI_MAP_DEV_CLICKS_LABEL");

    // 3. Safe named-placeholder formatting (reordering, missing, repeated)
    const std::string f1 = format_i18n_template(
        "Batch: {ok}/{total} ({ok} ok, {unknown})", {{"total", "10"}, {"ok", "7"}});
    assert(f1 == "Batch: 7/10 (7 ok, {unknown})");

    // 4. UTF-8 '§' (0xC2 0xA7) -> native EU4 single-byte '\xA7' without corrupting CJK bytes ('产' = E4 BA A7)
    const std::string utf8_src = "\xE7\x94\x9F\xE4\xBA\xA7 \xC2\xA7Y" "10\xC2\xA7!";
    const std::string native_dst = utf8_section_sign_to_eu4_byte(utf8_src);
    assert(native_dst == "\xE7\x94\x9F\xE4\xBA\xA7 \xA7Y" "10\xA7!");
}

}  // namespace

int main() {
    test_eu4dll_codec();
    test_ui_i18n();
    test_dsl_parser();
    test_table_model_and_batch_dispatcher();
    std::cout << "All edg_macro_actions unit tests passed.\n";
    return 0;
}

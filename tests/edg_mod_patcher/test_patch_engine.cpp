// Comprehensive standalone C++20 unit tests for edg-mod-patcher core engine:
//   - Byte-preserving Clausewitz AST & CP1252 / comment / order preservation
//   - Missions 2-level auto-drill, explicit path, REPLACE, INJECT, PREPEND,
//     REMOVE, REMOVE_VALUE, and front-row declaration order preservation
//   - Events id-based matching, namespace preservation, option[name=...], option#1 / option#-1
//   - Decisions 2-level & common/on_actions 1-level + multi-mod cumulative stacking
//   - TRY_* silent skip vs strict WARN diagnostics
//   - In-memory STORE-ZIP format + CRC32 verification (writes a sample zip for Python zipfile.testzip())

#include "clausewitz_ast.hpp"
#include "patch_engine.hpp"
#include "store_zip.hpp"

#include <cassert>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

using namespace edg_patcher;

namespace {

int g_failures = 0;

void check(bool cond, const char* expr, int line) {
    if (!cond) {
        std::cerr << "[FAIL] line " << line << ": " << expr << "\n";
        ++g_failures;
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

void test_missions_patch_and_order_preservation() {
    std::string orig =
        "# Header comment with CP1252 \xA7YGold\xA7! and umlaut B\xF6hmen\n"
        "EDG_BOH_mission_front = {\n"
        "\tslot = 1\n"
        "\tgeneric = no\n"
        "\tai = yes\n"
        "\tpotential = {\n"
        "\t\ttag = BOH\n"
        "\t}\n"
        "\tEDG_BOH_mission_1_1 = {\n"
        "\t\ticon = mission_old_icon\n"
        "\t\tposition = 1\n"
        "\t\trequired_missions = { m_old_req m_keep_req }\n"
        "\t\ttrigger = {\n"
        "\t\t\tarmy_size_percentage = 1\n"
        "\t\t}\n"
        "\t\teffect = {\n"
        "\t\t\tadd_prestige = 10\n"
        "\t\t}\n"
        "\t}\n"
        "\tEDG_BOH_mission_1_2 = {\n"
        "\t\ticon = mission_delete_me\n"
        "\t\tposition = 2\n"
        "\t}\n"
        "}\n"
        "EDG_BOH_mission_back = {\n"
        "\tslot = 1\n"
        "\tposition = 5\n"
        "}\n";

    std::string patch_src =
        "PATCH:EDG_BOH_mission_1_1 = {\n"
        "    REPLACE:icon = mission_imperial_crown\n"
        "    REMOVE_VALUE:required_missions = { m_old_req }\n"
        "    INJECT:required_missions = { m_new_req }\n"
        "    PREPEND:trigger = {\n"
        "        is_at_war = no\n"
        "    }\n"
        "    INJECT:effect = {\n"
        "        add_treasury = 500\n"
        "    }\n"
        "}\n"
        "REMOVE:EDG_BOH_mission_1_2\n"
        "TRY_REMOVE:nonexistent_mission\n"
        "REPLACE:missing_strict_mission = { icon = x }\n";

    PatchFile pf = parse_patch_file(patch_src, "SubModA", "[SubModA] missions/a.txt", "missions");
    CHECK(pf.parse_errors.empty());
    CHECK(pf.directives.size() == 4);

    Document doc = Document::parse(orig);
    CHECK(document_contains_key(doc, DomainKind::Missions, "EDG_BOH_mission_1_1"));
    CHECK(document_contains_key(doc, DomainKind::Missions, "EDG_BOH_mission_front"));
    CHECK(!document_contains_key(doc, DomainKind::Missions, "nonexistent_mission"));

    ApplyReport rep;
    for (const auto& d : pf.directives) {
        PatchApplier::apply_directive(doc, DomainKind::Missions, d, pf.source_path, rep);
    }

    CHECK(rep.applied_ops == 6);  // 5 nested + 1 REMOVE
    CHECK(rep.skipped_try_ops == 1);
    CHECK(rep.warnings == 1);

    const std::string out = doc.serialize();
    // 1. Exact CP1252 bytes preserved in untouched header comment!
    CHECK(out.find("\xA7YGold\xA7! and umlaut B\xF6hmen") != std::string::npos);
    // 2. Front-row series strictly stays BEFORE back-row series!
    const auto pos_front = out.find("EDG_BOH_mission_front");
    const auto pos_back = out.find("EDG_BOH_mission_back");
    CHECK(pos_front != std::string::npos && pos_back != std::string::npos && pos_front < pos_back);
    // 3. Icon replaced, old req removed, keep req & new req present
    CHECK(out.find("icon = mission_imperial_crown") != std::string::npos);
    CHECK(out.find("mission_old_icon") == std::string::npos);
    CHECK(out.find("m_old_req") == std::string::npos);
    CHECK(out.find("m_keep_req") != std::string::npos);
    CHECK(out.find("m_new_req") != std::string::npos);
    // 4. PREPEND placed before army_size_percentage; INJECT placed after add_prestige
    CHECK(out.find("is_at_war = no") < out.find("army_size_percentage = 1"));
    CHECK(out.find("add_prestige = 10") < out.find("add_treasury = 500"));
    // 5. Removed mission gone
    CHECK(out.find("EDG_BOH_mission_1_2") == std::string::npos);
    // 6. Output re-parses cleanly with zero diagnostics!
    const Document reparsed = Document::parse(out);
    CHECK(reparsed.diagnostics.empty());
    CHECK(reparsed.roots.size() == 2);
}

void test_events_id_and_option_selectors() {
    std::string orig =
        "namespace = EDG_BOH\n"
        "\n"
        "country_event = {\n"
        "\tid = EDG_BOH.10\n"
        "\ttitle = EDG_BOH.10.t\n"
        "\tpicture = BAD_EVENT_eventPicture\n"
        "\toption = {\n"
        "\t\tname = EDG_BOH.10.a\n"
        "\t\tadd_prestige = 5\n"
        "\t}\n"
        "\toption = {\n"
        "\t\tname = EDG_BOH.10.b\n"
        "\t\tadd_legitimacy = 5\n"
        "\t}\n"
        "}\n";

    std::string patch_src =
        "PATCH:EDG_BOH.10 = {\n"
        "    REPLACE:picture = GOOD_EVENT_eventPicture\n"
        "    PATCH:option[name=EDG_BOH.10.b] = {\n"
        "        REPLACE:add_legitimacy = 15\n"
        "    }\n"
        "    INJECT:option[name=EDG_BOH.10.b] = {\n"
        "        add_dip_power = 75\n"
        "    }\n"
        "    INJECT:option[1] = {\n"
        "        add_adm_power = 50\n"
        "    }\n"
        "}\n"
        "INJECT:EDG_BOH.10 = {\n"
        "    option = {\n"
        "        name = EDG_BOH.10.c\n"
        "        add_mil_power = 100\n"
        "    }\n"
        "}\n";

    PatchFile pf = parse_patch_file(patch_src, "SubModB", "[SubModB] events/e.txt", "events");
    CHECK(pf.parse_errors.empty());
    CHECK(extract_root_lookup_key(DomainKind::Events, "EDG_BOH.10") == "EDG_BOH.10");
    CHECK(extract_root_lookup_key(DomainKind::Events, "EDG_BOH.10.option[1]") == "EDG_BOH.10");

    Document doc = Document::parse(orig);
    CHECK(document_contains_key(doc, DomainKind::Events, "EDG_BOH.10"));

    ApplyReport rep;
    for (const auto& d : pf.directives) {
        PatchApplier::apply_directive(doc, DomainKind::Events, d, pf.source_path, rep);
    }

    const std::string out = doc.serialize();
    // Namespace preserved!
    CHECK(out.find("namespace = EDG_BOH") == 0);
    // Picture replaced & option B legitimacy replaced
    CHECK(out.find("picture = GOOD_EVENT_eventPicture") != std::string::npos);
    CHECK(out.find("BAD_EVENT_eventPicture") == std::string::npos);
    CHECK(out.find("add_legitimacy = 15") != std::string::npos);
    // Option A got adm_power, Option B got dip_power, Option C appended
    const auto p_a = out.find("EDG_BOH.10.a");
    const auto p_adm = out.find("add_adm_power = 50");
    const auto p_b = out.find("EDG_BOH.10.b");
    const auto p_dip = out.find("add_dip_power = 75");
    const auto p_c = out.find("EDG_BOH.10.c");
    CHECK(p_a < p_adm && p_adm < p_b && p_b < p_dip && p_dip < p_c);

    // Also test negative ordinal option[-1] (targets the newly appended Option C!)
    PatchFile pf2 = parse_patch_file("INJECT:EDG_BOH.10.option[-1] = {\n    add_prestige = 99\n}\n", "SubModC", "c.txt", "events");
    CHECK(pf2.parse_errors.empty());
    for (const auto& d : pf2.directives) {
        PatchApplier::apply_directive(doc, DomainKind::Events, d, pf2.source_path, rep);
    }
    const std::string out2 = doc.serialize();
    CHECK(out2.find("EDG_BOH.10.c") < out2.find("add_prestige = 99"));

    // Re-parse cleanly: 1 namespace + 1 country_event with 3 options
    const Document reparsed = Document::parse(out2);
    CHECK(reparsed.diagnostics.empty());
    CHECK(reparsed.roots.size() == 2);
}

void test_multimod_stacking_after_replace_and_inject() {
    // Mod A replaces an entire mission block; Mod B then PATCHes inside the replaced block!
    // Also Mod A injects a new mission into series; Mod B modifies that injected mission!
    std::string orig =
        "on_startup = {\n"
        "\tlog = \"vanilla\"\n"
        "}\n";

    std::string patch_a =
        "INJECT:on_startup = {\n"
        "\tif = {\n"
        "\t\tlimit = { tag = BOH }\n"
        "\t\tadd_treasury = 10\n"
        "\t}\n"
        "}\n";

    std::string patch_b =
        "INJECT:on_startup = {\n"
        "\tif = {\n"
        "\t\tlimit = { tag = HAB }\n"
        "\t\tadd_treasury = 20\n"
        "\t}\n"
        "}\n";

    Document doc = Document::parse(orig);
    ApplyReport rep;
    PatchFile pfa = parse_patch_file(patch_a, "ModA", "a.txt", "common/on_actions");
    PatchFile pfb = parse_patch_file(patch_b, "ModB", "b.txt", "common/on_actions");
    for (const auto& d : pfa.directives) PatchApplier::apply_directive(doc, DomainKind::Common, d, "a", rep);
    for (const auto& d : pfb.directives) PatchApplier::apply_directive(doc, DomainKind::Common, d, "b", rep);

    const std::string out = doc.serialize();
    CHECK(out.find("tag = BOH") != std::string::npos);
    CHECK(out.find("tag = HAB") != std::string::npos);
    CHECK(out.find("tag = BOH") < out.find("tag = HAB"));

    // Now test REPLACE followed by PATCH on the replaced block!
    std::string orig_m =
        "s1 = {\n"
        "\tm1 = {\n"
        "\t\ticon = old_1\n"
        "\t}\n"
        "}\n";
    Document dm = Document::parse(orig_m);
    PatchFile p1 = parse_patch_file("REPLACE:m1 = {\n\ticon = replaced_1\n\tposition = 3\n}\n", "M1", "p1", "missions");
    PatchFile p2 = parse_patch_file("PATCH:m1 = {\n\tREPLACE:icon = patched_after_replace\n}\n", "M2", "p2", "missions");
    ApplyReport rep2;
    for (const auto& d : p1.directives) PatchApplier::apply_directive(dm, DomainKind::Missions, d, "p1", rep2);
    for (const auto& d : p2.directives) PatchApplier::apply_directive(dm, DomainKind::Missions, d, "p2", rep2);
    const std::string out_m = dm.serialize();
    CHECK(out_m.find("icon = patched_after_replace") != std::string::npos);
    CHECK(out_m.find("position = 3") != std::string::npos);
    CHECK(out_m.find("old_1") == std::string::npos);
    CHECK(out_m.find("replaced_1") == std::string::npos);
}

void test_decisions_and_headers_and_replace_or_create() {
    std::string orig =
        "country_decisions = {\n"
        "\tmy_dec = {\n"
        "\t\tallow = { stability = 0 }\n"
        "\t}\n"
        "}\n";
    std::string patch_src =
        "@target = \"decisions/test_dec.txt\"\n"
        "@if_mod = \"EDG\"\n"
        "@if_workshop = \"3047072888\"\n"
        "PATCH:my_dec = {\n"
        "\tREPLACE_OR_CREATE:ai_will_do = { factor = 1 }\n"
        "\tREPLACE:allow = { stability = 2 }\n"
        "}\n";
    PatchFile pf = parse_patch_file(patch_src, "Sub", "d.txt", "decisions");
    CHECK(pf.parse_errors.empty());
    CHECK(pf.target_file == "decisions/test_dec.txt");
    CHECK(pf.require_mods.size() == 1 && pf.require_mods[0] == "EDG");
    CHECK(pf.require_workshops.size() == 1 && pf.require_workshops[0] == "3047072888");

    Document doc = Document::parse(orig);
    ApplyReport rep;
    for (const auto& d : pf.directives) PatchApplier::apply_directive(doc, DomainKind::Decisions, d, "d", rep);
    const std::string out = doc.serialize();
    CHECK(out.find("ai_will_do = { factor = 1 }") != std::string::npos);
    CHECK(out.find("allow = { stability = 2 }") != std::string::npos);
}

void test_on_actions_strict_file_targeting_and_additive_inject() {
    CHECK(classify_domain("common/on_actions") == DomainKind::OnActions);
    CHECK(classify_domain("COMMON/ON_ACTIONS/sub") == DomainKind::OnActions);
    CHECK(classify_domain("common/static_modifiers") == DomainKind::Common);

    // Candidate map simulating multiple files defining on_monthly_pulse and 1 unique file defining on_custom_rare.
    std::unordered_map<std::string, std::vector<std::string>> key_to_vpaths;
    key_to_vpaths["on_monthly_pulse"] = {
        "common/on_actions/00_on_actions.txt",
        "common/on_actions/EDG_BOHOnActions.txt",
        "common/on_actions/EDG_H04OnActions.txt",
    };
    key_to_vpaths["on_rare_only_one"] = {
        "common/on_actions/00_on_actions.txt",
    };

    // 1. Strict rejection when target file is omitted for modifying/overwriting ops (even if only 1 file exists!).
    {
        const std::string patch_src =
            "REPLACE:on_monthly_pulse = { add_treasury = 1 }\n"
            "PATCH:on_rare_only_one = { REPLACE:foo = bar }\n"
            "REMOVE:on_monthly_pulse\n"
            "PREPEND:on_monthly_pulse = { add_treasury = 2 }\n"
            "REMOVE_VALUE:on_monthly_pulse.events = { test.1 }\n"
            "INJECT:on_monthly_pulse.events = { test.2 }\n"
            "REPLACE_OR_CREATE:on_monthly_pulse = { add_treasury = 3 }\n";
        PatchFile pf = parse_patch_file(patch_src, "Sub", "oa_bad.txt", "common/on_actions");
        CHECK(pf.parse_errors.empty());
        CHECK(pf.domain_kind == DomainKind::OnActions);
        CHECK(pf.directives.size() == 7);
        for (const auto& dir : pf.directives) {
            const auto route = resolve_directive_targets(pf.domain_kind, pf.domain_dir, pf, dir, key_to_vpaths);
            CHECK(route.status == TargetRouteStatus::MissingTargetRequired);
            CHECK(route.vpaths.empty());
        }
    }

    // 2. Pure top-level INJECT without target file routes to dedicated virtual additive file zz_edg_patcher_on_actions.txt.
    {
        const std::string patch_src =
            "INJECT:on_monthly_pulse = { add_adm_power = 1 }\n"
            "TRY_INJECT:on_monthly_pulse = { add_dip_power = 2 }\n";
        PatchFile pf = parse_patch_file(patch_src, "Sub", "oa_add.txt", "common/on_actions");
        CHECK(pf.parse_errors.empty());
        CHECK(pf.directives.size() == 2);

        Document virt_doc = Document::parse("");
        ApplyReport rep;
        for (const auto& dir : pf.directives) {
            const auto route = resolve_directive_targets(pf.domain_kind, pf.domain_dir, pf, dir, key_to_vpaths);
            CHECK(route.status == TargetRouteStatus::Resolved);
            CHECK(route.vpaths.size() == 1);
            CHECK(route.vpaths[0] == "common/on_actions/zz_edg_patcher_on_actions.txt");
            CHECK(route.is_new_file);
            CHECK(route.allow_create_on_inject);
            CHECK(PatchApplier::apply_directive(virt_doc, DomainKind::OnActions, dir, "oa_add.txt", rep, route.allow_create_on_inject));
        }
        const std::string out = virt_doc.serialize();
        CHECK(out.find("on_monthly_pulse") != std::string::npos);
        CHECK(out.find("add_adm_power = 1") != std::string::npos);
        CHECK(out.find("add_dip_power = 2") != std::string::npos);
    }

    // 3. Directive-level [file=...] (short name, full path, quoted name with spaces, glob fan-out, and override of @target).
    {
        const std::string patch_src =
            "@target = \"EDG_H04OnActions.txt\"\n"
            "PATCH:on_monthly_pulse = { INJECT:events = { h04.1 } }\n"
            "REPLACE:on_monthly_pulse[file=00_on_actions.txt] = { events = { van.1 } }\n"
            "REMOVE:on_monthly_pulse[file=\"00_spaced file.txt\"]\n"
            "TRY_REMOVE_VALUE:on_monthly_pulse[file=EDG_*OnActions.txt].events = { old.1 }\n"
            "TRY_REMOVE_VALUE:on_monthly_pulse[file=*].events = { all.1 }\n";
        PatchFile pf = parse_patch_file(patch_src, "Sub", "oa_multi.txt", "common/on_actions");
        CHECK(pf.parse_errors.empty());
        CHECK(pf.target_file == "common/on_actions/EDG_H04OnActions.txt");
        CHECK(pf.directives.size() == 5);

        const auto r0 = resolve_directive_targets(pf.domain_kind, pf.domain_dir, pf, pf.directives[0], key_to_vpaths);
        CHECK(r0.status == TargetRouteStatus::Resolved && r0.vpaths.size() == 1);
        CHECK(r0.vpaths[0] == "common/on_actions/EDG_H04OnActions.txt");

        const auto r1 = resolve_directive_targets(pf.domain_kind, pf.domain_dir, pf, pf.directives[1], key_to_vpaths);
        CHECK(r1.status == TargetRouteStatus::Resolved && r1.vpaths.size() == 1);
        CHECK(r1.vpaths[0] == "common/on_actions/00_on_actions.txt");

        const auto r2 = resolve_directive_targets(pf.domain_kind, pf.domain_dir, pf, pf.directives[2], key_to_vpaths);
        CHECK(r2.status == TargetRouteStatus::Resolved && r2.vpaths.size() == 1);
        CHECK(r2.vpaths[0] == "common/on_actions/00_spaced file.txt");

        const auto r3 = resolve_directive_targets(pf.domain_kind, pf.domain_dir, pf, pf.directives[3], key_to_vpaths);
        CHECK(r3.status == TargetRouteStatus::Resolved && r3.vpaths.size() == 2);
        CHECK(r3.vpaths[0] == "common/on_actions/EDG_BOHOnActions.txt");
        CHECK(r3.vpaths[1] == "common/on_actions/EDG_H04OnActions.txt");

        const auto r4 = resolve_directive_targets(pf.domain_kind, pf.domain_dir, pf, pf.directives[4], key_to_vpaths);
        CHECK(r4.status == TargetRouteStatus::Resolved && r4.vpaths.size() == 3);
    }

    // 4. Events domain [file=...] attached to <ns>.<num>.
    {
        const std::string ev_patch = "PATCH:EDG_BOH.10[file=EDG_BOHEvents.txt] = { REPLACE:picture = NEW_PIC }\n";
        PatchFile pf = parse_patch_file(ev_patch, "Sub", "ev.txt", "events");
        CHECK(pf.parse_errors.empty());
        CHECK(pf.directives.size() == 1);
        CHECK(pf.directives[0].target_file == "events/EDG_BOHEvents.txt");
        CHECK(extract_root_lookup_key(DomainKind::Events, pf.directives[0].selector) == "EDG_BOH.10");
    }
}

void test_has_content_predicate_and_chained_brackets() {
    std::string orig =
        "on_monthly_pulse = {\n"
        "\t# EDG_H04_base_dip_power_flag (comment must NOT match)\n"
        "\tif = {\n"
        "\t\tlimit = { has_country_flag = EDG_H04_base_dip_power_flag_extra }\n"
        "\t\tadd_dip_power = 99\n"
        "\t}\n"
        "\tif = {\n"
        "\t\tlimit = { has_country_flag = EDG_H04_base_dip_power_flag }\n"
        "\t\tadd_dip_power = 1\n"
        "\t}\n"
        "\tif = {\n"
        "\t\tlimit = { has_country_flag = EDG_H04_full_dip_power_flag }\n"
        "\t\tadd_dip_power = 2\n"
        "\t}\n"
        "}\n"
        "on_monthly_pulse = {\n"
        "\tif = {\n"
        "\t\tlimit = { has_country_flag = second_block_flag }\n"
        "\t\tadd_mil_power = 5\n"
        "\t}\n"
        "}\n";

    std::string patch_src =
        "PATCH:on_monthly_pulse[file=EDG_H04OnActions.txt][1] = {\n"
        "\tINJECT:if[has=EDG_H04_base_dip_power_flag].limit = {\n"
        "\t\tNOT = { has_dlc = \"anvil:edg-expand-core\" }\n"
        "\t}\n"
        "\tREPLACE:if[has=EDG_H04_full_dip_power_flag].add_dip_power = 0\n"
        "}\n"
        "PATCH:on_monthly_pulse[file=EDG_H04OnActions.txt][2] = {\n"
        "\tREPLACE:if[has=second_block_flag].add_mil_power = 10\n"
        "}\n";

    PatchFile pf = parse_patch_file(patch_src, "Sub", "has_test.txt", "common/on_actions");
    CHECK(pf.parse_errors.empty());
    CHECK(pf.directives.size() == 2);

    Document doc = Document::parse(orig);
    ApplyReport rep;
    for (const auto& d : pf.directives) {
        CHECK(PatchApplier::apply_directive(doc, DomainKind::OnActions, d, "has_test.txt", rep));
    }
    CHECK(rep.warnings == 0);
    const std::string out = doc.serialize();

    // Ensure partial substring flag block was NOT modified!
    const auto extra_pos = out.find("EDG_H04_base_dip_power_flag_extra");
    const auto base_pos = out.find("has_country_flag = EDG_H04_base_dip_power_flag\n");
    const auto inject_pos = out.find("has_dlc = \"anvil:edg-expand-core\"");
    CHECK(extra_pos != std::string::npos);
    CHECK(base_pos != std::string::npos);
    CHECK(inject_pos != std::string::npos);
    CHECK(inject_pos > base_pos);
    CHECK(out.find("add_dip_power = 99") != std::string::npos);
    CHECK(out.find("add_dip_power = 0") != std::string::npos);
    CHECK(out.find("add_mil_power = 10") != std::string::npos);
}

void test_store_zip(const char* out_zip_path) {
    // Standard IEEE CRC32 check vector: "123456789" -> 0xCBF43926
    CHECK(StoreZipBuilder::compute_crc32("123456789") == 0xCBF43926u);

    std::vector<StoreZipBuilder::Entry> entries;
    entries.push_back(StoreZipBuilder::Entry{"missions/00EDG_BOHMissions.txt", "test_series = { slot = 1 }\n", 0});
    entries.push_back(StoreZipBuilder::Entry{"events/EDG_BOHEvents.txt", "namespace = EDG_BOH\n", 0});
    const auto zip = StoreZipBuilder::build(std::move(entries));
    CHECK(zip.size() > 100);

    if (out_zip_path != nullptr) {
        std::ofstream ofs(out_zip_path, std::ios::binary | std::ios::trunc);
        ofs.write(reinterpret_cast<const char*>(zip.data()), static_cast<std::streamsize>(zip.size()));
    }
}

}  // namespace

int main(int argc, char** argv) {
    test_missions_patch_and_order_preservation();
    test_events_id_and_option_selectors();
    test_multimod_stacking_after_replace_and_inject();
    test_decisions_and_headers_and_replace_or_create();
    test_on_actions_strict_file_targeting_and_additive_inject();
    test_has_content_predicate_and_chained_brackets();
    test_store_zip(argc > 1 ? argv[1] : nullptr);

    if (g_failures == 0) {
        std::cout << "[PASS] All edg-mod-patcher unit tests passed!\n";
        return 0;
    }
    std::cerr << "[FAIL] " << g_failures << " assertion(s) failed.\n";
    return 1;
}

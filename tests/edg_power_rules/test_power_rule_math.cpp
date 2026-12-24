// Standalone C++20 unit tests for edg-power-rules deterministic math & rule state transitions.
// Build & run under MSVC:
//   cl /nologo /std:c++20 /W4 /WX /utf-8 /EHsc tests/test_power_rule_math.cpp /Fe:tests/out/test_power_rule_math.exe

#include "power_rule_math.hpp"

#include <cstdio>
#include <cstdlib>

using namespace edg_power;

static int g_failures = 0;

#define CHECK_EQ(actual, expected)                                                                      \
    do {                                                                                                \
        const auto _a = (actual);                                                                       \
        const auto _e = (expected);                                                                     \
        if (_a != _e) {                                                                                 \
            std::fprintf(stderr, "FAIL %s:%d: %s == %lld, expected %lld\n", __FILE__, __LINE__, #actual,\
                         static_cast<long long>(_a), static_cast<long long>(_e));                       \
            ++g_failures;                                                                               \
        }                                                                                               \
    } while (0)

#define CHECK_TRUE(cond)                                                                                \
    do {                                                                                                \
        if (!(cond)) {                                                                                  \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
            ++g_failures;                                                                               \
        }                                                                                               \
    } while (0)

int main() {
    // 1. Inactive rule leaves everything untouched
    {
        DipUpkeepRule r{};
        const auto ev = evaluate_dip_upkeep_rule(r, 15, 19, 10);
        CHECK_EQ(ev.raw_rel_penalty, 15);
        CHECK_EQ(ev.other_expenses, 4);
        CHECK_EQ(ev.effective_rel_penalty, 15);
        CHECK_EQ(ev.final_total_expenses, 19);
        CHECK_EQ(ev.relief, 0);
    }

    // 2. EDG_H04_mission_2_7: min_monthly_dip = 3 (relations_only), excess relations = 15, income = 10, no other expenses
    {
        DipUpkeepRulePatch p{};
        p.min_monthly_dip = 3;
        const DipUpkeepRule r = apply_rule_patch(DipUpkeepRule{}, p);
        CHECK_TRUE(r.active);
        CHECK_TRUE(r.has_min_monthly_dip);
        CHECK_EQ(r.min_monthly_dip, 3);

        const auto ev = evaluate_dip_upkeep_rule(r, 15, 15, 10);
        CHECK_EQ(ev.effective_rel_penalty, 7);
        CHECK_EQ(ev.final_total_expenses, 7);
        CHECK_EQ(ev.relief, 8);
        CHECK_EQ(10 - ev.final_total_expenses, 3);
    }

    // 3. EDG_H04_mission_2_7: excess relations small enough that net DIP is already above 3 -> no relief
    {
        DipUpkeepRulePatch p{};
        p.min_monthly_dip = 3;
        const DipUpkeepRule r = apply_rule_patch(DipUpkeepRule{}, p);

        const auto ev = evaluate_dip_upkeep_rule(r, 2, 2, 10);
        CHECK_EQ(ev.effective_rel_penalty, 2);
        CHECK_EQ(ev.final_total_expenses, 2);
        CHECK_EQ(ev.relief, 0);
        CHECK_EQ(10 - ev.final_total_expenses, 8);
    }

    // 4. EDG_H04_mission_2_7: annexing a vassal (-4) + excess relations (-15), income = 10
    //    relations_only trims excess relations to 3 so net DIP = 10 - 4 - 3 = 3
    {
        DipUpkeepRulePatch p{};
        p.min_monthly_dip = 3;
        const DipUpkeepRule r = apply_rule_patch(DipUpkeepRule{}, p);

        const auto ev = evaluate_dip_upkeep_rule(r, 15, 19, 10);
        CHECK_EQ(ev.other_expenses, 4);
        CHECK_EQ(ev.effective_rel_penalty, 3);
        CHECK_EQ(ev.final_total_expenses, 7);
        CHECK_EQ(ev.relief, 12);
        CHECK_EQ(10 - ev.final_total_expenses, 3);
    }

    // 5. EDG_H04_mission_2_7: massive vassal annexation (-9) + excess relations (-15), income = 10
    //    relations_only sets excess relations cost to 0, never subsidizes annexation (net = +1)
    {
        DipUpkeepRulePatch p{};
        p.min_monthly_dip = 3;
        const DipUpkeepRule r = apply_rule_patch(DipUpkeepRule{}, p);

        const auto ev = evaluate_dip_upkeep_rule(r, 15, 24, 10);
        CHECK_EQ(ev.other_expenses, 9);
        CHECK_EQ(ev.effective_rel_penalty, 0);
        CHECK_EQ(ev.final_total_expenses, 9);
        CHECK_EQ(ev.relief, 15);
        CHECK_EQ(10 - ev.final_total_expenses, 1);
    }

    // 6. TotalNet floor mode: massive vassal annexation (-9) + excess relations (-15), income = 10, floor = 3
    //    caps total expenses at 7 so net = +3
    {
        DipUpkeepRulePatch p{};
        p.min_monthly_dip = 3;
        p.floor_mode = FloorMode::TotalNet;
        const DipUpkeepRule r = apply_rule_patch(DipUpkeepRule{}, p);

        const auto ev = evaluate_dip_upkeep_rule(r, 15, 24, 10);
        CHECK_EQ(ev.effective_rel_penalty, 0);
        CHECK_EQ(ev.final_total_expenses, 7);
        CHECK_EQ(ev.relief, 17);
        CHECK_EQ(10 - ev.final_total_expenses, 3);
    }

    // 7. Upgrade path: EDG_H04_mission_2_7 -> EDG_H04_mission_3_12 (ignore_over_limit = yes)
    {
        DipUpkeepRulePatch p1{};
        p1.min_monthly_dip = 3;
        const DipUpkeepRule r1 = apply_rule_patch(DipUpkeepRule{}, p1);

        DipUpkeepRulePatch p2{};
        p2.multiplier_milli = 0;
        const DipUpkeepRule r2 = apply_rule_patch(r1, p2);
        CHECK_TRUE(r2.is_exempt());

        const auto ev = evaluate_dip_upkeep_rule(r2, 50, 54, 10);
        CHECK_EQ(ev.other_expenses, 4);
        CHECK_EQ(ev.effective_rel_penalty, 0);
        CHECK_EQ(ev.final_total_expenses, 4);
        CHECK_EQ(ev.relief, 50);
        CHECK_EQ(10 - ev.final_total_expenses, 6);
    }

    // 8. Scaling (0.5x) + max_penalty cap (3)
    {
        DipUpkeepRulePatch p{};
        p.multiplier_milli = 500;
        p.max_penalty = 3;
        const DipUpkeepRule r = apply_rule_patch(DipUpkeepRule{}, p);

        // 5 excess * 0.5 = 2 (below cap 3)
        const auto ev1 = evaluate_dip_upkeep_rule(r, 5, 5, 10);
        CHECK_EQ(ev1.effective_rel_penalty, 2);
        CHECK_EQ(ev1.relief, 3);

        // 10 excess * 0.5 = 5 -> capped to 3
        const auto ev2 = evaluate_dip_upkeep_rule(r, 10, 10, 10);
        CHECK_EQ(ev2.effective_rel_penalty, 3);
        CHECK_EQ(ev2.relief, 7);
    }

    // 9. Pack/unpack round-trip fidelity (EU4 CVariables persistence model)
    {
        DipUpkeepRulePatch p{};
        p.multiplier_milli = 500;
        p.max_penalty = 4;
        p.min_monthly_dip = 3;
        p.floor_mode = FloorMode::TotalNet;
        p.tooltip_key_hash = hash_tooltip_key("EDG_H04_CUSTOM_TT");
        const DipUpkeepRule r = apply_rule_patch(DipUpkeepRule{}, p);

        const std::uint32_t flags = r.pack_flags();
        const DipUpkeepRule restored =
            DipUpkeepRule::unpack(flags, r.multiplier_milli, r.max_penalty, r.min_monthly_dip, r.tooltip_key_hash);

        CHECK_TRUE(restored.active);
        CHECK_TRUE(restored.has_multiplier);
        CHECK_EQ(restored.multiplier_milli, 500);
        CHECK_TRUE(restored.has_max_penalty);
        CHECK_EQ(restored.max_penalty, 4);
        CHECK_TRUE(restored.has_min_monthly_dip);
        CHECK_EQ(restored.min_monthly_dip, 3);
        CHECK_EQ(static_cast<int>(restored.floor_mode), static_cast<int>(FloorMode::TotalNet));
        CHECK_EQ(restored.tooltip_key_hash, r.tooltip_key_hash);
        CHECK_TRUE(restored.tooltip_key_hash > 0 && restored.tooltip_key_hash <= 0x1FFFFFFFu);
    }

    // 10. Clear resets completely
    {
        DipUpkeepRulePatch p1{};
        p1.min_monthly_dip = 3;
        const DipUpkeepRule r1 = apply_rule_patch(DipUpkeepRule{}, p1);
        DipUpkeepRulePatch p2{};
        p2.clear = true;
        const DipUpkeepRule r2 = apply_rule_patch(r1, p2);
        CHECK_TRUE(!r2.active);
        CHECK_EQ(r2.pack_flags(), 0u);
    }

    // 11. Fixed-point & literal parsers
    {
        CHECK_EQ(*parse_fixed_milli("0.5"), 500);
        CHECK_EQ(*parse_fixed_milli(" 1.25 "), 1250);
        CHECK_EQ(*parse_fixed_milli("-3"), -3000);
        CHECK_EQ(*parse_int_literal("3"), 3);
        CHECK_EQ(*parse_bool_literal("YES"), true);
        CHECK_EQ(*parse_bool_literal("no"), false);
        CHECK_TRUE(!parse_fixed_milli("abc").has_value());
    }

    if (g_failures == 0) {
        std::printf("ALL 11 edg-power-rules math test groups PASSED.\n");
        return 0;
    }
    std::fprintf(stderr, "%d assertion(s) FAILED.\n", g_failures);
    return 1;
}

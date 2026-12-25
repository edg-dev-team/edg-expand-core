#include "primitive_logic.hpp"

#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

using namespace edg_script;

static void test_dynamic_pattern_and_binary() {
    std::string out;
    assert(format_indexed_pattern("EDG_SMO_revolution_rank_modifier_#", 11, out));
    assert(out == "EDG_SMO_revolution_rank_modifier_11");

    assert(format_indexed_pattern("EDG_BOH_tarot_card_link_#_flag", 0, out));
    assert(out == "EDG_BOH_tarot_card_link_0_flag");

    // Fallback when '#' is omitted
    assert(format_indexed_pattern("EDG_MOD_PREFIX", 4, out));
    assert(out == "EDG_MOD_PREFIX_4");

    assert(!format_indexed_pattern("   ", 1, out));

    std::vector<std::int64_t> all_bits;
    std::vector<std::int64_t> active_bits;
    compute_binary_decomposition(29, 32, true, all_bits, active_bits);
    assert((all_bits == std::vector<std::int64_t>{1, 2, 4, 8, 16, 32}));
    assert((active_bits == std::vector<std::int64_t>{1, 4, 8, 16}));

    // Overflow clamp: 999 with max_bit=16 -> clamped to 31 -> {1,2,4,8,16}
    compute_binary_decomposition(999, 16, true, all_bits, active_bits);
    assert((active_bits == std::vector<std::int64_t>{1, 2, 4, 8, 16}));

    // Zero or negative -> empty active bits
    compute_binary_decomposition(-5, 16, true, all_bits, active_bits);
    assert(active_bits.empty());
    assert(all_bits.size() == 5);
}

static void test_raze_math() {
    RazeMathInput in;
    in.base_tax_milli = 4000;   // 4 -> loses 1
    in.base_prod_milli = 5000;  // 5 -> loses 2
    in.base_mp_milli = 1000;    // 1 -> loses 0
    in.mil_tech_level = 3;      // no decay at tech 3
    in.raze_power_gain_mod_milli = 200;  // +20% -> 30 power per dev
    in.unity_per_dev_milli = 500;
    in.gold_per_dev_milli = 5000;

    RazeMathOutput out = compute_raze_math(in);
    assert(out.tax_lost_int == 1);
    assert(out.prod_lost_int == 2);
    assert(out.mp_lost_int == 0);
    assert(out.total_lost_int == 3);
    assert(out.adm_gained == 30);
    assert(out.dip_gained == 60);
    assert(out.mil_gained == 0);
    assert(out.unity_gained_milli == 1500);
    assert(out.gold_gained_milli == 15000);

    // Tech 23 decay (-80% -> 20% of 25 = 5 per dev) vs respect_mil_tech_decay = false
    in.raze_power_gain_mod_milli = 0;
    in.mil_tech_level = 25;
    in.respect_mil_tech_decay = true;
    out = compute_raze_math(in);
    assert(out.adm_gained == 5);
    assert(out.dip_gained == 10);

    in.respect_mil_tech_decay = false;
    out = compute_raze_math(in);
    assert(out.adm_gained == 25);
    assert(out.dip_gained == 50);
}

static void test_construction_and_unit_masks() {
    bool ok = false;
    const std::uint32_t m1 = parse_construction_mask("missionary culture, canal", ok);
    assert(ok);
    assert((m1 & kConstBitMissionary) != 0);
    assert((m1 & kConstBitCulture) != 0);
    assert((m1 & kConstBitGreatProject) != 0);
    assert((m1 & kConstBitBuilding) == 0);

    const std::uint32_t m_bad = parse_construction_mask("building unknown_foo", ok);
    assert(!ok);
    assert((m_bad & kConstBitBuilding) != 0);

    assert(parse_unit_branch_selector("heavy_ship") == 3);
    assert(parse_unit_branch_selector("all_navy") == 9);
    assert(branch_matches_selector(3, 9));
    assert(branch_matches_selector(6, 9));
    assert(!branch_matches_selector(0, 9));
    assert(branch_matches_selector(0, 8));
}

int main() {
    test_dynamic_pattern_and_binary();
    test_raze_math();
    test_construction_and_unit_masks();
    std::printf("[OK] test_primitive_logic: all assertions passed\n");
    return 0;
}

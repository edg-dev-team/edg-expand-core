#include "logic.hpp"

#include <cstdio>
#include <cstdlib>

namespace {

int g_failed = 0;

void expect(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] %s\n", msg);
        ++g_failed;
    }
}

void test_peace_treaty_vec_count() {
    using namespace edg_vanilla_fixes;

    // Empty vector (begin == end == 0)
    const auto empty = peace_treaty_vec_count(0, 0);
    expect(empty.has_value() && *empty == 0, "empty vector (0,0) -> 0");

    // Valid non-empty vector with 5 pointers (40 bytes)
    const auto five = peace_treaty_vec_count(0x100000, 0x100028);
    expect(five.has_value() && *five == 5, "valid 5-element vector -> 5");

    // Valid allocated empty vector (begin == end >= 0x10000)
    const auto alloc_empty = peace_treaty_vec_count(0x200000, 0x200000);
    expect(alloc_empty.has_value() && *alloc_empty == 0, "allocated empty vector -> 0");

    // Corrupt ranges must return nullopt
    expect(!peace_treaty_vec_count(0x100, 0x108).has_value(), "low invalid pointer rejected");
    expect(!peace_treaty_vec_count(0x200010, 0x200000).has_value(), "end < begin rejected");
    expect(!peace_treaty_vec_count(0x200000, 0x200004).has_value(), "misaligned byte span rejected");
    expect(!peace_treaty_vec_count(0, 0x200000).has_value(), "null begin with non-null end rejected");
}

void test_peace_treaty_loop_guard() {
    using namespace edg_vanilla_fixes;

    // Normal progress: 1 treaty loaded, keep looping for potential next treaty
    expect(should_continue_peace_treaty_loop(0, 1, 1), "progress 0->1 continues");
    expect(should_continue_peace_treaty_loop(10, 11, 2), "progress 10->11 continues");

    // Reached EOF: no new treaty added
    expect(!should_continue_peace_treaty_loop(0, 0, 1), "no progress 0->0 stops");
    expect(!should_continue_peace_treaty_loop(5, 5, 6), "no progress 5->5 stops");

    // Unreadable count stops safely
    expect(!should_continue_peace_treaty_loop(std::nullopt, 1, 1), "missing before stops");
    expect(!should_continue_peace_treaty_loop(0, std::nullopt, 1), "missing after stops");

    // Hard iteration cap stops runaway loop
    expect(should_continue_peace_treaty_loop(0, 1, kMaxPeaceTreatiesPerFile - 1),
           "below cap continues");
    expect(!should_continue_peace_treaty_loop(0, 1, kMaxPeaceTreatiesPerFile),
           "at cap stops");
}

void test_gov_mech_power_block_skip() {
    using namespace edg_vanilla_fixes;

    // range_modifier (0x3E9D) with '{' must be skipped in Pass 1
    expect(should_skip_unhandled_gov_power_block(kGovPowerRangeModifier, kTokenOpenBrace),
           "range_modifier with '{' must skip");

    // range_modifier with non-brace value (malformed scalar) should not invoke block skipper
    expect(!should_skip_unhandled_gov_power_block(kGovPowerRangeModifier, 5),
           "range_modifier with non-brace must not skip");

    // Vanilla already handles 0x3D1E..0x3D21; let original code handle them
    expect(!should_skip_unhandled_gov_power_block(kGovPowerScaledModifier, kTokenOpenBrace),
           "scaled_modifier passes through to vanilla");
    expect(!should_skip_unhandled_gov_power_block(kGovPowerReverseScaledModifier, kTokenOpenBrace),
           "reverse_scaled_modifier passes through to vanilla");
    expect(!should_skip_unhandled_gov_power_block(kGovPowerOnMaxReached, kTokenOpenBrace),
           "on_max_reached passes through to vanilla");
    expect(!should_skip_unhandled_gov_power_block(kGovPowerOnMinReached, kTokenOpenBrace),
           "on_min_reached passes through to vanilla");

    // Scalar fields (min, max, base_monthly_growth, gui) must pass through
    expect(!should_skip_unhandled_gov_power_block(0x02A3, 6), "min scalar passes through");
    expect(!should_skip_unhandled_gov_power_block(0x3D1C, 6), "base_monthly_growth scalar passes through");
    expect(!should_skip_unhandled_gov_power_block(0x00C0, 2), "gui scalar passes through");

    // Any other unknown braced block inside a power should also be safely skipped
    expect(should_skip_unhandled_gov_power_block(0x7FFF, kTokenOpenBrace),
           "unknown braced block skips safely");
}

}  // namespace

int main() {
    test_peace_treaty_vec_count();
    test_peace_treaty_loop_guard();
    test_gov_mech_power_block_skip();

    if (g_failed != 0) {
        std::fprintf(stderr, "edg_vanilla_fixes unit tests: %d failure(s)\n", g_failed);
        return EXIT_FAILURE;
    }
    std::printf("edg_vanilla_fixes unit tests: ALL PASSED\n");
    return EXIT_SUCCESS;
}

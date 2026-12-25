#include "modules/edg_vanilla_fixes/module.hpp"

// EDG Vanilla Fixes (`edg_vanilla_fixes` module of `edg-expand-core`):
// Targeted fixes for vanilla EU4 1.37.5 script/database loader hardcoding bugs
// (`affects_gameplay = true`, opt-in for Ironman/MP).
//
// Current fixes:
//   1. `common/peace_treaties` multi-entry file loop (0x9D33D0):
//      `CPeaceTreatyDataBase::Read(db, reader)` checks `PeekNextToken != EOF`
//      once with an `if` instead of a `while` loop, so only the first peace
//      treaty declared in each `.txt` file is loaded and all subsequent ones
//      are silently ignored. Looping `next(db, reader)` until the treaty vector
//      stops growing restores full multi-entry file loading.
//   2. `common/government_mechanics` Pass 1 `range_modifier` block skip (0x7B7FE0):
//      During Pass 1 preload (`0x7B86D0`), `PowerPreReader::ReadMember` skips
//      `scaled_modifier`/`reverse_scaled_modifier`/`on_max_reached`/`on_min_reached`
//      via `0x7BEA50`, but omits `range_modifier` (token `0x3E9D`) and returns
//      without consuming its `{ ... }` block. That desynchronizes the brace
//      stream and causes subsequent powers/mechanics in the same file to miss
//      Pass 1 pre-registration of `monthly_<power>` and `<power>_gain_modifier`.
//      Consuming unhandled `{ ... }` blocks via `0x7BEA50` eliminates the desync.

#include "core/game_bridge.hpp"
#include "core/game_layout.hpp"
#include "modules/edg_vanilla_fixes/logic.hpp"
#include "settings.gen.hpp"
#include "symbols.gen.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace edg::vanilla_fixes {
namespace {

using namespace edg_vanilla_fixes;

using SkipBlockFn = void (*)(void*);

anvil::HookOf<sym::peace_treaty_db_read> g_hook_peace_treaty_db_read;
anvil::HookOf<sym::gov_mech_pre_power_read_member> g_hook_gov_mech_pre_power_read_member;
SkipBlockFn g_skip_block_fn = nullptr;

std::atomic<bool> g_suspended{false};
std::atomic<std::uint32_t> g_peace_diag_budget{32};
std::atomic<std::uint32_t> g_gov_mech_diag_budget{32};
std::atomic<std::uint64_t> g_multi_treaty_files{0};
std::atomic<std::uint64_t> g_extra_treaties_loaded{0};
std::atomic<std::uint64_t> g_skipped_power_blocks{0};

std::optional<std::size_t> read_peace_treaty_count(const void* db) noexcept {
    if (db == nullptr) return std::nullopt;
    const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(db);
    std::uintptr_t begin = 0;
    std::uintptr_t end = 0;
    if (!edg::core::safe_read(base + 0x00, begin) || !edg::core::safe_read(base + 0x08, end)) {
        return std::nullopt;
    }
    return peace_treaty_vec_count(begin, end);
}

void detour_peace_treaty_db_read(void* db, void* reader) noexcept {
    if (g_suspended.load(std::memory_order_acquire) ||
        !cfg::vanilla_fixes_peace_treaties_multi_entry.get() ||
        db == nullptr || reader == nullptr) {
        g_hook_peace_treaty_db_read.next(db, reader);
        return;
    }

    std::size_t loaded_in_file = 0;
    for (std::size_t iter = 0; iter < kMaxPeaceTreatiesPerFile; ++iter) {
        const auto before = read_peace_treaty_count(db);
        g_hook_peace_treaty_db_read.next(db, reader);
        const auto after = read_peace_treaty_count(db);

        if (before.has_value() && after.has_value() && *after > *before) {
            loaded_in_file += (*after - *before);
        }
        if (!should_continue_peace_treaty_loop(before, after, iter + 1)) {
            break;
        }
    }

    if (loaded_in_file > 1) {
        const std::uint64_t file_idx = g_multi_treaty_files.fetch_add(1, std::memory_order_relaxed) + 1;
        const std::uint64_t extra_total =
            g_extra_treaties_loaded.fetch_add(loaded_in_file - 1, std::memory_order_relaxed) + (loaded_in_file - 1);
        if (cfg::vanilla_fixes_debug_log.get() && g_peace_diag_budget.load(std::memory_order_relaxed) > 0) {
            if (g_peace_diag_budget.fetch_sub(1, std::memory_order_relaxed) > 0) {
                try {
                    anvil::Host{}.info(
                        "edg-expand-core [edg_vanilla_fixes]: peace_treaties multi-entry file #{} loaded {} treaties (extra total: {})",
                        file_idx, loaded_in_file, extra_total);
                } catch (...) {
                }
            }
        }
    }
}

void detour_gov_mech_pre_power_read_member(void* pre_power, void* reader, std::int32_t token) noexcept {
    if (!g_suspended.load(std::memory_order_acquire) &&
        cfg::vanilla_fixes_gov_mech_range_modifier_preload.get() &&
        reader != nullptr && g_skip_block_fn != nullptr) {
        std::int32_t rhs_type = 0;
        const std::uintptr_t rhs_addr =
            reinterpret_cast<std::uintptr_t>(reader) + edg::core::g_layout.reader_rhs;
        if (edg::core::safe_read(rhs_addr, rhs_type) &&
            should_skip_unhandled_gov_power_block(token, rhs_type)) {
            g_skip_block_fn(reader);
            const std::uint64_t skipped = g_skipped_power_blocks.fetch_add(1, std::memory_order_relaxed) + 1;
            if (cfg::vanilla_fixes_debug_log.get() && g_gov_mech_diag_budget.load(std::memory_order_relaxed) > 0) {
                if (g_gov_mech_diag_budget.fetch_sub(1, std::memory_order_relaxed) > 0) {
                    try {
                        anvil::Host{}.info(
                            "edg-expand-core [edg_vanilla_fixes]: Pass 1 government_mechanics skipped unhandled power block token=0x{:X} (count={})",
                            static_cast<std::uint32_t>(token), skipped);
                    } catch (...) {
                    }
                }
            }
            return;
        }
    }
    g_hook_gov_mech_pre_power_read_member.next(pre_power, reader, token);
}

}  // namespace

bool init(edg::core::ModuleContext& ctx) {
    auto mod = ctx.open_module("edg_vanilla_fixes");
    if (!mod) return false;

    anvil::Host& host = *mod;
    g_skip_block_fn = host.function<sym::Types::gov_mech_skip_block>(sym::gov_mech_skip_block);

    host.hook(g_hook_peace_treaty_db_read, sym::peace_treaty_db_read, &detour_peace_treaty_db_read);
    host.hook(g_hook_gov_mech_pre_power_read_member,
              sym::gov_mech_pre_power_read_member,
              &detour_gov_mech_pre_power_read_member);

    host.subscribe(ANVIL_EVENT_SUSPENDED, []() {
        g_suspended.store(true, std::memory_order_release);
    });
    host.subscribe(ANVIL_EVENT_RESUMED, []() {
        g_suspended.store(false, std::memory_order_release);
    });

    host.info(
        "edg-expand-core [edg_vanilla_fixes]: initialized (peace_treaties_multi_entry={}, gov_mech_range_modifier_preload={})",
        cfg::vanilla_fixes_peace_treaties_multi_entry.get() ? "on" : "off",
        cfg::vanilla_fixes_gov_mech_range_modifier_preload.get() ? "on" : "off");
    return true;
}

}  // namespace edg::vanilla_fixes

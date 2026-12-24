#include "modules/edg_engine_fixes/module.hpp"

// EDG Engine Fixes (`edg_engine_fixes` module of `edg-expand-core`):
// Read-only / non-gameplay engine stability fixes (`affects_gameplay = false`).
//
// Current fixes:
//   1. Vanilla EU4 1.37.5 duplicate-localisation stack overflow (0x16FB1C0):
//      CLocalization's duplicate-key diagnostic loop allocates three temporary
//      pointer arrays via `_alloca` (0xA110CA7E) inside a `for` loop without
//      releasing stack space between iterations. Large mod stacks (e.g. EDG +
//      submods + Chinese translation packs) exceed the 4 MB main-thread stack
//      and crash with 0xC00000FD during startup localisation loading.
//      Because 0x16FB1C0 only logs collisions to text.log and never mutates the
//      localisation database or gamestate, replacing it with an O(N) O(1)-stack
//      pass prevents the crash and speeds up startup with zero gameplay impact.

#include "core/game_bridge.hpp"
#include "symbols.gen.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

namespace edg::engine_fixes {
namespace {

anvil::HookOf<sym::loc_bucket_check_duplicates> g_hook_loc_dup_check;
std::atomic<bool> g_suspended{false};

std::size_t count_duplicate_hash_groups(const void* bucket) noexcept {
    if (bucket == nullptr) return 0;
    const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(bucket);

    std::uintptr_t begin = 0;
    std::uintptr_t end = 0;
    if (!edg::core::safe_read(base + 0x20, begin) || !edg::core::safe_read(base + 0x28, end)) {
        return 0;
    }
    if (begin < 0x10000 || end <= begin || ((end - begin) & 0xFu) != 0) {
        return 0;
    }

    const std::size_t count = (end - begin) >> 4;
    if (count < 2 || count > 4000000) return 0;

    std::size_t dup_groups = 0;
    std::uint64_t prev_hash = 0;
    if (!edg::core::safe_read(begin, prev_hash)) return 0;

    bool in_run = false;
    for (std::size_t i = 1; i < count; ++i) {
        std::uint64_t cur_hash = 0;
        if (!edg::core::safe_read(begin + i * 16, cur_hash)) break;
        if (cur_hash == prev_hash) {
            if (!in_run) {
                ++dup_groups;
                in_run = true;
            }
        } else {
            in_run = false;
            prev_hash = cur_hash;
        }
    }
    return dup_groups;
}

bool detour_loc_bucket_check_duplicates(const void* bucket, void* unused) noexcept {
    if (g_suspended.load(std::memory_order_acquire)) {
        return g_hook_loc_dup_check.next(bucket, unused);
    }
    try {
        const std::size_t dup_groups = count_duplicate_hash_groups(bucket);
        if (dup_groups > 0) {
            const std::string bucket_name =
                bucket != nullptr ? edg::core::copy_game_string(reinterpret_cast<std::uintptr_t>(bucket)) : std::string{};
            anvil::Host{}.info(
                "edg-expand-core [edg_engine_fixes]: skipped vanilla _alloca duplicate-loc dump for '{}' ({} duplicate key group(s))",
                bucket_name.empty() ? "?" : bucket_name,
                dup_groups);
        }
    } catch (...) {
    }
    return false;
}

}  // namespace

bool init(edg::core::ModuleContext& ctx) {
    auto mod = ctx.open_module("edg_engine_fixes");
    if (!mod) return false;

    anvil::Host& host = *mod;
    host.hook(g_hook_loc_dup_check, sym::loc_bucket_check_duplicates, &detour_loc_bucket_check_duplicates);

    host.subscribe(ANVIL_EVENT_SUSPENDED, []() {
        g_suspended.store(true, std::memory_order_release);
    });
    host.subscribe(ANVIL_EVENT_RESUMED, []() {
        g_suspended.store(false, std::memory_order_release);
    });

    host.info("edg-expand-core [edg_engine_fixes]: initialized (loc_duplicate_alloca_fix=on)");
    return true;
}

}  // namespace edg::engine_fixes

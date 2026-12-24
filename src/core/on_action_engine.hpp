#pragma once

// Unified native custom on_action dispatcher for EDG Expand Core.
// Leverages EU4's own COnActionDataBase (which already parses arbitrary top-level
// keys in `common/on_actions/*.txt` with multi-file accumulation, `events = {}`,
// `random_events = {}`, and raw effects) and exposes clean registration + firing
// with per-module suspension support.

#include "core/game_bridge.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace edg::core {

inline constexpr std::uint32_t kInvalidOnActionHandle = 0xFFFFFFFFu;

class OnActionEngine {
public:
    static OnActionEngine& instance() noexcept;

    // Registers a custom on_action key (e.g. "on_built") to be fired by a module.
    // Returns a compact handle for fast dispatch, or kInvalidOnActionHandle on failure.
    std::uint32_t register_on_action(std::string key, const std::atomic<bool>* module_suspended = nullptr);

    // Initializes the global COnActionDataBase pointer slot from verified symbols.
    bool install(anvil::Host& host);

    // Fires a registered custom on_action on `scope` (CEventScope*).
    // Returns true if the action was invoked (db ready, not suspended).
    bool fire(std::uint32_t handle, void* scope) noexcept;

    // Fires an arbitrary on_action name directly (for ad-hoc callers).
    bool fire_by_name(std::string_view key, void* scope) noexcept;

    void set_suspended(bool s) noexcept { suspended_.store(s, std::memory_order_release); }
    bool is_suspended() const noexcept { return suspended_.load(std::memory_order_acquire); }

    std::size_t registered_count() const noexcept { return entries_.size(); }

private:
    struct Entry {
        std::string key;
        const std::atomic<bool>* module_suspended = nullptr;
    };

    std::vector<Entry> entries_;
    std::uintptr_t db_slot_addr_ = 0;
    std::atomic<bool> suspended_{false};
    bool installed_ = false;

    bool is_entry_suspended(const Entry& e) const noexcept;
    void* get_db_ptr() const noexcept;
    static bool call_find_and_trigger_seh(void* db, const char* name, void* scope) noexcept;
};

}  // namespace edg::core

#pragma once

// Pure C++20 building action context stack & filter matcher for edg_building_actions.
// Zero EU4/Windows dependencies so it can be unit-tested natively.

#include "core/text_utils.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace edg_building_actions {

enum class BuildingEventKind : std::uint8_t {
    OnBuilt = 0,
    OnDestroyed,
    OnObsolete,
    OnConstructionStarted,
    OnConstructionCanceled,
};

struct ActiveBuildingContext {
    BuildingEventKind kind = BuildingEventKind::OnBuilt;
    std::string building_key_lower;  // lower-case building script key (e.g. "temple")
    bool is_manufactory = false;
    std::int32_t cost = 0;
};

struct BuildingFilterSpec {
    std::vector<std::string> allowed_keys_lower;  // empty = match any building name
    std::optional<bool> require_manufactory;
    std::optional<std::int32_t> min_cost;
    std::optional<std::int32_t> max_cost;
};

inline bool matches_building_filter(const BuildingFilterSpec& filter,
                                    const ActiveBuildingContext& ctx) noexcept {
    if (!filter.allowed_keys_lower.empty()) {
        bool found = false;
        for (const auto& k : filter.allowed_keys_lower) {
            if (k == ctx.building_key_lower) {
                found = true;
                break;
            }
        }
        if (!found) return false;
    }
    if (filter.require_manufactory.has_value() && ctx.is_manufactory != *filter.require_manufactory) {
        return false;
    }
    if (filter.min_cost.has_value() && ctx.cost < *filter.min_cost) {
        return false;
    }
    if (filter.max_cost.has_value() && ctx.cost > *filter.max_cost) {
        return false;
    }
    return true;
}

// Reentrancy-safe thread-local stack of active building action contexts.
inline std::vector<ActiveBuildingContext>& active_context_stack() noexcept {
    thread_local std::vector<ActiveBuildingContext> stack;
    return stack;
}

inline const ActiveBuildingContext* current_active_building() noexcept {
    const auto& st = active_context_stack();
    return st.empty() ? nullptr : &st.back();
}

class ScopedActiveBuilding {
public:
    explicit ScopedActiveBuilding(ActiveBuildingContext ctx) {
        active_context_stack().push_back(std::move(ctx));
    }
    ~ScopedActiveBuilding() {
        auto& st = active_context_stack();
        if (!st.empty()) st.pop_back();
    }
    ScopedActiveBuilding(const ScopedActiveBuilding&) = delete;
    ScopedActiveBuilding& operator=(const ScopedActiveBuilding&) = delete;
};

}  // namespace edg_building_actions

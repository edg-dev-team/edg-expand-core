#include "modules/edg_building_actions/module.hpp"

#include "core/game_bridge.hpp"
#include "core/game_layout.hpp"
#include "core/on_action_engine.hpp"
#include "core/trigger_engine.hpp"
#include "modules/edg_building_actions/building_filter.hpp"
#include "modules/edg_building_actions/trigger_action_building.hpp"
#include "settings.gen.hpp"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>

namespace edg::building_actions {
namespace {

using namespace edg::core;
using namespace edg_building_actions;

// Verified CBuilding field offsets on EU4 1.37.5 Steam x64
inline constexpr std::size_t kBuildingNameOffset = 0x28;          // std::string
inline constexpr std::size_t kBuildingIsManufactoryOffset = 0x6B; // uint8_t
inline constexpr std::size_t kBuildingCostOffset = 0x744;         // int32_t
inline constexpr std::size_t kProvinceIdOffset = 0x20;            // int32_t
inline constexpr std::size_t kScopeFromOffset = 0x18;             // CEventScope*

std::atomic<bool> g_suspended{false};
std::atomic<std::uint32_t> g_diag_budget{64};

std::uintptr_t g_game_state_slot = 0;
std::size_t g_history_init_off = 0x7484;

std::uint32_t g_h_on_built = kInvalidOnActionHandle;
std::uint32_t g_h_on_destroyed = kInvalidOnActionHandle;
std::uint32_t g_h_on_obsolete = kInvalidOnActionHandle;
std::uint32_t g_h_on_started = kInvalidOnActionHandle;
std::uint32_t g_h_on_canceled = kInvalidOnActionHandle;

anvil::HookOf<sym::building_on_built> g_hook_on_built;
anvil::HookOf<sym::building_on_destroyed> g_hook_on_destroyed;
anvil::HookOf<sym::building_on_obsolete> g_hook_on_obsolete;
anvil::HookOf<sym::building_on_construction_started> g_hook_on_started;
anvil::HookOf<sym::building_on_construction_canceled> g_hook_on_canceled;

bool is_history_initialized() noexcept {
    if (g_game_state_slot < 0x10000) return false;
    std::uintptr_t gs = 0;
    if (!safe_read(g_game_state_slot, gs) || gs < 0x10000) return false;
    std::uint8_t flag = 0;
    return safe_read(gs + g_history_init_off, flag) && flag != 0;
}

bool read_building_context(const void* building, BuildingEventKind kind, ActiveBuildingContext& out) noexcept {
    if (building == nullptr) return false;
    const std::uintptr_t b = reinterpret_cast<std::uintptr_t>(building);
    out.kind = kind;
    out.building_key_lower = ascii_lower(copy_game_string(b + kBuildingNameOffset));
    std::uint8_t manuf = 0;
    if (safe_read(b + kBuildingIsManufactoryOffset, manuf)) {
        out.is_manufactory = (manuf != 0);
    }
    std::int32_t cost = 0;
    if (safe_read(b + kBuildingCostOffset, cost)) {
        out.cost = cost;
    }
    return !out.building_key_lower.empty();
}

void fire_building_on_action_seh(std::uint32_t handle, std::int32_t province_id, std::uint64_t country_tag) noexcept {
    auto scope_ctor = anvil::Host{}.function<sym::Types::scope_ctor>(sym::scope_ctor);
    auto scope_dtor = anvil::Host{}.function<sym::Types::scope_dtor>(sym::scope_dtor);
    if (!scope_ctor || !scope_dtor) return;

    alignas(16) std::uint8_t from_buf[kScopeBytes]{};
    alignas(16) std::uint8_t main_buf[kScopeBytes]{};
    __try {
        scope_ctor(from_buf, country_tag, 0, 0);
        scope_ctor(main_buf, kInvalidTag, province_id, 0);

        void* orig_from = nullptr;
        std::memcpy(&orig_from, main_buf + kScopeFromOffset, sizeof(orig_from));
        void* from_ptr = from_buf;
        std::memcpy(main_buf + kScopeFromOffset, &from_ptr, sizeof(from_ptr));

        OnActionEngine::instance().fire(handle, main_buf);

        std::memcpy(main_buf + kScopeFromOffset, &orig_from, sizeof(orig_from));
        scope_dtor(main_buf);
        scope_dtor(from_buf);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void dispatch_building_event(BuildingEventKind kind, std::uint32_t handle,
                             const void* building, void* province, std::uint64_t country_tag) noexcept {
    if (g_suspended.load(std::memory_order_acquire)) return;
    if (!building || !province || handle == kInvalidOnActionHandle) return;
    if (!is_history_initialized()) return;

    std::int32_t prov_id = 0;
    if (!safe_read(reinterpret_cast<std::uintptr_t>(province) + kProvinceIdOffset, prov_id) || prov_id <= 0) {
        return;
    }

    try {
        ActiveBuildingContext ctx;
        if (!read_building_context(building, kind, ctx)) return;
        ScopedActiveBuilding guard(ctx);

        fire_building_on_action_seh(handle, prov_id, country_tag);

        if (cfg::building_actions_debug_log.get() && g_diag_budget.load(std::memory_order_relaxed) > 0) {
            if (g_diag_budget.fetch_sub(1, std::memory_order_relaxed) > 0) {
                anvil::Host{}.info("edg_building_actions: kind={} building={} prov={} manuf={} cost={}",
                                   static_cast<int>(kind), ctx.building_key_lower, prov_id,
                                   ctx.is_manufactory ? 1 : 0, ctx.cost);
            }
        }
    } catch (...) {
    }
}

void detour_on_built(const void* building, void* province, std::uint64_t country_tag) noexcept {
    g_hook_on_built.next(building, province, country_tag);
    dispatch_building_event(BuildingEventKind::OnBuilt, g_h_on_built, building, province, country_tag);
}

void detour_on_destroyed(const void* building, void* province, std::uint64_t country_tag) noexcept {
    g_hook_on_destroyed.next(building, province, country_tag);
    dispatch_building_event(BuildingEventKind::OnDestroyed, g_h_on_destroyed, building, province, country_tag);
}

void detour_on_obsolete(const void* building, void* province, std::uint64_t country_tag) noexcept {
    g_hook_on_obsolete.next(building, province, country_tag);
    dispatch_building_event(BuildingEventKind::OnObsolete, g_h_on_obsolete, building, province, country_tag);
}

void detour_on_started(const void* building, void* province, std::uint64_t country_tag) noexcept {
    g_hook_on_started.next(building, province, country_tag);
    dispatch_building_event(BuildingEventKind::OnConstructionStarted, g_h_on_started, building, province, country_tag);
}

void detour_on_canceled(const void* building, void* province, std::uint64_t country_tag) noexcept {
    g_hook_on_canceled.next(building, province, country_tag);
    dispatch_building_event(BuildingEventKind::OnConstructionCanceled, g_h_on_canceled, building, province, country_tag);
}

}  // namespace

bool init(edg::core::ModuleContext& ctx) {
    auto mod = ctx.open_module("edg_building_actions");
    if (!mod) return false;

    anvil::Host host;
    const std::uintptr_t gs_rva = static_cast<std::uintptr_t>(
        host.value(sym::building_history_init_site, "bldg_game_state_ptr"));
    g_history_init_off = static_cast<std::size_t>(
        host.value(sym::building_history_init_site, "bldg_history_init_off"));
    g_game_state_slot = g_layout.image_base + gs_rva;

    auto& oa = OnActionEngine::instance();
    g_h_on_built = oa.register_on_action("on_built", &g_suspended);
    g_h_on_destroyed = oa.register_on_action("on_destroyed", &g_suspended);
    g_h_on_obsolete = oa.register_on_action("on_obsolete", &g_suspended);
    g_h_on_started = oa.register_on_action("on_construction_started", &g_suspended);
    g_h_on_canceled = oa.register_on_action("on_construction_canceled", &g_suspended);

    if (!register_action_building(TriggerEngine::instance(), &g_suspended)) {
        throw anvil::Error(ANVIL_ERROR_INTERNAL, "edg-expand-core: failed to register edg_action_building");
    }

    mod->hook(g_hook_on_built, sym::building_on_built, &detour_on_built);
    mod->hook(g_hook_on_destroyed, sym::building_on_destroyed, &detour_on_destroyed);
    mod->hook(g_hook_on_obsolete, sym::building_on_obsolete, &detour_on_obsolete);
    mod->hook(g_hook_on_started, sym::building_on_construction_started, &detour_on_started);
    mod->hook(g_hook_on_canceled, sym::building_on_construction_canceled, &detour_on_canceled);

    mod->subscribe(ANVIL_EVENT_SUSPENDED, []() {
        g_suspended.store(true, std::memory_order_release);
    });
    mod->subscribe(ANVIL_EVENT_RESUMED, []() {
        g_suspended.store(false, std::memory_order_release);
    });

    mod->info("edg-expand-core [edg_building_actions]: initialized (on_actions: on_built, on_destroyed, on_obsolete, on_construction_started, on_construction_canceled; trigger: edg_action_building)");
    return true;
}

}  // namespace edg::building_actions

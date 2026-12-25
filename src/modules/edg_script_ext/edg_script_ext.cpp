#include "modules/edg_script_ext/module.hpp"

#include "core/effect_engine.hpp"
#include "core/trigger_engine.hpp"
#include "modules/edg_script_ext/effect_add_value_from_var.hpp"
#include "modules/edg_script_ext/effect_eval_var.hpp"
#include "modules/edg_script_ext/effect_manipulate_units.hpp"
#include "modules/edg_script_ext/effect_raze_province.hpp"
#include "modules/edg_script_ext/effect_sync_dynamic.hpp"
#include "modules/edg_script_ext/effect_transfer_var.hpp"
#include "modules/edg_script_ext/trigger_check_var_expr.hpp"
#include "modules/edg_script_ext/trigger_province_queries.hpp"

#include <atomic>

namespace edg::script_ext {
namespace {

std::atomic<bool> g_suspended{false};

}  // namespace

bool init(edg::core::ModuleContext& ctx) {
    auto mod = ctx.open_module("edg_script_ext");
    if (!mod) return false;

    auto& effects = edg::core::EffectEngine::instance();
    auto& triggers = edg::core::TriggerEngine::instance();

    if (!edg_script::register_add_value_from_var(effects, &g_suspended)) {
        throw anvil::Error(ANVIL_ERROR_INTERNAL, "edg-expand-core: failed to register edg_add_value_from_var");
    }
    if (!edg_script::register_transfer_var(effects, &g_suspended)) {
        throw anvil::Error(ANVIL_ERROR_INTERNAL, "edg-expand-core: failed to register edg_transfer_var");
    }
    if (!edg_script::register_eval_var(effects, &g_suspended)) {
        throw anvil::Error(ANVIL_ERROR_INTERNAL, "edg-expand-core: failed to register edg_eval_var");
    }
    if (!edg_script::register_check_var_expr(triggers, &g_suspended)) {
        throw anvil::Error(ANVIL_ERROR_INTERNAL, "edg-expand-core: failed to register edg_check_var_expr");
    }
    if (!edg_script::register_raze_primitives(effects, triggers, &g_suspended)) {
        throw anvil::Error(ANVIL_ERROR_INTERNAL, "edg-expand-core: failed to register edg_raze_province / edg_can_raze_province");
    }
    if (!edg_script::register_dynamic_sync_primitives(effects, triggers, &g_suspended)) {
        throw anvil::Error(ANVIL_ERROR_INTERNAL, "edg-expand-core: failed to register dynamic modifier/flag primitives");
    }
    if (!edg_script::register_province_query_triggers(triggers, &g_suspended)) {
        throw anvil::Error(ANVIL_ERROR_INTERNAL, "edg-expand-core: failed to register province/subject query triggers");
    }
    if (!edg_script::register_manipulate_units(effects, &g_suspended)) {
        throw anvil::Error(ANVIL_ERROR_INTERNAL, "edg-expand-core: failed to register edg_manipulate_units");
    }

    mod->subscribe(ANVIL_EVENT_SUSPENDED, []() {
        g_suspended.store(true, std::memory_order_release);
    });
    mod->subscribe(ANVIL_EVENT_RESUMED, []() {
        g_suspended.store(false, std::memory_order_release);
    });

    mod->info("edg-expand-core [edg_script_ext]: initialized (7 effects, 5 triggers)");
    return true;
}

}  // namespace edg::script_ext

#include "modules/edg_script_ext/module.hpp"

#include "core/effect_engine.hpp"
#include "core/trigger_engine.hpp"
#include "modules/edg_script_ext/effect_add_value_from_var.hpp"
#include "modules/edg_script_ext/effect_eval_var.hpp"
#include "modules/edg_script_ext/effect_transfer_var.hpp"
#include "modules/edg_script_ext/trigger_check_var_expr.hpp"

#include <atomic>

namespace edg::script_ext {
namespace {

std::atomic<bool> g_suspended{false};

}  // namespace

bool init(edg::core::ModuleContext& ctx) {
    auto mod = ctx.open_module("edg_script_ext");
    if (!mod) return false;

    auto& effects = edg::core::EffectEngine::instance();
    if (!edg_script::register_add_value_from_var(effects, &g_suspended)) {
        throw anvil::Error(ANVIL_ERROR_INTERNAL, "edg-expand-core: failed to register edg_add_value_from_var");
    }
    if (!edg_script::register_transfer_var(effects, &g_suspended)) {
        throw anvil::Error(ANVIL_ERROR_INTERNAL, "edg-expand-core: failed to register edg_transfer_var");
    }
    if (!edg_script::register_eval_var(effects, &g_suspended)) {
        throw anvil::Error(ANVIL_ERROR_INTERNAL, "edg-expand-core: failed to register edg_eval_var");
    }

    auto& triggers = edg::core::TriggerEngine::instance();
    if (!edg_script::register_check_var_expr(triggers, &g_suspended)) {
        throw anvil::Error(ANVIL_ERROR_INTERNAL, "edg-expand-core: failed to register edg_check_var_expr");
    }

    mod->subscribe(ANVIL_EVENT_SUSPENDED, []() {
        g_suspended.store(true, std::memory_order_release);
    });
    mod->subscribe(ANVIL_EVENT_RESUMED, []() {
        g_suspended.store(false, std::memory_order_release);
    });

    mod->info("edg-expand-core [edg_script_ext]: initialized (effects: edg_add_value_from_var, edg_transfer_var, edg_eval_var; trigger: edg_check_var_expr)");
    return true;
}

}  // namespace edg::script_ext

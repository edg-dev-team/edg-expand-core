#include "modules/edg_power_rules/module.hpp"

#include "core/effect_engine.hpp"
#include "modules/edg_power_rules/effect_dip_upkeep_rule.hpp"
#include "modules/edg_power_rules/expenses_hook.hpp"

#include <atomic>

namespace edg::power_rules {
namespace {

std::atomic<bool> g_suspended{false};

}  // namespace

bool init(edg::core::ModuleContext& ctx) {
    auto mod = ctx.open_module("edg_power_rules");
    if (!mod) return false;

    auto& effects = edg::core::EffectEngine::instance();
    if (!edg_power::register_dip_upkeep_rule_effect(effects, &g_suspended)) {
        throw anvil::Error(ANVIL_ERROR_INTERNAL, "edg-expand-core: failed to register edg_set_dip_upkeep_rule");
    }

    edg_power::ExpensesHookManager::instance().install(*mod);

    mod->subscribe(ANVIL_EVENT_SUSPENDED, []() {
        g_suspended.store(true, std::memory_order_release);
        edg_power::ExpensesHookManager::instance().set_suspended(true);
    });
    mod->subscribe(ANVIL_EVENT_RESUMED, []() {
        g_suspended.store(false, std::memory_order_release);
        edg_power::ExpensesHookManager::instance().set_suspended(false);
    });

    mod->info("edg-expand-core [edg_power_rules]: initialized (effect: edg_set_dip_upkeep_rule)");
    return true;
}

}  // namespace edg::power_rules

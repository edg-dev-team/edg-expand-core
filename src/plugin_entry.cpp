// EDG Expand Core (edg-expand-core): unified single-DLL modular plugin entrypoint.
//
// Initializes shared EU4 1.37.5 layout & native CEffect engine once, then boots
// each enabled [[modules]] category in deterministic order. Future EDG native
// features are added as new folders under `src/modules/<category>/` and wired
// into `load()` below.

#include <anvil/anvil.hpp>

#include "core/effect_engine.hpp"
#include "core/game_layout.hpp"
#include "core/localisation.hpp"
#include "core/module.hpp"
#include "core/on_action_engine.hpp"
#include "core/trigger_engine.hpp"

#include "modules/edg_building_actions/module.hpp"
#include "modules/edg_dynamic_flags/module.hpp"
#include "modules/edg_engine_fixes/module.hpp"
#include "modules/edg_macro_actions/module.hpp"
#include "modules/edg_vanilla_fixes/module.hpp"
#include "modules/edg_map_modes/module.hpp"
#include "modules/edg_mod_patcher/module.hpp"
#include "modules/edg_power_rules/module.hpp"
#include "modules/edg_script_ext/module.hpp"
#include "modules/edg_special_units/module.hpp"

#include <string>

namespace {

class EdgExpandCorePlugin final : public anvil::Plugin {
public:
    void load(anvil::Host& host) override {
        edg::core::init_game_layout(host);

        edg::core::ModuleContext ctx{host};
        std::string active;
        auto mark = [&](const char* name, bool enabled) {
            if (!enabled) return;
            if (!active.empty()) active += ", ";
            active += name;
        };

        // 0. Non-gameplay engine stability fixes (must be active before localisation load)
        mark("edg_engine_fixes", edg::engine_fixes::init(ctx));

        // 0b. Vanilla script/database loader bug fixes (must be active before common/ DB load)
        mark("edg_vanilla_fixes", edg::vanilla_fixes::init(ctx));

        // 1. VFS script patcher (hooks init_vfs_and_mods before script parsing)
        mark("edg_mod_patcher", edg::mod_patcher::init(ctx));

        // 2. Gameplay modules that may register custom effects/triggers/on_actions
        mark("edg_special_units", edg::special_units::init(ctx));
        mark("edg_script_ext", edg::script_ext::init(ctx));
        mark("edg_power_rules", edg::power_rules::init(ctx));
        mark("edg_building_actions", edg::building_actions::init(ctx));

        // 3. Install the single shared CEffect, CTrigger & COnAction dispatchers after all modules register
        auto& effects = edg::core::EffectEngine::instance();
        if (effects.registered_count() > 0) {
            if (!effects.install(host)) {
                throw anvil::Error(ANVIL_ERROR_UNSUPPORTED,
                                   "edg-expand-core: failed to install shared EffectEngine");
            }
            host.subscribe(ANVIL_EVENT_SUSPENDED, []() {
                edg::core::EffectEngine::instance().set_suspended(true);
            });
            host.subscribe(ANVIL_EVENT_RESUMED, []() {
                edg::core::EffectEngine::instance().set_suspended(false);
            });
        }

        auto& triggers = edg::core::TriggerEngine::instance();
        if (triggers.registered_count() > 0) {
            if (!triggers.install(host)) {
                throw anvil::Error(ANVIL_ERROR_UNSUPPORTED,
                                   "edg-expand-core: failed to install shared TriggerEngine");
            }
            host.subscribe(ANVIL_EVENT_SUSPENDED, []() {
                edg::core::TriggerEngine::instance().set_suspended(true);
            });
            host.subscribe(ANVIL_EVENT_RESUMED, []() {
                edg::core::TriggerEngine::instance().set_suspended(false);
            });
        }

        auto& on_actions = edg::core::OnActionEngine::instance();
        if (on_actions.registered_count() > 0) {
            if (!on_actions.install(host)) {
                throw anvil::Error(ANVIL_ERROR_UNSUPPORTED,
                                   "edg-expand-core: failed to install shared OnActionEngine");
            }
            host.subscribe(ANVIL_EVENT_SUSPENDED, []() {
                edg::core::OnActionEngine::instance().set_suspended(true);
            });
            host.subscribe(ANVIL_EVENT_RESUMED, []() {
                edg::core::OnActionEngine::instance().set_suspended(false);
            });
        }

        // 4. Read-only UI / map modes & dynamic flags, plus interactive macro editor
        mark("edg_map_modes", edg::map_modes::init(ctx));
        mark("edg_dynamic_flags", edg::dynamic_flags::init(ctx));
        mark("edg_macro_actions", edg::macro_actions::init(ctx));

        // Preload external UI i18n catalog once all plugins (including anvil-overlay) are loaded
        host.subscribe(ANVIL_EVENT_PLUGINS_LOADED, []() {
            edg::core::plugin_ui_i18n().reload(nullptr, true);
        });

        host.info("edg-expand-core v1.0.0 loaded on Anvil {} (active modules: [{}], custom effects: {}, custom triggers: {}, custom on_actions: {})",
                  host.anvil_version(),
                  active.empty() ? "none" : active,
                  effects.registered_count(),
                  triggers.registered_count(),
                  on_actions.registered_count());
    }
};

}  // namespace

ANVIL_PLUGIN(EdgExpandCorePlugin)

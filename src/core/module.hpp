#pragma once

// Unified module contract for EDG Expand Core (edg-expand-core).
//
// Each feature category lives in `src/modules/<module_id>/` inside its own C++
// namespace (`edg::<module_id>`) and exposes a single `init(ModuleContext&)`
// entrypoint declared in `src/modules/<module_id>/module.hpp`.
//
// When a module is declared in `plugin.toml` under `[[modules]]`, it obtains
// its own Anvil module handle via `ctx.open_module("<id>")`. If the player
// disabled that module in Anvil Manager / anvil.toml, `open_module` returns
// std::nullopt and the module installs zero hooks or callbacks.

#include <anvil/anvil.hpp>

#include <optional>

namespace edg::core {

struct ModuleContext {
    anvil::Host& plugin_host;

    // Returns the Anvil Host scoped to `module_id` (owning its hooks,
    // subscriptions, and suspension policy), or std::nullopt if disabled.
    std::optional<anvil::Host> open_module(const char* module_id) const {
        return plugin_host.module(module_id);
    }
};

}  // namespace edg::core

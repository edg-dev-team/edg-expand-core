#pragma once

// Regiment modifiers, scoped flag reader/gate, army/reorg band hooks,
// custom DDS sprite swap, regiment tooltip, and "affects only" line hooks
// for edg_special_units.

#include "modules/edg_special_units/state.hpp"

#include <cstdint>

namespace edg::special_units::detail {

// Regiment modifiers, scoped flag reader, gate
void* detour_regiment_modifiers(const void* regiment, void* out) noexcept;
void detour_read_scoped(void* modifier, void* reader, std::int32_t member) noexcept;
bool detour_gate(void* definition_address) noexcept;

// Unit panel & reorganize window bands + custom DDS sprite swap
void on_panel_band(anvil::Cpu& cpu) noexcept;
void on_reorg_band(anvil::Cpu& cpu) noexcept;
void on_army_band_show(anvil::Cpu& cpu) noexcept;
void on_reorg_band_show(anvil::Cpu& cpu) noexcept;

// Regiment tooltip & "affects only" modifier tooltip line
bool append_effects_to_string(void* out_str, const GameString* effects) noexcept;
void* detour_tooltip_title(const void* regiment, void* out) noexcept;
void on_affects_only(anvil::Cpu& cpu) noexcept;

}  // namespace edg::special_units::detail

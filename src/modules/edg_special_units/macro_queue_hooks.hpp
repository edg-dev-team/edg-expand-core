#pragma once

// Stage 3: Custom multi-resource/variable recruit costs, Macro Builder dynamic
// recruitment rows & map eligibility, CBuildUnitCommand lifecycle, payment
// hooks, and training queue persistence/delivery hooks for edg_special_units.

#include "modules/edg_special_units/state.hpp"

#include <cstdint>

namespace edg::special_units::detail {

void* detour_category_title(void* out, std::int32_t category) noexcept;
bool detour_macro_rebuild_rows(void* list) noexcept;
void detour_macro_row_update(void* content) noexcept;
bool detour_macro_row_tooltip(void* kind, void* context, void* tooltip) noexcept;
bool detour_macro_recruit_in_province(const void* definition, const void* province) noexcept;
bool detour_submit_macro_command(void* receiver, void** cmd_slot) noexcept;

bool detour_macro_prov_colour(const void* c, const void* p, const void* m, std::int32_t cat, std::uint8_t a5,
                              std::uint8_t a6, const void* a7, std::uint8_t a8, std::uint8_t a9, std::uint8_t a10) noexcept;
bool detour_macro_subj_colour(const void* c, const void* p, const void* m, std::int32_t cat, std::uint8_t a5,
                              std::uint8_t a6, const void* a7, std::uint8_t a8, std::uint8_t a9, std::uint8_t a10) noexcept;
bool detour_macro_prov_cursor(const void* c, const void* p, const void* m, std::int32_t cat, std::uint8_t a5,
                              std::uint8_t a6, const void* a7, std::uint8_t a8, std::uint8_t a9, std::uint8_t a10) noexcept;
bool detour_macro_prov_button(const void* c, const void* p, const void* m, std::int32_t cat, std::uint8_t a5,
                              std::uint8_t a6, const void* a7, std::uint8_t a8, std::uint8_t a9, std::uint8_t a10) noexcept;

void* detour_build_command_copy(const void* command, void* label) noexcept;
void* detour_build_command_destroy(void* command, std::uint32_t flags) noexcept;
void detour_build_command_write(const void* command, void* writer) noexcept;
void detour_build_command_read(void* command, void* reader, std::int32_t member) noexcept;
bool detour_build_command_validate(const void* command) noexcept;
void detour_build_command_execute(void* command) noexcept;

void on_military_created_by_command(anvil::Cpu& cpu) noexcept;
void detour_native_military_payment(void* country, std::int32_t category) noexcept;
void on_recruit_quote_cash_dispatch(anvil::Cpu& cpu) noexcept;
void on_military_construction_finished(anvil::Cpu& cpu) noexcept;
void on_military_queue_title_category(anvil::Cpu& cpu) noexcept;

void detour_mc_write(const void* construction, void* writer) noexcept;
void detour_mc_read(void* construction, void* reader, std::int32_t member) noexcept;

}  // namespace edg::special_units::detail

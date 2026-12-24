#pragma once

// Definition file parser & multi-mod discovery for edg_special_units.

#include "modules/edg_special_units/types.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace edg::special_units::detail {

bool parse_definitions_text(const std::string& text, const std::string& source, std::vector<UnitDefinition>& units);
bool read_game_file(const char* path, std::string& out);
bool read_disk_file(const std::filesystem::path& path, std::string& out);
void load_definitions() noexcept;
void ensure_definitions() noexcept;

}  // namespace edg::special_units::detail

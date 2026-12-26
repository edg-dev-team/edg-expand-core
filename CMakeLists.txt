cmake_minimum_required(VERSION 3.25)
# EDG Expand Core (edg-expand-core): unified modular Anvil plugin for
# Europa Universalis IV (Steam 1.37.5, Anvil API 2).
#
# Offline, point CMake at the extracted SDK archive with:
#   -DFETCHCONTENT_SOURCE_DIR_ANVIL_SDK=<extracted anvil-sdk-windows-x64>
project(edg_expand_core LANGUAGES CXX)

if(MSVC)
    add_compile_options(/MP /utf-8)
endif()

include(FetchContent)

FetchContent_Declare(anvil_sdk
    URL https://github.com/happy-dwarf-team/anvil/releases/download/v1.28.0/anvil-sdk-windows-x64.zip
    URL_HASH SHA256=5993e5b2f532808d6fa1cc520cf10bcfd8474395e77652a948027b065f11763a)
FetchContent_MakeAvailable(anvil_sdk)

# Reads plugin.toml, runs `anvil gen` on symbols.toml and settings.toml, builds
# edg_expand_core.dll and lays out build/plugin/edg-expand-core/.
# Adds edg_expand_core-check and (with -DEU4_DIR=...) edg_expand_core-deploy.
anvil_add_plugin(${PROJECT_NAME}
    SOURCES
        src/plugin_entry.cpp
        src/core/game_layout.cpp
        src/core/effect_engine.cpp
        src/core/trigger_engine.cpp
        src/core/on_action_engine.cpp
        src/modules/edg_mod_patcher/edg_mod_patcher.cpp
        src/modules/edg_special_units/edg_special_units.cpp
        src/modules/edg_special_units/definitions.cpp
        src/modules/edg_special_units/runtime_store.cpp
        src/modules/edg_special_units/script_hooks.cpp
        src/modules/edg_special_units/ui_combat_hooks.cpp
        src/modules/edg_special_units/macro_queue_hooks.cpp
        src/modules/edg_script_ext/edg_script_ext.cpp
        src/modules/edg_power_rules/edg_power_rules.cpp
        src/modules/edg_map_modes/edg_map_modes.cpp
        src/modules/edg_engine_fixes/edg_engine_fixes.cpp
        src/modules/edg_vanilla_fixes/edg_vanilla_fixes.cpp
        src/modules/edg_building_actions/edg_building_actions.cpp
        src/modules/edg_dynamic_flags/edg_dynamic_flags.cpp
)

target_include_directories(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

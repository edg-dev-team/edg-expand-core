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

# Static Dear ImGui (MIT v1.93.1) vendored offline for edg_macro_actions D3D9 overlay window
add_library(edg_macro_imgui STATIC
    third_party/imgui/imgui.cpp
    third_party/imgui/imgui_draw.cpp
    third_party/imgui/imgui_tables.cpp
    third_party/imgui/imgui_widgets.cpp
    third_party/imgui/misc/cpp/imgui_stdlib.cpp
    third_party/imgui/backends/imgui_impl_dx9.cpp
    third_party/imgui/backends/imgui_impl_win32.cpp
)
target_include_directories(edg_macro_imgui PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui"
)
target_compile_definitions(edg_macro_imgui PUBLIC
    IMGUI_DISABLE_OBSOLETE_FUNCTIONS
    IMGUI_DISABLE_WIN32_DEFAULT_CLIPBOARD_FUNCTIONS
    IMGUI_DISABLE_WIN32_DEFAULT_IME_FUNCTIONS
    IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS
)
if(MSVC)
    set_property(TARGET edg_macro_imgui PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(edg_macro_imgui PRIVATE /W3)
endif()

# Build-time UI i18n generator: validates i18n/en.toml <-> i18n/zh-Hans.toml key &
# placeholder parity and generates strongly-typed keys + baked-in C++ fallbacks.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(EDG_UI_I18N_GEN_HEADER "${CMAKE_CURRENT_BINARY_DIR}/anvil-gen/${PROJECT_NAME}/ui_i18n.gen.hpp")
add_custom_command(
    OUTPUT "${EDG_UI_I18N_GEN_HEADER}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_i18n_header.py"
            --i18n-dir "${CMAKE_CURRENT_SOURCE_DIR}/i18n"
            --out "${EDG_UI_I18N_GEN_HEADER}"
    DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_i18n_header.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/i18n/en.toml"
        "${CMAKE_CURRENT_SOURCE_DIR}/i18n/zh-Hans.toml"
    COMMENT "Generating and validating ui_i18n.gen.hpp from i18n/*.toml"
    VERBATIM
)

# Reads plugin.toml, runs `anvil gen` on symbols.toml and settings.toml, builds
# edg_expand_core.dll and lays out build/plugin/edg-expand-core/.
# Adds edg_expand_core-check and (with -DEU4_DIR=...) edg_expand_core-deploy.
anvil_add_plugin(${PROJECT_NAME}
    SOURCES
        "${EDG_UI_I18N_GEN_HEADER}"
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
        src/modules/edg_macro_actions/imgui_backend.cpp
        src/modules/edg_macro_actions/macro_ui.cpp
        src/modules/edg_macro_actions/edg_macro_actions.cpp
)

target_include_directories(${PROJECT_NAME} PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_BINARY_DIR}/anvil-gen/${PROJECT_NAME}"
)
target_link_libraries(${PROJECT_NAME} PRIVATE edg_macro_imgui)

# Stage external i18n/*.toml alongside the built DLL so players/translators can edit or hot-reload them.
add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/plugin/edg-expand-core/i18n"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/i18n"
            "${CMAKE_CURRENT_BINARY_DIR}/plugin/edg-expand-core/i18n"
    COMMENT "Copying plugin i18n/*.toml into build/plugin/edg-expand-core/i18n"
)

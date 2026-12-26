cmake_minimum_required(VERSION 3.25)
# EDG Expand Core (edg-expand-core): unified modular Anvil plugin for
# Europa Universalis IV (Steam 1.37.5, Anvil API 2).
#
# Offline Anvil SDK (1.29-era extensions required; see README.md):
#   -DANVIL_SDK_DIR=<extracted anvil-sdk-windows-x64>
# or:
#   -DFETCHCONTENT_SOURCE_DIR_ANVIL_SDK=<extracted anvil-sdk-windows-x64>
project(edg_expand_core LANGUAGES CXX)

if(MSVC)
    add_compile_options(/MP /utf-8)
endif()

include(FetchContent)

# Allow passing -DANVIL_SDK_DIR=<path> or setting ANVIL_SDK_DIR in the environment
# as ergonomic aliases for CMake's FETCHCONTENT_SOURCE_DIR_ANVIL_SDK override.
set(ANVIL_SDK_DIR "" CACHE PATH "Path to offline Anvil SDK directory (1.29+ extensions required)")
if(NOT FETCHCONTENT_SOURCE_DIR_ANVIL_SDK)
    if(ANVIL_SDK_DIR)
        set(FETCHCONTENT_SOURCE_DIR_ANVIL_SDK "${ANVIL_SDK_DIR}" CACHE PATH "" FORCE)
    elseif(DEFINED ENV{ANVIL_SDK_DIR} AND NOT "$ENV{ANVIL_SDK_DIR}" STREQUAL "")
        set(FETCHCONTENT_SOURCE_DIR_ANVIL_SDK "$ENV{ANVIL_SDK_DIR}" CACHE PATH "" FORCE)
    endif()
endif()

FetchContent_Declare(anvil_sdk
    URL https://github.com/happy-dwarf-team/anvil/releases/download/v1.28.0/anvil-sdk-windows-x64.zip
    URL_HASH SHA256=5993e5b2f532808d6fa1cc520cf10bcfd8474395e77652a948027b065f11763a)
FetchContent_MakeAvailable(anvil_sdk)

# Fail early with a clear diagnostic if the resolved Anvil SDK predates the
# 1.29-era API extensions required by edg-expand-core (e.g. stock v1.28.0).
get_property(_edg_anvil_inc GLOBAL PROPERTY ANVIL_SDK_INCLUDE_DIR)
set(_edg_missing_sdk_features "")
if(NOT EXISTS "${_edg_anvil_inc}/anvil/anvil_script.h")
    list(APPEND _edg_missing_sdk_features "anvil/anvil_script.h")
else()
    file(READ "${_edg_anvil_inc}/anvil/anvil_script.h" _edg_anvil_script_h)
    if(NOT _edg_anvil_script_h MATCHES "ANVIL_SCRIPT_TRIGGERS")
        list(APPEND _edg_missing_sdk_features "ANVIL_SCRIPT_TRIGGERS (anvil_script.h)")
    endif()
endif()
if(NOT EXISTS "${_edg_anvil_inc}/anvil/anvil.hpp")
    list(APPEND _edg_missing_sdk_features "anvil/anvil.hpp")
else()
    file(READ "${_edg_anvil_inc}/anvil/anvil.hpp" _edg_anvil_hpp)
    if(NOT _edg_anvil_hpp MATCHES "unsubscribe")
        list(APPEND _edg_missing_sdk_features "AnvilHost::unsubscribe (anvil.hpp)")
    endif()
endif()
if(_edg_missing_sdk_features)
    string(JOIN ", " _edg_missing_joined ${_edg_missing_sdk_features})
    message(FATAL_ERROR
        "edg-expand-core requires an Anvil SDK with 1.29-era API extensions, "
        "but the resolved SDK at '${_edg_anvil_inc}' is missing: ${_edg_missing_joined}.\n"
        "Pass an offline Anvil SDK built from https://github.com/happy-dwarf-team/anvil via:\n"
        "  -DANVIL_SDK_DIR=<path/to/anvil-sdk>\n"
        "or:\n"
        "  -DFETCHCONTENT_SOURCE_DIR_ANVIL_SDK=<path/to/anvil-sdk>")
endif()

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
# Adds edg_expand_core-check, edg_expand_core-load-test, and (with -DEU4_DIR=...) edg_expand_core-deploy.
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

# Stage external i18n/*.toml plus MIT license/notice files alongside the built DLL.
# Using a dependency-tracked stamp (rather than POST_BUILD) ensures edits to i18n
# or license files refresh build/plugin/edg-expand-core/ even without relinking.
file(GLOB EDG_I18N_FILES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/i18n/*.toml")
set(EDG_PLUGIN_OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/plugin/edg-expand-core")
set(EDG_EXTRA_ASSETS_STAMP "${CMAKE_CURRENT_BINARY_DIR}/anvil-gen/${PROJECT_NAME}/extra-assets.stamp")
add_custom_command(
    OUTPUT "${EDG_EXTRA_ASSETS_STAMP}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${EDG_PLUGIN_OUT_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${EDG_PLUGIN_OUT_DIR}/i18n"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${EDG_PLUGIN_OUT_DIR}/i18n"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${EDG_I18N_FILES} "${EDG_PLUGIN_OUT_DIR}/i18n"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
            "${CMAKE_CURRENT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md"
            "${EDG_PLUGIN_OUT_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E touch "${EDG_EXTRA_ASSETS_STAMP}"
    DEPENDS
        ${EDG_I18N_FILES}
        "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
        "${CMAKE_CURRENT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md"
    COMMENT "Staging i18n/*.toml, LICENSE, and THIRD_PARTY_NOTICES.md into ${EDG_PLUGIN_OUT_DIR}"
    VERBATIM
)
target_sources(${PROJECT_NAME} PRIVATE "${EDG_EXTRA_ASSETS_STAMP}")

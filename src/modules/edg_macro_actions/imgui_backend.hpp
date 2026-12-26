#pragma once

#include <anvil/anvil.hpp>

#include <cstdint>
#include <string_view>

namespace edg::macro_actions::detail {

struct UiIconTexture {
    std::uint64_t tex_id = 0;
    int width = 0;
    int height = 0;
    int num_frames = 1;
    bool ready = false;
};

// Installs chained Direct3D 9 hooks (Direct3DCreate9/Ex -> CreateDevice/Ex ->
// EndScene/Reset/ResetEx) and DXVK-safe WndProc subclassing for the independent
// Dear ImGui macro editor window.
bool install_imgui_backend(anvil::Host& host);

// Implemented in imgui_backend.cpp; invoked ONLY on the D3D9 render thread inside
// draw_macro_ui() (under g_ui_mutex) to obtain or lazily upload an EU4 inline icon texture.
UiIconTexture resolve_ui_icon_texture(std::string_view icon_name);

// Implemented in macro_ui.cpp; invoked on the D3D9 render thread inside ImGui::NewFrame()..Render().
void draw_macro_ui();

}  // namespace edg::macro_actions::detail

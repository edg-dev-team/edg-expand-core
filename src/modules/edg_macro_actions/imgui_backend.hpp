#pragma once

#include <anvil/anvil.hpp>

namespace edg::macro_actions::detail {

// Installs chained Direct3D 9 hooks (Direct3DCreate9/Ex -> CreateDevice/Ex ->
// EndScene/Reset/ResetEx) and DXVK-safe WndProc subclassing for the independent
// Dear ImGui macro editor window.
bool install_imgui_backend(anvil::Host& host);

// Implemented in macro_ui.cpp; invoked on the D3D9 render thread inside ImGui::NewFrame()..Render().
void draw_macro_ui();

}  // namespace edg::macro_actions::detail

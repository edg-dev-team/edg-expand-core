#include "modules/edg_macro_actions/imgui_backend.hpp"
#include "modules/edg_macro_actions/shared_state.hpp"
#include "core/text_utils.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d9.h>

#include <imgui.h>
#include <backends/imgui_impl_dx9.h>
#include <backends/imgui_impl_win32.h>

#include <algorithm>
#include <atomic>
#include <climits>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace edg::macro_actions::detail {
namespace {

constexpr std::size_t kCreateDevice = 16;    // IDirect3D9
constexpr std::size_t kCreateDeviceEx = 20;  // IDirect3D9Ex
constexpr std::size_t kReset = 16;           // IDirect3DDevice9
constexpr std::size_t kEndScene = 42;        // IDirect3DDevice9
constexpr std::size_t kResetEx = 132;        // IDirect3DDevice9Ex

using Create9Fn = IDirect3D9* WINAPI(UINT);
using Create9ExFn = HRESULT WINAPI(UINT, IDirect3D9Ex**);
using CreateDeviceFn = HRESULT STDMETHODCALLTYPE(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*,
                                                 IDirect3DDevice9**);
using CreateDeviceExFn = HRESULT STDMETHODCALLTYPE(IDirect3D9Ex*, UINT, D3DDEVTYPE, HWND, DWORD,
                                                   D3DPRESENT_PARAMETERS*, D3DDISPLAYMODEEX*, IDirect3DDevice9Ex**);
using EndSceneFn = HRESULT STDMETHODCALLTYPE(IDirect3DDevice9*);
using ResetFn = HRESULT STDMETHODCALLTYPE(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using ResetExFn = HRESULT STDMETHODCALLTYPE(IDirect3DDevice9Ex*, D3DPRESENT_PARAMETERS*, D3DDISPLAYMODEEX*);

template <class Sig>
struct MethodHook {
    anvil::FunctionHook<Sig> hook;
    void* at = nullptr;
};

anvil::FunctionHook<Create9Fn> g_create9;
anvil::FunctionHook<Create9ExFn> g_create9ex;
MethodHook<CreateDeviceFn> g_create_device;
MethodHook<CreateDeviceExFn> g_create_device_ex;
MethodHook<EndSceneFn> g_end_scene;
MethodHook<ResetFn> g_reset;
MethodHook<ResetExFn> g_reset_ex;

std::optional<anvil::Host> g_mod_host;
std::recursive_mutex g_hook_mutex;
std::recursive_mutex g_ui_mutex;
thread_local bool g_in_wndproc_imgui = false;

// Subclassed game windows (DXVK-safe: installed BEFORE CreateDevice!)
struct SubclassedWindow {
    HWND hwnd = nullptr;
    WNDPROC original = nullptr;
};
SubclassedWindow g_windows[4]{};
std::atomic<int> g_window_count{0};

// ImGui state owned exclusively by our module (never touches anvil-overlay's context)
ImGuiContext* g_imgui_ctx = nullptr;
IDirect3DDevice9* g_dx9_device = nullptr;
HWND g_win32_hwnd = nullptr;
float g_loaded_scale = 0.0f;
bool g_was_drawing = false;

// Render-thread D3D9 cache of lazily uploaded EU4 inline tooltip icon textures.
// Pixel copies stay in RAM (~a few KB per icon) so Device::Reset/ResetEx can
// cleanly Release() D3DPOOL_DEFAULT dynamic textures and recreate them seamlessly.
struct CachedIconTex {
    edg::core::ImageRgba pixels;
    int num_frames = 1;
    IDirect3DTexture9* tex = nullptr;
    bool has_asset = false;
    bool missing = false;
    bool requested = false;
};
std::unordered_map<std::string, CachedIconTex> g_icon_cache;

void invalidate_icon_textures_locked() noexcept {
    for (auto& [key, entry] : g_icon_cache) {
        if (entry.tex != nullptr) {
            entry.tex->Release();
            entry.tex = nullptr;
        }
    }
}

IDirect3DTexture9* upload_rgba_to_dx9_locked(IDirect3DDevice9* device, const edg::core::ImageRgba& img) noexcept {
    if (device == nullptr || !img.valid()) return nullptr;
    IDirect3DTexture9* dx_tex = nullptr;
    // Matches ImGui_ImplDX9_UpdateTexture: D3DUSAGE_DYNAMIC + D3DPOOL_DEFAULT + D3DFMT_A8R8G8B8
    // works uniformly across D3D9, D3D9Ex, and DXVK.
    const HRESULT hr = device->CreateTexture(static_cast<UINT>(img.width), static_cast<UINT>(img.height), 1,
                                             D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &dx_tex, nullptr);
    if (FAILED(hr) || dx_tex == nullptr) return nullptr;

    D3DLOCKED_RECT lr{};
    if (SUCCEEDED(dx_tex->LockRect(0, &lr, nullptr, 0)) && lr.pBits != nullptr) {
        auto* dst_base = static_cast<std::uint8_t*>(lr.pBits);
        for (int y = 0; y < img.height; ++y) {
            const std::uint8_t* src_row =
                img.pixels.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(img.width) * 4u;
            std::uint8_t* dst_row = dst_base + static_cast<std::size_t>(y) * static_cast<std::size_t>(lr.Pitch);
            for (int x = 0; x < img.width; ++x) {
                dst_row[x * 4 + 0] = src_row[x * 4 + 2];  // B
                dst_row[x * 4 + 1] = src_row[x * 4 + 1];  // G
                dst_row[x * 4 + 2] = src_row[x * 4 + 0];  // R
                dst_row[x * 4 + 3] = src_row[x * 4 + 3];  // A
            }
        }
        dx_tex->UnlockRect(0);
        return dx_tex;
    }

    dx_tex->Release();
    return nullptr;
}

// EndScene may run on offscreen render targets (post-processing, map buffers, etc.)
// before the final backbuffer pass; draw ImGui strictly on the back buffer only.
bool targets_back_buffer(IDirect3DDevice9* device) noexcept {
    IDirect3DSurface9* target = nullptr;
    IDirect3DSurface9* back = nullptr;
    bool same = false;
    if (SUCCEEDED(device->GetRenderTarget(0, &target)) &&
        SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back))) {
        same = (target == back);
    }
    if (target != nullptr) target->Release();
    if (back != nullptr) back->Release();
    return same;
}

struct MappedFont {
    const wchar_t* file = nullptr;
    void* view = nullptr;
    int size = 0;
    bool opened = false;
};
MappedFont g_cjk_fonts[] = {{L"msyh.ttc"}, {L"msjh.ttc"}, {L"simhei.ttf"}, {L"YuGothR.ttc"}};

void map_windows_font(MappedFont& font) {
    if (font.opened) return;
    font.opened = true;
    wchar_t win_dir[MAX_PATH]{};
    if (GetWindowsDirectoryW(win_dir, MAX_PATH) == 0) return;
    const std::wstring path = std::wstring(win_dir) + L"\\Fonts\\" + font.file;
    const HANDLE fh = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (fh == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER sz{};
    if (GetFileSizeEx(fh, &sz) && sz.QuadPart > 0 && sz.QuadPart < INT_MAX) {
        if (const HANDLE mapping = CreateFileMappingW(fh, nullptr, PAGE_READONLY, 0, 0, nullptr)) {
            font.view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
            if (font.view != nullptr) font.size = static_cast<int>(sz.QuadPart);
            CloseHandle(mapping);
        }
    }
    CloseHandle(fh);
}

void apply_eu4_parchment_theme(float scale) {
    ImGuiStyle& st = ImGui::GetStyle();
    st = ImGuiStyle{};
    ImGui::StyleColorsDark(&st);

    st.WindowRounding = 5.0f;
    st.FrameRounding = 3.0f;
    st.ChildRounding = 3.0f;
    st.PopupRounding = 4.0f;
    st.ScrollbarRounding = 4.0f;
    st.TabRounding = 4.0f;
    st.GrabRounding = 3.0f;
    st.WindowBorderSize = 1.5f;
    st.FrameBorderSize = 1.0f;
    st.TabBorderSize = 1.0f;
    st.WindowPadding = ImVec2(10.0f, 8.0f);
    st.FramePadding = ImVec2(6.0f, 3.5f);
    st.ItemSpacing = ImVec2(6.0f, 5.0f);
    st.CellPadding = ImVec2(5.0f, 3.0f);

    ImVec4* c = st.Colors;
    c[ImGuiCol_Text]                 = ImVec4(0.93f, 0.89f, 0.80f, 1.00f);
    c[ImGuiCol_TextDisabled]         = ImVec4(0.55f, 0.51f, 0.44f, 1.00f);
    c[ImGuiCol_WindowBg]             = ImVec4(0.11f, 0.09f, 0.07f, 0.95f);
    c[ImGuiCol_ChildBg]              = ImVec4(0.13f, 0.11f, 0.08f, 0.85f);
    c[ImGuiCol_PopupBg]              = ImVec4(0.10f, 0.08f, 0.06f, 0.97f);
    c[ImGuiCol_Border]               = ImVec4(0.62f, 0.50f, 0.29f, 0.78f);
    c[ImGuiCol_BorderShadow]         = ImVec4(0.00f, 0.00f, 0.00f, 0.40f);
    c[ImGuiCol_FrameBg]              = ImVec4(0.18f, 0.15f, 0.11f, 1.00f);
    c[ImGuiCol_FrameBgHovered]       = ImVec4(0.27f, 0.22f, 0.16f, 1.00f);
    c[ImGuiCol_FrameBgActive]        = ImVec4(0.35f, 0.28f, 0.19f, 1.00f);
    c[ImGuiCol_TitleBg]              = ImVec4(0.16f, 0.12f, 0.08f, 1.00f);
    c[ImGuiCol_TitleBgActive]        = ImVec4(0.24f, 0.18f, 0.11f, 1.00f);
    c[ImGuiCol_TitleBgCollapsed]     = ImVec4(0.13f, 0.10f, 0.07f, 0.85f);
    c[ImGuiCol_ScrollbarBg]          = ImVec4(0.08f, 0.07f, 0.05f, 0.80f);
    c[ImGuiCol_ScrollbarGrab]        = ImVec4(0.47f, 0.38f, 0.22f, 0.85f);
    c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.62f, 0.50f, 0.29f, 0.95f);
    c[ImGuiCol_ScrollbarGrabActive]  = ImVec4(0.76f, 0.62f, 0.36f, 1.00f);
    c[ImGuiCol_CheckMark]            = ImVec4(0.92f, 0.76f, 0.36f, 1.00f);
    c[ImGuiCol_SliderGrab]           = ImVec4(0.72f, 0.58f, 0.32f, 1.00f);
    c[ImGuiCol_SliderGrabActive]     = ImVec4(0.88f, 0.72f, 0.40f, 1.00f);
    c[ImGuiCol_Button]               = ImVec4(0.25f, 0.20f, 0.14f, 1.00f);
    c[ImGuiCol_ButtonHovered]        = ImVec4(0.38f, 0.30f, 0.20f, 1.00f);
    c[ImGuiCol_ButtonActive]         = ImVec4(0.50f, 0.39f, 0.24f, 1.00f);
    c[ImGuiCol_Header]               = ImVec4(0.30f, 0.24f, 0.15f, 0.85f);
    c[ImGuiCol_HeaderHovered]        = ImVec4(0.42f, 0.33f, 0.20f, 0.95f);
    c[ImGuiCol_HeaderActive]         = ImVec4(0.52f, 0.41f, 0.24f, 1.00f);
    c[ImGuiCol_Separator]            = ImVec4(0.56f, 0.45f, 0.26f, 0.55f);
    c[ImGuiCol_Tab]                  = ImVec4(0.18f, 0.14f, 0.10f, 1.00f);
    c[ImGuiCol_TabHovered]           = ImVec4(0.42f, 0.33f, 0.20f, 1.00f);
    c[ImGuiCol_TabSelected]          = ImVec4(0.34f, 0.26f, 0.15f, 1.00f);
    c[ImGuiCol_TableHeaderBg]        = ImVec4(0.20f, 0.16f, 0.11f, 1.00f);
    c[ImGuiCol_TableBorderStrong]    = ImVec4(0.54f, 0.43f, 0.25f, 0.75f);
    c[ImGuiCol_TableBorderLight]     = ImVec4(0.36f, 0.29f, 0.18f, 0.40f);
    c[ImGuiCol_TableRowBg]           = ImVec4(0.11f, 0.09f, 0.07f, 0.45f);
    c[ImGuiCol_TableRowBgAlt]        = ImVec4(0.16f, 0.13f, 0.10f, 0.55f);
    c[ImGuiCol_PlotHistogram]        = ImVec4(0.80f, 0.64f, 0.28f, 1.00f);

    st.ScaleAllSizes(scale);
}

void load_fonts(float scale) {
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();

    const float base_size = std::clamp(16.0f * scale, 12.0f, 36.0f);
    wchar_t win_dir[MAX_PATH]{};
    const bool has_win = GetWindowsDirectoryW(win_dir, MAX_PATH) != 0;
    const std::filesystem::path fonts_dir = has_win ? (std::filesystem::path(win_dir) / L"Fonts") : std::filesystem::path{};

    ImFont* main_font = nullptr;
    if (has_win) {
        for (const wchar_t* latin : {L"segoeui.ttf", L"tahoma.ttf", L"arial.ttf"}) {
            const auto fp = fonts_dir / latin;
            std::error_code ec;
            if (std::filesystem::is_regular_file(fp, ec)) {
                ImFontConfig cfg;
                cfg.OversampleH = 2;
                const auto u8 = fp.u8string();
                main_font = io.Fonts->AddFontFromFileTTF(reinterpret_cast<const char*>(u8.c_str()), base_size, &cfg);
                if (main_font != nullptr) break;
            }
        }
    }
    if (main_font == nullptr) {
        ImFontConfig cfg;
        cfg.SizePixels = base_size;
        main_font = io.Fonts->AddFontDefault(&cfg);
    }

    // Merge Windows CJK font via read-only memory mapping (ImGui 1.93 dynamic glyph rasterization).
    for (auto& cf : g_cjk_fonts) {
        map_windows_font(cf);
        if (cf.view != nullptr && cf.size > 0) {
            ImFontConfig merge;
            merge.MergeMode = true;
            merge.DstFont = main_font;
            merge.FontDataOwnedByAtlas = false;
            merge.OversampleH = 1;
            merge.PixelSnapH = true;
            merge.GlyphOffset.y = 1.0f * scale;
            io.Fonts->AddFontFromMemoryTTF(cf.view, cf.size, base_size * 1.08f, &merge);
            break;
        }
    }
    g_loaded_scale = scale;
}

void* vtable_slot(void* obj, std::size_t idx) {
    return (*static_cast<void***>(obj))[idx];
}

template <class Sig, class Detour>
bool hook_method_once(MethodHook<Sig>& m, void* address, Detour detour, const char* label) {
    if (m.hook.active()) return m.at == address;
    try {
        anvil::Host h = g_mod_host ? *g_mod_host : anvil::Host{};
        h.hook_at(m.hook, address, detour);
        m.at = address;
        return true;
    } catch (const std::exception& e) {
        anvil::Host{}.warn("edg_macro_actions: failed to hook {}: {}", label, e.what());
        return false;
    }
}

WNDPROC original_wndproc_of(HWND hwnd) noexcept {
    const int n = g_window_count.load(std::memory_order_acquire);
    for (int i = 0; i < n; ++i) {
        if (g_windows[i].hwnd == hwnd) return g_windows[i].original;
    }
    return nullptr;
}

bool overlay_has_priority() noexcept {
    const AnvilInputService* inp = shared().overlay_input;
    if (inp == nullptr || !ANVIL_INPUT_HAS(inp, state) || inp->state == nullptr) return false;
    const std::uint32_t st = inp->state();
    return (st & (ANVIL_INPUT_OVERLAY_PANEL | ANVIL_INPUT_OVERLAY_MOUSE | ANVIL_INPUT_OVERLAY_KEYBOARD)) != 0;
}

bool is_mouse_down_msg(UINT m) noexcept {
    return m == WM_LBUTTONDOWN || m == WM_LBUTTONDBLCLK || m == WM_RBUTTONDOWN || m == WM_RBUTTONDBLCLK ||
           m == WM_MBUTTONDOWN || m == WM_MBUTTONDBLCLK || m == WM_XBUTTONDOWN || m == WM_XBUTTONDBLCLK;
}

bool is_mouse_up_msg(UINT m) noexcept {
    return m == WM_LBUTTONUP || m == WM_RBUTTONUP || m == WM_MBUTTONUP || m == WM_XBUTTONUP;
}

bool is_key_down_msg(UINT m) noexcept {
    return m == WM_KEYDOWN || m == WM_SYSKEYDOWN || m == WM_CHAR || m == WM_SYSCHAR || m == WM_DEADCHAR;
}

LRESULT CALLBACK macro_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    WNDPROC orig = original_wndproc_of(hwnd);
    auto pass = [&]() -> LRESULT {
        return orig != nullptr ? CallWindowProcW(orig, hwnd, msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
    };

    // Never re-enter ImGui during synchronous Win32 callbacks (e.g. ReleaseCapture -> WM_CAPTURECHANGED).
    if (g_in_wndproc_imgui) {
        return pass();
    }

    try {
        SharedState& s = shared();
        if (!s.should_draw_overlay()) {
            return pass();
        }

        // Yield completely when Anvil's own overlay panel or widget is active.
        if (overlay_has_priority()) {
            return pass();
        }

        // Handle Escape / Right-Click disarm for Map Paint Mode & window close
        if (msg == WM_KEYDOWN && wp == VK_ESCAPE) {
            if (s.map_paint_armed.load(std::memory_order_acquire)) {
                s.push_intent(UiIntent{UiIntentKind::DisarmMapPaint, {}, {}, {}, 0, {}});
                return 0;
            }
            if (s.window_open.load(std::memory_order_acquire) && !s.want_keyboard.load(std::memory_order_acquire)) {
                s.window_open.store(false, std::memory_order_release);
                s.want_mouse.store(false, std::memory_order_release);
                s.want_keyboard.store(false, std::memory_order_release);
                return 0;
            }
        }

        if (msg == WM_RBUTTONDOWN &&
            s.map_paint_armed.load(std::memory_order_acquire) &&
            s.right_click_cancel_paint.load(std::memory_order_acquire) &&
            !s.want_mouse.load(std::memory_order_acquire)) {
            s.push_intent(UiIntent{UiIntentKind::DisarmMapPaint, {}, {}, {}, 0, {}});
            return 0;
        }

        bool fed_imgui = false;
        bool cur_want_mouse = s.want_mouse.load(std::memory_order_acquire);
        bool cur_want_kbd = s.want_keyboard.load(std::memory_order_acquire);

        {
            std::lock_guard lock(g_ui_mutex);
            if (g_imgui_ctx != nullptr && g_win32_hwnd == hwnd) {
                struct ReentryGuard {
                    ReentryGuard() noexcept { g_in_wndproc_imgui = true; }
                    ~ReentryGuard() noexcept { g_in_wndproc_imgui = false; }
                } guard;

                ImGuiContext* prev = ImGui::GetCurrentContext();
                ImGui::SetCurrentContext(g_imgui_ctx);
                ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp);
                const ImGuiIO& io = ImGui::GetIO();
                cur_want_mouse = io.WantCaptureMouse;
                cur_want_kbd = io.WantCaptureKeyboard || io.WantTextInput;
                s.want_mouse.store(cur_want_mouse, std::memory_order_release);
                s.want_keyboard.store(cur_want_kbd, std::memory_order_release);
                ImGui::SetCurrentContext(prev);
                fed_imgui = true;
            }
        }

        if (!fed_imgui) return pass();

        // Never swallow button-up or key-up so EU4 never gets stuck holding a button or key.
        if (is_mouse_up_msg(msg) || msg == WM_KEYUP || msg == WM_SYSKEYUP) {
            return pass();
        }

        if (cur_want_mouse) {
            if (is_mouse_down_msg(msg) || msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL || msg == WM_MOUSEMOVE) {
                return 0;
            }
        }
        if (cur_want_kbd && is_key_down_msg(msg)) {
            return 0;
        }
    } catch (...) {
        // Never allow any C++ exception to cross a Win32 CALLBACK boundary.
    }

    return pass();
}

void subclass_before_device(HWND focus, const D3DPRESENT_PARAMETERS* params) {
    HWND target = (params != nullptr && params->hDeviceWindow != nullptr) ? params->hDeviceWindow : focus;
    if (target == nullptr) return;
    std::lock_guard lock(g_hook_mutex);
    const int n = g_window_count.load(std::memory_order_acquire);
    for (int i = 0; i < n; ++i) {
        if (g_windows[i].hwnd == target) return;
    }
    if (n >= 4) return;
    auto prev = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(target, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(macro_wnd_proc)));
    if (prev != nullptr) {
        g_windows[n] = SubclassedWindow{target, prev};
        g_window_count.store(n + 1, std::memory_order_release);
        g_win32_hwnd = target;
    }
}

void release_imgui_device_locked() {
    invalidate_icon_textures_locked();
    if (g_imgui_ctx != nullptr) {
        ImGuiContext* prev = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(g_imgui_ctx);
        if (g_dx9_device != nullptr) {
            ImGui_ImplDX9_Shutdown();
            g_dx9_device = nullptr;
        }
        ImGui::SetCurrentContext(prev);
    }
}

void ensure_imgui_initialized_locked(IDirect3DDevice9* device) {
    if (g_imgui_ctx == nullptr) {
        g_imgui_ctx = ImGui::CreateContext();
        ImGui::SetCurrentContext(g_imgui_ctx);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
        const float scale = std::clamp(shared().ui_scale.load(std::memory_order_acquire), 0.75f, 2.0f);
        apply_eu4_parchment_theme(scale);
        load_fonts(scale);
        if (g_win32_hwnd != nullptr) {
            ImGui_ImplWin32_Init(g_win32_hwnd);
        }
    } else {
        ImGui::SetCurrentContext(g_imgui_ctx);
    }

    if (g_dx9_device != device) {
        invalidate_icon_textures_locked();
        if (g_dx9_device != nullptr) {
            ImGui_ImplDX9_Shutdown();
        }
        if (ImGui_ImplDX9_Init(device)) {
            g_dx9_device = device;
        }
    }

    const float wanted_scale = std::clamp(shared().ui_scale.load(std::memory_order_acquire), 0.75f, 2.0f);
    if (std::abs(wanted_scale - g_loaded_scale) > 0.04f && g_dx9_device != nullptr) {
        ImGui_ImplDX9_InvalidateDeviceObjects();
        apply_eu4_parchment_theme(wanted_scale);
        load_fonts(wanted_scale);
        ImGui_ImplDX9_CreateDeviceObjects();
    }
}

HRESULT STDMETHODCALLTYPE on_end_scene(IDirect3DDevice9* device) noexcept {
    SharedState& s = shared();
    if (device != nullptr && s.should_draw_overlay()) {
        // Skip offscreen render targets so EU4 does not stretch/composite our UI onto the map layer.
        if (!targets_back_buffer(device)) {
            return g_end_scene.hook.next(device);
        }
        try {
            std::lock_guard lock(g_ui_mutex);
            if (g_win32_hwnd == nullptr) {
                D3DDEVICE_CREATION_PARAMETERS cp{};
                if (SUCCEEDED(device->GetCreationParameters(&cp)) && cp.hFocusWindow != nullptr) {
                    g_win32_hwnd = cp.hFocusWindow;
                }
            }
            if (g_win32_hwnd != nullptr) {
                ImGuiContext* prev = ImGui::GetCurrentContext();
                ensure_imgui_initialized_locked(device);
                if (g_dx9_device == device) {
                    if (!g_was_drawing) {
                        ImGui::GetIO().ClearInputKeys();
                        g_was_drawing = true;
                    }
                    ImGui_ImplDX9_NewFrame();
                    ImGui_ImplWin32_NewFrame();
                    ImGui::NewFrame();

                    draw_macro_ui();

                    const ImGuiIO& io = ImGui::GetIO();
                    s.want_mouse.store(io.WantCaptureMouse, std::memory_order_release);
                    s.want_keyboard.store(io.WantCaptureKeyboard || io.WantTextInput, std::memory_order_release);

                    ImGui::Render();
                    if (ImDrawData* dd = ImGui::GetDrawData()) {
                        ImGui_ImplDX9_RenderDrawData(dd);
                    }
                }
                ImGui::SetCurrentContext(prev);
            }
        } catch (...) {
        }
    } else if (g_was_drawing) {
        g_was_drawing = false;
        s.want_mouse.store(false, std::memory_order_release);
        s.want_keyboard.store(false, std::memory_order_release);
    }

    return g_end_scene.hook.next(device);
}

HRESULT STDMETHODCALLTYPE on_reset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* params) noexcept {
    {
        std::lock_guard lock(g_ui_mutex);
        if (g_dx9_device == device) {
            invalidate_icon_textures_locked();
        }
        if (g_imgui_ctx != nullptr && g_dx9_device == device) {
            ImGuiContext* prev = ImGui::GetCurrentContext();
            ImGui::SetCurrentContext(g_imgui_ctx);
            ImGui_ImplDX9_InvalidateDeviceObjects();
            ImGui::SetCurrentContext(prev);
        }
    }
    const HRESULT hr = g_reset.hook.next(device, params);
    if (SUCCEEDED(hr)) {
        std::lock_guard lock(g_ui_mutex);
        if (g_imgui_ctx != nullptr && g_dx9_device == device) {
            ImGuiContext* prev = ImGui::GetCurrentContext();
            ImGui::SetCurrentContext(g_imgui_ctx);
            ImGui_ImplDX9_CreateDeviceObjects();
            ImGui::SetCurrentContext(prev);
        }
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE on_reset_ex(IDirect3DDevice9Ex* device, D3DPRESENT_PARAMETERS* params,
                                      D3DDISPLAYMODEEX* mode) noexcept {
    {
        std::lock_guard lock(g_ui_mutex);
        if (g_dx9_device == device) {
            invalidate_icon_textures_locked();
        }
        if (g_imgui_ctx != nullptr && g_dx9_device == device) {
            ImGuiContext* prev = ImGui::GetCurrentContext();
            ImGui::SetCurrentContext(g_imgui_ctx);
            ImGui_ImplDX9_InvalidateDeviceObjects();
            ImGui::SetCurrentContext(prev);
        }
    }
    const HRESULT hr = g_reset_ex.hook.next(device, params, mode);
    if (SUCCEEDED(hr)) {
        std::lock_guard lock(g_ui_mutex);
        if (g_imgui_ctx != nullptr && g_dx9_device == device) {
            ImGuiContext* prev = ImGui::GetCurrentContext();
            ImGui::SetCurrentContext(g_imgui_ctx);
            ImGui_ImplDX9_CreateDeviceObjects();
            ImGui::SetCurrentContext(prev);
        }
    }
    return hr;
}

void attach_device_hooks(IDirect3DDevice9* device, bool is_ex) {
    if (device == nullptr) return;
    std::lock_guard lock(g_hook_mutex);
    hook_method_once(g_end_scene, vtable_slot(device, kEndScene), on_end_scene, "IDirect3DDevice9::EndScene");
    hook_method_once(g_reset, vtable_slot(device, kReset), on_reset, "IDirect3DDevice9::Reset");
    if (is_ex) {
        hook_method_once(g_reset_ex, vtable_slot(device, kResetEx), on_reset_ex, "IDirect3DDevice9Ex::ResetEx");
    }
}

HRESULT STDMETHODCALLTYPE on_create_device(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags,
                                           D3DPRESENT_PARAMETERS* params, IDirect3DDevice9** out) noexcept {
    try {
        subclass_before_device(focus, params);
        std::lock_guard lock(g_ui_mutex);
        release_imgui_device_locked();
    } catch (...) {
    }
    const HRESULT hr = g_create_device.hook.next(d3d, adapter, type, focus, flags, params, out);
    if (SUCCEEDED(hr) && out != nullptr && *out != nullptr) {
        try {
            attach_device_hooks(*out, false);
        } catch (...) {
        }
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE on_create_device_ex(IDirect3D9Ex* d3d, UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags,
                                              D3DPRESENT_PARAMETERS* params, D3DDISPLAYMODEEX* mode,
                                              IDirect3DDevice9Ex** out) noexcept {
    try {
        subclass_before_device(focus, params);
        std::lock_guard lock(g_ui_mutex);
        release_imgui_device_locked();
    } catch (...) {
    }
    const HRESULT hr = g_create_device_ex.hook.next(d3d, adapter, type, focus, flags, params, mode, out);
    if (SUCCEEDED(hr) && out != nullptr && *out != nullptr) {
        try {
            attach_device_hooks(*out, true);
        } catch (...) {
        }
    }
    return hr;
}

void wrap_d3d9(IDirect3D9* d3d, bool is_ex) {
    if (d3d == nullptr) return;
    std::lock_guard lock(g_hook_mutex);
    hook_method_once(g_create_device, vtable_slot(d3d, kCreateDevice), on_create_device, "IDirect3D9::CreateDevice");
    if (is_ex) {
        hook_method_once(g_create_device_ex, vtable_slot(d3d, kCreateDeviceEx), on_create_device_ex,
                         "IDirect3D9Ex::CreateDeviceEx");
    }
}

IDirect3D9* WINAPI on_create9(UINT version) noexcept {
    IDirect3D9* d3d = g_create9.next(version);
    try {
        wrap_d3d9(d3d, false);
    } catch (...) {
    }
    return d3d;
}

HRESULT WINAPI on_create9ex(UINT version, IDirect3D9Ex** out) noexcept {
    const HRESULT hr = g_create9ex.next(version, out);
    if (SUCCEEDED(hr) && out != nullptr) {
        try {
            wrap_d3d9(*out, true);
        } catch (...) {
        }
    }
    return hr;
}

}  // namespace

UiIconTexture resolve_ui_icon_texture(std::string_view icon_name) {
    UiIconTexture out{};
    if (icon_name.empty() || g_dx9_device == nullptr) return out;

    const std::string key = edg::core::ascii_lower(icon_name);
    auto& entry = g_icon_cache[key];

    if (entry.tex != nullptr) {
        out.tex_id = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(entry.tex));
        out.width = entry.pixels.width;
        out.height = entry.pixels.height;
        out.num_frames = entry.num_frames;
        out.ready = true;
        return out;
    }

    if (entry.missing) return out;

    if (!entry.has_asset) {
        DecodedIconAsset asset{};
        if (shared().try_get_decoded_icon(key, asset)) {
            if (!asset.found || !asset.image.valid()) {
                entry.missing = true;
                return out;
            }
            entry.pixels = std::move(asset.image);
            entry.num_frames = std::max(1, asset.num_frames);
            entry.has_asset = true;
        } else {
            if (!entry.requested) {
                entry.requested = true;
                shared().push_intent(UiIntent{UiIntentKind::RequestIcon, {}, key, {}, 0, {}});
            }
            return out;
        }
    }

    if (entry.has_asset && entry.pixels.valid()) {
        entry.tex = upload_rgba_to_dx9_locked(g_dx9_device, entry.pixels);
        if (entry.tex != nullptr) {
            out.tex_id = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(entry.tex));
            out.width = entry.pixels.width;
            out.height = entry.pixels.height;
            out.num_frames = entry.num_frames;
            out.ready = true;
        }
    }
    return out;
}

bool install_imgui_backend(anvil::Host& host) {
    g_mod_host = host;
    HMODULE d3d9 = GetModuleHandleW(L"d3d9.dll");
    if (d3d9 == nullptr) {
        d3d9 = LoadLibraryW(L"d3d9.dll");
    }
    if (d3d9 == nullptr) {
        host.warn("edg_macro_actions: d3d9.dll not loaded; ImGui window disabled");
        return false;
    }
    bool hooked = false;
    if (void* p9 = reinterpret_cast<void*>(GetProcAddress(d3d9, "Direct3DCreate9"))) {
        host.hook_at(g_create9, p9, on_create9);
        hooked = true;
    }
    if (void* p9ex = reinterpret_cast<void*>(GetProcAddress(d3d9, "Direct3DCreate9Ex"))) {
        host.hook_at(g_create9ex, p9ex, on_create9ex);
        hooked = true;
    }
    return hooked;
}

}  // namespace edg::macro_actions::detail

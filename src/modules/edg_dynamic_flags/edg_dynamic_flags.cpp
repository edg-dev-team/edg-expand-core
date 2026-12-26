#include "modules/edg_dynamic_flags/module.hpp"

// EDG Dynamic Flags (`edg_dynamic_flags`): read-only, native trigger-driven
// dynamic country flag engine for EU4 1.37.5 (Steam x64, Anvil API 2 / 1.29+).
//
// Architecture:
//   1. Rules are scanned via EU4's PhysFS VFS from `common/edg_dynamic_flags/*.txt`
//      (configurable), preserving full mod override order (local, Workshop, zipped).
//   2. Referenced TGA/DDS flag assets are decoded, resized to the vanilla flag tile
//      dimensions (128x128), packed into power-of-two BGRA TGA atlas pages,
//      uploaded via EU4's native `image_load_from_memory` + `GfxCreateTexture`, and
//      appended to `CFlagTextureMap._vTextures` + `CTextureHandler` as `flagmapN`.
//   3. Cross-CRT heap safety: `_vTextures` points to plugin-owned pointer storage;
//      `CFlagTextureMap::Clear` (`0x10C5EA0`) restores the original triple before
//      EU4 frees its own pages and releases plugin-added `GfxTexture*` via
//      `GfxReleaseTexture`.
//   4. Triggers (`trigger = { ... }`, ROOT = country) are compiled once via
//      `anvil-script.triggers` (affects_gameplay = false, Ironman & MP safe) and
//      evaluated in-session on date ticks + responsive player checks.
//   5. Switching a country's flag updates `CFlagTextureMap._vFlagIndices[tag_idx]`
//      and `_vHasFlag[tag_idx]`, optionally overrides the pure-rendering
//      revolutionary/custom-flag branches via `redirect` (zero gameplay side
//      effects), and bumps a lock-free per-tag generation counter consumed by the
//      two 3D flag manager loops (`0x109320E`, `0x13F87E2`) to trigger native
//      in-place 3D army/navy/capital flag mesh refreshes on the very next frame.

#include <anvil/anvil.hpp>
#include <anvil/anvil_game.h>
#include <anvil/anvil_script.h>

#include "core/game_bridge.hpp"
#include "core/game_layout.hpp"
#include "core/text_utils.hpp"
#include "modules/edg_dynamic_flags/image_atlas.hpp"
#include "modules/edg_dynamic_flags/rule_parser.hpp"
#include "modules/edg_dynamic_flags/rule_state.hpp"
#include "settings.gen.hpp"
#include "symbols.gen.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace edg::dynamic_flags {
namespace {

constexpr std::size_t kMaxTagSlots = 4096;
constexpr std::size_t kFlagMapOffsetInEu3Graphics = 0x32610;
constexpr std::size_t kTextureHandlerOffsetInEu3Graphics = 0x480;
constexpr std::size_t kGfxContextOffsetInEu3Graphics = 0x88;

// Exact MSVC x64 Release ABI layouts verified against EU4 1.37.5 Steam x64.
struct RawMsvcVec {
    std::uintptr_t begin;
    std::uintptr_t end;
    std::uintptr_t cap;
};
static_assert(sizeof(RawMsvcVec) == 24);

struct RawVec2 {
    float u;
    float v;
};
static_assert(sizeof(RawVec2) == 8);

// SFlagTexture (0x28 bytes, allocated at 0x10C9505, freed at 0x10C5EE0..0x10C5F20)
struct RawSFlagTexture {
    void* gfx_texture;   // +0x00
    RawMsvcVec uv_rows;  // +0x08 (vector<vector<RawVec2>>)
    std::int32_t rows;   // +0x20
    std::int32_t cols;   // +0x24
};
static_assert(sizeof(RawSFlagTexture) == 0x28);

// STextureData (0x38 bytes, initialized by 0x10B27A0, destroyed by 0x10B27D0)
struct RawSTextureData {
    std::uint64_t f00;
    std::uint64_t f08;
    std::uint32_t f10;
    std::uint8_t f14;
    std::uint8_t pad15[3];
    RawMsvcVec mips;     // +0x18 (stride 32 bytes per mip descriptor)
    void* pixel_buffer;  // +0x30
};
static_assert(sizeof(RawSTextureData) == 0x38);

struct RawImageLoadCfg {
    std::uint32_t flags;
    std::uint64_t reserved;
};

struct OwnedAtlasPage {
    std::vector<std::vector<RawVec2>> uv_cells;
    std::vector<RawMsvcVec> uv_row_vecs;
    RawSFlagTexture raw{};
    void* gfx_texture = nullptr;
    int atlas_w = 0;
    int atlas_h = 0;
};

using AddTextureFn = void (*)(void* tex_handler, void* game_string_name, void* gfx_tex, const std::int32_t* wh, std::uint8_t flag);
using ImageLoadMemFn = std::uint8_t (*)(void* stex, const char* name, const void* bytes, std::int32_t size, void* cfg);
using STexDtorFn = void (*)(void* stex);
using GfxCreateTextureFn = void* (*)(void* gfx_ctx, void* stex, const void* mip_data, std::int32_t mip_count, void* zero);
using GfxReleaseTextureFn = void (*)(void* gfx_tex);

// --- Module state -----------------------------------------------------------

anvil::Host g_host{};
const AnvilGameService* g_game = nullptr;
const AnvilGameWorldService* g_world = nullptr;
const AnvilScriptTriggersService* g_triggers = nullptr;

// Anvil hook objects (kept alive for the process lifetime)
anvil::HookOf<sym::eu3graphics_init_flags> g_hook_init_flags;
anvil::HookOf<sym::flag_texture_map_clear> g_hook_clear_flags;

anvil::FunctionHook<std::uint8_t(const void*)> g_hook_shield_rev_a;
anvil::FunctionHook<std::uint8_t(const void*)> g_hook_shield_rev_b;
anvil::FunctionHook<std::uint8_t(const void*)> g_hook_shield_custom_a;
anvil::FunctionHook<std::uint8_t(const void*)> g_hook_shield_custom_b;
anvil::FunctionHook<std::uint8_t(const void*)> g_hook_bind_rev;
anvil::FunctionHook<std::uint8_t(const void*)> g_hook_bind_custom;
anvil::FunctionHook<std::uint8_t(const void*)> g_hook_map_rev_a;
anvil::FunctionHook<std::uint8_t(const void*)> g_hook_map_rev_b;
anvil::FunctionHook<std::uint8_t(const void*)> g_hook_map_custom;
anvil::FunctionHook<std::uint8_t(const void*)> g_hook_flag3d_rev;

AddTextureFn g_add_texture = nullptr;
ImageLoadMemFn g_image_load_mem = nullptr;
STexDtorFn g_stex_dtor = nullptr;
std::uintptr_t g_gfx_create_slot = 0;
std::uintptr_t g_gfx_release_slot = 0;

// Live pointers captured from CEU3Graphics::InitFlags
std::uintptr_t g_eu3graphics = 0;
std::uintptr_t g_flag_map = 0;
RawMsvcVec g_orig_textures_vec{};
bool g_textures_extended = false;
std::vector<std::unique_ptr<OwnedAtlasPage>> g_owned_pages;
std::vector<RawSFlagTexture*> g_extended_tex_ptrs;

// Rules, compiled triggers, and baseline/active state
RuleIndex g_rule_index;
DynamicFlagStateStore g_state_store;
std::vector<AnvilScriptTrigger*> g_compiled_triggers;
bool g_rules_loaded = false;
bool g_triggers_compiled = false;
bool g_in_session = false;
bool g_game_ready = false;
bool g_needs_full_sync = false;
std::atomic<bool> g_suspended{false};

// Lock-free mirror tables read by render / 3D loops every frame
std::array<std::atomic<std::uint8_t>, kMaxTagSlots> g_override_rev{};
std::array<std::atomic<std::uint8_t>, kMaxTagSlots> g_override_custom{};
std::array<std::atomic<std::uint32_t>, kMaxTagSlots> g_tag_gen{};
std::atomic<std::uint32_t> g_global_gen{0};

// 3D entity generation trackers (main/render thread only)
std::unordered_map<std::uintptr_t, std::uint32_t> g_unit_flag_entity_gen;
std::unordered_map<std::uintptr_t, std::uint32_t> g_map_flag_entity_gen;

// Scheduling state
std::int32_t g_last_year = -1;
std::uint32_t g_last_month = 0;
std::uint32_t g_last_day = 0;
std::uint64_t g_last_player_frame = 0;
std::string g_last_player_tag;
RoundRobinBatcher g_ai_batcher;
std::uint32_t g_debug_log_budget = 64;

// --- Settings helpers -------------------------------------------------------

bool debug_log_enabled() noexcept {
    return cfg::dynamic_flags_debug_log.get();
}

bool is_responsive_mode() noexcept {
    return !cfg::dynamic_flags_monthly_only.get();
}

std::size_t ai_batch_size() noexcept {
    const std::int64_t v = cfg::dynamic_flags_ai_batch_size.get();
    return static_cast<std::size_t>(std::clamp<std::int64_t>(v, 1, 256));
}

std::string rules_dir_setting() {
    std::string dir = cfg::dynamic_flags_rules_dir.get();
    if (dir.empty()) dir = "common/edg_dynamic_flags";
    for (char& ch : dir) {
        if (ch == '\\') ch = '/';
    }
    while (!dir.empty() && dir.back() == '/') dir.pop_back();
    while (!dir.empty() && dir.front() == '/') dir.erase(dir.begin());
    return dir;
}

// --- SEH-safe native helpers ------------------------------------------------

std::int32_t read_country_tag_index_seh(const void* country) noexcept {
    if (country == nullptr) return -1;
    std::int16_t idx = -1;
    if (!edg::core::safe_read(reinterpret_cast<std::uintptr_t>(country) + 0x24, idx)) return -1;
    return static_cast<std::int32_t>(idx);
}

bool read_country_tag_info_seh(const void* country,
                               std::int32_t& out_index,
                               char out_tag[4],
                               std::int32_t& out_owned_provs) noexcept {
    out_index = -1;
    out_tag[0] = out_tag[1] = out_tag[2] = out_tag[3] = '\0';
    out_owned_provs = 0;
    if (country == nullptr) return false;
    const auto addr = reinterpret_cast<std::uintptr_t>(country);
    std::uint8_t raw[6]{};
    if (!edg::core::safe_copy_bytes(addr + 0x20, raw, sizeof(raw))) return false;
    std::int16_t idx = -1;
    std::memcpy(&idx, raw + 4, sizeof(idx));
    if (idx < 0 || static_cast<std::size_t>(idx) >= kMaxTagSlots) return false;
    for (int i = 0; i < 3; ++i) {
        const unsigned char c = raw[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) return false;
        out_tag[i] = static_cast<char>(c);
    }
    out_tag[3] = '\0';
    if (!edg::core::safe_read(addr + edg::core::g_layout.country_owned_provs_count, out_owned_provs)) {
        out_owned_provs = 0;
    }
    out_index = static_cast<std::int32_t>(idx);
    return true;
}

bool write_flag_map_slot(std::int32_t tag_index, std::int32_t slot, std::uint8_t has_flag) noexcept {
    if (g_flag_map == 0 || tag_index < 0) return false;
    RawMsvcVec has_vec{};
    RawMsvcVec idx_vec{};
    if (!edg::core::safe_read(g_flag_map + 0x00, has_vec) || !edg::core::safe_read(g_flag_map + 0x30, idx_vec)) {
        return false;
    }
    const std::size_t has_count = has_vec.end >= has_vec.begin ? (has_vec.end - has_vec.begin) : 0;
    const std::size_t idx_count =
        idx_vec.end >= idx_vec.begin ? ((idx_vec.end - idx_vec.begin) / sizeof(std::int32_t)) : 0;
    if (static_cast<std::size_t>(tag_index) >= has_count || static_cast<std::size_t>(tag_index) >= idx_count) {
        return false;
    }
    const bool ok1 = edg::core::safe_write(has_vec.begin + static_cast<std::size_t>(tag_index), has_flag);
    const bool ok2 = edg::core::safe_write(idx_vec.begin + static_cast<std::size_t>(tag_index) * sizeof(std::int32_t), slot);
    return ok1 && ok2;
}

void sync_atomic_mirrors(std::int32_t tag_index) noexcept {
    if (tag_index < 0 || static_cast<std::size_t>(tag_index) >= kMaxTagSlots) return;
    const CountryFlagState* st = g_state_store.get(tag_index);
    if (st == nullptr) return;
    const auto i = static_cast<std::size_t>(tag_index);
    g_override_rev[i].store(st->active && st->override_revolutionary ? 1u : 0u, std::memory_order_relaxed);
    g_override_custom[i].store(st->active && st->override_custom_flag ? 1u : 0u, std::memory_order_relaxed);
    g_tag_gen[i].store(st->generation, std::memory_order_release);
    g_global_gen.store(g_state_store.global_generation(), std::memory_order_release);
}

// --- PhysFS VFS helpers (reusing symbols.toml PhysFS bindings) --------------

bool physfs_read_file_bytes(const char* vfs_path, std::vector<std::uint8_t>& out) {
    out.clear();
    if (vfs_path == nullptr || *vfs_path == '\0') return false;
    auto open_read = g_host.function(sym::physfs_open_read);
    auto file_len = g_host.function(sym::physfs_file_length);
    auto read_bytes = g_host.function(sym::physfs_read_bytes);
    auto close_fn = g_host.function(sym::physfs_close);
    if (!open_read || !file_len || !read_bytes || !close_fn) return false;

    void* fh = open_read(vfs_path);
    if (fh == nullptr) return false;

    const std::int64_t len = file_len(fh);
    if (len <= 0 || len > 64 * 1024 * 1024) {
        close_fn(fh);
        return false;
    }
    out.resize(static_cast<std::size_t>(len));
    const std::int64_t got = read_bytes(fh, out.data(), static_cast<std::uint64_t>(len));
    close_fn(fh);
    if (got != len) {
        out.clear();
        return false;
    }
    return true;
}

std::vector<std::string> physfs_list_txt_files(const std::string& dir) {
    std::vector<std::string> files;
    if (dir.empty()) return files;
    auto enum_fn = g_host.function(sym::physfs_enumerate_files);
    auto free_fn = g_host.function(sym::physfs_free_list);
    if (!enum_fn || !free_fn) return files;

    char** list = enum_fn(dir.c_str());
    if (list == nullptr) return files;
    for (char** p = list; *p != nullptr; ++p) {
        std::string name(*p);
        if (name.size() >= 4 && edg::core::iequals_ascii(std::string_view(name).substr(name.size() - 4), ".txt")) {
            files.push_back(std::move(name));
        }
    }
    free_fn(list);
    std::sort(files.begin(), files.end(), [](const std::string& a, const std::string& b) {
        return edg::core::ascii_lower(a) < edg::core::ascii_lower(b);
    });
    return files;
}

// --- Native texture upload & CFlagTextureMap extension ----------------------

void* upload_tga_bytes_to_gfx_texture_seh(void* gfx_ctx, const std::uint8_t* tga_bytes, std::int32_t tga_size) noexcept {
    if (!gfx_ctx || !tga_bytes || tga_size <= 18 || !g_image_load_mem || !g_stex_dtor || g_gfx_create_slot == 0) {
        return nullptr;
    }
    GfxCreateTextureFn create_fn = nullptr;
    if (!edg::core::safe_read(g_gfx_create_slot, create_fn) || create_fn == nullptr) return nullptr;

    RawSTextureData stex{};
    stex.f08 = 1;
    RawImageLoadCfg cfg{};
    cfg.flags = 0x01000000u;

    void* tex = nullptr;
    __try {
        const std::uint8_t loaded = g_image_load_mem(&stex, "edg_dyn_flagmap.tga", tga_bytes, tga_size, &cfg);
        if (loaded != 0) {
            const std::int64_t mip_diff = static_cast<std::int64_t>(stex.mips.end - stex.mips.begin);
            const std::int32_t mip_count = mip_diff > 0 ? static_cast<std::int32_t>(mip_diff >> 5) : 0;
            const void* mip_data = mip_count > 0 ? reinterpret_cast<const void*>(stex.mips.begin) : nullptr;
            if (mip_data != nullptr && mip_count > 0) {
                tex = create_fn(gfx_ctx, &stex, mip_data, mip_count, nullptr);
            }
        }
        g_stex_dtor(&stex);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        tex = nullptr;
    }
    return tex;
}

void release_gfx_texture_seh(void* gfx_tex) noexcept {
    if (gfx_tex == nullptr || g_gfx_release_slot == 0) return;
    GfxReleaseTextureFn release_fn = nullptr;
    if (!edg::core::safe_read(g_gfx_release_slot, release_fn) || release_fn == nullptr) return;
    __try {
        release_fn(gfx_tex);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

bool call_add_texture_seh(void* tex_handler, void* gs_raw, void* gfx_tex, const std::int32_t wh[2]) noexcept {
    if (!tex_handler || !gs_raw || !gfx_tex || !g_add_texture) return false;
    __try {
        g_add_texture(tex_handler, gs_raw, gfx_tex, wh, 1u);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool register_atlas_in_texture_handler(void* tex_handler, const char* name, void* gfx_tex, int w, int h) {
    if (!tex_handler || !name || !gfx_tex || !g_add_texture) return false;
    edg::core::GameString gs(name);
    const std::int32_t wh[2] = {w, h};
    return call_add_texture_seh(tex_handler, gs.raw(), gfx_tex, wh);
}

void release_owned_atlas_pages_and_restore_vec() {
    if (g_textures_extended && g_flag_map != 0) {
        edg::core::safe_write(g_flag_map + 0x18, g_orig_textures_vec);
        g_textures_extended = false;
    }
    for (auto& page : g_owned_pages) {
        if (page && page->gfx_texture != nullptr) {
            release_gfx_texture_seh(page->gfx_texture);
            page->gfx_texture = nullptr;
        }
    }
    g_owned_pages.clear();
    g_extended_tex_ptrs.clear();
}

void load_rules_and_extend_flag_atlas() {
    release_owned_atlas_pages_and_restore_vec();
    g_rules_loaded = false;

    if (g_eu3graphics == 0 || g_flag_map == 0) return;

    // 1. Read baseline vectors from CFlagTextureMap
    RawMsvcVec has_vec{};
    RawMsvcVec tex_vec{};
    RawMsvcVec idx_vec{};
    std::int32_t flag_w = 0;
    std::int32_t flag_h = 0;
    std::int32_t atlas_max_w = 0;
    std::int32_t atlas_max_h = 0;
    std::int32_t flags_per_tex = 0;

    if (!edg::core::safe_read(g_flag_map + 0x00, has_vec) ||
        !edg::core::safe_read(g_flag_map + 0x18, tex_vec) ||
        !edg::core::safe_read(g_flag_map + 0x30, idx_vec) ||
        !edg::core::safe_read(g_flag_map + 0x48, flag_w) ||
        !edg::core::safe_read(g_flag_map + 0x4C, flag_h) ||
        !edg::core::safe_read(g_flag_map + 0x50, atlas_max_w) ||
        !edg::core::safe_read(g_flag_map + 0x54, atlas_max_h) ||
        !edg::core::safe_read(g_flag_map + 0x58, flags_per_tex)) {
        g_host.warn("edg_dynamic_flags: failed to read CFlagTextureMap header");
        return;
    }

    if (flag_w <= 0 || flag_h <= 0 || atlas_max_w <= 0 || atlas_max_h <= 0 || flags_per_tex <= 0) {
        g_host.warn("edg_dynamic_flags: invalid CFlagTextureMap dimensions ({}x{}, atlas {}x{}, per_tex={})",
                    flag_w, flag_h, atlas_max_w, atlas_max_h, flags_per_tex);
        return;
    }

    const std::size_t has_count = has_vec.end >= has_vec.begin ? (has_vec.end - has_vec.begin) : 0;
    const std::size_t idx_count =
        idx_vec.end >= idx_vec.begin ? ((idx_vec.end - idx_vec.begin) / sizeof(std::int32_t)) : 0;
    const std::size_t orig_pages = tex_vec.end >= tex_vec.begin ? ((tex_vec.end - tex_vec.begin) / sizeof(void*)) : 0;
    const std::size_t tag_count = std::min(has_count, idx_count);
    if (tag_count == 0 || orig_pages == 0) {
        g_host.warn("edg_dynamic_flags: empty baseline flag map (tags={}, pages={})", tag_count, orig_pages);
        return;
    }

    std::vector<std::uint8_t> orig_has(tag_count, 0u);
    std::vector<std::int32_t> orig_idx(tag_count, 0);
    if (!edg::core::safe_copy_bytes(has_vec.begin, orig_has.data(), tag_count) ||
        !edg::core::safe_copy_bytes(idx_vec.begin, orig_idx.data(), tag_count * sizeof(std::int32_t))) {
        g_host.warn("edg_dynamic_flags: failed to snapshot baseline flag arrays");
        return;
    }
    g_state_store.init_from_baseline(orig_idx, orig_has);
    for (std::size_t i = 0; i < std::min(tag_count, kMaxTagSlots); ++i) {
        g_override_rev[i].store(0u, std::memory_order_relaxed);
        g_override_custom[i].store(0u, std::memory_order_relaxed);
        g_tag_gen[i].store(0u, std::memory_order_relaxed);
    }
    g_global_gen.store(g_state_store.global_generation(), std::memory_order_release);

    // 2. Scan and parse `common/edg_dynamic_flags/*.txt` via PhysFS
    const std::string rules_dir = rules_dir_setting();
    const std::vector<std::string> files = physfs_list_txt_files(rules_dir);
    std::vector<FlagRule> raw_rules;
    std::vector<std::string> parse_errors;
    std::uint32_t next_order = 1;

    for (const std::string& fname : files) {
        const std::string vfs_path = rules_dir + "/" + fname;
        std::vector<std::uint8_t> bytes;
        if (!physfs_read_file_bytes(vfs_path.c_str(), bytes)) {
            g_host.warn("edg_dynamic_flags: unable to read '{}'", vfs_path);
            continue;
        }
        const std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        parse_flag_rules_text(text, vfs_path, raw_rules, parse_errors, next_order);
    }

    for (const std::string& err : parse_errors) {
        g_host.warn("edg_dynamic_flags: parse error: {}", err);
    }

    g_rule_index.build(raw_rules);
    if (g_rule_index.rules().empty()) {
        g_rules_loaded = true;
        g_host.info("edg_dynamic_flags: no dynamic flag rules found in '{}' ({} baseline tags, {} atlas pages)",
                    rules_dir, tag_count, orig_pages);
        return;
    }

    // 3. Deduplicate and decode referenced flag images
    std::unordered_map<std::string, std::size_t> path_to_tile_idx;
    std::vector<ImageRgba> decoded_tiles;
    std::size_t missing_images = 0;

    for (const IndexedRule& r : g_rule_index.rules()) {
        const std::string key = edg::core::ascii_lower(r.flag_path);
        if (path_to_tile_idx.find(key) != path_to_tile_idx.end()) continue;

        std::vector<std::uint8_t> file_bytes;
        if (!physfs_read_file_bytes(r.flag_path.c_str(), file_bytes)) {
            g_host.warn("edg_dynamic_flags: flag image not found '{}' (rule '{}')", r.flag_path, r.id);
            ++missing_images;
            continue;
        }
        ImageRgba img{};
        std::string dec_err;
        if (!decode_flag_image(file_bytes.data(), file_bytes.size(), img, dec_err)) {
            g_host.warn("edg_dynamic_flags: failed to decode '{}' (rule '{}'): {}", r.flag_path, r.id, dec_err);
            ++missing_images;
            continue;
        }
        if (img.width != flag_w || img.height != flag_h) {
            if (debug_log_enabled()) {
                g_host.info("edg_dynamic_flags: resizing '{}' from {}x{} to {}x{}",
                            r.flag_path, img.width, img.height, flag_w, flag_h);
            }
            img = resize_rgba_bilinear(img, flag_w, flag_h);
        }
        const std::size_t tile_idx = decoded_tiles.size();
        path_to_tile_idx.emplace(key, tile_idx);
        decoded_tiles.push_back(std::move(img));
    }

    if (decoded_tiles.empty()) {
        g_rules_loaded = true;
        g_host.warn("edg_dynamic_flags: {} rules parsed, but 0 valid flag images decoded ({} missing/failed)",
                    g_rule_index.rules().size(), missing_images);
        return;
    }

    // 4. Pack decoded tiles into one or more extra atlas pages and upload via native EU4 graphics
    void* gfx_ctx = nullptr;
    void* tex_handler = nullptr;
    if (!edg::core::safe_read(g_eu3graphics + kGfxContextOffsetInEu3Graphics, gfx_ctx) || gfx_ctx == nullptr ||
        !edg::core::safe_read(g_eu3graphics + kTextureHandlerOffsetInEu3Graphics, tex_handler) || tex_handler == nullptr) {
        g_host.warn("edg_dynamic_flags: missing gfx_ctx or CTextureHandler on CEU3Graphics");
        return;
    }

    const int max_cols = atlas_max_w / flag_w;
    const int max_rows = atlas_max_h / flag_h;
    const std::size_t per_page = static_cast<std::size_t>(flags_per_tex);
    const std::size_t total_extra_pages = (decoded_tiles.size() + per_page - 1u) / per_page;

    std::vector<RawSFlagTexture*> orig_ptrs(orig_pages, nullptr);
    if (!edg::core::safe_copy_bytes(tex_vec.begin, orig_ptrs.data(), orig_pages * sizeof(void*))) {
        g_host.warn("edg_dynamic_flags: failed to copy baseline _vTextures pointers");
        return;
    }

    g_orig_textures_vec = tex_vec;
    g_extended_tex_ptrs = orig_ptrs;
    g_extended_tex_ptrs.reserve(orig_pages + total_extra_pages);

    std::size_t pages_uploaded = 0;
    for (std::size_t p = 0; p < total_extra_pages; ++p) {
        const std::size_t tile_offset = p * per_page;
        const std::size_t tile_count = std::min(per_page, decoded_tiles.size() - tile_offset);
        const bool is_last = (p + 1u == total_extra_pages);

        // Square power-of-two sizing on the last page saves VRAM and eliminates width/height swap ambiguity.
        int tile_cols = max_cols;
        int tile_rows = max_rows;
        if (is_last && flag_w == flag_h) {
            const int min_side = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(tile_count))));
            const int pow2_side = std::min(std::min(max_cols, max_rows), std::max(1, next_pow2_at_least(min_side)));
            if (static_cast<std::size_t>(pow2_side) * static_cast<std::size_t>(pow2_side) >= tile_count) {
                tile_cols = pow2_side;
                tile_rows = pow2_side;
            }
        }

        const std::vector<std::uint8_t> atlas_tga =
            pack_atlas_page_tga(decoded_tiles, tile_offset, tile_count, flag_w, flag_h, tile_cols, tile_rows);
        if (atlas_tga.empty()) {
            g_host.warn("edg_dynamic_flags: failed to pack atlas page {}", p);
            break;
        }

        void* gfx_tex =
            upload_tga_bytes_to_gfx_texture_seh(gfx_ctx, atlas_tga.data(), static_cast<std::int32_t>(atlas_tga.size()));
        if (gfx_tex == nullptr) {
            g_host.warn("edg_dynamic_flags: GfxCreateTexture failed for extra atlas page {}", p);
            break;
        }

        auto page = std::make_unique<OwnedAtlasPage>();
        page->gfx_texture = gfx_tex;
        page->atlas_w = tile_cols * flag_w;
        page->atlas_h = tile_rows * flag_h;
        page->uv_cells.resize(static_cast<std::size_t>(tile_rows));
        page->uv_row_vecs.resize(static_cast<std::size_t>(tile_rows));
        for (int r = 0; r < tile_rows; ++r) {
            page->uv_cells[static_cast<std::size_t>(r)].resize(static_cast<std::size_t>(tile_cols));
            for (int c = 0; c < tile_cols; ++c) {
                page->uv_cells[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)] = RawVec2{
                    static_cast<float>(c) / static_cast<float>(tile_cols),
                    static_cast<float>(r) / static_cast<float>(tile_rows),
                };
            }
            const auto row_begin = reinterpret_cast<std::uintptr_t>(page->uv_cells[static_cast<std::size_t>(r)].data());
            const auto row_end = row_begin + static_cast<std::size_t>(tile_cols) * sizeof(RawVec2);
            page->uv_row_vecs[static_cast<std::size_t>(r)] = RawMsvcVec{row_begin, row_end, row_end};
        }

        const auto rows_begin = reinterpret_cast<std::uintptr_t>(page->uv_row_vecs.data());
        const auto rows_end = rows_begin + static_cast<std::size_t>(tile_rows) * sizeof(RawMsvcVec);
        page->raw.gfx_texture = gfx_tex;
        page->raw.uv_rows = RawMsvcVec{rows_begin, rows_end, rows_end};
        page->raw.rows = tile_rows;
        page->raw.cols = tile_cols;

        const std::size_t global_page_idx = orig_pages + p;
        const std::string map_name = "flagmap" + std::to_string(global_page_idx);
        if (!register_atlas_in_texture_handler(tex_handler, map_name.c_str(), gfx_tex, page->atlas_w, page->atlas_h)) {
            g_host.warn("edg_dynamic_flags: failed to register '{}' in CTextureHandler", map_name);
            release_gfx_texture_seh(gfx_tex);
            break;
        }

        g_extended_tex_ptrs.push_back(&page->raw);
        g_owned_pages.push_back(std::move(page));
        ++pages_uploaded;
    }

    if (pages_uploaded == 0) {
        g_extended_tex_ptrs.clear();
        g_rules_loaded = true;
        return;
    }

    // 5. Swap CFlagTextureMap._vTextures triple to plugin-owned pointer array
    const auto ext_begin = reinterpret_cast<std::uintptr_t>(g_extended_tex_ptrs.data());
    const auto ext_end = ext_begin + g_extended_tex_ptrs.size() * sizeof(RawSFlagTexture*);
    const RawMsvcVec ext_vec{ext_begin, ext_end, ext_end};
    if (!edg::core::safe_write(g_flag_map + 0x18, ext_vec)) {
        release_owned_atlas_pages_and_restore_vec();
        g_host.warn("edg_dynamic_flags: failed to write extended _vTextures header");
        return;
    }
    g_textures_extended = true;

    // 6. Bind atlas slot indices to every rule whose flag tile was successfully uploaded
    const std::size_t max_uploaded_tiles = pages_uploaded * per_page;
    const std::int32_t base_slot = static_cast<std::int32_t>(orig_pages * per_page);
    std::size_t bound_rules = 0;
    for (IndexedRule& r : g_rule_index.rules_mut()) {
        const auto it = path_to_tile_idx.find(edg::core::ascii_lower(r.flag_path));
        if (it != path_to_tile_idx.end() && it->second < max_uploaded_tiles) {
            r.atlas_slot = base_slot + static_cast<std::int32_t>(it->second);
            ++bound_rules;
        }
    }

    g_rules_loaded = true;
    g_host.info("edg_dynamic_flags: loaded {} rules ({} bound, {} unique triggers, {} flag images -> {} extra atlas page(s), base_slot={})",
                g_rule_index.rules().size(), bound_rules, g_rule_index.unique_triggers().size(),
                decoded_tiles.size(), pages_uploaded, base_slot);
}

// --- Trigger compilation & evaluation ---------------------------------------

void ensure_triggers_compiled() {
    if (g_triggers_compiled || !g_game_ready || !g_rules_loaded || g_triggers == nullptr) return;
    const auto& defs = g_rule_index.unique_triggers();
    g_compiled_triggers.assign(defs.size(), nullptr);
    std::size_t ok_count = 0;
    std::size_t fail_count = 0;

    for (std::size_t i = 0; i < defs.size(); ++i) {
        AnvilScriptTrigger* compiled = nullptr;
        const AnvilResult r =
            g_triggers->compile(g_host.self(), defs[i].text.c_str(), defs[i].source_label.c_str(), &compiled);
        if (r == ANVIL_OK && compiled != nullptr) {
            (void)edg::core::post_read_compiled_trigger_seh(compiled);
            g_compiled_triggers[i] = compiled;
            ++ok_count;
        } else {
            ++fail_count;
            g_host.warn("edg_dynamic_flags: failed to compile trigger at '{}' (AnvilResult={})",
                        defs[i].source_label, static_cast<int>(r));
            if (r == ANVIL_ERROR_LIMIT) {
                g_host.warn("edg_dynamic_flags: hit anvil-script.triggers 1024 compiled trigger limit; remaining triggers skipped");
                break;
            }
        }
    }

    g_triggers_compiled = true;
    if (!defs.empty()) {
        g_host.info("edg_dynamic_flags: compiled {}/{} unique native triggers ({} failed)", ok_count, defs.size(), fail_count);
    }
}

void evaluate_country_tag(std::int32_t tag_index, const char tag_ascii[4]) {
    if (!g_triggers_compiled || g_triggers == nullptr || g_suspended.load(std::memory_order_acquire)) return;
    if (tag_index < 0 || static_cast<std::size_t>(tag_index) >= g_state_store.size()) return;

    const std::string_view tag_sv(tag_ascii, 3);
    if (!g_rule_index.country_has_candidate_rules(tag_sv)) return;

    thread_local std::vector<std::uint32_t> candidates;
    g_rule_index.collect_candidates_for_tag(tag_sv, candidates);
    if (candidates.empty()) return;

    AnvilScriptTriggerScope scope{};
    scope.size = sizeof(scope);
    scope.province = 0;
    std::memcpy(scope.country, tag_ascii, 4);

    const IndexedRule* matched = nullptr;
    std::uint32_t matched_idx = 0xFFFFFFFFu;

    for (const std::uint32_t rid : candidates) {
        const IndexedRule& rule = g_rule_index.rules()[rid];
        if (rule.atlas_slot < 0) continue;
        if (rule.trigger_index >= g_compiled_triggers.size()) continue;
        AnvilScriptTrigger* trig = g_compiled_triggers[rule.trigger_index];
        if (trig == nullptr) continue;

        std::uint32_t result = 0;
        const AnvilResult r = g_triggers->evaluate(g_host.self(), trig, &scope, &result);
        if (r == ANVIL_OK && result != 0u) {
            matched = &rule;
            matched_idx = rid;
            break;
        }
        if (r == ANVIL_ERROR_WRONG_PHASE) {
            return;
        }
    }

    const StateChangeResult change = g_state_store.apply_match(tag_index, matched, matched_idx);
    if (change.changed) {
        write_flag_map_slot(tag_index, change.new_slot, change.new_has_flag);
        sync_atomic_mirrors(tag_index);
        if (debug_log_enabled() && g_debug_log_budget > 0) {
            --g_debug_log_budget;
            if (matched != nullptr) {
                g_host.info("edg_dynamic_flags: [{}] -> rule '{}' (slot={}, rev_override={})",
                            tag_ascii, matched->id, change.new_slot, matched->override_revolutionary ? "yes" : "no");
            } else {
                g_host.info("edg_dynamic_flags: [{}] -> restored baseline flag (slot={})", tag_ascii, change.new_slot);
            }
        }
    }
}

struct AliveCountryEntry {
    std::int32_t tag_index = -1;
    char tag[4]{};
};

void collect_alive_candidate_countries(std::vector<AliveCountryEntry>& out) {
    out.clear();
    if (edg::core::g_layout.country_table_slot == 0) return;
    std::uintptr_t mgr = 0;
    if (!edg::core::safe_read(edg::core::g_layout.country_table_slot, mgr) || mgr < 0x10000) return;

    std::int32_t count = 0;
    std::uintptr_t arr = 0;
    if (!edg::core::safe_read(mgr + 0x100, count) || !edg::core::safe_read(mgr + 0x118, arr)) return;
    if (count <= 0 || count > static_cast<std::int32_t>(kMaxTagSlots) || arr < 0x10000) return;

    for (std::int32_t i = 0; i < count; ++i) {
        std::uintptr_t country_ptr = 0;
        if (!edg::core::safe_read(arr + static_cast<std::size_t>(i) * sizeof(void*), country_ptr) || country_ptr < 0x10000) {
            continue;
        }
        std::int32_t tidx = -1;
        char tag[4]{};
        std::int32_t owned = 0;
        if (!read_country_tag_info_seh(reinterpret_cast<const void*>(country_ptr), tidx, tag, owned)) continue;
        if (owned <= 0) continue;
        if (!g_rule_index.country_has_candidate_rules(std::string_view(tag, 3))) continue;
        AliveCountryEntry e{};
        e.tag_index = tidx;
        std::memcpy(e.tag, tag, 4);
        out.push_back(e);
    }
}

bool find_tag_index_by_ascii(const char tag_ascii[4], std::int32_t& out_idx) {
    out_idx = -1;
    if (tag_ascii == nullptr || tag_ascii[0] == '\0' || edg::core::g_layout.country_table_slot == 0) return false;
    std::uintptr_t mgr = 0;
    if (!edg::core::safe_read(edg::core::g_layout.country_table_slot, mgr) || mgr < 0x10000) return false;
    std::int32_t count = 0;
    std::uintptr_t arr = 0;
    if (!edg::core::safe_read(mgr + 0x100, count) || !edg::core::safe_read(mgr + 0x118, arr)) return false;
    if (count <= 0 || count > static_cast<std::int32_t>(kMaxTagSlots) || arr < 0x10000) return false;

    for (std::int32_t i = 0; i < count; ++i) {
        std::uintptr_t country_ptr = 0;
        if (!edg::core::safe_read(arr + static_cast<std::size_t>(i) * sizeof(void*), country_ptr) || country_ptr < 0x10000) {
            continue;
        }
        std::int32_t tidx = -1;
        char t[4]{};
        std::int32_t owned = 0;
        if (!read_country_tag_info_seh(reinterpret_cast<const void*>(country_ptr), tidx, t, owned)) continue;
        if (std::memcmp(t, tag_ascii, 3) == 0) {
            out_idx = tidx;
            return true;
        }
    }
    return false;
}

void restore_all_countries_to_baseline() {
    const std::vector<std::int32_t> changed = g_state_store.reset_all();
    for (const std::int32_t tidx : changed) {
        const CountryFlagState* st = g_state_store.get(tidx);
        if (st != nullptr) {
            write_flag_map_slot(tidx, st->orig_slot, st->orig_has_flag);
            sync_atomic_mirrors(tidx);
        }
    }
    g_unit_flag_entity_gen.clear();
    g_map_flag_entity_gen.clear();
    g_ai_batcher.reset();
    g_last_year = -1;
    g_last_month = 0;
    g_last_day = 0;
    g_last_player_tag.clear();
}

void run_full_sync() {
    if (!g_in_session || !g_textures_extended || g_suspended.load(std::memory_order_acquire)) return;
    ensure_triggers_compiled();
    if (!g_triggers_compiled) return;

    std::vector<AliveCountryEntry> alive;
    collect_alive_candidate_countries(alive);
    for (const AliveCountryEntry& c : alive) {
        evaluate_country_tag(c.tag_index, c.tag);
    }
    g_needs_full_sync = false;
}

void on_frame(const AnvilGameFrame* frame) {
    if (!g_in_session || !g_textures_extended || g_suspended.load(std::memory_order_acquire)) return;
    if (g_game == nullptr || !ANVIL_GAME_HAS(g_game, date)) return;

    if (g_needs_full_sync) {
        run_full_sync();
    }
    if (!g_triggers_compiled) return;

    AnvilGameDate d{};
    if (g_game->date(&d) == 0) return;

    const bool date_changed = (d.year != g_last_year || d.month != g_last_month || d.day != g_last_day);
    const bool new_month = (d.year != g_last_year || d.month != g_last_month);
    if (date_changed) {
        g_last_year = d.year;
        g_last_month = d.month;
        g_last_day = d.day;
    }

    const bool responsive = is_responsive_mode();
    const std::uint64_t fnum = frame != nullptr ? frame->number : 0;

    // 1. Player country: responsive evaluation (on tag change, date change, or every 20 frames in responsive mode)
    if (g_world != nullptr) {
        AnvilGameTag ptag{};
        if (g_world->player(&ptag) == ANVIL_OK && ptag.text[0] != '\0' && ptag.text[0] != '-') {
            const std::string cur_ptag(ptag.text, strnlen(ptag.text, 3));
            const bool player_switched = (cur_ptag != g_last_player_tag);
            const bool player_tick = player_switched || date_changed || (responsive && (fnum - g_last_player_frame) >= 20u);
            if (player_tick && cur_ptag.size() == 3) {
                g_last_player_frame = fnum;
                g_last_player_tag = cur_ptag;
                std::int32_t tidx = -1;
                if (find_tag_index_by_ascii(ptag.text, tidx)) {
                    evaluate_country_tag(tidx, ptag.text);
                }
            }
        }
    }

    // 2. AI countries: full sync on new month, or round-robin daily batch in responsive mode
    if (new_month) {
        std::vector<AliveCountryEntry> alive;
        collect_alive_candidate_countries(alive);
        for (const AliveCountryEntry& c : alive) {
            evaluate_country_tag(c.tag_index, c.tag);
        }
    } else if (date_changed && responsive) {
        std::vector<AliveCountryEntry> alive;
        collect_alive_candidate_countries(alive);
        const auto batch = g_ai_batcher.next_batch(alive, ai_batch_size());
        for (const AliveCountryEntry& c : batch) {
            evaluate_country_tag(c.tag_index, c.tag);
        }
    }
}

// --- Detours & Hook callbacks -----------------------------------------------

void detour_init_flags(void* eu3graphics, std::uint8_t force_reload) {
    g_hook_init_flags.next(eu3graphics, force_reload);
    g_eu3graphics = reinterpret_cast<std::uintptr_t>(eu3graphics);
    g_flag_map = g_eu3graphics != 0 ? (g_eu3graphics + kFlagMapOffsetInEu3Graphics) : 0;
    load_rules_and_extend_flag_atlas();
}

void detour_clear_flags(void* flag_texture_map) {
    if (reinterpret_cast<std::uintptr_t>(flag_texture_map) == g_flag_map) {
        restore_all_countries_to_baseline();
        release_owned_atlas_pages_and_restore_vec();
    }
    g_hook_clear_flags.next(flag_texture_map);
}

bool should_suppress_rev_render(const void* country) noexcept {
    if (!g_in_session || g_suspended.load(std::memory_order_relaxed)) return false;
    const std::int32_t idx = read_country_tag_index_seh(country);
    if (idx < 0 || static_cast<std::size_t>(idx) >= kMaxTagSlots) return false;
    return g_override_rev[static_cast<std::size_t>(idx)].load(std::memory_order_relaxed) != 0u;
}

bool should_suppress_custom_render(const void* country) noexcept {
    if (!g_in_session || g_suspended.load(std::memory_order_relaxed)) return false;
    const std::int32_t idx = read_country_tag_index_seh(country);
    if (idx < 0 || static_cast<std::size_t>(idx) >= kMaxTagSlots) return false;
    return g_override_custom[static_cast<std::size_t>(idx)].load(std::memory_order_relaxed) != 0u;
}

std::uint8_t detour_shield_rev_a(const void* c) { return should_suppress_rev_render(c) ? 0u : g_hook_shield_rev_a.next(c); }
std::uint8_t detour_shield_rev_b(const void* c) { return should_suppress_rev_render(c) ? 0u : g_hook_shield_rev_b.next(c); }
std::uint8_t detour_shield_custom_a(const void* c) {
    return should_suppress_custom_render(c) ? 0u : g_hook_shield_custom_a.next(c);
}
std::uint8_t detour_shield_custom_b(const void* c) {
    return should_suppress_custom_render(c) ? 0u : g_hook_shield_custom_b.next(c);
}
std::uint8_t detour_bind_rev(const void* c) { return should_suppress_rev_render(c) ? 0u : g_hook_bind_rev.next(c); }
std::uint8_t detour_bind_custom(const void* c) { return should_suppress_custom_render(c) ? 0u : g_hook_bind_custom.next(c); }
std::uint8_t detour_map_rev_a(const void* c) { return should_suppress_rev_render(c) ? 0u : g_hook_map_rev_a.next(c); }
std::uint8_t detour_map_rev_b(const void* c) { return should_suppress_rev_render(c) ? 0u : g_hook_map_rev_b.next(c); }
std::uint8_t detour_map_custom(const void* c) { return should_suppress_custom_render(c) ? 0u : g_hook_map_custom.next(c); }
std::uint8_t detour_flag3d_rev(const void* c) { return should_suppress_rev_render(c) ? 0u : g_hook_flag3d_rev.next(c); }

// 3D unit flag dirty hook at 0x109320E (`cmp dword ptr [rdi + rsi + 0xbc], ecx`).
// Entry pointer is `rdi + rsi`; owner tag_index (int16_t) is at `entry + 0x62`.
void mid_hook_unit_flag3d_dirty(anvil::Cpu& cpu) {
    if (!g_in_session || g_global_gen.load(std::memory_order_relaxed) <= 1u) return;
    const std::uintptr_t entry = cpu.rdi + cpu.rsi;
    if (entry < 0x10000) return;

    std::int16_t tag_idx = -1;
    if (!edg::core::safe_read(entry + 0x62, tag_idx)) return;
    if (tag_idx < 0 || static_cast<std::size_t>(tag_idx) >= kMaxTagSlots) return;

    const std::uint32_t cur_gen = g_tag_gen[static_cast<std::size_t>(tag_idx)].load(std::memory_order_acquire);
    auto& seen = g_unit_flag_entity_gen[entry];
    if (seen != cur_gen) {
        seen = cur_gen;
        const std::int32_t invalid_state = -1;
        edg::core::safe_write(entry + 0xBC, invalid_state);
    }
}

// 3D map/capital flag dirty hook at 0x13F87E2 (`xor dil, dil; cmp dword ptr [r14 + 0x10], r8d`).
// Entry pointer is `r14`; `CProvince*` is at `r14 + 0x60`; owner tag_index (int16_t) is at `prov + 0x46C`.
void mid_hook_map_flag3d_dirty(anvil::Cpu& cpu) {
    if (!g_in_session || g_global_gen.load(std::memory_order_relaxed) <= 1u) return;
    const std::uintptr_t entry = cpu.r14;
    if (entry < 0x10000) return;

    std::uintptr_t prov = 0;
    if (!edg::core::safe_read(entry + 0x60, prov) || prov < 0x10000) return;

    std::int16_t tag_idx = -1;
    if (!edg::core::safe_read(prov + edg::core::g_layout.province_owner + 4, tag_idx)) return;
    if (tag_idx < 0 || static_cast<std::size_t>(tag_idx) >= kMaxTagSlots) return;

    const std::uint32_t cur_gen = g_tag_gen[static_cast<std::size_t>(tag_idx)].load(std::memory_order_acquire);
    auto& seen = g_map_flag_entity_gen[entry];
    if (seen != cur_gen) {
        seen = cur_gen;
        const std::int32_t invalid_state = -1;
        edg::core::safe_write(entry + 0x10, invalid_state);
    }
}

void bind_services() {
    g_game = static_cast<const AnvilGameService*>(
        g_host.c_api().get_service(g_host.self(), ANVIL_GAME_SERVICE, ANVIL_GAME_SERVICE_VERSION));
    g_world = static_cast<const AnvilGameWorldService*>(
        g_host.c_api().get_service(g_host.self(), ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION));
    g_triggers = static_cast<const AnvilScriptTriggersService*>(
        g_host.c_api().get_service(g_host.self(), ANVIL_SCRIPT_TRIGGERS_SERVICE, ANVIL_SCRIPT_TRIGGERS_SERVICE_VERSION));

    if (g_game != nullptr && g_game->ready() != 0) {
        g_game_ready = true;
        ensure_triggers_compiled();
    }
    if (g_triggers == nullptr) {
        g_host.warn("edg_dynamic_flags: anvil-script.triggers v1 unavailable (requires Anvil >= 1.29)");
    }
}

}  // namespace

bool init(edg::core::ModuleContext& ctx) {
    auto mod = ctx.open_module("edg_dynamic_flags");
    if (!mod) return false;
    g_host = *mod;

    g_add_texture = g_host.function(sym::texture_handler_add_texture);
    g_image_load_mem = g_host.function(sym::image_load_from_memory);
    g_stex_dtor = g_host.function(sym::stex_data_dtor);

    const std::uintptr_t base = edg::core::g_layout.image_base;
    if (base != 0) {
        std::uint64_t rva = 0;
        if (g_host.c_api().symbol_value(g_host.self(), sym::gfx_create_texture_ref.id, "gfx_create_slot", &rva) == ANVIL_OK &&
            rva != 0) {
            g_gfx_create_slot = base + static_cast<std::uintptr_t>(rva);
        }
        rva = 0;
        if (g_host.c_api().symbol_value(g_host.self(), sym::gfx_release_texture_ref.id, "gfx_release_slot", &rva) == ANVIL_OK &&
            rva != 0) {
            g_gfx_release_slot = base + static_cast<std::uintptr_t>(rva);
        }
    }

    // 1. Flag atlas initialization & teardown hooks
    g_host.hook(g_hook_init_flags, sym::eu3graphics_init_flags, &detour_init_flags);
    g_host.hook(g_hook_clear_flags, sym::flag_texture_map_clear, &detour_clear_flags);

    // 2. Pure-rendering revolutionary / custom flag override call sites
    g_host.redirect(g_hook_shield_rev_a, sym::shield_render_rev_call_a, &detour_shield_rev_a);
    g_host.redirect(g_hook_shield_rev_b, sym::shield_render_rev_call_b, &detour_shield_rev_b);
    g_host.redirect(g_hook_shield_custom_a, sym::shield_render_custom_call_a, &detour_shield_custom_a);
    g_host.redirect(g_hook_shield_custom_b, sym::shield_render_custom_call_b, &detour_shield_custom_b);
    g_host.redirect(g_hook_bind_rev, sym::shield_bind_rev_call, &detour_bind_rev);
    g_host.redirect(g_hook_bind_custom, sym::shield_bind_custom_call, &detour_bind_custom);
    g_host.redirect(g_hook_map_rev_a, sym::map_shield_rev_call_a, &detour_map_rev_a);
    g_host.redirect(g_hook_map_rev_b, sym::map_shield_rev_call_b, &detour_map_rev_b);
    g_host.redirect(g_hook_map_custom, sym::map_shield_custom_call, &detour_map_custom);
    g_host.redirect(g_hook_flag3d_rev, sym::flag3d_rev_call, &detour_flag3d_rev);

    // 3. 3D army/navy & map/capital flag refresh triggers
    g_host.mid_hook(sym::unit_flag3d_dirty_site, &mid_hook_unit_flag3d_dirty).release();
    g_host.mid_hook(sym::map_flag3d_dirty_site, &mid_hook_map_flag3d_dirty).release();

    // 4. Anvil lifecycle & game session subscriptions
    g_host.subscribe(ANVIL_EVENT_PLUGINS_LOADED, []() { bind_services(); });

    g_host.subscribe(ANVIL_GAME_EVENT_READY, []() {
        g_game_ready = true;
        if (g_game == nullptr || g_triggers == nullptr) bind_services();
        ensure_triggers_compiled();
    });

    g_host.subscribe(ANVIL_GAME_EVENT_SESSION, [](const void* payload) {
        if (payload == nullptr) return;
        const auto* sess = static_cast<const AnvilGameSession*>(payload);
        if (sess->change == ANVIL_GAME_SESSION_STARTED) {
            restore_all_countries_to_baseline();
            g_in_session = true;
            g_needs_full_sync = true;
            g_debug_log_budget = 64;
        } else if (sess->change == ANVIL_GAME_SESSION_ENDED) {
            g_in_session = false;
            g_needs_full_sync = false;
            restore_all_countries_to_baseline();
        }
    });

    g_host.subscribe(ANVIL_GAME_EVENT_FRAME, [](const void* payload) {
        on_frame(static_cast<const AnvilGameFrame*>(payload));
    });

    g_host.subscribe(ANVIL_EVENT_SUSPENDED, []() {
        g_suspended.store(true, std::memory_order_release);
        restore_all_countries_to_baseline();
    });

    g_host.subscribe(ANVIL_EVENT_RESUMED, []() {
        g_suspended.store(false, std::memory_order_release);
        if (g_in_session) g_needs_full_sync = true;
    });

    return true;
}

}  // namespace edg::dynamic_flags

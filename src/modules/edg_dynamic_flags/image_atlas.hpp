#pragma once

// Pure C++20 flag atlas packing utilities built on shared `core/image_codec.hpp`.
// Zero Anvil / Windows dependencies for full unit-testability.

#include "core/image_codec.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace edg::dynamic_flags {

using edg::core::ImageRgba;
using edg::core::decode_dds;
using edg::core::decode_tga;
using edg::core::resize_rgba_bilinear;

inline bool decode_flag_image(const std::uint8_t* data, std::size_t size, ImageRgba& out, std::string& err) {
    return edg::core::decode_image(data, size, out, err);
}

inline int next_pow2_at_least(int n) noexcept {
    int p = 1;
    while (p < n && p < 4096) p <<= 1;
    return p;
}

// Packs up to `tile_cols * tile_rows` tiles (each resized to `flag_w x flag_h`) into an
// uncompressed 32-bit BGRA TGA byte buffer with top-left origin (`descriptor = 0x28`),
// matching EU4's UV layout: row 0 at top (`v = row / tile_rows`), col 0 at left (`u = col / tile_cols`).
inline std::vector<std::uint8_t> pack_atlas_page_tga(const std::vector<ImageRgba>& tiles,
                                                     std::size_t offset,
                                                     std::size_t count,
                                                     int flag_w,
                                                     int flag_h,
                                                     int tile_cols,
                                                     int tile_rows) {
    const int atlas_w = tile_cols * flag_w;
    const int atlas_h = tile_rows * flag_h;
    if (atlas_w <= 0 || atlas_h <= 0 || atlas_w > 4096 || atlas_h > 4096) return {};

    const std::size_t pixel_bytes = static_cast<std::size_t>(atlas_w) * static_cast<std::size_t>(atlas_h) * 4u;
    std::vector<std::uint8_t> tga(18u + pixel_bytes, 0u);

    // 18-byte TGA header: uncompressed true-color (type 2), 32bpp BGRA, top-left origin.
    tga[2] = 2u;
    tga[12] = static_cast<std::uint8_t>(atlas_w & 0xFF);
    tga[13] = static_cast<std::uint8_t>((atlas_w >> 8) & 0xFF);
    tga[14] = static_cast<std::uint8_t>(atlas_h & 0xFF);
    tga[15] = static_cast<std::uint8_t>((atlas_h >> 8) & 0xFF);
    tga[16] = 32u;
    tga[17] = 0x28u;  // bit 5 = top-left origin, bits 0..3 = 8-bit alpha

    std::uint8_t* dst_base = tga.data() + 18u;
    const std::size_t max_tiles = static_cast<std::size_t>(tile_cols) * static_cast<std::size_t>(tile_rows);
    const std::size_t n = std::min(count, max_tiles);

    for (std::size_t local = 0; local < n; ++local) {
        if (offset + local >= tiles.size()) break;
        const ImageRgba& raw_tile = tiles[offset + local];
        if (!raw_tile.valid()) continue;
        const ImageRgba resized = (raw_tile.width == flag_w && raw_tile.height == flag_h)
                                      ? raw_tile
                                      : resize_rgba_bilinear(raw_tile, flag_w, flag_h);

        const int row = static_cast<int>(local) / tile_cols;
        const int col = static_cast<int>(local) % tile_cols;
        const int dst_x0 = col * flag_w;
        const int dst_y0 = row * flag_h;

        for (int y = 0; y < flag_h; ++y) {
            const std::uint8_t* src_row = resized.pixels.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(flag_w) * 4u;
            std::uint8_t* dst_row =
                dst_base + (static_cast<std::size_t>(dst_y0 + y) * static_cast<std::size_t>(atlas_w) + static_cast<std::size_t>(dst_x0)) * 4u;
            for (int x = 0; x < flag_w; ++x) {
                dst_row[x * 4 + 0] = src_row[x * 4 + 2];  // B
                dst_row[x * 4 + 1] = src_row[x * 4 + 1];  // G
                dst_row[x * 4 + 2] = src_row[x * 4 + 0];  // R
                dst_row[x * 4 + 3] = src_row[x * 4 + 3];  // A
            }
        }
    }
    return tga;
}

}  // namespace edg::dynamic_flags

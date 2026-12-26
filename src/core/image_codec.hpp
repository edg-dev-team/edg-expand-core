#pragma once

// Pure C++20 EU4 image codec (TGA uncompressed/RLE 24/32-bit + DDS DXT1/DXT3/DXT5
// and uncompressed 24/32-bit RGB(A)) and bilinear resizer.
// Zero Anvil / Windows dependencies so unit tests can include this directly.
// Shared across `edg_dynamic_flags` and `edg_macro_actions`.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace edg::core {

struct ImageRgba {
    int width = 0;
    int height = 0;
    // Top-to-bottom, left-to-right, 4 bytes per pixel (R, G, B, A).
    std::vector<std::uint8_t> pixels;

    bool valid() const noexcept {
        return width > 0 && height > 0 &&
               pixels.size() == static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;
    }
};

namespace image_detail {

inline std::uint16_t read_u16_le(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>(p[0] | (static_cast<std::uint16_t>(p[1]) << 8));
}

inline std::uint32_t read_u32_le(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

inline void decode_rgb565(std::uint16_t c, std::uint8_t& r, std::uint8_t& g, std::uint8_t& b) noexcept {
    const std::uint32_t r5 = (c >> 11) & 0x1Fu;
    const std::uint32_t g6 = (c >> 5) & 0x3Fu;
    const std::uint32_t b5 = c & 0x1Fu;
    r = static_cast<std::uint8_t>((r5 << 3) | (r5 >> 2));
    g = static_cast<std::uint8_t>((g6 << 2) | (g6 >> 4));
    b = static_cast<std::uint8_t>((b5 << 3) | (b5 >> 2));
}

inline int shift_from_mask(std::uint32_t mask) noexcept {
    if (mask == 0) return 0;
    int shift = 0;
    while ((mask & 1u) == 0u) {
        mask >>= 1u;
        ++shift;
    }
    return shift;
}

inline std::uint8_t extract_masked_channel(std::uint32_t px, std::uint32_t mask) noexcept {
    if (mask == 0) return 255;
    const int shift = shift_from_mask(mask);
    const std::uint32_t max_val = mask >> shift;
    if (max_val == 0) return 255;
    const std::uint32_t v = (px & mask) >> shift;
    if (max_val == 255u) return static_cast<std::uint8_t>(v);
    return static_cast<std::uint8_t>((v * 255u + max_val / 2u) / max_val);
}

inline void decode_dxt_color_block(const std::uint8_t* block,
                                   bool dxt1_alpha,
                                   std::uint8_t out_rgba[16][4]) noexcept {
    const std::uint16_t c0 = read_u16_le(block + 0);
    const std::uint16_t c1 = read_u16_le(block + 2);
    std::uint8_t pal[4][4]{};
    decode_rgb565(c0, pal[0][0], pal[0][1], pal[0][2]);
    pal[0][3] = 255;
    decode_rgb565(c1, pal[1][0], pal[1][1], pal[1][2]);
    pal[1][3] = 255;

    if (!dxt1_alpha || c0 > c1) {
        for (int k = 0; k < 3; ++k) {
            pal[2][k] = static_cast<std::uint8_t>((2 * pal[0][k] + pal[1][k] + 1) / 3);
            pal[3][k] = static_cast<std::uint8_t>((pal[0][k] + 2 * pal[1][k] + 1) / 3);
        }
        pal[2][3] = 255;
        pal[3][3] = 255;
    } else {
        for (int k = 0; k < 3; ++k) {
            pal[2][k] = static_cast<std::uint8_t>((pal[0][k] + pal[1][k]) / 2);
            pal[3][k] = 0;
        }
        pal[2][3] = 255;
        pal[3][3] = 0;
    }

    const std::uint32_t bits = read_u32_le(block + 4);
    for (int i = 0; i < 16; ++i) {
        const std::uint32_t code = (bits >> (2 * i)) & 3u;
        out_rgba[i][0] = pal[code][0];
        out_rgba[i][1] = pal[code][1];
        out_rgba[i][2] = pal[code][2];
        out_rgba[i][3] = pal[code][3];
    }
}

inline void decode_dxt5_alpha_block(const std::uint8_t* block, std::uint8_t out_alpha[16]) noexcept {
    std::uint8_t a[8]{};
    a[0] = block[0];
    a[1] = block[1];
    if (a[0] > a[1]) {
        for (int i = 1; i <= 6; ++i) {
            a[i + 1] = static_cast<std::uint8_t>(((7 - i) * a[0] + i * a[1] + 3) / 7);
        }
    } else {
        for (int i = 1; i <= 4; ++i) {
            a[i + 1] = static_cast<std::uint8_t>(((5 - i) * a[0] + i * a[1] + 2) / 5);
        }
        a[6] = 0;
        a[7] = 255;
    }

    std::uint64_t bits = 0;
    for (int i = 0; i < 6; ++i) {
        bits |= static_cast<std::uint64_t>(block[2 + i]) << (8 * i);
    }
    for (int i = 0; i < 16; ++i) {
        const std::uint32_t code = static_cast<std::uint32_t>((bits >> (3 * i)) & 7u);
        out_alpha[i] = a[code];
    }
}

}  // namespace image_detail

// Decodes uncompressed (type 2) or RLE (type 10) 24/32-bit TGA into top-to-bottom RGBA8888.
inline bool decode_tga(const std::uint8_t* data, std::size_t size, ImageRgba& out, std::string& err) {
    out = {};
    if (data == nullptr || size < 18) {
        err = "TGA too small";
        return false;
    }

    const std::uint8_t id_len = data[0];
    const std::uint8_t color_map_type = data[1];
    const std::uint8_t image_type = data[2];
    const std::uint16_t cm_len = image_detail::read_u16_le(data + 5);
    const std::uint8_t cm_entry_bits = data[7];
    const int width = static_cast<int>(image_detail::read_u16_le(data + 12));
    const int height = static_cast<int>(image_detail::read_u16_le(data + 14));
    const std::uint8_t bpp = data[16];
    const std::uint8_t desc = data[17];

    if (color_map_type != 0 || (image_type != 2 && image_type != 10)) {
        err = "unsupported TGA image type (expected uncompressed or RLE true-color)";
        return false;
    }
    if (width <= 0 || height <= 0 || width > 4096 || height > 4096) {
        err = "invalid TGA dimensions";
        return false;
    }
    if (bpp != 24 && bpp != 32) {
        err = "unsupported TGA bit depth (expected 24 or 32)";
        return false;
    }

    const std::size_t cm_bytes =
        color_map_type == 0 ? 0u : static_cast<std::size_t>(cm_len) * ((static_cast<std::size_t>(cm_entry_bits) + 7u) / 8u);
    std::size_t off = 18u + id_len + cm_bytes;
    if (off >= size) {
        err = "truncated TGA header";
        return false;
    }

    const std::size_t bytes_per_px = bpp / 8u;
    const std::size_t total_px = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    std::vector<std::uint8_t> raw_rgba(total_px * 4u, 255u);

    auto read_px = [&](std::size_t px_index) -> bool {
        if (off + bytes_per_px > size) return false;
        const std::uint8_t b = data[off + 0];
        const std::uint8_t g = data[off + 1];
        const std::uint8_t r = data[off + 2];
        const std::uint8_t a = (bytes_per_px == 4u) ? data[off + 3] : 255u;
        off += bytes_per_px;
        raw_rgba[px_index * 4u + 0] = r;
        raw_rgba[px_index * 4u + 1] = g;
        raw_rgba[px_index * 4u + 2] = b;
        raw_rgba[px_index * 4u + 3] = a;
        return true;
    };

    if (image_type == 2) {
        for (std::size_t i = 0; i < total_px; ++i) {
            if (!read_px(i)) {
                err = "truncated uncompressed TGA pixel stream";
                return false;
            }
        }
    } else {
        std::size_t i = 0;
        while (i < total_px) {
            if (off >= size) {
                err = "truncated RLE TGA packet header";
                return false;
            }
            const std::uint8_t hdr = data[off++];
            const std::size_t count = static_cast<std::size_t>(hdr & 0x7Fu) + 1u;
            if (i + count > total_px) {
                err = "RLE TGA packet overflows image dimensions";
                return false;
            }
            if ((hdr & 0x80u) != 0u) {
                if (!read_px(i)) {
                    err = "truncated RLE TGA run pixel";
                    return false;
                }
                for (std::size_t k = 1; k < count; ++k) {
                    std::memcpy(&raw_rgba[(i + k) * 4u], &raw_rgba[i * 4u], 4u);
                }
                i += count;
            } else {
                for (std::size_t k = 0; k < count; ++k) {
                    if (!read_px(i + k)) {
                        err = "truncated RLE TGA raw packet";
                        return false;
                    }
                }
                i += count;
            }
        }
    }

    const bool top_origin = (desc & 0x20u) != 0u;
    const bool right_origin = (desc & 0x10u) != 0u;
    out.width = width;
    out.height = height;
    out.pixels.resize(total_px * 4u);

    for (int y = 0; y < height; ++y) {
        const int src_y = top_origin ? y : (height - 1 - y);
        for (int x = 0; x < width; ++x) {
            const int src_x = right_origin ? (width - 1 - x) : x;
            const std::size_t dst_i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4u;
            const std::size_t src_i = (static_cast<std::size_t>(src_y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(src_x)) * 4u;
            std::memcpy(&out.pixels[dst_i], &raw_rgba[src_i], 4u);
        }
    }
    return true;
}

// Decodes common DDS formats used by EU4 & mods: DXT1, DXT3, DXT5, and uncompressed 24/32-bit RGB(A).
inline bool decode_dds(const std::uint8_t* data, std::size_t size, ImageRgba& out, std::string& err) {
    out = {};
    if (data == nullptr || size < 128 || std::memcmp(data, "DDS ", 4) != 0) {
        err = "invalid DDS header";
        return false;
    }
    const std::uint32_t hdr_size = image_detail::read_u32_le(data + 4);
    if (hdr_size != 124) {
        err = "unexpected DDS header size";
        return false;
    }
    const int height = static_cast<int>(image_detail::read_u32_le(data + 12));
    const int width = static_cast<int>(image_detail::read_u32_le(data + 16));
    if (width <= 0 || height <= 0 || width > 4096 || height > 4096) {
        err = "invalid DDS dimensions";
        return false;
    }

    const std::uint32_t pf_flags = image_detail::read_u32_le(data + 80);
    const std::uint32_t fourcc = image_detail::read_u32_le(data + 84);
    const std::uint32_t rgb_bits = image_detail::read_u32_le(data + 88);
    const std::uint32_t r_mask = image_detail::read_u32_le(data + 92);
    const std::uint32_t g_mask = image_detail::read_u32_le(data + 96);
    const std::uint32_t b_mask = image_detail::read_u32_le(data + 100);
    const std::uint32_t a_mask = image_detail::read_u32_le(data + 104);

    const std::uint8_t* payload = data + 128;
    const std::size_t payload_size = size - 128;

    out.width = width;
    out.height = height;
    out.pixels.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u, 255u);

    constexpr std::uint32_t kDdpfFourCC = 0x4u;
    constexpr std::uint32_t kDdpfRgb = 0x40u;

    if ((pf_flags & kDdpfFourCC) != 0u) {
        const bool is_dxt1 = (fourcc == 0x31545844u);  // 'DXT1'
        const bool is_dxt3 = (fourcc == 0x33545844u);  // 'DXT3'
        const bool is_dxt5 = (fourcc == 0x35545844u);  // 'DXT5'
        if (!is_dxt1 && !is_dxt3 && !is_dxt5) {
            err = "unsupported DDS FourCC (supported: DXT1, DXT3, DXT5)";
            return false;
        }
        const int blocks_x = (width + 3) / 4;
        const int blocks_y = (height + 3) / 4;
        const std::size_t block_bytes = is_dxt1 ? 8u : 16u;
        const std::size_t need = static_cast<std::size_t>(blocks_x) * static_cast<std::size_t>(blocks_y) * block_bytes;
        if (payload_size < need) {
            err = "truncated DDS compressed payload";
            return false;
        }

        std::size_t off = 0;
        for (int by = 0; by < blocks_y; ++by) {
            for (int bx = 0; bx < blocks_x; ++bx) {
                const std::uint8_t* blk = payload + off;
                off += block_bytes;

                std::uint8_t rgba[16][4]{};
                if (is_dxt1) {
                    image_detail::decode_dxt_color_block(blk, true, rgba);
                } else {
                    image_detail::decode_dxt_color_block(blk + 8, false, rgba);
                    if (is_dxt3) {
                        for (int i = 0; i < 16; ++i) {
                            const std::uint8_t byte_val = blk[i / 2];
                            const std::uint8_t nib = (i & 1) == 0 ? (byte_val & 0x0Fu) : (byte_val >> 4);
                            rgba[i][3] = static_cast<std::uint8_t>((nib << 4) | nib);
                        }
                    } else {
                        std::uint8_t alphas[16]{};
                        image_detail::decode_dxt5_alpha_block(blk, alphas);
                        for (int i = 0; i < 16; ++i) rgba[i][3] = alphas[i];
                    }
                }

                for (int py = 0; py < 4; ++py) {
                    const int y = by * 4 + py;
                    if (y >= height) continue;
                    for (int px = 0; px < 4; ++px) {
                        const int x = bx * 4 + px;
                        if (x >= width) continue;
                        const std::size_t dst =
                            (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4u;
                        std::memcpy(&out.pixels[dst], rgba[py * 4 + px], 4u);
                    }
                }
            }
        }
        return true;
    }

    if ((pf_flags & kDdpfRgb) != 0u && (rgb_bits == 24u || rgb_bits == 32u)) {
        const std::size_t bpp = rgb_bits / 8u;
        const std::size_t total_px = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
        if (payload_size < total_px * bpp) {
            err = "truncated uncompressed DDS payload";
            return false;
        }
        for (std::size_t i = 0; i < total_px; ++i) {
            const std::uint8_t* p = payload + i * bpp;
            std::uint32_t px = static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
                               (static_cast<std::uint32_t>(p[2]) << 16);
            if (bpp == 4u) px |= static_cast<std::uint32_t>(p[3]) << 24;
            out.pixels[i * 4u + 0] = image_detail::extract_masked_channel(px, r_mask);
            out.pixels[i * 4u + 1] = image_detail::extract_masked_channel(px, g_mask);
            out.pixels[i * 4u + 2] = image_detail::extract_masked_channel(px, b_mask);
            out.pixels[i * 4u + 3] = (bpp == 4u && a_mask != 0u) ? image_detail::extract_masked_channel(px, a_mask) : 255u;
        }
        return true;
    }

    err = "unsupported uncompressed DDS pixel format";
    return false;
}

inline bool decode_image(const std::uint8_t* data, std::size_t size, ImageRgba& out, std::string& err) {
    if (data != nullptr && size >= 4 && std::memcmp(data, "DDS ", 4) == 0) {
        return decode_dds(data, size, out, err);
    }
    return decode_tga(data, size, out, err);
}

inline ImageRgba resize_rgba_bilinear(const ImageRgba& src, int dst_w, int dst_h) {
    if (!src.valid() || dst_w <= 0 || dst_h <= 0) return {};
    if (src.width == dst_w && src.height == dst_h) return src;

    ImageRgba dst{};
    dst.width = dst_w;
    dst.height = dst_h;
    dst.pixels.resize(static_cast<std::size_t>(dst_w) * static_cast<std::size_t>(dst_h) * 4u);

    const float scale_x = static_cast<float>(src.width) / static_cast<float>(dst_w);
    const float scale_y = static_cast<float>(src.height) / static_cast<float>(dst_h);

    for (int y = 0; y < dst_h; ++y) {
        const float fy = (static_cast<float>(y) + 0.5f) * scale_y - 0.5f;
        const int y0 = std::clamp(static_cast<int>(std::floor(fy)), 0, src.height - 1);
        const int y1 = std::min(y0 + 1, src.height - 1);
        const float wy = std::clamp(fy - static_cast<float>(y0), 0.0f, 1.0f);

        for (int x = 0; x < dst_w; ++x) {
            const float fx = (static_cast<float>(x) + 0.5f) * scale_x - 0.5f;
            const int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, src.width - 1);
            const int x1 = std::min(x0 + 1, src.width - 1);
            const float wx = std::clamp(fx - static_cast<float>(x0), 0.0f, 1.0f);

            const std::size_t i00 = (static_cast<std::size_t>(y0) * static_cast<std::size_t>(src.width) + static_cast<std::size_t>(x0)) * 4u;
            const std::size_t i10 = (static_cast<std::size_t>(y0) * static_cast<std::size_t>(src.width) + static_cast<std::size_t>(x1)) * 4u;
            const std::size_t i01 = (static_cast<std::size_t>(y1) * static_cast<std::size_t>(src.width) + static_cast<std::size_t>(x0)) * 4u;
            const std::size_t i11 = (static_cast<std::size_t>(y1) * static_cast<std::size_t>(src.width) + static_cast<std::size_t>(x1)) * 4u;

            const std::size_t dst_i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(dst_w) + static_cast<std::size_t>(x)) * 4u;
            for (int c = 0; c < 4; ++c) {
                const float top = static_cast<float>(src.pixels[i00 + c]) * (1.0f - wx) +
                                  static_cast<float>(src.pixels[i10 + c]) * wx;
                const float bot = static_cast<float>(src.pixels[i01 + c]) * (1.0f - wx) +
                                  static_cast<float>(src.pixels[i11 + c]) * wx;
                const float v = top * (1.0f - wy) + bot * wy;
                dst.pixels[dst_i + c] = static_cast<std::uint8_t>(std::clamp(std::lround(v), 0L, 255L));
            }
        }
    }
    return dst;
}

}  // namespace edg::core

#include "modules/edg_dynamic_flags/image_atlas.hpp"
#include "modules/edg_dynamic_flags/rule_parser.hpp"
#include "modules/edg_dynamic_flags/rule_state.hpp"

#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

using namespace edg::dynamic_flags;

namespace {

std::vector<std::uint8_t> make_uncompressed_tga(int w, int h, int bpp, bool top_left,
                                                const std::vector<std::uint8_t>& rgba_top_down) {
    const int bytes_per_px = bpp / 8;
    std::vector<std::uint8_t> buf(18u + static_cast<std::size_t>(w * h * bytes_per_px), 0u);
    buf[2] = 2u;
    buf[12] = static_cast<std::uint8_t>(w & 0xFF);
    buf[13] = static_cast<std::uint8_t>((w >> 8) & 0xFF);
    buf[14] = static_cast<std::uint8_t>(h & 0xFF);
    buf[15] = static_cast<std::uint8_t>((h >> 8) & 0xFF);
    buf[16] = static_cast<std::uint8_t>(bpp);
    buf[17] = static_cast<std::uint8_t>((top_left ? 0x20u : 0x00u) | (bpp == 32 ? 8u : 0u));

    std::uint8_t* dst = buf.data() + 18u;
    for (int row = 0; row < h; ++row) {
        const int src_y = top_left ? row : (h - 1 - row);
        for (int x = 0; x < w; ++x) {
            const std::size_t si = static_cast<std::size_t>((src_y * w + x) * 4);
            const std::size_t di = static_cast<std::size_t>((row * w + x) * bytes_per_px);
            dst[di + 0] = rgba_top_down[si + 2];  // B
            dst[di + 1] = rgba_top_down[si + 1];  // G
            dst[di + 2] = rgba_top_down[si + 0];  // R
            if (bytes_per_px == 4) dst[di + 3] = rgba_top_down[si + 3];
        }
    }
    return buf;
}

std::vector<std::uint8_t> make_solid_dxt1_dds(int w, int h, std::uint16_t rgb565) {
    const int bx = (w + 3) / 4;
    const int by = (h + 3) / 4;
    std::vector<std::uint8_t> buf(128u + static_cast<std::size_t>(bx * by * 8), 0u);
    std::memcpy(buf.data(), "DDS ", 4);
    auto put32 = [&](std::size_t off, std::uint32_t v) {
        buf[off + 0] = static_cast<std::uint8_t>(v & 0xFFu);
        buf[off + 1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
        buf[off + 2] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
        buf[off + 3] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
    };
    put32(4, 124);
    put32(12, static_cast<std::uint32_t>(h));
    put32(16, static_cast<std::uint32_t>(w));
    put32(80, 0x4u);         // DDPF_FOURCC
    put32(84, 0x31545844u);  // 'DXT1'

    for (int i = 0; i < bx * by; ++i) {
        std::uint8_t* blk = buf.data() + 128u + static_cast<std::size_t>(i * 8);
        blk[0] = static_cast<std::uint8_t>(rgb565 & 0xFFu);
        blk[1] = static_cast<std::uint8_t>((rgb565 >> 8) & 0xFFu);
        blk[2] = blk[0];
        blk[3] = blk[1];
        // all indices 0 -> color0
        blk[4] = blk[5] = blk[6] = blk[7] = 0;
    }
    return buf;
}

void test_rule_parser_and_override() {
    const std::string file1 =
        "\xEF\xBB\xBF"
        "# UTF-8 BOM + 中文注释测试\n"
        "edg_fra_empire = {\n"
        "    tags = { fra RFR }\n"
        "    flag = \"fra_empire\"\n"
        "    priority = 200\n"
        "    override_revolutionary = yes\n"
        "    future_overlay = { x = 1 }\n"
        "    trigger = {\n"
        "        # 这里有中文注释，必须被剥离保证纯 ASCII\n"
        "        government = monarchy\n"
        "        owns_core_province = 183\n"
        "    }\n"
        "}\n"
        "edg_global_rev = {\n"
        "    flag = \"gfx/flags/REB.tga\"\n"
        "    priority = 50\n"
        "    override_revolutionary = yes\n"
        "    trigger = { is_revolutionary = yes }\n"
        "}\n";

    std::vector<FlagRule> rules;
    std::vector<std::string> errors;
    std::uint32_t order = 1;
    const bool ok1 = parse_flag_rules_text(file1, "common/edg_dynamic_flags/01_fra.txt", rules, errors, order);
    assert(ok1);
    assert(errors.empty());
    assert(rules.size() == 2);
    assert(rules[0].id == "edg_fra_empire");
    assert(rules[0].tags.size() == 2 && rules[0].tags[0] == "FRA" && rules[0].tags[1] == "RFR");
    assert(rules[0].flag_path == "gfx/dynamic_flags/fra_empire.tga");
    assert(rules[0].priority == 200);
    assert(rules[0].override_revolutionary);
    assert(!rules[0].override_custom_flag);
    assert(is_trigger_ascii_valid(rules[0].trigger_text));
    assert(rules[0].trigger_text.find("government = monarchy") != std::string::npos);
    assert(rules[0].trigger_text.find("中文") == std::string::npos);
    assert(rules[1].tags.empty());
    assert(rules[1].flag_path == "gfx/flags/REB.tga");

    // Override same rule ID in later file
    const std::string file2 =
        "edg_fra_empire = {\n"
        "    tag = FRA\n"
        "    flag = \"fra_empire_v2.dds\"\n"
        "    priority = 300\n"
        "    override_revolutionary = no\n"
        "    trigger = { is_revolutionary = yes }\n"
        "}\n";
    const bool ok2 = parse_flag_rules_text(file2, "common/edg_dynamic_flags/02_override.txt", rules, errors, order);
    assert(ok2);
    assert(rules.size() == 2);
    assert(rules[0].flag_path == "gfx/dynamic_flags/fra_empire_v2.dds");
    assert(rules[0].priority == 300);
    assert(!rules[0].override_revolutionary);

    // Invalid rule reporting (missing trigger & non-ASCII inside trigger)
    const std::string bad =
        "bad_no_trig = { tag = FRA flag = \"x.tga\" }\n"
        "bad_non_ascii = { tag = FRA flag = \"x.tga\" trigger = { has_country_flag = 汉字 } }\n";
    const bool ok_bad = parse_flag_rules_text(bad, "bad.txt", rules, errors, order);
    assert(!ok_bad);
    assert(errors.size() == 2);
    assert(rules.size() == 2);
}

void test_image_codec_and_atlas_pack() {
    // 2x2 image: (0,0)=Red, (1,0)=Green, (0,1)=Blue, (1,1)=White
    const std::vector<std::uint8_t> px = {
        255, 0,   0,   255,  // (0,0)
        0,   255, 0,   255,  // (1,0)
        0,   0,   255, 255,  // (0,1)
        255, 255, 255, 128,  // (1,1)
    };

    // 1. Bottom-left 24-bit TGA
    const auto tga24 = make_uncompressed_tga(2, 2, 24, false, px);
    ImageRgba dec24{};
    std::string err;
    assert(decode_flag_image(tga24.data(), tga24.size(), dec24, err));
    assert(dec24.width == 2 && dec24.height == 2);
    assert(dec24.pixels[0] == 255 && dec24.pixels[1] == 0 && dec24.pixels[2] == 0 && dec24.pixels[3] == 255);
    assert(dec24.pixels[8] == 0 && dec24.pixels[9] == 0 && dec24.pixels[10] == 255);

    // 2. Top-left 32-bit TGA with alpha
    const auto tga32 = make_uncompressed_tga(2, 2, 32, true, px);
    ImageRgba dec32{};
    assert(decode_flag_image(tga32.data(), tga32.size(), dec32, err));
    assert(dec32.pixels[15] == 128);

    // 3. RLE 32-bit TGA (4 identical blue pixels)
    std::vector<std::uint8_t> rle(18 + 1 + 4, 0u);
    rle[2] = 10u;
    rle[12] = 2u;
    rle[14] = 2u;
    rle[16] = 32u;
    rle[17] = 0x28u;
    rle[18] = 0x80u | 3u;  // run of 4
    rle[19] = 200u;        // B
    rle[20] = 100u;        // G
    rle[21] = 50u;         // R
    rle[22] = 255u;        // A
    ImageRgba dec_rle{};
    assert(decode_flag_image(rle.data(), rle.size(), dec_rle, err));
    assert(dec_rle.width == 2 && dec_rle.height == 2);
    assert(dec_rle.pixels[0] == 50 && dec_rle.pixels[1] == 100 && dec_rle.pixels[2] == 200 && dec_rle.pixels[3] == 255);

    // 4. DXT1 DDS (pure red: rgb565 = 0xF800)
    const auto dds = make_solid_dxt1_dds(4, 4, 0xF800u);
    ImageRgba dec_dds{};
    assert(decode_flag_image(dds.data(), dds.size(), dec_dds, err));
    assert(dec_dds.width == 4 && dec_dds.height == 4);
    assert(dec_dds.pixels[0] == 255 && dec_dds.pixels[1] == 0 && dec_dds.pixels[2] == 0 && dec_dds.pixels[3] == 255);

    // 5. Atlas pack (2x2 grid of 4x4 flags -> 8x8 TGA) + round-trip verify
    ImageRgba tile_red = dec_dds;
    ImageRgba tile_blue = resize_rgba_bilinear(dec_rle, 4, 4);
    const std::vector<ImageRgba> tiles = {tile_red, tile_blue};
    const auto atlas_tga = pack_atlas_page_tga(tiles, 0, tiles.size(), 4, 4, 2, 1);
    ImageRgba atlas_dec{};
    assert(decode_tga(atlas_tga.data(), atlas_tga.size(), atlas_dec, err));
    assert(atlas_dec.width == 8 && atlas_dec.height == 4);
    // Tile 0 at (0,0) = red
    assert(atlas_dec.pixels[0] == 255 && atlas_dec.pixels[1] == 0 && atlas_dec.pixels[2] == 0);
    // Tile 1 at (4,0) = (50, 100, 200)
    const std::size_t off1 = 4u * 4u;
    assert(atlas_dec.pixels[off1 + 0] == 50 && atlas_dec.pixels[off1 + 1] == 100 && atlas_dec.pixels[off1 + 2] == 200);
}

void test_rule_index_and_state_store() {
    std::vector<FlagRule> raw;
    std::vector<std::string> errors;
    std::uint32_t order = 1;
    const std::string cfg =
        "r_low  = { tag = FRA flag = \"a.tga\" priority = 100 trigger = { is_revolutionary = yes } }\n"
        "r_high = { tag = FRA flag = \"b.tga\" priority = 500 override_revolutionary = yes trigger = { is_revolutionary = yes } }\n"
        "r_glob = { flag = \"c.tga\" priority = 250 trigger = { government = republic } }\n";
    assert(parse_flag_rules_text(cfg, "cfg.txt", raw, errors, order));

    RuleIndex idx;
    idx.build(raw);
    // Identical trigger text between r_low and r_high must deduplicate into 1 trigger slot.
    assert(idx.unique_triggers().size() == 2);

    std::vector<std::uint32_t> cand;
    idx.collect_candidates_for_tag("FRA", cand);
    assert(cand.size() == 3);
    assert(idx.rules()[cand[0]].id == "r_high");  // 500
    assert(idx.rules()[cand[1]].id == "r_glob");  // 250
    assert(idx.rules()[cand[2]].id == "r_low");   // 100

    idx.collect_candidates_for_tag("TUR", cand);
    assert(cand.size() == 1 && idx.rules()[cand[0]].id == "r_glob");

    // Assign atlas slots and verify state store transitions
    idx.rules_mut()[cand[0]].atlas_slot = 600;
    for (auto& r : idx.rules_mut()) {
        if (r.id == "r_high") r.atlas_slot = 777;
    }

    DynamicFlagStateStore store;
    store.init_from_baseline({10, 11, 12}, {1, 1, 0});

    // Activate r_high on tag_index 2 (even though orig_has_flag was 0)
    const IndexedRule* r_high = nullptr;
    std::uint32_t r_high_i = 0;
    for (std::uint32_t i = 0; i < idx.rules().size(); ++i) {
        if (idx.rules()[i].id == "r_high") {
            r_high = &idx.rules()[i];
            r_high_i = i;
        }
    }
    assert(r_high != nullptr);

    const auto c1 = store.apply_match(2, r_high, r_high_i);
    assert(c1.changed && c1.new_slot == 777 && c1.new_has_flag == 1 && c1.new_generation == 1);
    assert(store.should_override_revolutionary(2));
    assert(!store.should_override_custom_flag(2));

    // Re-applying identical match is a no-op (no spurious 3D rebuild)
    const auto c2 = store.apply_match(2, r_high, r_high_i);
    assert(!c2.changed);

    // Reset all restores baseline slot 12 and orig_has_flag 0
    const auto restored = store.reset_all();
    assert(restored.size() == 1 && restored[0] == 2);
    assert(!store.should_override_revolutionary(2));
    assert(store.get(2)->generation == 2);

    // RoundRobinBatcher wraps cleanly
    RoundRobinBatcher batcher;
    const std::vector<int> tags = {1, 2, 3, 4, 5};
    const auto b1 = batcher.next_batch(tags, 3);
    const auto b2 = batcher.next_batch(tags, 3);
    assert((b1 == std::vector<int>{1, 2, 3}));
    assert((b2 == std::vector<int>{4, 5, 1}));
}

}  // namespace

int main() {
    test_rule_parser_and_override();
    test_image_codec_and_atlas_pack();
    test_rule_index_and_state_store();
    std::cout << "All edg_dynamic_flags unit tests passed.\n";
    return 0;
}

// Item 191: cutout (alpha-tested) mip chains dilate the RGB of the clipped texels with the colour of
// the covered ones, so filtering never darkens leaf edges (dark halo), while alpha is unchanged.
#include "yunreal/asset/image_io.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>

namespace {

/// 64 x 64 leaf: a green disc (alpha 255) on a black, fully transparent background, plus a
/// one-texel stem line below it.
yr::asset::ImageRgba8 leaf_mask() {
    yr::asset::ImageRgba8 img{.width = 64, .height = 64, .pixels = std::vector<yr::u8>(64 * 64 * 4, 0)};
    for (yr::u32 y = 0; y < 64; ++y) {
        for (yr::u32 x = 0; x < 64; ++x) {
            const int dx = static_cast<int>(x) - 32;
            const int dy = static_cast<int>(y) - 24;
            const bool disc = dx * dx + dy * dy <= 14 * 14;
            const bool stem = x == 32 && y > 38 && y < 60;
            if (!disc && !stem) continue;
            yr::u8* p = &img.pixels[(y * 64u + x) * 4u];
            p[0] = 60;
            p[1] = 150;
            p[2] = 40;
            p[3] = 255;
        }
    }
    return img;
}

/// Darkest green value among the level's texels that pass the 0.5 alpha cutoff.
yr::u8 darkest_covered_green(const yr::asset::ImageRgba8& img) {
    yr::u8 g = 255;
    for (std::size_t i = 0; i + 3 < img.pixels.size(); i += 4) {
        if (img.pixels[i + 3] >= 128) g = std::min(g, img.pixels[i + 1]);
    }
    return g;
}

} // namespace

TEST_CASE("Cutout mip chains dilate leaf colour into the clipped texels", "[asset][image][mips][cutout]") {
    const auto base = leaf_mask();
    const auto chain = yr::asset::generate_mip_chain(base, true, {.dilate_cutout_rgb = true});
    const auto legacy = yr::asset::generate_mip_chain(base, true, {.dilate_cutout_rgb = false});
    REQUIRE(chain.size() == legacy.size());
    // Level 0: alpha untouched, covered texels untouched, background takes the leaf colour.
    for (std::size_t i = 0; i < base.pixels.size(); i += 4) {
        CHECK(chain[0].pixels[i + 3] == base.pixels[i + 3]);
        if (base.pixels[i + 3] == 255) {
            CHECK(chain[0].pixels[i + 1] == base.pixels[i + 1]);
        } else {
            CHECK(chain[0].pixels[i + 1] > 100); // was black
        }
    }
    // Every level keeps the same alpha as the legacy chain (coverage preservation unchanged) and
    // its covered texels stay leaf green, while the legacy chain darkens them toward black.
    for (std::size_t level = 1; level < 4; ++level) {
        INFO("level " << level);
        for (std::size_t i = 3; i < chain[level].pixels.size(); i += 4) {
            CHECK(chain[level].pixels[i] == legacy[level].pixels[i]);
        }
        CHECK(darkest_covered_green(chain[level]) >= 140);
        CHECK(darkest_covered_green(legacy[level]) < 120);
    }
    // The runtime default for alpha-tested materials is the dilated chain; the two-argument form
    // (opaque materials, offline tools) stays the plain chain.
    CHECK(yr::asset::mip_chain_defaults().dilate_cutout_rgb);
    CHECK(yr::asset::generate_mip_chain(base, true, yr::asset::mip_chain_defaults())[0].pixels == chain[0].pixels);
    const auto plain = yr::asset::generate_mip_chain(base, true);
    CHECK(plain[0].pixels == base.pixels);
    CHECK(plain[2].pixels == yr::asset::generate_mip_chain(base, true, yr::asset::kPlainMipChain)[2].pixels);
}

TEST_CASE("Opaque, soft-alpha and linear images keep their RGB", "[asset][image][mips][cutout]") {
    yr::asset::ImageRgba8 soft{.width = 8, .height = 8, .pixels = std::vector<yr::u8>(8 * 8 * 4, 0)};
    for (std::size_t i = 0; i < soft.pixels.size(); i += 4) {
        soft.pixels[i + 3] = static_cast<yr::u8>((i / 4) * 4); // gradient alpha (smoke, blend)
    }
    const yr::asset::MipChainOptions cutout{};
    CHECK(yr::asset::generate_mip_chain(soft, true, cutout)[0].pixels == soft.pixels);
    yr::asset::ImageRgba8 opaque{.width = 4, .height = 4, .pixels = std::vector<yr::u8>(4 * 4 * 4, 255)};
    opaque.pixels[0] = 0;
    CHECK(yr::asset::generate_mip_chain(opaque, true, cutout)[0].pixels == opaque.pixels);
    // Linear maps (normal, ORM) keep their RGB even with a cutout-looking alpha channel.
    const auto leaf = leaf_mask();
    CHECK(yr::asset::generate_mip_chain(leaf, false, cutout)[0].pixels == leaf.pixels);
}

TEST_CASE("Cutout mip chains keep thin stems at >= half coverage up to mip 3", "[asset][image][mips][cutout]") {
    const auto base = leaf_mask(); // one-texel stem at x = 32, y 39..59
    const auto on = yr::asset::generate_mip_chain(base, true, {.thin_coverage_levels = 3});
    const auto off = yr::asset::generate_mip_chain(base, true, {.thin_coverage_levels = 0});
    const auto stem_alpha = [](const yr::asset::ImageRgba8& img, yr::u32 level) {
        const yr::u32 x = 32u >> level;
        const yr::u32 y = 52u >> level; // below the disc at every level up to 3
        return img.pixels[(y * img.width + x) * 4u + 3u];
    };
    for (yr::u32 level = 1; level <= 3; ++level) {
        INFO("level " << level);
        CHECK(stem_alpha(on[level], level) >= 128);
        CHECK(stem_alpha(on[level], level) >= stem_alpha(off[level], level));
    }
    CHECK(stem_alpha(off[3], 3) < 128); // box filter: 1/8 of the footprint
    // Empty texels stay empty and the disc interior stays opaque.
    CHECK(on[2].pixels[(1u * on[2].width + 1u) * 4u + 3u] == 0);
    CHECK(on[2].pixels[(6u * on[2].width + 8u) * 4u + 3u] == 255);
}

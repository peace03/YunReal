// Near-field macro tint over the SVT macro albedo: the tint follows the macro (AO included), reads
// the page of its texel-floor mip, and the depth feedback requests that page.
#include "terrain_vt_test_helpers.hpp"

#include <cmath>
#include <set>

using namespace yr;
using namespace yr::pbr_test;
using namespace yr::terrain_test;
using namespace yr::terrain_vt_test;

namespace {

/// Solid 4 x 4 x 2 layer arrays (single mip: the tile average is that color).
struct SolidLayers {
    rhi::IRhiDevice* device = nullptr;
    std::vector<rhi::TextureHandle> list;

    rhi::TextureHandle make(Rgba c) {
        auto tex = device->create_texture({.width = 4, .height = 4, .format = rhi::Format::RGBA8_UNORM,
                                           .debug_name = "test_tint_layers", .array_size = 2});
        REQUIRE(tex.has_value());
        std::vector<u8> texels(4u * 4u * 4u);
        for (usize i = 0; i < texels.size(); ++i) texels[i] = c[i % 4u];
        for (u32 s = 0; s < 2u; ++s) REQUIRE(device->upload_texture_slice(*tex, texels, 0, s).has_value());
        list.push_back(*tex);
        return *tex;
    }

    /// Layer 0: albedo (200, 100, 50), occlusion 0.5 (AO fold 0.75), no cliff layer.
    void apply(render::PbrTerrainData& d) {
        d.layer_count = 1;
        d.cliff_layer = 7;
        d.layer_albedo_height = make({200, 100, 50, 128});
        d.layer_normal = make({128, 128, 255, 255});
        d.layer_orm = make({128, 230, 0, 255});
    }

    ~SolidLayers() {
        if (!device) return;
        device->wait_idle();
        for (const auto t : list) device->destroy_texture(t);
    }
};

bool close(Rgba a, Rgba b) {
    INFO(int(a[0]) << "," << int(a[1]) << "," << int(a[2]) << " vs " << int(b[0]) << "," << int(b[1]) << ","
                   << int(b[2]));
    return std::abs(a[0] - b[0]) <= 3 && std::abs(a[1] - b[1]) <= 3 && std::abs(a[2] - b[2]) <= 3;
}

// 255 m terrain, 32 pages of 128 px: 16.06 texels/m, so a 0.75 m floor is 12 texels -> mip 4.
constexpr f32 kBlurMip4 = 0.75f;

} // namespace

TEST_CASE("Terrain macro tint reads the SVT macro albedo", "[pbr][terrain][vt][tint][vulkan]") {
    TerrainRig rig;
    if (!rig.init(false, kSamples, 1.0f, Vec3(0.0f), [](f32, f32) { return 0.0f; })) return;
    VtRig vt;
    vt.init(*rig.device, 32, 2);
    vt.upload_page(0, [](u32, u32) { return Rgba{60, 180, 90, 255}; });
    vt.resident[{5, 0, 0}] = 0;
    vt.commit();
    SolidLayers layers{rig.device.get()};
    auto d = vt_terrain(rig, vt);
    layers.apply(d);
    const auto cam = camera_at(Vec3(128.0f, 6.0f, 128.0f), Vec3(128.0f, 0.0f, 98.0f), rig.width, rig.height);
    const auto near_px = [&](f32 strength, f32 blur) {
        d.macro_tint_strength = strength;
        d.macro_tint_blur_m = blur;
        rig.pbr.set_terrain(d);
        return read_rgba8(render_albedo(rig, cam), rig.width, rig.width / 2u, rig.height - 2u);
    };
    CHECK(close(near_px(0.0f, 0.0f), {150, 75, 38, 255}));  // off: the layer color with its AO
    CHECK(close(near_px(1.0f, 0.0f), {60, 180, 90, 255}));  // full: averages to the macro, AO included
    CHECK(close(near_px(1.0f, 16.0f), {60, 180, 90, 255})); // coarser macro mip, same solid color
    CHECK(close(near_px(0.5f, 0.0f), {105, 128, 64, 255})); // AO'd layer * lerp(1, macro / AO'd layer, 0.5)
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Terrain macro tint blur reads the SVT page of its floor mip", "[pbr][terrain][vt][tint][vulkan]") {
    TerrainRig rig;
    if (!rig.init(false, kSamples, 1.0f, Vec3(0.0f), [](f32, f32) { return 0.0f; })) return;
    VtRig vt;
    vt.init(*rig.device, 32, 21); // root (mip 5), all of mip 4 (2 x 2) and mip 3 (4 x 4) resident
    constexpr Rgba kRoot{40, 40, 200, 255}, kMip4{60, 180, 90, 255}, kMip3{180, 60, 90, 255};
    u32 slice = 0;
    for (const auto& [mip, color] : {std::pair{5u, kRoot}, std::pair{4u, kMip4}, std::pair{3u, kMip3}}) {
        for (u32 y = 0; y < (32u >> mip); ++y) {
            for (u32 x = 0; x < (32u >> mip); ++x) {
                vt.upload_page(slice, [c = color](u32, u32) { return c; });
                vt.resident[{mip, x, y}] = slice++;
            }
        }
    }
    vt.commit();
    SolidLayers layers{rig.device.get()};
    auto d = vt_terrain(rig, vt);
    layers.apply(d);
    d.macro_tint_strength = 1.0f;
    const auto cam = camera_at(Vec3(128.0f, 6.0f, 128.0f), Vec3(128.0f, 0.0f, 98.0f), rig.width, rig.height);
    const auto near_px = [&](f32 blur) {
        d.macro_tint_blur_m = blur;
        rig.pbr.set_terrain(d);
        return read_rgba8(render_albedo(rig, cam), rig.width, rig.width / 2u, rig.height - 2u);
    };
    CHECK(close(near_px(0.0f), kMip3));      // pixel mip 0 -> nearest resident ancestor (mip 3)
    CHECK(close(near_px(kBlurMip4), kMip4)); // the 0.75 m floor reads mip 4
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Terrain SVT feedback requests the macro tint floor mip pages", "[pbr][terrain][vt][tint][vulkan]") {
    TerrainRig rig;
    if (!rig.init(false, kSamples, 1.0f, Vec3(0.0f), [](f32, f32) { return 0.0f; })) return;
    VtRig vt;
    vt.init(*rig.device, 32, 2);
    vt.upload_page(0, [](u32, u32) { return Rgba{128, 128, 128, 255}; });
    vt.resident[{5, 0, 0}] = 0;
    vt.commit();
    auto d = vt_terrain(rig, vt);
    d.macro_tint_blur_m = kBlurMip4;
    // Top-down at 60 m: pixel mip 2 (see the feedback test in test_pbr_terrain_vt.cpp).
    const auto cam = camera_at(Vec3(100.0f, 60.0f, 140.0f), Vec3(100.0f, 0.0f, 140.0f), rig.width, rig.height);
    const auto mips_reported = [&](f32 strength) {
        d.macro_tint_strength = strength;
        rig.pbr.set_terrain(d);
        rig.gbuffer(cam);
        std::set<u32> mips;
        std::set<u32> mip4_pages;
        for (const u32 id : rig.pbr.take_terrain_vt_feedback(*rig.device)) {
            mips.insert(tvt::page_mip(id));
            if (tvt::page_mip(id) == 4u) mip4_pages.insert(id);
        }
        return std::pair{mips, mip4_pages};
    };
    CHECK(mips_reported(0.0f).first == std::set<u32>{2u}); // tint off: blur requests nothing extra
    const auto [mips, mip4] = mips_reported(1.0f);
    CHECK(mips == std::set<u32>{2u, 4u});
    // The view spans world x 38-162, z 105-175: mip 4 pages (127.5 m) x 0-1, z 0-1.
    CHECK(mip4 == std::set<u32>{tvt::pack_page_id(4, 0, 0), tvt::pack_page_id(4, 1, 0), tvt::pack_page_id(4, 0, 1),
                                tvt::pack_page_id(4, 1, 1)});
    CHECK(rig.device->validation_error_count() == 0u);
}

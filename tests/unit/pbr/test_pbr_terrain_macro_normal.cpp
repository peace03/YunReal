// Terrain macro normal and steep-slope detail: the macro detail normal tilts the heightmap normal at
// every distance and identically with the SVT macro albedo; the steep detail adds cliff relief past
// the detail fade and fades to the plain normal once its tiles shrink below a few pixels. Both off
// leave the G-Buffer bit for bit unchanged.
#include "terrain_vt_test_helpers.hpp"

#include "yunreal/asset/image_io.hpp"

#include <cmath>

using namespace yr;
using namespace yr::pbr_test;
using namespace yr::terrain_test;
using namespace yr::terrain_vt_test;

namespace {

struct TestTextures {
    rhi::IRhiDevice* device = nullptr;
    std::vector<rhi::TextureHandle> list;

    /// RGBA8_UNORM with a full box-filtered mip chain (like the runtime's terrain textures).
    rhi::TextureHandle make(u32 res, u32 slices, const std::function<Rgba(u32, u32, u32)>& fn) {
        std::vector<std::vector<asset::ImageRgba8>> mips;
        for (u32 s = 0; s < slices; ++s) {
            asset::ImageRgba8 img{.width = res, .height = res};
            img.pixels.resize(static_cast<usize>(res) * res * 4u);
            for (u32 y = 0; y < res; ++y) {
                for (u32 x = 0; x < res; ++x) {
                    const Rgba c = fn(s, x, y);
                    std::copy(c.begin(), c.end(), img.pixels.begin() + (static_cast<usize>(y) * res + x) * 4u);
                }
            }
            mips.push_back(asset::generate_mip_chain(img, false));
        }
        auto tex = device->create_texture({.width = res, .height = res, .mip_levels = static_cast<u32>(mips[0].size()),
                                           .format = rhi::Format::RGBA8_UNORM, .debug_name = "test_macro_normal",
                                           .array_size = slices});
        REQUIRE(tex.has_value());
        for (u32 s = 0; s < slices; ++s) {
            for (u32 level = 0; level < mips[s].size(); ++level) {
                REQUIRE(device->upload_texture_slice(*tex, mips[s][level].pixels, level, s).has_value());
            }
        }
        list.push_back(*tex);
        return *tex;
    }

    rhi::TextureHandle solid(u32 slices, Rgba c) {
        return make(4, slices, [c](u32, u32, u32) { return c; });
    }

    ~TestTextures() {
        if (!device) return;
        device->wait_idle();
        for (const auto t : list) device->destroy_texture(t);
    }
};

struct Gbuffer {
    std::vector<u8> albedo, normal, rm;
};

Gbuffer draw(TerrainRig& rig, const render::PbrTerrainData& t, const render::PbrCameraData& cam) {
    rig.pbr.set_terrain(t);
    rig.gbuffer(cam);
    Gbuffer g;
    for (auto [dst, src] : {std::pair{&g.albedo, rig.bundle.targets.albedo}, std::pair{&g.normal, rig.bundle.targets.normal},
                            std::pair{&g.rm, rig.bundle.targets.roughness_metallic}}) {
        auto bytes = rig.device->readback_texture(src);
        REQUIRE(bytes.has_value());
        *dst = std::move(*bytes);
    }
    return g;
}

Vec3 normal_at(const Gbuffer& g, u32 width, u32 x, u32 y) {
    const auto n = read_rgba16f(g.normal, width, x, y);
    return Vec3(n[0], n[1], n[2]);
}

bool near_vec(Vec3 a, Vec3 b, f32 tol) {
    INFO("(" << a.x << ", " << a.y << ", " << a.z << ") vs (" << b.x << ", " << b.y << ", " << b.z << ")");
    return glm::length(a - b) <= tol;
}

} // namespace

TEST_CASE("Terrain macro normal shades near and far alike, direct and SVT", "[pbr][terrain][macro_normal][vulkan]") {
    TerrainRig rig;
    if (!rig.init(false, kSamples, 1.0f, Vec3(0.0f), [](f32, f32) { return 0.0f; })) return;
    TestTextures tx{rig.device.get()};
    auto t = terrain_data(rig.heights, kSamples, kSamples, 1.0f, Vec3(0.0f));
    t.layer_count = 1;
    t.cliff_layer = 7;
    t.detail_fade_start_m = 30.0f;
    t.detail_fade_end_m = 60.0f;
    t.layer_albedo_height = tx.solid(2, {200, 100, 50, 128});
    t.layer_normal = tx.solid(2, {128, 128, 255, 255});
    t.layer_orm = tx.solid(2, {255, 230, 0, 255});
    t.macro_albedo = tx.solid(1, {60, 180, 90, 255});
    // Low oblique view: the bottom row is layered (< 30 m), the farthest covered row macro only.
    const auto cam = camera_at(Vec3(128.0f, 6.0f, 128.0f), Vec3(128.0f, 0.0f, 98.0f), rig.width, rig.height);
    const u32 cx = rig.width / 2u;
    const auto far_row = [&](const Gbuffer& g) {
        for (u32 y = 0; y < rig.height; ++y) {
            if (read_rgba8(g.albedo, rig.width, cx, y)[3] != 0u) return y;
        }
        return rig.height;
    };

    const Gbuffer base = draw(rig, t, cam);
    const u32 far_y = far_row(base);
    REQUIRE(far_y + 10u < rig.height);
    CHECK(near_vec(normal_at(base, rig.width, cx, rig.height - 2u), Vec3(0.0f, 1.0f, 0.0f), 0.01f));

    // Tangent detail normal (0.6, 0, 0.8): r = +X 204, g = +Z 128, b = up 230; whiteout on flat ground.
    const auto macro = tx.solid(1, {204, 128, 230, 255});
    t.macro_normal = macro;
    const Vec3 tilted = glm::normalize(Vec3(204.0f / 255.0f * 2.0f - 1.0f, 230.0f / 255.0f * 2.0f - 1.0f, 0.0f));
    const Gbuffer on = draw(rig, t, cam);
    CHECK(near_vec(normal_at(on, rig.width, cx, rig.height - 2u), tilted, 0.02f)); // layered near field
    CHECK(near_vec(normal_at(on, rig.width, cx, far_y), tilted, 0.02f));           // macro far field
    CHECK(on.albedo == base.albedo); // the normal map leaves the color alone

    t.macro_normal_strength = 0.5f;
    const Vec3 half = glm::normalize(Vec3(0.5f * (204.0f / 255.0f * 2.0f - 1.0f), 230.0f / 255.0f * 2.0f - 1.0f, 0.0f));
    CHECK(near_vec(normal_at(draw(rig, t, cam), rig.width, cx, rig.height - 2u), half, 0.02f));

    // Off (strength 0, or no texture): bit for bit the frame without the feature.
    t.macro_normal_strength = 0.0f;
    const Gbuffer zero = draw(rig, t, cam);
    CHECK(zero.normal == base.normal);
    CHECK(zero.albedo == base.albedo);
    CHECK(zero.rm == base.rm);
    t.macro_normal_strength = 1.0f;
    t.macro_normal = {};
    CHECK(draw(rig, t, cam).normal == base.normal);

    // SVT macro albedo: the macro normal is still sampled directly, so the normals match exactly.
    VtRig vt;
    vt.init(*rig.device, 32, 2);
    vt.upload_page(0, [](u32, u32) { return Rgba{60, 180, 90, 255}; });
    vt.resident[{5, 0, 0}] = 0;
    vt.commit();
    auto v = t;
    vt.apply(v);
    v.macro_normal = macro;
    REQUIRE((v.vt_indirection.is_valid() && v.vt_physical.is_valid()));
    CHECK(draw(rig, v, cam).normal == on.normal);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Terrain steep detail adds far cliff relief and fades out below a few pixels per tile",
          "[pbr][terrain][macro_normal][steep][vulkan]") {
    TerrainRig rig;
    // 40 m wall facing -x (slope 8, |N.y| ~ 0.12) between world x 50 and 55.
    const auto wall = [](f32 x, f32) { return std::clamp((x - 50.0f) * 8.0f, 0.0f, 40.0f); };
    if (!rig.init(false, 129, 1.0f, Vec3(0.0f), wall)) return;
    TestTextures tx{rig.device.get()};
    auto t = terrain_data(rig.heights, 129, 129, 1.0f, Vec3(0.0f));
    t.layer_count = 2;
    t.cliff_layer = 1;
    t.cliff_slope_threshold = 0.5f;
    // Layers fade out before the wall (32 m away): only the macro and the steep detail remain.
    t.detail_fade_start_m = 2.0f;
    t.detail_fade_end_m = 4.0f;
    t.layer_albedo_height = tx.solid(2, {128, 128, 128, 128});
    // Cliff normal map: 8 x 8 checker of normals tilted +-34 degrees along the tangent x axis.
    t.layer_normal = tx.make(8, 2, [](u32 s, u32 x, u32 y) {
        if (s == 0) return Rgba{128, 128, 255, 255};
        return ((x / 4u) + (y / 4u)) % 2u == 0u ? Rgba{200, 128, 234, 255} : Rgba{56, 128, 234, 255};
    });
    t.layer_orm = tx.solid(2, {255, 230, 0, 255});
    t.macro_albedo = tx.solid(1, {128, 128, 128, 255});
    const auto cam = camera_at(Vec3(20.0f, 20.0f, 64.0f), Vec3(60.0f, 20.0f, 64.0f), rig.width, rig.height);

    const Gbuffer base = draw(rig, t, cam);
    std::vector<std::array<u32, 2>> wall_px;
    for (u32 y = 0; y < rig.height; ++y) {
        for (u32 x = 0; x < rig.width; ++x) {
            if (normal_at(base, rig.width, x, y).x < -0.9f) wall_px.push_back({x, y});
        }
    }
    REQUIRE(wall_px.size() > rig.width * rig.height / 2u);
    // Spread of the world-z normal component over the wall (whiteout maps tangent x to world z).
    const auto spread = [&](const Gbuffer& g) {
        f32 sum = 0.0f, sum2 = 0.0f;
        for (const auto& [x, y] : wall_px) {
            const f32 z = normal_at(g, rig.width, x, y).z;
            sum += z;
            sum2 += z * z;
        }
        const f32 n = static_cast<f32>(wall_px.size());
        return std::sqrt(std::max(sum2 / n - (sum / n) * (sum / n), 0.0f));
    };
    const f32 off_spread = spread(base);

    t.steep_detail_tiling_m = 8.0f; // 4 m checker squares, ~30 px each at 32 m
    const Gbuffer on = draw(rig, t, cam);
    const f32 on_spread = spread(on);
    t.steep_detail_tiling_m = 0.02f; // tiles far below 4 px: the pattern floor flattens the detail
    const Gbuffer tiny = draw(rig, t, cam);
    f32 tiny_worst = 0.0f, tiny_mean = 0.0f;
    for (const auto& [x, y] : wall_px) {
        const f32 d = glm::length(normal_at(tiny, rig.width, x, y) - normal_at(base, rig.width, x, y));
        tiny_worst = std::max(tiny_worst, d);
        tiny_mean += d / static_cast<f32>(wall_px.size());
    }
    INFO("spread off " << off_spread << " on " << on_spread << " | tiny tiles mean " << tiny_mean << " worst "
                       << tiny_worst);
    CHECK(off_spread < 0.02f);
    CHECK(on_spread > 0.2f);
    CHECK(tiny_mean < 0.01f); // no moire: the detail fades to the plain wall normal
    CHECK(tiny_worst < 0.05f);
    CHECK(on.albedo == base.albedo);

    // Strength 0 or tiling 0: bit for bit the frame without the feature.
    t.steep_detail_tiling_m = 8.0f;
    t.steep_detail_strength = 0.0f;
    CHECK(draw(rig, t, cam).normal == base.normal);
    t.steep_detail_strength = 1.0f;
    t.steep_detail_tiling_m = 0.0f;
    const Gbuffer again = draw(rig, t, cam);
    CHECK(again.normal == base.normal);
    CHECK(again.albedo == base.albedo);
    CHECK(again.rm == base.rm);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Terrain macro normal samples are normalized before the whiteout", "[pbr][terrain][macro_normal][vulkan]") {
    TerrainRig rig;
    // 45 degree slope rising along +x: N = (-1, 1, 0) / sqrt(2).
    if (!rig.init(false, 129, 1.0f, Vec3(0.0f), [](f32 x, f32) { return x; })) return;
    TestTextures tx{rig.device.get()};
    auto t = terrain_data(rig.heights, 129, 129, 1.0f, Vec3(0.0f));
    t.layer_count = 1;
    t.cliff_layer = 7;
    t.layer_albedo_height = tx.solid(2, {128, 128, 128, 128});
    t.layer_normal = tx.solid(2, {128, 128, 255, 255});
    t.layer_orm = tx.solid(2, {255, 230, 0, 255});
    // Short tangent (0.25, 0, 0.25) (e.g. an averaged mip): normalized it is (0.71, 0, 0.71), whose
    // whiteout cancels the slope exactly (normal straight up); unnormalized it would stay tilted.
    t.macro_normal = tx.solid(1, {160, 128, 160, 255});
    const auto cam = camera_at(Vec3(64.0f, 150.0f, 64.0f), Vec3(64.0f, 64.0f, 64.0f), rig.width, rig.height);
    const Gbuffer g = draw(rig, t, cam);
    CHECK(near_vec(normal_at(g, rig.width, rig.width / 2u, rig.height / 2u), Vec3(0.0f, 1.0f, 0.0f), 0.03f));
    CHECK(rig.device->validation_error_count() == 0u);
}

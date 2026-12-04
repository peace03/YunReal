// ECR-G01/G02 terrain material acceptance tests: height blend never reveals unpainted layers,
// triplanar cliffs keep their checker period on walls, the cliff threshold angle and the detail ->
// macro albedo distance fade. Layer data reaches the GPU through Texture2DArray slice uploads.
#include "terrain_test_helpers.hpp"

#include <array>
#include <cmath>

using namespace yr;
using namespace yr::pbr_test;
using namespace yr::terrain_test;

namespace {

using Rgba = std::array<u8, 4>;

/// Textures created for one test, destroyed before the rig tears the device down.
struct Textures {
    rhi::IRhiDevice* device = nullptr;
    std::vector<rhi::TextureHandle> list;

    rhi::TextureHandle make(u32 res, u32 slices, const std::function<Rgba(u32, u32, u32)>& fn) {
        auto tex = device->create_texture({.width = res, .height = res, .format = rhi::Format::RGBA8_UNORM,
                                           .debug_name = "test_terrain_layers", .array_size = slices});
        REQUIRE(tex.has_value());
        std::vector<u8> texels(static_cast<usize>(res) * res * 4u);
        for (u32 s = 0; s < slices; ++s) {
            for (u32 y = 0; y < res; ++y) {
                for (u32 x = 0; x < res; ++x) {
                    const Rgba c = fn(s, x, y);
                    std::copy(c.begin(), c.end(), texels.begin() + (static_cast<usize>(y) * res + x) * 4u);
                }
            }
            REQUIRE(device->upload_texture_slice(*tex, texels, 0, s).has_value());
        }
        list.push_back(*tex);
        return *tex;
    }

    ~Textures() {
        if (!device) return;
        device->wait_idle();
        for (const auto t : list) device->destroy_texture(t);
    }
};

constexpr Rgba kRed{255, 0, 0, 255};
constexpr Rgba kGreen{0, 255, 0, 255};
constexpr Rgba kBlue{0, 0, 255, 255};
constexpr Rgba kFlatNormal{128, 128, 255, 255};
constexpr Rgba kDefaultOrm{255, 230, 0, 255}; // no occlusion, rough, dielectric

/// Flat normal + default ORM arrays for `slices` layers.
void add_flat_layers(Textures& tx, render::PbrTerrainData& t, u32 slices) {
    t.layer_normal = tx.make(4, slices, [](u32, u32, u32) { return kFlatNormal; });
    t.layer_orm = tx.make(4, slices, [](u32, u32, u32) { return kDefaultOrm; });
}

enum class Dominant { None, Red, Green, Blue, Gray };

Dominant classify(const Rgba& c) {
    if (c[3] == 0u) return Dominant::None; // sky: no terrain
    const int r = c[0], g = c[1], b = c[2];
    if (std::abs(r - g) < 24 && std::abs(g - b) < 24) return Dominant::Gray;
    if (r > g + 64 && r > b + 64) return Dominant::Red;
    if (g > r + 64 && g > b + 64) return Dominant::Green;
    if (b > r + 64 && b > g + 64) return Dominant::Blue;
    return Dominant::None;
}

std::vector<u8> render_albedo(TerrainRig& rig, const render::PbrCameraData& cam) {
    rig.gbuffer(cam);
    auto albedo = rig.device->readback_texture(rig.bundle.targets.albedo);
    REQUIRE(albedo.has_value());
    return std::move(*albedo);
}

} // namespace

TEST_CASE("Terrain height blend never shows a zero-weight layer", "[pbr][terrain][material][vulkan]") {
    TerrainRig rig;
    if (!rig.init(false, 129, 1.0f, Vec3(0.0f), [](f32, f32) { return 0.0f; })) return;
    Textures tx{rig.device.get()};
    auto t = terrain_data(rig.heights, 129, 129, 1.0f, Vec3(0.0f));
    t.layer_count = 3;
    t.cliff_layer = 7; // no cliff layer
    // Layer 0 low (0.1), layers 1 and 2 tall (1.0); layer 2 is never painted.
    t.layer_albedo_height = tx.make(4, 3, [](u32 s, u32, u32) {
        return s == 0 ? Rgba{255, 0, 0, 26} : (s == 1 ? Rgba{0, 255, 0, 255} : Rgba{0, 0, 255, 255});
    });
    add_flat_layers(tx, t, 3);
    // Splat: west half layer 0 only, east half 50/50 layers 0 and 1; layer 2 weight 0 everywhere.
    t.splatmaps[0] = tx.make(64, 1, [](u32, u32 x, u32) { return x < 32 ? Rgba{255, 0, 0, 0} : Rgba{128, 128, 0, 0}; });
    rig.pbr.set_terrain(t);

    const auto cam = camera_at(Vec3(64.0f, 80.0f, 64.0f), Vec3(64.0f, 0.0f, 64.0f), rig.width, rig.height);
    const auto albedo = render_albedo(rig, cam);
    u32 west_red = 0, east_green = 0, blue = 0, covered = 0, west = 0, east = 0;
    for (u32 y = 0; y < rig.height; ++y) {
        for (u32 x = 0; x < rig.width; ++x) {
            const Dominant d = classify(read_rgba8(albedo, rig.width, x, y));
            if (d == Dominant::None) continue;
            ++covered;
            blue += d == Dominant::Blue ? 1u : 0u;
            // Screen right = +x; skip the splat transition band around world x = 64.
            if (x + 20u < rig.width / 2u) {
                ++west;
                west_red += d == Dominant::Red ? 1u : 0u;
            } else if (x > rig.width / 2u + 20u) {
                ++east;
                east_green += d == Dominant::Green ? 1u : 0u;
            }
        }
    }
    INFO("covered " << covered << " west red " << west_red << "/" << west << " east green " << east_green << "/"
                    << east << " blue " << blue);
    REQUIRE(covered > rig.width * rig.height / 2u);
    CHECK(blue == 0u);                // tall but unpainted layer 2 never wins the height blend
    CHECK(west_red == west);          // single painted layer
    CHECK(east_green * 100u >= east * 99u); // equal weights: the taller layer wins (h + w - max + depth)
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Terrain cliffs use triplanar projection without stretching", "[pbr][terrain][material][vulkan]") {
    TerrainRig rig;
    // 40 m wall (slope 8, |N.y| ~ 0.12) between world x 50 and 55.
    const auto wall = [](f32 x, f32) { return std::clamp((x - 50.0f) * 8.0f, 0.0f, 40.0f); };
    if (!rig.init(false, 129, 1.0f, Vec3(0.0f), wall)) return;
    Textures tx{rig.device.get()};
    auto t = terrain_data(rig.heights, 129, 129, 1.0f, Vec3(0.0f));
    t.layer_count = 2;
    t.cliff_layer = 1;
    t.cliff_slope_threshold = 0.5f;
    t.layer_tiling_m[1] = 4.0f; // checker period 4 m
    t.layer_albedo_height = tx.make(8, 2, [](u32 s, u32 x, u32 y) {
        if (s == 0) return kRed;
        const u8 v = ((x / 4u) + (y / 4u)) % 2u == 0u ? 255 : 0;
        return Rgba{v, v, v, 128};
    });
    add_flat_layers(tx, t, 2);
    rig.pbr.set_terrain(t);

    // Looking +x at the wall face from 32 m away.
    const auto cam = camera_at(Vec3(20.0f, 20.0f, 64.0f), Vec3(60.0f, 20.0f, 64.0f), rig.width, rig.height);
    rig.gbuffer(cam);
    const auto albedo = rig.device->readback_texture(rig.bundle.targets.albedo);
    const auto normal = rig.device->readback_texture(rig.bundle.targets.normal);
    REQUIRE(albedo.has_value());
    REQUIRE(normal.has_value());

    const auto is_wall = [&](u32 x, u32 y) { return read_rgba16f(*normal, rig.width, x, y)[0] < -0.9f; };
    const auto bright = [&](u32 x, u32 y) { return read_rgba8(*albedo, rig.width, x, y)[0] > 127u; };
    u32 wall_px = 0, wall_gray = 0;
    for (u32 y = 0; y < rig.height; ++y) {
        for (u32 x = 0; x < rig.width; ++x) {
            if (!is_wall(x, y)) continue;
            ++wall_px;
            wall_gray += classify(read_rgba8(*albedo, rig.width, x, y)) == Dominant::Gray ? 1u : 0u;
        }
    }
    // Transitions along the center column (world y) and center row (world z): ~36 m and ~64 m
    // visible at a 4 m period. A planar (top-down) projection would smear the wall vertically.
    const auto transitions = [&](bool vertical) {
        u32 n = 0;
        const u32 len = vertical ? rig.height : rig.width;
        int prev = -1;
        for (u32 i = 0; i < len; ++i) {
            const u32 x = vertical ? rig.width / 2u : i;
            const u32 y = vertical ? i : rig.height / 2u;
            if (!is_wall(x, y)) continue;
            const int cur = bright(x, y) ? 1 : 0;
            n += (prev >= 0 && cur != prev) ? 1u : 0u;
            prev = cur;
        }
        return n;
    };
    const u32 tv = transitions(true);
    const u32 th = transitions(false);
    INFO("wall pixels " << wall_px << " gray " << wall_gray << " transitions v " << tv << " h " << th);
    REQUIRE(wall_px > rig.width * rig.height / 2u); // whiteout keeps the wall normal facing -x
    CHECK(wall_gray * 100u >= wall_px * 98u);       // cliff layer, not the red splat layer
    CHECK(tv >= 12u); // 36 m / 2 m per half period ~ 18
    CHECK(th >= 24u); // 64 m / 2 m ~ 32
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Terrain triplanar cliffs apply the cliff layer's normal map and ORM", "[pbr][terrain][material][vulkan]") {
    TerrainRig rig;
    const auto wall = [](f32 x, f32) { return std::clamp((x - 50.0f) * 8.0f, 0.0f, 40.0f); };
    if (!rig.init(false, 129, 1.0f, Vec3(0.0f), wall)) return;
    Textures tx{rig.device.get()};
    auto t = terrain_data(rig.heights, 129, 129, 1.0f, Vec3(0.0f));
    t.layer_count = 2;
    t.cliff_layer = 1;
    t.cliff_slope_threshold = 0.5f;
    t.layer_tiling_m[1] = 64.0f; // large tiles: no tile-pattern fade toward the default roughness / normal
    t.layer_albedo_height = tx.make(4, 2, [](u32 s, u32, u32) { return s == 0 ? kRed : Rgba{128, 128, 128, 128}; });
    t.layer_orm = tx.make(4, 2, [](u32 s, u32, u32) { return s == 0 ? kDefaultOrm : Rgba{255, 51, 255, 255}; });
    const auto cam = camera_at(Vec3(20.0f, 20.0f, 64.0f), Vec3(60.0f, 20.0f, 64.0f), rig.width, rig.height);

    // Wall pixels (|normal x| > 0.8): mean |normal z| (the tangent x of the X projection is world z),
    // mean roughness and metallic (8-bit).
    const auto measure = [&](Rgba cliff_normal) {
        t.layer_normal = tx.make(4, 2, [&](u32 s, u32, u32) { return s == 0 ? kFlatNormal : cliff_normal; });
        rig.pbr.set_terrain(t);
        rig.gbuffer(cam);
        const auto normal = rig.device->readback_texture(rig.bundle.targets.normal);
        const auto rm = rig.device->readback_texture(rig.bundle.targets.roughness_metallic);
        REQUIRE(normal.has_value());
        REQUIRE(rm.has_value());
        std::array<f32, 3> sum{};
        u32 n = 0;
        for (u32 y = 0; y < rig.height; ++y) {
            for (u32 x = 0; x < rig.width; ++x) {
                const auto nv = read_rgba16f(*normal, rig.width, x, y);
                if (!(std::abs(nv[0]) > 0.8f)) continue;
                const Rgba r = read_rgba8(*rm, rig.width, x, y);
                sum[0] += std::abs(nv[2]);
                sum[1] += r[1];
                sum[2] += r[2];
                ++n;
            }
        }
        REQUIRE(n > rig.width * rig.height / 4u);
        return std::array<f32, 3>{sum[0] / static_cast<f32>(n), sum[1] / static_cast<f32>(n), sum[2] / static_cast<f32>(n)};
    };
    const auto flat = measure(kFlatNormal);
    const auto tilted = measure(Rgba{191, 128, 238, 255}); // tangent (0.5, 0, 0.87): 30 degrees toward +u
    INFO("flat |nz| " << flat[0] << " tilted |nz| " << tilted[0] << " roughness " << flat[1] << " metallic " << flat[2]);
    CHECK(flat[0] < 0.05f);
    CHECK(tilted[0] > 0.35f); // the cliff normal map tilts the wall normal
    CHECK(std::abs(flat[1] - 51.0f) < 10.0f);  // cliff ORM roughness, not layer 0's 230 (wall foot blends)
    CHECK(std::abs(flat[2] - 255.0f) < 10.0f); // cliff ORM metallic, not 0
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Terrain cliff layer switches at the slope threshold", "[pbr][terrain][material][vulkan]") {
    TerrainRig rig;
    // 45 degree plane: |N.y| = 0.707.
    if (!rig.init(false, 129, 1.0f, Vec3(0.0f), [](f32 x, f32) { return x; })) return;
    Textures tx{rig.device.get()};
    auto t = terrain_data(rig.heights, 129, 129, 1.0f, Vec3(0.0f));
    t.layer_count = 2;
    t.cliff_layer = 1;
    t.layer_albedo_height = tx.make(4, 2, [](u32 s, u32, u32) { return s == 0 ? kRed : kBlue; });
    add_flat_layers(tx, t, 2);
    const auto cam = camera_at(Vec3(64.0f, 150.0f, 64.0f), Vec3(64.0f, 64.0f, 64.0f), rig.width, rig.height);

    const auto dominant_share = [&](f32 threshold, Dominant want) {
        t.cliff_slope_threshold = threshold;
        rig.pbr.set_terrain(t);
        const auto albedo = render_albedo(rig, cam);
        u32 covered = 0, hit = 0;
        for (u32 y = 0; y < rig.height; ++y) {
            for (u32 x = 0; x < rig.width; ++x) {
                const Dominant d = classify(read_rgba8(albedo, rig.width, x, y));
                if (d == Dominant::None) continue;
                ++covered;
                hit += d == want ? 1u : 0u;
            }
        }
        REQUIRE(covered > 1000u);
        return static_cast<f32>(hit) / static_cast<f32>(covered);
    };
    CHECK(dominant_share(0.62f, Dominant::Red) > 0.99f);  // slope just flatter than the threshold
    CHECK(dominant_share(0.79f, Dominant::Blue) > 0.99f); // slope just steeper than the threshold
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Terrain detail layers fade into the macro albedo with distance", "[pbr][terrain][material][vulkan]") {
    TerrainRig rig;
    if (!rig.init(false, 513, 1.0f, Vec3(0.0f), [](f32, f32) { return 0.0f; })) return;
    Textures tx{rig.device.get()};
    auto t = terrain_data(rig.heights, 513, 513, 1.0f, Vec3(0.0f));
    t.layer_count = 1;
    t.cliff_layer = 7;
    t.detail_fade_start_m = 30.0f;
    t.detail_fade_end_m = 60.0f;
    // Arrays keep >= 2 slices so the view stays a 2D array (see PbrTerrainData).
    t.layer_albedo_height = tx.make(4, 2, [](u32, u32, u32) { return kRed; });
    add_flat_layers(tx, t, 2);
    t.macro_albedo = tx.make(4, 1, [](u32, u32, u32) { return kGreen; });
    rig.pbr.set_terrain(t);

    // Low oblique view: bottom rows are near (< 30 m), rows near the horizon far (> 60 m).
    const Vec3 eye(256.0f, 6.0f, 256.0f);
    const auto cam = camera_at(eye, Vec3(256.0f, 0.0f, 226.0f), rig.width, rig.height);
    rig.gbuffer(cam);
    const auto albedo = rig.device->readback_texture(rig.bundle.targets.albedo);
    const auto rm = rig.device->readback_texture(rig.bundle.targets.roughness_metallic);
    REQUIRE(albedo.has_value());
    REQUIRE(rm.has_value());
    const u32 cx = rig.width / 2u;
    const Rgba near_px = read_rgba8(*albedo, rig.width, cx, rig.height - 2u);
    // First covered row from the top is the farthest visible ground.
    Rgba far_px{};
    for (u32 y = 0; y < rig.height; ++y) {
        far_px = read_rgba8(*albedo, rig.width, cx, y);
        if (far_px[3] != 0u) break;
    }
    INFO("near " << int(near_px[0]) << "," << int(near_px[1]) << " far " << int(far_px[0]) << "," << int(far_px[1]));
    CHECK(classify(near_px) == Dominant::Red);
    CHECK(classify(far_px) == Dominant::Green);
    // Near ORM roughness 230/255 reaches the G-Buffer.
    CHECK(std::abs(static_cast<int>(read_rgba8(*rm, rig.width, cx, rig.height - 2u)[1]) - 230) <= 3);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Terrain near-field macro tint scales the layers toward the macro color", "[pbr][terrain][material][tint][vulkan]") {
    TerrainRig rig;
    if (!rig.init(false, 257, 1.0f, Vec3(0.0f), [](f32, f32) { return 0.0f; })) return;
    Textures tx{rig.device.get()};
    auto t = terrain_data(rig.heights, 257, 257, 1.0f, Vec3(0.0f));
    t.layer_count = 1;
    t.cliff_layer = 7;
    t.layer_albedo_height = tx.make(4, 2, [](u32, u32, u32) { return Rgba{200, 100, 50, 128}; });
    add_flat_layers(tx, t, 2);
    const auto cam = camera_at(Vec3(128.0f, 6.0f, 128.0f), Vec3(128.0f, 0.0f, 98.0f), rig.width, rig.height);
    const auto near_px = [&](f32 strength, f32 blur) {
        t.macro_tint_strength = strength;
        t.macro_tint_blur_m = blur;
        rig.pbr.set_terrain(t);
        return read_rgba8(render_albedo(rig, cam), rig.width, rig.width / 2u, rig.height - 2u);
    };
    const auto close = [](Rgba a, Rgba b) {
        INFO(int(a[0]) << "," << int(a[1]) << "," << int(a[2]) << " vs " << int(b[0]) << "," << int(b[1]) << ","
                       << int(b[2]));
        return std::abs(a[0] - b[0]) <= 3 && std::abs(a[1] - b[1]) <= 3 && std::abs(a[2] - b[2]) <= 3;
    };
    CHECK(close(near_px(1.0f, 0.0f), {200, 100, 50, 255})); // no macro: the tint has nothing to follow
    t.macro_albedo = tx.make(8, 1, [](u32, u32, u32) { return Rgba{60, 180, 90, 255}; });
    const Rgba off = near_px(0.0f, 0.0f);
    CHECK(close(off, {200, 100, 50, 255}));
    CHECK(near_px(0.0f, 32.0f) == off);                    // blur alone changes nothing
    CHECK(close(near_px(1.0f, 0.0f), {60, 180, 90, 255}));  // full: the layer averages to the macro
    CHECK(close(near_px(1.0f, 32.0f), {60, 180, 90, 255})); // macro floor mip, same solid color
    CHECK(close(near_px(0.5f, 0.0f), {130, 140, 70, 255})); // layer * lerp(1, macro / layer, 0.5)
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Terrain macro tint keeps the layer detail and averages to the macro, AO included",
          "[pbr][terrain][material][tint][vulkan]") {
    TerrainRig rig;
    if (!rig.init(false, 257, 1.0f, Vec3(0.0f), [](f32, f32) { return 0.0f; })) return;
    Textures tx{rig.device.get()};
    // 4 x 4 one-texel checker with a full mip chain (its 2 x 2 and 1 x 1 mips are the average).
    const auto mipped = [&](Rgba a, Rgba b) {
        auto tex = rig.device->create_texture({.width = 4, .height = 4, .mip_levels = 3,
                                               .format = rhi::Format::RGBA8_UNORM,
                                               .debug_name = "test_tint_checker", .array_size = 2});
        REQUIRE(tex.has_value());
        tx.list.push_back(*tex);
        Rgba avg{};
        for (usize c = 0; c < 4u; ++c) avg[c] = static_cast<u8>((a[c] + b[c] + 1) / 2);
        for (u32 level = 0, res = 4; level < 3u; ++level, res /= 2u) {
            std::vector<u8> texels(static_cast<usize>(res) * res * 4u);
            for (u32 i = 0; i < res * res; ++i) {
                const Rgba c = level > 0u ? avg : (((i % res) + (i / res)) % 2u == 0u ? a : b);
                std::copy(c.begin(), c.end(), texels.begin() + i * 4u);
            }
            for (u32 s = 0; s < 2u; ++s) REQUIRE(rig.device->upload_texture_slice(*tex, texels, level, s).has_value());
        }
        return *tex;
    };
    auto t = terrain_data(rig.heights, 257, 257, 1.0f, Vec3(0.0f));
    t.layer_count = 1;
    t.cliff_layer = 7;
    t.layer_tiling_m[0] = 8.0f; // 2 m texels: several pixels each, no pattern fade near the camera
    t.layer_albedo_height = mipped({240, 120, 60, 128}, {160, 80, 40, 128});
    t.layer_normal = tx.make(4, 2, [](u32, u32, u32) { return kFlatNormal; });
    t.layer_orm = mipped({128, 230, 0, 255}, {128, 230, 0, 255}); // occlusion 0.5: AO fold 0.75
    t.macro_albedo = tx.make(8, 1, [](u32, u32, u32) { return Rgba{60, 180, 90, 255}; });
    const auto cam = camera_at(Vec3(128.0f, 6.0f, 128.0f), Vec3(128.0f, 0.0f, 98.0f), rig.width, rig.height);

    struct Stats {
        std::array<f32, 3> mean{};
        f32 red_ratio = 0.0f; // brightest / darkest red: the checker contrast
    };
    const auto near_stats = [&](f32 strength) {
        t.macro_tint_strength = strength;
        rig.pbr.set_terrain(t);
        const auto albedo = render_albedo(rig, cam);
        Stats s;
        f32 lo = 1e9f, hi = 0.0f, n = 0.0f;
        for (u32 y = rig.height - 30u; y < rig.height - 1u; ++y) {
            for (u32 x = rig.width / 2u - 60u; x < rig.width / 2u + 60u; ++x) {
                const Rgba c = read_rgba8(albedo, rig.width, x, y);
                for (usize k = 0; k < 3u; ++k) s.mean[k] += c[k];
                lo = std::min(lo, static_cast<f32>(c[0]));
                hi = std::max(hi, static_cast<f32>(c[0]));
                n += 1.0f;
            }
        }
        for (f32& m : s.mean) m /= n;
        s.red_ratio = hi / std::max(lo, 1.0f);
        INFO("strength " << strength << " mean " << s.mean[0] << "," << s.mean[1] << "," << s.mean[2] << " red "
                         << lo << ".." << hi);
        return s;
    };
    const auto mean_near = [](const Stats& s, std::array<f32, 3> want) {
        INFO("mean " << s.mean[0] << "," << s.mean[1] << "," << s.mean[2]);
        return std::abs(s.mean[0] - want[0]) <= 5.0f && std::abs(s.mean[1] - want[1]) <= 5.0f &&
               std::abs(s.mean[2] - want[2]) <= 5.0f;
    };
    const Stats off = near_stats(0.0f);
    CHECK(mean_near(off, {150.0f, 75.0f, 37.5f})); // checker average (200, 100, 50) x AO fold 0.75
    CHECK(off.red_ratio > 1.35f);                  // 240 / 160 = 1.5
    const Stats on = near_stats(1.0f);
    CHECK(mean_near(on, {60.0f, 180.0f, 90.0f})); // the macro color, not darkened by the AO
    CHECK(on.red_ratio > 1.35f);                  // the checker detail survives the tint
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Terrain anti-tiling breaks the tile repetition and keeps normal / ORM on the albedo's UVs",
          "[pbr][terrain][material][antitile][vulkan]") {
    TerrainRig rig;
    if (!rig.init(false, 257, 1.0f, Vec3(0.0f), [](f32, f32) { return 0.0f; })) return;
    Textures tx{rig.device.get()};
    // 16 x 16 random texels v in [16, 255]: albedo r, height, ORM roughness and normal x all carry v,
    // so any UV mismatch between the three arrays shows up per pixel.
    std::array<u8, 256> v{};
    u32 seed = 12345u;
    for (u8& x : v) {
        seed = seed * 1664525u + 1013904223u;
        x = static_cast<u8>(16u + (seed >> 24u) % 240u);
    }
    const auto at = [&](u32 x, u32 y) { return v[(y % 16u) * 16u + (x % 16u)]; };
    auto t = terrain_data(rig.heights, 257, 257, 1.0f, Vec3(0.0f));
    t.layer_count = 1;
    t.cliff_layer = 7;
    t.layer_albedo_height = tx.make(16, 2, [&](u32, u32 x, u32 y) { return Rgba{at(x, y), 64, 64, at(x, y)}; });
    t.layer_normal = tx.make(16, 2, [&](u32, u32 x, u32 y) { return Rgba{at(x, y), 128, 255, 255}; });
    t.layer_orm = tx.make(16, 2, [&](u32, u32 x, u32 y) { return Rgba{255, at(x, y), 0, 255}; });
    // Straight down from 10 m: an affine view where one tile spans exactly kPeriod pixels.
    constexpr u32 kPeriod = 32;
    const f32 px_per_m = static_cast<f32>(rig.height) / (2.0f * 10.0f * std::tan(glm::radians(30.0f)));
    t.layer_tiling_m[0] = static_cast<f32>(kPeriod) / px_per_m;
    const auto cam = camera_at(Vec3(128.0f, 10.0f, 128.0f), Vec3(128.0f, 0.0f, 128.0f), rig.width, rig.height);

    struct Frame {
        std::vector<u8> albedo, normal, rm;
    };
    const auto render = [&](bool on) {
        t.anti_tiling = on;
        rig.pbr.set_terrain(t);
        Frame f;
        f.albedo = render_albedo(rig, cam);
        auto n = rig.device->readback_texture(rig.bundle.targets.normal);
        auto rm = rig.device->readback_texture(rig.bundle.targets.roughness_metallic);
        REQUIRE(n.has_value());
        REQUIRE(rm.has_value());
        f.normal = std::move(*n);
        f.rm = std::move(*rm);
        return f;
    };
    struct Stats {
        f32 repeat_diff = 0.0f; // mean |r(x, y) - r(x + kPeriod, y)|
        f32 mean_r = 0.0f;
        f32 worst_orm = 0.0f;    // max |roughness - albedo r| (8-bit units)
        f32 worst_normal = 0.0f; // max |normal x / y - (2 r - 1)| (tangent normal x from the same texel)
    };
    const auto stats = [&](const Frame& f) {
        Stats s;
        f32 n = 0.0f;
        for (u32 y = 10u; y < rig.height - 10u; ++y) {
            for (u32 x = 10u; x + kPeriod < rig.width - 10u; ++x) {
                const Rgba a = read_rgba8(f.albedo, rig.width, x, y);
                REQUIRE(a[3] == 255u);
                s.repeat_diff += std::abs(static_cast<f32>(a[0]) - read_rgba8(f.albedo, rig.width, x + kPeriod, y)[0]);
                s.mean_r += a[0];
                s.worst_orm = std::max(s.worst_orm, std::abs(static_cast<f32>(read_rgba8(f.rm, rig.width, x, y)[1]) - a[0]));
                const auto nn = read_rgba16f(f.normal, rig.width, x, y);
                const f32 want = static_cast<f32>(a[0]) / 255.0f * 2.0f - 1.0f;
                s.worst_normal = std::max(s.worst_normal, std::abs(nn[0] / nn[1] - want));
                n += 1.0f;
            }
        }
        s.repeat_diff /= n;
        s.mean_r /= n;
        INFO("repeat " << s.repeat_diff << " mean " << s.mean_r << " orm " << s.worst_orm << " normal " << s.worst_normal);
        return s;
    };
    const Frame off_frame = render(false);
    const Stats off = stats(off_frame);
    const Stats on = stats(render(true));
    INFO("off: repeat " << off.repeat_diff << " mean " << off.mean_r << " | on: repeat " << on.repeat_diff << " mean "
                        << on.mean_r << " orm " << on.worst_orm << " normal " << on.worst_normal);
    CHECK(off.repeat_diff < 2.0f);                        // off: every tile is the same
    CHECK(on.repeat_diff > 20.0f);                        // on: neighboring tiles differ
    CHECK(std::abs(on.mean_r - off.mean_r) < 0.1f * off.mean_r); // same texture statistics
    CHECK(on.worst_orm <= 3.0f);                          // ORM follows the albedo's offsets
    CHECK(on.worst_normal < 0.03f);                       // so does the normal
    // Off again: bit for bit the first off frame (no state left behind).
    const Frame again = render(false);
    CHECK(again.albedo == off_frame.albedo);
    CHECK(again.normal == off_frame.normal);
    CHECK(again.rm == off_frame.rm);
    CHECK(rig.device->validation_error_count() == 0u);
}

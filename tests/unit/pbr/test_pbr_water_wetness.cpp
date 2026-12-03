// ECR-G06 acceptance: shoreline wetness darkens and smooths the terrain G-Buffer inside the wet band,
// the run-up line follows the shore swell, distant (coarse clipmap) shores get wet too, and without
// water (or with wetness off) the terrain G-Buffer is bit-identical. Meshes on the shore get the
// same wet band in gbuffer.slang.
#include "test_pbr_water_rig.hpp"

#include <catch2/generators/catch_generators.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>

using namespace yr;

namespace {

/// 32 m beach (sample 0 at world x = -16): +2 m at x = -16 down to -4.4 m at x = +16 (sea level at x = -6).
f32 beach_height(f32 local_x, f32) {
    return 2.0f - 0.2f * local_x;
}

/// Terrain height under pixel (x, y) of a near top-down camera (two fixed-point steps on the slope).
f32 pixel_height(const render::PbrCameraData& cam, u32 x, u32 y) {
    f32 h = 0.0f;
    for (int i = 0; i < 3; ++i) {
        h = beach_height(water_test::pixel_on_plane(cam, x, y, h).x + 16.0f, 0.0f);
    }
    return h;
}

f32 albedo_lum(const water_test::Frame& f, u32 x, u32 y) {
    const auto a = f.albedo_at(x, y);
    return static_cast<f32>(a[0]) + static_cast<f32>(a[1]) + static_cast<f32>(a[2]);
}

render::PbrWaterData wet_water(f32 band, f32 runup) {
    render::PbrWaterData w = water_test::calm_water();
    w.wave_length_m = 16.0f;
    w.wet_band_m = band;
    w.wet_runup_m = runup;
    w.wet_darken = 0.5f;
    w.wet_roughness_drop = 0.7f;
    return w;
}

} // namespace

TEST_CASE("Shore wetness darkens and smooths the wet band only; no water is bit-identical", "[pbr][water][wetness][vulkan]") {
    const bool rz = GENERATE(false, true);
    water_test::Rig rig;
    if (!rig.init(rz)) return;
    rig.seabed(129, 0.25f, Vec3(-16.0f, 0.0f, -16.0f), beach_height);
    const auto cam = water_test::camera(Vec3(-6.0f, 20.0f, 0.001f), Vec3(-6.0f, 0.0f, 0.0f), rig.width, rig.height, rz);
    const auto lights = water_test::sun_light();

    rig.pbr.set_water(std::nullopt);
    const auto dry = rig.render(cam, lights);
    auto off = wet_water(0.6f, 0.0f);
    off.wet_darken = 0.0f;
    off.wet_roughness_drop = 0.0f;
    rig.pbr.set_water(off);
    const auto disabled = rig.render(cam, lights);
    rig.pbr.set_water(wet_water(0.6f, 0.0f));
    const auto wet = rig.render(cam, lights);
    rig.pbr.set_water(std::nullopt);
    const auto dry_again = rig.render(cam, lights);

    // Wetness off (or no water) leaves every terrain G-Buffer byte untouched.
    CHECK(disabled.albedo == dry.albedo);
    CHECK(disabled.rm == dry.rm);
    CHECK(dry_again.albedo == dry.albedo);
    CHECK(dry_again.rm == dry.rm);

    u32 band = 0, darker = 0, smoother = 0, high = 0, high_changed = 0;
    for (u32 y = 2; y + 2 < rig.height; ++y) {
        for (u32 x = 2; x + 2 < rig.width; ++x) {
            const f32 h = pixel_height(cam, x, y);
            if (h > -1.0f && h < 0.4f) {
                ++band;
                darker += albedo_lum(wet, x, y) < 0.85f * albedo_lum(dry, x, y) ? 1u : 0u;
                smoother += wet.rm_at(x, y)[1] + 8u < dry.rm_at(x, y)[1] ? 1u : 0u;
            } else if (h > 0.8f) {
                ++high;
                high_changed += wet.albedo_at(x, y) != dry.albedo_at(x, y) || wet.rm_at(x, y) != dry.rm_at(x, y) ? 1u : 0u;
            }
        }
    }
    INFO("rz " << rz << " band " << band << " darker " << darker << " smoother " << smoother << " high " << high
               << " changed " << high_changed);
    REQUIRE(band > 200u);
    REQUIRE(high > 200u);
    CHECK(darker * 10u >= band * 9u);
    CHECK(smoother * 10u >= band * 9u);
    CHECK(high_changed == 0u); // above the band the terrain stays dry
    REQUIRE(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Wet run-up line follows the shore swell period", "[pbr][water][wetness][vulkan]") {
    water_test::Rig rig;
    if (!rig.init(true)) return;
    rig.seabed(129, 0.25f, Vec3(-16.0f, 0.0f, -16.0f), beach_height);
    const auto cam = water_test::camera(Vec3(-6.0f, 20.0f, 0.001f), Vec3(-6.0f, 0.0f, 0.0f), rig.width, rig.height, true);
    auto water = wet_water(0.2f, 0.8f);
    const f32 period = render::water::shore_period(water);
    const auto at = [&](f32 t) {
        water.time_seconds = t;
        rig.pbr.set_water(water);
        return rig.render(cam, water_test::sun_light());
    };
    const f32 t0 = 7.1f;
    const auto f0 = at(t0);
    const auto f1 = at(t0 + period);
    const auto fh = at(t0 + 0.5f * period);
    u32 runup = 0, moved = 0, repeat_diff = 0;
    for (u32 y = 2; y + 2 < rig.height; ++y) {
        for (u32 x = 2; x + 2 < rig.width; ++x) {
            const f32 h = pixel_height(cam, x, y);
            if (h < 0.3f || h > 0.95f) continue;
            ++runup;
            moved += std::abs(albedo_lum(f0, x, y) - albedo_lum(fh, x, y)) > 6.0f ? 1u : 0u;
            repeat_diff += f0.albedo_at(x, y) != f1.albedo_at(x, y) ? 1u : 0u;
        }
    }
    INFO("period " << period << " run-up px " << runup << " moved " << moved << " repeat diff " << repeat_diff);
    REQUIRE(runup > 100u);
    CHECK(moved * 10u > runup);  // the run-up line moved after half a period
    CHECK(repeat_diff * 100u <= runup); // and is back after a full one (fp32 phase rounding only)
    REQUIRE(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Distant shores in coarse terrain clipmap levels get wet too", "[pbr][water][wetness][vulkan]") {
    water_test::Rig rig;
    if (!rig.init(true)) return;
    // 512 m terrain; shoreline at world x = -150, land rising to the west, sea floor dropping east.
    rig.seabed(257, 2.0f, Vec3(-256.0f, 0.0f, -256.0f),
               [](f32 lx, f32) { return 0.03f * (-150.0f - (lx - 256.0f)); });
    const Vec3 eye(0.0f, 15.0f, 0.0f);
    const auto cam = water_test::camera(eye, Vec3(-150.0f, 0.0f, 0.0f), rig.width, rig.height, true);
    rig.pbr.set_water(std::nullopt);
    const auto dry = rig.render(cam, water_test::sun_light());
    rig.pbr.set_water(wet_water(0.6f, 0.0f));
    const auto wet = rig.render(cam, water_test::sun_light());
    u32 far_wet = 0;
    for (u32 y = 0; y < rig.height; ++y) {
        for (u32 x = 0; x < rig.width; ++x) {
            const Vec3 p = water_test::pixel_on_plane(cam, x, y, 0.0f);
            if (glm::length(Vec2(p.x - eye.x, p.z - eye.z)) < 120.0f) continue;
            far_wet += albedo_lum(wet, x, y) < 0.85f * albedo_lum(dry, x, y) ? 1u : 0u;
        }
    }
    INFO("far wet pixels " << far_wet);
    CHECK(far_wet > 20u);
    REQUIRE(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Shore meshes get wet in the band only; no water is bit-identical", "[pbr][water][wetness][vulkan]") {
    const bool rz = GENERATE(false, true);
    water_test::Rig rig;
    if (!rig.init(rz)) return;
    // 20 m ramp (a flattened cube tilted about Z): top surface y = 0.102 - 0.2 x crosses the sea at x ~ 0.5.
    const f32 slope = 0.2f;
    auto mesh = pbr_test::upload_mesh(*rig.device, asset::create_procedural_cube(1.0f));
    const Mat4 model = glm::rotate(Mat4(1.0f), -std::atan(slope), Vec3(0.0f, 0.0f, 1.0f)) *
                       glm::scale(Mat4(1.0f), Vec3(20.0f, 0.2f, 20.0f));
    const std::vector<render::PbrDrawItem> draws{{.model_matrix = pbr_test::to_array(model),
                                                  .prev_model_matrix = pbr_test::to_array(model),
                                                  .vertex_buffer = mesh.vb,
                                                  .index_buffer = mesh.ib,
                                                  .index_count = mesh.index_count,
                                                  .material = {.base_color_factor = {0.8f, 0.7f, 0.5f, 1.0f},
                                                               .metallic_factor = 0.0f,
                                                               .roughness_factor = 0.9f}}};
    const f32 top_c = 0.1f / std::cos(std::atan(slope));
    const auto cam = water_test::camera(Vec3(0.0f, 20.0f, 0.001f), Vec3(0.0f, 0.0f, 0.0f), rig.width, rig.height, rz);
    const auto ramp_height = [&](u32 x, u32 y) {
        f32 h = 0.0f;
        for (int i = 0; i < 4; ++i) h = top_c - slope * water_test::pixel_on_plane(cam, x, y, h).x;
        return h;
    };
    const auto lights = water_test::sun_light();

    rig.pbr.set_water(std::nullopt);
    const auto dry = rig.render(cam, lights, draws);
    auto off = wet_water(0.6f, 0.0f);
    off.wet_darken = 0.0f;
    off.wet_roughness_drop = 0.0f;
    rig.pbr.set_water(off);
    const auto disabled = rig.render(cam, lights, draws);
    rig.pbr.set_water(wet_water(0.6f, 0.0f));
    const auto wet = rig.render(cam, lights, draws);

    CHECK(disabled.albedo == dry.albedo);
    CHECK(disabled.rm == dry.rm);

    u32 band = 0, darker = 0, smoother = 0, high = 0, high_changed = 0;
    for (u32 y = 2; y + 2 < rig.height; ++y) {
        for (u32 x = 2; x + 2 < rig.width; ++x) {
            const f32 h = ramp_height(x, y);
            if (h > -1.0f && h < 0.4f) {
                ++band;
                darker += albedo_lum(wet, x, y) < 0.85f * albedo_lum(dry, x, y) ? 1u : 0u;
                smoother += wet.rm_at(x, y)[1] + 8u < dry.rm_at(x, y)[1] ? 1u : 0u;
            } else if (h > 0.8f) {
                ++high;
                high_changed += wet.albedo_at(x, y) != dry.albedo_at(x, y) || wet.rm_at(x, y) != dry.rm_at(x, y) ? 1u : 0u;
            }
        }
    }
    INFO("rz " << rz << " band " << band << " darker " << darker << " smoother " << smoother << " high " << high
               << " changed " << high_changed);
    REQUIRE(band > 200u);
    REQUIRE(high > 200u);
    CHECK(darker * 10u >= band * 9u);
    CHECK(smoother * 10u >= band * 9u);
    CHECK(high_changed == 0u);
    rig.device->wait_idle();
    mesh.destroy(*rig.device);
    REQUIRE(rig.device->validation_error_count() == 0u);
}

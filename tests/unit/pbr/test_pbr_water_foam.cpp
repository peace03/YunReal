// ECR-G05 acceptance: shoreline foam is phase-locked to the shore swell (identical after one period,
// moved after half a period, confined to the shore band) and crest foam follows the Jacobian.
#include "test_pbr_water_rig.hpp"

#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>

using namespace yr;

namespace {

f32 ramp_height(f32 local_x, f32) {
    return 0.5f - 11.0f * (local_x / 32.0f);
}

struct Diff {
    f32 max_band = 0.0f;   ///< largest luminance change inside the foam band
    u32 moved_band = 0;    ///< band pixels whose luminance changed by > 5%
    u32 band = 0;
    f32 max_outside = 0.0f; ///< largest change where the water is deeper than the band
};

Diff compare(const water_test::Frame& a, const water_test::Frame& b, const render::PbrCameraData& cam, f32 band_depth) {
    Diff d;
    for (u32 y = 4; y + 4 < cam.height; ++y) {
        for (u32 x = 0; x < cam.width; ++x) {
            const f32 depth = -ramp_height(water_test::pixel_on_plane(cam, x, y, 0.0f).x + 16.0f, 0.0f);
            if (depth <= 0.05f) continue;
            const f32 la = pbr_test::luminance(a.at(x, y));
            const f32 lb = pbr_test::luminance(b.at(x, y));
            const f32 delta = std::abs(la - lb);
            if (depth < band_depth) {
                ++d.band;
                d.max_band = std::max(d.max_band, delta);
                d.moved_band += delta > 0.05f * std::max(la, lb) ? 1u : 0u;
            } else if (depth > band_depth + 0.2f) {
                d.max_outside = std::max(d.max_outside, delta);
            }
        }
    }
    return d;
}

} // namespace

TEST_CASE("Shoreline foam repeats every swell period and moves after half of it", "[pbr][water][foam][vulkan]") {
    const bool rz = GENERATE(false, true);
    water_test::Rig rig;
    if (!rig.init(rz)) return;
    rig.seabed(129, 0.25f, Vec3(-16.0f, 0.0f, -16.0f), ramp_height);
    auto water = water_test::calm_water();
    water.wave_length_m = 16.0f;
    water.shore_foam_depth_m = 1.5f;
    water.shore_foam_intensity = 1.0f;
    const f32 period = render::water::shore_period(water);
    REQUIRE(period > 0.5f);
    const auto cam = water_test::camera(Vec3(-8.0f, 14.0f, 0.001f), Vec3(-8.0f, 0.0f, 0.0f), rig.width, rig.height, rz);
    const auto at = [&](f32 t) {
        water.time_seconds = t;
        rig.pbr.set_water(water);
        return rig.render(cam, water_test::sun_light());
    };
    const f32 t0 = 10.3f;
    const auto f0 = at(t0);
    const auto f1 = at(t0 + period);
    const auto fh = at(t0 + 0.5f * period);
    const Diff same = compare(f0, f1, cam, water.shore_foam_depth_m);
    const Diff half = compare(f0, fh, cam, water.shore_foam_depth_m);
    INFO("rz " << rz << " period " << period << " | t vs t+T max " << same.max_band << " | t vs t+T/2 moved "
               << half.moved_band << "/" << half.band << " max " << half.max_band << " outside " << half.max_outside);
    REQUIRE(same.band > 50u);
    CHECK(same.max_band < 2e-3f);
    CHECK(half.moved_band * 10u > half.band); // the run-up line moved
    CHECK(half.max_outside < 2e-3f);           // foam stays inside the shore band

    // The CPU run-up mirror agrees: half a period apart the run-up differs, a period apart it repeats.
    const Vec2 p(3.0f, 1.0f);
    CHECK(std::abs(render::water::shore_runup(render::water::shore_phase(water, p, t0)) -
                   render::water::shore_runup(render::water::shore_phase(water, p, t0 + period))) < 1e-3f);
    REQUIRE(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Crest foam appears only on choppy waves (Jacobian)", "[pbr][water][foam][vulkan]") {
    water_test::Rig rig;
    if (!rig.init(true)) return;
    const auto cam = water_test::camera(Vec3(0.0f, 30.0f, 0.001f), Vec3(0.0f, 0.0f, 0.0f), rig.width, rig.height, true);
    render::PbrLightData dark = water_test::sun_light(0.0f); // no sun glints: foam is the bright part
    // Pixels a crest_foam_intensity of 1 brightens compared to 0 (same waves).
    const auto foam_pixels = [&](f32 choppiness) {
        render::PbrWaterData w{.time_seconds = 5.0f,
                               .wave_height_m = 1.2f,
                               .wave_length_m = 8.0f,
                               .choppiness = choppiness,
                               .shore_foam_depth_m = 0.0f,
                               .crest_foam_threshold = 0.0f,
                               .crest_foam_intensity = 0.0f,
                               .reflection_mode = render::WaterReflectionMode::Ibl};
        rig.pbr.set_water(w);
        const auto off = rig.render(cam, dark);
        w.crest_foam_intensity = 1.0f;
        rig.pbr.set_water(w);
        const auto on = rig.render(cam, dark);
        u32 foamy = 0;
        for (u32 y = 0; y < rig.height; ++y) {
            for (u32 x = 0; x < rig.width; ++x) {
                foamy += pbr_test::luminance(on.at(x, y)) > pbr_test::luminance(off.at(x, y)) + 0.005f ? 1u : 0u;
            }
        }
        return foamy;
    };
    const u32 calm = foam_pixels(0.1f);
    const u32 choppy = foam_pixels(1.0f);
    INFO("foam pixels calm " << calm << " choppy " << choppy);
    CHECK(calm == 0u);
    CHECK(choppy > 100u);
    REQUIRE(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Shore foam mask scales shore foam per world XZ", "[pbr][water][foam][vulkan]") {
    water_test::Rig rig;
    if (!rig.init(true)) return;
    rig.seabed(129, 0.25f, Vec3(-16.0f, 0.0f, -16.0f), ramp_height);
    auto water = water_test::calm_water();
    water.wave_length_m = 16.0f;
    water.time_seconds = 10.3f;
    water.shore_foam_depth_m = 1.5f;
    water.shore_foam_intensity = 1.0f;
    const auto cam = water_test::camera(Vec3(-8.0f, 14.0f, 0.001f), Vec3(-8.0f, 0.0f, 0.0f), rig.width, rig.height, true);
    // 2 x 1 mask (R 0 | 255) over world x [-13, -12]: texel centers at x -12.75 and -12.25, clamped past them.
    const auto mask_tex = [&](u8 left, u8 right) {
        auto tex = rig.device->create_texture({.width = 2, .height = 1, .format = rhi::Format::RGBA8_UNORM,
                                               .debug_name = "test_water_foam_mask"});
        REQUIRE(tex.has_value());
        const std::vector<u8> texels = {left, left, left, 255u, right, right, right, 255u};
        REQUIRE(rig.device->upload_texture(*tex, texels).has_value());
        return *tex;
    };
    const auto render_with = [&](rhi::TextureHandle mask, f32 intensity) {
        auto w = water;
        w.shore_foam_intensity = intensity;
        w.shore_foam_mask_tex = mask;
        w.shore_foam_mask_rect = {-13.0f, -16.0f, 1.0f, 32.0f};
        rig.pbr.set_water(w);
        return rig.render(cam, water_test::sun_light());
    };
    const auto on = render_with({}, 1.0f);
    const auto off = render_with({}, 0.0f);
    const auto white = mask_tex(255u, 255u);
    const auto black = mask_tex(0u, 0u);
    const auto split = mask_tex(0u, 255u);
    const auto f_white = render_with(white, 1.0f);
    const auto f_black = render_with(black, 1.0f);
    const auto f_split = render_with(split, 1.0f);
    u32 white_diff = 0, black_diff = 0, foam_left = 0, foam_right = 0, split_left = 0, split_right = 0;
    for (u32 y = 0; y < rig.height; ++y) {
        for (u32 x = 0; x < rig.width; ++x) {
            white_diff += f_white.at(x, y) != on.at(x, y) ? 1u : 0u;
            black_diff += f_black.at(x, y) != off.at(x, y) ? 1u : 0u;
            const f32 wx = water_test::pixel_on_plane(cam, x, y, 0.0f).x;
            const bool foamy = on.at(x, y) != off.at(x, y);
            if (wx < -12.85f) {
                foam_left += foamy ? 1u : 0u;
                split_left += f_split.at(x, y) != off.at(x, y) ? 1u : 0u;
            } else if (wx > -12.15f) {
                foam_right += foamy ? 1u : 0u;
                split_right += f_split.at(x, y) != on.at(x, y) ? 1u : 0u;
            }
        }
    }
    INFO("white " << white_diff << " black " << black_diff << " foam left " << foam_left << " right " << foam_right
                  << " split left " << split_left << " right " << split_right);
    CHECK(white_diff == 0u); // mask 1: unmasked foam, bit-identical
    CHECK(black_diff == 0u); // mask 0: no shore foam, as intensity 0
    REQUIRE(foam_left > 20u);
    REQUIRE(foam_right > 20u);
    CHECK(split_left == 0u);
    CHECK(split_right == 0u);
    rig.device->wait_idle();
    for (auto t : {white, black, split}) rig.device->destroy_texture(t);
    REQUIRE(rig.device->validation_error_count() == 0u);
}

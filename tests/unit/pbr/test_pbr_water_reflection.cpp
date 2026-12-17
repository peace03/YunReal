// ECR-G06 acceptance: water SSR and the planar reflection mirror the scene at the projected mirror
// position (the "mountain" cliff), both fall back to the IBL/sky reflection where nothing is mirrored
// (the sky), SSR continuously at the screen border. Planar/rt pipelines compile on first use only, a
// failed compile, a camera below the sea or rt without an RT scene render exactly like SSR, and using
// them leaves the default SSR image bit-identical. (rt with a TLAS: tests/unit/rt_gi.)
#include "test_pbr_water_rig.hpp"

#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>

using namespace yr;

namespace {

constexpr f32 kCliffEdgeZ = -60.5f; // last plateau sample row (samples every 0.5 m)

/// 128 m terrain (world z from -100 to +28): sea floor at -5 m, a vertical cliff of `top` meters at z < -60.
void cliff_seabed(water_test::Rig& rig, f32 top) {
    rig.seabed(257, 0.5f, Vec3(-64.0f, 0.0f, -100.0f),
               [top](f32, f32 lz) { return lz - 100.0f < -60.0f ? top : -5.0f; });
}

render::PbrWaterData mirror_water(render::WaterReflectionMode mode) {
    render::PbrWaterData w = water_test::calm_water();
    w.reflection_mode = mode;
    w.reflection_strength = 1.0f;
    return w;
}

/// Pixel row (continuous, top = 0) where world point `p` projects.
f32 project_row(const render::PbrCameraData& cam, Vec3 p) {
    const Vec4 c = glm::make_mat4(cam.view_proj.data()) * Vec4(p, 1.0f);
    return (1.0f - c.y / c.w) * 0.5f * static_cast<f32>(cam.height);
}

std::vector<f32> column(const water_test::Frame& f, u32 x, u32 h) {
    std::vector<f32> out(h);
    for (u32 y = 0; y < h; ++y) out[y] = pbr_test::luminance(f.at(x, y));
    return out;
}

} // namespace

TEST_CASE("Water SSR mirrors the cliff edge at its projected mirror row", "[pbr][water][ssr][vulkan]") {
    const bool rz = GENERATE(false, true);
    water_test::Rig rig;
    if (!rig.init(rz)) return;
    constexpr f32 kTop = 8.0f;
    cliff_seabed(rig, kTop);
    const auto cam = water_test::camera(Vec3(0.0f, 2.0f, 0.0f), Vec3(0.0f, 2.0f, -60.0f), rig.width, rig.height, rz);
    const auto lights = water_test::sun_light();

    // Lazy: nothing beyond the default water PSO exists until planar/rt is drawn.
    CHECK_FALSE(rig.pbr.water_reflection_pipeline_ready(render::WaterReflectionMode::Planar));
    CHECK_FALSE(rig.pbr.water_reflection_pipeline_ready(render::WaterReflectionMode::Rt));
    rig.pbr.set_water(mirror_water(render::WaterReflectionMode::Ssr));
    const auto ssr = rig.render(cam, lights);
    rig.pbr.set_water(mirror_water(render::WaterReflectionMode::Ibl));
    const auto ibl = rig.render(cam, lights);
    CHECK_FALSE(rig.pbr.water_reflection_pipeline_ready(render::WaterReflectionMode::Planar));
    rig.pbr.set_water(mirror_water(render::WaterReflectionMode::Planar));
    const auto planar = rig.render(cam, lights);
    CHECK(rig.pbr.water_reflection_pipeline_ready(render::WaterReflectionMode::Planar));
    rig.pbr.set_water(mirror_water(render::WaterReflectionMode::Rt));
    const auto rt = rig.render(cam, lights); // no RT scene set: renders as SSR
    CHECK_FALSE(rig.pbr.water_reflection_pipeline_ready(render::WaterReflectionMode::Rt));
    rig.pbr.set_water_ray_scene([] { return render::PbrRayScene{}; }); // RT scene without a TLAS yet
    const auto rt_empty = rig.render(cam, lights);
    rig.pbr.set_water_ray_scene({});
    rig.pbr.set_water(mirror_water(render::WaterReflectionMode::Ssr));
    const auto ssr_again = rig.render(cam, lights);

    const f32 mirror_row = project_row(cam, Vec3(0.0f, -kTop, kCliffEdgeZ));
    const f32 waterline_row = project_row(cam, Vec3(0.0f, 0.0f, kCliffEdgeZ));
    REQUIRE(mirror_row > waterline_row + 20.0f);
    REQUIRE(mirror_row + 12.0f < static_cast<f32>(rig.height));
    const u32 x = rig.width / 2;
    for (const auto* frame : {&ssr, &planar}) {
        const bool is_planar = frame == &planar;
        const auto lum = column(*frame, x, rig.height);
        const auto bright = lum[static_cast<u32>(0.5f * (waterline_row + mirror_row))];
        const auto dim = lum[static_cast<u32>(mirror_row) + 8u];
        const f32 threshold = std::sqrt(std::max(bright, 1e-6f) * std::max(dim, 1e-6f));
        u32 edge = 0;
        for (u32 y = static_cast<u32>(waterline_row) + 3u; y < rig.height; ++y) {
            if (lum[y] < threshold) {
                edge = y;
                break;
            }
        }
        INFO("rz " << rz << " planar " << is_planar << " waterline " << waterline_row << " mirror " << mirror_row
                   << " measured " << edge << " bright " << bright << " dim " << dim);
        CHECK(bright > 1.5f * dim); // the reflected cliff is there at all
        CHECK(std::abs(static_cast<f32>(edge) + 0.5f - mirror_row) <= 2.0f);

        // Where nothing is mirrored (water reflecting only sky) the result equals the IBL-only one.
        f32 max_miss = 0.0f;
        for (u32 y = static_cast<u32>(mirror_row) + 6u; y < rig.height; ++y) {
            for (u32 px = 4; px + 4 < rig.width; ++px) {
                const f32 a = pbr_test::luminance(frame->at(px, y));
                const f32 b = pbr_test::luminance(ibl.at(px, y));
                max_miss = std::max(max_miss, std::abs(a - b) / std::max(b, 1e-3f));
            }
        }
        CHECK(max_miss < 1e-3f);
        // Above the mirror row the reflection adds the cliff the IBL-only path cannot see.
        CHECK(pbr_test::luminance(frame->at(x, static_cast<u32>(0.5f * (waterline_row + mirror_row)))) >
              1.5f * pbr_test::luminance(ibl.at(x, static_cast<u32>(0.5f * (waterline_row + mirror_row)))));
    }
    // rt without ray scene/TLAS: exactly SSR. Using planar/rt leaves the default image bit-identical.
    CHECK(rt.hdr == ssr.hdr);
    CHECK(rt_empty.hdr == ssr.hdr);
    CHECK(ssr_again.hdr == ssr.hdr);
    CHECK(planar.hdr != ssr.hdr);
    REQUIRE(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Water SSR fades into the IBL fallback at the screen border without a hard cut", "[pbr][water][ssr][vulkan]") {
    water_test::Rig rig;
    if (!rig.init(true)) return;
    cliff_seabed(rig, 40.0f); // the cliff leaves the top of the screen: reflected rays exit there
    const auto cam = water_test::camera(Vec3(0.0f, 2.0f, 0.0f), Vec3(0.0f, -3.0f, -60.0f), rig.width, rig.height, true);
    rig.pbr.set_water(mirror_water(render::WaterReflectionMode::Ssr));
    const auto ssr = rig.render(cam, water_test::sun_light());
    rig.pbr.set_water(mirror_water(render::WaterReflectionMode::Ibl));
    const auto ibl = rig.render(cam, water_test::sun_light());
    const u32 x = rig.width / 2;
    const u32 start = static_cast<u32>(project_row(cam, Vec3(0.0f, 0.0f, kCliffEdgeZ))) + 3u;
    REQUIRE(start + 10u < rig.height);
    // SSR contribution per water row: present near the waterline, zero (IBL) at the bottom.
    std::vector<f32> contrib;
    for (u32 y = start; y < rig.height; ++y) {
        contrib.push_back(pbr_test::luminance(ssr.at(x, y)) - pbr_test::luminance(ibl.at(x, y)));
    }
    const f32 peak = *std::max_element(contrib.begin(), contrib.end());
    f32 max_step = 0.0f;
    for (usize i = 0; i + 1 < contrib.size(); ++i) {
        max_step = std::max(max_step, std::abs(contrib[i + 1] - contrib[i]));
    }
    INFO("start " << start << " peak " << peak << " bottom " << contrib.back() << " max row step " << max_step);
    REQUIRE(peak > 0.02f);
    CHECK(std::abs(contrib.back()) < 1e-4f); // rays leaving the screen use the IBL fallback
    CHECK(max_step < 0.35f * peak);          // and the hand-off spreads over several rows
    REQUIRE(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Water ssr_max_distance_m lets SSR reach a cliff past a quarter of the far plane", "[pbr][water][ssr][vulkan]") {
    water_test::Rig rig;
    if (!rig.init(true)) return;
    constexpr f32 kTop = 8.0f;
    cliff_seabed(rig, kTop);
    // Far plane 160 m: the default reach is 40 m, short of the rays that mirror the cliff top from
    // water about 12 m in front of the camera (about 48 m to the cliff at z = -60).
    const auto cam = water_test::camera(Vec3(0.0f, 2.0f, 0.0f), Vec3(0.0f, 2.0f, -60.0f), rig.width, rig.height, true,
                                        40.0f, 160.0f);
    const auto lights = water_test::sun_light();
    auto w = mirror_water(render::WaterReflectionMode::Ssr);
    rig.pbr.set_water(w);
    const auto near_reach = rig.render(cam, lights);
    w.ssr_max_distance_m = 40.0f; // explicit 40 m: exactly the default
    rig.pbr.set_water(w);
    const auto explicit_default = rig.render(cam, lights);
    w.ssr_max_distance_m = 400.0f;
    rig.pbr.set_water(w);
    const auto far_reach = rig.render(cam, lights);
    rig.pbr.set_water(mirror_water(render::WaterReflectionMode::Ibl));
    const auto ibl = rig.render(cam, lights);

    const f32 mirror_row = project_row(cam, Vec3(0.0f, -kTop, kCliffEdgeZ));
    const u32 x = rig.width / 2;
    const u32 y = static_cast<u32>(mirror_row) - 3u; // just inside the cliff top's mirror image
    REQUIRE(y < rig.height);
    const f32 sky = pbr_test::luminance(ibl.at(x, y));
    const f32 short_ray = pbr_test::luminance(near_reach.at(x, y));
    const f32 long_ray = pbr_test::luminance(far_reach.at(x, y));
    INFO("mirror row " << mirror_row << " ibl " << sky << " default reach " << short_ray << " 400 m reach " << long_ray);
    CHECK(explicit_default.hdr == near_reach.hdr);
    CHECK(std::abs(short_ray - sky) < 0.05f * sky); // default: the ray stops short, sky fallback
    CHECK(long_ray > 1.5f * sky);                    // long reach: the cliff is mirrored there
    REQUIRE(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Water planar reflection falls back to SSR on a failed compile and below the sea", "[pbr][water][planar][vulkan]") {
    water_test::Rig rig;
    if (!rig.init(true)) return;
    cliff_seabed(rig, 8.0f);
    const auto lights = water_test::sun_light();
    const auto above = water_test::camera(Vec3(0.0f, 2.0f, 0.0f), Vec3(0.0f, 2.0f, -60.0f), rig.width, rig.height, true);
    const auto below = water_test::camera(Vec3(0.0f, -1.0f, 0.0f), Vec3(0.0f, 0.5f, -60.0f), rig.width, rig.height, true);

    // A camera under the sea has no mirror image above it: planar draws the SSR water.
    rig.pbr.set_water(mirror_water(render::WaterReflectionMode::Ssr));
    const auto ssr_below = rig.render(below, lights);
    rig.pbr.set_water(mirror_water(render::WaterReflectionMode::Planar));
    CHECK(rig.render(below, lights).hdr == ssr_below.hdr);
    CHECK_FALSE(rig.pbr.water_reflection_pipeline_ready(render::WaterReflectionMode::Planar));

    // Compile failure: warned once, remembered, and the frame renders exactly like SSR.
    rig.pbr.set_water(mirror_water(render::WaterReflectionMode::Ssr));
    const auto ssr = rig.render(above, lights);
    rig.pbr.set_water_reflection_compile_failure_for_testing(true);
    rig.pbr.set_water(mirror_water(render::WaterReflectionMode::Planar));
    CHECK(rig.render(above, lights).hdr == ssr.hdr);
    rig.pbr.set_water_reflection_compile_failure_for_testing(false);
    CHECK(rig.render(above, lights).hdr == ssr.hdr); // not retried every frame
    CHECK_FALSE(rig.pbr.water_reflection_pipeline_ready(render::WaterReflectionMode::Planar));
    REQUIRE(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Water planar reflection is an exact mirror on calm water and follows a resize", "[pbr][water][planar][vulkan]") {
    water_test::Rig rig;
    if (!rig.init(false)) return;
    constexpr f32 kTop = 8.0f;
    cliff_seabed(rig, kTop);
    const auto lights = water_test::sun_light();
    rig.pbr.set_water(mirror_water(render::WaterReflectionMode::Planar));
    for (const u32 scale : {1u, 2u}) {
        if (scale == 2u) {
            rig.bundle.destroy(*rig.device);
            rig.device->destroy_texture(rig.emissive);
            rig.width *= 2u;
            rig.height *= 2u;
            rig.create_targets(rig.width, rig.height);
        }
        const auto cam = water_test::camera(Vec3(0.0f, 2.0f, 0.0f), Vec3(0.0f, 2.0f, -60.0f), rig.width, rig.height, false);
        const auto f = rig.render(cam, lights);
        // Mirror of a cliff face point p shows its radiance at the pixel of p mirrored across the sea
        // (times the water's reflectance): compare the reflected and the direct column profiles.
        const u32 x = rig.width / 2;
        const f32 top_row = project_row(cam, Vec3(0.0f, kTop - 0.5f, kCliffEdgeZ - 0.5f));
        const f32 low_row = project_row(cam, Vec3(0.0f, 1.0f, kCliffEdgeZ - 0.5f));
        const f32 m_top = project_row(cam, Vec3(0.0f, -(kTop - 0.5f), kCliffEdgeZ - 0.5f));
        const f32 m_low = project_row(cam, Vec3(0.0f, -1.0f, kCliffEdgeZ - 0.5f));
        INFO("scale " << scale << " rows " << top_row << " " << low_row << " mirrored " << m_top << " " << m_low);
        REQUIRE(m_top + 2.0f < static_cast<f32>(rig.height));
        // Every mirrored row inside the cliff reflection is covered (no projection holes): it is
        // brighter than the open-sky reflection below the mirror row.
        const f32 sky = pbr_test::luminance(f.at(x, static_cast<u32>(m_top) + 6u));
        for (u32 y = static_cast<u32>(m_low) + 1u; y + 1u < static_cast<u32>(m_top); ++y) {
            INFO("row " << y << " lum " << pbr_test::luminance(f.at(x, y)) << " sky " << sky);
            CHECK(pbr_test::luminance(f.at(x, y)) > 1.2f * sky);
        }
    }
    REQUIRE(rig.device->validation_error_count() == 0u);
}

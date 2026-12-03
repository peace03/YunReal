// ECR-G06 acceptance: water SSR mirrors the scene at the projected mirror position, falls back to the
// IBL/sky reflection where rays miss (continuously at the screen border), and planar/rt modes fall
// back safely to SSR.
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

    rig.pbr.set_water(mirror_water(render::WaterReflectionMode::Ssr));
    const auto ssr = rig.render(cam, lights);
    rig.pbr.set_water(mirror_water(render::WaterReflectionMode::Ibl));
    const auto ibl = rig.render(cam, lights);
    rig.pbr.set_water(mirror_water(render::WaterReflectionMode::Planar));
    const auto planar = rig.render(cam, lights);
    rig.pbr.set_water(mirror_water(render::WaterReflectionMode::Rt));
    const auto rt = rig.render(cam, lights);

    const f32 mirror_row = project_row(cam, Vec3(0.0f, -kTop, kCliffEdgeZ));
    const f32 waterline_row = project_row(cam, Vec3(0.0f, 0.0f, kCliffEdgeZ));
    REQUIRE(mirror_row > waterline_row + 20.0f);
    REQUIRE(mirror_row + 12.0f < static_cast<f32>(rig.height));
    const u32 x = rig.width / 2;
    const auto lum = column(ssr, x, rig.height);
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
    INFO("rz " << rz << " waterline " << waterline_row << " mirror " << mirror_row << " measured " << edge
               << " bright " << bright << " dim " << dim);
    CHECK(bright > 1.5f * dim); // the reflected cliff is there at all
    CHECK(std::abs(static_cast<f32>(edge) + 0.5f - mirror_row) <= 2.0f);

    // Where rays miss (water reflecting only sky) SSR equals the IBL-only result.
    f32 max_miss = 0.0f;
    for (u32 y = static_cast<u32>(mirror_row) + 6u; y < rig.height; ++y) {
        for (u32 px = 4; px + 4 < rig.width; ++px) {
            const f32 a = pbr_test::luminance(ssr.at(px, y));
            const f32 b = pbr_test::luminance(ibl.at(px, y));
            max_miss = std::max(max_miss, std::abs(a - b) / std::max(b, 1e-3f));
        }
    }
    CHECK(max_miss < 1e-3f);
    // Above the mirror row SSR adds the cliff the IBL-only path cannot see.
    CHECK(pbr_test::luminance(ssr.at(x, static_cast<u32>(0.5f * (waterline_row + mirror_row)))) >
          1.5f * pbr_test::luminance(ibl.at(x, static_cast<u32>(0.5f * (waterline_row + mirror_row)))));
    // planar / rt are not implemented: they render exactly like SSR.
    CHECK(planar.hdr == ssr.hdr);
    CHECK(rt.hdr == ssr.hdr);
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
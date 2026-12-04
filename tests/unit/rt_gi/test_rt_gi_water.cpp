// ECR-G06 acceptance (RT reflection): the water "rt" mode traces the RT-GI TLAS where SSR misses, so
// an emissive ceiling above the top of the screen (no SSR can see it) appears in the water, while
// rays that miss everything keep the SSR/IBL result. An acceleration-structure-only RtGiPipeline is
// enough, a failed compile renders exactly like SSR, and the sync-validated device stays clean.
#include "../pbr/test_pbr_water_rig.hpp"

#include "yunreal/render/rt_gi_pipeline.hpp"

#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>

using namespace yr;

namespace {

/// Pixel row (continuous, top = 0) where world point `p` projects; NaN-free for points in front.
f32 project_row(const render::PbrCameraData& cam, Vec3 p) {
    const Vec4 c = glm::make_mat4(cam.view_proj.data()) * Vec4(p, 1.0f);
    return (1.0f - c.y / c.w) * 0.5f * static_cast<f32>(cam.height);
}

struct Quad {
    rhi::BufferHandle vb{};
    rhi::BufferHandle ib{};
};

/// Downward-facing quad at height y over x in [-40, 40], z in [z0, z1] (positions only, stride 12).
Quad make_ceiling(rhi::IRhiDevice& device, f32 y, f32 z0, f32 z1) {
    const std::array<f32, 12> verts{-40.0f, y, z0, 40.0f, y, z0, 40.0f, y, z1, -40.0f, y, z1};
    const std::array<u32, 6> idx{0, 1, 2, 0, 2, 3};
    auto vb = device.create_buffer({.size_bytes = sizeof(verts), .vertex_buffer = true, .accel_struct_build_input = true});
    auto ib = device.create_buffer({.size_bytes = sizeof(idx), .index_buffer = true, .accel_struct_build_input = true});
    REQUIRE(vb.has_value());
    REQUIRE(ib.has_value());
    REQUIRE(device.upload_buffer(*vb, std::span(reinterpret_cast<const u8*>(verts.data()), sizeof(verts))).has_value());
    REQUIRE(device.upload_buffer(*ib, std::span(reinterpret_cast<const u8*>(idx.data()), sizeof(idx))).has_value());
    return {*vb, *ib};
}

render::PbrWaterData water(render::WaterReflectionMode mode) {
    render::PbrWaterData w = water_test::calm_water();
    w.reflection_mode = mode;
    w.reflection_strength = 1.0f;
    return w;
}

} // namespace

TEST_CASE("Water rt reflection shows an emissive ceiling above the screen that SSR cannot see",
          "[rt_gi][water][rt][vulkan]") {
    const bool rz = GENERATE(false, true);
    water_test::Rig rig;
    if (!rig.init(rz)) return;
    auto& device = *rig.device;
    if (!device.capabilities().ray_query_supported) {
        // RT-less GPU: no RT scene can exist; "rt" renders exactly like "ssr".
        const auto cam = water_test::camera(Vec3(0.0f, 2.0f, 0.0f), Vec3(0.0f, 0.0f, -10.0f), rig.width, rig.height, rz);
        rig.pbr.set_water(water(render::WaterReflectionMode::Ssr));
        const auto ssr = rig.render(cam, water_test::sun_light());
        rig.pbr.set_water(water(render::WaterReflectionMode::Rt));
        CHECK(rig.render(cam, water_test::sun_light()).hdr == ssr.hdr);
        SKIP("VK_KHR_ray_query unavailable: fallback checked only");
    }

    render::RtGiPipeline rt;
    REQUIRE(rt.initialize(device, {.enable_shadows = false,
                                   .enable_reflections = false,
                                   .enable_diffuse_gi = false,
                                   .reversed_z = rz})
                .has_value());
    constexpr f32 kCeilingY = 20.0f;
    const Quad quad = make_ceiling(device, kCeilingY, -30.0f, -70.0f);
    const std::vector<render::RtDrawItem> draws{{.vertex_buffer = quad.vb,
                                                 .index_buffer = quad.ib,
                                                 .vertex_count = 4,
                                                 .vertex_stride_bytes = 12,
                                                 .index_count = 6,
                                                 .base_color = {0.0f, 0.0f, 0.0f, 1.0f},
                                                 .emissive = {20.0f, 20.0f, 20.0f}}};
    const auto build = [&](rhi::IRhiCommandList& cmd) {
        REQUIRE(rt.build_acceleration_structures(device, cmd, draws).has_value());
    };
    rig.pbr.set_water_ray_scene([&rt] { return rt.ray_scene(); });

    const auto cam = water_test::camera(Vec3(0.0f, 2.0f, 0.0f), Vec3(0.0f, 0.0f, -10.0f), rig.width, rig.height, rz);
    // The whole ceiling lies above the top of the screen.
    for (const f32 z : {-30.0f, -70.0f}) {
        REQUIRE(project_row(cam, Vec3(0.0f, kCeilingY, z)) < 0.0f);
    }
    const auto lights = water_test::sun_light();
    rig.pbr.set_water(water(render::WaterReflectionMode::Ssr));
    const auto ssr = rig.render(cam, lights, {}, build);
    rig.pbr.set_water(water(render::WaterReflectionMode::Rt));
    const auto traced = rig.render(cam, lights, {}, build);
    CHECK(rig.pbr.water_reflection_pipeline_ready(render::WaterReflectionMode::Rt));
    CHECK(rt.stats().tlas_instance_count == 1u);

    // Water d m ahead reflects rays that reach y = 20 at z = -11 d: d = 3.5-5.5 hits the ceiling.
    const u32 x = rig.width / 2;
    u32 hit_rows = 0;
    for (const f32 d : {3.5f, 4.5f, 5.5f}) {
        const f32 row = project_row(cam, Vec3(0.0f, 0.0f, -d));
        REQUIRE(row < static_cast<f32>(rig.height));
        const u32 y = static_cast<u32>(row);
        const f32 a = pbr_test::luminance(traced.at(x, y));
        const f32 b = pbr_test::luminance(ssr.at(x, y));
        INFO("rz " << rz << " d " << d << " row " << y << " rt " << a << " ssr " << b);
        CHECK(a > 2.0f * b);
        hit_rows += a > 2.0f * b ? 1u : 0u;
    }
    CHECK(hit_rows == 3u);
    // Far water (rays pass far beyond the ceiling) keeps the SSR/IBL fallback.
    for (const f32 d : {40.0f, 80.0f}) {
        const u32 y = static_cast<u32>(project_row(cam, Vec3(0.0f, 0.0f, -d)));
        const f32 a = pbr_test::luminance(traced.at(x, y));
        const f32 b = pbr_test::luminance(ssr.at(x, y));
        INFO("rz " << rz << " far d " << d << " rt " << a << " ssr " << b);
        CHECK(std::abs(a - b) <= 1e-3f * std::max(b, 1e-3f));
    }
    CHECK(device.validation_error_count() == 0u);

    device.wait_idle();
    rt.destroy(device);
    device.destroy_buffer(quad.vb);
    device.destroy_buffer(quad.ib);
}

TEST_CASE("Water rt reflection compile failure renders exactly like SSR", "[rt_gi][water][rt][vulkan]") {
    water_test::Rig rig;
    if (!rig.init(true)) return;
    auto& device = *rig.device;
    if (!device.capabilities().ray_query_supported) {
        SKIP("VK_KHR_ray_query unavailable");
    }
    render::RtGiPipeline rt;
    REQUIRE(rt.initialize(device, {.enable_shadows = false,
                                   .enable_reflections = false,
                                   .enable_diffuse_gi = false,
                                   .reversed_z = true})
                .has_value());
    const Quad quad = make_ceiling(device, 20.0f, -30.0f, -70.0f);
    const std::vector<render::RtDrawItem> draws{{.vertex_buffer = quad.vb,
                                                 .index_buffer = quad.ib,
                                                 .vertex_count = 4,
                                                 .vertex_stride_bytes = 12,
                                                 .index_count = 6,
                                                 .emissive = {20.0f, 20.0f, 20.0f}}};
    const auto build = [&](rhi::IRhiCommandList& cmd) {
        REQUIRE(rt.build_acceleration_structures(device, cmd, draws).has_value());
    };
    rig.pbr.set_water_ray_scene([&rt] { return rt.ray_scene(); });
    const auto cam = water_test::camera(Vec3(0.0f, 2.0f, 0.0f), Vec3(0.0f, 0.0f, -10.0f), rig.width, rig.height, true);
    rig.pbr.set_water(water(render::WaterReflectionMode::Ssr));
    const auto ssr = rig.render(cam, water_test::sun_light(), {}, build);
    rig.pbr.set_water_reflection_compile_failure_for_testing(true);
    rig.pbr.set_water(water(render::WaterReflectionMode::Rt));
    CHECK(rig.render(cam, water_test::sun_light(), {}, build).hdr == ssr.hdr);
    CHECK_FALSE(rig.pbr.water_reflection_pipeline_ready(render::WaterReflectionMode::Rt));
    CHECK(device.validation_error_count() == 0u);

    device.wait_idle();
    rt.destroy(device);
    device.destroy_buffer(quad.vb);
    device.destroy_buffer(quad.ib);
}

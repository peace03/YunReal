#include "rt_test_scene.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace yr;
using namespace yr::pbr_test;
using namespace rt_test;

TEST_CASE("RtGi BLAS/TLAS build, shadows, reflections, GI and cleanup", "[rt_gi][rt][vulkan]") {
    auto dev = make_device();
    auto& device = *dev;
    render::RtGiPipeline rt;
    REQUIRE(rt.initialize(device, {.gi_rays_per_pixel = 8}).has_value());
    if (!device.capabilities().ray_query_supported) {
        CHECK_FALSE(rt.stats().ray_query_supported);
        auto cmd = device.create_command_list();
        REQUIRE(cmd.has_value());
        auto r = rt.build_acceleration_structures(device, **cmd, std::span<const render::RtDrawItem>{});
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == ErrorCode::UnsupportedFeature);
        return;
    }

    render::PbrPipeline pbr;
    REQUIRE(pbr.initialize(device, {.shadow_map_resolution = 256, .ibl_env_size = 32}).has_value());
    Scene scene;
    build_scene(device, scene);
    Targets t = make_targets(device);
    const auto camera = make_test_camera(kW, kH);
    const auto lights = sun_down();

    auto cmd_ret = device.create_command_list();
    REQUIRE(cmd_ret.has_value());
    auto& cmd = **cmd_ret;
    cmd.begin();
    REQUIRE(pbr.render_gbuffer(device, cmd, camera, scene.pbr, t.gbuf.targets).has_value());
    REQUIRE(rt.execute_all(device, cmd, camera, lights, scene.rt,
                           {t.gbuf.targets.depth, t.gbuf.targets.normal,
                            t.gbuf.targets.roughness_metallic},
                           {t.shadows, t.refl, t.gi})
                .has_value());
    cmd.end();
    REQUIRE(device.submit(cmd).has_value());
    device.wait_idle();

    SECTION("acceleration structure stats") {
        const auto st = rt.stats();
        CHECK(st.ray_query_supported);
        CHECK(st.blas_count >= 1);
        CHECK(st.tlas_instance_count >= 2);
        CHECK(st.tlas_instance_count == 3);
    }

    SECTION("shadow geometry") {
        auto rb = device.readback_texture(t.shadows);
        REQUIRE(rb.has_value());
        const auto shadowed = project(camera, {0.0f, 0.0f, 0.6f});
        const auto lit = project(camera, {0.0f, 0.0f, 1.8f});
        INFO("rb size " << rb->size() << " shadowed " << shadowed[0] << "," << shadowed[1]
                        << " lit " << lit[0] << "," << lit[1]);
        REQUIRE(shadowed[0] < kW);
        REQUIRE(shadowed[1] < kH);
        REQUIRE(lit[0] < kW);
        REQUIRE(lit[1] < kH);
        REQUIRE(rb->size() >= static_cast<size_t>(kW) * kH * 2u);
        CHECK(read_r16(*rb, shadowed[0], shadowed[1]) < 0.1f);
        CHECK(read_r16(*rb, lit[0], lit[1]) > 0.9f);
    }

    SECTION("reflections and diffuse GI are finite and positive") {
        auto rr = device.readback_texture(t.refl);
        auto gr = device.readback_texture(t.gi);
        REQUIRE(rr.has_value());
        REQUIRE(gr.has_value());
        const auto p = project(camera, {-1.0f, 0.0f, 1.8f});
        const auto q = project(camera, {0.5f, 0.0f, 1.5f});
        for (const auto& px : {p, q}) {
            REQUIRE(px[0] < kW);
            REQUIRE(px[1] < kH);
            const auto refl = read_rgba16f(*rr, kW, px[0], px[1]);
            const auto gi = read_rgba16f(*gr, kW, px[0], px[1]);
            for (u32 i = 0; i < 3; ++i) {
                CHECK(std::isfinite(refl[i]));
                CHECK(std::isfinite(gi[i]));
            }
            CHECK(luminance(refl) > 0.0f);
            CHECK(luminance(gi) > 0.0f);
        }
        f32 sum = 0.0f;
        for (u32 y = 0; y < kH; ++y) {
            for (u32 x = 0; x < kW; ++x) {
                const auto gi = read_rgba16f(*gr, kW, x, y);
                REQUIRE(std::isfinite(gi[0] + gi[1] + gi[2]));
                sum += gi[0] + gi[1] + gi[2];
            }
        }
        CHECK(sum > 0.0f);
    }

    CHECK(device.validation_error_count() == 0);

    rt.destroy(device);
    CHECK(rt.stats().blas_count == 0);
    pbr.destroy(device);
    device.destroy_texture(t.shadows);
    device.destroy_texture(t.refl);
    device.destroy_texture(t.gi);
    t.gbuf.destroy(device);
    device.destroy_buffer(scene.cube.vb);
    device.destroy_buffer(scene.cube.ib);
    device.wait_idle();
    CHECK(device.validation_error_count() == 0);
}

TEST_CASE("RtGi runs through RenderGraph without validation errors", "[rt_gi][rt][rdg][vulkan]") {
    auto dev = make_device();
    auto& device = *dev;
    if (!device.capabilities().ray_query_supported) {
        SKIP("Ray query unavailable.");
    }
    render::RtGiPipeline rt;
    REQUIRE(rt.initialize(device).has_value());
    render::PbrPipeline pbr;
    REQUIRE(pbr.initialize(device, {.shadow_map_resolution = 256, .ibl_env_size = 32}).has_value());
    Scene scene;
    build_scene(device, scene);
    const auto camera = make_test_camera(kW, kH);
    const auto lights = sun_down();

    render::RenderGraph graph;
    REQUIRE(pbr.register_with_rdg(graph, camera, lights, scene.pbr).has_value());
    REQUIRE(rt.register_with_rdg(graph, camera, lights, scene.rt).has_value());
    REQUIRE(graph.compile(device, kW, kH).has_value());

    auto cmd_ret = device.create_command_list();
    REQUIRE(cmd_ret.has_value());
    auto& cmd = **cmd_ret;
    cmd.begin();
    REQUIRE(graph.execute(device, cmd).has_value());
    cmd.end();
    REQUIRE(device.submit(cmd).has_value());
    device.wait_idle();

    auto rb = device.readback_texture(graph.get_texture("rt_shadows"));
    REQUIRE(rb.has_value());
    const auto shadowed = project(camera, {0.0f, 0.0f, 0.6f});
    CHECK(read_r16(*rb, shadowed[0], shadowed[1]) < 0.1f);
    auto gi = device.readback_texture(graph.get_texture("gi_irradiance"));
    REQUIRE(gi.has_value());
    CHECK(device.validation_error_count() == 0);

    graph.release_gpu_resources(device);
    rt.destroy(device);
    pbr.destroy(device);
    device.destroy_buffer(scene.cube.vb);
    device.destroy_buffer(scene.cube.ib);
    device.wait_idle();
    CHECK(device.validation_error_count() == 0);
}

TEST_CASE("RtGi deforming BLAS refits while earlier frames are still in flight (item 207)",
          "[rt_gi][rt][vulkan][207]") {
    auto dev = make_device();
    auto& device = *dev;
    render::RtGiPipeline rt;
    REQUIRE(rt.initialize(device, {.gi_rays_per_pixel = 1}).has_value());
    if (!device.capabilities().ray_query_supported) return;
    Scene scene;
    build_scene(device, scene);
    std::vector<render::RtDrawItem> draws{scene.rt[1]};
    draws[0].update = render::RtGeometryUpdate::Refit;
    // submit_async never waits: frame 2.. record while frame 1 (holding the first build) may still
    // run. Queue order makes the refit safe, so only the first frame builds. Frame 2 is a URO-skipped
    // frame (Static: nothing recorded for the known-built deforming BLAS).
    std::vector<std::unique_ptr<rhi::IRhiCommandList>> lists;
    for (u32 f = 0; f < 6; ++f) {
        draws[0].update = f == 1 ? render::RtGeometryUpdate::Static : render::RtGeometryUpdate::Refit;
        auto cmd = device.create_command_list();
        REQUIRE(cmd.has_value());
        (*cmd)->begin();
        REQUIRE(rt.build_acceleration_structures(device, **cmd, draws).has_value());
        (*cmd)->end();
        REQUIRE(device.submit_async(**cmd).has_value());
        lists.push_back(std::move(*cmd));
    }
    device.wait_idle();
    CHECK(rt.stats().blas_builds == 1);
    CHECK(rt.stats().blas_refits == 4);
    CHECK(rt.stats().tlas_instance_count == 1);
    CHECK(device.validation_error_count() == 0);
    rt.destroy(device);
    device.destroy_buffer(scene.cube.vb);
    device.destroy_buffer(scene.cube.ib);
    device.wait_idle();
}

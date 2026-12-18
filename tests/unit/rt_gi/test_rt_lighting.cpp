#include "rt_test_scene.hpp"

#include "yunreal/render/rt_gi_pipeline.hpp"
#include "yunreal/render/rt_lighting.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace yr;
using namespace yr::pbr_test;
using namespace rt_test;

namespace {

// Mean RGBA16F colour over a 5x5 window around `c` (full-resolution texture of kW x kH).
std::array<f32, 4> mean5(const std::vector<u8>& buf, std::array<u32, 2> c) {
    REQUIRE(c[0] >= 2u);
    REQUIRE(c[1] >= 2u);
    REQUIRE(c[0] + 2u < kW);
    REQUIRE(c[1] + 2u < kH);
    std::array<f32, 4> sum{};
    for (u32 y = c[1] - 2; y <= c[1] + 2; ++y) {
        for (u32 x = c[0] - 2; x <= c[0] + 2; ++x) {
            const auto v = read_rgba16f(buf, kW, x, y);
            for (u32 i = 0; i < 4; ++i) sum[i] += v[i] / 25.0f;
        }
    }
    return sum;
}

bool all_finite(const std::vector<u8>& buf) {
    for (u32 y = 0; y < kH; ++y) {
        for (u32 x = 0; x < kW; ++x) {
            const auto v = read_rgba16f(buf, kW, x, y);
            if (!std::isfinite(v[0] + v[1] + v[2] + v[3])) return false;
        }
    }
    return true;
}

struct LightingRun {
    std::vector<u8> probe;  // PbrExternalLighting::diffuse_irradiance after the last frame
    std::vector<u8> direct; // PbrExternalLighting::direct_radiance
    std::vector<u8> hdr;    // hdr_lit
    render::RtLightingStats stats{};
};

// PBR + RT accel (RtGiPipeline) + RtLightingPipeline in one graph, `frames` submits like the runtime.
LightingRun run(rhi::IRhiDevice& device, const Scene& scene, const render::PbrLightData& lights,
                const render::ProbeGiSettings& probe, const render::ManyLightsSettings& many, u32 frames) {
    render::PbrPipeline pbr;
    REQUIRE(pbr.initialize(device, {.shadow_map_resolution = 256, .ibl_env_size = 32}).has_value());
    render::RtGiPipeline rt;
    REQUIRE(rt.initialize(device, {.enable_reflections = false, .gi_rays_per_pixel = 4}).has_value());
    render::RtLightingPipeline rtl;
    REQUIRE(rtl.initialize(device, false).has_value());
    auto ext = rtl.prepare(device, kW, kH, probe, many);
    REQUIRE(ext.has_value());
    pbr.set_external_lighting(*ext);

    const auto camera = make_test_camera(kW, kH);
    render::RenderGraph graph;
    REQUIRE(pbr.register_with_rdg(graph, camera, lights, scene.pbr).has_value());
    REQUIRE(rt.register_with_rdg(graph, camera, lights, scene.rt).has_value());
    REQUIRE(rtl.register_with_rdg(graph, camera, lights, [&rt] { return rt.ray_scene(); }).has_value());
    REQUIRE(graph.mark_output("hdr_lit").has_value());
    REQUIRE(graph.compile(device, kW, kH).has_value());
    for (u32 f = 0; f < frames; ++f) {
        auto cmd = device.create_command_list();
        REQUIRE(cmd.has_value());
        (*cmd)->begin();
        REQUIRE(graph.execute(device, **cmd).has_value());
        (*cmd)->end();
        REQUIRE(device.submit(**cmd).has_value());
        device.wait_idle();
    }
    LightingRun out;
    if (ext->diffuse_irradiance.is_valid()) out.probe = *device.readback_texture(ext->diffuse_irradiance);
    if (ext->direct_radiance.is_valid()) out.direct = *device.readback_texture(ext->direct_radiance);
    out.hdr = *device.readback_texture(graph.get_texture("hdr_lit"));
    out.stats = rtl.stats();
    graph.release_gpu_resources(device);
    rtl.destroy(device);
    rt.destroy(device);
    pbr.destroy(device);
    return out;
}

render::PbrLightData lamp_above_slab() {
    render::PbrLightData l = sun_down();
    l.sun.intensity_lux = 0.0f; // point light only
    ecs::PointLight p{};
    p.color = {1.0f, 1.0f, 1.0f};
    p.intensity_lumens = 4000.0f;
    p.radius = 10.0f;
    p.source_radius = 0.05f;
    l.point_lights.push_back(p);
    l.point_light_positions.push_back({0.0f, 2.2f, 0.4f});
    return l;
}

} // namespace

TEST_CASE("RtLighting defaults record nothing", "[rt_gi][rt_lighting][vulkan]") {
    auto dev = make_device();
    render::RtLightingPipeline rtl;
    if (!dev->capabilities().ray_query_supported) {
        CHECK_FALSE(rtl.initialize(*dev, false).has_value());
        return;
    }
    REQUIRE(rtl.initialize(*dev, false).has_value());
    auto ext = rtl.prepare(*dev, kW, kH, {}, {});
    REQUIRE(ext.has_value());
    CHECK(ext->token.empty());
    CHECK_FALSE(ext->diffuse_irradiance.is_valid());
    CHECK_FALSE(ext->direct_radiance.is_valid());
    render::RenderGraph graph;
    REQUIRE(rtl.register_with_rdg(graph, make_test_camera(kW, kH), sun_down(), {}).has_value());
    CHECK_FALSE(graph.get_texture("rt_lighting_token").is_valid());
    rtl.destroy(*dev);
}

TEST_CASE("RtLighting probe GI: bounce and colour bleed, no NaN", "[rt_gi][rt_lighting][vulkan]") {
    auto dev = make_device();
    if (!dev->capabilities().ray_query_supported) return;
    Scene scene;
    build_scene(*dev, scene);
    for (const auto method : {render::ProbeGiMethod::Probes, render::ProbeGiMethod::HashCache}) {
        const auto r = run(*dev, scene, sun_down(), {.enabled = true, .method = method, .spacing_m = 1.0f}, {}, 24);
        REQUIRE(r.stats.probe_gi_active);
        REQUIRE(r.probe.size() == size_t{kW} * kH * 8u);
        CHECK(all_finite(r.probe));
        const auto camera = make_test_camera(kW, kH);
        // Floor under the slab: sun-shadowed, lit by the bounce off the sunlit floor around it.
        const auto under = mean5(r.probe, project(camera, {0.0f, 0.0f, 0.6f}));
        INFO("method " << static_cast<u32>(method) << " under " << under[0] << " " << under[1] << " " << under[3]);
        CHECK(under[3] > 0.25f); // coverage
        CHECK(luminance(under) > 0.01f);
        // The red emissive wall (x = -3) bleeds onto the floor near it more than far from it.
        const auto near_wall = mean5(r.probe, project(camera, {-0.8f, 0.0f, 1.6f}));
        const auto far_wall = mean5(r.probe, project(camera, {0.8f, 0.0f, 1.6f}));
        INFO("near " << near_wall[0] << " " << near_wall[1] << " far " << far_wall[0] << " " << far_wall[1]);
        CHECK(near_wall[0] / (near_wall[1] + 1e-3f) > far_wall[0] / (far_wall[1] + 1e-3f));
        CHECK(all_finite(r.hdr));
    }
}

TEST_CASE("RtLighting many lights: ray-traced point-light shadow", "[rt_gi][rt_lighting][vulkan]") {
    auto dev = make_device();
    if (!dev->capabilities().ray_query_supported) return;
    Scene scene;
    build_scene(*dev, scene);
    const auto camera = make_test_camera(kW, kH);
    const auto shadowed_px = project(camera, {0.0f, 0.0f, 0.6f}); // under the slab, light above it
    const auto lit_px = project(camera, {0.0f, 0.0f, 1.8f});
    for (const bool reuse : {true, false}) {
        const auto r = run(*dev, scene, lamp_above_slab(), {},
                           {.enabled = true, .spatial_samples = reuse ? 3u : 0u, .temporal_reuse = reuse}, 12);
        REQUIRE(r.stats.many_lights_active);
        CHECK(r.stats.lights == 1u);
        REQUIRE(r.direct.size() == size_t{kW} * kH * 8u);
        CHECK(all_finite(r.direct));
        const f32 shadowed = luminance(mean5(r.direct, shadowed_px));
        const f32 lit = luminance(mean5(r.direct, lit_px));
        INFO("reuse " << reuse << " shadowed " << shadowed << " lit " << lit);
        CHECK(lit > 0.01f);
        CHECK(shadowed < lit * 0.2f);
    }
}

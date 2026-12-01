#include "../pbr/pbr_test_helpers.hpp"

#include "yunreal/render/rt_gi_pipeline.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace yr;
using namespace yr::pbr_test;

namespace {

constexpr u32 kW = 128;
constexpr u32 kH = 128;

struct GpuMesh {
    rhi::BufferHandle vb{};
    rhi::BufferHandle ib{};
    u32 vertex_count = 0;
    u32 index_count = 0;
};

GpuMesh upload_rt_mesh(rhi::IRhiDevice& device, const asset::MeshAsset& mesh) {
    const auto vb_bytes = std::span<const u8>(reinterpret_cast<const u8*>(mesh.vertices.data()),
                                              mesh.vertices.size() * sizeof(asset::Vertex));
    const auto ib_bytes = std::span<const u8>(reinterpret_cast<const u8*>(mesh.indices.data()),
                                              mesh.indices.size() * sizeof(u32));
    auto vb = device.create_buffer({.size_bytes = vb_bytes.size(),
                                    .vertex_buffer = true,
                                    .accel_struct_build_input = true,
                                    .debug_name = "rt_test_vb"});
    auto ib = device.create_buffer({.size_bytes = ib_bytes.size(),
                                    .index_buffer = true,
                                    .accel_struct_build_input = true,
                                    .debug_name = "rt_test_ib"});
    REQUIRE(vb.has_value());
    REQUIRE(ib.has_value());
    REQUIRE(device.upload_buffer(*vb, vb_bytes).has_value());
    REQUIRE(device.upload_buffer(*ib, ib_bytes).has_value());
    return {*vb, *ib, static_cast<u32>(mesh.vertices.size()), static_cast<u32>(mesh.indices.size())};
}

Mat4 trs(Vec3 pos, Vec3 scale) {
    return glm::translate(Mat4(1.0f), pos) * glm::scale(Mat4(1.0f), scale);
}

struct Scene {
    GpuMesh cube;
    std::vector<render::RtDrawItem> rt;
    std::vector<render::PbrDrawItem> pbr;

    void add(const Mat4& m, std::array<f32, 4> color, std::array<f32, 3> emissive = {0, 0, 0}) {
        rt.push_back({.vertex_buffer = cube.vb,
                      .index_buffer = cube.ib,
                      .vertex_count = cube.vertex_count,
                      .vertex_stride_bytes = sizeof(asset::Vertex),
                      .index_count = cube.index_count,
                      .model_matrix = to_array(m),
                      .base_color = color,
                      .emissive = emissive,
                      .roughness = 0.5f,
                      .metallic = 0.0f});
        pbr.push_back({.model_matrix = to_array(m),
                       .prev_model_matrix = to_array(m),
                       .vertex_buffer = cube.vb,
                       .index_buffer = cube.ib,
                       .index_count = cube.index_count,
                       .material = {.base_color_factor = color,
                                    .metallic_factor = 0.0f,
                                    .roughness_factor = 0.5f}});
    }
};

// Floor top at y=0, slab hovering at y=1, red emissive wall at x=-3.
void build_scene(rhi::IRhiDevice& device, Scene& s) {
    // Distinct buffers per instance would hide BLAS caching; the shared cube exercises it.
    s.cube = upload_rt_mesh(device, asset::create_procedural_cube(1.0f));
    s.add(trs({0, -0.1f, 0}, {10, 0.2f, 10}), {0.6f, 0.6f, 0.6f, 1});
    s.add(trs({0, 1.0f, 0}, {2, 0.2f, 2}), {0.8f, 0.8f, 0.2f, 1});
    s.add(trs({-3, 2, 0}, {0.2f, 4, 10}), {0.9f, 0.1f, 0.1f, 1}, {1.5f, 0.1f, 0.1f});
}

render::PbrLightData sun_down() {
    render::PbrLightData l{};
    l.sun.color = {1.0f, 1.0f, 1.0f};
    l.sun.intensity_lux = 100000.0f;
    l.sun_direction = {0.0f, -1.0f, 0.0f};
    return l;
}

// Maps a world point to the pixel the RT shader samples (ndc.y flipped).
std::array<u32, 2> project(const render::PbrCameraData& cam, Vec3 p) {
    const Mat4 vp = glm::make_mat4(cam.view_proj.data());
    const Vec4 c = vp * Vec4(p, 1.0f);
    const f32 nx = c.x / c.w;
    const f32 ny = c.y / c.w;
    return {static_cast<u32>((nx * 0.5f + 0.5f) * kW), static_cast<u32>((1.0f - ny) * 0.5f * kH)};
}

f32 read_r16(const std::vector<u8>& buf, u32 x, u32 y) {
    u16 raw = 0;
    std::memcpy(&raw, buf.data() + (static_cast<size_t>(y) * kW + x) * 2u, 2u);
    return half_to_float(raw);
}

struct Targets {
    GbufferTargetBundle gbuf;
    rhi::TextureHandle shadows{}, refl{}, gi{};
};

Targets make_targets(rhi::IRhiDevice& device) {
    Targets t;
    t.gbuf = GbufferTargetBundle::create(device, kW, kH);
    auto mk = [&](rhi::Format f, const char* n) {
        auto r = device.create_texture(
            {.width = kW, .height = kH, .format = f, .uav = true, .debug_name = n});
        REQUIRE(r.has_value());
        return *r;
    };
    t.shadows = mk(rhi::Format::R16_FLOAT, "rt_shadows_t");
    t.refl = mk(rhi::Format::RGBA16_FLOAT, "rt_refl_t");
    t.gi = mk(rhi::Format::RGBA16_FLOAT, "rt_gi_t");
    return t;
}

std::unique_ptr<rhi::IRhiDevice> make_device() {
    auto d = rhi::create_rhi_device({.headless = true, .enable_validation = true});
    REQUIRE(d.has_value());
    return std::move(*d);
}

} // namespace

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

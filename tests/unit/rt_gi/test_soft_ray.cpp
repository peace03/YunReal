// Phase G4-c: compute BVH of the software probe GI, against brute force and against ray query.
#include "rt_test_scene.hpp"

#include "yunreal/render/rt_lighting.hpp"
#include "yunreal/render/soft_ray_scene.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <random>

using namespace yr;
using namespace yr::pbr_test;
using namespace rt_test;

namespace {

bool hit_triangle(const render::SoftBvhTriangle& tri, Vec3 o, Vec3 d, f32& t) {
    const Vec3 v0(tri.v0[0], tri.v0[1], tri.v0[2]), e1(tri.e1[0], tri.e1[1], tri.e1[2]), e2(tri.e2[0], tri.e2[1], tri.e2[2]);
    const Vec3 p = glm::cross(d, e2);
    const f32 det = glm::dot(e1, p);
    if (det == 0.0f) return false;
    const Vec3 s = o - v0;
    const f32 u = glm::dot(s, p) / det;
    const Vec3 q = glm::cross(s, e1);
    const f32 v = glm::dot(d, q) / det;
    const f32 hit = glm::dot(e2, q) / det;
    if (u < 0.0f || v < 0.0f || u + v > 1.0f || hit < 0.0f || hit >= t) return false;
    t = hit;
    return true;
}

f32 trace_bvh(const render::SoftBvh& bvh, Vec3 o, Vec3 d) {
    f32 t = std::numeric_limits<f32>::max();
    std::vector<u32> stack{0u};
    while (!stack.empty()) {
        const auto& n = bvh.nodes[stack.back()];
        stack.pop_back();
        f32 t0 = 0.0f, t1 = t;
        for (int a = 0; a < 3; ++a) {
            const f32 x = (n.lo[static_cast<usize>(a)] - o[a]) / d[a];
            const f32 y = (n.hi[static_cast<usize>(a)] - o[a]) / d[a];
            t0 = (std::max)(t0, (std::min)(x, y));
            t1 = (std::min)(t1, (std::max)(x, y));
        }
        if (t0 > t1 * 1.000001f) continue;
        if (n.count == 0) {
            stack.push_back(n.first);
            stack.push_back(n.first + 1);
        }
        for (u32 i = 0; i < n.count; ++i) hit_triangle(bvh.triangles[n.first + i], o, d, t);
    }
    return t;
}

asset::MeshAsset random_mesh(u32 triangles, bool degenerate) {
    std::mt19937 rng(7);
    std::uniform_real_distribution<f32> u(-1.0f, 1.0f);
    asset::MeshAsset m;
    for (u32 i = 0; i < triangles; ++i) {
        const Vec3 c = degenerate ? Vec3(0.0f) : Vec3(u(rng), u(rng), u(rng)) * 5.0f;
        for (u32 k = 0; k < 3; ++k) {
            const Vec3 p = c + Vec3(u(rng), u(rng), u(rng)) * 0.3f;
            m.indices.push_back(static_cast<u32>(m.vertices.size()));
            m.vertices.push_back({.position = {p.x, p.y, p.z}});
        }
    }
    return m;
}

struct ProbeRun {
    std::vector<u8> probe;
    render::RtLightingStats stats;
};

ProbeRun run_probe_gi(rhi::IRhiDevice& device, const Scene& scene, bool software) {
    render::PbrPipeline pbr;
    REQUIRE(pbr.initialize(device, {.shadow_map_resolution = 256, .ibl_env_size = 32}).has_value());
    render::RtGiPipeline rt;
    render::SoftRayScene soft;
    render::RtLightingPipeline rtl;
    REQUIRE(rtl.initialize(device, false, software).has_value());
    CHECK(rtl.software_trace() == software);
    const auto camera = make_test_camera(kW, kH);
    const auto cube = asset::create_procedural_cube(1.0f);
    if (software) {
        std::vector<render::SoftRayInstance> instances;
        for (const auto& d : scene.rt) {
            instances.push_back({.mesh_key = 1, .mesh = &cube, .model_matrix = d.model_matrix,
                                 .base_color = {d.base_color[0], d.base_color[1], d.base_color[2]}, .emissive = d.emissive,
                                 .roughness = d.roughness, .metallic = d.metallic});
        }
        REQUIRE(soft.update(device, instances, camera.position).has_value());
        CHECK(soft.stats().meshes == 1u);
        CHECK(soft.stats().instances == scene.rt.size());
        CHECK(soft.stats().triangles == cube.indices.size() / 3u);
        rtl.set_soft_scene(soft.buffers());
    } else {
        REQUIRE(rt.initialize(device, {.enable_reflections = false, .enable_diffuse_gi = false}).has_value());
    }
    // ReSTIR DI has no software path: asking for it must neither fail nor bind anything.
    auto ext = rtl.prepare(device, kW, kH, {.enabled = true, .spacing_m = 1.0f}, {.enabled = software});
    REQUIRE(ext.has_value());
    CHECK_FALSE(ext->direct_radiance.is_valid());
    pbr.set_external_lighting(*ext);
    render::RenderGraph graph;
    const auto lights = sun_down();
    REQUIRE(pbr.register_with_rdg(graph, camera, lights, scene.pbr).has_value());
    if (!software) REQUIRE(rt.register_with_rdg(graph, camera, lights, scene.rt).has_value());
    REQUIRE(rtl.register_with_rdg(graph, camera, lights, [&] { return software ? render::PbrRayScene{} : rt.ray_scene(); }).has_value());
    REQUIRE(graph.mark_output("hdr_lit").has_value());
    REQUIRE(graph.compile(device, kW, kH).has_value());
    for (u32 f = 0; f < 24; ++f) {
        auto cmd = device.create_command_list();
        REQUIRE(cmd.has_value());
        (*cmd)->begin();
        REQUIRE(graph.execute(device, **cmd).has_value());
        (*cmd)->end();
        REQUIRE(device.submit(**cmd).has_value());
        device.wait_idle();
    }
    ProbeRun out{.probe = *device.readback_texture(ext->diffuse_irradiance), .stats = rtl.stats()};
    graph.release_gpu_resources(device);
    rtl.destroy(device);
    soft.destroy(device);
    rt.destroy(device);
    pbr.destroy(device);
    return out;
}

} // namespace

TEST_CASE("Soft BVH finds the same closest hit as brute force", "[rt_gi][soft_bvh]") {
    const auto mesh = random_mesh(3000, false);
    const auto bvh = render::build_soft_bvh(mesh, mesh.indices);
    REQUIRE(bvh.triangles.size() == 3000u);
    CHECK(bvh.max_depth() <= render::kSoftBvhMaxDepth);
    std::mt19937 rng(11);
    std::uniform_real_distribution<f32> u(-1.0f, 1.0f);
    u32 hits = 0;
    for (int i = 0; i < 2000; ++i) {
        const Vec3 o = Vec3(u(rng), u(rng), u(rng)) * 6.0f;
        const Vec3 d = glm::normalize(Vec3(u(rng), u(rng), u(rng)) + Vec3(1e-4f));
        f32 expected = std::numeric_limits<f32>::max();
        for (const auto& tri : bvh.triangles) hit_triangle(tri, o, d, expected);
        const f32 got = trace_bvh(bvh, o, d);
        REQUIRE(got == expected);
        hits += got < 1e30f ? 1u : 0u;
    }
    CHECK(hits > 200u);
}

TEST_CASE("Soft BVH stays bounded on degenerate input and drops bad triangles", "[rt_gi][soft_bvh]") {
    // All centres nearly equal, plus one exactly repeated triangle: SAH cannot separate them.
    auto mesh = random_mesh(5000, true);
    for (u32 i = 0; i < 6000; ++i) mesh.indices.push_back(i % 3u);
    const usize good = mesh.indices.size() / 3u;
    mesh.indices.insert(mesh.indices.end(), {0u, 1u, 9'999'999u});
    mesh.vertices.push_back({.position = {std::nanf(""), 0.0f, 0.0f}});
    mesh.indices.insert(mesh.indices.end(), {0u, 1u, static_cast<u32>(mesh.vertices.size() - 1)});
    const auto bvh = render::build_soft_bvh(mesh, mesh.indices);
    CHECK(bvh.triangles.size() == good);
    CHECK(bvh.max_depth() <= render::kSoftBvhMaxDepth);
    CHECK(render::build_soft_bvh({}, {}).nodes.empty());
}

TEST_CASE("Software probe GI matches the ray query probes", "[rt_gi][soft_bvh][vulkan]") {
    auto dev = make_device();
    Scene scene;
    build_scene(*dev, scene);
    const auto soft = run_probe_gi(*dev, scene, true);
    REQUIRE(soft.stats.probe_gi_active);
    CHECK_FALSE(soft.stats.many_lights_active);
    REQUIRE(soft.probe.size() == size_t{kW} * kH * 8u);
    if (dev->capabilities().ray_query_supported) {
        const auto hard = run_probe_gi(*dev, scene, false);
        f64 error = 0.0, sum = 0.0;
        for (u32 y = 0; y < kH; ++y) {
            for (u32 x = 0; x < kW; ++x) {
                const auto a = read_rgba16f(soft.probe, kW, x, y);
                const auto b = read_rgba16f(hard.probe, kW, x, y);
                REQUIRE(std::isfinite(a[0] + a[1] + a[2] + a[3]));
                for (usize k = 0; k < 3; ++k) {
                    error += std::abs(f64{a[k]} - f64{b[k]});
                    sum += b[k];
                }
            }
        }
        INFO("relative error " << error / sum);
        REQUIRE(sum > 0.0);
        CHECK(error / sum < 0.01); // same rays, same scene: only grazing edges may differ
    }
    CHECK(dev->validation_error_count() == 0u);
}

TEST_CASE("Software probe GI runs on a device created without ray tracing", "[rt_gi][soft_bvh][vulkan]") {
    auto dev = rhi::create_rhi_device({.headless = true, .enable_validation = true, .prefer_ray_query = false});
    REQUIRE(dev.has_value());
    REQUIRE_FALSE((*dev)->capabilities().ray_query_supported);
    Scene scene;
    scene.cube = upload_rt_mesh(**dev, asset::create_procedural_cube(1.0f)); // asks for BLAS input: ignored here
    scene.add(trs({0, -0.1f, 0}, {10, 0.2f, 10}), {0.6f, 0.6f, 0.6f, 1});
    scene.add(trs({0, 1.0f, 0}, {2, 0.2f, 2}), {0.8f, 0.8f, 0.2f, 1});
    const auto r = run_probe_gi(**dev, scene, true);
    CHECK(r.stats.probe_gi_active);
    CHECK((*dev)->validation_error_count() == 0u);
}

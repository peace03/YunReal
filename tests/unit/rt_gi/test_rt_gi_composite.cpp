#include "rt_test_scene.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>
#include <string_view>

using namespace yr;
using namespace yr::pbr_test;
using namespace rt_test;

namespace {

using Readbacks = std::vector<std::vector<u8>>;

// Registers PBR (+ RT-GI when given) into one graph and executes it `frames` times, one submit
// per frame like the runtime. Returns the readback of `resource` after the last two frames.
// `extents` (optional) receives the rt_reflections / gi_irradiance texture extents.
Readbacks run_frames(rhi::IRhiDevice& device, render::PbrPipeline& pbr, render::RtGiPipeline* rt,
                     const Scene& scene, u32 frames, std::string_view resource,
                     std::array<UVec2, 2>* extents = nullptr, UVec2 size = {kW, kH}) {
    const auto camera = make_test_camera(size.x, size.y);
    const auto lights = sun_down();
    render::RenderGraph graph;
    REQUIRE(pbr.register_with_rdg(graph, camera, lights, scene.pbr).has_value());
    if (rt != nullptr) {
        REQUIRE(rt->register_with_rdg(graph, camera, lights, scene.rt).has_value());
    }
    REQUIRE(graph.mark_output(resource).has_value());
    REQUIRE(graph.compile(device, size.x, size.y).has_value());
    Readbacks out;
    for (u32 f = 0; f < frames; ++f) {
        auto cmd = device.create_command_list();
        REQUIRE(cmd.has_value());
        (*cmd)->begin();
        REQUIRE(graph.execute(device, **cmd).has_value());
        (*cmd)->end();
        REQUIRE(device.submit(**cmd).has_value());
        device.wait_idle();
        if (f + 2 >= frames) {
            auto rb = device.readback_texture(graph.get_texture(resource));
            REQUIRE(rb.has_value());
            out.push_back(std::move(*rb));
        }
    }
    if (extents != nullptr) {
        *extents = {device.texture_extent(graph.get_texture("rt_reflections")),
                    device.texture_extent(graph.get_texture("gi_irradiance"))};
    }
    graph.release_gpu_resources(device);
    return out;
}

// Mean RGBA16F colour over a 5x5 window around the pixel `p` projects to.
std::array<f32, 4> window_mean(const std::vector<u8>& buf, std::array<u32, 2> c, u32 w = kW) {
    std::array<f32, 4> sum{};
    for (u32 y = c[1] - 2; y <= c[1] + 2; ++y) {
        for (u32 x = c[0] - 2; x <= c[0] + 2; ++x) {
            const auto v = read_rgba16f(buf, w, x, y);
            for (u32 i = 0; i < 4; ++i) {
                sum[i] += v[i] / 25.0f;
            }
        }
    }
    return sum;
}

u32 count_non_finite(const std::vector<u8>& buf, UVec2 size = {kW, kH}) {
    u32 bad = 0;
    for (u32 y = 0; y < size.y; ++y) {
        for (u32 x = 0; x < size.x; ++x) {
            const auto v = read_rgba16f(buf, size.x, x, y);
            bad += std::isfinite(v[0] + v[1] + v[2] + v[3]) ? 0u : 1u;
        }
    }
    return bad;
}

// Mean |a - b| luminance (temporal flicker) and mean |a - 3x3 mean| (spatial noise) over the
// lower half of the image, which is all floor.
std::array<f32, 2> noise_metrics(const std::vector<u8>& a, const std::vector<u8>& b) {
    f32 temporal = 0.0f;
    f32 spatial = 0.0f;
    u32 n = 0;
    for (u32 y = kH / 2; y < kH - 1; ++y) {
        for (u32 x = 1; x < kW - 1; ++x) {
            const f32 la = luminance(read_rgba16f(a, kW, x, y));
            temporal += std::abs(la - luminance(read_rgba16f(b, kW, x, y)));
            f32 local = 0.0f;
            for (u32 j = y - 1; j <= y + 1; ++j) {
                for (u32 i = x - 1; i <= x + 1; ++i) {
                    local += luminance(read_rgba16f(a, kW, i, j)) / 9.0f;
                }
            }
            spatial += std::abs(la - local);
            ++n;
        }
    }
    return {temporal / static_cast<f32>(n), spatial / static_cast<f32>(n)};
}

struct Fixture {
    std::unique_ptr<rhi::IRhiDevice> dev = make_device();
    render::PbrPipeline pbr;
    Scene scene;

    bool init(f32 floor_roughness = 0.5f, f32 floor_metallic = 0.0f) {
        if (!dev->capabilities().ray_query_supported) {
            return false;
        }
        REQUIRE(pbr.initialize(*dev, {.shadow_map_resolution = 256, .ibl_env_size = 32})
                    .has_value());
        build_scene(*dev, scene, floor_roughness, floor_metallic);
        return true;
    }
    ~Fixture() {
        pbr.destroy(*dev);
        if (scene.cube.vb.is_valid()) {
            dev->destroy_buffer(scene.cube.vb);
            dev->destroy_buffer(scene.cube.ib);
        }
        dev->wait_idle();
    }
};

// Floor point lit by the sun, 1.8 m from the red emissive wall and inside the view.
constexpr Vec3 kFloorNearWall{-1.2f, 0.0f, 0.8f};

} // namespace

TEST_CASE("RtGi composite adds diffuse colour bleeding to hdr_lit",
          "[rt_gi][rt][composite][vulkan]") {
    Fixture fx;
    if (!fx.init()) {
        SKIP("Ray query unavailable.");
    }
    auto& device = *fx.dev;
    render::RtGiPipeline rt;
    REQUIRE(rt.initialize(device, {.enable_reflections = false, .gi_rays_per_pixel = 4})
                .has_value());

    const auto base = run_frames(device, fx.pbr, nullptr, fx.scene, 1, "hdr_lit").back();
    const auto lit = run_frames(device, fx.pbr, &rt, fx.scene, 8, "hdr_lit").back();
    CHECK(count_non_finite(lit) == 0u);

    const auto px = project(make_test_camera(kW, kH), kFloorNearWall);
    const auto a = window_mean(base, px);
    const auto b = window_mean(lit, px);
    INFO("base " << a[0] << "," << a[1] << "," << a[2] << " rt " << b[0] << "," << b[1] << ","
                 << b[2]);
    // Red bounce light from the emissive wall shifts the grey floor toward red.
    CHECK(b[0] / b[1] > (a[0] / a[1]) * 1.05f);
    CHECK(b[0] > a[0]);
    CHECK(device.validation_error_count() == 0);
    rt.destroy(device);
}

TEST_CASE("RtGi composite adds traced reflections on a glossy metal floor",
          "[rt_gi][rt][composite][vulkan]") {
    Fixture fx;
    if (!fx.init(0.1f, 1.0f)) {
        SKIP("Ray query unavailable.");
    }
    auto& device = *fx.dev;
    render::RtGiPipeline rt;
    REQUIRE(rt.initialize(device, {.enable_diffuse_gi = false}).has_value());

    const auto base = run_frames(device, fx.pbr, nullptr, fx.scene, 1, "hdr_lit").back();
    const auto lit = run_frames(device, fx.pbr, &rt, fx.scene, 4, "hdr_lit").back();
    CHECK(count_non_finite(lit) == 0u);

    const auto px = project(make_test_camera(kW, kH), kFloorNearWall);
    const auto a = window_mean(base, px);
    const auto b = window_mean(lit, px);
    INFO("base " << a[0] << "," << a[1] << "," << a[2] << " rt " << b[0] << "," << b[1] << ","
                 << b[2]);
    // The mirror-like floor now reflects the red wall instead of the environment.
    CHECK(b[0] > a[0] + 0.1f);
    CHECK(b[0] / (b[2] + 1e-3f) > a[0] / (a[2] + 1e-3f));
    CHECK(device.validation_error_count() == 0);
    rt.destroy(device);
}

TEST_CASE("RtGi spatio-temporal denoiser converges multi-frame noise",
          "[rt_gi][rt][denoise][vulkan]") {
    Fixture fx;
    if (!fx.init()) {
        SKIP("Ray query unavailable.");
    }
    auto& device = *fx.dev;
    auto run = [&](bool denoise) {
        render::RtGiPipeline rt;
        REQUIRE(rt.initialize(device, {.enable_reflections = false,
                                       .gi_rays_per_pixel = 1,
                                       .enable_denoiser = denoise})
                    .has_value());
        auto frames = run_frames(device, fx.pbr, &rt, fx.scene, 12, "gi_irradiance");
        rt.destroy(device);
        REQUIRE(frames.size() == 2u);
        CHECK(count_non_finite(frames[1]) == 0u);
        return noise_metrics(frames[1], frames[0]);
    };
    const auto raw = run(false);
    const auto filtered = run(true);
    INFO("raw temporal " << raw[0] << " spatial " << raw[1] << " | denoised temporal "
                         << filtered[0] << " spatial " << filtered[1]);
    REQUIRE(raw[0] > 0.0f);
    CHECK(filtered[0] < raw[0] * 0.3f);
    CHECK(filtered[1] < raw[1] * 0.5f);
    CHECK(device.validation_error_count() == 0);
}

TEST_CASE("RtGi denoiser is safe on a single headless frame", "[rt_gi][rt][denoise][vulkan]") {
    Fixture fx;
    if (!fx.init()) {
        SKIP("Ray query unavailable.");
    }
    auto& device = *fx.dev;
    render::RtGiPipeline rt;
    REQUIRE(rt.initialize(device).has_value());
    const auto frames = run_frames(device, fx.pbr, &rt, fx.scene, 1, "rt_reflections");
    CHECK(count_non_finite(frames.back()) == 0u);
    const auto hdr = run_frames(device, fx.pbr, &rt, fx.scene, 1, "hdr_lit");
    CHECK(count_non_finite(hdr.back()) == 0u);
    CHECK(device.validation_error_count() == 0);
    rt.destroy(device);
}

namespace {

// Mean |half - full| luminance relative to the mean full-res luminance, over pixels on a
// geometric edge (normal discontinuity or sky neighbour in the G-Buffer) and over the rest.
std::array<f32, 2> edge_interior_error(const std::vector<u8>& normals, const std::vector<u8>& half,
                                       const std::vector<u8>& full, UVec2 size) {
    const u32 w = size.x;
    f32 err[2] = {};
    f32 ref[2] = {};
    for (u32 y = 1; y < size.y - 1; ++y) {
        for (u32 x = 1; x < w - 1; ++x) {
            const auto n = read_rgba16f(normals, w, x, y);
            if (n[3] < 0.5f) {
                continue;
            }
            bool edge = false;
            const u32 nb[4][2] = {{x - 1, y}, {x + 1, y}, {x, y - 1}, {x, y + 1}};
            for (const auto& q : nb) {
                const auto m = read_rgba16f(normals, w, q[0], q[1]);
                edge |= m[3] < 0.5f || n[0] * m[0] + n[1] * m[1] + n[2] * m[2] < 0.7f;
            }
            const f32 lf = luminance(read_rgba16f(full, w, x, y));
            err[edge ? 0 : 1] += std::abs(luminance(read_rgba16f(half, w, x, y)) - lf);
            ref[edge ? 0 : 1] += lf;
        }
    }
    return {err[0] / (ref[0] + 1e-6f), err[1] / (ref[1] + 1e-6f)};
}

// RDG extent of a scale-0.5 resource (rounds half away from zero: 129 -> 65, 127 -> 64).
UVec2 half_extent(UVec2 size) { return {(size.x + 1u) / 2u, (size.y + 1u) / 2u}; }

} // namespace

// Even and odd G-Buffer sizes: the trace <-> G-Buffer mapping must stay aligned for both.
TEST_CASE("RtGi half-res trace upsamples reflections into full-res hdr_lit",
          "[rt_gi][rt][composite][half_res][vulkan]") {
    const UVec2 size = GENERATE(UVec2(kW, kH), UVec2(129u, 127u));
    CAPTURE(size.x, size.y);
    Fixture fx;
    if (!fx.init(0.1f, 1.0f)) {
        SKIP("Ray query unavailable.");
    }
    auto& device = *fx.dev;
    auto lit = [&](bool half, std::array<UVec2, 2>* ext) {
        render::RtGiPipeline rt;
        REQUIRE(rt.initialize(device, {.enable_diffuse_gi = false, .half_res_trace = half})
                    .has_value());
        auto out = run_frames(device, fx.pbr, &rt, fx.scene, 4, "hdr_lit", ext, size).back();
        rt.destroy(device);
        return out;
    };
    const auto base =
        run_frames(device, fx.pbr, nullptr, fx.scene, 1, "hdr_lit", nullptr, size).back();
    const auto normals =
        run_frames(device, fx.pbr, nullptr, fx.scene, 1, "gbuffer_normal", nullptr, size).back();
    std::array<UVec2, 2> ext{};
    const auto half = lit(true, &ext);
    const auto full = lit(false, nullptr);

    CHECK(ext[0] == half_extent(size));
    CHECK(count_non_finite(half, size) == 0u);

    const auto px = project(make_test_camera(size.x, size.y), kFloorNearWall, size.x, size.y);
    const auto a = window_mean(base, px, size.x);
    const auto h = window_mean(half, px, size.x);
    const auto f = window_mean(full, px, size.x);
    INFO("base r " << a[0] << " half r " << h[0] << " full r " << f[0]);
    // Same red wall reflection as the full-res trace, within 25%.
    CHECK(h[0] > a[0] + 0.1f);
    CHECK(std::abs((h[0] - a[0]) - (f[0] - a[0])) < 0.25f * (f[0] - a[0]));

    // Edge-aware upsample: silhouettes stay as close to the full-res result as the interior
    // (measured: bilateral 0.26% vs 0.55% interior; plain bilinear bleeds to 0.99% at edges).
    const auto e = edge_interior_error(normals, half, full, size);
    INFO("relative error edge " << e[0] << " interior " << e[1]);
    CHECK(e[0] < e[1]);
    CHECK(e[0] < 0.02f);
    CHECK(device.validation_error_count() == 0);
}

TEST_CASE("RtGi half-res trace keeps diffuse colour bleeding", "[rt_gi][rt][composite][half_res][vulkan]") {
    const UVec2 size = GENERATE(UVec2(kW, kH), UVec2(129u, 127u));
    CAPTURE(size.x, size.y);
    Fixture fx;
    if (!fx.init()) {
        SKIP("Ray query unavailable.");
    }
    auto& device = *fx.dev;
    render::RtGiPipeline rt;
    REQUIRE(rt.initialize(device, {.enable_reflections = false,
                                   .gi_rays_per_pixel = 4,
                                   .half_res_trace = true})
                .has_value());
    std::array<UVec2, 2> ext{};
    const auto base =
        run_frames(device, fx.pbr, nullptr, fx.scene, 1, "hdr_lit", nullptr, size).back();
    const auto lit = run_frames(device, fx.pbr, &rt, fx.scene, 4, "hdr_lit", &ext, size).back();
    rt.destroy(device);

    CHECK(ext[1] == half_extent(size));
    CHECK(count_non_finite(lit, size) == 0u);
    const auto px = project(make_test_camera(size.x, size.y), kFloorNearWall, size.x, size.y);
    const auto a = window_mean(base, px, size.x);
    const auto b = window_mean(lit, px, size.x);
    INFO("base " << a[0] << "," << a[1] << "," << a[2] << " rt " << b[0] << "," << b[1] << ","
                 << b[2]);
    CHECK(b[0] / b[1] > (a[0] / a[1]) * 1.05f);
    CHECK(b[0] > a[0]);
    CHECK(device.validation_error_count() == 0);
}

TEST_CASE("RtGi half-res without shadows and with fewer a-trous iterations stays valid",
          "[rt_gi][rt][composite][half_res][vulkan]") {
    const u32 iterations = GENERATE(0u, 1u, 2u);
    CAPTURE(iterations);
    Fixture fx;
    if (!fx.init()) {
        SKIP("Ray query unavailable.");
    }
    auto& device = *fx.dev;
    render::RtGiPipeline rt;
    REQUIRE(rt.initialize(device, {.enable_shadows = false,
                                   .gi_rays_per_pixel = 4,
                                   .half_res_trace = true,
                                   .atrous_iterations = iterations})
                .has_value());
    const auto base = run_frames(device, fx.pbr, nullptr, fx.scene, 1, "hdr_lit").back();
    const auto lit = run_frames(device, fx.pbr, &rt, fx.scene, 4, "hdr_lit").back();
    rt.destroy(device);

    CHECK(count_non_finite(lit) == 0u);
    const auto px = project(make_test_camera(kW, kH), kFloorNearWall, kW, kH);
    const auto a = window_mean(base, px, kW);
    const auto b = window_mean(lit, px, kW);
    CHECK(b[0] / b[1] > (a[0] / a[1]) * 1.05f); // GI colour bleeding still composited
    CHECK(device.validation_error_count() == 0);
}

#include "yunreal/render/gpu_particles.hpp"

#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <array>
#include <cmath>
#include <cstring>
#include <vector>

using namespace yr;
using namespace yr::render;

namespace {

constexpr u32 kW = 128;
constexpr u32 kH = 128;

f32 half_to_float(u16 h) {
    const u32 sign = (h >> 15) & 1u;
    const u32 exp = (h >> 10) & 0x1Fu;
    const u32 man = h & 0x3FFu;
    f32 v = exp == 0 ? std::ldexp(static_cast<f32>(man), -24)
                     : exp == 31 ? (man ? NAN : INFINITY)
                                 : std::ldexp(static_cast<f32>(man | 0x400u), static_cast<int>(exp) - 25);
    return sign ? -v : v;
}

PbrCameraData make_camera() {
    const Mat4 view = glm::lookAtRH(Vec3(0, 0, 0), Vec3(0, 0, -1), Vec3(0, 1, 0));
    const Mat4 proj = glm::perspectiveRH_ZO(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);
    const Mat4 vp = proj * view;
    PbrCameraData cam;
    std::memcpy(cam.view.data(), glm::value_ptr(view), 64);
    std::memcpy(cam.proj.data(), glm::value_ptr(proj), 64);
    std::memcpy(cam.view_proj.data(), glm::value_ptr(vp), 64);
    cam.width = kW;
    cam.height = kH;
    return cam;
}

struct FrameStats {
    u32 lit = 0;
    f64 cx = 0.0, cy = 0.0;
    std::vector<u8> mask; // per-pixel coverage (alpha != 0): independent of GPU blend/atomic ordering
};

FrameStats analyze(std::vector<u8> raw) {
    FrameStats s;
    REQUIRE(raw.size() == usize{kW} * kH * 8);
    for (u32 y = 0; y < kH; ++y) {
        for (u32 x = 0; x < kW; ++x) {
            u16 px[4];
            std::memcpy(px, &raw[(usize{y} * kW + x) * 8], 8);
            const f32 r = half_to_float(px[0]), g = half_to_float(px[1]), b = half_to_float(px[2]);
            s.mask.push_back((px[3] & 0x7FFFu) != 0 ? 1 : 0);
            if (r > 0.01f || g > 0.01f || b > 0.01f) {
                ++s.lit;
                s.cx += x;
                s.cy += y;
            }
        }
    }
    if (s.lit) {
        s.cx /= s.lit;
        s.cy /= s.lit;
    }
    return s;
}

/// Runs `frames` frames and returns per-frame analysis of the particle output texture.
std::vector<FrameStats> run_frames(rhi::IRhiDevice& device, u64 seed, int frames, f32 gravity_y,
                                   GpuParticleStats* last_stats = nullptr) {
    GpuParticles particles;
    REQUIRE(particles.initialize(device, {.max_particles = 4096, .max_emitters = 8, .seed = seed}).has_value());

    GpuParticleEmitter emitter;
    emitter.emitter.rate_per_sec = 600.0f;
    emitter.emitter.lifetime_sec = 2.0f;
    emitter.emitter.start_speed = 2.0f;
    emitter.emitter.start_size = 0.15f;
    emitter.emitter.start_color = {1.0f, 0.5f, 0.2f, 1.0f};
    emitter.emitter.gravity = {0.0f, gravity_y, 0.0f};
    emitter.world_position = {0.0f, 0.0f, -3.0f};

    RenderGraph graph;
    const auto cam = make_camera();
    std::vector<FrameStats> out;
    for (int f = 0; f < frames; ++f) {
        REQUIRE(particles.register_with_rdg(graph, cam, std::span(&emitter, 1), 1.0f / 30.0f).has_value());
        auto c = graph.compile(device, kW, kH);
        REQUIRE(c.has_value());
        auto cmd = device.create_command_list();
        REQUIRE(cmd.has_value());
        (*cmd)->begin();
        auto ex = graph.execute(device, **cmd);
        REQUIRE(ex.has_value());
        (*cmd)->end();
        REQUIRE(device.submit(**cmd).has_value());
        device.wait_idle();
        const auto tex = graph.get_texture("particles_color");
        REQUIRE(tex.is_valid());
        auto rb = device.readback_texture(tex);
        REQUIRE(rb.has_value());
        out.push_back(analyze(std::move(*rb)));
    }
    if (last_stats) *last_stats = particles.stats();
    graph.release_gpu_resources(device);
    particles.destroy(device);
    return out;
}

} // namespace

TEST_CASE("GpuParticles renders billboards, moves under gravity and is deterministic", "[vfx][particles][vulkan]") {
    auto dev_res = rhi::create_rhi_device({.backend = rhi::BackendKind::Vulkan, .headless = true,
                                           .enable_validation = true, .enable_gpu_timestamps = false});
    REQUIRE(dev_res.has_value());
    auto& device = *dev_res.value();

    GpuParticleStats stats;
    const auto a = run_frames(device, 42, 12, -9.81f, &stats);
    REQUIRE(a.size() == 12);

    CHECK(a[2].lit > 20);
    CHECK(a[11].lit > a[2].lit / 2);
    // Gravity pulls the cloud: its centroid keeps drifting in image space.
    CHECK(std::abs(a[11].cy - a[2].cy) > 1.0);

    // Without gravity the cloud stays centred, so the drift above is caused by the simulation.
    const auto still = run_frames(device, 42, 12, 0.0f);
    CHECK(std::abs(still[11].cy - still[2].cy) < std::abs(a[11].cy - a[2].cy));

    CHECK(stats.emitters == 1);
    CHECK(stats.alive_estimate > 100);
    CHECK(stats.alive_estimate <= 4096);

    // Same seed -> identical particle coverage (alpha-blend order depends on GPU atomics, so compare coverage); different seed -> different distribution.
    const auto b = run_frames(device, 42, 12, -9.81f);
    for (usize f = 0; f < a.size(); ++f) CHECK((a[f].mask == b[f].mask));
    const auto c = run_frames(device, 7, 12, -9.81f);
    CHECK((a[11].mask != c[11].mask));

    device.wait_idle();
    CHECK(device.validation_error_count() == 0);
}

TEST_CASE("GpuParticles keys spawn remainders by emitter id, reset empties the pool, missing anchor appends",
          "[vfx][particles][vulkan]") {
    auto dev_res = rhi::create_rhi_device({.backend = rhi::BackendKind::Vulkan, .headless = true,
                                           .enable_validation = true, .enable_gpu_timestamps = false});
    REQUIRE(dev_res.has_value());
    auto& device = *dev_res.value();
    const auto cam = make_camera();

    SECTION("removing an emitter does not hand its remainder to the next one") {
        GpuParticles particles;
        REQUIRE(particles.initialize(device, {.max_particles = 256, .max_emitters = 8}).has_value());
        auto make = [](u64 id, f32 rate) {
            GpuParticleEmitter e;
            e.id = id;
            e.emitter.rate_per_sec = rate;
            e.emitter.lifetime_sec = 10.0f;
            e.world_position = {0.0f, 0.0f, -3.0f};
            return e;
        };
        RenderGraph graph;
        // dt 0.25: A gathers 0.75, B 0.25 (exact in binary). Neither spawns yet.
        const std::array both = {make(1, 3.0f), make(2, 1.0f)};
        REQUIRE(particles.register_with_rdg(graph, cam, both, 0.25f).has_value());
        CHECK(particles.stats().alive_estimate == 0);
        // A is gone. Keyed by position, B would inherit A's 0.75 and spawn now (1.0).
        const std::array only_b = {make(2, 1.0f)};
        REQUIRE(particles.register_with_rdg(graph, cam, only_b, 0.25f).has_value()); // B 0.5
        CHECK(particles.stats().alive_estimate == 0);
        REQUIRE(particles.register_with_rdg(graph, cam, only_b, 0.25f).has_value()); // B 0.75
        CHECK(particles.stats().alive_estimate == 0);
        REQUIRE(particles.register_with_rdg(graph, cam, only_b, 0.25f).has_value()); // B 1.0
        CHECK(particles.stats().alive_estimate == 1);
        particles.destroy(device);
    }

    SECTION("reset kills frozen particles; a missing insert_before anchor still renders") {
        GpuParticles particles;
        REQUIRE(particles.initialize(device, {.max_particles = 4096, .max_emitters = 8,
                                              .insert_before = "no_such_pass"})
                    .has_value());
        GpuParticleEmitter emitter;
        emitter.emitter.rate_per_sec = 600.0f;
        emitter.emitter.lifetime_sec = 2.0f;
        emitter.emitter.start_speed = 0.5f;
        emitter.emitter.start_size = 0.15f;
        emitter.world_position = {0.0f, 0.0f, -3.0f};
        RenderGraph graph;
        auto frame = [&](f32 dt) {
            REQUIRE(particles.register_with_rdg(graph, cam, std::span(&emitter, 1), dt).has_value());
            REQUIRE(graph.compile(device, kW, kH).has_value());
            auto cmd = device.create_command_list();
            REQUIRE(cmd.has_value());
            (*cmd)->begin();
            REQUIRE(graph.execute(device, **cmd).has_value());
            (*cmd)->end();
            REQUIRE(device.submit(**cmd).has_value());
            device.wait_idle();
            auto rb = device.readback_texture(graph.get_texture("particles_color"));
            REQUIRE(rb.has_value());
            return analyze(std::move(*rb));
        };
        for (int f = 0; f < 3; ++f) frame(1.0f / 30.0f);
        CHECK(frame(0.0f).lit > 20); // dt 0: nothing spawns or dies, the pool is frozen
        REQUIRE(particles.reset(device).has_value());
        CHECK(particles.stats().alive_estimate == 0);
        CHECK(frame(0.0f).lit == 0);
        CHECK(frame(1.0f / 30.0f).lit > 0); // emission restarts from an empty pool
        graph.release_gpu_resources(device);
        particles.destroy(device);
    }
    device.wait_idle();
    CHECK(device.validation_error_count() == 0);
}

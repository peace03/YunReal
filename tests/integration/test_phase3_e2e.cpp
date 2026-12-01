#include "../unit/pbr/pbr_test_helpers.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/image_diff.hpp"
#include "yunreal/animation/animation_system.hpp"
#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/physics/physics_world.hpp"
#include "yunreal/render/gpu_particles.hpp"
#include "yunreal/render/meshlet_pipeline.hpp"
#include "yunreal/render/pbr_passes.hpp"
#include "yunreal/render/render_graph.hpp"
#include "yunreal/render/rt_gi_pipeline.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <cstring>
#include <functional>
#include <vector>

namespace {

using namespace yr;
using namespace yr::pbr_test;

constexpr u32 kSize = 128;
constexpr f32 kDt = 1.0f / 60.0f;
constexpr f32 kStartY = 3.0f;

struct Scene {
    flecs::entity floor, sphere, listener, source, anim, emitter;
};

Scene populate(ecs::World& world) {
    Scene s;
    s.floor = world.create_entity("floor");
    s.floor.set<ecs::Transform>({.position = {0.0f, -0.5f, 0.0f}});
    s.floor.set<ecs::RigidBody>({.motion_type = "static"});
    s.floor.set<ecs::Collider>({.shape = "box", .half_extents = {50.0f, 0.5f, 50.0f}});
    s.sphere = world.create_entity("ball");
    s.sphere.set<ecs::Transform>({.position = {0.0f, kStartY, 0.0f}});
    s.sphere.set<ecs::RigidBody>({});
    s.sphere.set<ecs::Collider>({.shape = "sphere", .radius = 0.5f});
    s.listener = world.create_entity("listener");
    s.listener.set<ecs::Transform>({});
    s.listener.set<ecs::AudioListener>({});
    s.source = world.create_entity("speaker");
    s.source.set<ecs::Transform>({.position = {-5.0f, 0.0f, 0.0f}});
    s.source.set<ecs::AudioSource>({.clip = "tone:440", .looping = true});
    s.anim = world.create_entity("rig");
    s.anim.set<ecs::AnimationPlayer>({.clip = "B"});
    s.emitter = world.create_entity("fx");
    s.emitter.set<ecs::Transform>({.position = {0.0f, kStartY, 0.0f}});
    s.emitter.set<ecs::ParticleEmitter>({.rate_per_sec = 800.0f, .start_size = 0.3f});
    return s;
}

/// Runs `steps` fixed steps and writes the result back into ECS; returns the final state hash.
u64 simulate(ecs::World& world, int steps, physics::PhysicsWorld& phys) {
    REQUIRE(phys.initialize().has_value());
    auto created = phys.sync_from_ecs(world);
    REQUIRE(created.has_value());
    REQUIRE(*created == 2u);
    for (int i = 0; i < steps; ++i) {
        REQUIRE(phys.step(kDt).has_value());
    }
    REQUIRE(phys.sync_to_ecs(world).has_value());
    return phys.state_hash();
}

Mat4 translate_y(f32 y) { return glm::translate(Mat4(1.0f), Vec3(0.0f, y, 0.0f)); }
Mat4 rot_z(f32 deg) { return glm::rotate(Mat4(1.0f), glm::radians(deg), Vec3(0, 0, 1)); }

bool near_mat(const Mat4& a, const Mat4& b) {
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            if (!std::isfinite(a[c][r]) || std::abs(a[c][r] - b[c][r]) > 1e-3f) return false;
        }
    }
    return true;
}

double rms_channel(const audio::PcmSnapshot& pcm, u32 ch) {
    const usize frames = pcm.samples.size() / pcm.channels;
    double sum = 0.0;
    for (usize i = 0; i < frames; ++i) {
        const double v = pcm.samples[i * pcm.channels + ch];
        sum += v * v;
    }
    return std::sqrt(sum / static_cast<double>(frames));
}

render::PbrCameraData make_camera() {
    const Mat4 view = glm::lookAtRH(Vec3(0, 2, 9), Vec3(0, 1.5f, 0), Vec3(0, 1, 0));
    const Mat4 proj = glm::perspectiveRH_ZO(glm::radians(50.0f), 1.0f, 0.1f, 100.0f);
    const Mat4 vp = proj * view;
    return {.view_proj = to_array(vp),
            .inv_view_proj = to_array(glm::inverse(vp)),
            .view = to_array(view),
            .proj = to_array(proj),
            .prev_view_proj = to_array(vp),
            .position = {0.0f, 2.0f, 9.0f},
            .near_plane = 0.1f,
            .far_plane = 100.0f,
            .width = kSize,
            .height = kSize};
}

std::array<u32, 2> project(const render::PbrCameraData& cam, Vec3 p) {
    const Vec4 c = glm::make_mat4(cam.view_proj.data()) * Vec4(p, 1.0f);
    return {static_cast<u32>((c.x / c.w * 0.5f + 0.5f) * kSize),
            static_cast<u32>((1.0f - c.y / c.w) * 0.5f * kSize)};
}

/// Runs registered cleanup actions in reverse order, then waits for the device to go idle.
struct GpuCleanup {
    rhi::IRhiDevice& device;
    std::vector<std::function<void()>> actions;
    explicit GpuCleanup(rhi::IRhiDevice& d) : device(d) {}
    ~GpuCleanup() {
        device.wait_idle();
        for (auto it = actions.rbegin(); it != actions.rend(); ++it) (*it)();
        device.wait_idle();
    }
};

void execute_graph(rhi::IRhiDevice& device, render::RenderGraph& graph) {
    REQUIRE(graph.compile(device, kSize, kSize).has_value());
    auto cmd_ret = device.create_command_list();
    REQUIRE(cmd_ret.has_value());
    auto& cmd = **cmd_ret;
    cmd.begin();
    REQUIRE(graph.execute(device, cmd).has_value());
    cmd.end();
    REQUIRE(device.submit(cmd).has_value());
    device.wait_idle();
}

std::vector<u8> readback(rhi::IRhiDevice& device, render::RenderGraph& graph, const char* name) {
    auto rb = device.readback_texture(graph.get_texture(name));
    REQUIRE(rb.has_value());
    return std::move(*rb);
}

} // namespace

TEST_CASE("Phase 3 E2E: ECS + Jolt physics + ozz animation + miniaudio", "[integration][phase3]") {
    ecs::World world;
    const Scene scene = populate(world);
    physics::PhysicsWorld phys;
    const u64 hash = simulate(world, 30, phys);

    const f32 y = scene.sphere.get<ecs::Transform>().position[1];
    CHECK(y < kStartY - 0.5f);
    CHECK(y > 0.0f);

    const auto hit = phys.raycast(Vec3(2.0f, 10.0f, 3.0f), Vec3(0, -1, 0), 100.0f);
    REQUIRE(hit.has_value());
    CHECK(hit->point.y == Catch::Approx(0.0f).margin(1e-3f));
    CHECK(hit->normal.y == Catch::Approx(1.0f).margin(1e-3f));
    CHECK_FALSE(phys.collect_debug_lines().empty());

    ecs::World world_b;
    const Scene scene_b = populate(world_b);
    physics::PhysicsWorld phys_b;
    CHECK(simulate(world_b, 30, phys_b) == hash);
    CHECK(hash != 0);
    CHECK(std::memcmp(scene.sphere.get<ecs::Transform>().position.data(),
                      scene_b.sphere.get<ecs::Transform>().position.data(), sizeof(f32) * 3) == 0);

    // ozz-animation: 3-joint arm, two clips, two-layer blend and ECS-driven playback.
    animation::AnimationSystem anim;
    animation::SkeletonDesc sk_desc;
    sk_desc.joints = {{.name = "root", .parent = -1},
                      {.name = "upper", .parent = 0, .translation = {0, 1, 0}},
                      {.name = "fore", .parent = 1, .translation = {0, 1, 0}}};
    sk_desc.inverse_bind = {Mat4(1.0f), translate_y(-1.0f), translate_y(-2.0f)};
    auto sk = anim.build_skeleton(sk_desc);
    REQUIRE(sk.has_value());
    auto clip_a = anim.build_clip(*sk, {.name = "A", .duration_sec = 1.0f});
    animation::ClipDesc b{.name = "B", .duration_sec = 1.0f, .tracks = std::vector<animation::JointTrack>(3)};
    b.tracks[1].rotations = {{0.0f, Quat(1, 0, 0, 0)}, {1.0f, glm::angleAxis(glm::radians(90.0f), Vec3(0, 0, 1))}};
    auto clip_b = anim.build_clip(*sk, b);
    REQUIRE(clip_a.has_value());
    REQUIRE(clip_b.has_value());
    const std::array layers{animation::BlendLayer{.clip = *clip_a, .time_sec = 0.0f, .weight = 0.5f},
                            animation::BlendLayer{.clip = *clip_b, .time_sec = 1.0f, .weight = 0.5f}};
    auto pal = anim.evaluate(*sk, layers);
    REQUIRE(pal.has_value());
    REQUIRE(pal->size() == 3u);
    CHECK(near_mat((*pal)[0], Mat4(1.0f)));
    CHECK(near_mat((*pal)[1], translate_y(1) * rot_z(45) * translate_y(-1)));
    CHECK(near_mat((*pal)[2], translate_y(1) * rot_z(45) * translate_y(1) * translate_y(-2)));
    REQUIRE(anim.sync_from_ecs(world, 0.5f).has_value());
    CHECK(scene.anim.get<ecs::AnimationPlayer>().time_sec == Catch::Approx(0.5f).margin(1e-3f));

    // miniaudio (null backend): left source pans left, right source pans right.
    audio::AudioEngine engine;
    REQUIRE(engine.initialize({.backend = audio::AudioBackend::Null}).has_value());
    REQUIRE(engine.sync_from_ecs(world).has_value());
    auto pcm = engine.render_pcm(4800);
    REQUIRE(pcm.has_value());
    CHECK(rms_channel(*pcm, 0) > 0.0);
    CHECK(rms_channel(*pcm, 0) > rms_channel(*pcm, 1));
    scene.source.set<ecs::Transform>({.position = {5.0f, 0.0f, 0.0f}});
    REQUIRE(engine.sync_from_ecs(world).has_value());
    pcm = engine.render_pcm(4800);
    REQUIRE(pcm.has_value());
    CHECK(rms_channel(*pcm, 1) > rms_channel(*pcm, 0));
}

TEST_CASE("Phase 3 E2E: physics-driven meshlets + RT GI + GPU particles + FLIP", "[integration][phase3][gpu]") {
    ecs::World world;
    const Scene scene = populate(world);
    const f32 y1 = scene.sphere.get<ecs::Transform>().position[1];
    physics::PhysicsWorld phys;
    simulate(world, 30, phys);
    const f32 y2 = scene.sphere.get<ecs::Transform>().position[1];
    REQUIRE(y2 < y1 - 0.5f);

    auto dev_ret = rhi::create_rhi_device({.headless = true, .enable_validation = true});
    if (!dev_ret) {
        SKIP("No headless Vulkan device available: " << dev_ret.error().message);
    }
    auto& device = *dev_ret.value();
    if (!device.capabilities().mesh_shaders_supported || !device.capabilities().ray_query_supported) {
        SKIP("VK_EXT_mesh_shader / VK_KHR_ray_query unavailable");
    }

    // Declared before the guard so they outlive its cleanup actions (destroyed in reverse order).
    render::MeshletPipeline meshlets;
    render::PbrPipeline pbr;
    render::RtGiPipeline rt;
    render::GpuParticles particles;
    render::RenderGraph rt_graph;
    render::RenderGraph fx_graph;
    {
        GpuCleanup cleanup(device);
        const auto camera = make_camera();
        const auto sphere_mesh = asset::create_procedural_uv_sphere(0.5f, 24, 32);

        // 1) Meshlets at the pre-/post-physics sphere positions.
        cleanup.actions.push_back([&] { meshlets.destroy(device); });
        REQUIRE(meshlets.initialize(device).has_value());
        auto meshlet_frame = [&](f32 y) {
            const render::MeshletSourceMesh src{.vertices = sphere_mesh.vertices,
                                                .indices = sphere_mesh.indices,
                                                .model_matrix = to_array(translate_y(y)),
                                                .mesh_id = 1};
            auto built = meshlets.build_meshlets(device, std::span(&src, 1));
            REQUIRE(built.has_value());
            REQUIRE(built->meshlet_count > 0u);
            render::RenderGraph graph;
            REQUIRE(meshlets.register_with_rdg(graph, camera, {}).has_value());
            execute_graph(device, graph);
            const auto stats = meshlets.last_cull_stats();
            CHECK(stats.used_mesh_shader);
            CHECK(stats.meshlets_visible > 0u);
            asset::ImageRgba8 img{.width = kSize, .height = kSize, .pixels = readback(device, graph, "meshlet_id")};
            graph.release_gpu_resources(device);
            return img;
        };
        const auto frame1 = meshlet_frame(y1);
        const auto frame2 = meshlet_frame(y2);

        // 2) PBR G-Buffer + ray-query shadows / reflections / diffuse GI (post-physics scene).
        cleanup.actions.push_back([&] { pbr.destroy(device); });
        cleanup.actions.push_back([&] { rt.destroy(device); });
        REQUIRE(pbr.initialize(device, {.shadow_map_resolution = 256, .ibl_env_size = 32}).has_value());
        REQUIRE(rt.initialize(device, {.gi_rays_per_pixel = 4}).has_value());
        const auto cube = asset::create_procedural_cube(1.0f);
        struct Gpu {
            rhi::BufferHandle vb, ib;
            u32 vertices, indices;
        };
        auto upload = [&](const asset::MeshAsset& m) {
            const auto vb_bytes = std::span(reinterpret_cast<const u8*>(m.vertices.data()),
                                            m.vertices.size() * sizeof(asset::Vertex));
            const auto ib_bytes = std::span(reinterpret_cast<const u8*>(m.indices.data()),
                                            m.indices.size() * sizeof(u32));
            auto vb = device.create_buffer(
                {.size_bytes = vb_bytes.size(), .vertex_buffer = true, .accel_struct_build_input = true});
            auto ib = device.create_buffer(
                {.size_bytes = ib_bytes.size(), .index_buffer = true, .accel_struct_build_input = true});
            REQUIRE(vb.has_value());
            REQUIRE(ib.has_value());
            cleanup.actions.push_back([&device, v = *vb, i = *ib] {
                device.destroy_buffer(i);
                device.destroy_buffer(v);
            });
            REQUIRE(device.upload_buffer(*vb, vb_bytes).has_value());
            REQUIRE(device.upload_buffer(*ib, ib_bytes).has_value());
            return Gpu{*vb, *ib, static_cast<u32>(m.vertices.size()), static_cast<u32>(m.indices.size())};
        };
        const Gpu gpu_cube = upload(cube);
        const Gpu gpu_sphere = upload(sphere_mesh);
        std::vector<render::RtDrawItem> rt_items;
        std::vector<render::PbrDrawItem> pbr_items;
        auto add = [&](const Gpu& g, const Mat4& m, std::array<f32, 4> color) {
            rt_items.push_back({.vertex_buffer = g.vb,
                                .index_buffer = g.ib,
                                .vertex_count = g.vertices,
                                .vertex_stride_bytes = sizeof(asset::Vertex),
                                .index_count = g.indices,
                                .model_matrix = to_array(m),
                                .base_color = color,
                                .roughness = 0.5f});
            pbr_items.push_back({.model_matrix = to_array(m),
                                 .prev_model_matrix = to_array(m),
                                 .vertex_buffer = g.vb,
                                 .index_buffer = g.ib,
                                 .index_count = g.indices,
                                 .material = {.base_color_factor = color,
                                              .metallic_factor = 0.0f,
                                              .roughness_factor = 0.5f}});
        };
        add(gpu_cube,
            glm::translate(Mat4(1.0f), Vec3(0, -0.1f, 0)) * glm::scale(Mat4(1.0f), Vec3(20, 0.2f, 20)),
            {0.6f, 0.6f, 0.6f, 1.0f});
        add(gpu_sphere, translate_y(y2), {0.9f, 0.3f, 0.2f, 1.0f});
        render::PbrLightData lights{};
        lights.sun.color = {1.0f, 1.0f, 1.0f};
        lights.sun.intensity_lux = 100000.0f;
        lights.sun_direction = {0.0f, -1.0f, 0.0f};

        cleanup.actions.push_back([&] { rt_graph.release_gpu_resources(device); });
        REQUIRE(pbr.register_with_rdg(rt_graph, camera, lights, pbr_items).has_value());
        REQUIRE(rt.register_with_rdg(rt_graph, camera, lights, rt_items).has_value());
        execute_graph(device, rt_graph);
        CHECK(rt.stats().ray_query_supported);
        CHECK(rt.stats().tlas_instance_count == 2u);
        const auto shadows = readback(device, rt_graph, "rt_shadows");
        const auto refl = readback(device, rt_graph, "rt_reflections");
        const auto gi = readback(device, rt_graph, "gi_irradiance");
        const auto under = project(camera, {0.0f, 0.0f, 0.0f});
        const auto lit = project(camera, {3.0f, 0.0f, 1.0f});
        const auto floor_px = project(camera, {-2.0f, 0.0f, 1.0f});
        REQUIRE(shadows.size() >= usize{kSize} * kSize * 2u);
        u16 raw = 0;
        std::memcpy(&raw, shadows.data() + (usize{under[1]} * kSize + under[0]) * 2u, 2u);
        CHECK(half_to_float(raw) < 0.1f);
        std::memcpy(&raw, shadows.data() + (usize{lit[1]} * kSize + lit[0]) * 2u, 2u);
        CHECK(half_to_float(raw) > 0.9f);
        for (const auto* buf : {&refl, &gi}) {
            const auto px = read_rgba16f(*buf, kSize, floor_px[0], floor_px[1]);
            for (u32 i = 0; i < 3; ++i) CHECK(std::isfinite(px[i]));
            CHECK(luminance(px) > 0.0f);
        }

        // 3) GPU particles emitted at the post-physics sphere position.
        cleanup.actions.push_back([&] { particles.destroy(device); });
        cleanup.actions.push_back([&] { fx_graph.release_gpu_resources(device); });
        REQUIRE(particles.initialize(device, {.max_particles = 4096, .max_emitters = 4}).has_value());
        const render::GpuParticleEmitter em{.emitter = scene.emitter.get<ecs::ParticleEmitter>(),
                                            .world_position = {0.0f, y2, 0.0f}};
        for (int f = 0; f < 8; ++f) {
            REQUIRE(particles.register_with_rdg(fx_graph, camera, std::span(&em, 1), 1.0f / 30.0f).has_value());
            execute_graph(device, fx_graph);
        }
        const auto fx = readback(device, fx_graph, "particles_color");
        REQUIRE(fx.size() == usize{kSize} * kSize * 8u);
        u32 lit_px = 0;
        for (u32 py = 0; py < kSize; ++py) {
            for (u32 px = 0; px < kSize; ++px) {
                const auto c = read_rgba16f(fx, kSize, px, py);
                if (c[0] > 0.01f || c[1] > 0.01f || c[2] > 0.01f) ++lit_px;
            }
        }
        CHECK(lit_px > 20u);
        CHECK(particles.stats().emitters == 1u);

        // 4) NVIDIA FLIP: identical frames match, the physics-moved sphere is visibly different.
        auto self = ai_bridge::compare_images_rgba8(frame1, frame1, 0.99);
        REQUIRE(self.has_value());
        CHECK(self->flip_mean == Catch::Approx(0.0).margin(1e-6));
        auto moved = ai_bridge::compare_images_rgba8(frame2, frame1, 0.99);
        REQUIRE(moved.has_value());
        CHECK(moved->flip_mean > 0.001);
    }

    // 5) All RAII resources are gone; the validation layer must have stayed silent.
    device.wait_idle();
    REQUIRE(device.validation_error_count() == 0);
}

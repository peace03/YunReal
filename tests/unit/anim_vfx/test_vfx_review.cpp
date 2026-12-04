#include "yunreal/render/gpu_particles.hpp"
#include "yunreal/render/vfx_review_renderer.hpp"

#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cstring>
#include <span>
#include <vector>

using namespace yr;
using namespace yr::render;

namespace {

constexpr u32 kW = 96;
constexpr u32 kH = 64;

PbrCameraData camera_at(Vec3 pos, Vec3 target) {
    const Mat4 view = glm::lookAtRH(pos, target, Vec3(0, 1, 0));
    const Mat4 proj = glm::perspectiveRH_ZO(glm::radians(60.0f), static_cast<f32>(kW) / kH, 0.05f, 100.0f);
    const Mat4 vp = proj * view;
    const Mat4 inv = glm::inverse(vp);
    PbrCameraData cam;
    std::memcpy(cam.view.data(), glm::value_ptr(view), 64);
    std::memcpy(cam.proj.data(), glm::value_ptr(proj), 64);
    std::memcpy(cam.view_proj.data(), glm::value_ptr(vp), 64);
    std::memcpy(cam.inv_view_proj.data(), glm::value_ptr(inv), 64);
    cam.position = {pos.x, pos.y, pos.z};
    cam.width = kW;
    cam.height = kH;
    return cam;
}

PbrCameraData front_camera() { return camera_at(Vec3(0.0f, 1.5f, 6.0f), Vec3(0.0f, 1.2f, 0.0f)); }

VfxRecipe swirl_recipe(u64 seed) {
    VfxRecipe r{.name = "swirl", .seed = seed};
    VfxLayerDesc sprites{.name = "sprites", .count = 400, .lifetime_sec = 1.5f};
    sprites.emitter = {.shape = "ring", .radius = 0.8f, .spread = 0.3f, .speed = {0.2f, 0.6f}};
    sprites.forces.drag = 4.0f;
    sprites.forces.vortex = {.tangential = 3.0f, .radial = 0.3f, .lift = 1.2f};
    sprites.size = {0.15f, 0.3f};
    sprites.color_start = {1.0f, 0.6f, 0.2f, 0.8f};
    sprites.intensity = 2.0f;
    VfxLayerDesc ribbons{.name = "ribbons", .renderer = "ribbon", .count = 12, .lifetime_sec = 1.5f,
                         .blend = "additive", .ribbon_points = 12};
    ribbons.emitter = sprites.emitter;
    ribbons.forces = sprites.forces;
    ribbons.size = {0.08f, 0.04f};
    ribbons.color_start = {0.3f, 0.8f, 1.0f, 1.0f};
    ribbons.intensity = 3.0f;
    r.layers = {sprites, ribbons};
    return r;
}

std::vector<u8> render_after(rhi::IRhiDevice& device, const VfxRecipe& recipe, u32 steps,
                             VfxBackground bg = VfxBackground::Dark) {
    VfxReviewRenderer r;
    REQUIRE(r.initialize(device, recipe, {.width = kW, .height = kH}).has_value());
    REQUIRE(r.advance(steps, 1.0f / 25.0f).has_value());
    auto img = r.render(front_camera(), bg);
    REQUIRE(img.has_value());
    return std::move(img->pixels);
}

usize differing_pixels(const std::vector<u8>& a, const std::vector<u8>& b) {
    usize n = 0;
    for (usize i = 0; i + 3 < a.size(); i += 4) n += std::memcmp(&a[i], &b[i], 3) != 0 ? 1 : 0;
    return n;
}

} // namespace

TEST_CASE("VfxReviewRenderer renders sprites and ribbons deterministically", "[vfx][review][vulkan]") {
    auto dev = rhi::create_rhi_device({.backend = rhi::BackendKind::Vulkan, .headless = true,
                                       .enable_validation = true, .enable_gpu_timestamps = false});
    REQUIRE(dev.has_value());
    auto& device = **dev;

    const auto background = render_after(device, swirl_recipe(42), 0);
    const auto a = render_after(device, swirl_recipe(42), 30);
    const auto b = render_after(device, swirl_recipe(42), 30);
    const auto c = render_after(device, swirl_recipe(7), 30);
    REQUIRE(a.size() == usize{kW} * kH * 4);
    CHECK(differing_pixels(background, a) > 200); // particles are visible over the background
    CHECK((a == b));                              // same seed and steps -> bit-identical
    CHECK((a != c));                              // different seed -> different image

    // Ribbons alone (additive) also draw.
    VfxRecipe ribbon_only = swirl_recipe(42);
    ribbon_only.layers.erase(ribbon_only.layers.begin());
    CHECK(differing_pixels(background, render_after(device, ribbon_only, 30)) > 20);

    // reset() returns to t = 0: the next frame equals a fresh renderer's.
    VfxReviewRenderer r;
    REQUIRE(r.initialize(device, swirl_recipe(42), {.width = kW, .height = kH}).has_value());
    REQUIRE(r.advance(10, 1.0f / 25.0f).has_value());
    REQUIRE(r.reset().has_value());
    REQUIRE(r.advance(30, 1.0f / 25.0f).has_value());
    auto again = r.render(front_camera(), VfxBackground::Dark);
    REQUIRE(again.has_value());
    CHECK((again->pixels == a));
    r.destroy();

    device.wait_idle();
    CHECK(device.validation_error_count() == 0);
}

TEST_CASE("VfxReviewRenderer counts overdraw exactly", "[vfx][review][vulkan]") {
    auto dev = rhi::create_rhi_device({.backend = rhi::BackendKind::Vulkan, .headless = true,
                                       .enable_validation = true, .enable_gpu_timestamps = false});
    REQUIRE(dev.has_value());
    auto& device = **dev;

    // 4 motionless sprites at one point, respawned in place: every covered pixel has 4 layers.
    VfxRecipe stack{.name = "stack"};
    VfxLayerDesc l{.name = "p", .count = 4, .lifetime_sec = 0.2f};
    l.emitter.position = {0.0f, 1.2f, 0.0f};
    l.emitter.speed = {0.0f, 0.0f};
    l.size = {1.0f, 1.0f};
    stack.layers = {l};
    VfxReviewRenderer r;
    REQUIRE(r.initialize(device, stack, {.width = kW, .height = kH}).has_value());
    REQUIRE(r.advance(10, 1.0f / 25.0f).has_value()); // all 4 staggered spawns are born
    auto od = r.measure_overdraw(front_camera());
    REQUIRE(od.has_value());
    CHECK(od->max_layers == 4u);
    CHECK(od->coverage > 0.01);
    CHECK(od->mean_covered_layers == 4.0);
    CHECK(od->fragments == static_cast<u64>(od->coverage * kW * kH + 0.5) * 4u);
    r.destroy();

    device.wait_idle();
    CHECK(device.validation_error_count() == 0);
}

TEST_CASE("VfxReviewRenderer creates GPU state lazily and fails once without retrying", "[vfx][review][vulkan]") {
    auto dev = rhi::create_rhi_device({.backend = rhi::BackendKind::Vulkan, .headless = true,
                                       .enable_validation = true, .enable_gpu_timestamps = false});
    REQUIRE(dev.has_value());
    auto& device = **dev;

    VfxReviewRenderer idle;
    REQUIRE(idle.initialize(device, swirl_recipe(42), {.width = kW, .height = kH}).has_value());
    CHECK_FALSE(idle.gpu_resources_created()); // initialize alone compiles and allocates nothing
    REQUIRE(idle.render(front_camera(), VfxBackground::Light).has_value());
    CHECK(idle.gpu_resources_created());
    REQUIRE(idle.advance(kVfxMaxAdvanceSteps, 0.01f).has_value()); // the cap itself is allowed
    auto too_many = idle.advance(kVfxMaxAdvanceSteps + 1u, 0.01f);
    REQUIRE_FALSE(too_many.has_value());
    CHECK(too_many.error().code == ErrorCode::InvalidArgument);
    idle.destroy();
    CHECK_FALSE(idle.gpu_resources_created());

    VfxReviewRenderer broken;
    REQUIRE(broken.initialize(device, swirl_recipe(42), {.width = kW, .height = kH, .shader_dir = "does/not/exist"}).has_value());
    auto first = broken.render(front_camera(), VfxBackground::Dark);
    REQUIRE_FALSE(first.has_value());
    CHECK(first.error().code == ErrorCode::NotFound);
    auto second = broken.advance(1, 0.04f);
    REQUIRE_FALSE(second.has_value());
    CHECK(second.error().message == first.error().message); // cached, not retried
    CHECK_FALSE(broken.gpu_resources_created());

    REQUIRE_FALSE(idle.initialize(device, VfxRecipe{}, {}).has_value()); // no layers
    REQUIRE_FALSE(idle.initialize(device, swirl_recipe(1), {.width = 4, .height = 4}).has_value());
    device.wait_idle();
    CHECK(device.validation_error_count() == 0);
}

TEST_CASE("VfxReviewRenderer leaves the legacy GpuParticles path untouched", "[vfx][review][particles][vulkan]") {
    auto dev = rhi::create_rhi_device({.backend = rhi::BackendKind::Vulkan, .headless = true,
                                       .enable_validation = true, .enable_gpu_timestamps = false});
    REQUIRE(dev.has_value());
    auto& device = **dev;

    // The legacy runtime graph (particle_emit/simulate/render) must register the same passes and
    // produce the same coverage whether or not a review renderer ran on the device.
    const auto legacy = [&]() {
        GpuParticles particles;
        REQUIRE(particles.initialize(device, {.max_particles = 1024, .max_emitters = 4, .seed = 42}).has_value());
        GpuParticleEmitter e;
        e.emitter.rate_per_sec = 300.0f;
        e.emitter.lifetime_sec = 1.0f;
        e.emitter.start_size = 0.2f;
        e.world_position = {0.0f, 1.0f, 0.0f};
        RenderGraph graph;
        std::vector<u8> mask;
        for (int f = 0; f < 6; ++f) {
            REQUIRE(particles.register_with_rdg(graph, front_camera(), std::span(&e, 1), 1.0f / 30.0f).has_value());
            REQUIRE(graph.compile(device, kW, kH).has_value());
            auto cmd = device.create_command_list();
            REQUIRE(cmd.has_value());
            (*cmd)->begin();
            REQUIRE(graph.execute(device, **cmd).has_value());
            (*cmd)->end();
            REQUIRE(device.submit(**cmd).has_value());
        }
        auto rb = device.readback_texture(graph.get_texture("particles_color"));
        REQUIRE(rb.has_value());
        for (usize i = 0; i + 7 < rb->size(); i += 8) mask.push_back((rb->at(i + 6) | (rb->at(i + 7) & 0x7Fu)) != 0 ? 1 : 0);
        auto order = graph.last_stats().execution_order;
        graph.release_gpu_resources(device);
        particles.destroy(device);
        return std::make_pair(mask, order);
    };
    const auto before = legacy();
    (void)render_after(device, swirl_recipe(42), 20);
    const auto after = legacy();
    CHECK((before.first == after.first));
    CHECK((before.second == after.second));
    CHECK(std::ranges::none_of(after.second, [](const std::string& p) { return p.starts_with("vfx_"); }));
    device.wait_idle();
    CHECK(device.validation_error_count() == 0);
}

TEST_CASE("VfxReviewRenderer P2 depth scene hides particles behind opaque geometry", "[vfx][review][p2][vulkan]") {
    auto dev = rhi::create_rhi_device({.backend = rhi::BackendKind::Vulkan, .headless = true,
                                       .enable_validation = true, .enable_gpu_timestamps = false});
    REQUIRE(dev.has_value());
    auto& device = **dev;

    // Motionless cloud at z = -2, behind a wall at z = 0 that covers it from the front camera.
    VfxRecipe hidden{.name = "hidden"};
    VfxLayerDesc l{.name = "p", .count = 64, .lifetime_sec = 0.5f};
    l.emitter = {.shape = "sphere", .position = {0.0f, 1.2f, -2.0f}, .radius = 0.6f, .speed = {0.0f, 0.0f}};
    l.size = {0.4f, 0.4f};
    l.color_start = {1.0f, 0.5f, 0.2f, 1.0f};
    l.intensity = 4.0f;
    hidden.layers = {l};
    const VfxReviewDesc wall{.width = kW, .height = kH, .quality_floor = true, .occluder = true,
                             .occluder_min = {-3.0f, 0.0f, -0.2f}, .occluder_max = {3.0f, 4.0f, 0.2f}};
    const auto pair = [&](const VfxReviewDesc& d) {
        VfxReviewRenderer r;
        REQUIRE(r.initialize(device, hidden, d).has_value());
        REQUIRE(r.advance(15, 1.0f / 25.0f).has_value());
        auto with = r.render(front_camera(), VfxBackground::Dark);
        auto without = r.render(front_camera(), VfxBackground::Dark, false);
        REQUIRE(with.has_value());
        REQUIRE(without.has_value());
        return std::make_pair(std::move(with->pixels), std::move(without->pixels));
    };
    const auto occluded = pair(wall);
    CHECK((occluded.first == occluded.second)); // nothing leaks through the wall, not even bloom
    VfxReviewDesc open = wall;
    open.occluder = false;
    const auto visible = pair(open);
    CHECK(differing_pixels(visible.first, visible.second) > 100);
    VfxReviewDesc p1{.width = kW, .height = kH};
    const auto legacy = pair(p1);
    CHECK((legacy.second != occluded.second)); // the wall is drawn only in the P2 scene
    device.wait_idle();
    CHECK(device.validation_error_count() == 0);
}

TEST_CASE("VfxReviewRenderer P2 sorts effects back-to-front and honours sort_priority", "[vfx][review][p2][vulkan]") {
    auto dev = rhi::create_rhi_device({.backend = rhi::BackendKind::Vulkan, .headless = true,
                                       .enable_validation = true, .enable_gpu_timestamps = false});
    REQUIRE(dev.has_value());
    auto& device = **dev;

    const auto cloud = [](std::array<f32, 4> color) {
        VfxRecipe r{.name = "cloud"};
        VfxLayerDesc l{.name = "c", .count = 32, .lifetime_sec = 0.5f};
        l.emitter = {.shape = "sphere", .position = {0.0f, 1.2f, 0.0f}, .radius = 0.1f, .speed = {0.0f, 0.0f}};
        l.size = {1.2f, 1.2f};
        l.color_start = color;
        l.color_end = color;
        r.layers = {l};
        return r;
    };
    // Red nearer the front camera (z = +1), blue farther (z = -1); blue is listed last (P1 order wins).
    std::vector<VfxEffectPlacement> scene{{.recipe = cloud({1.0f, 0.0f, 0.0f, 1.0f}), .offset = {0.0f, 0.0f, 1.0f}},
                                          {.recipe = cloud({0.0f, 0.0f, 1.0f, 1.0f}), .offset = {0.0f, 0.0f, -1.0f}}};
    const auto centre = [&](const VfxReviewDesc& d, const PbrCameraData& cam) {
        VfxReviewRenderer r;
        REQUIRE(r.initialize(device, scene, d).has_value());
        REQUIRE(r.advance(15, 1.0f / 25.0f).has_value());
        auto img = r.render(cam, VfxBackground::Dark);
        REQUIRE(img.has_value());
        const usize p = (usize{kH / 2} * kW + kW / 2) * 4u;
        return std::array<u8, 3>{img->pixels[p], img->pixels[p + 1], img->pixels[p + 2]};
    };
    const VfxReviewDesc p1{.width = kW, .height = kH};
    const VfxReviewDesc p2{.width = kW, .height = kH, .quality_floor = true};
    const auto back = camera_at(Vec3(0.0f, 1.5f, -6.0f), Vec3(0.0f, 1.2f, 0.0f));
    const auto front_p1 = centre(p1, front_camera());
    CHECK(front_p1[2] > front_p1[0]); // P1: fixed order, the farther blue cloud paints over red
    const auto front = centre(p2, front_camera());
    CHECK(front[0] > front[2]);       // P2: red is nearer, drawn last
    const auto behind = centre(p2, back);
    CHECK(behind[2] > behind[0]);     // from behind, blue is nearer
    scene[1].recipe.sort_priority = 1;
    const auto forced = centre(p2, front_camera());
    CHECK(forced[2] > forced[0]);     // priority overrides distance
    device.wait_idle();
    CHECK(device.validation_error_count() == 0);
}

TEST_CASE("VfxReviewRenderer P2 draws a layer only at its zoom LODs", "[vfx][review][p2][vulkan]") {
    auto dev = rhi::create_rhi_device({.backend = rhi::BackendKind::Vulkan, .headless = true,
                                       .enable_validation = true, .enable_gpu_timestamps = false});
    REQUIRE(dev.has_value());
    auto& device = **dev;
    VfxRecipe far_only = swirl_recipe(42);
    far_only.layers.resize(1);
    far_only.layers[0].lods = {"far"};
    const auto near_cam = camera_at(Vec3(0.0f, 1.5f, 4.0f), Vec3(0.0f, 1.2f, 0.0f)); // ~4 m: near
    const auto far_cam = camera_at(Vec3(0.0f, 4.0f, 22.0f), Vec3(0.0f, 1.2f, 0.0f)); // ~22 m: far
    CHECK(vfx_select_lod(far_only.bounds, {}, near_cam) == 0u);
    CHECK(vfx_select_lod(far_only.bounds, {}, far_cam) == 2u);
    VfxReviewRenderer r;
    REQUIRE(r.initialize(device, far_only, {.width = kW, .height = kH, .quality_floor = true}).has_value());
    REQUIRE(r.advance(30, 1.0f / 25.0f).has_value());
    const auto diff = [&](const PbrCameraData& cam) {
        auto with = r.render(cam, VfxBackground::Dark);
        auto without = r.render(cam, VfxBackground::Dark, false);
        REQUIRE(with.has_value());
        REQUIRE(without.has_value());
        return differing_pixels(with->pixels, without->pixels);
    };
    CHECK(diff(near_cam) == 0u);
    CHECK(diff(far_cam) > 0u);
    r.destroy();
    device.wait_idle();
    CHECK(device.validation_error_count() == 0);
}

TEST_CASE("VfxReviewRenderer P2 soft, lit and emissive shading", "[vfx][review][p2][vulkan]") {
    auto dev = rhi::create_rhi_device({.backend = rhi::BackendKind::Vulkan, .headless = true,
                                       .enable_validation = true, .enable_gpu_timestamps = false});
    REQUIRE(dev.has_value());
    auto& device = **dev;

    // Grey sprites half sunk into the ground (y = 0.1, size 1.5).
    const auto brightness = [&](f32 soft, f32 lit, f32 emissive) {
        VfxRecipe r{.name = "s"};
        VfxLayerDesc l{.name = "p", .count = 16, .lifetime_sec = 0.5f, .soft = soft, .lit = lit, .emissive = emissive};
        l.emitter = {.shape = "disc", .position = {0.0f, 0.1f, 0.0f}, .radius = 0.8f, .speed = {0.0f, 0.0f}};
        l.size = {1.5f, 1.5f};
        l.color_start = {0.6f, 0.6f, 0.6f, 0.9f};
        l.color_end = l.color_start;
        r.layers = {l};
        VfxReviewRenderer rr;
        REQUIRE(rr.initialize(device, r, {.width = kW, .height = kH, .quality_floor = true}).has_value());
        REQUIRE(rr.advance(15, 1.0f / 25.0f).has_value());
        auto img = rr.render(front_camera(), VfxBackground::Dark);
        REQUIRE(img.has_value());
        u64 sum = 0;
        for (usize i = 0; i + 3 < img->pixels.size(); i += 4) sum += img->pixels[i] + img->pixels[i + 1] + img->pixels[i + 2];
        return sum;
    };
    const u64 hard = brightness(0.0f, 0.0f, 0.0f);
    CHECK(brightness(1.0f, 0.0f, 0.0f) < hard);       // soft fade removes light near the ground contact
    CHECK(brightness(0.0f, 1.0f, 0.0f) < hard);       // lit by dim moonlight instead of full emission
    CHECK(brightness(0.0f, 1.0f, 4.0f) > brightness(0.0f, 1.0f, 0.0f)); // emission adds on top
    device.wait_idle();
    CHECK(device.validation_error_count() == 0);
}

// ECR-G04 wind and surface tests: calm wind is static, wind moves plants and their shadows, motion
// vectors match the CPU mirror, interactors push only within their radius, thin parts glow when
// back-lit and hashed alpha resolves under a TAA-like accumulation.
#include "foliage_test_helpers.hpp"

#include <cmath>

using namespace yr;
using namespace yr::pbr_test;
using namespace yr::terrain_test;
using namespace yr::foliage_test;
namespace fo = yr::render::foliage;

namespace {

const auto kVoid = [](f32, f32) { return -500.0f; };

render::FoliageWindState wind_at(f32 strength, f32 t, f32 gust = 0.0f) {
    return {.direction = {1.0f, 0.0f}, .strength = strength, .gust_strength = gust, .time_s = t};
}

std::vector<u8> read(FoliageRig& rig, rhi::TextureHandle t) {
    auto bytes = rig.device->readback_texture(t);
    REQUIRE(bytes.has_value());
    return std::move(*bytes);
}

/// Screen-space uv of a world point.
Vec2 project(const render::PbrCameraData& cam, Vec3 p) {
    const glm::vec4 c = glm::make_mat4(cam.view_proj.data()) * glm::vec4(p, 1.0f);
    return Vec2(c.x / c.w * 0.5f + 0.5f, 0.5f - c.y / c.w * 0.5f);
}

} // namespace

TEST_CASE("Foliage wind: calm is static, wind changes the next frame", "[pbr][foliage][wind][vulkan]") {
    FoliageRig rig;
    if (!rig.init_foliage(false, kVoid)) return;
    rig.set_instances(grid(5, 1, -4.0f, 0.0f, 2.0f)); // no overlap: images are exact
    const auto cam = camera_at(Vec3(0.0f, 1.5f, -6.0f), Vec3(0.0f, 1.0f, 0.0f), rig.width, rig.height);
    rig.data.wind = rig.data.prev_wind = wind_at(0.0f, 0.0f, 0.5f);
    rig.frame(cam);
    const auto a0 = read(rig, rig.bundle.targets.albedo);
    const auto v0 = read(rig, rig.bundle.targets.velocity);
    rig.data.prev_wind = rig.data.wind;
    rig.data.wind = wind_at(0.0f, 7.3f, 0.5f);
    rig.frame(cam);
    CHECK(differing_texels(a0, read(rig, rig.bundle.targets.albedo), 4u) == 0u);
    CHECK(differing_texels(v0, read(rig, rig.bundle.targets.velocity), 4u) == 0u);
    rig.data.prev_wind = rig.data.wind;
    rig.data.wind = wind_at(1.0f, 7.3f + 1.0f / 60.0f, 0.5f);
    rig.frame(cam);
    const usize moved = differing_texels(a0, read(rig, rig.bundle.targets.albedo), 4u);
    INFO("texels changed one frame after the wind starts: " << moved);
    CHECK(moved > 50u);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Foliage wind motion vectors match the CPU mirror", "[pbr][foliage][wind][vulkan]") {
    FoliageRig rig;
    if (!rig.init_foliage(false, kVoid)) return;
    auto& sp = rig.data.species[0];
    sp.branch_flutter = 0.0f;
    sp.leaf_jitter = 0.0f; // trunk sway only: every vertex at height h moves by the same amount
    const render::FoliageInstance inst{.scale = 2.0f};
    rig.set_instances({inst});
    const auto cam = camera_at(Vec3(0.0f, 2.0f, -6.0f), Vec3(0.0f, 2.0f, 0.0f), rig.width, rig.height);
    const auto max_velocity = [&]() {
        rig.frame(cam);
        const auto vel = read(rig, rig.bundle.targets.velocity);
        Vec2 best(0.0f);
        for (u32 y = 0; y < rig.height; ++y) {
            for (u32 x = 0; x < rig.width; ++x) {
                const auto v = read_rg16f(vel, rig.width, x, y);
                if (glm::length(Vec2(v[0], v[1])) > glm::length(best)) best = Vec2(v[0], v[1]);
            }
        }
        return best;
    };
    rig.data.wind = rig.data.prev_wind = wind_at(0.0f, 0.0f);
    CHECK(glm::length(max_velocity()) < 1e-4f);

    rig.data.prev_wind = wind_at(4.0f, 0.0f);
    rig.data.wind = wind_at(4.0f, 0.9f);
    const Vec2 gpu = max_velocity();
    const fo::WindSpecies ws{.height = sp.bounds.height, .trunk_sway = 1.0f, .branch_flutter = 0.0f, .leaf_jitter = 0.0f};
    // Fastest top vertex on screen (the one nearest to the camera).
    Vec2 cpu(0.0f);
    for (const Vec3 local : {Vec3(0.5f, rig.plant_height, 0.0f), Vec3(-0.5f, rig.plant_height, 0.0f),
                             Vec3(0.0f, rig.plant_height, 0.5f), Vec3(0.0f, rig.plant_height, -0.5f)}) {
        const fo::WindVertex top{.local_position = local, .local_normal = Vec3(0.0f, 0.0f, 1.0f)};
        const Vec3 base(inst.position[0], inst.position[1], inst.position[2]);
        const Vec3 rest = base + fo::instance_local_to_world(inst, local);
        const Vec2 v = project(cam, rest + fo::wind_displacement(rig.data.wind, {}, inst, ws, top)) -
                       project(cam, rest + fo::wind_displacement(rig.data.prev_wind, {}, inst, ws, top));
        if (glm::length(v) > glm::length(cpu)) cpu = v;
    }
    INFO("GPU max velocity " << gpu.x << ", " << gpu.y << " vs CPU top vertex " << cpu.x << ", " << cpu.y);
    REQUIRE(glm::length(cpu) > 1e-3f);
    CHECK(glm::length(gpu - cpu) < 0.15f * glm::length(cpu));
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Foliage wind mirror: interactors push away only within their radius", "[pbr][foliage][wind]") {
    const fo::WindSpecies ws{.height = 2.0f};
    const fo::WindVertex top{.local_position = Vec3(0.0f, 2.0f, 0.0f)};
    const render::FoliageWindState calm{.strength = 0.0f, .interaction_strength = 1.0f};
    const render::FoliageInteractor it{.position = {0.0f, 0.0f, 0.0f}, .radius = 0.8f};
    for (const f32 d : {0.1f, 0.3f, 0.6f, 0.79f, 0.81f, 1.5f}) {
        for (const f32 a : {0.0f, 1.0f, 2.5f, 4.0f}) {
            const render::FoliageInstance inst{.position = {d * std::cos(a), 0.0f, d * std::sin(a)}};
            const Vec3 disp = fo::wind_displacement(calm, std::span(&it, 1u), inst, ws, top);
            INFO("distance " << d << " angle " << a);
            if (d >= it.radius) {
                CHECK(glm::length(disp) == 0.0f);
            } else {
                CHECK(disp.x * inst.position[0] + disp.z * inst.position[2] > 0.0f); // away from the interactor
                CHECK(disp.y < 0.0f);                                                // pressed down
            }
        }
    }
    CHECK(fo::wind_max_displacement(calm, std::span(&it, 1u), ws, 1.0f) >= 0.5f * 0.8f);
}

TEST_CASE("Foliage interactors only bend plants inside their radius", "[pbr][foliage][wind][vulkan]") {
    FoliageRig rig;
    if (!rig.init_foliage(false, kVoid)) return;
    rig.set_instances(grid(5, 1, -4.0f, 0.0f, 2.0f));
    const auto cam = camera_at(Vec3(0.0f, 1.5f, -6.0f), Vec3(0.0f, 1.0f, 0.0f), rig.width, rig.height);
    rig.frame(cam);
    const auto still = read(rig, rig.bundle.targets.albedo);
    rig.data.interactors = rig.data.prev_interactors = {{.position = {1.0f, 0.0f, 0.0f}, .radius = 0.8f}};
    rig.frame(cam); // 1 m from the plants at x = 0 and x = 2: outside
    CHECK(differing_texels(still, read(rig, rig.bundle.targets.albedo), 4u) == 0u);
    rig.data.interactors = rig.data.prev_interactors = {{.position = {0.3f, 0.0f, 0.0f}, .radius = 0.8f}};
    rig.frame(cam);
    const auto pushed = read(rig, rig.bundle.targets.albedo);
    const f32 lo = project(cam, Vec3(-1.0f, 1.0f, 0.0f)).x * static_cast<f32>(rig.width);
    const f32 hi = project(cam, Vec3(1.0f, 1.0f, 0.0f)).x * static_cast<f32>(rig.width);
    u32 inside = 0;
    u32 outside = 0;
    for (u32 y = 0; y < rig.height; ++y) {
        for (u32 x = 0; x < rig.width; ++x) {
            const usize o = (static_cast<usize>(y) * rig.width + x) * 4u;
            if (std::memcmp(still.data() + o, pushed.data() + o, 4u) == 0) continue;
            const auto fx = static_cast<f32>(x);
            (fx >= std::min(lo, hi) && fx <= std::max(lo, hi) ? inside : outside) += 1u;
        }
    }
    INFO("changed texels near the pushed plant " << inside << ", elsewhere " << outside);
    CHECK(inside > 20u);
    CHECK(outside == 0u);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Foliage thin translucency: back-lit thin parts are brighter", "[pbr][foliage][vulkan]") {
    // Sun or point light behind the plant, camera in front: only transmitted light reaches it.
    const auto lit_center = [](u32 alpha, bool point) -> f32 {
        FoliageRig rig;
        if (!rig.init_foliage(false, kVoid, alpha << 24u, true)) return -1.0f;
        rig.data.species[0].lod0.parts[0].material.translucency = 1.0f;
        rig.set_instances({render::FoliageInstance{}});
        render::PbrLightData lights{};
        lights.sun.color = {1.0f, 1.0f, 1.0f};
        lights.sun.intensity_lux = point ? 0.0f : 100000.0f;
        lights.sun.cast_shadows = false;
        lights.sun_direction = {0.0f, -0.2f, -1.0f}; // travels toward the camera
        if (point) {
            lights.point_lights.push_back({.intensity_lumens = 20000.0f, .radius = 10.0f});
            lights.point_light_positions.push_back({0.0f, 1.0f, 1.5f});
        }
        const auto cam = camera_at(Vec3(0.0f, 1.0f, -5.0f), Vec3(0.0f, 1.0f, 0.0f), rig.width, rig.height);
        rig.frame(cam, &lights);
        const auto hdr = read(rig, rig.bundle.hdr_lit);
        f32 sum = 0.0f;
        for (u32 y = rig.height / 2u - 10u; y < rig.height / 2u + 10u; ++y) {
            for (u32 x = rig.width / 2u - 5u; x < rig.width / 2u + 5u; ++x) {
                sum += luminance(read_rgba16f(hdr, rig.width, x, y));
            }
        }
        CHECK(rig.device->validation_error_count() == 0u);
        return sum / 200.0f;
    };
    for (const bool point : {false, true}) {
        const f32 thick = lit_center(0u, point);
        const f32 thin = lit_center(255u, point);
        if (thick < 0.0f || thin < 0.0f) return;
        INFO((point ? "point light" : "sun") << ": luminance thickness 0 " << thick << ", thickness 1 " << thin);
        CHECK(thin > 1.2f * thick + 1e-4f);
    }
}

TEST_CASE("Foliage hashed alpha is stable without TAA and resolves with it", "[pbr][foliage][vulkan]") {
    FoliageRig rig;
    if (!rig.init_foliage(false, kVoid)) return;
    // Albedo with a horizontal alpha ramp: a wide band of texels sits near the 0.5 cutoff.
    std::vector<u8> ramp(64u * 64u * 4u, 255u);
    for (u32 i = 0; i < 64u * 64u; ++i) ramp[i * 4u + 3u] = static_cast<u8>((i % 64u) * 4u);
    auto tex = rig.device->create_texture({.width = 64, .height = 64, .format = rhi::Format::RGBA8_UNORM,
                                           .debug_name = "test_foliage_alpha_ramp"});
    REQUIRE(tex.has_value());
    REQUIRE(rig.device->upload_texture(*tex, ramp).has_value());
    rig.data.species[0].lod0.parts[0].material.albedo_tex = *tex;
    rig.set_instances({render::FoliageInstance{.scale = 1.5f}});
    DepthReader reader;
    reader.init(*rig.device);
    const auto run = [&](bool taa) {
        constexpr u32 kFrames = 48;
        constexpr u32 kTail = 16;
        const usize n = static_cast<usize>(rig.width) * rig.height;
        std::vector<f32> ema(n, 0.0f);
        std::vector<f32> mean(n, 0.0f);
        std::vector<f32> sq(n, 0.0f);
        std::vector<u8> first(n, 0u);
        u32 flicker = 0;
        for (u32 f = 0; f < kFrames; ++f) {
            auto cam = camera_at(Vec3(0.0f, 1.5f, -4.0f), Vec3(0.0f, 1.5f, 0.0f), rig.width, rig.height);
            cam.frame_index = f;
            if (taa) cam.jitter = {0.25f * ((f % 4u) < 2u ? 1.0f : -1.0f), 0.25f * ((f % 2u) == 0u ? 1.0f : -1.0f)};
            rig.pbr.set_foliage(rig.data);
            auto cmd = rig.device->create_command_list();
            REQUIRE(cmd.has_value());
            (*cmd)->begin();
            REQUIRE(rig.pbr.render_gbuffer(*rig.device, **cmd, cam, {}, rig.bundle.targets).has_value());
            reader.record(*rig.device, **cmd, rig.bundle.targets.depth, rig.width, rig.height);
            (*cmd)->end();
            REQUIRE(rig.device->submit(**cmd).has_value());
            rig.device->wait_idle();
            const auto depth = reader.read(*rig.device);
            for (usize i = 0; i < n; ++i) {
                const f32 c = depth[i] > 0.0f ? 1.0f : 0.0f;
                if (f == 0u) first[i] = static_cast<u8>(c);
                flicker += (f > 0u && static_cast<u8>(c) != first[i]) ? 1u : 0u;
                ema[i] = f == 0u ? c : 0.9f * ema[i] + 0.1f * c; // TAA-like exponential history
                if (f >= kFrames - kTail) {
                    mean[i] += ema[i] / kTail;
                    sq[i] += ema[i] * ema[i] / kTail;
                }
            }
        }
        f32 worst = 0.0f;
        for (usize i = 0; i < n; ++i) worst = std::max(worst, sq[i] - mean[i] * mean[i]);
        return std::pair{flicker, worst};
    };
    const auto [still_flicker, still_var] = run(false);
    const auto [taa_flicker, taa_var] = run(true);
    INFO("without TAA: flicker " << still_flicker << ", with TAA: flicker " << taa_flicker << ", resolved variance "
                                 << taa_var);
    CHECK(still_flicker == 0u);
    CHECK(taa_flicker > 0u);
    CHECK(taa_var < 0.02f);
    reader.destroy(*rig.device);
    rig.device->wait_idle();
    rig.device->destroy_texture(*tex);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Foliage wind moves the CSM shadow", "[pbr][foliage][wind][vulkan][csm]") {
    FoliageRig rig;
    if (!rig.init_foliage(true, [](f32, f32) { return 0.0f; })) return;
    render::PbrLightData lights{};
    lights.sun.color = {1.0f, 1.0f, 1.0f};
    lights.sun.intensity_lux = 100000.0f;
    lights.sun.cast_shadows = true;
    lights.sun_direction = {0.9f, -0.44f, 0.0f};
    // Plants behind the camera: every lit change on screen comes from their shadow.
    auto row = grid(1, 9, -6.0f, -4.0f, 1.0f);
    for (auto& i : row) i.scale = 3.0f;
    rig.set_instances(row);
    const auto cam = camera_at(Vec3(0.0f, 3.0f, 0.0f), Vec3(10.0f, 0.0f, 0.0f), rig.width, rig.height);
    const auto lit = [&](f32 strength, f32 t) {
        rig.data.wind = rig.data.prev_wind = wind_at(strength, t);
        rig.frame(cam, &lights);
        return read(rig, rig.bundle.hdr_lit);
    };
    const auto changed = [&](const std::vector<u8>& a, const std::vector<u8>& b) {
        u32 n = 0;
        for (u32 y = 0; y < rig.height; ++y) {
            for (u32 x = 0; x < rig.width; ++x) {
                const f32 la = luminance(read_rgba16f(a, rig.width, x, y));
                const f32 lb = luminance(read_rgba16f(b, rig.width, x, y));
                n += std::abs(la - lb) > 0.05f * std::max(la, lb) ? 1u : 0u;
            }
        }
        return n;
    };
    const u32 calm = changed(lit(0.0f, 0.0f), lit(0.0f, 3.0f));
    const u32 windy = changed(lit(3.0f, 0.0f), lit(3.0f, 0.9f));
    INFO("shadow texels changed: calm " << calm << ", windy " << windy);
    CHECK(rig.stats().visible_instances == 0u);
    CHECK(calm == 0u);
    CHECK(windy > 20u);
    CHECK(rig.device->validation_error_count() == 0u);
}

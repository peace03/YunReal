// ECR-G05 acceptance (1st stage): Gerstner oracle, clipmap snapping/cracks, depth-based optics,
// horizon depth write and back-compat/resize, in standard Z and Reversed-Z.
#include "test_pbr_water_rig.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>

using namespace yr;
using yr::render::water::GerstnerWave;

namespace {

constexpr f32 kRampLength = 32.0f;

/// 64 m seabed (sample 0 at world -32): +0.5 m shore at world x <= -16, ramping to -10.5 m at x >= +16.
f32 ramp_height(f32 local_x, f32) {
    return std::clamp(0.5f - 11.0f * ((local_x - 32.0f + 16.0f) / kRampLength), -10.5f, 0.5f);
}

f32 ramp_depth(f32 world_x) {
    return -ramp_height(world_x + 32.0f, 0.0f);
}

/// Water depth above the seabed point a pixel's (straight, top-down) view ray hits.
f32 pixel_floor_depth(const render::PbrCameraData& cam, u32 x, u32 y) {
    const Vec3 eye(cam.position[0], cam.position[1], cam.position[2]);
    const Vec3 dir = glm::normalize(water_test::pixel_on_plane(cam, x, y, 0.0f) - eye);
    f32 lo = 0.0f, hi = 200.0f; // bisection on "ray above the seabed"
    for (int i = 0; i < 60; ++i) {
        const f32 mid = 0.5f * (lo + hi);
        const Vec3 p = eye + dir * mid;
        (p.y > -ramp_depth(p.x) ? lo : hi) = mid;
    }
    return ramp_depth((eye + dir * lo).x);
}

} // namespace

TEST_CASE("Gerstner waves clamp steepness and match the finite-difference Jacobian", "[pbr][water][cpu]") {
    render::PbrWaterData w{.wave_height_m = 2.0f, .wave_length_m = 12.0f, .choppiness = 5.0f};
    const auto waves = render::water::build_gerstner_waves(w);
    f32 sum_qka = 0.0f;
    f32 sum_sq = 0.0f;
    for (const auto& g : waves) {
        sum_qka += g.steepness * g.k * g.amplitude;
        sum_sq += g.amplitude * g.amplitude;
        // Every frequency is a whole number of cycles per repeat period (seamless clock wrap).
        const f32 cycles = g.omega * render::water::kRepeatSeconds / (2.0f * 3.14159265f);
        CHECK(std::abs(cycles - std::round(cycles)) < 1e-2f);
    }
    CHECK(sum_qka <= 1.0f + 1e-5f); // no loops even for choppiness 5
    CHECK(4.0f * std::sqrt(0.5f * sum_sq) == Catch::Approx(2.0f).epsilon(1e-3)); // Hs

    // Analytic Jacobian of the horizontal map vs central differences.
    const f32 h = 1e-2f;
    f32 worst = 0.0f;
    f32 min_j = 10.0f;
    for (f32 x = -4.0f; x <= 4.0f; x += 0.37f) {
        for (f32 z = -4.0f; z <= 4.0f; z += 0.41f) {
            const auto s = render::water::sample_gerstner(waves, Vec2(x, z), 3.3f);
            const auto px = [&](f32 dx, f32 dz) {
                const auto d = render::water::sample_gerstner(waves, Vec2(x + dx, z + dz), 3.3f).displacement;
                return Vec2(x + dx + d.x, z + dz + d.z);
            };
            const Vec2 ddx = (px(h, 0.0f) - px(-h, 0.0f)) / (2.0f * h);
            const Vec2 ddz = (px(0.0f, h) - px(0.0f, -h)) / (2.0f * h);
            const f32 fd = ddx.x * ddz.y - ddx.y * ddz.x;
            worst = std::max(worst, std::abs(fd - s.jacobian));
            min_j = std::min(min_j, s.jacobian);
            CHECK(std::abs(glm::length(s.normal) - 1.0f) < 1e-4f);
        }
    }
    INFO("worst |J - J_fd| " << worst << ", min J " << min_j);
    CHECK(worst < 1e-3f);
    CHECK(min_j >= -1e-4f);

    // Hand-built over-steep waves (sum Q k A = 1.5) fold over: J < 0 somewhere.
    std::array<GerstnerWave, 2> steep{};
    steep[0] = {.dir = Vec2(1.0f, 0.0f), .k = 0.5f, .amplitude = 1.0f, .omega = 1.0f, .steepness = 0.0f};
    steep[1] = {.dir = Vec2(0.0f, 1.0f), .k = 0.5f, .amplitude = 1.0f, .omega = 1.0f, .steepness = 3.0f};
    f32 folded = 10.0f;
    for (f32 x = 0.0f; x < 13.0f; x += 0.2f) {
        folded = std::min(folded, render::water::sample_gerstner(steep, Vec2(x, x * 0.7f), 0.0f).jacobian);
    }
    CHECK(folded < 0.0f);
}

TEST_CASE("Water clipmap snaps in world space and seams match across levels", "[pbr][water][cpu]") {
    const f32 cell = 0.5f;
    const u32 levels = 5;
    const auto world_patches = [&](Vec2 cam) {
        const Vec2 origin = render::water::clipmap_frame_origin(cam, cell, levels);
        auto patches = render::terrain::build_clipmap_patches(cam - origin, cell, levels);
        for (auto& p : patches) {
            p.origin_x += origin.x;
            p.origin_z += origin.y;
        }
        return patches;
    };
    // Every patch corner sits on its level's world grid and every level square on its 2-cell grid,
    // wherever the camera is.
    const auto on_grid = [](f32 v, f32 step) { return std::abs(v / step - std::round(v / step)) < 1e-4f; };
    for (const Vec2 cam : {Vec2(0.0f), Vec2(1234.37f, -987.6f), Vec2(-5000.1f, 77.7f)}) {
        for (const auto& p : world_patches(cam)) {
            CHECK(on_grid(p.origin_x, p.cell));
            CHECK(on_grid(p.origin_z, p.cell));
        }
        const Vec2 origin = render::water::clipmap_frame_origin(cam, cell, levels);
        for (u32 l = 0; l < levels; ++l) {
            const f32 c = cell * static_cast<f32>(1u << l);
            CHECK(on_grid(origin.x + render::terrain::level_origin(cam.x - origin.x, c), 2.0f * c));
            CHECK(on_grid(origin.y + render::terrain::level_origin(cam.y - origin.y, c), 2.0f * c));
        }
    }
    // A 0.3-cell camera move keeps every level-0 patch where it was (no swimming).
    const auto a = world_patches(Vec2(10.1f, 20.1f));
    const auto b = world_patches(Vec2(10.1f + 0.3f * cell, 20.1f));
    REQUIRE(a.size() == b.size());
    for (usize i = 0; i < a.size(); ++i) {
        if (a[i].level == 0u) {
            CHECK(a[i].origin_x == b[i].origin_x);
            CHECK(a[i].origin_z == b[i].origin_z);
        }
    }
    // Outer-edge vertices of a fine level morph onto the coarser grid (no T-junction cracks), and the
    // wave fade cell there equals the coarser level's, so displacements agree on the seam.
    const Vec2 cam(3.3f, -7.9f);
    const Vec2 origin = render::water::clipmap_frame_origin(cam, cell, levels);
    const Vec2 local = cam - origin;
    const auto patches = render::terrain::build_clipmap_patches(local, cell, levels);
    const auto waves = render::water::build_gerstner_waves({.wave_height_m = 1.0f, .wave_length_m = 6.0f});
    u32 seam = 0;
    for (const auto& p : patches) {
        if (p.level + 1u >= levels) continue;
        const f32 lo_x = render::terrain::level_origin(local.x, p.cell);
        const f32 lo_z = render::terrain::level_origin(local.y, p.cell);
        const f32 hi = static_cast<f32>(render::terrain::kLevelCells) * p.cell;
        for (u32 j = 0; j <= p.quads_z; ++j) {
            for (u32 i = 0; i <= p.quads_x; ++i) {
                const Vec2 v = render::terrain::morph_vertex(p, i, j, local);
                const bool edge = v.x <= lo_x + 1e-3f || v.y <= lo_z + 1e-3f || v.x >= lo_x + hi - 1e-3f ||
                                  v.y >= lo_z + hi - 1e-3f;
                if (!edge) continue;
                ++seam;
                const f32 coarse = 2.0f * p.cell;
                CHECK(std::abs(v.x / coarse - std::round(v.x / coarse)) < 1e-4f);
                CHECK(std::abs(v.y / coarse - std::round(v.y / coarse)) < 1e-4f);
                const auto fine = render::water::sample_gerstner(waves, origin + v, 1.0f, p.cell * 2.0f);
                const auto coarse_s = render::water::sample_gerstner(waves, origin + v, 1.0f, coarse);
                CHECK(glm::length(fine.displacement - coarse_s.displacement) < 1e-5f);
            }
        }
    }
    CHECK(seam > 0u);
}

TEST_CASE("Water depth gradient: Beer-Lambert over a 0-10 m seabed ramp", "[pbr][water][vulkan]") {
    const bool rz = GENERATE(false, true);
    water_test::Rig rig;
    if (!rig.init(rz)) return;
    rig.seabed(257, 0.25f, Vec3(-32.0f, 0.0f, -32.0f), ramp_height);
    rig.pbr.set_water(water_test::calm_water());
    const auto cam = water_test::camera(Vec3(0.0f, 30.0f, 0.001f), Vec3(0.0f, 0.0f, 0.0f), rig.width, rig.height, rz);
    const auto frame = rig.render(cam, water_test::sun_light());
    CHECK(rig.pbr.last_water_patch_count() > 0u);

    struct Sample {
        f32 depth;
        std::array<f32, 4> c;
    };
    std::vector<Sample> line;
    const u32 row = rig.height / 2u;
    for (u32 x = 0; x < rig.width; ++x) {
        const f32 d = pixel_floor_depth(cam, x, row);
        if (d > 0.3f) line.push_back({d, frame.at(x, row)});
    }
    REQUIRE(line.size() > 40u);
    const auto nearest = [&](f32 depth) {
        return std::min_element(line.begin(), line.end(), [&](const Sample& a, const Sample& b) {
                   return std::abs(a.depth - depth) < std::abs(b.depth - depth);
               })->c;
    };
    u32 rises = 0;
    f32 max_step = 0.0f;
    for (usize i = 1; i < line.size(); ++i) {
        rises += line[i].c[0] > line[i - 1].c[0] * 1.02f + 1e-4f ? 1u : 0u;
        max_step = std::max(max_step, std::abs(pbr_test::luminance(line[i].c) - pbr_test::luminance(line[i - 1].c)));
    }
    const auto shallow = nearest(0.5f);
    const auto two = nearest(2.0f);
    const auto eight = nearest(8.0f);
    const auto deep = nearest(10.0f);
    UNSCOPED_INFO("rz " << rz << " 0.5m " << shallow[0] << "," << shallow[1] << "," << shallow[2] << " | 2m "
                        << pbr_test::luminance(two) << " | 8m " << pbr_test::luminance(eight) << " | 10m " << deep[0]
                        << "," << deep[1] << "," << deep[2] << " | rises " << rises << " max step " << max_step);
    CHECK(rises == 0u);                                   // red fades monotonically with depth
    CHECK(max_step < 0.1f * pbr_test::luminance(shallow)); // continuous gradient
    CHECK(deep[2] > deep[1]);                              // cobalt: B > G > R at 10 m
    CHECK(deep[1] > deep[0]);
    CHECK(shallow[1] > shallow[0]);                        // emerald/turquoise in the shallows
    CHECK(shallow[0] > 3.0f * deep[0]);
    CHECK(pbr_test::luminance(two) > 1.3f * pbr_test::luminance(eight)); // 2 m != 8 m (no path cap)
    REQUIRE(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Horizon ocean writes its depth and color with nothing behind it", "[pbr][water][vulkan]") {
    const bool rz = GENERATE(false, true);
    water_test::Rig rig;
    if (!rig.init(rz)) return;
    auto water = water_test::calm_water();
    water.wave_height_m = 0.8f;
    water.reflection_strength = 1.0f;
    rig.pbr.set_water(water);
    const auto cam = water_test::camera(Vec3(0.0f, 6.0f, 0.0f), Vec3(0.0f, 5.0f, -100.0f), rig.width, rig.height, rz,
                                        60.0f, 1000.0f);
    const auto frame = rig.render(cam, water_test::sun_light());
    const f32 far_depth = rz ? 0.0f : 1.0f;
    u32 water_px = 0, lit_px = 0, sky_px = 0;
    for (u32 y = 0; y < rig.height; ++y) {
        for (u32 x = 0; x < rig.width; ++x) {
            const bool below = water_test::pixel_on_plane(cam, x, y, 0.0f).z < cam.position[2] - 1.0f &&
                               y > rig.height / 2u + 4u;
            const bool far = frame.depth_at(x, y) == far_depth;
            if (below) {
                water_px += far ? 0u : 1u;
                lit_px += pbr_test::luminance(frame.at(x, y)) > 1e-3f ? 1u : 0u;
            } else if (y < rig.height / 4u) {
                sky_px += far ? 1u : 0u;
            }
        }
    }
    const u32 below_total = rig.width * (rig.height / 2u - 5u);
    INFO("rz " << rz << " water depth px " << water_px << " lit " << lit_px << " / " << below_total << ", sky " << sky_px);
    CHECK(water_px >= below_total * 99u / 100u); // depth written all the way to the horizon
    CHECK(lit_px >= below_total * 99u / 100u);
    CHECK(sky_px == rig.width * (rig.height / 4u)); // sky stays at the far plane
    REQUIRE(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Horizon skirt stays visible from 500 m up", "[pbr][water][horizon][vulkan]") {
    const bool rz = GENERATE(false, true);
    water_test::Rig rig;
    if (!rig.init(rz)) return;
    // Looking 2.3 degrees down from 500 m: every clipmap ring (<= ~1 km out, >= 26 degrees down) is
    // below the view, so only the horizon skirt (pushed out to ~12 km) can reach into it.
    const auto cam = water_test::camera(Vec3(0.0f, 500.0f, 0.0f), Vec3(0.0f, 460.0f, -1000.0f), rig.width, rig.height,
                                        rz, 40.0f, 20000.0f);
    rig.pbr.set_water(std::nullopt);
    const auto dry = rig.render(cam, water_test::sun_light());
    rig.pbr.set_water(water_test::calm_water());
    const auto sea = rig.render(cam, water_test::sun_light());
    u32 ocean = 0, total = 0;
    for (u32 y = rig.height / 2u + 4u; y < rig.height; ++y) {
        for (u32 x = 0; x < rig.width; ++x) {
            ++total;
            ocean += std::abs(pbr_test::luminance(sea.at(x, y)) - pbr_test::luminance(dry.at(x, y))) > 1e-4f ? 1u : 0u;
        }
    }
    INFO("rz " << rz << " patches " << rig.pbr.last_water_patch_count() << " ocean px " << ocean << "/" << total);
    CHECK(rig.pbr.last_water_patch_count() > 0u);
    CHECK(ocean * 100u >= total * 99u);
    REQUIRE(rig.device->validation_error_count() == 0u);
}
TEST_CASE("Water pass skips without water and survives A -> B -> A resizes in flight", "[pbr][water][resize][vulkan]") {
    water_test::Rig rig;
    if (!rig.init(true, 96, 64)) return;
    const auto lights = water_test::sun_light();
    // No water, no transparent draws: nothing recorded even with invalid targets.
    {
        auto cmd = rig.device->create_command_list();
        REQUIRE(cmd.has_value());
        (*cmd)->begin();
        CHECK(rig.pbr.render_transparent(*rig.device, **cmd, water_test::camera(Vec3(0, 5, 0), Vec3(0, 0, -20), 96, 64, true),
                                         lights, {}, {}, {}, {})
                  .has_value());
        (*cmd)->end();
        REQUIRE(rig.device->submit(**cmd).has_value());
        CHECK(rig.pbr.last_water_patch_count() == 0u);
    }
    rig.pbr.set_water(render::PbrWaterData{.wave_height_m = 1.0f, .wave_length_m = 10.0f});
    struct Target {
        u32 w, h;
        pbr_test::GbufferTargetBundle bundle{};
        rhi::TextureHandle emissive{};
    };
    std::array<Target, 2> targets{{{96u, 64u}, {72u, 48u}}};
    for (auto& t : targets) {
        t.bundle = pbr_test::GbufferTargetBundle::create(*rig.device, t.w, t.h);
        auto em = rig.device->create_texture({.width = t.w, .height = t.h, .format = rhi::Format::RGBA16_FLOAT,
                                              .render_target = true, .debug_name = "test_water_resize_em"});
        REQUIRE(em.has_value());
        t.emissive = *em;
        t.bundle.targets.emissive = t.emissive;
    }
    std::vector<std::unique_ptr<rhi::IRhiCommandList>> lists;
    u64 prev = 0;
    for (u32 frame = 0; frame < 5u; ++frame) {
        Target& t = targets[frame % 2u];
        auto cam = water_test::camera(Vec3(0.0f, 5.0f, 0.0f), Vec3(0.0f, 0.0f, -20.0f), t.w, t.h, true);
        cam.frame_index = frame;
        render::CsmCascadeData csm{};
        auto cmd_ret = rig.device->create_command_list();
        REQUIRE(cmd_ret.has_value());
        auto& cmd = **cmd_ret;
        cmd.begin();
        REQUIRE(rig.pbr.render_gbuffer(*rig.device, cmd, cam, {}, t.bundle.targets).has_value());
        REQUIRE(rig.pbr.render_deferred_lighting(*rig.device, cmd, cam, lights, t.bundle.targets, {}, csm, t.bundle.hdr_lit)
                    .has_value());
        REQUIRE(rig.pbr.render_transparent(*rig.device, cmd, cam, lights, {}, {}, t.bundle.targets.depth, t.bundle.hdr_lit)
                    .has_value());
        cmd.end();
        REQUIRE(rig.device->submit_async(cmd).has_value());
        lists.push_back(std::move(*cmd_ret));
        if (prev != 0u) rig.device->wait_for_submission(prev);
        prev = rig.device->last_submission_id();
        CHECK(rig.pbr.last_water_patch_count() > 0u);
    }
    rig.device->wait_idle();
    for (auto& t : targets) {
        auto hdr = rig.device->readback_texture(t.bundle.hdr_lit);
        REQUIRE(hdr.has_value());
        u32 bad = 0;
        for (u32 y = 0; y < t.h; ++y) {
            for (u32 x = 0; x < t.w; ++x) {
                const auto c = pbr_test::read_rgba16f(*hdr, t.w, x, y);
                bad += std::isfinite(c[0] + c[1] + c[2] + c[3]) ? 0u : 1u;
            }
        }
        CHECK(bad == 0u);
        CHECK(pbr_test::luminance(pbr_test::read_rgba16f(*hdr, t.w, t.w / 2u, t.h - 2u)) > 0.0f);
    }
    lists.clear();
    for (auto& t : targets) {
        rig.device->destroy_texture(t.emissive);
        t.bundle.destroy(*rig.device);
    }
    // Removing the water stops the pass.
    rig.pbr.set_water(std::nullopt);
    const auto frame = rig.render(water_test::camera(Vec3(0, 5, 0), Vec3(0, 0, -20), rig.width, rig.height, true), lights);
    CHECK(rig.pbr.last_water_patch_count() == 0u);
    CHECK(frame.depth_at(rig.width / 2u, rig.height - 2u) == 0.0f); // far again (Reversed-Z clear)
    REQUIRE(rig.device->validation_error_count() == 0u);
}

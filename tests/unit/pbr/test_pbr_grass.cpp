// Stage 2.5 GPU grass: CPU mirrors (placement grid, distance thinning, blade curve, interaction RT
// update) and the G-Buffer pass over a flat terrain: off is bit-identical, blades cover the near
// ground and are deterministic, roots inherit the terrain albedo, an interactor presses a lasting
// trail into the interaction RT that recovers over time, validation stays clean.
#include "terrain_test_helpers.hpp"

#include "yunreal/render/grass.hpp"

#include <catch2/catch_approx.hpp>

#include <cmath>

using namespace yr;
using namespace yr::pbr_test;
using namespace yr::terrain_test;
namespace gr = yr::render::grass;

namespace {

constexpr u32 kGrassSamples = 129; // 128 m flat terrain at 1 m spacing

struct Solid {
    rhi::IRhiDevice* device = nullptr;
    std::vector<rhi::TextureHandle> list;
    rhi::TextureHandle make(std::array<u8, 4> c, rhi::Format format = rhi::Format::RGBA8_UNORM) {
        std::vector<u8> px(4u * 4u * 4u);
        for (usize i = 0; i < px.size(); i += 4u) std::copy(c.begin(), c.end(), px.begin() + static_cast<std::ptrdiff_t>(i));
        auto t = device->create_texture({.width = 4, .height = 4, .format = format, .debug_name = "test_grass_solid"});
        REQUIRE(t.has_value());
        REQUIRE(device->upload_texture(*t, px).has_value());
        list.push_back(*t);
        return *t;
    }
    ~Solid() {
        if (!device) return;
        device->wait_idle();
        for (auto t : list) device->destroy_texture(t);
    }
};

struct Frame {
    std::vector<u8> albedo, normal;
};

Frame draw(TerrainRig& rig, const render::PbrCameraData& cam) {
    rig.gbuffer(cam);
    Frame f;
    auto a = rig.device->readback_texture(rig.bundle.targets.albedo);
    auto n = rig.device->readback_texture(rig.bundle.targets.normal);
    REQUIRE(a.has_value());
    REQUIRE(n.has_value());
    f.albedo = std::move(*a);
    f.normal = std::move(*n);
    return f;
}

/// Pixels of the rectangle [x0, x1) x [y0, y1) whose albedo differs from `base` (grass drawn there).
u32 covered(const Frame& f, const Frame& base, u32 width, u32 x0, u32 y0, u32 x1, u32 y1) {
    u32 n = 0;
    for (u32 y = y0; y < y1; ++y) {
        for (u32 x = x0; x < x1; ++x) {
            n += read_rgba8(f.albedo, width, x, y) != read_rgba8(base.albedo, width, x, y) ? 1u : 0u;
        }
    }
    return n;
}

ecs::GrassField test_field() {
    ecs::GrassField f{};
    f.density_per_m2 = 64.0f;
    f.radius_m = 24.0f;
    f.fade_m = 4.0f;
    f.lod_distance_m = 6.0f;
    f.patch_coverage = 1.0f; // no bare patches: coverage checks stay local
    f.min_height_m = 0.3f;
    f.max_height_m = 0.4f;
    f.width_m = 0.02f;
    return f;
}

} // namespace

TEST_CASE("Grass placement grid, distance thinning and fade", "[pbr][grass]") {
    ecs::GrassField f = test_field();
    const auto g = gr::placement_grid(f, 10.3f, -7.9f);
    CHECK(g.spacing_m == Catch::Approx(0.125f));
    CHECK(g.dim == 385u); // ceil(48 / 0.125) + 1
    CHECK(static_cast<f32>(g.origin[0]) * g.spacing_m <= 10.3f - 24.0f);
    // Extreme densities widen the spacing instead of growing the grid past the cap.
    f.density_per_m2 = 1e6f;
    CHECK(gr::placement_grid(f, 0.0f, 0.0f).dim == render::kGrassMaxGridDim);
    f = test_field();
    CHECK(gr::distance_keep(f, 0.0f) == 1.0f);
    CHECK(gr::distance_keep(f, 6.0f) == 1.0f);
    CHECK(gr::distance_keep(f, 24.0f) == Catch::Approx(f.far_keep));
    CHECK(gr::distance_keep(f, 15.0f) < 1.0f);
    CHECK(gr::distance_height_scale(f, 10.0f) == 1.0f);
    CHECK(gr::distance_height_scale(f, 24.0f) == 0.0f);
    // World-anchored jitter: the same cell gives the same position whatever the camera.
    CHECK(gr::cell_position(5, -3, 0.125f, 1u) == gr::cell_position(5, -3, 0.125f, 1u));
    CHECK(gr::cell_position(5, -3, 0.125f, 1u) != gr::cell_position(5, -3, 0.125f, 2u));
    const Vec2 p = gr::cell_position(5, -3, 0.125f, 1u);
    CHECK(p.x >= 5.0f * 0.125f);
    CHECK(p.x < 6.0f * 0.125f);
}

TEST_CASE("Grass clumps and patches are deterministic noise fields", "[pbr][grass]") {
    ecs::GrassField f = test_field();
    const auto c = gr::nearest_clump(f, Vec2(3.3f, 4.4f));
    CHECK(glm::length(c.center - Vec2(3.3f, 4.4f)) < 2.0f * f.clump_size_m);
    CHECK(c.id >= 0.0f);
    CHECK(c.id < 1.0f);
    f.patch_coverage = 0.5f;
    u32 dense = 0;
    u32 bare = 0;
    for (i32 i = 0; i < 400; ++i) {
        const f32 d = gr::patch_density(f, Vec2(static_cast<f32>(i) * 1.7f, static_cast<f32>(i % 23) * 2.3f));
        dense += d > 0.99f ? 1u : 0u;
        bare += d < 0.01f ? 1u : 0u;
    }
    CHECK(dense > 40u); // both full patches and bare ground
    CHECK(bare > 40u);
    f.patch_coverage = 1.0f;
    CHECK(gr::patch_density(f, Vec2(1.0f)) == 1.0f);
}

TEST_CASE("Grass blade curve keeps its length when bent by wind or pressed flat", "[pbr][grass]") {
    const Vec3 root(1.0f, 2.0f, 3.0f);
    for (const Vec2 push : {Vec2(0.0f), Vec2(0.4f, 0.0f), Vec2(0.0f, -1.4f), Vec2(3.0f, 3.0f)}) {
        for (const f32 bend : {0.0f, 0.35f, 1.0f}) {
            INFO("push " << push.x << ", " << push.y << " bend " << bend);
            const auto c = gr::blade_curve(root, 0.5f, Vec2(1.0f, 0.0f), 0.3f, bend, push);
            CHECK(gr::bezier(c, 0.0f) == root);
            CHECK(gr::curve_length(c) == Catch::Approx(0.5f).epsilon(0.12));
            CHECK(gr::bezier(c, 1.0f).y > root.y); // never below the ground
        }
    }
    // A strong push lays the tip down; no push keeps it high.
    const auto rest = gr::blade_curve(root, 0.5f, Vec2(1.0f, 0.0f), 0.0f, 0.35f, Vec2(0.0f));
    const auto flat = gr::blade_curve(root, 0.5f, Vec2(1.0f, 0.0f), 0.0f, 0.35f, Vec2(0.0f, 1.4f));
    CHECK(gr::bezier(rest, 1.0f).y - root.y == Catch::Approx(0.5f));
    CHECK(gr::bezier(flat, 1.0f).y - root.y < 0.2f);
    CHECK(gr::bezier(flat, 1.0f).z - root.z > 0.4f);
}

TEST_CASE("Grass interaction texel pushes away and recovers over time", "[pbr][grass]") {
    const std::vector<render::FoliageInteractor> its = {{.position = {0.0f, 0.0f, 0.0f}, .radius = 1.0f}};
    const Vec2 pushed = gr::interaction_update(Vec2(0.0f), Vec2(0.3f, 0.0f), 0.016f, 2.0f, 1.0f, its);
    CHECK(pushed.x > 0.5f); // away from the interactor (+X), strong near it
    CHECK(pushed.y == 0.0f);
    CHECK(gr::interaction_update(Vec2(0.0f), Vec2(2.0f, 0.0f), 0.016f, 2.0f, 1.0f, its) == Vec2(0.0f));
    // Without interactors the trail decays by exp(-dt / recover); dt 0 keeps it.
    const Vec2 v(0.8f, 0.0f);
    CHECK(gr::interaction_update(v, Vec2(0.0f), 2.0f, 2.0f, 1.0f, {}).x == Catch::Approx(0.8f * std::exp(-1.0f)));
    CHECK(gr::interaction_update(v, Vec2(0.0f), 0.0f, 2.0f, 1.0f, {}) == v);
    // Toroidal texel: the same world cell maps to the same texel from any window.
    CHECK(gr::interaction_texel(-1, 257) == std::array<u32, 2>{255u, 1u});
}

TEST_CASE("Grass blades into the G-Buffer: coverage, determinism, ground colour, interaction trail",
          "[pbr][grass][vulkan]") {
    TerrainRig rig;
    if (!rig.init(false, kGrassSamples, 1.0f, Vec3(0.0f), [](f32, f32) { return 0.0f; })) return;
    Solid tx{rig.device.get()};
    auto t = terrain_data(rig.heights, kGrassSamples, kGrassSamples, 1.0f, Vec3(0.0f));
    t.macro_albedo = tx.make({200, 40, 40, 255}); // red ground
    rig.pbr.set_terrain(t);
    const auto cam = camera_at(Vec3(64.0f, 1.2f, 64.0f), Vec3(64.0f, 0.0f, 58.0f), rig.width, rig.height);
    const Frame base = draw(rig, cam);

    // Hidden grass: bit for bit the terrain-only frame.
    render::PbrGrassData data{.field = test_field()};
    data.field.visible = false;
    rig.pbr.set_grass(data);
    const Frame hidden = draw(rig, cam);
    CHECK(hidden.albedo == base.albedo);
    CHECK(hidden.normal == base.normal);

    // Visible: the near ground (lower half of the image) is mostly covered by blades.
    data.field.visible = true;
    rig.pbr.set_grass(data);
    const Frame on = draw(rig, cam);
    const u32 w = rig.width;
    const u32 h = rig.height;
    const u32 lower = covered(on, base, w, 0, h / 2u, w, h);
    CHECK(lower > (w * (h / 2u)) / 4u);
    CHECK(draw(rig, cam).albedo == on.albedo); // deterministic placement and shading
    // Blades stand: their normals are not the flat ground normal.
    u32 tilted = 0;
    for (u32 y = h / 2u; y < h; ++y) {
        for (u32 x = 0; x < w; ++x) tilted += read_rgba16f(on.normal, w, x, y)[1] < 0.9f ? 1u : 0u;
    }
    CHECK(tilted > lower / 4u);

    // Ground inheritance: the same blades over red ground are redder than over blue ground.
    data.field.ground_blend = 1.0f;
    data.field.root_ao = 1.0f;
    rig.pbr.set_grass(data);
    const auto red_minus_blue = [&](const Frame& f, const Frame& ground) {
        f64 sum = 0.0;
        u32 drawn = 0;
        for (u32 y = h / 2u; y < h; ++y) {
            for (u32 x = 0; x < w; ++x) {
                const auto a = read_rgba8(f.albedo, w, x, y);
                if (a == read_rgba8(ground.albedo, w, x, y)) continue;
                ++drawn;
                sum += static_cast<f64>(a[0]) - static_cast<f64>(a[2]);
            }
        }
        REQUIRE(drawn > 0u);
        return sum / static_cast<f64>(drawn);
    };
    const f64 on_red = red_minus_blue(draw(rig, cam), base);
    t.macro_albedo = tx.make({40, 40, 200, 255}); // blue ground
    rig.pbr.set_terrain(t);
    rig.pbr.set_grass(std::nullopt);
    const Frame blue_base = draw(rig, cam);
    rig.pbr.set_grass(data);
    const f64 on_blue = red_minus_blue(draw(rig, cam), blue_base);
    INFO("red-blue over red ground " << on_red << ", over blue ground " << on_blue);
    CHECK(on_red > on_blue + 20.0);
    data.field = test_field();

    // Interaction: a top-down view of a pressed spot. Pressed blades lie flat and cover more ground.
    const auto top = camera_at(Vec3(64.0f, 3.0f, 64.001f), Vec3(64.0f, 0.0f, 64.0f), rig.width, rig.height);
    rig.pbr.set_grass(std::nullopt);
    const Frame top_base = draw(rig, top);
    // The box spans the 1 m interactor disk (and the blades pushed out of it).
    const u32 cx0 = w / 2u - 62u;
    const u32 cx1 = w / 2u + 62u;
    const u32 cy0 = h / 2u - 62u;
    const u32 cy1 = h / 2u + 62u;
    data.delta_time_s = 0.0f;
    rig.pbr.set_grass(data);
    const u32 upright = covered(draw(rig, top), top_base, w, cx0, cy0, cx1, cy1);
    data.interactors = {{.position = {64.0f, 0.0f, 64.0f}, .radius = 1.0f}};
    data.wind.interaction_strength = 1.0f;
    rig.pbr.set_grass(data);
    (void)draw(rig, top);
    const u32 pressed = covered(draw(rig, top), top_base, w, cx0, cy0, cx1, cy1);
    INFO("upright " << upright << " pressed " << pressed);
    CHECK(pressed > upright + upright / 8u);
    // The interactor leaves: dt 0 keeps the trail, a long step lets it recover.
    data.interactors.clear();
    rig.pbr.set_grass(data);
    const u32 kept = covered(draw(rig, top), top_base, w, cx0, cy0, cx1, cy1);
    CHECK(kept == pressed);
    data.delta_time_s = 20.0f;
    rig.pbr.set_grass(data);
    const Frame recovered = draw(rig, top);
    const u32 back = covered(recovered, top_base, w, cx0, cy0, cx1, cy1);
    CHECK(back + upright / 20u >= upright); // exp(-10) of the trail is left
    CHECK(back <= upright + upright / 20u);

    const auto stats = rig.pbr.last_grass_stats(*rig.device);
    CHECK(stats.valid);
    CHECK(stats.near_blades + stats.far_blades > 0u);
    CHECK(stats.dropped == 0u);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Grass biome shape and colour mirrors", "[pbr][grass][biome]") {
    ecs::GrassField f = test_field();
    // Clumping keeps the root in its own cell and is the identity by default.
    const Vec2 p(3.3f, 4.4f);
    const auto c = gr::nearest_clump(f, p);
    CHECK(gr::tighten_to_clump(p, c.center, 0.0f) == p);
    const Vec2 q = gr::tighten_to_clump(p, c.center, 0.8f);
    CHECK(glm::length(q - c.center) < glm::length(p - c.center));
    CHECK(gr::nearest_clump(f, q).id == c.id);
    // Taper: full width at the root, blunt (small) against needle (large).
    CHECK(gr::width_profile(0.0f, 0.6f) == Catch::Approx(1.0f));
    CHECK(gr::width_profile(0.6f, 0.2f) > gr::width_profile(0.6f, 0.6f));
    CHECK(gr::width_profile(0.6f, 0.6f) > gr::width_profile(0.6f, 2.5f));
    // Colour patches: both ends of the range occur; neighbours agree.
    f32 lo = 1.0f;
    f32 hi = 0.0f;
    for (i32 i = 0; i < 400; ++i) {
        const Vec2 at(static_cast<f32>(i) * 3.1f, static_cast<f32>(i % 17) * 5.3f);
        const f32 m = gr::macro_weight(f, at);
        lo = (std::min)(lo, m);
        hi = (std::max)(hi, m);
        CHECK(std::abs(gr::macro_weight(f, at + Vec2(0.05f)) - m) < 0.1f);
    }
    CHECK(lo < 0.1f);
    CHECK(hi > 0.9f);
}

TEST_CASE("Grass biome parameters reach the G-Buffer; defaults and idle ones change nothing",
          "[pbr][grass][biome][vulkan]") {
    TerrainRig rig;
    if (!rig.init(false, kGrassSamples, 1.0f, Vec3(0.0f), [](f32, f32) { return 0.0f; })) return;
    rig.pbr.set_terrain(terrain_data(rig.heights, kGrassSamples, kGrassSamples, 1.0f, Vec3(0.0f)));
    const auto cam = camera_at(Vec3(64.0f, 1.2f, 64.0f), Vec3(64.0f, 0.0f, 58.0f), rig.width, rig.height);
    const auto shot = [&](const ecs::GrassField& f, std::array<f32, 3> to_sun = {0.0f, 1.0f, 0.0f}) {
        rig.pbr.set_grass(render::PbrGrassData{.field = f, .to_sun = to_sun});
        return draw(rig, cam);
    };
    const Frame base = shot(test_field());
    const auto changes = [&](auto edit) {
        ecs::GrassField f = test_field();
        edit(f);
        return shot(f).albedo != base.albedo;
    };
    // Colours whose weight is 0 must not matter.
    CHECK_FALSE(changes([](auto& f) { f.root_color = {1.0f, 0.0f, 0.0f}; }));
    CHECK_FALSE(changes([](auto& f) { f.macro_color = {1.0f, 0.0f, 0.0f}; f.macro_scale_m = 3.0f; }));
    CHECK_FALSE(changes([](auto& f) { f.backlight_color = {1.0f, 0.0f, 0.0f}; }));
    CHECK(shot(test_field(), {0.0f, 0.3f, -0.95f}).albedo == base.albedo);
    // Every biome control does something.
    CHECK(changes([](auto& f) { f.tip_taper = 2.5f; }));
    CHECK(changes([](auto& f) { f.rest_lean = 0.8f; }));
    CHECK(changes([](auto& f) { f.clump_tightness = 0.8f; }));
    CHECK(changes([](auto& f) { f.root_ground_inherit = 0.0f; f.root_color = {0.6f, 0.0f, 0.0f}; }));
    CHECK(changes([](auto& f) { f.macro_strength = 1.0f; f.macro_color = {0.6f, 0.0f, 0.0f}; }));
    // Backlight only acts against the sun.
    ecs::GrassField lit = test_field();
    lit.backlight = 1.5f;
    lit.backlight_color = {0.9f, 0.1f, 0.1f};
    const Frame against = shot(lit, {0.0f, 0.3f, -0.95f});
    const Frame with = shot(lit, {0.0f, 0.3f, 0.95f});
    const auto red = [](const Frame& f) {
        u64 n = 0;
        for (usize i = 0; i < f.albedo.size(); i += 4u) n += f.albedo[i];
        return n;
    };
    CHECK(red(against) > red(with));
    CHECK(rig.device->validation_error_count() == 0u);
}

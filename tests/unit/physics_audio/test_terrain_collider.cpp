// ECR-G01 terrain colliders: Jolt HeightFieldShape built from ecs::Terrain through the
// heightfield provider (raycast accuracy, padding, lifecycle, character slopes, determinism).
#include "yunreal/physics/physics_world.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <memory>
#include <utility>

using namespace yr;
using namespace yr::physics;

namespace {

constexpr f32 kDt = 1.0f / 60.0f;

/// Same split as Jolt (and the clipmap renderer): cell diagonal (x, z) -> (x + 1, z + 1).
f32 reference_height(const HeightfieldSource& s, f32 lx, f32 lz) {
    const f32 u = lx / s.spacing;
    const f32 v = lz / s.spacing;
    const u32 i = std::min(static_cast<u32>(std::floor(u)), s.width - 2);
    const u32 j = std::min(static_cast<u32>(std::floor(v)), s.depth - 2);
    const f32 fx = u - static_cast<f32>(i);
    const f32 fz = v - static_cast<f32>(j);
    const auto h = [&](u32 x, u32 z) { return s.heights[z * s.width + x]; };
    if (fz >= fx) {
        return h(i, j) + fz * (h(i, j + 1) - h(i, j)) + fx * (h(i + 1, j + 1) - h(i, j + 1));
    }
    return h(i, j) + fx * (h(i + 1, j) - h(i, j)) + fz * (h(i + 1, j + 1) - h(i + 1, j));
}

std::shared_ptr<HeightfieldSource> make_source(u32 w, u32 d, f32 spacing, auto&& fn) {
    auto s = std::make_shared<HeightfieldSource>(HeightfieldSource{.width = w, .depth = d, .spacing = spacing});
    s->heights.resize(static_cast<usize>(w) * d);
    for (u32 z = 0; z < d; ++z) {
        for (u32 x = 0; x < w; ++x) {
            s->heights[z * w + x] = fn(static_cast<f32>(x) * spacing, static_cast<f32>(z) * spacing);
        }
    }
    return s;
}

flecs::entity add_terrain(ecs::World& world, const char* name, Vec3 pos, u32 w, u32 d) {
    return world.raw().entity(name)
        .set<ecs::Transform>({.position = {pos.x, pos.y, pos.z}})
        .set<ecs::Terrain>({.heightmap = name, .heightmap_width = w, .heightmap_height = d});
}

} // namespace

TEST_CASE("Terrain heightfield raycasts match the source heights and miss the padding",
          "[physics][terrain]") {
    // Non-square 100 x 60 samples: padded to 100 x 100 (block multiple) with no-collision samples.
    const auto src = make_source(100, 60, 1.0f, [](f32 x, f32 z) {
        return 5.0f + 3.0f * std::sin(x * 0.13f) * std::cos(z * 0.21f) + 0.02f * x;
    });
    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    int provider_calls = 0;
    w.set_heightfield_provider([&](const ecs::Terrain& t) -> std::shared_ptr<const HeightfieldSource> {
        ++provider_calls;
        return t.heightmap == "island" ? src : nullptr;
    });
    ecs::World world;
    const Vec3 origin(10.0f, 2.0f, -20.0f);
    const flecs::entity e = add_terrain(world, "island", origin, 100, 60);
    auto synced = w.sync_from_ecs(world);
    REQUIRE(synced.has_value());
    CHECK(*synced == 1u);
    REQUIRE(w.step(kDt).has_value());

    f32 max_err = 0.0f;
    for (u32 k = 0; k < 400; ++k) {
        // Deterministic scatter strictly inside the sampled area, off the sample grid.
        const f32 lx = std::fmod(static_cast<f32>(k) * 7.37f + 0.31f, 98.6f) + 0.2f;
        const f32 lz = std::fmod(static_cast<f32>(k) * 3.91f + 0.17f, 58.6f) + 0.2f;
        const auto hit = w.raycast(origin + Vec3(lx, 200.0f, lz), Vec3(0, -1, 0), 400.0f);
        REQUIRE(hit.has_value());
        CHECK(hit->user_data == e.id());
        max_err = std::max(max_err, std::abs(hit->point.y - (origin.y + reference_height(*src, lx, lz))));
    }
    INFO("max raycast height error " << max_err);
    CHECK(max_err < 0.05f);

    // Padding outside the 100 x 60 samples (inside the 100 x 100 grid) and beyond it is no-collision.
    CHECK_FALSE(w.raycast(origin + Vec3(50.0f, 200.0f, 70.0f), Vec3(0, -1, 0), 400.0f).has_value());
    CHECK_FALSE(w.raycast(origin + Vec3(110.0f, 200.0f, 30.0f), Vec3(0, -1, 0), 400.0f).has_value());
    // The layer mask filters terrain hits like any collider.
    CHECK_FALSE(w.raycast(origin + Vec3(50.0f, 200.0f, 30.0f), Vec3(0, -1, 0), 400.0f,
                          QueryFilter{.layer_mask = 2u}).has_value());

    // Unchanged inputs: no rebuild. Moving the terrain rebuilds it at the new origin.
    REQUIRE(w.sync_from_ecs(world).has_value());
    CHECK(provider_calls == 1);
    e.set<ecs::Transform>({.position = {origin.x, origin.y + 10.0f, origin.z}});
    REQUIRE(w.sync_from_ecs(world).has_value());
    CHECK(provider_calls == 2);
    const auto moved = w.raycast(origin + Vec3(40.0f, 200.0f, 20.0f), Vec3(0, -1, 0), 400.0f);
    REQUIRE(moved.has_value());
    CHECK(std::abs(moved->point.y - (origin.y + 10.0f + reference_height(*src, 40.0f, 20.0f))) < 0.05f);

    // generate_collider = false / removed component / destroyed entity drop the body.
    ecs::Terrain t = e.get<ecs::Terrain>();
    t.generate_collider = false;
    e.set<ecs::Terrain>(t);
    REQUIRE(w.sync_from_ecs(world).has_value());
    CHECK_FALSE(w.raycast(origin + Vec3(40.0f, 200.0f, 20.0f), Vec3(0, -1, 0), 400.0f).has_value());
    t.generate_collider = true;
    e.set<ecs::Terrain>(t);
    REQUIRE(w.sync_from_ecs(world).has_value());
    CHECK(w.raycast(origin + Vec3(40.0f, 200.0f, 20.0f), Vec3(0, -1, 0), 400.0f).has_value());
    e.destruct();
    REQUIRE(w.sync_from_ecs(world).has_value());
    CHECK_FALSE(w.raycast(origin + Vec3(40.0f, 200.0f, 20.0f), Vec3(0, -1, 0), 400.0f).has_value());
}

TEST_CASE("Terrain heightfields pad to a block multiple, not a power of two", "[physics][terrain]") {
    // 13 x 9 -> 16 x 16 grid; 21 x 10 -> 24 x 24 (a power of two would be 32 x 32).
    for (const auto [w_samples, d_samples] : {std::pair{13u, 9u}, std::pair{21u, 10u}}) {
        INFO(w_samples << " x " << d_samples);
        const auto src = make_source(w_samples, d_samples, 1.0f, [](f32 x, f32 z) { return 1.0f + 0.3f * x - 0.2f * z; });
        PhysicsWorld w;
        REQUIRE(w.initialize().has_value());
        w.set_heightfield_provider([&](const ecs::Terrain&) -> std::shared_ptr<const HeightfieldSource> { return src; });
        ecs::World world;
        const flecs::entity e = add_terrain(world, "small", Vec3(0.0f), w_samples, d_samples);
        auto synced = w.sync_from_ecs(world);
        REQUIRE(synced.has_value());
        REQUIRE(*synced == 1u);
        const auto down = [&](f32 x, f32 z) { return w.raycast(Vec3(x, 50.0f, z), Vec3(0, -1, 0), 100.0f); };
        const f32 max_x = static_cast<f32>(w_samples - 1u);
        const f32 max_z = static_cast<f32>(d_samples - 1u);
        // Inside, including the last cell row/column: exact plane heights.
        for (const Vec2 p : {Vec2(0.3f, 0.4f), Vec2(max_x - 0.3f, max_z - 0.4f), Vec2(max_x * 0.5f, max_z * 0.5f)}) {
            const auto hit = down(p.x, p.y);
            REQUIRE(hit.has_value());
            CHECK(hit->user_data == e.id());
            CHECK(std::abs(hit->point.y - reference_height(*src, p.x, p.y)) < 0.05f);
        }
        // Padding cells (cNoCollisionValue) and beyond the grid never collide.
        CHECK_FALSE(down(max_x + 0.5f, 1.0f).has_value());
        CHECK_FALSE(down(1.0f, max_z + 0.5f).has_value());
        CHECK_FALSE(down(max_x + 0.5f, max_z + 0.5f).has_value());
        CHECK_FALSE(down(30.0f, 1.0f).has_value());
    }
}

TEST_CASE("Terrain collider errors are reported once per input set", "[physics][terrain]") {
    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    ecs::World world;
    const flecs::entity e = add_terrain(world, "missing", Vec3(0.0f), 64, 64);
    // No provider yet.
    CHECK_FALSE(w.sync_from_ecs(world).has_value());
    CHECK(w.sync_from_ecs(world).has_value()); // known failure, unchanged inputs: silent
    w.set_heightfield_provider([](const ecs::Terrain&) { return std::shared_ptr<const HeightfieldSource>{}; });
    e.set<ecs::Transform>({.position = {1.0f, 0.0f, 0.0f}});
    auto missing = w.sync_from_ecs(world);
    REQUIRE_FALSE(missing.has_value());
    CHECK(missing.error().code == ErrorCode::NotFound);
    e.set<ecs::Transform>({.position = {1.0f, 0.0f, 0.0f}, .rotation_euler_deg = {0.0f, 45.0f, 0.0f}});
    auto rotated = w.sync_from_ecs(world);
    REQUIRE_FALSE(rotated.has_value());
    CHECK(rotated.error().code == ErrorCode::InvalidArgument);
}

namespace {

struct SlopeRun {
    CharacterStatus last{};
    f32 climbed = 0.0f;
    f32 max_step_dy = 0.0f;
    u64 hash = 0;
};

/// Plane heightfield rising along +x at `deg`; the character walks uphill at 3 m/s for 2 s.
SlopeRun walk_uphill(f32 deg) {
    const f32 slope = std::tan(glm::radians(deg));
    const auto src = make_source(128, 32, 1.0f, [slope](f32 x, f32) { return x * slope; });
    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    w.set_heightfield_provider([src](const ecs::Terrain&) { return src; });
    ecs::World world;
    add_terrain(world, "slope", Vec3(0.0f), 128, 32);
    REQUIRE(w.sync_from_ecs(world).has_value());
    const f32 start_x = 20.3f; // walks across several 4-sample Jolt blocks
    auto c = w.create_character({.position = Vec3(start_x, start_x * slope + 0.05f, 16.2f)});
    REQUIRE(c.has_value());
    for (int i = 0; i < 30; ++i) {
        REQUIRE(w.move_character(*c, Vec3(0.0f), kDt).has_value());
    }
    SlopeRun out;
    const f32 y0 = w.character_position(*c)->y;
    f32 prev_y = y0;
    for (int i = 0; i < 120; ++i) {
        REQUIRE(w.move_character(*c, Vec3(3.0f, 0.0f, 0.0f), kDt).has_value());
        REQUIRE(w.step(kDt).has_value());
        const f32 y = w.character_position(*c)->y;
        out.max_step_dy = std::max(out.max_step_dy, std::abs(y - prev_y));
        prev_y = y;
    }
    out.last = *w.character_status(*c);
    out.climbed = prev_y - y0;
    out.hash = w.state_hash();
    return out;
}

} // namespace

TEST_CASE("Characters walk a 30 degree terrain slope and slide off a 40 degree one",
          "[physics][terrain][character]") {
    const SlopeRun walk = walk_uphill(30.0f);
    INFO("30deg climbed " << walk.climbed << " max per-frame dy " << walk.max_step_dy);
    CHECK(walk.last.grounded);
    CHECK_FALSE(walk.last.on_steep_slope);
    CHECK(walk.climbed > 2.5f); // ~6 m along x * tan(30)
    // 3 m/s * tan(30) / 60 Hz = 0.029 m per frame: no pops at heightfield block boundaries.
    CHECK(walk.max_step_dy < 0.08f);
    CHECK(walk_uphill(30.0f).hash == walk.hash); // deterministic

    const SlopeRun steep = walk_uphill(40.0f);
    INFO("40deg climbed " << steep.climbed);
    CHECK(steep.last.on_steep_slope);
    CHECK_FALSE(steep.last.grounded);
    CHECK(steep.climbed < 0.0f); // slid down despite pushing uphill
    CHECK(walk_uphill(40.0f).hash == steep.hash);
}

TEST_CASE("Terrain holes cut the collider only with cut_collider, rounded inward to whole cells",
          "[physics][terrain][holes]") {
    const auto src = make_source(64, 64, 0.5f, [](f32, f32) { return 1.0f; });
    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    w.set_heightfield_provider([&](const ecs::Terrain&) -> std::shared_ptr<const HeightfieldSource> { return src; });
    ecs::World world;
    const flecs::entity e = add_terrain(world, "island", Vec3(0.0f), 64, 64);
    // Hole [5.2, 10.2) x [6, 12): the gap covers the whole cells in [5.5, 10] x [6, 12].
    ecs::Terrain t = e.get<ecs::Terrain>();
    t.holes.push_back({.min = {5.2f, 6.0f}, .max = {10.2f, 12.0f}});
    e.set<ecs::Terrain>(t);
    REQUIRE(w.sync_from_ecs(world).has_value());
    const auto ground = [&](f32 x, f32 z) { return w.raycast(Vec3(x, 50.0f, z), Vec3(0, -1, 0), 100.0f).has_value(); };
    CHECK(ground(8.0f, 9.0f)); // render-only hole: the collider stays

    t.holes[0].cut_collider = true;
    e.set<ecs::Terrain>(t);
    REQUIRE(w.sync_from_ecs(world).has_value());
    CHECK_FALSE(ground(8.0f, 9.0f));
    CHECK_FALSE(ground(5.6f, 6.1f));
    CHECK_FALSE(ground(9.9f, 11.9f));
    CHECK(ground(5.4f, 9.0f));  // partial cell at the rounded-in edge keeps its collision
    CHECK(ground(10.4f, 9.0f));
    CHECK(ground(8.0f, 5.9f));
    CHECK(ground(8.0f, 12.1f));
    CHECK(ground(20.0f, 20.0f));

    // Holes outside the samples or inverted are ignored.
    t.holes = {{.min = {-10.0f, -10.0f}, .max = {-1.0f, -1.0f}, .cut_collider = true},
               {.min = {9.0f, 9.0f}, .max = {3.0f, 3.0f}, .cut_collider = true}};
    e.set<ecs::Terrain>(t);
    REQUIRE(w.sync_from_ecs(world).has_value());
    CHECK(ground(8.0f, 9.0f));
    CHECK(ground(0.2f, 0.2f));
}

TEST_CASE("Terrain collider cuts follow the renderer's hole cap and skip narrow holes", "[physics][terrain][holes]") {
    const auto src = make_source(64, 64, 0.5f, [](f32, f32) { return 1.0f; });
    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    w.set_heightfield_provider([&](const ecs::Terrain&) -> std::shared_ptr<const HeightfieldSource> { return src; });
    ecs::World world;
    const flecs::entity e = add_terrain(world, "island", Vec3(0.0f), 64, 64);
    const auto ground = [&](f32 x, f32 z) { return w.raycast(Vec3(x, 50.0f, z), Vec3(0, -1, 0), 100.0f).has_value(); };
    ecs::Terrain t = e.get<ecs::Terrain>();
    // Eight render-only holes fill the cap: a ninth (cut) hole is not drawn, so it must not cut either.
    for (u32 i = 0; i < ecs::kMaxTerrainHoles; ++i) {
        const f32 x = 20.0f + static_cast<f32>(i);
        t.holes.push_back({.min = {x, 20.0f}, .max = {x + 0.5f, 20.5f}});
    }
    t.holes.push_back({.min = {5.2f, 6.0f}, .max = {10.2f, 12.0f}, .cut_collider = true});
    e.set<ecs::Terrain>(t);
    REQUIRE(w.sync_from_ecs(world).has_value());
    CHECK(ground(8.0f, 9.0f));

    // An invalid hole does not take a slot: the cut hole becomes the eighth valid one.
    t.holes[0].max = {0.0f, 0.0f};
    e.set<ecs::Terrain>(t);
    REQUIRE(w.sync_from_ecs(world).has_value());
    CHECK_FALSE(ground(8.0f, 9.0f));

    // Narrower than two cells (0.5 m) along x: nothing is cut (and a warning is logged).
    t.holes = {{.min = {5.2f, 6.0f}, .max = {6.4f, 12.0f}, .cut_collider = true}};
    e.set<ecs::Terrain>(t);
    REQUIRE(w.sync_from_ecs(world).has_value());
    CHECK(ground(5.8f, 9.0f));
}

TEST_CASE("A heightfield cooked ahead of time is used until the collider holes change", "[physics][terrain][cooked]") {
    const auto src = make_source(64, 64, 0.5f, [](f32 x, f32 z) { return std::sin(x * 0.4f) + 0.1f * z; });
    ecs::World world;
    const flecs::entity e = add_terrain(world, "island", Vec3(0.0f), 64, 64);
    ecs::Terrain t = e.get<ecs::Terrain>();
    auto cooked = std::make_shared<HeightfieldSource>(*src);
    REQUIRE(cook_heightfield(*cooked, t).has_value()); // no PhysicsWorld exists yet, like on a loading worker
    // Raised raw samples tell the two paths apart: only a rebuild reads them.
    for (f32& h : cooked->heights) h += 100.0f;
    PhysicsWorld ref, w;
    REQUIRE(ref.initialize().has_value());
    REQUIRE(w.initialize().has_value());
    ref.set_heightfield_provider([&](const ecs::Terrain&) -> std::shared_ptr<const HeightfieldSource> { return src; });
    w.set_heightfield_provider([&](const ecs::Terrain&) -> std::shared_ptr<const HeightfieldSource> { return cooked; });
    REQUIRE(ref.sync_from_ecs(world).has_value());
    REQUIRE(w.sync_from_ecs(world).has_value());
    const auto height = [](PhysicsWorld& p, f32 x, f32 z) {
        const auto hit = p.raycast(Vec3(x, 300.0f, z), Vec3(0, -1, 0), 600.0f);
        return hit ? hit->point.y : -1000.0f;
    };
    for (u32 k = 0; k < 100; ++k) {
        const f32 x = std::fmod(static_cast<f32>(k) * 7.37f, 31.0f) + 0.2f;
        const f32 z = std::fmod(static_cast<f32>(k) * 3.91f, 31.0f) + 0.2f;
        CHECK(height(w, x, z) == height(ref, x, z));
    }

    t.holes = {{.min = {5.2f, 6.0f}, .max = {10.2f, 12.0f}, .cut_collider = true}};
    e.set<ecs::Terrain>(t);
    REQUIRE(w.sync_from_ecs(world).has_value());
    CHECK(height(w, 8.0f, 9.0f) == -1000.0f); // cut
    CHECK(height(w, 20.0f, 20.0f) > 90.0f);   // rebuilt from the raw samples
}

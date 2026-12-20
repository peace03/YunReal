// Item 196 (Phase C3): tiled NavMesh with a door obstacle (tile rebuild vs full rebuild vs polygon
// flags) and crowd avoidance (RVO2 ORCA vs DetourCrowd vs none). C3METRIC lines feed the LOG.
#include "yunreal/navigation/crowd.hpp"
#include "yunreal/navigation/navmesh.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace yr;
using namespace yr::nav;

namespace {

// Two rooms (z -5..5 and 5..15) split by a wall at z = 5 with a 1.4 m doorway at |x| < 0.7.
std::vector<NavBox> two_rooms() {
    return {
        {.center = {0.0f, -0.1f, 5.0f}, .half_extents = {5.0f, 0.1f, 10.0f}},
        {.center = {-2.85f, 1.5f, 5.0f}, .half_extents = {2.15f, 1.5f, 0.15f}},
        {.center = {2.85f, 1.5f, 5.0f}, .half_extents = {2.15f, 1.5f, 0.15f}},
    };
}

NavBox door(bool open) {
    return {.center = {open ? 1.45f : 0.0f, 1.0f, 5.0f}, .half_extents = {0.72f, 1.0f, 0.05f}};
}

f64 ms_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

} // namespace

TEST_CASE("NavMesh door obstacle: closed blocks, open connects, in every rebuild mode", "[ai_nav][c3][navmesh]") {
    const auto boxes = two_rooms();
    const Vec3 a(0.0f, 0.0f, 0.0f), b(0.0f, 0.0f, 10.0f);
    f32 ref_len = 0.0f;
    for (const RebuildMode mode : {RebuildMode::full, RebuildMode::tiles, RebuildMode::flags}) {
        NavMesh nav;
        nav.set_rebuild_mode(mode);
        nav.set_obstacle(7, door(false));
        REQUIRE(nav.build({}, boxes).has_value());
        const NavPath closed = nav.find_path(a, b);
        CHECK_FALSE(closed.complete);

        nav.set_obstacle(7, door(true));
        const auto t0 = std::chrono::steady_clock::now();
        const u32 rebuilt = nav.update(64);
        const f64 open_ms = ms_since(t0);
        const NavPath open = nav.find_path(a, b);
        CHECK(open.complete);
        CHECK(open.length_m > 9.9f);
        CHECK(open.length_m < 10.6f);
        if (mode == RebuildMode::full) ref_len = open.length_m;

        nav.set_obstacle(7, door(false));
        const auto t1 = std::chrono::steady_clock::now();
        (void)nav.update(64);
        const f64 close_ms = ms_since(t1);
        CHECK_FALSE(nav.find_path(a, b).complete);
        const char* name = mode == RebuildMode::full ? "full" : mode == RebuildMode::tiles ? "tiles" : "flags";
        std::printf("C3METRIC navmesh_door mode=%s tiles=%ux%u polys=%u build_ms=%.3f open_update_ms=%.3f "
                    "close_update_ms=%.3f rebuilt=%u max_tile_ms=%.3f open_len=%.3f ref_len=%.3f disabled=%u\n",
                    name, nav.stats().tiles_x, nav.stats().tiles_z, nav.stats().polys, nav.stats().build_ms, open_ms,
                    close_ms, rebuilt, nav.stats().max_tile_ms, open.length_m, ref_len, nav.stats().disabled_polys);
        if (mode == RebuildMode::tiles) {
            CHECK(rebuilt < nav.stats().tiles_x * nav.stats().tiles_z); // only the touched tiles
            CHECK(std::abs(open.length_m - ref_len) < 0.05f);           // same result as a full rebuild
        }
    }
}

TEST_CASE("NavMesh tile size vs door update cost", "[ai_nav][c3][navmesh]") {
    for (const f32 tile : {2.0f, 4.0f, 8.0f}) {
        NavMesh nav;
        nav.set_obstacle(7, door(false));
        REQUIRE(nav.build({.tile_size_m = tile}, two_rooms()).has_value());
        f64 worst = 0.0, total = 0.0;
        u32 tiles = 0;
        for (int k = 0; k < 6; ++k) {
            nav.set_obstacle(7, door(k % 2 == 0));
            const auto t0 = std::chrono::steady_clock::now();
            tiles = nav.update(64);
            const f64 ms = ms_since(t0);
            worst = (std::max)(worst, ms);
            total += ms;
        }
        CHECK(nav.find_path(Vec3(0.0f), Vec3(0.0f, 0.0f, 10.0f)).complete == false);
        std::printf("C3METRIC navmesh_tile_size tile_m=%.0f tiles=%ux%u build_ms=%.3f door_update_tiles=%u "
                    "door_update_ms_mean=%.3f max=%.3f max_tile_ms=%.3f\n",
                    tile, nav.stats().tiles_x, nav.stats().tiles_z, nav.stats().build_ms, tiles, total / 6.0, worst,
                    nav.stats().max_tile_ms);
    }
}

TEST_CASE("NavMesh queries stay on the surface and are deterministic", "[ai_nav][c3][navmesh]") {
    NavMesh nav;
    REQUIRE(nav.build({}, two_rooms()).has_value());
    // A move into the wall stops at the wall (minus the agent radius).
    const Vec3 stop = nav.move_along_surface(Vec3(-3.0f, 0.0f, 3.0f), Vec3(-3.0f, 0.0f, 8.0f));
    CHECK(stop.z < 5.0f - 0.15f - 0.3f);
    CHECK_FALSE(nav.walkable_line(Vec3(-3.0f, 0.0f, 3.0f), Vec3(-3.0f, 0.0f, 8.0f)));
    CHECK(nav.walkable_line(Vec3(-3.0f, 0.0f, 0.0f), Vec3(3.0f, 0.0f, 0.0f)));
    u64 r1 = 42, r2 = 42;
    for (int i = 0; i < 16; ++i) {
        const auto p = nav.random_point_around(Vec3(0.0f), 3.0f, r1);
        const auto q = nav.random_point_around(Vec3(0.0f), 3.0f, r2);
        REQUIRE(p.has_value());
        REQUIRE(q.has_value());
        CHECK(*p == *q);
    }
}

namespace {

struct CrowdResult {
    u32 overlap_steps = 0;    ///< agent-pair-steps closer than the sum of radii - 2 cm
    f32 min_separation = 1e9f;
    f32 arrival_s = -1.0f;    ///< all agents within 1 m of their goal
    f64 step_ms_mean = 0.0;
    f64 step_ms_max = 0.0;
    u32 arrived = 0;
};

CrowdResult run_crowd(AvoidanceMode mode, u32 n) {
    NavMesh nav;
    const std::vector<NavBox> floor{{.center = {0.0f, -0.1f, 0.0f}, .half_extents = {12.0f, 0.1f, 12.0f}}};
    REQUIRE(nav.build({}, floor).has_value());
    Crowd crowd;
    crowd.init(&nav, {.mode = mode});
    std::vector<Vec3> goals;
    const f32 ring = 9.0f;
    for (u32 i = 0; i < n; ++i) {
        const f32 a = 6.2831853f * static_cast<f32>(i) / static_cast<f32>(n);
        const Vec3 p(std::cos(a) * ring, 0.0f, std::sin(a) * ring);
        (void)crowd.add_agent(p, {.radius_m = 0.3f, .max_speed_mps = 1.5f});
        goals.push_back(-p);
    }
    for (u32 i = 0; i < n; ++i) crowd.set_target(i, goals[i], 1.5f);
    CrowdResult r;
    const f32 dt = 1.0f / 60.0f;
    const u32 steps = 60 * 40;
    for (u32 s = 0; s < steps; ++s) {
        const auto t0 = std::chrono::steady_clock::now();
        crowd.step(dt);
        const f64 ms = ms_since(t0);
        r.step_ms_mean += ms / steps;
        r.step_ms_max = (std::max)(r.step_ms_max, ms);
        for (u32 i = 0; i < n; ++i) {
            for (u32 j = i + 1; j < n; ++j) {
                const Vec3 d = crowd.position(i) - crowd.position(j);
                const f32 sep = std::sqrt(d.x * d.x + d.z * d.z);
                r.min_separation = (std::min)(r.min_separation, sep);
                if (sep < 0.6f - 0.02f) ++r.overlap_steps;
            }
        }
        u32 done = 0;
        for (u32 i = 0; i < n; ++i) {
            const Vec3 d = crowd.position(i) - goals[i];
            done += std::sqrt(d.x * d.x + d.z * d.z) < 1.0f ? 1u : 0u;
        }
        r.arrived = done;
        if (done == n && r.arrival_s < 0.0f) r.arrival_s = static_cast<f32>(s + 1) * dt;
    }
    return r;
}

} // namespace

TEST_CASE("Crowd avoidance: RVO2 ORCA vs DetourCrowd vs none on a 48-agent ring swap", "[ai_nav][c3][crowd]") {
    const u32 n = 48;
    const CrowdResult rvo = run_crowd(AvoidanceMode::rvo2, n);
    const CrowdResult dtc = run_crowd(AvoidanceMode::detour_crowd, n);
    const CrowdResult none = run_crowd(AvoidanceMode::none, n);
    for (const auto& [name, r] : {std::pair{"rvo2", rvo}, std::pair{"detour_crowd", dtc}, std::pair{"none", none}}) {
        std::printf("C3METRIC crowd mode=%s agents=%u overlap_pair_steps=%u min_sep=%.3f arrival_s=%.2f arrived=%u "
                    "step_ms_mean=%.4f step_ms_max=%.4f\n",
                    name, n, r.overlap_steps, r.min_separation, r.arrival_s, r.arrived, r.step_ms_mean, r.step_ms_max);
    }
    CHECK(none.overlap_steps > 0);                  // the ring swap really collides without avoidance
    CHECK(rvo.overlap_steps < none.overlap_steps / 20); // ORCA removes nearly all of it
    CHECK(rvo.arrived >= n - 2);
}

// Item 196 (Phase C3): director + stalker over the ECS (headless, no physics): the door wakes the
// director, the stalker hears the door and investigates, the door's tiles rebuild when it opens,
// sight starts a chase, and the director's relax phase pulls the stalker back. Same seed = same
// trajectory hash; another seed changes it.
#include "yunreal/ai/ai_world.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdio>
#include <cstring>
#include <string>

using namespace yr;
using namespace yr::ecs;

namespace {

void box(World& w, const char* name, std::array<f32, 3> c, std::array<f32, 3> h, const char* motion = "static") {
    auto e = w.create_entity(name);
    e.set<Transform>({.position = c});
    e.set<RigidBody>({.motion_type = motion});
    e.set<Collider>({.shape = "box", .half_extents = h});
}

void make_level(World& w, u32 seed) {
    box(w, "Floor", {0.0f, -0.1f, 5.0f}, {5.0f, 0.1f, 10.0f});
    box(w, "Ceiling", {0.0f, 3.1f, 5.0f}, {5.0f, 0.1f, 10.0f});
    box(w, "WallL", {-2.85f, 1.5f, 5.0f}, {2.15f, 1.5f, 0.15f});
    box(w, "WallR", {2.85f, 1.5f, 5.0f}, {2.15f, 1.5f, 0.15f});
    box(w, "Lintel", {0.0f, 2.5f, 5.0f}, {0.7f, 0.5f, 0.15f});
    box(w, "Leaf", {0.0f, 1.0f, 5.0f}, {0.72f, 1.0f, 0.05f}, "dynamic");
    auto door = w.create_entity("Door");
    door.set<Transform>({.position = {0.0f, 1.0f, 5.0f}});
    door.set<PressureDoor>({.leaf_a = "Leaf"});
    auto nav = w.create_entity("Nav");
    nav.set<AiNavigation>({});
    auto dir = w.create_entity("Director");
    dir.set<AiDirector>({.seed = seed, .player = "Player", .wake_door = "Door", .peak_hold_s = 4.0f, .relax_s = 8.0f});
    for (int i = 0; i < 3; ++i) {
        auto wp = w.create_entity(("WP" + std::to_string(i)).c_str());
        wp.set<Transform>({.position = {-3.0f + 3.0f * static_cast<f32>(i), 0.0f, 12.0f - 2.0f * static_cast<f32>(i % 2)}});
    }
    auto s = w.create_entity("Stalker");
    s.set<Transform>({.position = {0.0f, 0.0f, 13.0f}});
    s.set<AiStalker>({.seed = seed, .patrol = {"WP0", "WP1", "WP2"}});
    auto p = w.create_entity("Player");
    p.set<Transform>({.position = {0.0f, 1.6f, 0.0f}});
}

void set_pos(World& w, const char* name, std::array<f32, 3> p) {
    auto e = w.raw().lookup(name);
    Transform t = e.get<Transform>();
    t.position = p;
    e.set<Transform>(t);
}

void set_door(World& w, const char* state, bool leaf_open) {
    auto d = w.raw().lookup("Door");
    PressureDoor pd = d.get<PressureDoor>();
    pd.state = state;
    d.set<PressureDoor>(pd);
    set_pos(w, "Leaf", {leaf_open ? 1.45f : 0.0f, 1.0f, 5.0f});
}

struct Outcome {
    u64 hash = 0xCBF29CE484222325ull;
    bool dormant_before_wake = true;
    bool investigated_door = false;
    bool chased = false;
    bool relaxed = false;
    f32 relax_min_dist = 1e9f;
    u64 rebuilt_tiles = 0;
    f64 step_p99 = 0.0, step_max = 0.0;
};

Outcome run(u32 seed) {
    World w;
    make_level(w, seed);
    ai::AiWorld ai;
    Outcome o;
    const f32 dt = 1.0f / 60.0f;
    auto stalker = w.raw().lookup("Stalker");
    auto mix = [&](f32 v) {
        u32 b = 0;
        std::memcpy(&b, &v, 4);
        o.hash = (o.hash ^ b) * 0x100000001B3ull;
    };
    for (u32 i = 0; i < 60 * 70; ++i) {
        const f32 t = static_cast<f32>(i) * dt;
        if (i == 120) set_door(w, "equalizing", false); // hiss: wakes the director, heard through the door
        if (i == 400) set_door(w, "opening", true);
        if (i == 460) set_door(w, "open", true);
        // Player walks from room A through the doorway into room B after the door opens, then back.
        if (t > 12.0f && t < 20.0f) set_pos(w, "Player", {0.0f, 1.6f, (t - 12.0f) * 1.2f});
        if (t >= 20.0f && t < 24.0f) set_pos(w, "Player", {0.0f, 1.6f, 9.6f - (t - 20.0f) * 2.0f});
        REQUIRE(ai.step(w, dt).has_value());
        const AiStalker& s = stalker.get<AiStalker>();
        const Transform& tr = stalker.get<Transform>();
        if (i < 120 && s.state != "dormant") o.dormant_before_wake = false;
        if (i > 120 && i < 400 && s.state == "investigate") o.investigated_door = true;
        if (s.state == "chase") o.chased = true;
        const AiDirector& d = w.raw().lookup("Director").get<AiDirector>();
        if (d.phase == "relax" && d.phase_time_s > 4.0f) {
            o.relaxed = true;
            const Transform& pt = w.raw().lookup("Player").get<Transform>();
            o.relax_min_dist = (std::min)(o.relax_min_dist, std::hypot(tr.position[0] - pt.position[0], tr.position[2] - pt.position[2]));
        }
        mix(tr.position[0]);
        mix(tr.position[2]);
    }
    o.rebuilt_tiles = ai.stats().nav_rebuilt_tiles;
    const auto c = ai.cost_summary();
    o.step_p99 = c.p99_ms;
    o.step_max = c.max_ms;
    std::printf("C3METRIC ai_world seed=%u hash=%016llx heard=%llu rebuilt_tiles=%llu step_p50=%.4f p99=%.4f max=%.4f "
                "nav_update_max=%.4f nav_build_ms=%.3f relax_min_dist=%.2f\n",
                seed, static_cast<unsigned long long>(o.hash), static_cast<unsigned long long>(ai.stats().heard_total),
                static_cast<unsigned long long>(o.rebuilt_tiles), c.p50_ms, c.p99_ms, c.max_ms, c.nav_update_max_ms,
                ai.stats().nav_build_ms, o.relax_min_dist);
    return o;
}

} // namespace

TEST_CASE("AI world: dormant -> door heard -> tiles rebuilt -> chase -> relax, deterministic", "[ai_nav][c3][ai_world]") {
    const Outcome a = run(7);
    const Outcome b = run(7);
    const Outcome c = run(8);
    CHECK(a.hash == b.hash);
    CHECK(a.hash != c.hash);
    CHECK(a.dormant_before_wake);
    CHECK(a.investigated_door);
    CHECK(a.rebuilt_tiles > 0);
    CHECK(a.chased);
    CHECK(a.relaxed);
}

TEST_CASE("AI world: scenes without AI components do not use it", "[ai_nav][c3][ai_world]") {
    World w;
    box(w, "Floor", {0.0f, -0.1f, 0.0f}, {5.0f, 0.1f, 5.0f});
    CHECK_FALSE(ai::AiWorld::scene_uses(w));
    auto s = w.create_entity("S");
    s.set<AiStalker>({});
    CHECK(ai::AiWorld::scene_uses(w));
}

TEST_CASE("AI world: entities recreated under the same names (scene rebuild) keep one agent and obstacle", "[ai_nav][c3][ai_world]") {
    // scene.patch / load_delta rebuild the world: every entity comes back with a new id.
    World w;
    make_level(w, 7);
    ai::AiWorld ai;
    const f32 dt = 1.0f / 60.0f;
    for (int i = 0; i < 30; ++i) REQUIRE(ai.step(w, dt).has_value());
    REQUIRE(ai.stats().obstacles == 1);
    for (const char* name : {"Leaf", "Stalker"}) {
        auto old = w.raw().lookup(name);
        const Transform t = old.get<Transform>();
        const bool stalker = old.has<AiStalker>();
        const AiStalker s = stalker ? old.get<AiStalker>() : AiStalker{};
        old.destruct();
        auto e = w.create_entity(name);
        if (stalker) {
            e.set<Transform>(t);
            e.set<AiStalker>(s);
        } else {
            e.set<Transform>(t);
            e.set<RigidBody>({.motion_type = "dynamic"});
            e.set<Collider>({.shape = "box", .half_extents = {0.72f, 1.0f, 0.05f}});
        }
    }
    for (int i = 0; i < 30; ++i) REQUIRE(ai.step(w, dt).has_value());
    CHECK(ai.stats().obstacles == 1);
    CHECK(ai.stalker_positions().size() == 1);
    // A deleted leaf leaves the NavMesh: the doorway opens once its tiles rebuild.
    w.raw().lookup("Leaf").destruct();
    for (int i = 0; i < 30; ++i) REQUIRE(ai.step(w, dt).has_value());
    CHECK(ai.stats().obstacles == 0);
    CHECK(ai.path(Vec3(0.0f, 0.0f, 2.0f), Vec3(0.0f, 0.0f, 9.0f)).complete);
}

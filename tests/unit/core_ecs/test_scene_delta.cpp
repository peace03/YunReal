// Item 195 (Phase C2): ECS delta saves (per-entity RFC 7386 merge patches) and the new machine /
// screen components round-tripping through the scene codec.
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/ecs/scene_delta.hpp"
#include "yunreal/ecs/world.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstdio>
#include <string>

using namespace yr;
using namespace yr::ecs;

namespace {

std::string make_scene(int crates) {
    World w;
    auto floor = w.create_entity("Floor");
    floor.set<Transform>({.position = {0.0f, -0.5f, 0.0f}});
    floor.set<RigidBody>({.motion_type = "static"});
    floor.set<Collider>({.shape = "box", .half_extents = {20.0f, 0.5f, 20.0f}, .enhanced_edges = true});
    for (int i = 0; i < crates; ++i) {
        auto c = w.create_entity("Crate" + std::to_string(i));
        c.set<Transform>({.position = {static_cast<f32>(i), 0.5f, 0.0f}});
        c.set<RigidBody>({.mass = 12.0f});
        c.set<Collider>({.group = "interactable"});
        c.set<MeshRenderer>({.mesh = "procedural://cube"});
    }
    auto door = w.create_entity("Door");
    door.set<PressureDoor>({.leaf_a = "LeafA", .bolts = {"Bolt0", "Bolt1"}});
    auto term = w.create_entity("Terminal");
    term.set<DiegeticScreen>({.lines = {"#UPSILON", "door {Door.state}"}});
    auto cable = w.create_entity("Cable");
    cable.set<Cable>({.start = "Floor", .end = "Door", .length_m = 3.0f});
    auto piston = w.create_entity("Piston");
    piston.set<HydraulicPiston>({.target = "Door", .rod = "Rod"});
    auto s = save_scene_json(w);
    REQUIRE(s.has_value());
    // Canonical form (what the runtime baseline is): entities created in code gain `name` on load.
    World canon;
    REQUIRE(load_scene_json(canon, *s).has_value());
    auto c = save_scene_json(canon);
    REQUIRE(c.has_value());
    return *c;
}

} // namespace

TEST_CASE("New Phase C2 components round-trip through the scene codec", "[ecs][c2][codec]") {
    const std::string a = make_scene(3);
    World w;
    REQUIRE(load_scene_json(w, a).has_value());
    auto b = save_scene_json(w);
    REQUIRE(b.has_value());
    CHECK(a == *b);
    const auto door = w.raw().lookup("Door");
    REQUIRE(door.has<PressureDoor>());
    CHECK(door.get<PressureDoor>().bolts.size() == 2);
    CHECK(w.raw().lookup("Floor").get<Collider>().enhanced_edges);
    CHECK(w.raw().lookup("Crate1").get<Collider>().group == "interactable");
}

TEST_CASE("Scene delta stores only changes and reproduces the snapshot", "[ecs][c2][delta]") {
    const std::string baseline = make_scene(200);
    World w;
    REQUIRE(load_scene_json(w, baseline).has_value());
    // Play: move 5 crates, open the door, delete one crate, spawn one prop.
    for (int i = 0; i < 5; ++i) {
        auto c = w.raw().lookup(("Crate" + std::to_string(i * 7)).c_str());
        auto t = c.get<Transform>();
        t.position[1] = 2.0f + static_cast<f32>(i);
        c.set<Transform>(t);
    }
    auto door = w.raw().lookup("Door");
    auto pd = door.get<PressureDoor>();
    pd.state = "open";
    pd.open_fraction = 1.0f;
    door.set<PressureDoor>(pd);
    w.raw().lookup("Crate199").destruct();
    auto extra = w.create_entity("Dropped");
    extra.set<Transform>({.position = {1.0f, 0.2f, 1.0f}});
    auto current = save_scene_json(w);
    REQUIRE(current.has_value());

    SceneDeltaStats st{};
    const auto t0 = std::chrono::steady_clock::now();
    auto delta = make_scene_delta(baseline, *current, "test.yun.scene.json", &st);
    const f64 make_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    REQUIRE(delta.has_value());
    CHECK(st.changed == 6);
    CHECK(st.added == 1);
    CHECK(st.removed == 1);
    CHECK(st.delta_bytes * 20 < st.current_bytes);

    SceneDeltaStats ast{};
    const auto t1 = std::chrono::steady_clock::now();
    auto merged = apply_scene_delta(baseline, *delta, &ast);
    const f64 apply_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t1).count();
    REQUIRE(merged.has_value());
    World r;
    REQUIRE(load_scene_json(r, *merged).has_value());
    auto resaved = save_scene_json(r);
    REQUIRE(resaved.has_value());
    World reference; // the snapshot as it loads (entities created in play gain `name` on load)
    REQUIRE(load_scene_json(reference, *current).has_value());
    auto expected = save_scene_json(reference);
    REQUIRE(expected.has_value());
    CHECK(*resaved == *expected);
    std::printf("C2METRIC delta entities=201 full_bytes=%zu delta_bytes=%zu make_ms=%.3f apply_ms=%.3f\n",
                st.current_bytes, st.delta_bytes, make_ms, apply_ms);

    // Unchanged world -> empty delta; malformed deltas are rejected.
    SceneDeltaStats none{};
    REQUIRE(make_scene_delta(baseline, baseline, {}, &none).has_value());
    CHECK(none.changed + none.added + none.removed == 0);
    CHECK_FALSE(apply_scene_delta(baseline, R"({"format":"nope"})").has_value());
    CHECK_FALSE(apply_scene_delta(baseline, R"({"format":"yun.scene.delta","entities":{"Ghost":{"name":"x"}}})").has_value());
}

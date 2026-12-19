// ECR-U04 CharacterVirtual acceptance tests: slopes, stairs, thin walls, coyote time / jump
// buffer, moving platforms, teleport, destruction and determinism.
#include "yunreal/physics/physics_world.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <numbers>

using namespace yr;
using namespace yr::physics;
using Catch::Approx;

namespace {

constexpr f32 kDt = 1.0f / 60.0f;

BodyHandle add_box(PhysicsWorld& w, Vec3 center, Vec3 half, Quat rot = Quat(1, 0, 0, 0),
                   const char* motion = "static") {
    BodyDesc d;
    d.body.motion_type = motion;
    d.collider.shape = "box";
    d.collider.half_extents = {half.x, half.y, half.z};
    d.position = center;
    d.rotation = rot;
    auto h = w.create_body(d);
    REQUIRE(h.has_value());
    return *h;
}

void add_floor(PhysicsWorld& w, f32 top = 0.0f) {
    add_box(w, Vec3(0.0f, top - 0.5f, 0.0f), Vec3(50.0f, 0.5f, 50.0f));
}

/// Ramp rising towards +x whose top surface passes through the origin.
void add_slope(PhysicsWorld& w, f32 deg) {
    const Quat rot = glm::angleAxis(glm::radians(deg), Vec3(0, 0, 1));
    add_box(w, rot * Vec3(0.0f, -0.5f, 0.0f), Vec3(20.0f, 0.5f, 5.0f), rot);
}

CharacterHandle add_character(PhysicsWorld& w, Vec3 feet, CharacterDesc d = {}) {
    d.position = feet;
    auto h = w.create_character(d);
    REQUIRE(h.has_value());
    return *h;
}

void run(PhysicsWorld& w, CharacterHandle c, Vec3 vel, int frames, f32 jump = 0.0f) {
    for (int i = 0; i < frames; ++i) {
        REQUIRE(w.move_character(c, vel, kDt, i == 0 ? jump : 0.0f).has_value());
    }
}

Vec3 pos(const PhysicsWorld& w, CharacterHandle c) { return *w.character_position(c); }
CharacterStatus status(const PhysicsWorld& w, CharacterHandle c) { return *w.character_status(c); }

} // namespace

TEST_CASE("Character stands still on a 34 degree slope", "[physics][character][slope]") {
    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    add_slope(w, 34.0f);
    const CharacterHandle c = add_character(w, Vec3(0.0f, 0.05f, 0.0f));
    run(w, c, Vec3(0.0f), 30); // settle
    CHECK(status(w, c).grounded);
    const Vec3 start = pos(w, c);
    run(w, c, Vec3(0.0f), 120); // 2 s without input
    INFO("drift " << glm::length(pos(w, c) - start));
    CHECK(glm::length(pos(w, c) - start) < 0.02f);
}

TEST_CASE("Character slides down and cannot climb slopes steeper than 35 degrees",
          "[physics][character][slope]") {
    for (const f32 deg : {36.0f, 45.0f}) {
        INFO("slope " << deg);
        {
            PhysicsWorld w;
            REQUIRE(w.initialize().has_value());
            add_slope(w, deg);
            const CharacterHandle c = add_character(w, Vec3(0.0f, 0.05f, 0.0f));
            run(w, c, Vec3(0.0f), 10);
            const f32 y0 = pos(w, c).y;
            run(w, c, Vec3(0.0f), 120);
            CHECK(pos(w, c).y < y0 - 0.1f); // slid down without input
            CHECK(status(w, c).on_steep_slope);
        }
        {
            PhysicsWorld w;
            REQUIRE(w.initialize().has_value());
            add_slope(w, deg);
            const CharacterHandle c = add_character(w, Vec3(0.0f, 0.05f, 0.0f));
            run(w, c, Vec3(0.0f), 10);
            const f32 y0 = pos(w, c).y;
            run(w, c, Vec3(3.0f, 0.0f, 0.0f), 120); // pushing uphill
            CHECK(pos(w, c).y <= y0 + 0.02f);
        }
    }
}

TEST_CASE("Character walks up 20 cm steps but is blocked by 30 cm", "[physics][character][stairs]") {
    for (const f32 h : {0.2f, 0.3f}) {
        INFO("step " << h);
        PhysicsWorld w;
        REQUIRE(w.initialize().has_value());
        add_floor(w);
        add_box(w, Vec3(3.0f, 0.5f * h, 0.0f), Vec3(2.0f, 0.5f * h, 5.0f)); // x in [1, 5]
        const CharacterHandle c = add_character(w, Vec3(0.0f, 0.0f, 0.0f));
        run(w, c, Vec3(0.0f), 10);
        run(w, c, Vec3(2.0f, 0.0f, 0.0f), 120);
        const Vec3 p = pos(w, c);
        if (h < 0.25f) {
            CHECK(p.x > 2.0f);
            CHECK(p.y == Approx(0.2f).margin(0.03f));
        } else {
            CHECK(p.x < 1.0f);
            CHECK(p.y == Approx(0.0f).margin(0.03f));
        }
    }
}

TEST_CASE("Character stays grounded walking down 20 cm steps", "[physics][character][stairs]") {
    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    add_floor(w);
    // Tops at 0.6 / 0.4 / 0.2 descending towards +x, then the floor (0).
    add_box(w, Vec3(-2.0f, 0.3f, 0.0f), Vec3(2.0f, 0.3f, 5.0f));  // x in [-4, 0]
    add_box(w, Vec3(0.2f, 0.2f, 0.0f), Vec3(0.2f, 0.2f, 5.0f));   // x in [0, 0.4]
    add_box(w, Vec3(0.6f, 0.1f, 0.0f), Vec3(0.2f, 0.1f, 5.0f));   // x in [0.4, 0.8]
    const CharacterHandle c = add_character(w, Vec3(-1.0f, 0.6f, 0.0f));
    run(w, c, Vec3(0.0f), 10);
    int airborne = 0;
    for (int i = 0; i < 120; ++i) {
        REQUIRE(w.move_character(c, Vec3(1.5f, 0.0f, 0.0f), kDt).has_value());
        airborne += status(w, c).grounded ? 0 : 1;
    }
    INFO("airborne frames " << airborne);
    // Jolt 5.6 rolls the capsule over each rounded step edge: 2 steep-contact frames per step
    // (3 steps), well inside coyote_time (0.1 s = 6 frames), so jumping stays available.
    CHECK(airborne <= 6);
    CHECK(pos(w, c).x > 1.5f);
    CHECK(pos(w, c).y == Approx(0.0f).margin(0.03f));
}

TEST_CASE("Character never tunnels through a 5 cm wall at high speed", "[physics][character][ccd]") {
    for (const f32 speed : {11.0f, 30.0f}) {
        for (const f32 dir : {1.0f, -1.0f}) {
            INFO("speed " << speed << " dir " << dir);
            PhysicsWorld w;
            REQUIRE(w.initialize().has_value());
            add_floor(w);
            add_box(w, Vec3(0.0f, 1.5f, 0.0f), Vec3(0.025f, 1.5f, 5.0f)); // wall at x = 0
            const CharacterHandle c = add_character(w, Vec3(-3.0f * dir, 0.0f, 0.0f));
            run(w, c, Vec3(0.0f), 5);
            run(w, c, Vec3(speed * dir, 0.0f, 0.0f), 60);
            CHECK(pos(w, c).x * dir < -0.025f);
        }
    }
}

TEST_CASE("Character coyote time, jump buffer and no double jump", "[physics][character][jump]") {
    const auto ledge_world = [](PhysicsWorld& w) {
        REQUIRE(w.initialize().has_value());
        add_box(w, Vec3(-5.0f, -0.5f, 0.0f), Vec3(5.0f, 0.5f, 5.0f)); // ground for x < 0 only
    };
    // Walk off the ledge, then press jump `delay_frames` after leaving the ground.
    const auto jump_after_leaving = [&](int delay_frames) {
        PhysicsWorld w;
        ledge_world(w);
        const CharacterHandle c = add_character(w, Vec3(-1.0f, 0.0f, 0.0f));
        run(w, c, Vec3(0.0f), 10);
        int guard = 0;
        while (status(w, c).grounded && guard++ < 200) {
            REQUIRE(w.move_character(c, Vec3(3.0f, 0.0f, 0.0f), kDt).has_value());
        }
        run(w, c, Vec3(3.0f, 0.0f, 0.0f), delay_frames);
        REQUIRE(w.move_character(c, Vec3(3.0f, 0.0f, 0.0f), kDt, 5.0f).has_value());
        return status(w, c).velocity.y;
    };
    CHECK(jump_after_leaving(3) > 3.0f);  // 0.05 s after leaving: still accepted
    CHECK(jump_after_leaving(12) < 0.0f); // 0.2 s: too late

    // Jump pressed shortly before landing fires on touchdown (buffer), not without a buffer.
    const auto buffered = [](f32 buffer) {
        PhysicsWorld w;
        REQUIRE(w.initialize().has_value());
        add_floor(w);
        CharacterDesc d;
        d.jump_buffer = buffer;
        const CharacterHandle c = add_character(w, Vec3(0.0f, 0.4f, 0.0f), d);
        int guard = 0;
        while (pos(w, c).y > 0.06f && guard++ < 200) {
            REQUIRE(w.move_character(c, Vec3(0.0f), kDt).has_value());
        }
        REQUIRE(w.move_character(c, Vec3(0.0f), kDt, 5.0f).has_value());
        f32 max_vy = status(w, c).velocity.y;
        for (int i = 0; i < 6; ++i) {
            REQUIRE(w.move_character(c, Vec3(0.0f), kDt).has_value());
            max_vy = std::max(max_vy, status(w, c).velocity.y);
        }
        return max_vy;
    };
    CHECK(buffered(0.1f) > 3.0f);
    CHECK(buffered(0.0f) < 1.0f);

    // A second jump in the air is ignored.
    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    add_floor(w);
    const CharacterHandle c = add_character(w, Vec3(0.0f));
    run(w, c, Vec3(0.0f), 10);
    REQUIRE(w.move_character(c, Vec3(0.0f), kDt, 5.0f).has_value());
    CHECK(status(w, c).velocity.y > 3.0f);
    run(w, c, Vec3(0.0f), 10);
    const f32 vy_before = status(w, c).velocity.y;
    REQUIRE(w.move_character(c, Vec3(0.0f), kDt, 5.0f).has_value());
    CHECK(status(w, c).velocity.y < vy_before);
}

TEST_CASE("Character rides a kinematic moving platform driven by the ECS", "[physics][character][ecs]") {
    ecs::World ecs_world;
    auto platform = ecs_world.create_entity("platform");
    platform.set<ecs::Transform>({.position = {0.0f, -0.1f, 0.0f}});
    platform.set<ecs::RigidBody>({.motion_type = "kinematic"});
    platform.set<ecs::Collider>({.shape = "box", .half_extents = {3.0f, 0.1f, 3.0f}});
    auto player = ecs_world.create_entity("player");
    player.set<ecs::Transform>({.position = {0.0f, 1.7f, 0.0f}});
    player.set<ecs::CharacterController>({.eye_height = 1.7f});

    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    const auto step = [&] {
        REQUIRE(w.sync_from_ecs(ecs_world).has_value());
        REQUIRE(w.step(kDt).has_value());
        REQUIRE(w.sync_to_ecs(ecs_world).has_value());
    };
    for (int i = 0; i < 20; ++i) step(); // settle
    REQUIRE(player.has<ecs::CharacterState>());
    CHECK(player.get<ecs::CharacterState>().grounded);
    const f32 x0 = player.get<ecs::Transform>().position[0];
    CHECK(player.get<ecs::Transform>().position[1] == Approx(1.7f).margin(0.03f)); // feet + eye

    for (int i = 1; i <= 120; ++i) { // platform moves at 1 m/s for 2 s
        platform.set<ecs::Transform>({.position = {static_cast<f32>(i) * kDt, -0.1f, 0.0f}});
        step();
    }
    const f32 moved = player.get<ecs::Transform>().position[0] - x0;
    INFO("carried " << moved);
    CHECK(moved == Approx(2.0f).margin(0.1f));
    CHECK(player.get<ecs::CharacterState>().grounded);
}

TEST_CASE("Character ECS input, teleport, disable and destruction", "[physics][character][ecs]") {
    ecs::World ecs_world;
    auto floor = ecs_world.create_entity("floor");
    floor.set<ecs::Transform>({.position = {0.0f, -0.5f, 0.0f}});
    floor.set<ecs::RigidBody>({.motion_type = "static"});
    floor.set<ecs::Collider>({.shape = "box", .half_extents = {50.0f, 0.5f, 50.0f}});
    auto player = ecs_world.create_entity("player");
    player.set<ecs::Transform>({.position = {0.0f, 0.0f, 0.0f}});
    player.set<ecs::CharacterController>({});

    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    const auto step = [&] {
        REQUIRE(w.sync_from_ecs(ecs_world).has_value());
        REQUIRE(w.step(kDt).has_value());
        REQUIRE(w.sync_to_ecs(ecs_world).has_value());
    };
    for (int i = 0; i < 10; ++i) step();

    // Input is consumed per step: one request moves for one step only.
    player.set<ecs::CharacterInput>({.velocity = {3.0f, 0.0f, 0.0f}});
    step();
    CHECK_FALSE(player.has<ecs::CharacterInput>());
    CHECK(player.get<ecs::CharacterState>().velocity[0] == Approx(3.0f).margin(0.01f));
    const f32 x1 = player.get<ecs::Transform>().position[0];
    step();
    CHECK(player.get<ecs::Transform>().position[0] == Approx(x1).margin(1e-4f));

    // Teleport: a Transform written by gameplay resets the character there with zero velocity.
    player.set<ecs::CharacterInput>({.velocity = {3.0f, 0.0f, 0.0f}});
    step();
    player.set<ecs::Transform>({.position = {10.0f, 0.0f, -4.0f}});
    step();
    CHECK(player.get<ecs::Transform>().position[0] == Approx(10.0f).margin(1e-4f));
    CHECK(player.get<ecs::Transform>().position[2] == Approx(-4.0f).margin(1e-4f));
    CHECK(player.get<ecs::CharacterState>().velocity[0] == 0.0f);

    // Disabled: the Transform is script-owned (physics leaves it alone).
    player.set<ecs::CharacterController>({.enabled = false});
    player.set<ecs::Transform>({.position = {0.0f, 5.0f, 0.0f}});
    for (int i = 0; i < 10; ++i) step();
    CHECK(player.get<ecs::Transform>().position[1] == 5.0f);
    CHECK_FALSE(player.get<ecs::CharacterState>().grounded);

    // Removing the controller destroys the character: the hash matches a floor-only world.
    const u64 with_char = w.state_hash();
    player.remove<ecs::CharacterController>();
    step();
    CHECK(w.state_hash() != with_char);
    PhysicsWorld floor_only;
    REQUIRE(floor_only.initialize().has_value());
    ecs::World floor_world;
    auto f2 = floor_world.create_entity("floor");
    f2.set<ecs::Transform>({.position = {0.0f, -0.5f, 0.0f}});
    f2.set<ecs::RigidBody>({.motion_type = "static"});
    f2.set<ecs::Collider>({.shape = "box", .half_extents = {50.0f, 0.5f, 50.0f}});
    REQUIRE(floor_only.sync_from_ecs(floor_world).has_value());
    CHECK(w.state_hash() == floor_only.state_hash());
}

TEST_CASE("Character handles are generational and destroy invalidates them", "[physics][character]") {
    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    const CharacterHandle a = add_character(w, Vec3(0.0f));
    w.destroy_character(a);
    CHECK_FALSE(w.character_position(a).has_value());
    CHECK_FALSE(w.move_character(a, Vec3(0.0f), kDt).has_value());
    const CharacterHandle b = add_character(w, Vec3(1.0f, 0.0f, 0.0f));
    CHECK(b.index == a.index);
    CHECK(b.generation != a.generation);
    CHECK_FALSE(w.character_position(a).has_value());
    CHECK(w.character_position(b).has_value());
    w.destroy_character(a); // stale handle: no effect on b
    CHECK(w.character_position(b).has_value());
}

TEST_CASE("Character simulation is deterministic and part of state_hash", "[physics][character][determinism]") {
    const auto simulate = [](PhysicsWorld& w, bool with_character) {
        REQUIRE(w.initialize().has_value());
        add_floor(w);
        add_slope(w, 20.0f);
        add_box(w, Vec3(-3.0f, 0.1f, 0.0f), Vec3(0.5f, 0.1f, 2.0f));
        if (with_character) {
            const CharacterHandle c = add_character(w, Vec3(-6.0f, 0.5f, 0.3f));
            for (int i = 0; i < 180; ++i) {
                const f32 t = static_cast<f32>(i) * kDt;
                REQUIRE(w.move_character(c, Vec3(2.5f, 0.0f, std::sin(t * 3.0f)), kDt,
                                         i % 50 == 0 ? 4.0f : 0.0f)
                            .has_value());
                REQUIRE(w.step(kDt).has_value());
            }
        }
        return w.state_hash();
    };
    PhysicsWorld a;
    PhysicsWorld b;
    PhysicsWorld none;
    const u64 ha = simulate(a, true);
    const u64 hb = simulate(b, true);
    CHECK(ha == hb);
    CHECK(ha != simulate(none, false));
}

TEST_CASE("Character spawned or teleported below the floor is lifted onto it", "[physics][character][spawn]") {
    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    add_floor(w, 2.0f);
    CharacterDesc d;
    // Feet buried 0.9 m (deeper than the capsule radius) below the floor top.
    const CharacterHandle c = add_character(w, Vec3(0.0f, 2.0f - 0.9f, 0.0f), d);
    run(w, c, Vec3(0.0f), 30);
    CHECK(status(w, c).grounded);
    CHECK(pos(w, c).y == Approx(2.0f).margin(0.05f));

    REQUIRE(w.set_character_position(c, Vec3(3.0f, 2.0f - 1.2f, 0.0f)).has_value());
    run(w, c, Vec3(0.0f), 30);
    CHECK(status(w, c).grounded);
    CHECK(pos(w, c).y == Approx(2.0f).margin(0.05f));

    // Feet below the whole capsule height stay where they are (nothing inside the capsule).
    REQUIRE(w.set_character_position(c, Vec3(6.0f, 2.0f - d.height - 0.5f, 0.0f)).has_value());
    REQUIRE(w.move_character(c, Vec3(0.0f), kDt).has_value());
    CHECK(pos(w, c).y < 2.0f - d.height);
}

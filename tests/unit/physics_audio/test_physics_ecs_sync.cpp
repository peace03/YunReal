// ECS <-> physics sync regressions: invalid CharacterControllers are skipped (reported once) and
// dynamic bodies under a parent write a parent-relative Transform back.
#include "yunreal/physics/physics_world.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <limits>

using namespace yr;
using namespace yr::physics;
using Catch::Approx;

namespace {

constexpr f32 kDt = 1.0f / 60.0f;

void ecs_step(PhysicsWorld& w, ecs::World& ecs_world, int frames) {
    for (int i = 0; i < frames; ++i) {
        (void)w.sync_from_ecs(ecs_world);
        REQUIRE(w.step(kDt).has_value());
        REQUIRE(w.sync_to_ecs(ecs_world).has_value());
    }
}

flecs::entity add_floor(ecs::World& ecs_world) {
    auto floor = ecs_world.create_entity("floor");
    floor.set<ecs::Transform>({.position = {0.0f, -0.5f, 0.0f}});
    floor.set<ecs::RigidBody>({.motion_type = "static"});
    floor.set<ecs::Collider>({.shape = "box", .half_extents = {20.0f, 0.5f, 20.0f}});
    return floor;
}

} // namespace

TEST_CASE("Invalid CharacterController values are skipped once and retried when fixed",
          "[physics][character][ecs][validation]") {
    const f32 nan = std::numeric_limits<f32>::quiet_NaN();
    for (const ecs::CharacterController bad : {ecs::CharacterController{.coyote_time = nan},
                                               ecs::CharacterController{.jump_buffer = nan},
                                               ecs::CharacterController{.radius = nan},
                                               ecs::CharacterController{.gravity_factor = nan},
                                               ecs::CharacterController{.max_slope_deg = 120.0f},
                                               ecs::CharacterController{.radius = 1.0f, .height = 1.5f},
                                               ecs::CharacterController{.step_height = -0.1f}}) {
        ecs::World ecs_world;
        add_floor(ecs_world);
        auto good = ecs_world.create_entity("good");
        good.set<ecs::Transform>({.position = {2.0f, 0.0f, 0.0f}});
        good.set<ecs::CharacterController>({});
        auto e = ecs_world.create_entity("bad");
        e.set<ecs::Transform>({});
        e.set<ecs::CharacterController>(bad);

        PhysicsWorld w;
        REQUIRE(w.initialize().has_value());
        CHECK_FALSE(w.sync_from_ecs(ecs_world).has_value()); // reported...
        CHECK(w.sync_from_ecs(ecs_world).has_value());       // ...once
        ecs_step(w, ecs_world, 3);
        CHECK_FALSE(e.has<ecs::CharacterState>()); // never created
        CHECK(good.has<ecs::CharacterState>());     // others keep simulating

        e.set<ecs::CharacterController>({});
        REQUIRE(w.sync_from_ecs(ecs_world).has_value());
        ecs_step(w, ecs_world, 1);
        CHECK(e.has<ecs::CharacterState>());
    }
}

TEST_CASE("Dynamic bodies under a parent write a parent-relative Transform", "[physics][ecs][hierarchy]") {
    ecs::World ecs_world;
    add_floor(ecs_world);
    auto parent = ecs_world.create_entity("parent");
    parent.set<ecs::Transform>({.position = {5.0f, 10.0f, 0.0f}, .rotation_euler_deg = {0.0f, 90.0f, 0.0f}});
    auto ball = ecs_world.create_entity("ball", parent);
    ball.set<ecs::Transform>({});
    ball.set<ecs::RigidBody>({.motion_type = "dynamic"});
    ball.set<ecs::Collider>({.shape = "sphere", .radius = 0.5f});

    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    ecs_step(w, ecs_world, 240);

    // The body spawned at the parent's world origin (5, 10, 0) and rests on the floor at y = 0.5.
    const auto hit = w.raycast(Vec3(5.0f, 5.0f, 0.0f), Vec3(0, -1, 0), 10.0f);
    REQUIRE(hit.has_value());
    CHECK(hit->user_data == ball.id());
    CHECK(hit->point.y == Approx(1.0f).margin(0.02f));
    // Local = parent^-1 * world: straight below the parent, not the world pose applied twice.
    const ecs::Transform& t = ball.get<ecs::Transform>();
    CHECK(t.position[0] == Approx(0.0f).margin(0.02f));
    CHECK(t.position[1] == Approx(-9.5f).margin(0.02f));
    CHECK(t.position[2] == Approx(0.0f).margin(0.02f));
}

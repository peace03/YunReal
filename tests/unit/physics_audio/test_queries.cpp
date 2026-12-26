// ECR-U05 scene query tests: raycast filtering and deterministic overlap_sphere results.
#include "yunreal/physics/physics_world.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace yr;
using namespace yr::physics;
using Catch::Approx;

namespace {

BodyHandle add(PhysicsWorld& w, Vec3 center, Vec3 half, u64 user, u32 layer = 1u, bool trigger = false,
               const char* shape = "box") {
    BodyDesc d;
    d.body.motion_type = "static";
    d.collider.shape = shape;
    d.collider.half_extents = {half.x, half.y, half.z};
    d.collider.radius = half.x;
    d.collider.layer = layer;
    d.collider.is_trigger = trigger;
    d.position = center;
    d.user_data = user;
    auto h = w.create_body(d);
    REQUIRE(h.has_value());
    return *h;
}

} // namespace

TEST_CASE("Raycast returns the closest hit with exact entity, normal and distance", "[physics][query]") {
    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    add(w, Vec3(0.0f, 0.0f, -5.0f), Vec3(1.0f), 10); // front face at z = -4
    add(w, Vec3(0.0f, 0.0f, -9.0f), Vec3(1.0f), 20); // behind it
    const auto hit = w.raycast(Vec3(0.2f, 0.1f, 0.0f), Vec3(0.0f, 0.0f, -2.0f), 100.0f);
    REQUIRE(hit.has_value());
    CHECK(hit->user_data == 10);
    CHECK(hit->distance == Approx(4.0f).margin(1e-3f));
    CHECK(hit->point.z == Approx(-4.0f).margin(1e-3f));
    CHECK(hit->normal.z == Approx(1.0f).margin(1e-3f));
    CHECK_FALSE(w.raycast(Vec3(5.0f, 0.0f, 0.0f), Vec3(0.0f, 0.0f, -1.0f), 100.0f).has_value()); // miss
    CHECK_FALSE(w.raycast(Vec3(0.0f), Vec3(0.0f, 0.0f, -1.0f), 3.9f).has_value());               // too short
    CHECK_FALSE(w.raycast(Vec3(0.0f), Vec3(0.0f), 10.0f).has_value());                           // no direction
}

TEST_CASE("Raycast honours layer masks, triggers and the ignored caller", "[physics][query]") {
    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    add(w, Vec3(0.0f, 0.0f, -2.0f), Vec3(1.0f, 1.0f, 0.1f), 1, 1u, true); // trigger volume first
    add(w, Vec3(0.0f, 0.0f, -4.0f), Vec3(1.0f), 2, 2u);                   // layer 2
    add(w, Vec3(0.0f, 0.0f, -8.0f), Vec3(1.0f), 3, 4u);                   // layer 4
    const Vec3 o(0.0f);
    const Vec3 d(0.0f, 0.0f, -1.0f);
    CHECK(w.raycast(o, d, 100.0f)->user_data == 2); // triggers skipped by default
    CHECK(w.raycast(o, d, 100.0f, {.include_triggers = true})->user_data == 1);
    CHECK(w.raycast(o, d, 100.0f, {.layer_mask = 4u})->user_data == 3);
    CHECK(w.raycast(o, d, 100.0f, {.layer_mask = 6u})->user_data == 2);
    CHECK_FALSE(w.raycast(o, d, 100.0f, {.layer_mask = 8u}).has_value());
    CHECK(w.raycast(o, d, 100.0f, {.ignore_user_data = 2})->user_data == 3); // caller excluded
}

TEST_CASE("overlap_sphere reports each body once, sorted, with exact boundaries", "[physics][query]") {
    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    add(w, Vec3(3.0f, 0.0f, 0.0f), Vec3(1.0f), 30);              // near face at x = 2
    add(w, Vec3(-3.0f, 0.0f, 0.0f), Vec3(1.0f), 10);             // near face at x = -2
    add(w, Vec3(0.0f, 3.0f, 0.0f), Vec3(1.0f), 20, 2u);          // layer 2, face at y = 2
    add(w, Vec3(0.0f, 0.0f, 0.0f), Vec3(0.5f), 40, 1u, true);    // trigger at the center
    add(w, Vec3(0.0f, 0.0f, 3.5f), Vec3(1.0f), 50);              // face at z = 2.5 (outside 2.1)

    const auto ids = [](const std::vector<OverlapHit>& hits) {
        std::vector<u64> out;
        for (const auto& h : hits) out.push_back(h.user_data);
        return out;
    };
    CHECK(ids(w.overlap_sphere(Vec3(0.0f), 2.1f)) == std::vector<u64>{10, 20, 30});
    CHECK(ids(w.overlap_sphere(Vec3(0.0f), 1.9f)).empty()); // all faces at 2: just outside
    CHECK(ids(w.overlap_sphere(Vec3(0.0f), 2.1f, {.layer_mask = 1u})) == std::vector<u64>{10, 30});
    CHECK(ids(w.overlap_sphere(Vec3(0.0f), 2.1f, {.include_triggers = true})) ==
          std::vector<u64>{10, 20, 30, 40});
    CHECK(ids(w.overlap_sphere(Vec3(0.0f), 2.1f, {.ignore_user_data = 20})) == std::vector<u64>{10, 30});
    CHECK(w.overlap_sphere(Vec3(0.0f), 0.0f).empty());
    CHECK(w.overlap_sphere(Vec3(std::numeric_limits<f32>::quiet_NaN()), 1.0f).empty());
}

TEST_CASE("Collider.layer from the ECS reaches query filtering", "[physics][query][ecs]") {
    ecs::World ecs_world;
    auto a = ecs_world.create_entity("a");
    a.set<ecs::Transform>({.position = {0.0f, 0.0f, -3.0f}});
    a.set<ecs::RigidBody>({.motion_type = "static"});
    a.set<ecs::Collider>({.shape = "box", .layer = 8u});
    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    REQUIRE(w.sync_from_ecs(ecs_world).has_value());
    CHECK(w.raycast(Vec3(0.0f), Vec3(0, 0, -1), 10.0f, {.layer_mask = 8u})->user_data == a.id());
    CHECK_FALSE(w.raycast(Vec3(0.0f), Vec3(0, 0, -1), 10.0f, {.layer_mask = 1u}).has_value());
}

TEST_CASE("ignore_thin_m lets poles through but not walls", "[physics][query][camera]") {
    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    add(w, Vec3(0.0f, 0.0f, -2.0f), Vec3(0.05f, 2.0f, 0.05f), 1);  // 10 cm pole
    add(w, Vec3(0.0f, 0.0f, -4.0f), Vec3(2.0f, 2.0f, 0.05f), 2);   // thin but wide wall
    const Vec3 d(0.0f, 0.0f, -1.0f);
    CHECK(w.raycast(Vec3(0.0f), d, 10.0f)->user_data == 1);
    CHECK(w.raycast(Vec3(0.0f), d, 10.0f, {.ignore_thin_m = 0.15f})->user_data == 2);
    CHECK(w.raycast(Vec3(0.0f), d, 10.0f, {.ignore_thin_m = 0.05f})->user_data == 1);
}

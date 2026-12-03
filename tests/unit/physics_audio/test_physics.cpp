#include "yunreal/physics/physics_world.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstring>
#include <limits>

using namespace yr;
using namespace yr::physics;
using Catch::Approx;

namespace {

BodyDesc floor_desc() {
    BodyDesc d;
    d.body.motion_type = "static";
    d.collider.shape = "box";
    d.collider.half_extents = {50.0f, 0.5f, 50.0f};
    d.position = Vec3(0.0f, -0.5f, 0.0f); // top surface at y = 0
    d.user_data = 777;
    return d;
}

BodyDesc dynamic_desc(const char* shape, Vec3 pos) {
    BodyDesc d;
    d.body.motion_type = "dynamic";
    d.collider.shape = shape;
    d.collider.radius = 0.5f;
    d.position = pos;
    return d;
}

bool bit_equal(const Vec3& a, const Vec3& b) {
    return std::memcmp(&a, &b, sizeof(Vec3)) == 0;
}

} // namespace

TEST_CASE("Physics free fall stops on a static floor", "[physics]") {
    PhysicsWorld world;
    REQUIRE(world.initialize().has_value());
    REQUIRE(world.create_body(floor_desc()).has_value());
    auto ball = world.create_body(dynamic_desc("sphere", Vec3(0.0f, 5.0f, 0.0f)));
    REQUIRE(ball.has_value());

    for (int i = 0; i < 20; ++i) {
        REQUIRE(world.step(1.0f / 60.0f).has_value());
    }
    CHECK(world.body_state(*ball)->position.y < 5.0f); // falling

    for (int i = 0; i < 240; ++i) {
        REQUIRE(world.step(1.0f / 60.0f).has_value());
    }
    const auto s = world.body_state(*ball);
    REQUIRE(s.has_value());
    CHECK(s->position.y == Approx(0.5f).margin(0.05f)); // resting on the floor
    CHECK(std::abs(s->linear_velocity.y) < 0.1f);
}

TEST_CASE("Physics simulation is bit-identical across independent worlds", "[physics][determinism]") {
    const auto build = [](PhysicsWorld& w, std::vector<BodyHandle>& handles) {
        REQUIRE(w.initialize().has_value());
        REQUIRE(w.create_body(floor_desc()).has_value());
        const char* shapes[] = {"sphere", "box", "sphere", "box", "capsule"};
        for (int i = 0; i < 5; ++i) {
            BodyDesc d = dynamic_desc(shapes[i], Vec3(0.1f * static_cast<f32>(i), 1.0f + 1.2f * static_cast<f32>(i), 0.05f * static_cast<f32>(i)));
            d.rotation = glm::angleAxis(0.3f * static_cast<f32>(i), glm::normalize(Vec3(1, 1, 0)));
            d.collider.restitution = 0.3f;
            auto h = w.create_body(d);
            REQUIRE(h.has_value());
            handles.push_back(*h);
        }
    };
    PhysicsWorld a;
    PhysicsWorld b;
    std::vector<BodyHandle> ha;
    std::vector<BodyHandle> hb;
    build(a, ha);
    build(b, hb);
    for (int i = 0; i < 120; ++i) {
        REQUIRE(a.step(1.0f / 60.0f).has_value());
        REQUIRE(b.step(1.0f / 60.0f).has_value());
    }
    CHECK(a.state_hash() == b.state_hash());
    for (usize i = 0; i < ha.size(); ++i) {
        const auto sa = a.body_state(ha[i]);
        const auto sb = b.body_state(hb[i]);
        CHECK(bit_equal(sa->position, sb->position));
        CHECK(bit_equal(sa->linear_velocity, sb->linear_velocity));
        CHECK(std::memcmp(&sa->rotation, &sb->rotation, sizeof(Quat)) == 0);
    }
    CHECK(a.state_hash() != 0);
}

TEST_CASE("Physics world lifetime is safe across create/destroy cycles", "[physics]") {
    for (int i = 0; i < 3; ++i) {
        PhysicsWorld a;
        PhysicsWorld b;
        REQUIRE(a.initialize().has_value());
        REQUIRE(b.initialize().has_value());
    }
    PhysicsWorld bad;
    PhysicsWorldDesc desc;
    desc.fixed_dt = 0.0f;
    CHECK_FALSE(bad.initialize(desc).has_value());
}

TEST_CASE("Physics raycast reports hit point, normal, distance and user data", "[physics]") {
    PhysicsWorld world;
    REQUIRE(world.initialize().has_value());
    auto floor = world.create_body(floor_desc());
    REQUIRE(floor.has_value());

    const auto hit = world.raycast(Vec3(2.0f, 10.0f, 3.0f), Vec3(0.0f, -1.0f, 0.0f), 100.0f);
    REQUIRE(hit.has_value());
    CHECK(hit->body == *floor);
    CHECK(hit->user_data == 777);
    CHECK(hit->point.x == Approx(2.0f).margin(1e-4f));
    CHECK(hit->point.y == Approx(0.0f).margin(1e-4f));
    CHECK(hit->point.z == Approx(3.0f).margin(1e-4f));
    CHECK(hit->normal.y == Approx(1.0f).margin(1e-4f));
    CHECK(hit->distance == Approx(10.0f).margin(1e-3f));

    CHECK_FALSE(world.raycast(Vec3(0.0f, 10.0f, 0.0f), Vec3(0.0f, -1.0f, 0.0f), 5.0f).has_value());
    CHECK_FALSE(world.raycast(Vec3(0.0f, 10.0f, 0.0f), Vec3(0.0f, 1.0f, 0.0f), 100.0f).has_value());
}

TEST_CASE("Physics character walks on the floor and is stopped by a wall", "[physics][character]") {
    PhysicsWorld world;
    REQUIRE(world.initialize().has_value());
    REQUIRE(world.create_body(floor_desc()).has_value());
    BodyDesc wall;
    wall.body.motion_type = "static";
    wall.collider.shape = "box";
    wall.collider.half_extents = {0.5f, 2.0f, 5.0f};
    wall.position = Vec3(5.0f, 2.0f, 0.0f); // wall face at x = 4.5
    REQUIRE(world.create_body(wall).has_value());

    CharacterDesc cd;
    cd.position = Vec3(0.0f, 0.2f, 0.0f);
    auto ch = world.create_character(cd);
    REQUIRE(ch.has_value());

    for (int i = 0; i < 60; ++i) {
        REQUIRE(world.move_character(*ch, Vec3(0, 0, 0), 1.0f / 60.0f).has_value());
    }
    const Vec3 settled = *world.character_position(*ch);
    CHECK(settled.y == Approx(0.0f).margin(0.05f)); // supported by the floor

    for (int i = 0; i < 60; ++i) {
        REQUIRE(world.move_character(*ch, Vec3(2.0f, 0, 0), 1.0f / 60.0f).has_value());
    }
    const Vec3 moved = *world.character_position(*ch);
    CHECK(moved.x > 1.0f);
    CHECK(moved.y == Approx(0.0f).margin(0.05f));

    for (int i = 0; i < 300; ++i) {
        REQUIRE(world.move_character(*ch, Vec3(3.0f, 0, 0), 1.0f / 60.0f).has_value());
    }
    const Vec3 blocked = *world.character_position(*ch);
    CHECK(blocked.x < 4.5f - cd.radius + 0.05f); // cannot pass through the wall
    CHECK(blocked.x > 3.5f);
}

TEST_CASE("Physics ECS sync and debug wireframe", "[physics][ecs]") {
    ecs::World ecs_world;
    auto e = ecs_world.create_entity("ball");
    e.set<ecs::Transform>({.position = {0.0f, 3.0f, 0.0f}});
    e.set<ecs::RigidBody>({});
    e.set<ecs::Collider>({.shape = "sphere", .radius = 0.5f});
    auto floor = ecs_world.create_entity("floor");
    floor.set<ecs::Transform>({.position = {0.0f, -0.5f, 0.0f}});
    floor.set<ecs::RigidBody>({.motion_type = "static"});
    floor.set<ecs::Collider>({.shape = "box", .half_extents = {20.0f, 0.5f, 20.0f}});

    PhysicsWorld world;
    REQUIRE(world.initialize().has_value());
    auto created = world.sync_from_ecs(ecs_world);
    REQUIRE(created.has_value());
    CHECK(*created == 2);
    CHECK(*world.sync_from_ecs(ecs_world) == 0); // idempotent

    for (int i = 0; i < 20; ++i) {
        REQUIRE(world.step(1.0f / 60.0f).has_value());
    }
    REQUIRE(world.sync_to_ecs(ecs_world).has_value());
    CHECK(e.get<ecs::Transform>().position[1] < 3.0f);
    CHECK(floor.get<ecs::Transform>().position[1] == -0.5f);

    CHECK_FALSE(world.collect_debug_lines().empty());

    // Wireframe sizes: box = 12 edges, sphere/capsule/character are non-empty.
    PhysicsWorld shapes;
    REQUIRE(shapes.initialize().has_value());
    REQUIRE(shapes.create_body(dynamic_desc("box", Vec3(0.0f))).has_value());
    CHECK(shapes.collect_debug_lines().size() == 12);
    REQUIRE(shapes.create_character({}).has_value());
    CHECK(shapes.collect_debug_lines().size() > 12);
}

TEST_CASE("Physics rejects invalid dt and non-finite inputs", "[physics][validation]") {
    PhysicsWorld world;
    REQUIRE(world.initialize().has_value());
    const f32 inf = std::numeric_limits<f32>::infinity();
    const f32 nan = std::numeric_limits<f32>::quiet_NaN();

    CHECK_FALSE(world.step(inf).has_value());
    CHECK_FALSE(world.step(nan).has_value());
    CHECK_FALSE(world.step(-0.1f).has_value());
    CHECK_FALSE(world.step(0.0f).has_value());
    CHECK_FALSE(world.step(1000.0f).has_value()); // substep 상한 초과
    CHECK(world.step(1.0f / 60.0f).has_value());

    BodyDesc d = dynamic_desc("sphere", Vec3(0.0f));
    d.position = Vec3(nan, 0.0f, 0.0f);
    CHECK_FALSE(world.create_body(d).has_value());
    d.position = Vec3(inf, 0.0f, 0.0f);
    CHECK_FALSE(world.create_body(d).has_value());
    d = dynamic_desc("sphere", Vec3(0.0f));
    d.rotation = Quat(0.0f, 0.0f, 0.0f, 0.0f); // 영 쿼터니언
    CHECK_FALSE(world.create_body(d).has_value());
    d = dynamic_desc("sphere", Vec3(0.0f));
    d.body.mass = inf;
    CHECK_FALSE(world.create_body(d).has_value());
    d = dynamic_desc("sphere", Vec3(0.0f));
    d.collider.radius = nan;
    CHECK_FALSE(world.create_body(d).has_value());

    auto h = world.create_body(dynamic_desc("sphere", Vec3(0.0f)));
    REQUIRE(h.has_value());
    CHECK_FALSE(world.set_body_transform(*h, Vec3(nan, 0, 0), Quat(1, 0, 0, 0)).has_value());
    CHECK_FALSE(world.set_body_transform(*h, Vec3(0, 0, 0), Quat(0, 0, 0, 0)).has_value());

    CHECK_FALSE(world.raycast(Vec3(0, 5, 0), Vec3(0, -1, 0), inf).has_value());
    CHECK_FALSE(world.raycast(Vec3(nan, 5, 0), Vec3(0, -1, 0), 10.0f).has_value());

    auto ch = world.create_character({});
    REQUIRE(ch.has_value());
    CHECK_FALSE(world.move_character(*ch, Vec3(nan, 0, 0), 1.0f / 60.0f).has_value());
    CHECK_FALSE(world.move_character(*ch, Vec3(0, 0, 0), inf).has_value());
    CHECK_FALSE(world.create_character({.radius = inf}).has_value());
}

TEST_CASE("Physics sync cleans up destroyed entities and isolates bad ones", "[physics][ecs][validation]") {
    ecs::World ecs_world;
    auto bad = ecs_world.create_entity("bad");
    bad.set<ecs::Transform>({});
    bad.set<ecs::RigidBody>({.motion_type = "Dynamic"}); // 잘못된 motion_type
    bad.set<ecs::Collider>({.shape = "sphere", .radius = 0.5f});
    auto good = ecs_world.create_entity("good");
    good.set<ecs::Transform>({.position = {0.0f, 3.0f, 0.0f}});
    good.set<ecs::RigidBody>({});
    good.set<ecs::Collider>({.shape = "sphere", .radius = 0.5f});

    PhysicsWorld world;
    REQUIRE(world.initialize().has_value());
    const u64 empty_hash = world.state_hash();
    CHECK_FALSE(world.sync_from_ecs(ecs_world).has_value()); // 오류는 보고하되
    CHECK(world.state_hash() != empty_hash);                 // 정상 엔티티 바디는 생성됨
    const u64 before = world.state_hash();

    good.destruct();
    CHECK(world.sync_from_ecs(ecs_world).has_value()); // bad는 기록되어 재시도·재보고하지 않음
    CHECK(world.state_hash() != before);                     // good의 바디는 정리됨
    CHECK(world.state_hash() == empty_hash);
}

TEST_CASE("Physics kinematic bodies follow ECS and rotations keep the YXZ convention",
          "[physics][ecs][regression]") {
    ecs::World ecs_world;
    auto mover = ecs_world.create_entity("mover");
    mover.set<ecs::Transform>({.position = {0.0f, 10.0f, 0.0f}});
    mover.set<ecs::RigidBody>({.motion_type = "kinematic"});
    mover.set<ecs::Collider>({.shape = "box", .half_extents = {0.5f, 0.5f, 0.5f}});

    const std::array<f32, 3> rot{30.0f, 45.0f, 10.0f};
    auto spinner = ecs_world.create_entity("spinner");
    spinner.set<ecs::Transform>({.position = {20.0f, 5.0f, 0.0f}, .rotation_euler_deg = rot});
    spinner.set<ecs::RigidBody>({.gravity_factor = 0.0f});
    spinner.set<ecs::Collider>({.shape = "box", .half_extents = {0.5f, 0.5f, 0.5f}});

    PhysicsWorld world;
    REQUIRE(world.initialize().has_value());
    REQUIRE(world.sync_from_ecs(ecs_world).has_value());

    // Script/animation moves the kinematic body in ECS; physics must follow it.
    mover.set<ecs::Transform>({.position = {5.0f, 10.0f, 0.0f}});
    REQUIRE(world.sync_from_ecs(ecs_world).has_value());
    REQUIRE(world.step(1.0f / 60.0f).has_value());
    const auto hit = world.raycast(Vec3(5.0f, 20.0f, 0.0f), Vec3(0.0f, -1.0f, 0.0f), 100.0f);
    REQUIRE(hit.has_value());
    CHECK(hit->user_data == mover.id());
    CHECK_FALSE(world.raycast(Vec3(0.0f, 20.0f, 0.0f), Vec3(0.0f, -1.0f, 0.0f), 100.0f).has_value());

    // A resting dynamic body written back to ECS keeps the renderer's YXZ Euler angles.
    REQUIRE(world.sync_to_ecs(ecs_world).has_value());
    const auto& back = spinner.get<ecs::Transform>().rotation_euler_deg;
    for (int i = 0; i < 3; ++i) {
        CHECK(back[i] == Approx(rot[i]).margin(0.05f));
    }
}

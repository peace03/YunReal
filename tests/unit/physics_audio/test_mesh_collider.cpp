// ECR-U04 mesh/convex colliders built from a MeshProvider (no asset loading in yr_physics).
#include "yunreal/physics/physics_world.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <string>

using namespace yr;
using namespace yr::physics;
using Catch::Approx;

namespace {

constexpr f32 kDt = 1.0f / 60.0f;

/// Axis-aligned box mesh (12 triangles) centered at the origin.
MeshColliderMesh box_mesh(Vec3 h) {
    MeshColliderMesh m;
    for (int i = 0; i < 8; ++i) {
        m.positions.emplace_back((i & 1) ? h.x : -h.x, (i & 2) ? h.y : -h.y, (i & 4) ? h.z : -h.z);
    }
    const u32 quads[6][4] = {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}};
    for (const auto& q : quads) {
        m.indices.insert(m.indices.end(), {q[0], q[1], q[2], q[0], q[2], q[3]});
    }
    return m;
}

/// "wall": 5 cm x 3 m x 10 m slab; "two": one box mesh placed twice by node transforms;
/// "ground": 20 x 20 m slab with its top at y = 0.
MeshProvider test_provider(int* calls = nullptr) {
    return [calls](std::string_view key) -> std::shared_ptr<const MeshColliderSource> {
        if (calls != nullptr) ++*calls;
        auto src = std::make_shared<MeshColliderSource>();
        if (key == "wall") {
            src->meshes.push_back(box_mesh(Vec3(0.025f, 1.5f, 5.0f)));
            src->instances.push_back({.mesh_index = 0, .transform = glm::translate(Mat4(1.0f), Vec3(0, 1.5f, 0))});
        } else if (key == "two") {
            src->meshes.push_back(box_mesh(Vec3(0.5f)));
            src->instances.push_back({.mesh_index = 0, .transform = glm::translate(Mat4(1.0f), Vec3(-2, 0, 0))});
            src->instances.push_back({.mesh_index = 0, .transform = glm::translate(Mat4(1.0f), Vec3(2, 0, 0))});
        } else if (key == "offset") { // asymmetric: one unit box at x = +3
            src->meshes.push_back(box_mesh(Vec3(0.5f)));
            src->instances.push_back({.mesh_index = 0, .transform = glm::translate(Mat4(1.0f), Vec3(3, 0, 0))});
        } else if (key == "foliage") { // MASK-only model: the runtime provider drops every triangle
            src->meshes.push_back(MeshColliderMesh{.positions = box_mesh(Vec3(0.5f)).positions, .indices = {}});
            src->instances.push_back({});
        } else if (key == "ground") {
            src->meshes.push_back(box_mesh(Vec3(10.0f, 0.5f, 10.0f)));
            src->instances.push_back({.mesh_index = 0, .transform = glm::translate(Mat4(1.0f), Vec3(0, -0.5f, 0))});
        } else {
            return nullptr;
        }
        return src;
    };
}

} // namespace

TEST_CASE("Mesh collider entities are static bodies honoring parents, scale and node transforms",
          "[physics][mesh][ecs]") {
    ecs::World ecs_world;
    auto parent = ecs_world.create_entity("parent");
    parent.set<ecs::Transform>({.position = {0.0f, 0.0f, -10.0f}, .scale = {2.0f, 2.0f, 2.0f}});
    auto two = ecs_world.create_entity("two", parent);
    two.set<ecs::Transform>({.position = {0.0f, 1.0f, 0.0f}});
    two.set<ecs::MeshRenderer>({.mesh = "two"});
    two.set<ecs::Collider>({.shape = "mesh"});

    int calls = 0;
    PhysicsWorld w;
    w.set_mesh_provider(test_provider(&calls));
    REQUIRE(w.initialize().has_value());
    REQUIRE(*w.sync_from_ecs(ecs_world) == 1); // no RigidBody needed
    // World placement: parent scale 2 -> node boxes at x = +-4 (half size 1), y = 2, z = -10.
    const auto right = w.raycast(Vec3(4.0f, 10.0f, -10.0f), Vec3(0, -1, 0), 20.0f);
    REQUIRE(right.has_value());
    CHECK(right->user_data == two.id());
    CHECK(right->point.y == Approx(3.0f).margin(1e-3f));
    CHECK(w.raycast(Vec3(-4.0f, 10.0f, -10.0f), Vec3(0, -1, 0), 20.0f).has_value());
    CHECK_FALSE(w.raycast(Vec3(0.0f, 10.0f, -10.0f), Vec3(0, -1, 0), 20.0f).has_value()); // gap

    // The built shape is cached per (kind, key): a second entity reuses it.
    auto copy = ecs_world.create_entity("copy");
    copy.set<ecs::Transform>({.position = {50.0f, 0.0f, 0.0f}});
    copy.set<ecs::MeshRenderer>({.mesh = "two"});
    copy.set<ecs::Collider>({.shape = "mesh"});
    REQUIRE(*w.sync_from_ecs(ecs_world) == 1);
    CHECK(calls == 1);

    // Debug lines: mesh bodies are drawn as orange AABBs.
    usize mesh_lines = 0;
    for (const DebugLine& l : w.collect_debug_lines()) {
        mesh_lines += l.color_rgba == kDebugColorMeshBounds ? 1u : 0u;
    }
    CHECK(mesh_lines == 24u);

    // Removing the collider removes the body.
    two.remove<ecs::Collider>();
    REQUIRE(w.sync_from_ecs(ecs_world).has_value());
    CHECK_FALSE(w.raycast(Vec3(4.0f, 10.0f, -10.0f), Vec3(0, -1, 0), 20.0f).has_value());
}

TEST_CASE("Mesh collider failures are reported without blocking other entities", "[physics][mesh][validation]") {
    ecs::World ecs_world;
    auto missing = ecs_world.create_entity("missing");
    missing.set<ecs::Transform>({});
    missing.set<ecs::MeshRenderer>({.mesh = "nope"});
    missing.set<ecs::Collider>({.shape = "mesh"});
    auto dyn = ecs_world.create_entity("dyn");
    dyn.set<ecs::Transform>({});
    dyn.set<ecs::MeshRenderer>({.mesh = "two"});
    dyn.set<ecs::RigidBody>({.motion_type = "dynamic"});
    dyn.set<ecs::Collider>({.shape = "mesh"}); // dynamic triangle meshes are rejected
    auto hull = ecs_world.create_entity("hull");
    hull.set<ecs::Transform>({.position = {0.0f, 5.0f, 0.0f}});
    hull.set<ecs::MeshRenderer>({.mesh = "two"});
    hull.set<ecs::RigidBody>({.motion_type = "dynamic"});
    hull.set<ecs::Collider>({.shape = "convex"}); // convex hulls may be dynamic

    PhysicsWorld w;
    w.set_mesh_provider(test_provider());
    REQUIRE(w.initialize().has_value());
    CHECK_FALSE(w.sync_from_ecs(ecs_world).has_value());
    CHECK(w.sync_from_ecs(ecs_world).has_value()); // failed entities are recorded, not retried
    const auto hit = w.raycast(Vec3(2.0f, 20.0f, 0.0f), Vec3(0, -1, 0), 30.0f);
    REQUIRE(hit.has_value());
    CHECK(hit->user_data == hull.id());

    PhysicsWorld no_provider;
    REQUIRE(no_provider.initialize().has_value());
    BodyDesc d;
    d.body.motion_type = "static";
    d.collider.shape = "mesh";
    d.mesh_key = "two";
    CHECK_FALSE(no_provider.create_body(d).has_value());
}

TEST_CASE("Character walks on a mesh ground and never tunnels through a 5 cm mesh wall",
          "[physics][mesh][character][ccd]") {
    for (const f32 speed : {11.0f, 30.0f}) {
        for (const f32 dir : {1.0f, -1.0f}) {
            INFO("speed " << speed << " dir " << dir);
            PhysicsWorld w;
            w.set_mesh_provider(test_provider());
            REQUIRE(w.initialize().has_value());
            for (const char* key : {"ground", "wall"}) {
                BodyDesc d;
                d.body.motion_type = "static";
                d.collider.shape = "mesh";
                d.mesh_key = key;
                REQUIRE(w.create_body(d).has_value());
            }
            CharacterDesc cd;
            cd.position = Vec3(-3.0f * dir, 0.05f, 0.0f);
            auto c = w.create_character(cd);
            REQUIRE(c.has_value());
            for (int i = 0; i < 10; ++i) REQUIRE(w.move_character(*c, Vec3(0.0f), kDt).has_value());
            CHECK(w.character_status(*c)->grounded);
            for (int i = 0; i < 60; ++i) {
                REQUIRE(w.move_character(*c, Vec3(speed * dir, 0.0f, 0.0f), kDt).has_value());
            }
            CHECK(w.character_position(*c)->x * dir < -0.025f);
            CHECK(w.character_position(*c)->y == Approx(0.0f).margin(0.03f));
        }
    }
}

TEST_CASE("Mesh collider failures are skipped once, without repeated asset loads", "[physics][mesh][validation]") {
    ecs::World ecs_world;
    const auto add = [&ecs_world](const char* name, const char* mesh) {
        auto e = ecs_world.create_entity(name);
        e.set<ecs::Transform>({});
        if (mesh != nullptr) e.set<ecs::MeshRenderer>({.mesh = mesh});
        e.set<ecs::Collider>({.shape = "mesh"});
        return e;
    };
    add("missing_a", "nope");
    add("missing_b", "nope");
    add("leaves", "foliage");
    add("no_renderer", nullptr);
    add("empty_key", "");

    int calls = 0;
    PhysicsWorld w;
    w.set_mesh_provider(test_provider(&calls));
    REQUIRE(w.initialize().has_value());
    CHECK_FALSE(w.sync_from_ecs(ecs_world).has_value());
    CHECK(calls == 2); // "nope" once (negative cache) + "foliage" once; empty keys never asked
    for (int i = 0; i < 3; ++i) {
        CHECK(w.sync_from_ecs(ecs_world).has_value());
    }
    CHECK(calls == 2);
    // No fallback sphere anywhere: every entity sits at the origin.
    CHECK_FALSE(w.raycast(Vec3(0.0f, 10.0f, 0.0f), Vec3(0, -1, 0), 20.0f).has_value());

    // Fixing the inputs (here: a real model) retries that entity.
    ecs_world.raw().lookup("empty_key").set<ecs::MeshRenderer>({.mesh = "two"});
    REQUIRE(w.sync_from_ecs(ecs_world).has_value());
    CHECK(w.raycast(Vec3(2.0f, 10.0f, 0.0f), Vec3(0, -1, 0), 20.0f).has_value());
}

TEST_CASE("Mesh collider keeps mirrored entity scale and rejects zero scale", "[physics][mesh][scale]") {
    ecs::World ecs_world;
    auto parent = ecs_world.create_entity("mirror_parent");
    parent.set<ecs::Transform>({.scale = {-1.0f, 1.0f, 1.0f}});
    auto mirrored = ecs_world.create_entity("mirrored", parent);
    mirrored.set<ecs::Transform>({});
    mirrored.set<ecs::MeshRenderer>({.mesh = "offset"});
    mirrored.set<ecs::Collider>({.shape = "mesh"});

    PhysicsWorld w;
    w.set_mesh_provider(test_provider());
    REQUIRE(w.initialize().has_value());
    REQUIRE(w.sync_from_ecs(ecs_world).has_value());
    // The +3 box is mirrored to x = -3 (a normalized positive scale would leave it at +3).
    CHECK(w.raycast(Vec3(-3.0f, 10.0f, 0.0f), Vec3(0, -1, 0), 20.0f).has_value());
    CHECK_FALSE(w.raycast(Vec3(3.0f, 10.0f, 0.0f), Vec3(0, -1, 0), 20.0f).has_value());

    auto flat = ecs_world.create_entity("flat");
    flat.set<ecs::Transform>({.position = {0.0f, 0.0f, 20.0f}, .scale = {0.0f, 1.0f, 1.0f}});
    flat.set<ecs::MeshRenderer>({.mesh = "offset"});
    flat.set<ecs::Collider>({.shape = "mesh"});
    CHECK_FALSE(w.sync_from_ecs(ecs_world).has_value()); // zero scale is rejected, not replaced by 1
    CHECK_FALSE(w.raycast(Vec3(3.0f, 10.0f, 20.0f), Vec3(0, -1, 0), 20.0f).has_value());
    CHECK_FALSE(w.raycast(Vec3(0.0f, 10.0f, 20.0f), Vec3(0, -1, 0), 20.0f).has_value());
}

TEST_CASE("Shapes cooked ahead of time replace the build inside the world", "[physics][mesh][cooked]") {
    for (const bool convex : {false, true}) {
        INFO("convex " << convex);
        const MeshProvider plain = test_provider();
        const auto cooked = std::make_shared<MeshColliderSource>(*plain("two"));
        cook_mesh_colliders(*cooked, !convex, convex);
        // Emptied geometry cannot be cooked again: hits below prove the ready shape is used.
        auto emptied = std::make_shared<MeshColliderSource>(*cooked);
        for (MeshColliderMesh& m : emptied->meshes) m = {};
        PhysicsWorld ref, w;
        ref.set_mesh_provider(plain);
        w.set_mesh_provider([&](std::string_view) -> std::shared_ptr<const MeshColliderSource> { return emptied; });
        REQUIRE(ref.initialize().has_value());
        REQUIRE(w.initialize().has_value());
        BodyDesc d;
        d.body.motion_type = "static";
        d.collider.shape = convex ? "convex" : "mesh";
        d.mesh_key = "two";
        REQUIRE(ref.create_body(d).has_value());
        REQUIRE(w.create_body(d).has_value());
        for (f32 x = -3.0f; x <= 3.0f; x += 0.21f) {
            const auto a = ref.raycast(Vec3(x, 10.0f, 0.1f), Vec3(0, -1, 0), 20.0f);
            const auto b = w.raycast(Vec3(x, 10.0f, 0.1f), Vec3(0, -1, 0), 20.0f);
            REQUIRE(a.has_value() == b.has_value());
            if (a) CHECK(a->point.y == b->point.y);
        }
    }
}

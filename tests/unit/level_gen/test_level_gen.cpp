// Item 229 (Phase F3-A): unit and physics/NavMesh integration tests for engine/level_gen.

#include "yunreal/level_gen/dungeon_generator.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/ecs/world.hpp"

#ifdef YR_LEVEL_GEN_TEST_PHASE3
#include "yunreal/ai/ai_world.hpp"
#include "yunreal/physics/physics_world.hpp"
#endif

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <unordered_set>

using namespace yr;
using namespace yr::level_gen;

TEST_CASE("level_gen: grid rotation preserves bounds and round-trips", "[level_gen][phase-f3a]") {
    const std::array<i32, 3> size{3, 1, 2};
    for (i32 x = 0; x < size[0]; ++x) {
        for (i32 z = 0; z < size[2]; ++z) {
            std::array<i32, 3> cur{x, 0, z};
            std::array<i32, 3> cur_size = size;
            for (u32 step = 0; step < 4; ++step) {
                std::array<i32, 3> next_size{};
                cur = rotate_cell(cur, cur_size, 1, &next_size);
                REQUIRE(cur[0] >= 0);
                REQUIRE(cur[0] < next_size[0]);
                REQUIRE(cur[2] >= 0);
                REQUIRE(cur[2] < next_size[2]);
                cur_size = next_size;
            }
            REQUIRE(cur == std::array<i32, 3>{x, 0, z});
            REQUIRE(cur_size == size);
        }
    }
}

TEST_CASE("level_gen: identical seed produces bit-identical layout and scene JSON", "[level_gen][phase-f3a]") {
    GeneratorConfig cfg{};
    cfg.seed = 20260419ull;
    cfg.room_count = 12;
    cfg.door_policy.loop_probability = 0.35f;

    auto a = generate_modular_level(cfg);
    auto b = generate_modular_level(cfg);
    REQUIRE(a.has_value());
    REQUIRE(b.has_value());
    REQUIRE(a->layout_hash == b->layout_hash);
    REQUIRE(a->rooms.size() == b->rooms.size());
    REQUIRE(a->doors.size() == b->doors.size());
    REQUIRE(a->goal_room_id == b->goal_room_id);

    auto doc_a = build_scene_document(*a, cfg);
    auto doc_b = build_scene_document(*b, cfg);
    REQUIRE(doc_a.has_value());
    REQUIRE(doc_b.has_value());

    ecs::World wa, wb;
    REQUIRE(ecs::instantiate_scene_document(wa, *doc_a).has_value());
    REQUIRE(ecs::instantiate_scene_document(wb, *doc_b).has_value());
    auto json_a = ecs::save_scene_json(wa, *doc_a->settings);
    auto json_b = ecs::save_scene_json(wb, *doc_b->settings);
    REQUIRE(json_a.has_value());
    REQUIRE(json_b.has_value());
    REQUIRE(*json_a == *json_b);

    // A different seed produces a different layout hash.
    cfg.seed = 20260420ull;
    auto c = generate_modular_level(cfg);
    REQUIRE(c.has_value());
    REQUIRE(c->layout_hash != a->layout_hash);
}

TEST_CASE("level_gen: 20 seeds have zero overlap, 100% reachability, and valid doors", "[level_gen][phase-f3a]") {
    std::unordered_set<u64> hashes;
    for (u64 seed = 1; seed <= 20; ++seed) {
        GeneratorConfig cfg{};
        cfg.seed = seed * 1337ull;
        cfg.room_count = 6 + static_cast<u32>(seed % 11);
        cfg.door_policy.loop_probability = (seed % 2 == 0) ? 0.4f : 0.0f;

        auto layout = generate_modular_level(cfg);
        REQUIRE(layout.has_value());
        const LayoutVerification v = verify_layout(*layout);
        REQUIRE(v.valid);
        REQUIRE(v.overlap_count == 0);
        REQUIRE(v.aabb_overlap_count == 0);
        REQUIRE(v.all_reachable);
        REQUIRE(v.reachable_rooms == layout->rooms.size());
        REQUIRE(v.goal_room_count == 1);
        REQUIRE(v.invalid_doors == 0);
        if (cfg.door_policy.loop_probability == 0.0f) {
            REQUIRE(layout->loop_count == 0);
            REQUIRE(layout->doors.size() == layout->rooms.size() - 1);
        }
        hashes.insert(layout->layout_hash);
    }
    REQUIRE(hashes.size() >= 18);
}

TEST_CASE("level_gen: door connection policy enforces socket type compatibility", "[level_gen][phase-f3a]") {
    GeneratorConfig cfg{};
    cfg.seed = 777;
    cfg.room_count = 10;
    cfg.door_policy.mode = "typed";
    cfg.door_policy.forbid_same_template_adjacent = true;
    cfg.door_policy.loop_probability = 0.5f;

    auto layout = generate_modular_level(cfg);
    REQUIRE(layout.has_value());
    REQUIRE(layout->verification.valid);

    // With forbid_same_template_adjacent, no two directly connected rooms share template_id.
    for (const DoorConnection& d : layout->doors) {
        REQUIRE(!d.door_type.empty());
        if (!d.is_loop) {
            REQUIRE(layout->rooms[d.room_a].template_id != layout->rooms[d.room_b].template_id);
        }
    }
}

TEST_CASE("level_gen: config validation rejects invalid parameters", "[level_gen][phase-f3a]") {
    GeneratorConfig bad{};
    bad.room_count = 1;
    REQUIRE_FALSE(generate_modular_level(bad).has_value());

    bad = GeneratorConfig{};
    bad.door_width_m = bad.unit_size_m; // wider than unit cell
    REQUIRE_FALSE(generate_modular_level(bad).has_value());

    bad = GeneratorConfig{};
    bad.ceiling_mode = "invalid";
    REQUIRE_FALSE(generate_modular_level(bad).has_value());
}

#ifdef YR_LEVEL_GEN_TEST_PHASE3
TEST_CASE("level_gen: assembled level integrates with Recast NavMesh and Jolt Physics", "[level_gen][phase-f3a]") {
    GeneratorConfig cfg{};
    cfg.seed = 42;
    cfg.room_count = 10;
    cfg.unit_size_m = 4.0f;
    cfg.room_height_m = 3.5f;
    cfg.door_width_m = 1.8f;
    cfg.door_height_m = 2.4f;
    cfg.door_policy.loop_probability = 0.25f;

    auto layout = generate_modular_level(cfg);
    REQUIRE(layout.has_value());
    REQUIRE(layout->verification.valid);

    auto doc = build_scene_document(*layout, cfg);
    REQUIRE(doc.has_value());

    ecs::World world;
    REQUIRE(ecs::instantiate_scene_document(world, *doc).has_value());

    // 1. NavMesh build via AiWorld and pathfinding from Start to EVERY room.
    ai::AiWorld ai_world;
    REQUIRE(ai::AiWorld::scene_uses(world));
    REQUIRE(ai_world.step(world, 1.0f / 60.0f).has_value());
    REQUIRE(ai_world.navmesh().valid());
    REQUIRE(ai_world.stats().nav_polys > 0);

    const PlacedRoom& start = layout->rooms[layout->start_room_id];
    const Vec3 start_pos(start.world_center[0], start.world_min[1], start.world_center[2]);
    for (const PlacedRoom& room : layout->rooms) {
        const Vec3 target_pos(room.world_center[0], room.world_min[1], room.world_center[2]);
        const nav::NavPath path = ai_world.path(start_pos, target_pos);
        INFO("room " << room.id << " (" << room.template_id << ")");
        REQUIRE(path.found);
        REQUIRE(path.complete);
        if (room.id != start.id) {
            REQUIRE(path.length_m > 0.5f);
        }
    }

    // 2. Jolt PhysicsWorld sync: floor support in every room + clear doorway aperture rays.
    physics::PhysicsWorld physics;
    REQUIRE(physics.initialize({.max_bodies = 4096}).has_value());
    auto created = physics.sync_from_ecs(world);
    REQUIRE(created.has_value());
    REQUIRE(*created > layout->rooms.size() * 2);

    // Every room center has solid floor support near y = 0.
    for (const PlacedRoom& room : layout->rooms) {
        const Vec3 origin(room.world_center[0], room.world_min[1] + 2.0f, room.world_center[2]);
        const auto hit = physics.raycast(origin, Vec3(0.0f, -1.0f, 0.0f), 3.0f);
        REQUIRE(hit.has_value());
        REQUIRE(hit->point.y >= room.world_min[1] - 0.05f);
        REQUIRE(hit->point.y <= room.world_min[1] + 0.12f); // goal dais is 0.08m high
    }

    // Every doorway passes a horizontal ray at y = 1.0m from room_a cell center to room_b cell center.
    for (const DoorConnection& door : layout->doors) {
        const f32 y = door.world_position[1] + 1.0f;
        const Vec3 pa((static_cast<f32>(door.cell_a[0]) + 0.5f) * cfg.unit_size_m, y,
                      (static_cast<f32>(door.cell_a[2]) + 0.5f) * cfg.unit_size_m);
        const Vec3 pb((static_cast<f32>(door.cell_b[0]) + 0.5f) * cfg.unit_size_m, y,
                      (static_cast<f32>(door.cell_b[2]) + 0.5f) * cfg.unit_size_m);
        const Vec3 delta = pb - pa;
        const f32 dist = glm::length(delta);
        const auto hit = physics.raycast(pa, delta / dist, dist);
        INFO("door " << door.id << " between room " << door.room_a << " and " << door.room_b);
        REQUIRE_FALSE(hit.has_value());
    }
    physics.shutdown();
}
#endif

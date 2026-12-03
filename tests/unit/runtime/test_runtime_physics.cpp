// ECR-U04/U05 runtime integration: glTF mesh colliders (MASK primitives skipped, parent/scale
// applied), a script-driven CharacterController, ctx.raycast -> ctx.setHighlight, patch/reload.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/components.hpp"
#include "yunreal/physics/physics_world.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <array>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct TempDirGuard {
    std::filesystem::path dir;
    TempDirGuard() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() / ("yr_runtime_physics_test_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

void write_text_file(const std::filesystem::path& path, std::string_view text) {
    std::ofstream out(path, std::ios::out | std::ios::trunc | std::ios::binary);
    REQUIRE(out.is_open());
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

std::string base64(const std::vector<unsigned char>& bytes) {
    static constexpr char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        const yr::u32 n = (yr::u32{bytes[i]} << 16) | (i + 1 < bytes.size() ? yr::u32{bytes[i + 1]} << 8 : 0u) |
                          (i + 2 < bytes.size() ? yr::u32{bytes[i + 2]} : 0u);
        out += kTable[(n >> 18) & 63u];
        out += kTable[(n >> 12) & 63u];
        out += i + 1 < bytes.size() ? kTable[(n >> 6) & 63u] : '=';
        out += i + 2 < bytes.size() ? kTable[n & 63u] : '=';
    }
    return out;
}

/// One mesh, two primitives: an opaque 2x2 ground quad at y = 0 and a double-sided MASK (alpha
/// tested, e.g. foliage) wall quad at x = 0.5 spanning y in [0, 1].
void write_level_model(const std::filesystem::path& path) {
    const std::array<yr::f32, 24> positions = {-1, 0, -1, -1, 0, 1, 1, 0, 1, 1, 0, -1,
                                               0.5f, 0, -1, 0.5f, 1, -1, 0.5f, 1, 1, 0.5f, 0, 1};
    const std::array<yr::u16, 18> indices = {0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7, 4, 6, 5, 4, 7, 6};
    std::vector<unsigned char> bytes(sizeof(positions) + sizeof(indices));
    std::memcpy(bytes.data(), positions.data(), sizeof(positions));
    std::memcpy(bytes.data() + sizeof(positions), indices.data(), sizeof(indices));
    write_text_file(path, R"({
  "asset": { "version": "2.0" },
  "buffers": [{ "byteLength": 132, "uri": "data:application/octet-stream;base64,)" + base64(bytes) + R"(" }],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0, "byteLength": 96 },
    { "buffer": 0, "byteOffset": 96, "byteLength": 12 },
    { "buffer": 0, "byteOffset": 108, "byteLength": 24 }
  ],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 8, "type": "VEC3", "min": [-1, 0, -1], "max": [1, 1, 1] },
    { "bufferView": 1, "componentType": 5123, "count": 6, "type": "SCALAR" },
    { "bufferView": 2, "componentType": 5123, "count": 12, "type": "SCALAR" }
  ],
  "materials": [
    { "name": "ground" },
    { "name": "leaves", "alphaMode": "MASK", "alphaCutoff": 0.5 }
  ],
  "meshes": [{ "primitives": [
    { "attributes": { "POSITION": 0 }, "indices": 1, "material": 0 },
    { "attributes": { "POSITION": 0 }, "indices": 2, "material": 1 }
  ] }],
  "nodes": [{ "mesh": 0 }],
  "scenes": [{ "nodes": [0] }]
})");
}

// Root (y = -1) > Level (scale 10 x 1 x 10): world ground spans x,z in [-10, 10] at y = -1 and the
// MASK wall stands at x = 5. Probe looks down -Z at Target.
constexpr std::string_view kScene = R"({
  "version": "1.0",
  "entities": [
    { "id": "Root", "components": { "Transform": { "position": [0, -1, 0] } } },
    { "id": "Level", "parent": "Root", "components": { "Transform": { "scale": [10, 1, 10] },
        "MeshRenderer": { "mesh": "level.gltf", "visible": true }, "Collider": { "shape": "mesh" } } },
    { "id": "Target", "components": { "Transform": { "position": [0, 0, -8] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true },
        "RigidBody": { "motion_type": "static" },
        "Collider": { "shape": "box", "half_extents": [0.5, 0.5, 0.5] } } },
    { "id": "Player", "components": { "Transform": { "position": [-3, -0.95, 0] },
        "CharacterController": {}, "ScriptComponent": { "module_path": "player.ts", "enabled": true } } },
    { "id": "Probe", "components": { "Transform": { "position": [0, 0, 0] },
        "ScriptComponent": { "module_path": "probe.ts", "enabled": true } } }
  ]
})";

std::filesystem::path write_level(const std::filesystem::path& dir) {
    write_level_model(dir / "level.gltf");
    write_text_file(dir / "player.ts", R"(
export function onUpdate(ctx: any, dt: number): void {
    ctx.moveCharacter([3, 0, 0]);
}
)");
    // Forward ray -> Target is highlighted; the side ray crosses only the MASK wall and must miss.
    write_text_file(dir / "probe.ts", R"(
export function onUpdate(ctx: any, dt: number): void {
    const fwd = ctx.raycast(ctx.getTransform().position, [0, 0, -1], 50);
    if (fwd.hit && fwd.entity) ctx.setHighlight(fwd.entity, true);
    const side = ctx.raycast([0, -0.5, 0], [1, 0, 0], 20);
    if (side.hit && side.entity) ctx.setHighlight(side.entity, true);
}
)");
    const auto scene = dir / "level.yun.scene.json";
    write_text_file(scene, kScene);
    return scene;
}

void init(yr::runtime::EngineRuntime& rt) {
    REQUIRE(rt.initialize({.headless = true,
                           .enable_rhi = false,
                           .enable_physics = true,
                           .enable_audio = false,
                           .enable_animation = false,
                           .enable_scripts = true,
                           .enable_particles = false,
                           .enable_hot_reload = false})
                .has_value());
}

flecs::entity lookup(yr::runtime::EngineRuntime& rt, const char* path) {
    const flecs::entity e = rt.world().raw().lookup(path);
    REQUIRE(e.is_valid());
    return e;
}

} // namespace

TEST_CASE("Runtime: character walks on a glTF mesh collider, through MASK foliage, and scripts query it",
          "[runtime][physics][mesh][character][script]") {
    TempDirGuard tmp;
    const auto scene = write_level(tmp.dir);

    yr::runtime::EngineRuntime rt;
    init(rt);
    REQUIRE(rt.load_scene_file(scene).has_value());
    REQUIRE(rt.step_simulation(180, 1.0f / 60.0f, 42).has_value()); // 3 s at 3 m/s

    // Supported by the parented, scaled mesh ground (unscaled it would end at x = 1 and the
    // character would fall); walked through the alpha-tested wall at x = 5.
    const flecs::entity player = lookup(rt, "Player");
    const auto& tr = player.get<yr::ecs::Transform>();
    INFO("player at " << tr.position[0] << ", " << tr.position[1]);
    CHECK(tr.position[0] > 5.5f);
    CHECK(tr.position[1] > -1.05f);
    CHECK(tr.position[1] < -0.9f);
    REQUIRE(player.has<yr::ecs::CharacterState>());
    CHECK(player.get<yr::ecs::CharacterState>().grounded);

    // ctx.raycast returned a scene id that ctx.setHighlight resolved; MASK primitives never hit.
    CHECK(lookup(rt, "Target").has<yr::ecs::Highlight>());
    CHECK_FALSE(lookup(rt, "Root::Level").has<yr::ecs::Highlight>());

    yr::physics::PhysicsWorld* pw = rt.physics_world();
    REQUIRE(pw != nullptr);
    const auto down = pw->raycast(yr::Vec3(8.0f, 5.0f, 8.0f), yr::Vec3(0.0f, -1.0f, 0.0f), 20.0f);
    REQUIRE(down.has_value());
    CHECK(down->user_data == lookup(rt, "Root::Level").id());
    CHECK(down->point.y == Catch::Approx(-1.0f).margin(1e-3f));
}

TEST_CASE("Runtime: scene patch and reload rebuild mesh colliders without leaking bodies",
          "[runtime][physics][mesh][reload]") {
    TempDirGuard tmp;
    const auto scene = write_level(tmp.dir);
    yr::runtime::EngineRuntime rt;
    init(rt);
    REQUIRE(rt.load_scene_file(scene).has_value());
    REQUIRE(rt.step_simulation(30, 1.0f / 60.0f, 7).has_value());
    const auto bodies = [&rt] { return rt.physics_world()->overlap_sphere(yr::Vec3(0.0f), 50.0f); };
    const auto level_hit = [&rt] {
        return rt.physics_world()->raycast(yr::Vec3(8.0f, 5.0f, 8.0f), yr::Vec3(0.0f, -1.0f, 0.0f), 20.0f);
    };
    CHECK(bodies().size() == 2u); // Level + Target (characters are not bodies)

    // Dropping the Level collider through scene.patch removes its body.
    REQUIRE(rt.patch_scene_atomic(R"([{"op":"remove","path":"/entities/1/components/Collider"}])").has_value());
    REQUIRE(rt.step_simulation(1, 1.0f / 60.0f, 7).has_value());
    CHECK_FALSE(level_hit().has_value());
    CHECK(bodies().size() == 1u);

    // Reloading twice rebuilds exactly one body per collider, owned by the new entities, and the
    // re-created character walks the rebuilt mesh ground again.
    for (int i = 0; i < 2; ++i) {
        REQUIRE(rt.load_scene_file(scene).has_value());
    }
    REQUIRE(rt.step_simulation(180, 1.0f / 60.0f, 7).has_value());
    const auto after = bodies();
    REQUIRE(after.size() == 2u);
    const yr::u64 level_id = lookup(rt, "Root::Level").id();
    const yr::u64 target_id = lookup(rt, "Target").id();
    CHECK(((after[0].user_data == level_id && after[1].user_data == target_id) ||
           (after[0].user_data == target_id && after[1].user_data == level_id)));
    REQUIRE(level_hit().has_value());
    CHECK(level_hit()->user_data == level_id);
    const auto& tr = lookup(rt, "Player").get<yr::ecs::Transform>();
    CHECK(tr.position[0] > 5.5f);
    CHECK(tr.position[1] > -1.05f);
}

TEST_CASE("Runtime: unbuildable colliders and characters warn and are skipped, the scene keeps running",
          "[runtime][physics][mesh][validation]") {
    TempDirGuard tmp;
    write_level(tmp.dir);
    // MASK-only model: no solid triangles at all.
    write_text_file(tmp.dir / "foliage.gltf", R"({
  "asset": { "version": "2.0" },
  "buffers": [{ "byteLength": 44,
    "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAABAAIAAAA=" }],
  "bufferViews": [{ "buffer": 0, "byteOffset": 0, "byteLength": 36 }, { "buffer": 0, "byteOffset": 36, "byteLength": 6 }],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0] },
    { "bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR" }
  ],
  "materials": [{ "alphaMode": "MASK" }],
  "meshes": [{ "primitives": [{ "attributes": { "POSITION": 0 }, "indices": 1, "material": 0 }] }],
  "nodes": [{ "mesh": 0 }],
  "scenes": [{ "nodes": [0] }]
})");
    std::string scene_text(kScene);
    scene_text.insert(scene_text.rfind(']'), R"(,
    { "id": "Foliage", "components": { "Transform": {}, "MeshRenderer": { "mesh": "foliage.gltf" },
        "Collider": { "shape": "mesh" } } },
    { "id": "Missing", "components": { "Transform": {}, "MeshRenderer": { "mesh": "missing.glb" },
        "Collider": { "shape": "mesh" } } },
    { "id": "NoRenderer", "components": { "Transform": {}, "Collider": { "shape": "convex" } } },
    { "id": "DynamicMesh", "components": { "Transform": {}, "MeshRenderer": { "mesh": "level.gltf" },
        "RigidBody": { "motion_type": "dynamic" }, "Collider": { "shape": "mesh" } } },
    { "id": "BadCharacter", "components": { "Transform": { "position": [0, 2, 3] },
        "CharacterController": { "coyote_time": -1.0, "radius": 1.0, "height": 1.0 } } }
  )");
    const auto scene = tmp.dir / "broken.yun.scene.json";
    write_text_file(scene, scene_text);

    yr::runtime::EngineRuntime rt;
    init(rt);
    REQUIRE(rt.load_scene_file(scene).has_value());
    REQUIRE(rt.step_simulation(180, 1.0f / 60.0f, 42).has_value());
    CHECK(rt.physics_world()->overlap_sphere(yr::Vec3(0.0f), 50.0f).size() == 2u); // Level + Target only
    CHECK(lookup(rt, "Player").get<yr::ecs::Transform>().position[0] > 5.5f);
    CHECK_FALSE(lookup(rt, "BadCharacter").has<yr::ecs::CharacterState>());
}

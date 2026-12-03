// ECR-U04/U05 script API: ctx.raycast / overlapSphere through a fake IScriptSceneQuery,
// character control through ECS components, render-only highlights and scene codec round trips.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/script/script_engine.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace {

struct TempDir {
    std::filesystem::path dir;
    explicit TempDir(std::string_view suffix) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() /
              ("yr_script_phys_" + std::string(suffix) + "_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

void write_file(const std::filesystem::path& path, std::string_view content) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
}

std::filesystem::path find_sdk_ts_dir() {
    std::filesystem::path dir = std::filesystem::current_path();
    std::error_code ec;
    for (int depth = 0; depth < 12 && !dir.empty(); ++depth) {
        const auto candidate = dir / "sdk" / "ts";
        if (std::filesystem::is_regular_file(candidate / "node_modules" / ".bin" / "tsc.cmd", ec)) {
            return candidate;
        }
        if (dir.parent_path() == dir) {
            break;
        }
        dir = dir.parent_path();
    }
    return {};
}

std::unique_ptr<yr::script::IScriptEngine> make_engine() {
    const auto sdk_dir = find_sdk_ts_dir();
    REQUIRE(!sdk_dir.empty());
    auto engine = yr::script::create_quickjs_script_engine(
        yr::script::ScriptEngineDesc{.ts_sdk_dir = sdk_dir, .enable_hot_reload = false});
    REQUIRE(engine.has_value());
    return std::move(*engine);
}

/// Records the last call and answers with canned results.
struct FakeQuery final : yr::script::IScriptSceneQuery {
    yr::script::ScriptRayHit hit{};
    std::vector<yr::u64> overlap;
    mutable yr::u32 last_mask = 0;
    mutable yr::u64 last_ignore = 0;
    mutable int calls = 0;

    yr::script::ScriptRayHit raycast(const std::array<yr::f32, 3>&, const std::array<yr::f32, 3>&, yr::f32,
                                      yr::u32 layer_mask, yr::u64 ignore_entity) const override {
        ++calls;
        last_mask = layer_mask;
        last_ignore = ignore_entity;
        return hit;
    }
    std::vector<yr::u64> overlap_sphere(const std::array<yr::f32, 3>&, yr::f32, yr::u32 layer_mask,
                                        yr::u64 ignore_entity) const override {
        ++calls;
        last_mask = layer_mask;
        last_ignore = ignore_entity;
        return overlap;
    }
};

} // namespace

TEST_CASE("Script: raycast and overlapSphere return scene ids through the host query",
          "[script][physics][ecr-u05]") {
    TempDir tmp("query");
    auto engine = make_engine();
    const auto ts = tmp.dir / "query.ts";
    write_file(ts, R"(
import type { ScriptContext } from "./yunreal";
export function onUpdate(ctx: ScriptContext, dt: number): void {
    let ok = 0;
    const hit = ctx.raycast([0, 1, 0], [0, 0, -1], 50);
    if (hit.hit && hit.entity === "parent::target" && hit.distance === 4 && hit.normal![2] === 1) ok |= 1;
    if (hit.entity !== undefined && ctx.findTransform(hit.entity) !== undefined) ok |= 2;
    if (ctx.overlapSphere([0, 0, 0], 3, 4).join(",") === "a,parent::target") ok |= 4;
    if (!ctx.raycast([0, 0, 0], [0, 0, -1], 0).hit) ok |= 8;       // maxDist <= 0: miss
    if (ctx.overlapSphere([0, 0, 0], -1).length === 0) ok |= 16;   // radius <= 0: empty
    let rejected = 0;
    try { ctx.raycast([NaN, 0, 0], [0, 0, -1], 10); } catch (e) { rejected += 1; }
    try { ctx.raycast([0, 0, 0] as any, "down" as any, 10); } catch (e) { rejected += 1; }
    try { ctx.raycast([0, 0, 0], [0, 0, -1], 10, -1); } catch (e) { rejected += 1; }
    try { ctx.overlapSphere([0, 0, 1e39], 1); } catch (e) { rejected += 1; }
    const tr = ctx.getTransform();
    tr.position = [ok, rejected, 0];
    ctx.setTransform(tr);
}
)");
    yr::ecs::World world;
    flecs::entity parent = world.create_entity("parent");
    parent.set<yr::ecs::Transform>({});
    flecs::entity target = world.create_entity("target", parent);
    target.set<yr::ecs::Transform>({});
    flecs::entity a = world.create_entity("a");
    a.set<yr::ecs::Transform>({});
    flecs::entity caller = world.create_entity("caller");
    caller.set<yr::ecs::Transform>({});

    FakeQuery fake;
    fake.hit = {.hit = true, .entity_id = target.id(), .point = {0, 1, -4}, .normal = {0, 0, 1}, .distance = 4.0f};
    fake.overlap = {target.id(), a.id(), a.id()}; // unsorted with a duplicate
    engine->set_scene_query(&fake);
    REQUIRE(engine->attach_entity_script(world, caller, ts).has_value());
    REQUIRE(engine->step_update(world, 0.016f).has_value());

    const auto& p = caller.get<yr::ecs::Transform>().position;
    CHECK(p[0] == Catch::Approx(31.0f)); // all five checks
    CHECK(p[1] == Catch::Approx(4.0f));  // all four rejected
    CHECK(fake.last_ignore == caller.id()); // the caller is excluded from its own queries
    CHECK(fake.last_mask == 4u);
    CHECK(fake.calls == 2);                 // invalid/empty calls never reach the host

    // Without a provider queries miss instead of failing.
    engine->set_scene_query(nullptr);
    REQUIRE(engine->step_update(world, 0.016f).has_value());
    CHECK(caller.get<yr::ecs::Transform>().position[0] == Catch::Approx(24.0f)); // only 8 | 16
}

TEST_CASE("Script: character control and highlights write transient ECS components",
          "[script][physics][ecr-u04][ecr-u05]") {
    TempDir tmp("character");
    auto engine = make_engine();
    const auto ts = tmp.dir / "walker.ts";
    write_file(ts, R"(
import type { ScriptContext } from "./yunreal";
export function onUpdate(ctx: ScriptContext, dt: number): void {
    const s = ctx.getCharacterState();
    ctx.moveCharacter([2, 5, 3], { jump: 4 });
    ctx.setCharacterEnabled(false);
    ctx.setHighlight("lamp", true, { color: [0, 1, 0], intensity: 2 });
    ctx.setHighlight("lamp2", false);
    ctx.setHighlight("ghost", true); // unknown id: ignored
    ctx.setHighlight("lamp3", true, { color: [1e30, 5, 0], intensity: 1e30 }); // clamped, not Inf
    let rejected = 0;
    try { ctx.moveCharacter([NaN, 0, 0]); } catch (e) { rejected += 1; }
    try { ctx.moveCharacter([1, 0, 0], { jump: -1 }); } catch (e) { rejected += 1; }
    try { ctx.setHighlight("lamp", true, { intensity: -1 }); } catch (e) { rejected += 1; }
    try { ctx.setHighlight("lamp", true, { color: [NaN, 0, 0] }); } catch (e) { rejected += 1; }
    const tr = ctx.getTransform();
    tr.scale = [s !== undefined && s.grounded ? 1 : 0, s !== undefined ? s.velocity[1] : -1, rejected];
    ctx.setTransform(tr);
}
)");
    const auto plain_ts = tmp.dir / "plain.ts";
    write_file(plain_ts, R"(
import type { ScriptContext } from "./yunreal";
export function onUpdate(ctx: ScriptContext, dt: number): void {
    ctx.moveCharacter([1, 0, 0]); // no CharacterController: ignored
    const tr = ctx.getTransform();
    tr.position[0] = ctx.getCharacterState() === undefined ? 1 : 0;
    ctx.setTransform(tr);
}
)");
    yr::ecs::World world;
    flecs::entity player = world.create_entity("player");
    player.set<yr::ecs::Transform>({});
    player.set<yr::ecs::CharacterController>({});
    player.set<yr::ecs::CharacterState>({.grounded = true, .velocity = {1.0f, 2.0f, 3.0f}});
    flecs::entity lamp = world.create_entity("lamp");
    lamp.set<yr::ecs::Transform>({});
    lamp.set<yr::ecs::MeshRenderer>({.mesh = "procedural://cube"});
    flecs::entity lamp2 = world.create_entity("lamp2");
    lamp2.set<yr::ecs::Transform>({});
    lamp2.set<yr::ecs::MeshRenderer>({.mesh = "procedural://cube"});
    lamp2.set<yr::ecs::Highlight>({});
    flecs::entity lamp3 = world.create_entity("lamp3");
    lamp3.set<yr::ecs::Transform>({});
    lamp3.set<yr::ecs::MeshRenderer>({.mesh = "procedural://cube"});
    flecs::entity plain = world.create_entity("plain");
    plain.set<yr::ecs::Transform>({});

    REQUIRE(engine->attach_entity_script(world, player, ts).has_value());
    REQUIRE(engine->attach_entity_script(world, plain, plain_ts).has_value());
    REQUIRE(engine->step_update(world, 0.016f).has_value());

    const auto& sc = player.get<yr::ecs::Transform>().scale;
    CHECK(sc[0] == Catch::Approx(1.0f)); // grounded state read back
    CHECK(sc[1] == Catch::Approx(2.0f));
    CHECK(sc[2] == Catch::Approx(4.0f)); // all four rejected
    REQUIRE(player.has<yr::ecs::CharacterInput>());
    const auto& in = player.get<yr::ecs::CharacterInput>();
    CHECK(in.velocity[0] == Catch::Approx(2.0f));
    CHECK(in.velocity[1] == Catch::Approx(0.0f)); // vertical input is ignored
    CHECK(in.velocity[2] == Catch::Approx(3.0f));
    CHECK(in.jump_speed == Catch::Approx(4.0f));
    CHECK_FALSE(player.get<yr::ecs::CharacterController>().enabled);
    REQUIRE(lamp.has<yr::ecs::Highlight>());
    CHECK(lamp.get<yr::ecs::Highlight>().color[1] == Catch::Approx(1.0f));
    CHECK(lamp.get<yr::ecs::Highlight>().intensity == Catch::Approx(2.0f));
    CHECK_FALSE(lamp2.has<yr::ecs::Highlight>());
    REQUIRE(lamp3.has<yr::ecs::Highlight>());
    CHECK(lamp3.get<yr::ecs::Highlight>().color[0] == 10.0f);
    CHECK(lamp3.get<yr::ecs::Highlight>().color[1] == 5.0f);
    CHECK(lamp3.get<yr::ecs::Highlight>().intensity == 100.0f);
    CHECK(plain.get<yr::ecs::Transform>().position[0] == Catch::Approx(1.0f));
    CHECK_FALSE(plain.has<yr::ecs::CharacterInput>());

    // Transient components never reach the saved scene; the controller does.
    const auto saved = yr::ecs::save_scene_json(world);
    REQUIRE(saved.has_value());
    CHECK(saved->find("CharacterController") != std::string::npos);
    CHECK(saved->find("CharacterInput") == std::string::npos);
    CHECK(saved->find("CharacterState") == std::string::npos);
    CHECK(saved->find("Highlight") == std::string::npos);
    CHECK(saved->find("jump_speed") == std::string::npos);
}

TEST_CASE("Scene codec round-trips CharacterController and Collider.layer", "[scene][physics][codec]") {
    constexpr std::string_view kScene = R"({
  "version": "1.0",
  "entities": [
    { "id": "cam", "components": { "Transform": { "position": [0, 1.72, 0] },
        "CharacterController": { "eye_height": 1.72, "step_height": 0.25, "enabled": false } } },
    { "id": "rocks", "components": { "Transform": {}, "MeshRenderer": { "mesh": "rocks.glb" },
        "Collider": { "shape": "mesh", "layer": 6 } } },
    { "id": "legacy", "components": { "Transform": {}, "RigidBody": { "motion_type": "static" },
        "Collider": { "shape": "box" } } }
  ]
})";
    yr::ecs::World world;
    REQUIRE(yr::ecs::load_scene_json(world, kScene).has_value());
    const auto saved = yr::ecs::save_scene_json(world);
    REQUIRE(saved.has_value());
    yr::ecs::World again;
    REQUIRE(yr::ecs::load_scene_json(again, *saved).has_value());

    const flecs::entity cam = again.raw().lookup("cam");
    REQUIRE(cam.has<yr::ecs::CharacterController>());
    const auto& cc = cam.get<yr::ecs::CharacterController>();
    CHECK(cc.eye_height == Catch::Approx(1.72f));
    CHECK(cc.step_height == Catch::Approx(0.25f));
    CHECK(cc.max_slope_deg == Catch::Approx(35.0f)); // default kept
    CHECK_FALSE(cc.enabled);
    CHECK(again.raw().lookup("rocks").get<yr::ecs::Collider>().shape == "mesh");
    CHECK(again.raw().lookup("rocks").get<yr::ecs::Collider>().layer == 6u);
    CHECK(again.raw().lookup("legacy").get<yr::ecs::Collider>().layer == 1u); // default for old scenes
}

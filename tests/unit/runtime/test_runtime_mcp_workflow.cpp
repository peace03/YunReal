#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/runtime/engine_runtime.hpp"
#include "yunreal/runtime/playtest_runner.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <glaze/glaze.hpp>
#include <string>

namespace {

namespace fs = std::filesystem;

std::string rpc_call(yr::ai_bridge::IMcpToolRegistry& reg,
                     std::string_view tool,
                     std::string_view args_json) {
    return yr::ai_bridge::handle_json_rpc_message(
        reg,
        R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":")" + std::string(tool) +
            R"(","arguments":)" + std::string(args_json) + "}}");
}

bool ok(const std::string& resp) {
    return resp.find(R"("isError":false)") != std::string::npos;
}

fs::path find_arena_scene() {
    const fs::path rel = "samples/03_vertical_slice/scenes/arena.yun.scene.json";
    for (auto cur = fs::current_path();; cur = cur.parent_path()) {
        if (fs::exists(cur / rel)) {
            return (cur / rel).lexically_normal();
        }
        if (cur == cur.parent_path()) {
            return rel;
        }
    }
}

float crate_y(yr::ai_bridge::IMcpToolRegistry& reg) {
    auto inspected = reg.invoke("scene.inspect", "{}");
    REQUIRE(inspected.has_value());
    yr::ecs::SceneDocument doc{};
    REQUIRE_FALSE(glz::read<glz::opts{.error_on_unknown_keys = false}>(doc, *inspected));
    for (const auto& e : doc.entities) {
        if (e.id == "crate") {
            return e.components->transform->position[1];
        }
    }
    FAIL("crate entity missing");
    return 0.0f;
}

} // namespace

TEST_CASE("MCP: checkpoint -> place_grounded -> rollback restores the live scene",
          "[runtime][mcp][workflow]") {
    const fs::path dir = fs::temp_directory_path() /
                         ("yr_mcp_wf_" + std::to_string(std::chrono::steady_clock::now()
                                                            .time_since_epoch()
                                                            .count()));
    fs::create_directories(dir);
    {
        std::ofstream(dir / "wf.yun.scene.json") << R"({
  "version": "1.0",
  "entities": [
    { "id": "floor", "components": { "Transform": { "position": [0.0, -0.5, 0.0], "scale": [10.0, 1.0, 10.0] } } },
    { "id": "crate", "components": { "Transform": { "position": [0.0, 5.0, 0.0] } } }
  ]
})";
    }

    yr::runtime::EngineRuntime rt;
    REQUIRE(rt.initialize({.headless = true,
                           .enable_rhi = false,
                           .enable_audio = false,
                           .enable_hot_reload = false})
                .has_value());
    REQUIRE(rt.load_scene_file(dir / "wf.yun.scene.json").has_value());
    auto& reg = rt.mcp_registry();

    std::vector<std::string> events;
    rt.set_live_sync_callback(
        [&events](std::string_view name, std::string_view) { events.emplace_back(name); });

    CHECK_THAT(crate_y(reg), Catch::Matchers::WithinAbs(5.0, 1e-4));

    const auto cp = rpc_call(reg, "scene.checkpoint", R"({"label":"before"})");
    REQUIRE(ok(cp));
    CHECK(cp.find("cp_") != std::string::npos);

    const auto placed =
        rpc_call(reg, "scene.place_grounded", R"({"entity_id":"crate","x":2.0,"z":2.0})");
    REQUIRE(ok(placed));
    CHECK_THAT(crate_y(reg), Catch::Matchers::WithinAbs(0.5, 1e-4));

    const auto scattered = rpc_call(
        reg, "scene.scatter_grounded",
        R"({"id_prefix":"rock","count":3,"min_x":-4,"max_x":4,"min_z":-4,"max_z":4,"min_spacing":1.5})");
    REQUIRE(ok(scattered));
    CHECK(scattered.find("rock_2") != std::string::npos);

    const auto back = rpc_call(reg, "scene.rollback", "{}");
    REQUIRE(ok(back));
    CHECK_THAT(crate_y(reg), Catch::Matchers::WithinAbs(5.0, 1e-4));
    CHECK(reg.invoke("scene.inspect", "{}")->find("rock_0") == std::string::npos);

    CHECK(events == std::vector<std::string>{"scene.place_grounded", "scene.scatter_grounded",
                                             "scene.rollback"});

    CHECK_FALSE(ok(rpc_call(reg, "scene.rollback", R"({"id":"cp_missing"})")));
    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST_CASE("MCP: sim.playtest returns a report and guards replay_path",
          "[runtime][mcp][workflow][security]") {
    const fs::path root = fs::temp_directory_path() /
                          ("yr_mcp_pt_" + std::to_string(std::chrono::steady_clock::now()
                                                             .time_since_epoch()
                                                             .count()));
    fs::create_directories(root);

    yr::runtime::EngineRuntime rt;
    REQUIRE(rt.initialize({.headless = true,
                           .enable_rhi = false,
                           .enable_audio = false,
                           .enable_hot_reload = false,
                           .allowed_path_roots = {root}})
                .has_value());
    REQUIRE(rt.load_scene_file(find_arena_scene()).has_value());
    auto& reg = rt.mcp_registry();

    const auto inline_run = rpc_call(
        reg, "sim.playtest",
        R"({"max_steps":30,"tracked_entity_id":"hero_drone","replay":{"events":[{"step":0,"keys_down":["w"]}]}})");
    REQUIRE(ok(inline_run));
    CHECK(inline_run.find("completed_steps") != std::string::npos);
    CHECK(inline_run.find("physics_state_hash") != std::string::npos);

    const fs::path replay_file = root / "r.yun.replay.json";
    REQUIRE(yr::runtime::save_replay_file(
                replay_file, {.events = {{.step = 0, .keys_down = {"w"}}}})
                .has_value());
    std::string inside_path;
    REQUIRE_FALSE(glz::write_json(replay_file.generic_string(), inside_path));
    CHECK(ok(rpc_call(reg, "sim.playtest",
                      R"({"max_steps":10,"tracked_entity_id":"hero_drone","replay_path":)" +
                          inside_path + "}")));

    const auto outside = rpc_call(
        reg, "sim.playtest",
        R"({"max_steps":10,"tracked_entity_id":"hero_drone","replay_path":"../../escape.json"})");
    CHECK_FALSE(ok(outside));
    CHECK(outside.find("allowed roots") != std::string::npos);

    std::error_code ec;
    fs::remove_all(root, ec);
}

TEST_CASE("MCP: failed scene.rollback keeps the checkpoint stack intact",
          "[runtime][mcp][workflow]") {
    const fs::path dir = fs::temp_directory_path() /
                         ("yr_mcp_rb_" + std::to_string(std::chrono::steady_clock::now()
                                                            .time_since_epoch()
                                                            .count()));
    fs::create_directories(dir);
    const auto write_script = [&](const char* body) { std::ofstream(dir / "s.ts") << body; };
    write_script("export function onUpdate(ctx: any, dt: number): void {}\n");
    std::ofstream(dir / "rb.yun.scene.json") << R"({
  "version": "1.0",
  "entities": [{ "id": "crate", "components": {
    "Transform": { "position": [0.0, 1.0, 0.0] },
    "ScriptComponent": { "module_path": "s.ts", "enabled": true } } }]
})";

    yr::runtime::EngineRuntime rt;
    REQUIRE(rt.initialize({.headless = true,
                           .enable_rhi = false,
                           .enable_audio = false,
                           .enable_hot_reload = false})
                .has_value());
    REQUIRE(rt.load_scene_file(dir / "rb.yun.scene.json").has_value());
    auto& reg = rt.mcp_registry();

    REQUIRE(ok(rpc_call(reg, "scene.checkpoint", R"({"label":"a"})")));
    REQUIRE(ok(rpc_call(reg, "scene.checkpoint", R"({"label":"b"})")));

    // Breaking the script makes re-activating any snapshot fail after the stack was truncated.
    write_script("export function onUpdate(ctx: any, dt: number { {{\n");
    CHECK_FALSE(ok(rpc_call(reg, "scene.rollback", R"({"id":"cp_1"})")));

    // Both checkpoints survive: cp_2 was not dropped by the failed rollback.
    write_script("export function onUpdate(ctx: any, dt: number): void {}\n");
    const auto listed = rpc_call(reg, "scene.checkpoint", R"({"label":"c"})");
    REQUIRE(ok(listed));
    CHECK(listed.find("cp_1") != std::string::npos);
    CHECK(listed.find("cp_2") != std::string::npos);
    CHECK(listed.find("cp_3") != std::string::npos);

    std::error_code ec;
    fs::remove_all(dir, ec);
}

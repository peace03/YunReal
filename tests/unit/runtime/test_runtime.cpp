#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <glaze/glaze.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct TempDirGuard {
    std::filesystem::path dir;
    explicit TempDirGuard(std::string_view tag) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() /
              ("yr_runtime_test_" + std::string(tag) + "_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

void write_text_file(const std::filesystem::path& path, std::string_view text) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::out | std::ios::trunc | std::ios::binary);
    REQUIRE(out.is_open());
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    REQUIRE(out.good());
}

std::string to_utf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::string json_str(std::string_view s) {
    std::string encoded;
    REQUIRE_FALSE(glz::write_json(s, encoded));
    return encoded;
}

std::filesystem::path write_test_scene(const std::filesystem::path& dir) {
    const auto script_path = dir / "mover.ts";
    write_text_file(script_path, R"(
export function onInit(ctx: any): void {
    const tr = ctx.getTransform();
    tr.position[0] = 1.0;
    ctx.setTransform(tr);
}
export function onUpdate(ctx: any, dt: number): void {
    const tr = ctx.getTransform();
    tr.position[0] += 2.0 * dt;
    ctx.setTransform(tr);
}
)");

    const auto scene_path = dir / "runtime_test.yun.scene.json";
    write_text_file(scene_path, R"({
  "version": "1.0",
  "settings": {
    "fixed_dt": 0.016666668,
    "seed": 42,
    "gravity": [0.0, -9.81, 0.0]
  },
  "entities": [
    {
      "id": "MainCamera",
      "components": {
        "Transform": { "position": [0.0, 2.0, 6.0], "rotation_euler_deg": [-10.0, 0.0, 0.0] },
        "Camera": { "fov_deg": 55.0, "near_plane": 0.1, "far_plane": 200.0, "primary": true },
        "AudioListener": { "active": true }
      }
    },
    {
      "id": "Sun",
      "components": {
        "Transform": { "rotation_euler_deg": [-45.0, 30.0, 0.0] },
        "DirectionalLight": { "color": [1.0, 0.96, 0.9], "intensity_lux": 95000.0, "cast_shadows": true },
        "SkyAtmosphere": { "sun_intensity": 20.0 },
        "PostProcessVolume": { "bloom_enabled": true, "taa_enabled": true, "volumetric_fog_enabled": true }
      }
    },
    {
      "id": "Floor",
      "components": {
        "Transform": { "position": [0.0, -0.5, 0.0], "scale": [20.0, 1.0, 20.0] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true },
        "RigidBody": { "motion_type": "static" },
        "Collider": { "shape": "box", "half_extents": [10.0, 0.5, 10.0] }
      }
    },
    {
      "id": "FallingBall",
      "components": {
        "Transform": { "position": [0.0, 4.0, 0.0] },
        "MeshRenderer": { "mesh": "procedural://uv_sphere", "visible": true },
        "RigidBody": { "motion_type": "dynamic", "mass": 1.0 },
        "Collider": { "shape": "sphere", "radius": 0.5 },
        "AudioSource": { "clip": "tone:440", "looping": true }
      }
    },
    {
      "id": "ScriptedOrb",
      "components": {
        "Transform": { "position": [0.0, 1.5, 0.0] },
        "MeshRenderer": { "mesh": "procedural://uv_sphere", "visible": true },
        "ScriptComponent": { "module_path": "mover.ts", "enabled": true },
        "AnimationPlayer": { "clip": "idle", "playing": true, "looping": true },
        "ParticleEmitter": { "rate_per_sec": 50.0, "enabled": true }
      }
    }
  ]
})");
    return scene_path;
}

} // namespace

TEST_CASE("Runtime: deterministic simulation stepping and physics hash", "[runtime][sim]") {
    TempDirGuard tmp("det");
    const auto scene_path = write_test_scene(tmp.dir);

    auto run_once = [&](yr::runtime::SimStepResult& out_step) {
        yr::runtime::EngineRuntime rt;
        auto init_res = rt.initialize({
            .headless = true,
            .enable_rhi = false,
            .enable_physics = true,
            .enable_audio = true,
            .enable_animation = true,
            .enable_scripts = true,
            .width = 128,
            .height = 128,
        });
        REQUIRE(init_res.has_value());
        REQUIRE(rt.load_scene_file(scene_path).has_value());
        auto step_res = rt.step_simulation(20, 1.0f / 60.0f, 42);
        REQUIRE(step_res.has_value());
        out_step = std::move(*step_res);
    };

    yr::runtime::SimStepResult run_a{};
    yr::runtime::SimStepResult run_b{};
    run_once(run_a);
    run_once(run_b);

    REQUIRE(run_a.steps == 20u);
    REQUIRE(run_a.physics_state_hash != 0u);
    REQUIRE(run_a.physics_state_hash == run_b.physics_state_hash);
    REQUIRE(run_a.diffs.size() == run_b.diffs.size());
    REQUIRE_FALSE(run_a.diffs.empty());

    bool found_ball = false;
    bool found_orb = false;
    for (const auto& d : run_a.diffs) {
        if (d.entity == "FallingBall") {
            found_ball = true;
            CHECK(d.position[1] < d.prev_position[1] - 0.1f);
        }
        if (d.entity == "ScriptedOrb") {
            found_orb = true;
            CHECK(d.position[0] > d.prev_position[0] + 0.5f);
        }
    }
    CHECK(found_ball);
    CHECK(found_orb);
}

TEST_CASE("Runtime: EngineRuntime GPU frame + all 9 canonical MCP tools", "[runtime][mcp][gpu]") {
    TempDirGuard tmp("mcp9");
    const auto scene_path = write_test_scene(tmp.dir);
    const auto out_dir = tmp.dir / "aov_out";

    yr::runtime::EngineRuntime runtime;
    auto init_res = runtime.initialize({
        .headless = true,
        .enable_validation = true,
        .enable_rhi = true,
        .enable_physics = true,
        .enable_audio = true,
        .enable_animation = true,
        .enable_scripts = true,
        .enable_particles = true,
        .width = 128,
        .height = 128,
    });
    if (!init_res) {
        SKIP("Headless Vulkan runtime unavailable: " << init_res.error().message);
    }

    std::vector<std::string> sync_events;
    runtime.set_live_sync_callback(
        [&](std::string_view event_name, std::string_view /*payload*/) {
            sync_events.emplace_back(event_name);
        });

    auto& reg = runtime.mcp_registry();

    // 0. tools/list must expose all 9 canonical MCP tools
    {
        const std::string list_resp = yr::ai_bridge::handle_json_rpc_message(
            reg, R"({"jsonrpc":"2.0","id":1,"method":"tools/list"})");
        const std::array<std::string_view, 9> expected_tools = {
            "scene.load",
            "scene.inspect",
            "scene.patch",
            "render.capture_aov",
            "render.profile_frame",
            "render.compare_golden",
            "shader.recompile",
            "script.reload",
            "sim.step",
        };
        for (const auto tool_name : expected_tools) {
            INFO("Checking MCP tool: " << tool_name);
            REQUIRE(list_resp.find(tool_name) != std::string::npos);
        }
    }

    // 1. scene.load
    {
        const std::string req =
            R"({"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"scene.load","arguments":{"scene_path":)" +
            json_str(to_utf8(scene_path)) + "}}}";
        const std::string resp = yr::ai_bridge::handle_json_rpc_message(reg, req);
        REQUIRE(resp.find(R"("isError":false)") != std::string::npos);
        REQUIRE(resp.find("entity_count") != std::string::npos);
    }

    // 2. scene.inspect
    {
        const std::string resp = yr::ai_bridge::handle_json_rpc_message(
            reg,
            R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"scene.inspect","arguments":{"query":"FallingBall"}}})");
        REQUIRE(resp.find(R"("isError":false)") != std::string::npos);
        REQUIRE(resp.find("FallingBall") != std::string::npos);
    }

    // 3. scene.patch (live atomic world patch without scene_json/scene_path)
    {
        const std::string resp = yr::ai_bridge::handle_json_rpc_message(
            reg,
            R"({"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"scene.patch","arguments":{"atomic":true,"patch":[{"op":"add","path":"/entities/-","value":{"id":"PatchedProp","components":{"Transform":{"position":[2.0,1.0,0.0]}}}}]}}})");
        REQUIRE(resp.find(R"("isError":false)") != std::string::npos);
        REQUIRE(resp.find("PatchedProp") != std::string::npos);
    }

    // 4. render_frame + render.capture_aov
    {
        auto frame_res = runtime.render_frame();
        REQUIRE(frame_res.has_value());
        CHECK(frame_res->width == 128u);
        CHECK(frame_res->height == 128u);
        CHECK(frame_res->active_passes >= 5u);
        CHECK(frame_res->validation_errors == 0u);
        CHECK(runtime.last_lit_texture().is_valid());

        const std::string req =
            R"({"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"render.capture_aov","arguments":{"width":128,"height":128,"aovs":["lit","albedo"],"output_dir":)" +
            json_str(to_utf8(out_dir)) + "}}}";
        const std::string resp = yr::ai_bridge::handle_json_rpc_message(reg, req);
        REQUIRE(resp.find(R"("isError":false)") != std::string::npos);
        REQUIRE(std::filesystem::is_regular_file(out_dir / "lit.png"));
        REQUIRE(std::filesystem::is_regular_file(out_dir / "albedo.png"));

        // Regression: a capture at another size must not leave the live render size changed.
        const std::string small_req =
            R"({"jsonrpc":"2.0","id":51,"method":"tools/call","params":{"name":"render.capture_aov","arguments":{"width":64,"height":32,"aovs":["lit"],"output_dir":)" +
            json_str(to_utf8(out_dir / "small")) + "}}}";
        REQUIRE(yr::ai_bridge::handle_json_rpc_message(reg, small_req).find(R"("isError":false)") !=
                std::string::npos);
        CHECK(runtime.config().width == 128u);
        CHECK(runtime.config().height == 128u);
        auto after_res = runtime.render_frame();
        REQUIRE(after_res.has_value());
        CHECK(after_res->width == 128u);
        CHECK(after_res->height == 128u);

        // Oversized capture requests are rejected instead of allocating huge GPU targets.
        const std::string huge_req =
            R"({"jsonrpc":"2.0","id":52,"method":"tools/call","params":{"name":"render.capture_aov","arguments":{"width":100000,"height":64,"aovs":["lit"],"output_dir":)" +
            json_str(to_utf8(out_dir / "huge")) + "}}}";
        CHECK(yr::ai_bridge::handle_json_rpc_message(reg, huge_req).find(R"("isError":true)") !=
              std::string::npos);
    }

    // 5. render.profile_frame
    {
        const std::string resp = yr::ai_bridge::handle_json_rpc_message(
            reg,
            R"({"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"render.profile_frame","arguments":{"frames":1}}})");
        REQUIRE(resp.find(R"("isError":false)") != std::string::npos);
        REQUIRE(resp.find("validation_errors") != std::string::npos);
    }

    // 6. render.compare_golden
    {
        const std::string lit_png = json_str(to_utf8(out_dir / "lit.png"));
        const std::string req =
            R"({"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":"render.compare_golden","arguments":{"candidate_path":)" +
            lit_png + R"(,"golden_path":)" + lit_png +
            R"(,"ssim_threshold":0.99,"flip_threshold":0.01}}})";
        const std::string resp = yr::ai_bridge::handle_json_rpc_message(reg, req);
        REQUIRE(resp.find(R"("isError":false)") != std::string::npos);
        REQUIRE(resp.find(R"(\"passed\":true)") != std::string::npos);
    }

    // 7. shader.recompile
    {
        const std::string resp = yr::ai_bridge::handle_json_rpc_message(
            reg,
            R"({"jsonrpc":"2.0","id":8,"method":"tools/call","params":{"name":"shader.recompile","arguments":{"shader_path":"shaders/passes/pbr_forward.slang"}}})");
        REQUIRE(resp.find(R"("isError":false)") != std::string::npos);
        REQUIRE(resp.find(R"(\"ok\":true)") != std::string::npos);
    }

    // 8. script.reload
    {
        const std::string resp = yr::ai_bridge::handle_json_rpc_message(
            reg,
            R"({"jsonrpc":"2.0","id":9,"method":"tools/call","params":{"name":"script.reload","arguments":{"module_path":"all"}}})");
        REQUIRE(resp.find(R"("isError":false)") != std::string::npos);
        REQUIRE(resp.find("reloaded_count") != std::string::npos);
    }

    // 9. sim.step
    {
        const std::string resp = yr::ai_bridge::handle_json_rpc_message(
            reg,
            R"({"jsonrpc":"2.0","id":10,"method":"tools/call","params":{"name":"sim.step","arguments":{"steps":10,"fixed_dt":0.016666668,"seed":42}}})");
        REQUIRE(resp.find(R"("isError":false)") != std::string::npos);
        REQUIRE(resp.find("physics_state_hash") != std::string::npos);
        REQUIRE(resp.find("FallingBall") != std::string::npos);
    }

    // Verify live sync callback fired for mutating MCP operations
    CHECK(sync_events.size() >= 5u);

    REQUIRE(runtime.rhi_device() != nullptr);
    REQUIRE(runtime.rhi_device()->validation_error_count() == 0u);
    runtime.shutdown();
}

TEST_CASE("Runtime: parent-relative script resolution and clean scene switching",
          "[runtime][scene][script][regression]") {
    TempDirGuard tmp("switch");

    // Layout matching samples/03_vertical_slice: scenes/*.yun.scene.json + scripts/*.ts
    const auto script_a = tmp.dir / "scripts" / "controller_a.ts";
    write_text_file(script_a, R"(
export function onInit(ctx: any): void {
    const tr = ctx.getTransform();
    tr.position[0] = 3.0;
    ctx.setTransform(tr);
}
export function onUpdate(ctx: any, dt: number): void {
    const tr = ctx.getTransform();
    tr.position[0] += 4.0 * dt;
    ctx.setTransform(tr);
}
)");

    const auto scene_a = tmp.dir / "scenes" / "arena_a.yun.scene.json";
    write_text_file(scene_a, R"({
  "version": "1.0",
  "entities": [
    {
      "id": "SceneA_Hero",
      "components": {
        "Transform": { "position": [0.0, 1.0, 0.0] },
        "ScriptComponent": { "module_path": "scripts/controller_a.ts", "enabled": true }
      }
    },
    {
      "id": "SceneA_Static",
      "components": {
        "Transform": { "position": [5.0, 0.0, 0.0] }
      }
    }
  ]
})");

    const auto broken_scene = tmp.dir / "scenes" / "broken.yun.scene.json";
    write_text_file(broken_scene, "{ NOT VALID JSON");

    const auto scene_b = tmp.dir / "scenes" / "arena_b.yun.scene.json";
    write_text_file(scene_b, R"({
  "version": "1.0",
  "entities": [
    {
      "id": "SceneB_Prop",
      "components": {
        "Transform": { "position": [-2.0, 0.5, 0.0] }
      }
    }
  ]
})");

    yr::runtime::EngineRuntime rt;
    REQUIRE(rt.initialize({
                  .headless = true,
                  .enable_rhi = false,
                  .enable_physics = true,
                  .enable_audio = false,
                  .enable_animation = false,
                  .enable_scripts = true,
                  .width = 64,
                  .height = 64,
              })
                .has_value());

    // 1. Load Scene A from scenes/ and verify scripts/controller_a.ts resolved via parent dir
    REQUIRE(rt.load_scene_file(scene_a).has_value());
    const auto hero_a = rt.world().raw().lookup("SceneA_Hero");
    REQUIRE(hero_a.is_valid());
    CHECK(hero_a.get<yr::ecs::Transform>().position[0] == Catch::Approx(3.0f));

    auto step_a = rt.step_simulation(5, 0.1f, 42);
    REQUIRE(step_a.has_value());
    CHECK(hero_a.get<yr::ecs::Transform>().position[0] > 4.5f);

    // Explicit parent-relative script reload succeeds
    auto reload_res = rt.reload_scripts("scripts/controller_a.ts");
    REQUIRE(reload_res.has_value());
    CHECK(reload_res->ok);
    CHECK(reload_res->reloaded_count == 1u);

    // 2. Failed scene load preserves Scene A untouched
    REQUIRE_FALSE(rt.load_scene_file(broken_scene).has_value());
    CHECK(rt.world().raw().lookup("SceneA_Hero").is_valid());
    CHECK(rt.world().raw().lookup("SceneA_Static").is_valid());

    // 3. Loading Scene B cleanly destroys Scene A entities & script bindings
    REQUIRE(rt.load_scene_file(scene_b).has_value());
    CHECK_FALSE(rt.world().raw().lookup("SceneA_Hero").is_valid());
    CHECK_FALSE(rt.world().raw().lookup("SceneA_Static").is_valid());
    CHECK(rt.world().raw().lookup("SceneB_Prop").is_valid());

    // Stepping Scene B succeeds without stale Scene A script callbacks
    auto step_b = rt.step_simulation(3, 1.0f / 60.0f, 42);
    REQUIRE(step_b.has_value());
    CHECK(step_b->diffs.empty());

    const std::string insp = yr::ai_bridge::handle_json_rpc_message(
        rt.mcp_registry(),
        R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"scene.inspect","arguments":{}}})");
    CHECK(insp.find("SceneB_Prop") != std::string::npos);
    CHECK(insp.find("SceneA_Hero") == std::string::npos);
    CHECK(insp.find("SceneA_Static") == std::string::npos);
}

TEST_CASE("Runtime: scripts keep running after scene.patch, and step count is bounded",
          "[runtime][scene][script][regression]") {
    TempDirGuard tmp("patch_scripts");
    const auto scene_path = write_test_scene(tmp.dir);

    yr::runtime::EngineRuntime rt;
    REQUIRE(rt.initialize({
                              .headless = true,
                              .enable_rhi = false,
                              .enable_physics = true,
                              .enable_audio = true,
                              .enable_animation = true,
                              .enable_scripts = true,
                              .width = 128,
                              .height = 128,
                          })
                .has_value());
    REQUIRE(rt.load_scene_file(scene_path).has_value());
    REQUIRE(rt.step_simulation(5, 1.0f / 60.0f, 42).has_value());

    // scene.patch recreates every user entity; scripts used to silently stop afterwards.
    REQUIRE(rt.patch_scene_atomic(
                  R"([{"op":"add","path":"/entities/-","value":{"id":"PatchedProp","components":{"Transform":{"position":[2.0,1.0,0.0]}}}}])")
                .has_value());

    auto step_res = rt.step_simulation(30, 1.0f / 60.0f, 42);
    REQUIRE(step_res.has_value());
    bool orb_moved = false;
    for (const auto& d : step_res->diffs) {
        if (d.entity == "ScriptedOrb") {
            orb_moved = d.position[0] > d.prev_position[0] + 0.5f;
        }
    }
    CHECK(orb_moved);

    CHECK_FALSE(rt.step_simulation(10'001u, 1.0f / 60.0f, 42).has_value());
}

TEST_CASE("Runtime: a scene load failing after the world swap rolls back to the previous scene",
          "[runtime][scene][regression]") {
    TempDirGuard tmp("rollback");
    const auto good_path = write_test_scene(tmp.dir);
    // Parses and validates, but physics rejects fixed_dt = 0 after entities were swapped in.
    const auto bad_path = tmp.dir / "bad_dt.yun.scene.json";
    write_text_file(bad_path, R"({
  "version": "1.0",
  "settings": { "fixed_dt": 0.0, "seed": 1, "gravity": [0.0, -9.81, 0.0] },
  "entities": [
    {
      "id": "OnlyInBadScene",
      "components": {
        "Transform": { "position": [0.0, 1.0, 0.0] },
        "RigidBody": { "motion_type": "dynamic", "mass": 1.0 },
        "Collider": { "shape": "sphere", "radius": 0.5 }
      }
    }
  ]
})");

    yr::runtime::EngineRuntime rt;
    REQUIRE(rt.initialize({.headless = true,
                           .enable_rhi = false,
                           .enable_physics = true,
                           .enable_audio = false,
                           .enable_animation = false,
                           .enable_scripts = false,
                           .width = 64,
                           .height = 64})
                .has_value());
    REQUIRE(rt.load_scene_file(good_path).has_value());

    CHECK_FALSE(rt.load_scene_file(bad_path).has_value());
    CHECK(rt.active_scene_path() == good_path);
    CHECK(rt.world().raw().lookup("FallingBall").is_valid());
    CHECK_FALSE(rt.world().raw().lookup("OnlyInBadScene").is_valid());
    // Physics is live again for the restored scene.
    auto step = rt.step_simulation(5, 1.0f / 60.0f, 42);
    REQUIRE(step.has_value());
    CHECK(step->physics_state_hash != 0u);
}

TEST_CASE("Runtime: sim seed makes script Math.random deterministic", "[runtime][script][determinism]") {
    TempDirGuard tmp("seed");
    write_text_file(tmp.dir / "jitter.ts", R"(
export function onUpdate(ctx: any, dt: number): void {
    const tr = ctx.getTransform();
    tr.position[0] += Math.random();
    ctx.setTransform(tr);
}
)");
    const auto scene_path = tmp.dir / "seed.yun.scene.json";
    write_text_file(scene_path, R"({
  "version": "1.0",
  "settings": { "fixed_dt": 0.016666668, "seed": 7 },
  "entities": [
    {
      "id": "Jitter",
      "components": {
        "Transform": { "position": [0.0, 0.0, 0.0] },
        "ScriptComponent": { "module_path": "jitter.ts", "enabled": true }
      }
    }
  ]
})");

    auto run = [&](yr::u64 seed) -> yr::f32 {
        yr::runtime::EngineRuntime rt;
        REQUIRE(rt.initialize({.headless = true,
                               .enable_rhi = false,
                               .enable_physics = false,
                               .enable_audio = false,
                               .enable_animation = false,
                               .enable_scripts = true,
                               .width = 64,
                               .height = 64})
                    .has_value());
        REQUIRE(rt.load_scene_file(scene_path).has_value());
        if (rt.script_engine() == nullptr) {
            return 0.0f;
        }
        REQUIRE(rt.step_simulation(10, 1.0f / 60.0f, seed).has_value());
        const flecs::entity e = rt.world().raw().lookup("Jitter");
        REQUIRE(e.is_valid());
        return e.get<yr::ecs::Transform>().position[0];
    };

    const yr::f32 a = run(1234);
    if (a == 0.0f) {
        SKIP("TypeScript SDK unavailable; scripts disabled.");
    }
    CHECK(a == run(1234));
    CHECK(a != run(9876));
}

TEST_CASE("Runtime: scene settings.render_graph is honored", "[runtime][gpu][regression]") {
    TempDirGuard tmp("rdg");
    const auto scene_path = write_test_scene(tmp.dir);

    yr::runtime::EngineRuntime rt;
    auto init_res = rt.initialize({.headless = true,
                                   .enable_validation = true,
                                   .enable_rhi = true,
                                   .enable_physics = false,
                                   .enable_audio = false,
                                   .enable_animation = false,
                                   .enable_scripts = false,
                                   .width = 64,
                                   .height = 64});
    if (!init_res) {
        SKIP("Headless Vulkan runtime unavailable: " << init_res.error().message);
    }
    REQUIRE(rt.load_scene_file(scene_path).has_value());
    REQUIRE(rt.render_frame().has_value());

    // Point the scene at a graph that does not exist: the frame must fail loudly rather than
    // silently rendering the engine default.
    std::ifstream in(scene_path, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    const std::string key = R"("seed": 42,)";
    const auto pos = text.find(key);
    REQUIRE(pos != std::string::npos);
    text.insert(pos + key.size(), R"( "render_graph": "missing/graph.yun.rdg.json",)");
    const auto bad_path = tmp.dir / "bad_rdg.yun.scene.json";
    write_text_file(bad_path, text);
    REQUIRE(rt.load_scene_file(bad_path).has_value());
    CHECK(rt.active_scene_settings().render_graph.has_value());
    CHECK_FALSE(rt.render_frame().has_value());
}

TEST_CASE("Runtime: lagged per-frame GPU timings list every pass of the frame, every frame",
          "[runtime][gpu][timings][regression]") {
    TempDirGuard tmp("lagged_timings");
    const auto scene_path = write_test_scene(tmp.dir);
    yr::runtime::EngineRuntime rt;
    auto init = rt.initialize({.headless = true,
                               .enable_validation = true,
                               .enable_rhi = true,
                               .enable_physics = false,
                               .enable_audio = false,
                               .enable_animation = false,
                               .enable_scripts = false,
                               .enable_particles = true,
                               .width = 96,
                               .height = 96});
    if (!init) {
        SKIP("Headless Vulkan runtime unavailable: " << init.error().message);
    }
    REQUIRE(rt.load_scene_file(scene_path).has_value());

    auto has_pass = [&](std::string_view name) {
        for (const auto& p : rt.last_pass_reports()) {
            if (p.pass_name == name) return true;
        }
        return false;
    };
    for (int i = 0; i < 8; ++i) {
        REQUIRE(rt.render_frame().has_value());
        if (i >= 3) { // pipeline filled: each frame now reports the previous frame's timings
            // Passes from every graph of the frame, not just the last submission's.
            CHECK(has_pass("pbr_gbuffer"));
            CHECK(has_pass("csm_cascade_0"));
            CHECK(has_pass("PostFx_TonemapAgX"));
            CHECK(has_pass("particle_render"));
        }
    }
}

namespace {

/// 0.5 s mono 16-bit 440 Hz sine.
void write_sine_wav(const std::filesystem::path& path) {
    constexpr std::uint32_t rate = 44100;
    constexpr std::uint32_t frames = rate / 2;
    std::string bytes;
    const auto w32 = [&](std::uint32_t v) { bytes.append(reinterpret_cast<const char*>(&v), 4); };
    const auto w16 = [&](std::uint16_t v) { bytes.append(reinterpret_cast<const char*>(&v), 2); };
    bytes += "RIFF";
    w32(36 + frames * 2);
    bytes += "WAVEfmt ";
    w32(16);
    w16(1);
    w16(1);
    w32(rate);
    w32(rate * 2);
    w16(2);
    w16(16);
    bytes += "data";
    w32(frames * 2);
    for (std::uint32_t i = 0; i < frames; ++i) {
        w16(static_cast<std::uint16_t>(static_cast<std::int16_t>(
            12000.0 * std::sin(2.0 * 3.14159265358979 * 440.0 * i / rate))));
    }
    write_text_file(path, bytes);
}

double pcm_peak(yr::audio::AudioEngine& audio) {
    auto pcm = audio.render_pcm(2400);
    REQUIRE(pcm.has_value());
    double peak = 0.0;
    for (const float s : pcm->samples) {
        peak = (std::max)(peak, static_cast<double>(std::abs(s)));
    }
    return peak;
}

} // namespace

TEST_CASE("Runtime: AudioSource clips resolve scene-relative and missing clips only warn",
          "[runtime][audio][ecr01]") {
    TempDirGuard tmp("audio_clips");
    write_sine_wav(tmp.dir / "sfx" / "beep.wav");
    const auto scene_path = tmp.dir / "scenes" / "audio.yun.scene.json";
    write_text_file(scene_path, R"({
  "version": "1.0",
  "settings": { "fixed_dt": 0.016666668, "seed": 1 },
  "entities": [
    { "id": "Missing", "components": {
        "Transform": {}, "AudioSource": { "clip": "sfx/missing.wav", "spatial": false } } },
    { "id": "Beep", "components": {
        "Transform": {}, "AudioSource": { "clip": "sfx/beep.wav", "spatial": false } } }
  ]
})");

    yr::runtime::EngineRuntime rt;
    REQUIRE(rt.initialize({.headless = true,
                           .enable_rhi = false,
                           .enable_physics = false,
                           .enable_audio = true,
                           .enable_animation = false,
                           .enable_scripts = false,
                           .width = 64,
                           .height = 64})
                .has_value());
    REQUIRE(rt.audio_engine() != nullptr);
    // The missing clip no longer aborts the load; the parent-relative clip plays.
    REQUIRE(rt.load_scene_file(scene_path).has_value());
    CHECK(pcm_peak(*rt.audio_engine()) > 0.01);
    REQUIRE(rt.step_simulation(3, 1.0f / 60.0f, 1).has_value());
}

TEST_CASE("Runtime: ctx.setAudioPlaying / ctx.playSound reach the audio engine",
          "[runtime][audio][script][ecr03]") {
    TempDirGuard tmp("script_audio");
    write_sine_wav(tmp.dir / "beep.wav");
    write_text_file(tmp.dir / "toggle.ts", R"(
let ticks = 0;
export function onUpdate(ctx: any, dt: number): void {
    ticks += 1;
    if (ticks === 1) ctx.setAudioPlaying(true);
    if (ticks === 2) ctx.setAudioPlaying(false);
    if (ticks === 3) ctx.playSound("beep.wav", { volume: 1.0 });
}
)");
    const auto scene_path = tmp.dir / "script_audio.yun.scene.json";
    write_text_file(scene_path, R"({
  "version": "1.0",
  "settings": { "fixed_dt": 0.016666668, "seed": 1 },
  "entities": [
    { "id": "Speaker", "components": {
        "Transform": {},
        "AudioSource": { "clip": "tone:440", "looping": true, "play_on_start": false, "spatial": false },
        "ScriptComponent": { "module_path": "toggle.ts", "enabled": true } } }
  ]
})");

    yr::runtime::EngineRuntime rt;
    REQUIRE(rt.initialize({.headless = true,
                           .enable_rhi = false,
                           .enable_physics = false,
                           .enable_audio = true,
                           .enable_animation = false,
                           .enable_scripts = true,
                           .width = 64,
                           .height = 64})
                .has_value());
    REQUIRE(rt.load_scene_file(scene_path).has_value());
    if (rt.script_engine() == nullptr) {
        SKIP("TypeScript SDK unavailable; scripts disabled.");
    }
    auto& audio = *rt.audio_engine();
    CHECK(pcm_peak(audio) == 0.0); // play_on_start = false

    REQUIRE(rt.step_simulation(1, 1.0f / 60.0f, 1).has_value()); // setAudioPlaying(true)
    CHECK(pcm_peak(audio) > 0.01);
    REQUIRE(rt.step_simulation(1, 1.0f / 60.0f, 1).has_value()); // setAudioPlaying(false)
    CHECK(pcm_peak(audio) == 0.0);
    REQUIRE(rt.step_simulation(1, 1.0f / 60.0f, 1).has_value()); // playSound (scene-relative)
    CHECK(pcm_peak(audio) > 0.01);
}

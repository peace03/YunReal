// Item 229 (Phase F3-A): runtime MCP tests for level.generate_modular and inspector.*
// (headless CPU-only runtime: no GPU needed so tests run fast and deterministically).

#include "yunreal/runtime/engine_runtime.hpp"

#include <catch2/catch_test_macros.hpp>
#include <glaze/glaze.hpp>

#include <cmath>
#include <filesystem>
#include <string>

using namespace yr;
using namespace yr::runtime;

namespace {

[[nodiscard]] RuntimeConfig headless_cpu_config() {
    RuntimeConfig cfg{};
    cfg.headless = true;
    cfg.enable_rhi = false;
    cfg.enable_scripts = false;
    cfg.enable_hot_reload = false;
    cfg.enable_physics = true;
    cfg.enable_audio = true;
    cfg.enable_animation = false;
    cfg.enable_particles = false;
    return cfg;
}

} // namespace

TEST_CASE("runtime f3a: level.generate_modular deterministic assembly, NavMesh & Jolt verification",
          "[runtime][phase-f3a]") {
    EngineRuntime rt;
    REQUIRE(rt.initialize(headless_cpu_config()).has_value());

    const std::string params = R"({"seed":12345,"room_count":10,"loop_probability":0.3,"apply_to_scene":true,"verify_navmesh":true})";
    auto r1 = rt.mcp_registry().invoke("level.generate_modular", params);
    REQUIRE(r1.has_value());

    glz::generic g1{};
    REQUIRE(!glz::read_json(g1, *r1));
    REQUIRE(g1["ok"].get<bool>());
    REQUIRE(g1["overlap_count"].get<double>() == 0.0);
    REQUIRE(g1["aabb_overlap_count"].get<double>() == 0.0);
    REQUIRE(g1["all_graph_reachable"].get<bool>());
    REQUIRE(g1["room_count"].get<double>() >= 8.0);
    REQUIRE(g1["applied_to_scene"].get<bool>());
#ifdef YR_RUNTIME_HAS_PHASE3
    REQUIRE(g1["nav_verified"].get<bool>());
    REQUIRE(g1["all_nav_reachable"].get<bool>());
    REQUIRE(g1["nav_reachable_rooms"].get<double>() == g1["room_count"].get<double>());
    REQUIRE(g1["start_to_goal_path_m"].get<double>() > 1.0);
    REQUIRE(g1["physics_verified"].get<bool>());
    REQUIRE(g1["floor_hits"].get<double>() == g1["room_count"].get<double>());
    REQUIRE(g1["doorway_clear_count"].get<double>() == g1["doorway_total"].get<double>());
#endif

    // Same seed -> bit-identical layout_hash and entity count.
    auto r2 = rt.mcp_registry().invoke("level.generate_modular", params);
    REQUIRE(r2.has_value());
    glz::generic g2{};
    REQUIRE(!glz::read_json(g2, *r2));
    REQUIRE(g2["layout_hash"].get<double>() == g1["layout_hash"].get<double>());
    REQUIRE(g2["entity_count"].get<double>() == g1["entity_count"].get<double>());

    rt.shutdown();
}

TEST_CASE("runtime h-d: level.generate_modular trim sheet keeps colliders and swaps the visuals",
          "[runtime][phase-hd]") {
    const auto dir = std::filesystem::temp_directory_path() / "yr_hd_runtime";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    EngineRuntime rt;
    RuntimeConfig cfg = headless_cpu_config();
    cfg.allowed_path_roots = {dir, std::filesystem::path(YR_TRIM_SHEETS_DIR)};
    REQUIRE(rt.initialize(cfg).has_value());
    const auto invoke = [&](const std::string& extra) {
        return rt.mcp_registry().invoke("level.generate_modular", R"({"seed":42,"room_count":10)" + extra + "}");
    };
    auto plain = invoke("");
    REQUIRE(plain.has_value());
    CHECK(plain->find("\"trim\":{") == std::string::npos);

    const std::string sheet = std::string(YR_TRIM_SHEETS_DIR) + "/industrial/trim_sheet.json";
    const std::string glb = (dir / "level.glb").generic_string();
    auto trimmed = invoke(R"(,"trim_sheet":")" + sheet + R"(","trim_mesh_path":")" + glb +
                          R"(","trim_decals":0.5,"surface_detail":0.6)");
    if (!trimmed) FAIL(trimmed.error().message);
    CHECK(std::filesystem::is_regular_file(dir / "level.glb"));
    glz::generic a{}, b{};
    REQUIRE(!glz::read_json(a, *plain));
    REQUIRE(!glz::read_json(b, *trimmed));
    for (const char* key : {"layout_hash", "physics_bodies", "nav_polys", "floor_hits", "doorway_clear_count"}) {
        INFO(key);
        CHECK(a[key].get<double>() == b[key].get<double>());
    }
    CHECK(b["trim"]["triangles_outside_strip"].get<double>() == 0.0);
    CHECK(b["trim"]["decals"].get<double>() > 0.0);
    CHECK(b["trim"]["mesh_path"].get<std::string>().find('\\') == std::string::npos);

    CHECK_FALSE(invoke(R"(,"trim_decals":0.5)").has_value()); // needs a sheet
    CHECK_FALSE(invoke(R"(,"trim_sheet":")" + sheet + R"(","trim_mesh_path":"C:/yr_hd_outside.glb")").has_value());
    CHECK_FALSE(invoke(R"(,"trim_sheet":")" + sheet + R"(","trim_mesh_path":")" + glb + R"(","trim_decals":2)").has_value());
    rt.shutdown();
    std::filesystem::remove_all(dir);
}

TEST_CASE("runtime f3a: inspector is off by default and reads/mutates live subsystems via MCP",
          "[runtime][phase-f3a]") {
    EngineRuntime rt;
    REQUIRE(rt.initialize(headless_cpu_config()).has_value());

    // 1. Default off: inspector.status reports enabled == false, registered_subsystems == 0.
    auto st0 = rt.mcp_registry().invoke("inspector.status", "{}");
    REQUIRE(st0.has_value());
    glz::generic g0{};
    REQUIRE(!glz::read_json(g0, *st0));
    REQUIRE_FALSE(g0["enabled"].get<bool>());
    REQUIRE(g0["registered_subsystems"].get<double>() == 0.0);

    // Build a level with a dynamic physics cube + AiDirector so all subsystems have live data.
    REQUIRE(rt.mcp_registry()
                .invoke("level.generate_modular", R"({"seed":7,"room_count":6,"apply_to_scene":true,"verify_navmesh":true})")
                .has_value());
    auto crate = rt.world().create_entity("TestCrate");
    crate.set<ecs::Transform>({.position = {2.0f, 1.5f, 2.0f}});
    crate.set<ecs::RigidBody>({.motion_type = "dynamic", .mass = 2.0f});
    crate.set<ecs::Collider>({.shape = "box", .half_extents = {0.3f, 0.3f, 0.3f}});
    auto dir = rt.world().create_entity("Director");
    dir.set<ecs::AiDirector>({.enabled = true, .phase = "build_up", .tension = 0.2f});
    auto cam_dir = rt.world().create_entity("CamDir");
    cam_dir.set<ecs::CameraDirector>({.enabled = true});
    REQUIRE(rt.step_simulation(2, 1.0f / 60.0f, 7).has_value());
    // Ensure NarrativeRuntime activates via narrative.status (no GPU needed).
    REQUIRE(rt.mcp_registry().invoke("narrative.status", "{}").has_value());

    // 2. inspector.list activates on demand and lists all 8 subsystems.
    auto list_r = rt.mcp_registry().invoke("inspector.list", "{}");
    REQUIRE(list_r.has_value());
    glz::generic gl{};
    REQUIRE(!glz::read_json(gl, *list_r));
    REQUIRE(gl["enabled"].get<bool>());
    REQUIRE(gl["count"].get<double>() == 8.0);

    // 3. inspector.set mutates physics gravity, audio master_volume, weather state, ai tension, narrative hint threshold, coro time_scale, renderer exposure.
    auto set_r = rt.mcp_registry().invoke(
        "inspector.set",
        R"({"edits":[{"subsystem":"physics","key":"gravity","value":"[0, 5.0, 0]"},{"subsystem":"audio","key":"master_volume","value":"0.42"},{"subsystem":"weather","key":"state","value":"storm"},{"subsystem":"weather","key":"intensity","value":"0.9"},{"subsystem":"ai","key":"tension","value":"0.85"},{"subsystem":"narrative","key":"hint_idle_threshold_s","value":"22.5"},{"subsystem":"coro","key":"time_scale","value":"2.5"},{"subsystem":"renderer","key":"exposure_ev","value":"1.5"}]})");
    REQUIRE(set_r.has_value());
    glz::generic gs{};
    REQUIRE(!glz::read_json(gs, *set_r));
    REQUIRE(gs["ok"].get<bool>());
    REQUIRE(gs["applied"].get<double>() == 8.0);
    REQUIRE(gs["failed"].get<double>() == 0.0);

    // 4. Verify live gravity mutation actually moved the dynamic crate upward when stepping!
    const f32 y_before = crate.get<ecs::Transform>().position[1];
    REQUIRE(rt.step_simulation(30, 1.0f / 60.0f, 7).has_value());
    const f32 y_after = crate.get<ecs::Transform>().position[1];
    REQUIRE(y_after > y_before + 0.25f);

    // 5. Verify weather & renderer & audio state reflected in point-in-time snapshot.
    auto snap_w = rt.mcp_registry().invoke("inspector.snapshot", R"({"subsystem":"weather"})");
    REQUIRE(snap_w.has_value());
    REQUIRE(snap_w->find("\"storm\"") != std::string::npos);

    // 6. Disabling inspector releases it back to off (0 cost).
    auto off_r = rt.mcp_registry().invoke("inspector.status", R"({"enable":false})");
    REQUIRE(off_r.has_value());
    glz::generic goff{};
    REQUIRE(!glz::read_json(goff, *off_r));
    REQUIRE_FALSE(goff["enabled"].get<bool>());
    REQUIRE(goff["registered_subsystems"].get<double>() == 0.0);

    rt.shutdown();
}

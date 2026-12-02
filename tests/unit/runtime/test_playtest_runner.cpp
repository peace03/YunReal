#include <catch2/catch_test_macros.hpp>

#include "yunreal/runtime/engine_runtime.hpp"
#include "yunreal/runtime/playtest_runner.hpp"

#include <bit>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>

namespace {

std::filesystem::path find_arena_scene() {
    const std::filesystem::path rel = "samples/03_vertical_slice/scenes/arena.yun.scene.json";
    for (auto cur = std::filesystem::current_path();; cur = cur.parent_path()) {
        if (std::filesystem::exists(cur / rel)) {
            return (cur / rel).lexically_normal();
        }
        if (cur == cur.parent_path()) {
            return rel;
        }
    }
}

yr::runtime::PlaytestConfig make_config(std::string tracked) {
    return yr::runtime::PlaytestConfig{
        .max_steps = 180,
        .tracked_entity_id = std::move(tracked),
        .replay = {.events = {{.step = 0, .keys_down = {"w"}},
                              {.step = 60, .keys_down = {"w", "d"}},
                              {.step = 120, .keys_down = {}}}},
    };
}

yr::runtime::PlaytestReport run_arena(const yr::runtime::PlaytestConfig& cfg) {
    yr::runtime::EngineRuntime rt;
    REQUIRE(rt.initialize({
                              .headless = true,
                              .enable_rhi = false,
                              .enable_audio = false,
                              .enable_hot_reload = false,
                          })
                .has_value());
    REQUIRE(rt.load_scene_file(find_arena_scene()).has_value());
    auto report = yr::runtime::run_headless_playtest(rt, cfg);
    REQUIRE(report.has_value());
    return std::move(*report);
}

} // namespace

TEST_CASE("Playtest: replay file save/load round-trip", "[runtime][playtest]") {
    const auto path = std::filesystem::temp_directory_path() /
                      ("yr_playtest_" +
                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
                       ".yun.replay.json");
    const yr::runtime::ReplayScript replay{
        .seed = 7,
        .fixed_dt = 1.0f / 30.0f,
        .events = {{.step = 3, .keys_down = {"w", "space"}}, {.step = 10, .keys_down = {}}},
    };
    REQUIRE(yr::runtime::save_replay_file(path, replay).has_value());
    const auto loaded = yr::runtime::load_replay_file(path);
    std::filesystem::remove(path);
    REQUIRE(loaded.has_value());
    CHECK(loaded->version == "1.0");
    CHECK(loaded->seed == 7u);
    CHECK(loaded->fixed_dt == replay.fixed_dt);
    REQUIRE(loaded->events.size() == 2u);
    CHECK(loaded->events[0].step == 3u);
    CHECK(loaded->events[0].keys_down == std::vector<std::string>{"w", "space"});
    CHECK(loaded->events[1].keys_down.empty());

    CHECK_FALSE(yr::runtime::load_replay_file(path).has_value());
}

TEST_CASE("Playtest: arena hero_drone replay is deterministic", "[runtime][playtest]") {
    const auto cfg = make_config("hero_drone");
    const auto a = run_arena(cfg);
    const auto b = run_arena(cfg);

    CHECK(a.completed_steps == 180u);
    CHECK(a.total_distance > 0.0f);
    CHECK(a.stuck_event_count == 0u);
    CHECK(a.physics_state_hash != 0u);
    CHECK(a.physics_state_hash == b.physics_state_hash);
    for (std::size_t i = 0; i < 3; ++i) {
        CHECK(std::bit_cast<yr::u32>(a.final_position[i]) ==
              std::bit_cast<yr::u32>(b.final_position[i]));
    }
    CHECK(std::bit_cast<yr::u32>(a.total_distance) == std::bit_cast<yr::u32>(b.total_distance));
}

TEST_CASE("Playtest: static entity under movement input is reported stuck",
          "[runtime][playtest]") {
    auto cfg = make_config("arena_floor");
    cfg.stuck_window_steps = 30;
    const auto report = run_arena(cfg);
    CHECK(report.total_distance == 0.0f);
    // Keys held for steps [0,120): four full 30-step windows.
    CHECK(report.stuck_event_count == 4u);
    CHECK(report.stuck_steps == std::vector<yr::u32>{30, 60, 90, 120});
}

TEST_CASE("Playtest: goal log ends the run early", "[runtime][playtest]") {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("yr_playtest_goal_" +
                      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(dir);
    {
        std::ofstream(dir / "goal.ts") << R"(
let frames = 0;
export function onUpdate(ctx: any, dt: number): void {
    frames += 1;
    if (frames === 25) ctx.log("arena_rules ARENA CLEARED");
}
)";
        std::ofstream(dir / "goal.yun.scene.json") << R"({
  "version": "1.0",
  "entities": [{ "id": "rules", "components": {
    "Transform": { "position": [0.0, 0.0, 0.0] },
    "ScriptComponent": { "module_path": "goal.ts", "enabled": true } } }]
})";
    }

    yr::runtime::EngineRuntime rt;
    REQUIRE(rt.initialize({.headless = true,
                           .enable_rhi = false,
                           .enable_audio = false,
                           .enable_hot_reload = false})
                .has_value());
    REQUIRE(rt.load_scene_file(dir / "goal.yun.scene.json").has_value());

    auto cfg = make_config("rules");
    cfg.goal_log_substring = "ARENA CLEARED";
    const auto report = yr::runtime::run_headless_playtest(rt, cfg);
    CHECK_FALSE(yr::runtime::run_headless_playtest(rt, make_config("nobody")).has_value());
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);

    REQUIRE(report.has_value());
    CHECK(report->goal_reached);
    CHECK(report->goal_step == 25u);
    CHECK(report->completed_steps == 25u);
    REQUIRE_FALSE(report->recent_logs.empty());
    CHECK(report->recent_logs.back().contains("ARENA CLEARED"));
}

TEST_CASE("Playtest: invalid fixed_dt / stuck_min_distance are rejected", "[runtime][playtest]") {
    yr::runtime::EngineRuntime rt;
    REQUIRE(rt.initialize({.headless = true,
                           .enable_rhi = false,
                           .enable_audio = false,
                           .enable_hot_reload = false})
                .has_value());
    REQUIRE(rt.load_scene_file(find_arena_scene()).has_value());

    const yr::f32 nan = std::numeric_limits<yr::f32>::quiet_NaN();
    const yr::f32 inf = std::numeric_limits<yr::f32>::infinity();
    for (const yr::f32 dt : {0.0f, -1.0f / 60.0f, nan, inf}) {
        auto cfg = make_config("hero_drone");
        cfg.fixed_dt = dt;
        const auto res = yr::runtime::run_headless_playtest(rt, cfg);
        REQUIRE_FALSE(res.has_value());
        CHECK(res.error().code == yr::ErrorCode::InvalidArgument);
    }
    for (const yr::f32 d : {-0.01f, nan, inf}) {
        auto cfg = make_config("hero_drone");
        cfg.stuck_min_distance = d;
        const auto res = yr::runtime::run_headless_playtest(rt, cfg);
        REQUIRE_FALSE(res.has_value());
        CHECK(res.error().code == yr::ErrorCode::InvalidArgument);
    }

    // Log capture rebinds cleanly across consecutive runs on the same logger.
    auto cfg = make_config("hero_drone");
    cfg.max_steps = 5;
    CHECK(yr::runtime::run_headless_playtest(rt, cfg).has_value());
    CHECK(yr::runtime::run_headless_playtest(rt, cfg).has_value());
}

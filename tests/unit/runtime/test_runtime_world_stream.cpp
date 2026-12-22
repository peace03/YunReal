// Item 236 (Phase G1-c): scene transitions on a real device - level swap, rollback, anchor carry,
// persistent data, stale references, repeated swaps without leaks, compute pipeline journal.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

namespace {

namespace fs = std::filesystem;
using yr::runtime::EngineRuntime;
using yr::world_stream::CoverMode;
using yr::world_stream::TransitionDesc;
using yr::world_stream::TransitionEventKind;
using yr::world_stream::TransitionPhase;

struct TempDir {
    fs::path dir;
    TempDir() {
        dir = fs::temp_directory_path() /
              ("yr_world_stream_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

/// Each level has a car (the anchor) at its own pose, a player and one mesh key of its own (a missing
/// file -> fallback sphere, so it owns evictable GPU buffers).
fs::path write_level(const TempDir& tmp, const std::string& name, float car_x, float car_yaw, bool with_car = true) {
    const fs::path path = tmp.dir / (name + ".yun.scene.json");
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << R"({ "version": "1.0", "entities": [
      { "id": "Player", "components": { "Transform": { "position": [)" << car_x << R"(, 1.6, 0] },
        "Camera": { "fov_deg": 70, "primary": true } } },
      { "id": "Prop", "components": { "Transform": { "position": [0, 0, -4] },
        "MeshRenderer": { "mesh": "models/only_)" << name << R"(.glb", "visible": true } } },
      { "id": "Shared", "components": { "Transform": { "position": [1, 0, -4] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } })";
    if (with_car) {
        out << R"(, { "id": "Car", "components": { "Transform": { "position": [)" << car_x
            << R"(, 0, 0], "rotation_euler_deg": [0, )" << car_yaw << R"(, 0] } } })";
    }
    out << "] }";
    return path;
}

yr::runtime::RuntimeConfig make_config() {
    return {.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = false,
            .enable_audio = false, .enable_animation = false, .enable_scripts = false, .enable_particles = false,
            .enable_hot_reload = false, .width = 96, .height = 64};
}

TransitionDesc to(const fs::path& scene) {
    return {.scene_path = scene.string(), .cover = CoverMode::Fade, .fade_s = 0.0f};
}

/// Renders until the transition is over; returns the final phase.
TransitionPhase finish(EngineRuntime& rt) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (rt.scene_transition().active && std::chrono::steady_clock::now() < deadline) {
        REQUIRE(rt.render_frame().has_value());
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return rt.scene_transition().phase;
}

yr::ecs::Transform transform_of(EngineRuntime& rt, const char* name) {
    const flecs::entity e = rt.world().raw().lookup(name);
    REQUIRE(e.is_valid());
    return e.get<yr::ecs::Transform>();
}

} // namespace

TEST_CASE("World stream: a transition swaps the level, keeps persistent data and invalidates level references",
          "[runtime][world_stream][g1c][gpu]") {
    TempDir tmp;
    const auto a = write_level(tmp, "a", 0.0f, 0.0f);
    const auto b = write_level(tmp, "b", 100.0f, 90.0f);
    EngineRuntime rt;
    if (!rt.initialize(make_config())) SKIP("Headless Vulkan runtime unavailable");
    REQUIRE(rt.load_scene_file(a).has_value());
    REQUIRE(rt.render_frame().has_value());

    auto& persistent = rt.persistent_world();
    REQUIRE(persistent.set_progress("met_warden", 1.0).has_value());
    REQUIRE(persistent.add_item("keycard", 2).has_value());
    const auto prop_a = persistent.set_ref("quest", EngineRuntime::level_id_of(a), "Prop");
    REQUIRE(prop_a.has_value());
    CHECK(rt.resolve_persistent_entity(*prop_a).has_value());

    // The player stands 0.5 m to the car's right and 1 m behind its centre.
    {
        const flecs::entity p = rt.world().raw().lookup("Player");
        auto tr = p.get<yr::ecs::Transform>();
        tr.position = {0.5f, 1.6f, 1.0f};
        p.set<yr::ecs::Transform>(tr);
    }
    TransitionDesc desc = to(b);
    desc.anchor = "Car";
    const auto id = rt.begin_scene_transition(desc);
    REQUIRE(id.has_value());
    CHECK_FALSE(rt.begin_scene_transition(desc).has_value()); // one at a time
    REQUIRE(finish(rt) == TransitionPhase::Completed);
    CHECK(rt.scene_transition().progress == Catch::Approx(1.0f));

    // Same pose relative to the car, which is turned by +90 degrees about Y: +X -> -Z, +Z -> +X.
    const auto tr = transform_of(rt, "Player");
    CHECK(tr.position[0] == Catch::Approx(101.0f).margin(1e-3));
    CHECK(tr.position[1] == Catch::Approx(1.6f).margin(1e-3));
    CHECK(tr.position[2] == Catch::Approx(-0.5f).margin(1e-3));

    CHECK(persistent.progress("met_warden") == 1.0);
    CHECK(persistent.item_count("keycard") == 2u);
    CHECK_FALSE(rt.resolve_persistent_entity(*prop_a).has_value()); // "Prop" of b is another entity
    const auto prop_b = persistent.set_ref("next", EngineRuntime::level_id_of(b), "Prop");
    REQUIRE(prop_b.has_value());
    CHECK(rt.resolve_persistent_entity(*prop_b).has_value());

    std::vector<TransitionEventKind> kinds;
    for (const auto& e : rt.scene_transition_events(0)) {
        CHECK(e.transition_id == *id);
        kinds.push_back(e.kind);
    }
    CHECK(kinds == std::vector{TransitionEventKind::Started, TransitionEventKind::Covered, TransitionEventKind::Swapped,
                               TransitionEventKind::Completed});
}

TEST_CASE("World stream: failures leave the old level untouched", "[runtime][world_stream][g1c][gpu]") {
    TempDir tmp;
    const auto a = write_level(tmp, "a", 0.0f, 0.0f);
    const auto no_car = write_level(tmp, "no_car", 5.0f, 0.0f, false);
    const auto broken = tmp.dir / "broken.yun.scene.json";
    std::ofstream(broken) << "{ \"version\": ";
    EngineRuntime rt;
    if (!rt.initialize(make_config())) SKIP("Headless Vulkan runtime unavailable");
    REQUIRE(rt.load_scene_file(a).has_value());
    REQUIRE(rt.render_frame().has_value());
    const yr::u64 player = rt.world().raw().lookup("Player").id();

    CHECK_FALSE(rt.begin_scene_transition(to(tmp.dir / "nowhere.yun.scene.json")).has_value());
    TransitionDesc bad_door = to(no_car);
    bad_door.cover = CoverMode::Door;
    bad_door.door = "NoSuchDoor";
    CHECK_FALSE(rt.begin_scene_transition(bad_door).has_value());

    REQUIRE(rt.begin_scene_transition(to(broken)).has_value());
    CHECK(finish(rt) == TransitionPhase::Failed);
    CHECK_FALSE(rt.scene_transition().error.empty());

    TransitionDesc anchored = to(no_car);
    anchored.anchor = "Car"; // the new level has none: found before anything is torn down
    REQUIRE(rt.begin_scene_transition(anchored).has_value());
    CHECK(finish(rt) == TransitionPhase::Failed);
    CHECK(rt.world().raw().lookup("Player").id() == player);
    CHECK(rt.world().raw().lookup("Car").is_valid());
    CHECK(rt.world_stream_stats().swaps == 0u);

    // Cancel while loading, then a plain load in the middle of a transition.
    REQUIRE(rt.begin_scene_transition(to(no_car)).has_value());
    CHECK(rt.cancel_scene_transition());
    CHECK_FALSE(rt.cancel_scene_transition());
    CHECK(rt.scene_transition().phase == TransitionPhase::Cancelled);
    REQUIRE(rt.begin_scene_transition(to(no_car)).has_value());
    REQUIRE(rt.load_scene_file(a).has_value());
    CHECK(rt.scene_transition().phase == TransitionPhase::Cancelled);
    REQUIRE(rt.render_frame().has_value());
    CHECK(rt.world().raw().lookup("Car").is_valid());

    REQUIRE(rt.begin_scene_transition(to(no_car)).has_value()); // still usable afterwards
    CHECK(finish(rt) == TransitionPhase::Completed);
}

TEST_CASE("World stream: repeated A <-> B swaps return every GPU object", "[runtime][world_stream][g1c][gpu]") {
    TempDir tmp;
    const auto a = write_level(tmp, "a", 0.0f, 0.0f);
    const auto b = write_level(tmp, "b", 100.0f, 0.0f);
    EngineRuntime rt;
    if (!rt.initialize(make_config())) SKIP("Headless Vulkan runtime unavailable");
    REQUIRE(rt.load_scene_file(a).has_value());

    const auto round_trip = [&] {
        for (const auto& scene : {b, a}) {
            REQUIRE(rt.begin_scene_transition(to(scene)).has_value());
            REQUIRE(finish(rt) == TransitionPhase::Completed);
        }
        for (int i = 0; i < 6; ++i) REQUIRE(rt.render_frame().has_value()); // the queue drains
        return rt.rhi_device()->resource_stats();
    };
    const auto first = round_trip();
    for (int i = 0; i < 5; ++i) {
        const auto now = round_trip();
        CHECK(now.buffers == first.buffers);
        CHECK(now.textures == first.textures);
    }
    const auto stats = rt.world_stream_stats();
    CHECK(stats.swaps == 12u);
    CHECK(stats.retired_models >= 1u);
    CHECK(stats.deferred.pending == 0u);
    CHECK(stats.deferred.destroyed == stats.deferred.retired);
}

TEST_CASE("World stream: the compute journal is written, replayed by a transition and survives damage",
          "[runtime][world_stream][g1c][gpu]") {
    TempDir tmp;
    const auto a = write_level(tmp, "a", 0.0f, 0.0f);
    const auto b = write_level(tmp, "b", 1.0f, 0.0f);
    auto cfg = make_config();
    cfg.compute_pipeline_journal = true;
    cfg.pipeline_cache_dir = (tmp.dir / "cache").string();

    const auto run = [&](yr::rhi::ComputePrewarmReport& report) {
        EngineRuntime rt;
        if (!rt.initialize(cfg)) SKIP("Headless Vulkan runtime unavailable");
        REQUIRE(rt.load_scene_file(a).has_value());
        REQUIRE(rt.render_frame().has_value());
        REQUIRE(rt.begin_scene_transition(to(b)).has_value());
        REQUIRE(finish(rt) == TransitionPhase::Completed);
        report = rt.world_stream_stats().compute_prewarm;
        rt.shutdown();
    };
    const auto journal = [&]() -> fs::path {
        for (const auto& e : fs::directory_iterator(tmp.dir / "cache")) {
            if (e.path().extension() == ".yrcj") return e.path();
        }
        return {};
    };

    yr::rhi::ComputePrewarmReport cold;
    run(cold);
    CHECK(cold.recipes == 0u);
    REQUIRE_FALSE(journal().empty());
    const auto size = fs::file_size(journal());
    CHECK(size > 1000u);

    yr::rhi::ComputePrewarmReport warm;
    run(warm);
    CHECK(warm.recipes > 0u);
    CHECK(warm.failed == 0u);

    fs::resize_file(journal(), size / 2);
    yr::rhi::ComputePrewarmReport damaged;
    run(damaged);
    CHECK(damaged.recipes == 0u); // rejected as a whole, rebuilt by this session
    CHECK(fs::file_size(journal()) > size / 2);
}

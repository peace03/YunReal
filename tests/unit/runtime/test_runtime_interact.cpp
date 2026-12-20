// Item 194 (Phase C1) runtime integration on the Upsilon greybox (samples/upsilon): level.sightline
// JSON over MCP (a closed bulkhead blocks the route, an open one clears it), first-person grab of
// the bulkhead door through interact.input, impact audio of a dropped crate (null audio backend),
// physics.stats, and render interpolation that never feeds back into the simulation.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/transform_math.hpp"
#include "yunreal/physics/physics_world.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace interact_test {

struct SightResult {
    std::string label;
    bool ok = false;
    std::string error;
    float distance_m = 0.0f;
    yr::u32 rays = 0;
    float visible_fraction = 0.0f;
    std::string first_blocker;
    bool in_frustum = false;
    float screen_occupancy = 0.0f;
    float center_offset = 0.0f;
    std::string framing;
    bool pass = false;
};

struct SightResponse {
    yr::u32 passed = 0;
    yr::u32 failed = 0;
    bool all_pass = false;
    std::vector<SightResult> results;
};

struct Stats {
    bool initialized = false;
    yr::u32 bodies = 0;
    yr::u32 dynamic_bodies = 0;
    yr::u32 constraints = 0;
    float max_linear_speed = 0.0f;
    yr::u32 non_finite = 0;
    double step_ms = 0.0;
    yr::u32 steps = 0;
};

} // namespace interact_test

namespace {

using interact_test::SightResponse;
using interact_test::Stats;
constexpr glz::opts kLenient{.error_on_unknown_keys = false};

std::filesystem::path find_upsilon_scene() {
    const std::filesystem::path rel = "samples/upsilon/upsilon_core.yun.scene.json";
    for (auto cur = std::filesystem::current_path();; cur = cur.parent_path()) {
        if (std::filesystem::exists(cur / rel)) return (cur / rel).lexically_normal();
        if (cur == cur.parent_path()) return rel;
    }
}

struct Session {
    yr::runtime::EngineRuntime rt;
    explicit Session(bool rhi = false, bool audio = true) {
        REQUIRE(rt.initialize({.headless = true,
                               .enable_validation = true,
                               .enable_rhi = rhi,
                               .enable_physics = true,
                               .enable_audio = audio,
                               .enable_animation = false,
                               .enable_scripts = false,
                               .enable_rt_gi = false,
                               .enable_particles = false,
                               .width = 96,
                               .height = 64})
                    .has_value());
        REQUIRE(rt.load_scene_file(find_upsilon_scene()).has_value());
    }
    std::string call(std::string_view tool, std::string_view params) {
        auto r = rt.mcp_registry().invoke(tool, params);
        INFO(tool << " " << params << " -> " << (r ? std::string() : r.error().message));
        REQUIRE(r.has_value());
        return *r;
    }
    template <class T>
    T parse(const std::string& json) {
        T v{};
        INFO(json);
        REQUIRE_FALSE(glz::read<kLenient>(v, json));
        return v;
    }
    void place_player(std::array<float, 3> position, float yaw_deg = 0.0f) {
        auto e = rt.world().raw().lookup("Player");
        REQUIRE(e.is_valid());
        e.set<yr::ecs::Transform>({.position = position, .rotation_euler_deg = {0.0f, yaw_deg, 0.0f}});
    }
    /// Dynamic bodies are owned by physics: ECS Transform edits do not move them.
    void teleport(const char* entity, yr::Vec3 position, yr::Quat rotation = yr::Quat(1.0f, 0.0f, 0.0f, 0.0f)) {
        auto* physics = rt.physics_world();
        REQUIRE(physics != nullptr);
        const auto e = rt.world().raw().lookup(entity);
        REQUIRE(e.is_valid());
        const auto body = physics->body_of_entity(e.id());
        REQUIRE(body.has_value());
        REQUIRE(physics->set_body_transform(*body, position, rotation).has_value());
        auto t = e.get<yr::ecs::Transform>(); // what the next step's sync_to_ecs would write
        t.position = {position.x, position.y, position.z};
        t.rotation_euler_deg = yr::ecs::quat_to_euler_yxz_deg(rotation);
        e.set<yr::ecs::Transform>(t);
    }
    void dump(const std::string& name, const std::string& json) {
        // YR_PHASE_C1_RESULTS=<dir>: portfolio copies of the JSON (docs/experiments/phase_c1/results).
        char* dir = nullptr;
        std::size_t len = 0;
        if (_dupenv_s(&dir, &len, "YR_PHASE_C1_RESULTS") == 0 && dir != nullptr && *dir != '\0') {
            std::ofstream(std::filesystem::path(dir) / name, std::ios::binary) << json << '\n';
        }
        std::free(dir);
    }
};

constexpr std::string_view kRoute = R"json({"pairs":[
 {"label":"entry -> bulkhead door","from":"ViewEntry","target":"BulkheadDoor","min_visible":0.6},
 {"label":"door approach -> terminal (through the bulkhead)","from":"ViewDoorApproach","target":"Terminal","min_visible":0.3,"min_occupancy":0.001},
 {"label":"valve room -> valve wheel","from":"ViewValveRoom","target":"ValveWheel","look_at":true,"min_visible":0.6},
 {"label":"terminal room -> terminal","from":"ViewTerminalRoom","target":"Terminal","min_visible":0.6}]})json";

} // namespace

TEST_CASE("194 upsilon: level.sightline reports the route; the closed bulkhead blocks it", "[runtime][phase-c1]") {
    Session s;
    REQUIRE(s.rt.step_simulation(30).has_value()); // settle props
    const std::string closed_json = s.call("level.sightline", kRoute);
    s.dump("sightline_door_closed.json", closed_json);
    const SightResponse closed = s.parse<SightResponse>(closed_json);
    REQUIRE(closed.results.size() == 4);
    for (const auto& r : closed.results) {
        INFO(r.label << " visible " << r.visible_fraction << " occ " << r.screen_occupancy << " " << r.framing
                     << " blocker " << r.first_blocker << " " << r.error);
        CHECK(r.ok);
    }
    CHECK(closed.results[0].pass);
    CHECK(closed.results[0].framing == "centered");
    CHECK_FALSE(closed.results[1].pass);
    CHECK(closed.results[1].visible_fraction == 0.0f);
    CHECK(closed.results[1].first_blocker == "BulkheadDoor");
    CHECK(closed.results[2].pass);
    CHECK(closed.results[3].pass);

    // Swing the door wide (as the player would) and ask again: the route opens up.
    s.teleport("BulkheadDoor", yr::Vec3(-0.6f + 0.6f * std::cos(1.6f), 1.06f, -10.0f - 0.6f * std::sin(1.6f)),
               glm::angleAxis(1.6f, yr::Vec3(0.0f, 1.0f, 0.0f)));
    const std::string open_json = s.call("level.sightline", kRoute);
    s.dump("sightline_door_open.json", open_json);
    const SightResponse open = s.parse<SightResponse>(open_json);
    REQUIRE(open.results.size() == 4);
    INFO(open_json);
    CHECK(open.results[1].pass);
    CHECK(open.results[1].visible_fraction > 0.5f);
    CHECK(open.results[0].screen_occupancy < closed.results[0].screen_occupancy); // seen edge-on now
}

TEST_CASE("194 upsilon: interact.input grabs and pushes the bulkhead door open", "[runtime][phase-c1]") {
    Session s;
    REQUIRE(s.rt.step_simulation(5).has_value());
    s.place_player({0.0f, 1.6f, -8.9f});
    REQUIRE(s.rt.step_simulation(2).has_value());
    auto info = s.rt.interaction_info(true);
    CHECK(info.active);
    CHECK(info.mechanisms == 7); // door, valve, drawer, 3 props, cable plug
    CHECK(info.interactor == "Player");
    CHECK(info.hovered == "BulkheadDoor");
    CHECK(info.hovered_kind == "door");

    std::vector<std::string> kinds;
    const auto collect = [&kinds](const yr::runtime::InteractionInfo& i) {
        for (const auto& e : i.events) kinds.push_back(e.kind + ":" + e.entity);
    };
    collect(s.parse<yr::runtime::InteractionInfo>(
        s.call("interact.input", R"({"grab_held":true,"grab_pressed":true,"steps":1})")));
    info = s.rt.interaction_info();
    CHECK(info.grabbed == "BulkheadDoor");
    CHECK(info.captures_mouse);
    // Push like a player: mouse forward (dy < 0) 0.75 m of hand travel, then left along the swing
    // (0.35 m), then hold still. drag_m_per_px = 0.0025.
    for (int i = 0; i < 70; ++i) {
        const float dy = i < 30 ? -10.0f : 0.0f;
        const float dx = (i >= 30 && i < 50) ? -7.0f : 0.0f;
        s.rt.set_interaction_input({.grab_held = true, .drag_dx = dx, .drag_dy = dy}, 1);
        REQUIRE(s.rt.step_simulation(1).has_value());
    }
    const auto door_angle = [&s] {
        const auto* it = s.rt.world().raw().lookup("BulkheadDoor").try_get<yr::ecs::Interactable>();
        REQUIRE(it != nullptr);
        return it->value;
    };
    INFO("door angle " << door_angle());
    CHECK(door_angle() > 0.9f);
    info = s.parse<yr::runtime::InteractionInfo>(s.call("interact.input", R"({"grab_held":false,"steps":1})"));
    // Let go right after the push (spring lag still moving the door): it stays where it was left.
    const float released_at = door_angle();
    REQUIRE(s.rt.step_simulation(30).has_value());
    INFO("released at " << released_at << ", 0.5 s later " << door_angle());
    CHECK(std::abs(door_angle() - released_at) < 0.05f);
    CHECK(info.grabbed.empty());
    collect(info);
    INFO(glz::write_json(kinds).value_or(""));
    CHECK(std::ranges::find(kinds, "grab_begin:BulkheadDoor") != kinds.end());
    CHECK(std::ranges::find(kinds, "opened:BulkheadDoor") != kinds.end());
    CHECK(std::ranges::find(kinds, "grab_end:BulkheadDoor") != kinds.end());

    const Stats st = s.parse<Stats>(s.call("physics.stats", "{}"));
    CHECK(st.initialized);
    CHECK(st.non_finite == 0);
    CHECK(st.constraints >= 4); // door, valve, drawer hinges/slider + cable
    CHECK(st.max_linear_speed < 20.0f);
}

TEST_CASE("194 upsilon: a dropped crate plays proc:impact through the null audio backend", "[runtime][phase-c1]") {
    Session s;
    REQUIRE(s.rt.step_simulation(60).has_value()); // everything comes to rest (spawn contacts)
    const auto before = s.rt.interaction_info();
    s.teleport("Crate", yr::Vec3(1.6f, 1.8f, -12.0f));
    REQUIRE(s.rt.step_simulation(60).has_value());
    const auto after = s.rt.interaction_info();
    INFO("played " << before.impacts_played << " -> " << after.impacts_played << ", dispatch max "
                   << after.impact_audio_ms_max << " ms");
    CHECK(after.impacts_played > before.impacts_played);
    CHECK(after.impact_audio_ms_max < 1.0); // debug build bound; release figures in LOG.md
}

TEST_CASE("194 upsilon: render interpolation is visual only (state hash unchanged, transforms restored)",
          "[runtime][phase-c1]") {
    const auto run = [](bool interpolate) {
        Session s(/*rhi=*/true, /*audio=*/false);
        s.rt.set_render_interpolation(interpolate);
        auto crate = s.rt.world().raw().lookup("Crate");
        s.teleport("Crate", yr::Vec3(1.6f, 2.0f, -12.0f), glm::angleAxis(0.7f, glm::normalize(yr::Vec3(1.0f, 1.0f, 0.0f))));
        yr::u64 hash = 0;
        for (int i = 0; i < 20; ++i) {
            auto r = s.rt.step_simulation(1);
            REQUIRE(r.has_value());
            hash = r->physics_state_hash;
            s.rt.set_render_alpha(0.5f);
            const auto stepped = crate.get<yr::ecs::Transform>();
            auto f = s.rt.render_frame();
            REQUIRE(f.has_value());
            CHECK(f->validation_errors == 0);
            const auto after = crate.get<yr::ecs::Transform>();
            CHECK(after.position == stepped.position); // restored bit-exactly after the frame
            CHECK(after.rotation_euler_deg == stepped.rotation_euler_deg);
        }
        return hash;
    };
    CHECK(run(false) == run(true));
}

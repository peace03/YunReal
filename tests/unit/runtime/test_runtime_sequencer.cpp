// Item 239 (Phase G2-c): trigger volumes and cutscene sequences in the runtime (no GPU needed except the
// last case). Scrubbing by any route gives the same scene, a skip leaves the same scene as the natural
// end, input is blocked while a cutscene plays, saves and patches never see cutscene values, and a
// teleport / destroy forces the trigger Exit.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace seq_rt_test {

struct Event {
    yr::u64 serial = 0;
    std::string kind;
    std::string name;
    std::string detail;
    std::string volume;
    std::string actor;
    std::string reason;
};
struct Camera {
    std::string shot;
    std::array<yr::f32, 3> position{};
    yr::f32 yaw_deg = 0.0f;
    yr::f32 pitch_deg = 0.0f;
};
struct Status {
    bool active = false;
    std::string state;
    yr::f64 time_s = 0.0;
    std::string end_reason;
    bool blocks_input = false;
    bool blending_out = false;
    std::string hash;
    std::optional<Camera> camera;
    std::vector<std::string> done_events;
    std::vector<std::string> running_events;
    std::vector<std::string> queue;
    yr::u64 serial = 0;
    std::vector<Event> events;
};
struct Issue {
    std::string path;
    std::string message;
};
struct Valid {
    bool valid = false;
    std::vector<Issue> issues;
};

} // namespace seq_rt_test

namespace {

namespace fs = std::filesystem;
using namespace seq_rt_test;
using Catch::Approx;

struct TempDirGuard {
    fs::path dir;
    TempDirGuard() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = fs::temp_directory_path() / ("yr_runtime_sequencer_test_" + std::to_string(stamp));
        fs::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

// "door" lands on Flag (index 5) through scene.patch: visible in the world and in saves.
constexpr std::string_view kSequence = R"({
  "name": "test", "duration_s": 2, "blend_out_s": 0.5,
  "camera": [
    {"name": "wide", "start_s": 0.5, "end_s": 1.2, "keys": [{"t": 0, "position": [0, 2, 8]}, {"t": 0.7, "position": [2, 2, 8]}]},
    {"name": "close", "start_s": 1.2, "end_s": 2, "look_at": "Hero", "keys": [{"t": 0, "position": [3, 1, 0], "fov_deg": 30}]}],
  "transforms": [
    {"entity": "Hero", "on_end": "keep", "keys": [{"t": 0.2, "position": [0, 0, 0]}, {"t": 1.5, "position": [0, 0, -4], "rotation_euler_deg": [0, 180, 0]}]},
    {"entity": "Prop", "on_end": "restore", "keys": [{"t": 0, "position": [5, 5, 5]}, {"t": 2, "position": [6, 5, 5]}]}],
  "lights": [{"entity": "Lamp", "keys": [{"t": 0, "intensity": 0}, {"t": 1, "intensity": 900, "color": [1, 0, 0]}]}],
  "dialogue": [{"start_s": 0.4, "end_s": 1.4, "speaker": "Hero", "text": {"en": "Wait.", "ko": "기다려."}}],
  "events": [
    {"name": "spark", "t": 0.6, "steps": [{"tool": "scene.patch", "params": {"patch": [{"op": "replace", "path": "/entities/5/components/Transform/position/0", "value": 7}]}}]},
    {"name": "door", "t": 1.0, "mandatory": true, "steps": [
      {"tool": "scene.patch", "params": {"patch": [{"op": "replace", "path": "/entities/5/components/Transform/position/1", "value": 3}]}},
      {"wait_s": 0.3, "tool": "scene.patch", "params": {"patch": [{"op": "replace", "path": "/entities/5/components/Transform/position/2", "value": 4}]}}]}]
})";

constexpr std::string_view kScene = R"({ "version": "1.0", "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 1.5, 6] }, "Camera": { "fov_deg": 60.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-50, 30, 0] }, "DirectionalLight": { "intensity_lux": 30000.0 } } },
    { "id": "Lamp", "components": { "Transform": { "position": [0, 3, 0] }, "PointLight": { "intensity_lumens": 1200.0 } } },
    { "id": "Hero", "tags": ["player"], "components": { "Transform": { "position": [-3, 0, 0] }, "TriggerActor": {} } },
    { "id": "Prop", "components": { "Transform": { "position": [9, 0, 0] } } },
    { "id": "Flag", "components": { "Transform": { "position": [0, 0, 0] } } },
    { "id": "Zone", "components": { "Transform": { "position": [10, 1, 0] },
        "TriggerVolume": { "half_extents": [1, 1, 1], "require_tags": ["player"]__ZONE__ } } },
    { "id": "Crate", "components": { "Transform": { "position": [9, 0, 9] }, "RigidBody": { "motion_type": "dynamic" } } }
] })";

struct Session {
    TempDirGuard tmp;
    yr::runtime::EngineRuntime rt;

    explicit Session(std::string_view zone = "", bool gpu = false) {
        write("cut.yun.seq.json", kSequence);
        std::string scene(kScene);
        scene.replace(scene.find("__ZONE__"), 8, zone);
        write("scene.yun.scene.json", scene);
        ok = rt.initialize({.headless = true, .enable_validation = gpu, .enable_rhi = gpu, .enable_physics = true,
                            .enable_audio = false, .enable_animation = false, .enable_scripts = false,
                            .enable_rt_gi = false, .enable_particles = false, .width = 160, .height = 96,
                            .writable_roots = {tmp.dir}})
                 .has_value();
        if (ok) REQUIRE(rt.load_scene_file(tmp.dir / "scene.yun.scene.json").has_value());
    }
    void write(std::string_view name, std::string_view text) const {
        std::ofstream out(tmp.dir / name, std::ios::binary | std::ios::trunc);
        out << text;
        REQUIRE(out.good());
    }
    void step(int n = 1) {
        for (int i = 0; i < n; ++i) REQUIRE(rt.step_simulation(1, 1.0f / 60.0f, 7).has_value());
    }
    yr::Result<std::string> call(std::string_view tool, std::string_view params) { return rt.mcp_registry().invoke(tool, params); }
    template <typename T = Status>
    T mcp(std::string_view tool, std::string_view params) {
        auto r = call(tool, params);
        INFO(tool << " " << params);
        if (!r) FAIL(r.error().message << ": " << r.error().detail);
        T v{};
        REQUIRE_FALSE(glz::read<glz::opts{.error_on_unknown_keys = false}>(v, *r));
        return v;
    }
    Status play(std::string_view more = "") {
        return mcp("sequence.play", R"({"path":"cut.yun.seq.json")" + std::string(more) + "}");
    }
    Status seek(double t) { return mcp("sequence.control", R"({"action":"seek","time_s":)" + std::to_string(t) + "}"); }
    const yr::ecs::Transform& transform(const char* name) {
        const flecs::entity e = rt.world().raw().lookup(name);
        REQUIRE(e.is_valid());
        return e.get<yr::ecs::Transform>();
    }
    yr::f32 lamp() { return rt.world().raw().lookup("Lamp").get<yr::ecs::PointLight>().intensity_lumens; }
    /// Scene text with the camera left out (its blend back differs between a skip and a natural end).
    std::string world_json() {
        auto j = yr::ecs::save_scene_json(rt.world());
        REQUIRE(j.has_value());
        return *j;
    }
    bool ok = false;
};

} // namespace

TEST_CASE("Sequence scrubbing gives the same scene by every route", "[runtime][sequencer][239]") {
    Session s;
    REQUIRE(s.ok);
    REQUIRE(s.mcp<Valid>("sequence.validate", R"({"path":"cut.yun.seq.json"})").valid);
    const std::string untouched = s.world_json();
    REQUIRE(s.play(R"(,"paused":true)").state == "paused");

    std::map<int, std::pair<std::string, std::string>> forward;
    for (int i = 0; i <= 20; ++i) {
        const std::string hash = s.seek(i * 0.1).hash;
        forward[i] = {hash, s.world_json()};
    }
    CHECK(forward[3].first != forward[4].first);
    CHECK(forward[3].second != forward[14].second);
    for (const int i : {20, 3, 17, 0, 12, 5, 6, 1, 19, 2, 13, 13, 7}) {
        INFO(i);
        CHECK(s.seek(i * 0.1).hash == forward[i].first);
        s.step(3); // held: the simulation must not move anything
        CHECK(s.world_json() == forward[i].second);
    }
    CHECK(s.mcp("sequence.status", "{}").done_events.empty()); // seeking fires nothing

    // The close shot aims at the sequenced hero: at t = 1.5 they stand at (0, 0, -4), camera (3, 1, 0).
    const Status close = s.seek(1.5);
    REQUIRE(close.camera.has_value());
    CHECK(close.camera->shot == "close");
    CHECK(close.camera->yaw_deg == Approx(glm::degrees(std::atan2(3.0f, 4.0f))).margin(1e-3));

    // Played to the same time (0.0 -> 0.5 in 30 steps) instead of typed.
    (void)s.mcp("sequence.control", R"({"action":"stop"})");
    CHECK(s.world_json() == untouched); // an abort leaves nothing behind
    (void)s.play();
    s.step(30);
    CHECK(s.mcp("sequence.status", "{}").hash == forward[5].first);
}

TEST_CASE("A skip leaves the same scene as the natural end, minus presentation events", "[runtime][sequencer][239]") {
    const auto finish = [](int skip_after) {
        Session s;
        REQUIRE(s.ok);
        (void)s.play();
        s.step(skip_after);
        if (skip_after < 200) REQUIRE(s.rt.skip_sequence());
        s.step(200 - skip_after); // past the blend-out
        const Status st = s.mcp("sequence.status", "{}");
        CHECK_FALSE(st.active);
        CHECK(st.end_reason == (skip_after < 200 ? "skipped" : "completed"));
        CHECK(std::ranges::find(st.done_events, "door") != st.done_events.end());
        CHECK(st.running_events.empty());
        CHECK(std::ranges::count_if(st.events, [](const Event& e) { return e.kind == "step" && e.name == "door"; }) == 2);
        CHECK(std::ranges::none_of(st.events, [](const Event& e) { return e.kind == "error"; }));
        CHECK(s.transform("Hero").position[2] == -4.0f); // keep
        CHECK(s.transform("Prop").position[0] == 9.0f);  // restore
        CHECK(s.lamp() == 1200.0f);
        CHECK(s.transform("Cam").position[2] == 6.0f);
        CHECK(s.transform("Flag").position[1] == 3.0f);
        CHECK(s.transform("Flag").position[2] == 4.0f);
        return std::pair{s.transform("Flag").position[0], s.world_json()};
    };
    const auto natural = finish(200);
    CHECK(natural.first == 7.0f); // the presentation event played
    const auto late = finish(70); // in the middle of the "door" coroutine, after "spark"
    CHECK(late.second == natural.second);
    const auto early = finish(5);
    CHECK(early.first == 0.0f); // the presentation event never runs on a skip
}

TEST_CASE("Saves and patches during a cutscene see the gameplay values", "[runtime][sequencer][239]") {
    Session s;
    REQUIRE(s.ok);
    const fs::path before = s.tmp.dir / "before.yun.scene.json";
    const fs::path during = s.tmp.dir / "during.yun.scene.json";
    const auto saved = s.call("scene.save", R"({"scene_path":")" + before.generic_string() + "\"}");
    if (!saved) FAIL(describe(saved.error()));
    (void)s.play(R"(,"paused":true)");
    const Status at = s.seek(1.3);
    REQUIRE(s.lamp() == 900.0f);
    REQUIRE(s.call("scene.save", R"({"scene_path":")" + during.generic_string() + "\"}").has_value());
    const auto text = [](const fs::path& p) {
        std::ifstream in(p, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    CHECK(text(during) == text(before));
    CHECK(s.lamp() == 900.0f); // still showing the cutscene

    // A patch under the cutscene changes the gameplay value, not the shown one.
    REQUIRE(s.call("scene.patch", R"({"patch":[{"op":"replace","path":"/entities/2/components/PointLight/intensity_lumens","value":500}]})").has_value());
    CHECK(s.lamp() == 900.0f);
    CHECK(s.mcp("sequence.status", "{}").hash == at.hash);
    (void)s.mcp("sequence.control", R"({"action":"stop"})");
    CHECK(s.lamp() == 500.0f);
    CHECK(s.transform("Cam").position[2] == 6.0f);
}

TEST_CASE("Input below the cutscene layer is blocked while it plays", "[runtime][sequencer][239]") {
    using namespace yr::platform;
    Session s;
    REQUIRE(s.ok);
    InputActionSystem input;
    input.define("movement", {{.name = "look_x", .kind = ActionKind::Delta, .bindings = {"mouse:x"}},
                              {.name = "talk", .bindings = {"key:e"}}});
    input.set_context("movement");
    const auto look = [&] {
        yr::platform::Event ev;
        ev.type = EventType::MouseMove;
        ev.mouse_dx = 10.0f;
        input.handle_event(ev);
        const yr::f32 v = input.action_axis("look_x");
        input.end_step();
        return v;
    };
    s.rt.sync_sequence_input(input);
    CHECK(look() != 0.0f);
    (void)s.play();
    s.rt.sync_sequence_input(input);
    CHECK(s.rt.sequence_blocks_input());
    CHECK(input.context_stack().front() == "sequence");
    CHECK(look() == 0.0f);
    s.rt.sync_sequence_input(input); // idempotent
    CHECK(input.layers().size() == 1u);

    yr::platform::Event space;
    space.type = EventType::KeyDown;
    space.key_name = "space";
    input.handle_event(space);
    bool pressed = false;
    int held = 0;
    for (; held < 60 && !pressed; ++held) {
        pressed = input.action_pressed(yr::runtime::kSequenceSkipAction);
        input.end_step();
    }
    CHECK(pressed);
    CHECK(held > 30); // a tap does not skip
    REQUIRE(s.rt.skip_sequence());
    s.rt.sync_sequence_input(input);
    CHECK(input.layers().empty());
    CHECK(look() != 0.0f);

    const auto view = s.rt.sequence_view("ko");
    CHECK_FALSE(view.active);
    (void)s.play(R"(,"start_s":0.5)");
    REQUIRE(s.rt.sequence_view("ko").subtitles.size() == 1u);
    CHECK(s.rt.sequence_view("ko").subtitles[0].text == "기다려.");
}

TEST_CASE("Trigger volumes: enter, exit reasons, patch survival and sequence start", "[runtime][sequencer][trigger][239]") {
    Session s(R"(, "one_shot": true, "sequence": "cut.yun.seq.json")");
    REQUIRE(s.ok);
    const auto status = [&] { return s.mcp("trigger.status", "{}"); };
    s.step(2);
    CHECK(status().events.empty());
    REQUIRE(s.call("trigger.teleport", R"({"entity":"Hero","position":[10,0,0]})").has_value());
    s.step();
    Status t = status();
    REQUIRE(t.events.size() == 1u);
    CHECK(t.events[0].kind == "enter");
    CHECK((t.events[0].volume == "Zone" && t.events[0].actor == "Hero"));
    CHECK(s.mcp("sequence.status", "{}").active);
    (void)s.mcp("sequence.control", R"({"action":"stop"})");
    CHECK(s.rt.world().raw().lookup("Zone").get<yr::ecs::TriggerVolume>().spent);

    // Entities are re-created by a patch: the pair stays open, nothing fires.
    REQUIRE(s.call("scene.patch", R"({"patch":[{"op":"replace","path":"/entities/4/components/Transform/position/0","value":8}]})").has_value());
    s.step(3);
    CHECK(status().events.size() == 1u);

    REQUIRE(s.call("trigger.teleport", R"({"entity":"Hero","position":[-3,0,0]})").has_value());
    s.step();
    t = status();
    REQUIRE(t.events.size() == 2u);
    CHECK(t.events[1].kind == "exit");
    CHECK(t.events[1].reason == "teleport");
    REQUIRE(s.call("trigger.teleport", R"({"entity":"Hero","position":[10,0,0]})").has_value());
    s.step();
    CHECK(status().events.size() == 2u); // one-shot
}

TEST_CASE("Destroying the actor or the scene forces the trigger Exit", "[runtime][sequencer][trigger][239]") {
    Session s;
    REQUIRE(s.ok);
    REQUIRE(s.call("trigger.teleport", R"({"entity":"Hero","position":[10,0,0]})").has_value());
    s.step();
    REQUIRE(s.mcp("trigger.status", "{}").events.size() == 1u);
    s.rt.world().raw().lookup("Hero").destruct();
    s.step();
    Status t = s.mcp("trigger.status", "{}");
    REQUIRE(t.events.size() == 2u);
    CHECK(t.events[1].reason == "actor_destroyed");

    REQUIRE(s.rt.load_scene_file(s.tmp.dir / "scene.yun.scene.json").has_value());
    REQUIRE(s.call("trigger.teleport", R"({"entity":"Hero","position":[10,0,0]})").has_value());
    s.step();
    REQUIRE(s.rt.load_scene_file(s.tmp.dir / "scene.yun.scene.json").has_value());
    t = s.mcp("trigger.status", "{}");
    REQUIRE(t.events.size() == 4u);
    CHECK(t.events[3].reason == "cleared");
}

TEST_CASE("Sequence files: scene checks, tool whitelist, errors and hot reload", "[runtime][sequencer][239]") {
    Session s;
    REQUIRE(s.ok);
    s.write("bad.yun.seq.json", R"({"duration_s": 1,
        "camera": [{"start_s": 0, "end_s": 1, "look_at": "Nobody", "keys": [{"t": 0}]}],
        "lights": [{"entity": "Hero", "keys": [{"t": 0, "intensity": 1}]}],
        "transforms": [{"entity": "Crate", "keys": [{"t": 0, "position": [0, 0, 0]}]}],
        "audio": [{"clip": "missing.wav", "start_s": 0, "end_s": 1}],
        "events": [{"name": "a", "t": 0, "steps": [{"tool": "scene.save"}, {"tool": "no.such"}]}]})");
    const Valid v = s.mcp<Valid>("sequence.validate", R"({"path":"bad.yun.seq.json"})");
    CHECK_FALSE(v.valid);
    CHECK(v.issues.size() == 6u);
    (void)s.mcp("sequence.play", R"({"path":"bad.yun.seq.json"})"); // structure is fine: it plays what it can
    s.step(2);
    const Status st = s.mcp("sequence.status", "{}");
    CHECK(std::ranges::count(st.events, std::string("error"), &Event::kind) == 2);
    CHECK_FALSE(s.call("sequence.play", R"({"path":"cut.yun.seq.json"})").has_value()); // one at a time
    (void)s.mcp("sequence.control", R"({"action":"stop"})");
    CHECK_FALSE(s.call("sequence.control", R"({"action":"seek","time_s":1})").has_value());
    CHECK_FALSE(s.call("sequence.play", R"({"path":"nothing.yun.seq.json"})").has_value());
    CHECK_FALSE(s.call("sequence.play", R"({"path":"../outside.yun.seq.json"})").has_value());

    (void)s.play(R"(,"paused":true,"watch":true)");
    (void)s.seek(1.0);
    REQUIRE(s.lamp() == 900.0f);
    std::string edited(kSequence);
    edited.replace(edited.find("\"intensity\": 900"), 16, "\"intensity\": 333");
    s.write("cut.yun.seq.json", edited);
    fs::last_write_time(s.tmp.dir / "cut.yun.seq.json", fs::file_time_type::clock::now() + std::chrono::seconds(5));
    s.step(20);
    CHECK(s.lamp() == 333.0f);
    CHECK(s.mcp("sequence.status", "{}").time_s == 1.0);
    s.write("cut.yun.seq.json", "{ broken"); // a bad save keeps the running version
    fs::last_write_time(s.tmp.dir / "cut.yun.seq.json", fs::file_time_type::clock::now() + std::chrono::seconds(9));
    s.step(20);
    CHECK(s.lamp() == 333.0f);
}

TEST_CASE("Unused triggers and sequences leave the picture bit-identical", "[runtime][sequencer][239][gpu]") {
    const auto picture = [](bool with) -> std::vector<yr::u8> {
        Session s(with ? "" : R"(, "enabled": false)", true);
        if (!s.ok) return {};
        for (int i = 0; i < 6; ++i) {
            s.step();
            REQUIRE(s.rt.render_frame().has_value());
        }
        if (with) { // a cutscene that played and was aborted leaves no trace either
            (void)s.play(R"(,"paused":true)");
            (void)s.mcp("sequence.control", R"({"action":"stop"})");
        }
        REQUIRE(s.rt.render_frame().has_value());
        s.rt.rhi_device()->wait_idle();
        auto rb = s.rt.rhi_device()->readback_texture(s.rt.aov_texture("lit"));
        REQUIRE(rb.has_value());
        CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
        return *rb;
    };
    const auto base = picture(false);
    if (base.empty()) SKIP("Headless Vulkan runtime unavailable");
    CHECK(picture(true) == base);
}

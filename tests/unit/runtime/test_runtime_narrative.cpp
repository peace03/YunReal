// Item 208 (Phase D1-d): narrative director / camera director / greybox telemetry in the runtime.
// Every D1-d component disabled keeps the frame bit-identical; scan-revealed clues fire graph
// nodes, narrative.act / .hint drive the graph and the hint escalation (level 2 highlights the
// clue); the camera director follows its target without entering walls, takes pushed shots and
// rejects bad requests; telemetry reports dwell / gaze and only writes .json files.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace narrative_rt_test {

struct Hint {
    yr::u32 level = 0;
    std::string target;
    std::string text;
};
struct Status {
    bool active = false;
    std::string error;
    std::vector<std::string> fired;
    std::string ending;
    std::string highlight;
    Hint hint;
    bool accepted = true;
};
struct CamStats {
    yr::u32 frames = 0;
    yr::u32 penetration_frames = 0;
    yr::u32 transitions = 0;
};
struct Cam {
    std::string entity;
    std::string active;
    std::array<yr::f32, 3> position{};
    CamStats stats;
};
struct CamStatus {
    bool active = false;
    std::vector<Cam> cameras;
    yr::u32 pushed = 0;
};
struct Telemetry {
    yr::u32 samples = 0;
    yr::u32 gaze_hits = 0;
    std::vector<yr::f32> dwell_s;
};
struct Look {
    bool accepted = false;
    bool free_look = false;
    yr::f32 yaw_deg = 0.0f;
};

} // namespace narrative_rt_test

namespace {

namespace fs = std::filesystem;
using namespace narrative_rt_test;

struct TempDirGuard {
    fs::path dir;
    TempDirGuard() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = fs::temp_directory_path() / ("yr_runtime_narrative_test_" + std::to_string(stamp));
        fs::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

constexpr yr::u32 kW = 160;
constexpr yr::u32 kH = 96;

// Two clues, one deduction, two endings (the second locks the first out).
constexpr std::string_view kGraph = R"({
  "schema": "yunreal.narrative/1", "id": "rt_case", "title": "runtime test", "goal_ending": "end_good",
  "locations": ["hall"], "facts": [], "meters": [{"id": "trust", "initial": 10}],
  "nodes": [
    {"id": "c_mark", "kind": "clue", "title": "Mark", "location": "hall",
     "hints": ["Look around.", "Something on the floor.", "Scan the mark."]},
    {"id": "c_note", "kind": "clue", "title": "Note", "location": "hall", "requires_all": ["c_mark"]},
    {"id": "d_why", "kind": "deduction", "title": "Why", "requires_all": ["c_mark", "c_note"],
     "meter_add": [{"meter": "trust", "delta": 20}]},
    {"id": "end_good", "kind": "ending", "title": "Good", "requires_all": ["d_why"],
     "meter_min": [{"meter": "trust", "value": 25}]},
    {"id": "end_bad", "kind": "ending", "title": "Bad"}
  ]})";

std::string scene_json(std::string_view extra) {
    std::string s = R"({ "version": "1.0", "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 1.5, 6] },
        "Camera": { "fov_deg": 60.0, "primary": true }__CAMDIR__ } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-50, 30, 0] },
        "DirectionalLight": { "intensity_lux": 30000.0, "cast_shadows": true } } },
    { "id": "Floor", "components": { "Transform": { "position": [0, -0.1, 0] },
        "RigidBody": { "motion_type": "static" }, "Collider": { "shape": "box", "half_extents": [10, 0.1, 10] } } },
    { "id": "FloorMesh", "parent": "Floor", "components": { "Transform": { "scale": [20, 0.2, 20] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } },
    { "id": "Wall", "components": { "Transform": { "position": [0, 1.4, -1.0] },
        "RigidBody": { "motion_type": "static" }, "Collider": { "shape": "box", "half_extents": [4, 1.4, 0.1] } } },
    { "id": "WallMesh", "parent": "Wall", "components": { "Transform": { "scale": [8, 2.8, 0.2] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } },
    { "id": "Hero", "components": { "Transform": { "position": [0, 0.9, 0.8], "rotation_euler_deg": [0, 0, 0] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } })";
    s += extra;
    s += "\n] }";
    return s;
}

fs::path write_scene(const fs::path& dir, std::string_view name, std::string_view extra, std::string_view camdir = "") {
    {
        std::ofstream g(dir / "rt_case.yun.narrative.json", std::ios::binary | std::ios::trunc);
        g << kGraph;
    }
    std::string text = scene_json(extra);
    text.replace(text.find("__CAMDIR__"), 10, camdir);
    const auto path = dir / (std::string(name) + ".yun.scene.json");
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    out << text;
    return path;
}

constexpr std::string_view kClueMeshes = R"(,
    { "id": "Mark", "components": { "Transform": { "position": [1.0, 0.05, 1.5], "scale": [0.3, 0.1, 0.3] },
        "MeshRenderer": { "mesh": "procedural://uv_sphere", "visible": true }__MARK__ } },
    { "id": "Note", "components": { "Transform": { "position": [-1.0, 0.05, 1.5], "scale": [0.3, 0.1, 0.3] },
        "MeshRenderer": { "mesh": "procedural://uv_sphere", "visible": true }__NOTE__ } })";

std::string clues(std::string_view mark, std::string_view note, std::string_view tail) {
    std::string s(kClueMeshes);
    s.replace(s.find("__MARK__"), 8, mark);
    s.replace(s.find("__NOTE__"), 8, note);
    return s + std::string(tail);
}

struct Session {
    yr::runtime::EngineRuntime rt;
    bool ok = false;
    explicit Session(const fs::path& scene) {
        ok = rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = true,
                            .enable_audio = false, .enable_animation = false, .enable_scripts = false,
                            .enable_rt_gi = false, .enable_particles = false, .width = kW, .height = kH})
                 .has_value();
        if (ok) REQUIRE(rt.load_scene_file(scene).has_value());
    }
    void frames(int n, bool step = true) {
        for (int i = 0; i < n; ++i) {
            if (step) REQUIRE(rt.step_simulation(1, 1.0f / 60.0f, 7).has_value());
            REQUIRE(rt.render_frame().has_value());
        }
    }
    std::vector<yr::u8> read() {
        rt.rhi_device()->wait_idle();
        auto rb = rt.rhi_device()->readback_texture(rt.aov_texture("lit"));
        REQUIRE(rb.has_value());
        return *rb;
    }
    yr::Result<std::string> call(std::string_view tool, std::string_view params) {
        return rt.mcp_registry().invoke(tool, params);
    }
    template <typename T>
    T mcp(std::string_view tool, std::string_view params) {
        auto r = call(tool, params);
        INFO(tool << " " << params);
        if (!r) FAIL(r.error().message << ": " << r.error().detail);
        T v{};
        REQUIRE_FALSE(glz::read<glz::opts{.error_on_unknown_keys = false}>(v, *r));
        return v;
    }
};

bool has(const std::vector<std::string>& v, std::string_view s) { return std::ranges::find(v, s) != v.end(); }

} // namespace

TEST_CASE("Runtime narrative: all D1-d components disabled is bit-identical", "[runtime][narrative][208][gpu]") {
    TempDirGuard tmp;
    std::vector<yr::u8> base;
    {
        Session s(write_scene(tmp.dir, "base", clues("", "", "")));
        if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
        s.frames(6);
        base = s.read();
    }
    Session s(write_scene(tmp.dir, "off",
                          clues(R"(, "NarrativeClue": { "enabled": false, "node": "c_mark" })",
                                R"(, "NarrativeClue": { "enabled": false, "node": "c_note" })", R"(,
    { "id": "Story", "components": { "NarrativeDirector": { "enabled": false, "graph": "rt_case.yun.narrative.json" } } },
    { "id": "Shot", "components": { "Transform": { "position": [3, 2, 3] }, "CameraShot": { "active": false } } },
    { "id": "Tele", "components": { "GreyboxTelemetry": { "enabled": false, "target": "Hero" } } })"),
                          R"(, "CameraDirector": { "enabled": false, "target": "Hero" })"));
    s.frames(6);
    CHECK(s.read() == base);
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
    CHECK_FALSE(s.mcp<Status>("narrative.status", "{}").active);
    CHECK_FALSE(s.call("narrative.act", R"({"node":"c_mark"})").has_value());
    CHECK_FALSE(s.call("camera.telemetry", "{}").has_value());
}

TEST_CASE("Runtime narrative: scan fires clues, act / hint drive the graph and the hint highlight",
          "[runtime][narrative][208][gpu]") {
    TempDirGuard tmp;
    Session s(write_scene(tmp.dir, "story",
                          clues(R"(, "NarrativeClue": { "node": "c_mark" }, "ForensicScannable": { "category": "evidence" })",
                                R"(, "NarrativeClue": { "node": "c_note" })", R"(,
    { "id": "Scanner", "components": { "Transform": {}, "ForensicScan": { "active": false } } },
    { "id": "Story", "components": { "NarrativeDirector": { "graph": "rt_case.yun.narrative.json",
        "hint_thresholds_s": [0.2, 0.4, 0.6] } } })")));
    if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
    s.frames(2);
    Status st = s.mcp<Status>("narrative.status", "{}");
    REQUIRE(st.active);
    CHECK(st.error.empty());
    CHECK(st.fired.empty());
    CHECK(st.hint.target == "c_mark");

    // Hints escalate with idle simulated time; level 2 highlights the clue entity.
    s.frames(30); // 0.5 s
    st = s.mcp<Status>("narrative.status", "{}");
    CHECK(st.hint.level == 2u);
    CHECK(st.hint.text == "Something on the floor.");
    CHECK(st.highlight == "Mark");

    // The forensic scan reveals the scannable clue -> c_mark fires, hints reset.
    (void)s.mcp<Status>("forensics.scan", R"({"active":true,"origin_camera":false,"origin":[0,0.5,1.5],"wave_speed_mps":0})");
    s.frames(3);
    st = s.mcp<Status>("narrative.status", "{}");
    CHECK(has(st.fired, "c_mark"));
    CHECK(st.hint.level == 0u);
    CHECK(st.highlight.empty());

    // Locked node: rejected (not an error); unknown node: error; deduction then ending.
    CHECK_FALSE(s.mcp<Status>("narrative.act", R"({"node":"d_why"})").accepted);
    CHECK_FALSE(s.call("narrative.act", R"({"node":"no_such_node"})").has_value());
    CHECK_FALSE(s.call("narrative.hint", R"({"seconds":-1})").has_value());
    CHECK(s.mcp<Status>("narrative.act", R"({"node":"c_note"})").accepted);
    CHECK(s.mcp<Status>("narrative.act", R"({"node":"d_why"})").accepted);
    st = s.mcp<Status>("narrative.act", R"({"node":"end_good"})");
    CHECK(st.accepted);
    CHECK(st.ending == "end_good");
    CHECK_FALSE(s.mcp<Status>("narrative.act", R"({"node":"end_bad"})").accepted);
    // Reset replays from the start; the director keeps the fired list for saving.
    st = s.mcp<Status>("narrative.act", R"({"reset":true})");
    CHECK(st.fired.empty());
    CHECK(st.ending.empty());

    // Ink export: in memory, only .ink paths, graph relative to the scene folder.
    auto ink = s.call("narrative.export_ink", R"({"graph":"rt_case.yun.narrative.json"})");
    REQUIRE(ink.has_value());
    CHECK(ink->find("=== hub ===") != std::string::npos);
    CHECK_FALSE(s.call("narrative.export_ink", R"({"path":"x.txt"})").has_value());
    CHECK_FALSE(s.call("narrative.export_ink", R"({"graph":"../outside.json"})").has_value());
    const std::string ink_path = (tmp.dir / "case.ink").generic_string();
    REQUIRE(s.call("narrative.export_ink", R"({"path":")" + ink_path + "\"}").has_value());
    CHECK(fs::file_size(tmp.dir / "case.ink") > 100u);
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("Runtime camera director: follows the target without entering walls, shots and telemetry",
          "[runtime][narrative][camera][208][gpu]") {
    TempDirGuard tmp;
    // Hero faces +z, so the explore camera sits behind it at -z, toward the wall.
    Session s(write_scene(tmp.dir, "cam", R"(,
    { "id": "Shot", "components": { "Transform": { "position": [3, 2, -3], "rotation_euler_deg": [-15, 135, 0] },
        "CameraShot": { "active": false, "fov_deg": 45 } } },
    { "id": "Tele", "components": { "GreyboxTelemetry": { "target": "Hero", "origin": [-4, -4], "cell_m": 0.5,
        "cells_x": 16, "cells_z": 16 } } })",
                          R"(, "CameraDirector": { "target": "Hero", "arm_length": 3.0 })"));
    if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
    s.frames(20);
    CamStatus cs = s.mcp<CamStatus>("camera.status", "{}");
    REQUIRE(cs.cameras.size() == 1u);
    CHECK(cs.cameras[0].entity == "Cam");
    CHECK(cs.cameras[0].active == "explore");
    CHECK(cs.cameras[0].stats.penetration_frames == 0u);
    // Facing 0 => camera behind the hero at -z, at most the arm away.
    CHECK(cs.cameras[0].position[2] < 0.8f);

    // The wall at z = -1 cuts the 3 m arm: the camera stays in front of it (z > -0.9).
    CHECK(cs.cameras[0].position[2] > -0.9f);
    cs = s.mcp<CamStatus>("camera.director", R"({"push":"dialogue","partner":"Shot"})");
    CHECK(cs.pushed > 0u);
    s.frames(45);
    cs = s.mcp<CamStatus>("camera.status", "{}");
    CHECK(cs.cameras[0].active == "dialogue");
    CHECK(cs.cameras[0].stats.transitions >= 1u);
    cs = s.mcp<CamStatus>("camera.director", R"({"push":"cutscene","shot_entity":"Shot"})");
    s.frames(45);
    cs = s.mcp<CamStatus>("camera.status", "{}");
    CHECK(cs.cameras[0].active == "cutscene");
    CHECK(std::abs(cs.cameras[0].position[0] - 3.0f) < 0.05f);
    CHECK(cs.cameras[0].stats.penetration_frames == 0u);
    (void)s.mcp<CamStatus>("camera.director", R"({"clear":true})");
    s.frames(45);
    CHECK(s.mcp<CamStatus>("camera.status", "{}").cameras[0].active == "explore");
    // Bad requests.
    CHECK_FALSE(s.call("camera.director", R"({"push":"orbit"})").has_value());
    CHECK_FALSE(s.call("camera.director", R"({"push":"cutscene","position":[1e40,0,0]})").has_value());

    // scene.patch re-creates every entity: the director and the telemetry carry over by name.
    const yr::u32 frames_before = s.mcp<CamStatus>("camera.status", "{}").cameras[0].stats.frames;
    REQUIRE(s.call("scene.patch",
                   R"({"patch":[{"op":"replace","path":"/entities/0/components/Camera/fov_deg","value":61}]})")
                .has_value());
    s.frames(5);
    cs = s.mcp<CamStatus>("camera.status", "{}");
    REQUIRE(cs.cameras.size() == 1u);
    CHECK(cs.cameras[0].stats.frames >= frames_before + 5u);

    // Telemetry: dwell at the hero's cell, gaze hits; only .json outputs.
    const Telemetry t = s.mcp<Telemetry>("camera.telemetry", R"({"route":false})");
    CHECK(t.samples > 10u);
    CHECK(t.gaze_hits > 0u);
    REQUIRE(t.dwell_s.size() == 256u);
    const yr::f32 hero_cell = t.dwell_s[static_cast<std::size_t>(((0.8f + 4.0f) / 0.5f)) * 16u + 8u];
    CHECK(hero_cell > 0.5f);
    CHECK_FALSE(s.call("camera.telemetry", R"({"path":"heat.exe"})").has_value());
    const std::string out = (tmp.dir / "heat.json").generic_string();
    REQUIRE(s.call("camera.telemetry", R"({"path":")" + out + "\"}").has_value());
    CHECK(fs::file_size(tmp.dir / "heat.json") > 100u);
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("Runtime camera look: orbits the explore camera, recenters, refused while a shot owns it",
          "[runtime][narrative][camera][g1_5][gpu]") {
    TempDirGuard tmp;
    Session s(write_scene(tmp.dir, "look", "", R"(, "CameraDirector": { "target": "Hero", "arm_length": 3.0 })"));
    if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
    s.frames(20);
    const yr::f32 yaw0 = s.mcp<Look>("camera.look", "{}").yaw_deg;
    // A quarter turn: the wall behind the hero cut the arm before, the open side does not.
    CHECK(s.mcp<Look>("camera.look", R"({"yaw_delta_deg":90})").accepted);
    s.frames(45);
    const Look turned = s.mcp<Look>("camera.look", "{}");
    CHECK(turned.free_look);
    CHECK(std::abs(std::remainder(turned.yaw_deg - yaw0, 360.0f)) > 60.0f);
    CHECK(s.mcp<CamStatus>("camera.status", "{}").cameras[0].stats.penetration_frames == 0u);
    // Dialogue owns the camera: dropped, not queued.
    (void)s.mcp<CamStatus>("camera.director", R"({"push":"dialogue","partner":"Wall"})");
    s.frames(2);
    CHECK_FALSE(s.mcp<Look>("camera.look", R"({"yaw_delta_deg":90})").accepted);
    (void)s.mcp<CamStatus>("camera.director", R"({"clear":true})");
    s.frames(45);
    const Look recentered = s.mcp<Look>("camera.look", R"({"recenter":true})");
    CHECK(recentered.accepted);
    CHECK_FALSE(recentered.free_look);
    CHECK_FALSE(s.call("camera.look", R"({"yaw_delta_deg":1e400})").has_value());
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("Runtime narrative: a transition with a saved scene replays the progress of the save",
          "[runtime][narrative][world_stream][g1_5][gpu]") {
    TempDirGuard tmp;
    const fs::path scene = write_scene(tmp.dir, "save", clues("", "", R"(,
    { "id": "Story", "components": { "NarrativeDirector": { "graph": "rt_case.yun.narrative.json" } } })"));
    Session s(scene);
    if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
    s.frames(2);
    CHECK(s.mcp<Status>("narrative.act", R"({"node":"c_mark"})").accepted);
    s.frames(1);
    const std::string saved = *yr::ecs::save_scene_json(s.rt.world(), s.rt.active_scene_settings());
    CHECK(s.mcp<Status>("narrative.act", R"({"node":"c_note"})").accepted);
    s.frames(1);

    const auto go = [&](std::string json) {
        REQUIRE(s.rt.begin_scene_transition({.scene_path = scene.string(), .scene_json = std::move(json), .fade_s = 0.0f}).has_value());
        for (int i = 0; i < 20000 && s.rt.scene_transition().active; ++i) REQUIRE(s.rt.render_frame().has_value());
        REQUIRE_FALSE(s.rt.scene_transition().active);
        s.frames(2);
        return s.mcp<Status>("narrative.status", "{}").fired;
    };
    CHECK(go(saved) == std::vector<std::string>{"c_mark"}); // the save, not the state left behind
    CHECK(go({}).empty());                                   // the file: a new game
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
}

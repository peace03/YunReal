// Item 205 (Phase D1-c): forensic scan / hologram / overlay passes reach final_ldr, forensic
// components that are all off keep the frame bit-identical, a Destructible breaks into its
// pre-fractured shards, and the timeline scrubs back and forth to the same pose hash.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/components.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace forensics_test {

struct TimelineJson {
    std::vector<std::string> hashes;
    yr::u32 keyframes = 0;
    bool scrubbing = false;
};
struct StatusJson {
    TimelineJson timeline;
    yr::u32 shards_drawn = 0;
    yr::f64 last_break_ms = 0.0;
};

} // namespace forensics_test

namespace {

using forensics_test::StatusJson;

struct TempDirGuard {
    std::filesystem::path dir;
    TempDirGuard() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() / ("yr_runtime_forensics_test_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

constexpr yr::u32 kW = 160;
constexpr yr::u32 kH = 96;
constexpr int kFrames = 6;

std::string scene_json(std::string_view extra) {
    std::string s = R"({ "version": "1.0", "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 1.5, 6] },
        "Camera": { "fov_deg": 60.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-50, 30, 0] },
        "DirectionalLight": { "intensity_lux": 30000.0, "cast_shadows": true } } },
    { "id": "Floor", "components": { "Transform": { "position": [0, -0.1, 0], "scale": [20, 0.2, 20] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true },
        "Collider": { "shape": "box", "half_extents": [0.5, 0.5, 0.5] } } },
    { "id": "Crate", "components": { "Transform": { "position": [-1.5, 0.5, 0] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } })";
    s += extra;
    s += "\n] }";
    return s;
}

std::filesystem::path write_scene(const std::filesystem::path& dir, std::string_view name, std::string_view extra) {
    const auto path = dir / (std::string(name) + ".yun.scene.json");
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    const std::string text = scene_json(extra);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    return path;
}

// Everything off: inactive scan, disabled scannable / overlay / hologram / timeline / destructible.
constexpr std::string_view kAllOff = R"(,
    { "id": "Scanner", "components": { "Transform": {}, "ForensicScan": { "active": false } } },
    { "id": "Clue", "components": { "Transform": { "position": [1.2, 0.4, 0.5] },
        "MeshRenderer": { "mesh": "procedural://uv_sphere", "visible": true },
        "ForensicScannable": { "enabled": false, "category": "evidence" },
        "ForensicOverlay": { "enabled": false, "text": "A-1" } } },
    { "id": "Holo", "components": { "Transform": { "position": [0, 1, -1] },
        "ForensicHologram": { "enabled": false, "mesh": "procedural://uv_sphere" } } },
    { "id": "Timeline", "components": { "ForensicTimeline": { "enabled": false } } },
    { "id": "Pane", "components": { "Transform": { "position": [0.3, 0.9, 1.0], "scale": [1.2, 1.8, 0.012] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true },
        "Destructible": { "enabled": false } } })";

constexpr std::string_view kScan = R"(,
    { "id": "Scanner", "components": { "Transform": {}, "ForensicScan": { "active": true, "wave_speed_mps": 0 } } },
    { "id": "Clue", "components": { "Transform": { "position": [1.2, 0.4, 0.5] },
        "MeshRenderer": { "mesh": "procedural://uv_sphere", "visible": true },
        "ForensicScannable": { "category": "evidence" } } })";

constexpr std::string_view kHoloOverlay = R"(,
    { "id": "Holo", "components": { "Transform": { "position": [0, 1, -1] },
        "ForensicHologram": { "mesh": "procedural://uv_sphere", "intensity": 2.0 } } },
    { "id": "Note", "components": { "Transform": { "position": [1.2, 0.4, 0.5] },
        "ForensicOverlay": { "text": "A-1", "detail": "shell", "trajectory": [[-2, 1, 0], [2, 1.5, -2]] } } })";

constexpr std::string_view kGlass = R"(,
    { "id": "Timeline", "components": { "ForensicTimeline": { "record_hz": 30, "duration_s": 10 } } },
    { "id": "Pane", "components": { "Transform": { "position": [0.3, 0.9, 1.0], "scale": [1.2, 1.8, 0.012] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true },
        "Destructible": { "pieces": 32, "impulse": 1.5 } } })";

struct Session {
    yr::runtime::EngineRuntime rt;
    bool ok = false;
    explicit Session(const std::filesystem::path& scene, bool physics = false) {
        ok = rt.initialize({.headless = true,
                            .enable_validation = true,
                            .enable_rhi = true,
                            .enable_physics = physics,
                            .enable_audio = false,
                            .enable_animation = false,
                            .enable_scripts = false,
                            .enable_rt_gi = false,
                            .enable_particles = false,
                            .width = kW,
                            .height = kH})
                 .has_value();
        if (ok) REQUIRE(rt.load_scene_file(scene).has_value());
    }
    void frames(int n, bool step = false) {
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
    bool ran(std::string_view prefix) const {
        return std::ranges::any_of(rt.last_pass_reports(), [&](const auto& p) { return p.pass_name.starts_with(prefix); });
    }
    std::string mcp(std::string_view tool, std::string_view params) {
        auto r = rt.mcp_registry().invoke(tool, params);
        REQUIRE(r.has_value());
        return *r;
    }
};

std::vector<yr::u8> render_ldr(const std::filesystem::path& scene) {
    Session s(scene);
    if (!s.ok) return {};
    s.frames(kFrames);
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
    return s.read();
}

int max_diff(const std::vector<yr::u8>& a, const std::vector<yr::u8>& b) {
    REQUIRE(a.size() == b.size());
    int m = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (i % 4u != 3u) m = std::max(m, std::abs(int(a[i]) - int(b[i])));
    }
    return m;
}

StatusJson parse(const std::string& s) {
    StatusJson st;
    REQUIRE_FALSE(glz::read<glz::opts{.error_on_unknown_keys = false}>(st, s));
    return st;
}

} // namespace

TEST_CASE("Runtime forensics: all components off is bit-identical, scan / hologram / overlay change final_ldr",
          "[runtime][forensics][205][gpu]") {
    TempDirGuard tmp;
    // The base scene carries the scannable sphere / pane meshes of kAllOff as plain meshes.
    const auto base = render_ldr(write_scene(tmp.dir, "base", R"(,
    { "id": "Clue", "components": { "Transform": { "position": [1.2, 0.4, 0.5] },
        "MeshRenderer": { "mesh": "procedural://uv_sphere", "visible": true } } },
    { "id": "Pane", "components": { "Transform": { "position": [0.3, 0.9, 1.0], "scale": [1.2, 1.8, 0.012] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } })"));
    if (base.empty()) SKIP("Headless Vulkan runtime unavailable");

    SECTION("everything off: no forensic pass, byte-identical") {
        Session s(write_scene(tmp.dir, "off", kAllOff));
        s.frames(kFrames);
        CHECK_FALSE(s.ran("forensic_"));
        CHECK(s.read() == base);
        CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
    }
    SECTION("scan: mask + composite passes outline the scannable") {
        Session s(write_scene(tmp.dir, "scan", kScan));
        s.frames(kFrames);
        CHECK(s.ran("forensic_scan_mask"));
        CHECK(s.ran("forensic_scan_composite"));
        CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
        const auto img = s.read();
        CHECK(max_diff(img, render_ldr(write_scene(tmp.dir, "scan_base", R"(,
    { "id": "Clue", "components": { "Transform": { "position": [1.2, 0.4, 0.5] },
        "MeshRenderer": { "mesh": "procedural://uv_sphere", "visible": true } } })"))) > 40);
    }
    SECTION("hologram + overlay passes") {
        Session s(write_scene(tmp.dir, "holo", kHoloOverlay));
        s.frames(kFrames);
        CHECK(s.ran("forensic_holo_depth"));
        CHECK(s.ran("forensic_holo"));
        CHECK(s.ran("forensic_overlay"));
        CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
        CHECK(max_diff(s.read(), render_ldr(write_scene(tmp.dir, "holo_base", ""))) > 40);
    }
}

TEST_CASE("Runtime forensics: glass breaks into pre-fractured shards, timeline scrub is deterministic",
          "[runtime][forensics][205][gpu][physics]") {
    TempDirGuard tmp;
    Session s(write_scene(tmp.dir, "glass", kGlass), true);
    if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
    s.frames(3, true);
    const std::string before = s.mcp("forensics.status", "{}");
    CHECK(before.find("\"prefractured\":true") != std::string::npos);
    const StatusJson br = parse(s.mcp("forensics.break", R"({"entity":"Pane"})"));
    CHECK(br.last_break_ms >= 0.0);
    s.frames(45, true); // 0.75 s of falling shards
    const StatusJson st = parse(s.mcp("forensics.status", "{}"));
    CHECK(st.shards_drawn == 32u);
    CHECK(st.timeline.keyframes >= 20u);
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);

    // Scrub 0.6 -> 0.1 -> 0.6 s: same pose hash; the simulation holds while scrubbing.
    const StatusJson tl = parse(
        s.mcp("forensics.timeline", R"({"mode":"scrub","time_s":0.6,"hash_times":[0.6,0.1,0.6,1.0]})"));
    REQUIRE(tl.timeline.hashes.size() == 4u);
    CHECK(tl.timeline.hashes[0] == tl.timeline.hashes[2]);
    CHECK(tl.timeline.hashes[0] != tl.timeline.hashes[1]);
    s.frames(4, true);
    const StatusJson sc = parse(s.mcp("forensics.status", "{}"));
    CHECK(sc.timeline.scrubbing);
    CHECK(sc.timeline.keyframes == st.timeline.keyframes + 0u); // nothing recorded while scrubbing
    (void)s.mcp("forensics.timeline", R"({"mode":"record"})");
    s.frames(2, true);
    CHECK_FALSE(parse(s.mcp("forensics.status", "{}")).timeline.scrubbing);
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("Runtime forensics: prewarm leaves no pipeline for the first scan; High preset is as authored",
          "[runtime][forensics][g1_5][gpu]") {
    TempDirGuard tmp;
    std::string extra(kScan);
    extra.replace(extra.find("\"active\": true"), 14, "\"active\": false");
    Session s(write_scene(tmp.dir, "warm", extra));
    if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
    REQUIRE(s.rt.prewarm_frames().has_value());
    s.frames(2);
    CHECK_FALSE(s.ran("forensic_")); // ready, but nothing is drawn yet
    const auto plain = s.read();
    const auto before = s.rt.rhi_device()->pipeline_create_counters().created;
    (void)s.mcp("forensics.scan", R"({"active":true,"wave_speed_mps":0})");
    s.frames(3);
    CHECK(s.ran("forensic_scan_composite"));
    CHECK(s.rt.rhi_device()->pipeline_create_counters().created == before);

    using yr::runtime::QualityPreset;
    (void)s.mcp("forensics.scan", R"({"active":false})");
    CHECK(s.rt.quality_preset() == QualityPreset::High);
    s.rt.set_quality_preset(QualityPreset::Low);
    s.frames(kFrames);
    CHECK(max_diff(s.read(), plain) > 0);
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
}

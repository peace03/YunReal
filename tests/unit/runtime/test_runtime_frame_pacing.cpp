// Phase B2 (item 180) frame-pacing QA: persistent pipeline cache, scene prewarm (no first-use
// pipelines), per-frame heap counts, P99 in render.profile_frame and the profile zone trace.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/core/heap_stats.hpp"
#include "yunreal/core/profile.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

namespace {

struct TempDirGuard {
    std::filesystem::path dir;
    explicit TempDirGuard(std::string_view tag) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() /
              ("yr_frame_pacing_" + std::string(tag) + "_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

std::filesystem::path write_scene(const std::filesystem::path& dir) {
    const auto scene = dir / "pacing.yun.scene.json";
    std::ofstream out(scene, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    out << R"({
  "version": "1.0",
  "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 2, 8] },
        "Camera": { "fov_deg": 60.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-50, 20, 0] },
        "DirectionalLight": { "intensity_lux": 60000.0, "cast_shadows": true } } },
    { "id": "A", "components": { "Transform": {}, "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } },
    { "id": "B", "components": { "Transform": { "position": [2, 0, 0] },
        "MeshRenderer": { "mesh": "procedural://uv_sphere", "visible": true } } },
    { "id": "C", "components": { "Transform": { "position": [0, -1, 0], "scale": [8, 1, 8] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } }
  ]
})";
    return scene;
}

yr::runtime::RuntimeConfig make_config(const std::filesystem::path& cache_dir = {}) {
    return {.headless = true,
            .enable_validation = true,
            .enable_rhi = true,
            .enable_physics = false,
            .enable_audio = false,
            .enable_animation = false,
            .enable_scripts = false,
            .enable_particles = false,
            .enable_hot_reload = false,
            .width = 96,
            .height = 64,
            .pipeline_cache_dir = cache_dir};
}

std::string read_text(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

} // namespace

TEST_CASE("Runtime: the pipeline cache is saved at shutdown and fed back on the next start",
          "[runtime][phase-b2][pipeline-cache][gpu]") {
    TempDirGuard tmp("pso_cache");
    const auto scene = write_scene(tmp.dir);
    const auto cache_dir = tmp.dir / "cache";
    {
        yr::runtime::EngineRuntime rt;
        if (!rt.initialize(make_config(cache_dir))) {
            SKIP("Headless Vulkan runtime unavailable");
        }
        REQUIRE(rt.load_scene_file(scene).has_value());
        auto cold = rt.profile_frame(yr::ai_bridge::ProfileFrameRequest{.frames = 2, .warmup_frames = 0});
        REQUIRE(cold.has_value());
        CHECK(cold->pipeline_cache_enabled);
        CHECK(cold->pipeline_cache_loaded_bytes == 0u); // empty folder: cold start
        CHECK(cold->pipelines_created_total > 0u);
        rt.shutdown();
    }
    yr::usize files = 0;
    for (const auto& e : std::filesystem::directory_iterator(cache_dir)) {
        CHECK(e.path().extension() == ".yrpc");
        CHECK(e.file_size() > 0u);
        ++files;
    }
    REQUIRE(files == 1u);

    yr::runtime::EngineRuntime rt;
    REQUIRE(rt.initialize(make_config(cache_dir)));
    REQUIRE(rt.load_scene_file(scene).has_value());
    auto warm = rt.profile_frame(yr::ai_bridge::ProfileFrameRequest{.frames = 1, .warmup_frames = 0});
    REQUIRE(warm.has_value());
    CHECK(warm->pipeline_cache_loaded_bytes > 0u);

    // A corrupt file is ignored (cold start), never fed to the driver.
    rt.shutdown();
    for (const auto& e : std::filesystem::directory_iterator(cache_dir)) {
        std::ofstream(e.path(), std::ios::binary | std::ios::trunc) << "not a pipeline cache";
    }
    yr::runtime::EngineRuntime rt2;
    REQUIRE(rt2.initialize(make_config(cache_dir)));
    REQUIRE(rt2.load_scene_file(scene).has_value());
    auto corrupt = rt2.profile_frame(yr::ai_bridge::ProfileFrameRequest{.frames = 1, .warmup_frames = 0});
    REQUIRE(corrupt.has_value());
    CHECK(corrupt->pipeline_cache_loaded_bytes == 0u);
}

TEST_CASE("Runtime: prewarm creates every pipeline before the first visible frame",
          "[runtime][phase-b2][prewarm][gpu]") {
    TempDirGuard tmp("prewarm");
    const auto scene = write_scene(tmp.dir);
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize(make_config())) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    REQUIRE(rt.load_scene_file(scene).has_value());
    auto created = rt.prewarm_frames(2);
    REQUIRE(created.has_value()); // 0 here: this scene only uses pipelines built at initialization

    auto first = rt.profile_frame(
        yr::ai_bridge::ProfileFrameRequest{.frames = 4, .warmup_frames = 0, .include_samples = true});
    REQUIRE(first.has_value());
    CHECK(first->pipelines_created == 0u); // no first-use stutter left
    REQUIRE(first->frame_pipelines.size() == 4u);
    REQUIRE(first->frame_model_uploads.size() == 4u);
    CHECK(first->frame_model_uploads[0] == 0u);
    CHECK(first->validation_errors == 0u);
}

TEST_CASE("Runtime: profile_frame reports P99, per-frame heap allocations and a zone trace",
          "[runtime][phase-b2][profile][gpu]") {
    TempDirGuard tmp("profile");
    const auto scene = write_scene(tmp.dir);
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize(make_config())) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    REQUIRE(rt.load_scene_file(scene).has_value());
    const auto trace = tmp.dir / "pacing.trace.json";
    auto r = rt.profile_frame(yr::ai_bridge::ProfileFrameRequest{
        .frames = 20, .warmup_frames = 4, .include_samples = true, .trace_path = trace.string()});
    REQUIRE(r.has_value());
    CHECK(r->frames_sampled == 20u);
    CHECK(r->warmup_frames == 4u);
    CHECK(r->p99_ms >= r->p95_ms);
    CHECK(r->p99_ms <= r->max_ms);
    CHECK(r->frame_ms.size() == 20u);

    // This executable links yr::heap_tracking: frames are counted, and the steady state of this
    // five-entity scene stays far under the budget (a per-draw allocation regression breaks it).
    CHECK(r->heap_tracking_active);
    CHECK(r->heap_allocs_p50 > 0u);
    CHECK(r->heap_allocs_p99 < 20000u);
    CHECK(r->pipelines_created == 0u); // steady state after warmup

    REQUIRE(std::filesystem::exists(trace));
    CHECK(r->trace_zones > 0u);
    const std::string json = read_text(trace);
    CHECK(json.find("\"traceEvents\"") != std::string::npos);
    CHECK(json.find("\"render_frame\"") != std::string::npos);
    CHECK(json.find("\"heap_allocs\"") != std::string::npos);
    CHECK_FALSE(yr::profile::capture_active());
    CHECK_FALSE(yr::core::heap_tracking_enabled()); // restored after the profile
}

TEST_CASE("Profile: nested zones are captured with depth, heap counts and frame marks",
          "[core][phase-b2][profile]") {
    yr::profile::begin_capture(64);
    REQUIRE(yr::profile::capture_active());
    {
        YR_PROFILE_SCOPE("outer");
        {
            YR_PROFILE_SCOPE("inner");
        }
        yr::profile::frame_mark();
    }
    const yr::profile::Capture cap = yr::profile::end_capture();
    CHECK_FALSE(yr::profile::capture_active());
    REQUIRE(cap.zones.size() == 2u);
    CHECK(cap.frame_marks_ns.size() == 1u);
    CHECK(cap.dropped == 0u);
    const yr::profile::ZoneEvent* outer = nullptr;
    const yr::profile::ZoneEvent* inner = nullptr;
    for (const auto& z : cap.zones) {
        (std::string_view(z.site->name) == "outer" ? outer : inner) = &z;
    }
    REQUIRE(outer != nullptr);
    REQUIRE(inner != nullptr);
    CHECK(std::string_view(inner->site->name) == "inner");
    CHECK(outer->depth == 0u);
    CHECK(inner->depth == 1u);
    CHECK(inner->begin_ns >= outer->begin_ns);
    CHECK(inner->end_ns <= outer->end_ns);
    const std::string json = yr::profile::to_chrome_trace_json(cap);
    CHECK(json.find("\"outer\"") != std::string::npos);
    CHECK(json.find("\"inner\"") != std::string::npos);

    // Outside a capture zones record nothing.
    { YR_PROFILE_SCOPE("ignored"); }
    yr::profile::begin_capture(1);
    { YR_PROFILE_SCOPE("a"); }
    { YR_PROFILE_SCOPE("b"); } // past the per-thread limit: dropped, never a reallocation
    const auto limited = yr::profile::end_capture();
    CHECK(limited.zones.size() == 1u);
    CHECK(limited.dropped == 1u);
}

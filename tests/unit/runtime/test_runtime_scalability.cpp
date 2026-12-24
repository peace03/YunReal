// Phase G4-c: --force-no-rt fallback, preset render scale and the untouched High preset, end to end.
#include "yunreal/runtime/engine_runtime.hpp"

#include "yunreal/rhi/rhi_device.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace yr;

namespace {

constexpr std::string_view kScene = R"({
  "version": "1.0",
  "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 1.4, 4], "rotation_euler_deg": [-15, 0, 0] },
        "Camera": { "fov_deg": 60.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-80, 10, 0] },
        "DirectionalLight": { "intensity_lux": 90000.0, "cast_shadows": true } } },
    { "id": "Floor", "components": { "Transform": { "position": [0, -0.1, 0], "scale": [10, 0.2, 10] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } },
    { "id": "Wall", "components": { "Transform": { "position": [-1.6, 1, 0], "scale": [0.2, 2, 6] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } }
  ]
})";

constexpr u32 kWidth = 256;
constexpr u32 kHeight = 144;

struct Run {
    runtime::GraphicsStatus status;
    std::vector<u8> lit;
    u32 validation_errors = 0;
    bool hardware_rt = false;
};

void load(runtime::EngineRuntime& rt) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto dir = std::filesystem::temp_directory_path() / ("yr_scalability_test_" + std::to_string(stamp));
    std::filesystem::create_directories(dir);
    const auto path = dir / "s.yun.scene.json";
    std::ofstream(path, std::ios::binary) << kScene;
    const bool loaded = rt.load_scene_file(path).has_value();
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    REQUIRE(loaded);
}

Run render(runtime::RuntimeConfig config, runtime::QualityPreset preset, u32 frames = 12) {
    config.headless = true;
    config.enable_physics = config.enable_audio = config.enable_scripts = false;
    config.width = kWidth;
    config.height = kHeight;
    runtime::EngineRuntime rt;
    REQUIRE(rt.initialize(config).has_value());
    load(rt);
    rt.set_quality_preset(preset);
    for (u32 i = 0; i < frames; ++i) {
        auto f = rt.render_frame();
        REQUIRE(f.has_value());
        CHECK(f->width == kWidth);
        CHECK(f->height == kHeight);
    }
    Run out{.status = rt.graphics_status()};
    out.lit = *rt.rhi_device()->readback_texture(rt.last_lit_texture());
    out.validation_errors = rt.rhi_device()->validation_error_count();
    out.hardware_rt = rt.rhi_device()->capabilities().ray_query_supported;
    CHECK(out.lit.size() == usize{kWidth} * kHeight * 4u); // always the output size
    CHECK(out.validation_errors == 0u);
    rt.shutdown();
    return out;
}

f64 mean_abs_difference(const std::vector<u8>& a, const std::vector<u8>& b) {
    REQUIRE(a.size() == b.size());
    f64 sum = 0.0;
    for (usize i = 0; i < a.size(); ++i) sum += std::abs(int{a[i]} - int{b[i]});
    return sum / static_cast<f64>(a.size());
}

} // namespace

TEST_CASE("force_no_rt renders --rt-gi as raster plus software probe GI", "[runtime][scalability][vulkan]") {
    using Q = runtime::QualityPreset;
    const auto fallback = render({.enable_rt_gi = true, .force_no_rt = true}, Q::High);
    CHECK_FALSE(fallback.hardware_rt);
    CHECK_FALSE(fallback.status.hardware_rt);
    CHECK(fallback.status.gi == "probe_software");
    // Nothing asks for ray tracing: the forced device must give the same image as the normal one.
    const auto plain = render({}, Q::High);
    const auto plain_no_rt = render({.force_no_rt = true}, Q::High);
    CHECK(plain.status.gi == "ibl");
    CHECK(plain.lit == plain_no_rt.lit);
    CHECK(mean_abs_difference(fallback.lit, plain.lit) > 0.1); // the probes do light the scene
}

TEST_CASE("Quality presets scale the internal size, High leaves it alone", "[runtime][scalability][vulkan]") {
    using Q = runtime::QualityPreset;
    const auto high = render({}, Q::High);
    CHECK(high.status.render_width == kWidth);
    CHECK(high.status.render_height == kHeight);
    CHECK_FALSE(high.status.dynamic_resolution);
    const auto medium = render({}, Q::Medium);
    CHECK(medium.status.render_width == 218u);
    const auto low = render({}, Q::Low);
    CHECK(low.status.render_width == 172u);
    CHECK_FALSE(low.status.dynamic_resolution); // headless output never depends on GPU timing
    CHECK(mean_abs_difference(high.lit, medium.lit) < 12.0);
    CHECK(mean_abs_difference(high.lit, low.lit) < 20.0);

    const auto fixed = render({.render_scale = 0.5f}, Q::High);
    CHECK(fixed.status.render_width == kWidth / 2u);
    // An impossible budget drives the size down while frames keep rendering at the output size.
    const auto dynamic = render({.dynamic_resolution_ms = 0.01f}, Q::High, 90);
    CHECK(dynamic.status.dynamic_resolution);
    CHECK(dynamic.status.render_width == kWidth / 2u);
    CHECK(dynamic.status.resolution_changes >= 1u);
}

TEST_CASE("Presets switch the --rt-gi mode while running", "[runtime][scalability][rt][vulkan]") {
    runtime::RuntimeConfig config{.headless = true, .enable_rt_gi = true, .width = kWidth, .height = kHeight};
    config.enable_physics = config.enable_audio = config.enable_scripts = false;
    runtime::EngineRuntime rt;
    REQUIRE(rt.initialize(config).has_value());
    if (!rt.rhi_device()->capabilities().ray_query_supported) return;
    load(rt);
    const auto gi_of = [&](runtime::QualityPreset q) {
        rt.set_quality_preset(q);
        for (int i = 0; i < 3; ++i) REQUIRE(rt.render_frame().has_value());
        return rt.graphics_status().gi;
    };
    CHECK(gi_of(runtime::QualityPreset::High) == "rt");
    CHECK(gi_of(runtime::QualityPreset::Medium) == "rt_half");
    CHECK(gi_of(runtime::QualityPreset::Low) == "probe_rt");
    CHECK(gi_of(runtime::QualityPreset::Ultra) == "rt");
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
    rt.shutdown();
}

// ECR-G10 runtime integration: physics-raycast occlusion (wall vs. own collider) and
// ctx.audio.setParameter driving an AmbientLayer.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace {

struct TempDirGuard {
    std::filesystem::path dir;
    explicit TempDirGuard(std::string_view tag) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() /
              ("yr_runtime_audio_" + std::string(tag) + "_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

void write_text_file(const std::filesystem::path& path, std::string_view text) {
    std::ofstream out(path, std::ios::out | std::ios::trunc | std::ios::binary);
    REQUIRE(out.is_open());
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

double render_rms(yr::audio::AudioEngine& audio) {
    auto pcm = audio.render_pcm(4800);
    REQUIRE(pcm.has_value());
    double acc = 0.0;
    for (const float s : pcm->samples) acc += static_cast<double>(s) * s;
    return std::sqrt(acc / static_cast<double>(pcm->samples.size()));
}

yr::runtime::RuntimeConfig make_config(bool physics, bool scripts) {
    return {.headless = true,
            .enable_rhi = false,
            .enable_physics = physics,
            .enable_audio = true,
            .enable_animation = false,
            .enable_scripts = scripts,
            .width = 64,
            .height = 64};
}

/// Listener (inside its own sphere collider) at the origin, a wall at z = -5 and one source with
/// its own sphere collider at `source`.
double occluded_level(const char* source, bool occlusion) {
    TempDirGuard tmp("occlusion");
    const auto scene = tmp.dir / "occlusion.yun.scene.json";
    write_text_file(scene, std::string(R"({
  "version": "1.0",
  "settings": { "fixed_dt": 0.016666668, "seed": 1, "gravity": [0, 0, 0] },
  "entities": [
    { "id": "Ear", "components": { "Transform": {}, "AudioListener": {},
        "RigidBody": { "motion_type": "static" }, "Collider": { "shape": "sphere", "radius": 0.5 } } },
    { "id": "Wall", "components": { "Transform": { "position": [0, 0, -5] },
        "RigidBody": { "motion_type": "static" },
        "Collider": { "shape": "box", "half_extents": [4, 4, 0.25] } } },
    { "id": "Speaker", "components": { "Transform": { "position": )") + source + R"( },
        "RigidBody": { "motion_type": "static" }, "Collider": { "shape": "sphere", "radius": 0.5 },
        "AudioSource": { "clip": "tone:3000", "looping": true, "occlusion_enabled": )" +
                                  (occlusion ? "true" : "false") + R"( } } }
  ]
})");
    yr::runtime::EngineRuntime rt;
    REQUIRE(rt.initialize(make_config(true, false)).has_value());
    REQUIRE(rt.load_scene_file(scene).has_value());
    REQUIRE(rt.step_simulation(2, 1.0f / 60.0f, 1).has_value());
    auto* audio = rt.audio_engine();
    REQUIRE(audio != nullptr);
    (void)render_rms(*audio); // filter settle
    return render_rms(*audio);
}

} // namespace

TEST_CASE("Runtime G10: only a wall occludes, the source's own collider does not",
          "[runtime][audio][g10]") {
    const double behind_off = occluded_level("[0, 0, -10]", false);
    const double behind_on = occluded_level("[0, 0, -10]", true);
    const double side_off = occluded_level("[10, 0, 0]", false);
    const double side_on = occluded_level("[10, 0, 0]", true);
    INFO("behind " << behind_on / behind_off << " side " << side_on / side_off);
    REQUIRE(behind_off > 1e-3);
    REQUIRE(side_off > 1e-3);
    CHECK(behind_on < 0.2 * behind_off);                  // wall: low-passed + -12 dB
    CHECK(std::abs(side_on / side_off - 1.0) < 0.05);     // own collider + listener body ignored
}

TEST_CASE("Runtime G10: ctx.audio.setParameter drives an AmbientLayer", "[runtime][audio][g10][script]") {
    TempDirGuard tmp("ambience");
    write_text_file(tmp.dir / "weather.ts", R"(
export function onUpdate(ctx: any, dt: number): void {
    ctx.audio.setParameter("rain", 0.8);
}
)");
    const auto scene = tmp.dir / "ambience.yun.scene.json";
    write_text_file(scene, R"({
  "version": "1.0",
  "settings": { "fixed_dt": 0.016666668, "seed": 1 },
  "entities": [
    { "id": "Rain", "components": {
        "AmbientLayer": { "clip": "tone:300", "parameter": "rain", "range_min": 0.5, "range_max": 1.0,
                          "fade_width": 0.0, "fade_seconds": 0.0 } } },
    { "id": "Weather", "components": { "Transform": {},
        "ScriptComponent": { "module_path": "weather.ts", "enabled": true } } }
  ]
})");
    yr::runtime::EngineRuntime rt;
    REQUIRE(rt.initialize(make_config(false, true)).has_value());
    REQUIRE(rt.load_scene_file(scene).has_value());
    if (rt.script_engine() == nullptr) {
        SKIP("TypeScript SDK unavailable; scripts disabled.");
    }
    auto& audio = *rt.audio_engine();
    CHECK(render_rms(audio) < 1e-6); // rain = 0 before the script runs
    REQUIRE(rt.step_simulation(1, 1.0f / 60.0f, 1).has_value());
    CHECK(render_rms(audio) > 0.05);
}

TEST_CASE("Runtime G10 review M1: broken ambience only warns, step_simulation keeps running",
          "[runtime][audio][g10][regression]") {
    TempDirGuard tmp("ambience_errors");
    const auto scene = tmp.dir / "broken.yun.scene.json";
    write_text_file(scene, R"({
  "version": "1.0",
  "settings": { "fixed_dt": 0.016666668, "seed": 1 },
  "entities": [
    { "id": "Ear", "components": { "Transform": {}, "AudioListener": {} } },
    { "id": "Speaker", "components": { "Transform": {},
        "AudioSource": { "clip": "tone:440", "looping": true, "spatial": false } } },
    { "id": "MissingBed", "components": { "AmbientLayer": { "clip": "sfx/missing_rain.ogg" } } },
    { "id": "BadTone", "components": { "AmbientLayer": { "clip": "tone:abc" } } },
    { "id": "MissingShots", "components": {
        "AmbientOneShot": { "clips": ["sfx/missing_gull.wav"], "interval_min_s": 0.05, "interval_max_s": 0.1 } } }
  ]
})");
    yr::runtime::EngineRuntime rt;
    REQUIRE(rt.initialize(make_config(false, false)).has_value());
    REQUIRE(rt.load_scene_file(scene).has_value());
    REQUIRE(rt.step_simulation(30, 1.0f / 60.0f, 1).has_value());
    CHECK(render_rms(*rt.audio_engine()) > 0.01); // the healthy source keeps playing
}

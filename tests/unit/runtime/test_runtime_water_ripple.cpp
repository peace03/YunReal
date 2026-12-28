// Interactive water ripples, runtime side: moving bodies wake the ripple grid, still water and bodies
// at rest do not, and WaterSurface maps onto PbrWaterData.
#include <catch2/catch_test_macros.hpp>

#include "runtime_internal.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace {

struct Activity {
    int first = -1;  ///< first simulation frame that ran the solver
    int frames = 0;  ///< frames that ran it
    int last = -1;
    yr::u32 validation_errors = 0;
};

/// A 0.4 m ball over (or resting in) a pond, simulated for `frames` steps of 1/60 s.
Activity simulate(const std::string& water, const std::string& ball, const std::string& motion, int frames,
                  const char* pass = "pbr_water_ripple_step") {
    const std::string text = R"({ "version": "1.0", "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 2, 5], "rotation_euler_deg": [-20, 0, 0] },
        "Camera": { "fov_deg": 60.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-50, 30, 0] },
        "DirectionalLight": { "intensity_lux": 60000.0, "cast_shadows": false } } },
    { "id": "Pond", "components": { "WaterSurface": { "sea_level_y": 0.0, "wave_height_m": 0.01)" + water + R"( } } },
    { "id": "Ball", "components": { "Transform": { "position": )" + ball + R"( },
        "Collider": { "shape": "sphere", "radius": 0.2 }, "RigidBody": { "motion_type": )" + motion + " } } } ] }";
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto dir = std::filesystem::temp_directory_path() / ("yr_runtime_ripple_" + std::to_string(stamp));
    std::filesystem::create_directories(dir);
    const auto path = dir / "ripple.yun.scene.json";
    std::ofstream(path, std::ios::binary) << text;
    Activity out;
    {
        yr::runtime::EngineRuntime rt;
        REQUIRE(rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true,
                               .enable_physics = true, .enable_audio = false, .enable_animation = false,
                               .enable_scripts = false, .enable_rt_gi = false, .enable_particles = false,
                               .width = 96, .height = 64}));
        REQUIRE(rt.load_scene_file(path).has_value());
        for (int i = 0; i < frames; ++i) {
            REQUIRE(rt.step_simulation(1).has_value());
            REQUIRE(rt.render_frame().has_value());
            // Passes of the frame before (profile_frame renders extra frames without simulation time).
            if (std::ranges::any_of(rt.last_pass_reports(), [&](const auto& p) { return p.pass_name == pass; })) {
                if (out.first < 0) out.first = i;
                out.last = i;
                ++out.frames;
            }
        }
        out.validation_errors = rt.rhi_device()->validation_error_count();
        rt.shutdown();
    }
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    return out;
}

constexpr const char* kOn = R"(, "ripple_strength": 1.0, "ripple_resolution": 128, "ripple_area_m": 8.0, "ripple_decay_s": 0.2)";

} // namespace

TEST_CASE("WaterSurface ripple fields map onto PbrWaterData and default to off", "[runtime][water][ripple]") {
    yr::ecs::WaterSurface s{};
    CHECK(yr::runtime::detail::water_render_data(s, 0.0f).ripple_strength == 0.0f);
    s.ripple_strength = 0.8f;
    s.ripple_area_m = 12.0f;
    s.ripple_resolution = 384u;
    s.ripple_decay_s = 1.5f;
    s.ripple_caustics = 0.4f;
    s.ripple_caustics_depth_m = 0.6f;
    CHECK(yr::runtime::detail::water_render_data(s, 0.0f).splash_strength == 0.0f);
    CHECK(yr::runtime::detail::water_render_data(s, 0.0f).meniscus_strength == 0.0f);
    s.splash_strength = 0.7f;
    s.splash_droplets = 0.5f;
    s.meniscus_strength = 0.9f;
    s.meniscus_width_m = 0.01f;
    const auto d = yr::runtime::detail::water_render_data(s, 0.0f);
    CHECK(d.ripple_strength == 0.8f);
    CHECK(d.ripple_area_m == 12.0f);
    CHECK(d.ripple_resolution == 384u);
    CHECK(d.ripple_decay_s == 1.5f);
    CHECK(d.ripple_caustics == 0.4f);
    CHECK(d.ripple_caustics_depth_m == 0.6f);
    CHECK(d.splash_strength == 0.7f);
    CHECK(d.splash_droplets == 0.5f);
    CHECK(d.meniscus_strength == 0.9f);
    CHECK(d.meniscus_width_m == 0.01f);
}

TEST_CASE("A body falling through the surface wakes the ripple grid, which sleeps again", "[runtime][water][ripple][vulkan]") {
    // Falls 0.8 m to the surface in about 0.4 s (frame 24); 7 x 0.2 s after it left the grid sleeps.
    const Activity a = simulate(kOn, R"([0, 1, 0])", R"("dynamic")", 180);
    INFO("first " << a.first << " last " << a.last << " frames " << a.frames);
    CHECK(a.first >= 20);
    CHECK(a.first <= 28);
    CHECK(a.last < 160);
    CHECK(a.validation_errors == 0u);
}

TEST_CASE("A body falling through the surface splashes, with ripples off too", "[runtime][water][splash][vulkan]") {
    const Activity a = simulate(R"(, "splash_strength": 1.0)", R"([0, 1, 0])", R"("dynamic")", 150, "pbr_water_splash");
    INFO("first " << a.first << " last " << a.last << " frames " << a.frames);
    CHECK(a.first >= 20);
    CHECK(a.first <= 28);
    CHECK(a.frames > 15);
    CHECK(a.last < 140);
    CHECK(a.validation_errors == 0u);
    const Activity still = simulate(R"(, "splash_strength": 1.0)", R"([0, 0, 0])", R"("kinematic")", 20, "pbr_water_splash");
    CHECK(still.frames == 0);
}

TEST_CASE("Still bodies and ripples off compute nothing", "[runtime][water][ripple][vulkan]") {
    const Activity still = simulate(kOn, R"([0, 0, 0])", R"("kinematic")", 20);
    CHECK(still.frames == 0);
    CHECK(still.validation_errors == 0u);
    const Activity off = simulate("", R"([0, 0.3, 0])", R"("dynamic")", 30);
    CHECK(off.frames == 0);
    CHECK(off.validation_errors == 0u);
}

// GPU cost of the ripples in a scene file (hidden; run by docs/experiments/interactive_water/tools/capture.py gpu):
// YR_RIPPLE_SCENE = scene, YR_RIPPLE_JSON = output with the median GPU ms per pass while the solver runs.
TEST_CASE("Water ripple GPU cost", "[.][ripple_gpu]") {
    const char* scene = std::getenv("YR_RIPPLE_SCENE");
    const char* out = std::getenv("YR_RIPPLE_JSON");
    REQUIRE((scene != nullptr && out != nullptr));
    yr::runtime::EngineRuntime rt;
    REQUIRE(rt.initialize({.headless = true, .enable_validation = false, .enable_rhi = true, .enable_audio = false,
                           .width = 1920, .height = 1080}));
    REQUIRE(rt.load_scene_file(scene).has_value());
    for (int i = 0; i < 400; ++i) REQUIRE(rt.render_frame().has_value()); // laptop GPU clock ramp
    std::map<std::string, std::vector<double>> passes;
    std::vector<double> ripple;
    for (int i = 0; i < 180; ++i) {
        REQUIRE(rt.step_simulation(1).has_value());
        REQUIRE(rt.render_frame().has_value());
        std::map<std::string, double> frame;
        double sum = 0.0;
        for (const auto& p : rt.last_pass_reports()) {
            frame[p.pass_name] += p.gpu_time_ms;
            frame["total"] += p.gpu_time_ms;
            if (p.pass_name.find("ripple") != std::string::npos || p.pass_name.find("splash") != std::string::npos) sum += p.gpu_time_ms;
        }
        if (i < 30) continue;
        for (const auto& [name, ms] : frame) passes[name].push_back(ms);
        if (sum > 0.0) ripple.push_back(sum);
    }
    rt.shutdown();
    passes["ripple_sum"] = ripple;
    std::ofstream file(out);
    file << "{";
    const char* comma = "";
    for (auto& [name, ms] : passes) {
        if (ms.empty()) continue;
        std::ranges::sort(ms);
        file << comma << "\"" << name << "\": [" << ms[ms.size() / 2] << ", " << ms[ms.size() * 95 / 100] << ", " << ms.size() << "]";
        comma = ", ";
    }
    file << "}";
}

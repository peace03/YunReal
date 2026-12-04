// Runtime motion blur follows camera motion between render_frame calls. A frame re-rendered with
// no simulation step (capture_aov after the headless loop) has zero motion and so no blur.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/components.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

constexpr yr::u32 kW = 128;
constexpr yr::u32 kH = 96;

std::string scene(bool mb) {
    std::string s = R"({ "version": "1.0", "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 1.5, 6] },
        "Camera": { "fov_deg": 60.0, "primary": true },
        "PostProcessVolume": { "taa_enabled": false, "motion_blur_enabled": )";
    s += mb ? "true" : "false";
    s += R"(, "shutter_angle_deg": 360.0 } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-50, 30, 0] },
        "DirectionalLight": { "intensity_lux": 30000.0, "cast_shadows": true } } },
    { "id": "Floor", "components": { "Transform": { "position": [0, -0.1, 0], "scale": [20, 0.2, 20] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } })";
    for (int i = 0; i < 6; ++i) {
        s += R"(,
    { "id": "Box)" + std::to_string(i) + R"(", "components": { "Transform": { "position": [)" +
             std::to_string(-3 + i * 1.2) + R"(, 0.6, 0], "scale": [0.4, 1.2, 0.4] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } })";
    }
    return s + "\n] }";
}

struct Shots {
    std::vector<yr::u8> moving;  ///< final_ldr right after a frame whose camera moved
    std::vector<yr::u8> capture; ///< capture_aov re-render of the same instant (headless --out)
};

bool run(const std::filesystem::path& dir, bool mb, Shots& out) {
    const auto path = dir / (mb ? "mb1.yun.scene.json" : "mb0.yun.scene.json");
    {
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        f << scene(mb);
    }
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = false,
                        .enable_audio = false, .enable_animation = false, .enable_scripts = false,
                        .enable_rt_gi = false, .enable_particles = false, .width = kW, .height = kH})) {
        return false;
    }
    REQUIRE(rt.load_scene_file(path).has_value());
    auto cam = rt.world().raw().lookup("Cam");
    REQUIRE(cam.is_valid());
    for (int f = 0; f < 6; ++f) {
        yr::ecs::Transform t = cam.get<yr::ecs::Transform>();
        t.position[0] += 0.4f; // strafe right fast
        cam.set<yr::ecs::Transform>(t);
        REQUIRE(rt.render_frame().has_value());
    }
    rt.rhi_device()->wait_idle();
    out.moving = *rt.rhi_device()->readback_texture(rt.aov_texture("lit"));
    REQUIRE(rt.capture_aov({.width = kW, .height = kH, .aovs = {"lit"},
                            .output_dir = (dir / (mb ? "out1" : "out0")).string(), .frames = 1u})
                .has_value());
    rt.rhi_device()->wait_idle();
    out.capture = *rt.rhi_device()->readback_texture(rt.aov_texture("lit"));
    return true;
}

int max_diff(const std::vector<yr::u8>& a, const std::vector<yr::u8>& b) {
    REQUIRE(a.size() == b.size());
    int m = 0;
    for (std::size_t i = 0; i < a.size(); ++i) m = std::max(m, std::abs(int(a[i]) - int(b[i])));
    return m;
}

} // namespace

TEST_CASE("Runtime: motion blur blurs a moving-camera frame, a same-instant re-render has none",
          "[runtime][motion_blur][gpu]") {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("yr_mb_headless_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(dir);
    Shots on, off;
    if (!run(dir, true, on)) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    REQUIRE(run(dir, false, off));
    const int moving = max_diff(on.moving, off.moving);
    const int captured = max_diff(on.capture, off.capture);
    INFO("MB on/off max diff: moving frame " << moving << ", capture_aov re-render " << captured);
    CHECK(moving > 8);
    // ponytail: documents why headless --out showed no blur; flip when the capture reuses the last stepped frame.
    CHECK(captured == 0);
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

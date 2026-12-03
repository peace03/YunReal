// ECR-U05 G-Buffer rim highlight through the full RDG with TAA on: only the highlighted instance
// brightens, the result is stable across jittered frames and clears back to the baseline.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/components.hpp"
#include "yunreal/render/pbr_passes.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct TempDirGuard {
    std::filesystem::path dir;
    TempDirGuard() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() / ("yr_runtime_highlight_test_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

// Two identical cubes, A on the left and B on the right, 5 m in front of the camera.
constexpr std::string_view kScene = R"({
  "version": "1.0",
  "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 1, 5] },
        "Camera": { "fov_deg": 60.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-50, 20, 0] },
        "DirectionalLight": { "intensity_lux": 60000.0, "cast_shadows": true } } },
    { "id": "Floor", "components": { "Transform": { "position": [0, -0.1, 0], "scale": [10, 0.2, 10] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } },
    { "id": "A", "components": { "Transform": { "position": [-1.2, 0.6, 0] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } },
    { "id": "B", "components": { "Transform": { "position": [1.2, 0.6, 0] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } }
  ]
})";

constexpr yr::u32 kW = 96;
constexpr yr::u32 kH = 64;
// Projected cube centers (fov 60, aspect 1.5, depth 5): A ~ (35, 36), B ~ (61, 36).
constexpr int kAx = 35;
constexpr int kBx = 61;
constexpr int kRoiY = 36;

/// Mean RGB (0..1) of the 7x7 final_ldr block around (cx, kRoiY).
double roi_mean(const std::vector<unsigned char>& rgba, int cx) {
    double sum = 0.0;
    for (int y = kRoiY - 3; y <= kRoiY + 3; ++y) {
        for (int x = cx - 3; x <= cx + 3; ++x) {
            const std::size_t i = (static_cast<std::size_t>(y) * kW + static_cast<std::size_t>(x)) * 4u;
            sum += rgba[i] + rgba[i + 1] + rgba[i + 2];
        }
    }
    return sum / (49.0 * 3.0 * 255.0);
}

struct Roi {
    double a = 0.0;
    double b = 0.0;
};

/// Renders `frames` frames and reads final_ldr (post TAA) after each of the last `samples`.
std::vector<Roi> render(yr::runtime::EngineRuntime& rt, int frames, int samples) {
    std::vector<Roi> out;
    for (int f = 0; f < frames; ++f) {
        REQUIRE(rt.render_frame().has_value());
        if (f < frames - samples) {
            continue;
        }
        rt.rhi_device()->wait_idle();
        auto rb = rt.rhi_device()->readback_texture(rt.aov_texture("final_ldr"));
        REQUIRE(rb.has_value());
        REQUIRE(rb->size() >= kW * kH * 4u);
        const std::vector<unsigned char> rgba(rb->begin(), rb->end());
        out.push_back({roi_mean(rgba, kAx), roi_mean(rgba, kBx)});
    }
    return out;
}

} // namespace

TEST_CASE("Runtime: materials differing only by highlight are distinct draw batches", "[runtime][highlight]") {
    yr::render::PbrMaterialData a{};
    yr::render::PbrMaterialData b{};
    CHECK(a == b);
    b.highlight = {1.0f, 0.8f, 0.2f, 1.0f};
    CHECK_FALSE(a == b);
}

TEST_CASE("Runtime: G-Buffer rim highlight brightens only its target, stays stable under TAA and clears",
          "[runtime][highlight][taa][gpu]") {
    TempDirGuard tmp;
    const auto scene = tmp.dir / "highlight.yun.scene.json";
    {
        std::ofstream out(scene, std::ios::binary);
        out << kScene;
    }
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize({.headless = true,
                        .enable_validation = true,
                        .enable_rhi = true,
                        .enable_physics = false,
                        .enable_audio = false,
                        .enable_animation = false,
                        .enable_scripts = false,
                        .enable_particles = false,
                        .enable_hot_reload = false,
                        .width = kW,
                        .height = kH})) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    REQUIRE(rt.load_scene_file(scene).has_value());

    // 32 frames per phase = two full 16-phase jitter cycles, so the last frames share a jitter phase.
    const Roi base = render(rt, 32, 1).back();
    const flecs::entity b = rt.world().raw().lookup("B");
    REQUIRE(b.is_valid());
    b.set<yr::ecs::Highlight>({.color = {1.0f, 0.8f, 0.2f}, .intensity = 1.0f});
    const std::vector<Roi> lit = render(rt, 32, 4);
    b.remove<yr::ecs::Highlight>();
    const Roi cleared = render(rt, 32, 1).back();

    const double gain_b = lit.back().b - base.b;
    const double drift_a = lit.back().a - base.a;
    double min_b = 1.0;
    double max_b = 0.0;
    for (const Roi& r : lit) {
        min_b = std::min(min_b, r.b);
        max_b = std::max(max_b, r.b);
    }
    INFO("base A " << base.a << " B " << base.b << " | lit A " << lit.back().a << " B " << lit.back().b
                   << " | cleared B " << cleared.b << " | lit B range " << min_b << ".." << max_b);
    CHECK(std::abs(base.b - base.a) < 0.05); // identical instances start out alike
    CHECK(gain_b > 0.01);                 // the highlighted instance brightens (front faces get rim 0.15)
    CHECK(std::abs(drift_a) < 0.002);     // the other instance of the same mesh is untouched
    CHECK(max_b - min_b < 0.02);          // no TAA shimmer across jittered frames
    CHECK(std::abs(cleared.b - base.b) < 0.01); // clearing restores the baseline
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
    rt.shutdown();
}

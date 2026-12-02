#include <catch2/catch_test_macros.hpp>

#include "yunreal/runtime/engine_runtime.hpp"

#include <glm/gtc/packing.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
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
        dir = std::filesystem::temp_directory_path() /
              ("yr_runtime_rt_gi_test_" + std::to_string(stamp));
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

// Grey floor, a red emissive wall beside the camera's view axis and a sun overhead.
constexpr std::string_view kScene = R"({
  "version": "1.0",
  "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 1.4, 4], "rotation_euler_deg": [-15, 0, 0] },
        "Camera": { "fov_deg": 60.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-80, 10, 0] },
        "DirectionalLight": { "intensity_lux": 90000.0, "cast_shadows": true } } },
    { "id": "Floor", "components": { "Transform": { "position": [0, -0.1, 0], "scale": [10, 0.2, 10] },
        "MeshRenderer": { "mesh": "procedural://cube", "material": "grey.yun.mat.json", "visible": true } } },
    { "id": "Wall", "components": { "Transform": { "position": [-1.6, 1, 0], "scale": [0.2, 2, 6] },
        "MeshRenderer": { "mesh": "procedural://cube", "material": "red.yun.mat.json", "visible": true } } }
  ]
})";

struct Frame {
    std::vector<std::array<yr::f32, 4>> hdr;
    yr::u32 validation_errors = 0;
    yr::u32 rt_instances = 0;
};

// Renders `frames` frames and reads hdr_lit back. Returns false when the configuration cannot
// run here (no headless Vulkan, or RT requested without VK_KHR_ray_query).
bool render(const std::filesystem::path& scene, bool rt_gi, yr::u32 frames, Frame& out) {
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize({.headless = true,
                        .enable_validation = true,
                        .enable_rhi = true,
                        .enable_physics = false,
                        .enable_audio = false,
                        .enable_animation = false,
                        .enable_scripts = false,
                        .enable_rt_gi = rt_gi,
                        .enable_particles = false,
                        .width = 96,
                        .height = 64})) {
        return false;
    }
    if (rt_gi && !rt.rhi_device()->capabilities().ray_query_supported) {
        return false;
    }
    REQUIRE(rt.load_scene_file(scene).has_value());
    for (yr::u32 f = 0; f < frames; ++f) {
        auto stats = rt.render_frame();
        REQUIRE(stats.has_value());
        out.rt_instances = stats->rt_instances;
    }
    rt.rhi_device()->wait_idle();
    auto rb = rt.rhi_device()->readback_texture(rt.aov_texture("hdr_lit"));
    REQUIRE(rb.has_value());
    REQUIRE(rb->size() >= 96u * 64u * 8u);
    out.hdr.resize(96u * 64u);
    for (std::size_t i = 0; i < out.hdr.size(); ++i) {
        for (std::size_t c = 0; c < 4; ++c) {
            yr::u16 h = 0;
            std::memcpy(&h, rb->data() + i * 8u + c * 2u, 2u);
            out.hdr[i][c] = glm::unpackHalf1x16(h);
        }
    }
    out.validation_errors = rt.rhi_device()->validation_error_count();
    rt.shutdown();
    return true;
}

} // namespace

TEST_CASE("Runtime: enable_rt_gi composites RT reflections and colour bleeding into hdr_lit",
          "[runtime][rt_gi][gpu]") {
    TempDirGuard tmp;
    write_text_file(tmp.dir / "grey.yun.mat.json",
                    R"({ "shader": "pbr_deferred", "scalars": { "roughness": 0.6, "metallic": 0.0 },
                         "vectors": { "base_color": [0.6, 0.6, 0.6, 1.0] } })");
    write_text_file(tmp.dir / "red.yun.mat.json",
                    R"({ "shader": "pbr_deferred", "scalars": { "roughness": 0.5, "metallic": 0.0 },
                         "vectors": { "base_color": [0.9, 0.1, 0.1, 1.0], "emissive": [2.0, 0.1, 0.1] } })");
    const auto scene = tmp.dir / "rt.yun.scene.json";
    write_text_file(scene, kScene);

    Frame off;
    if (!render(scene, false, 1, off)) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    Frame on;
    if (!render(scene, true, 8, on)) {
        SKIP("Ray query unavailable");
    }
    CHECK(on.rt_instances == 2u);
    CHECK(off.validation_errors == 0u);
    CHECK(on.validation_errors == 0u);

    yr::u32 non_finite = 0;
    yr::f64 diff = 0.0;
    yr::f64 red_shift = 0.0;
    for (std::size_t i = 0; i < on.hdr.size(); ++i) {
        const auto& a = off.hdr[i];
        const auto& b = on.hdr[i];
        non_finite += std::isfinite(b[0] + b[1] + b[2] + b[3]) ? 0u : 1u;
        diff += std::abs(b[0] - a[0]) + std::abs(b[1] - a[1]) + std::abs(b[2] - a[2]);
        red_shift += (b[0] - a[0]) - (b[1] - a[1]);
    }
    const auto n = static_cast<yr::f64>(on.hdr.size());
    INFO("mean |diff| " << diff / n << " mean red shift " << red_shift / n);
    CHECK(non_finite == 0u);
    CHECK(diff / n > 0.01);      // RT visibly changes the lit frame
    CHECK(red_shift / n > 0.0);  // red bounce light from the emissive wall dominates the change
}

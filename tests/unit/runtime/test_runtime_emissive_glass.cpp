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
        dir = std::filesystem::temp_directory_path() / ("yr_runtime_glass_test_" + std::to_string(stamp));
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

// Floor, a cyan HDR neon cube on the left and a "Pane" cube in front of the camera on the right.
constexpr std::string_view kScene = R"({
  "version": "1.0",
  "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 1.2, 4], "rotation_euler_deg": [-10, 0, 0] },
        "Camera": { "fov_deg": 60.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-60, 30, 0] },
        "DirectionalLight": { "intensity_lux": 60000.0, "cast_shadows": true } } },
    { "id": "Floor", "components": { "Transform": { "position": [0, -0.1, 0], "scale": [10, 0.2, 10] },
        "MeshRenderer": { "mesh": "procedural://cube", "material": "floor.yun.mat.json", "visible": true } } },
    { "id": "Neon", "components": { "Transform": { "position": [-1.2, 0.6, 0] },
        "MeshRenderer": { "mesh": "procedural://cube", "material": "neon.yun.mat.json", "visible": true } } },
    { "id": "Pane", "components": { "Transform": { "position": [0.9, 0.8, 1.5], "scale": [1.2, 1.2, 0.3] },
        "MeshRenderer": { "mesh": "procedural://cube", "material": "pane.yun.mat.json", "visible": true } } }
  ]
})";

constexpr yr::u32 kW = 96;
constexpr yr::u32 kH = 64;

struct Frame {
    std::vector<std::array<yr::f32, 4>> hdr;
    yr::u32 validation_errors = 0;
};

bool render(const std::filesystem::path& scene, Frame& out) {
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize({.headless = true,
                        .enable_validation = true,
                        .enable_rhi = true,
                        .enable_physics = false,
                        .enable_audio = false,
                        .enable_animation = false,
                        .enable_scripts = false,
                        .enable_rt_gi = false,
                        .enable_particles = false,
                        .width = kW,
                        .height = kH})) {
        return false;
    }
    REQUIRE(rt.load_scene_file(scene).has_value());
    for (int f = 0; f < 2; ++f) {
        REQUIRE(rt.render_frame().has_value());
    }
    rt.rhi_device()->wait_idle();
    auto rb = rt.rhi_device()->readback_texture(rt.aov_texture("hdr_lit"));
    REQUIRE(rb.has_value());
    REQUIRE(rb->size() >= kW * kH * 8u);
    out.hdr.resize(kW * kH);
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

TEST_CASE("Runtime: HDR color emissive and .yun.mat.json glass reach hdr_lit through the RDG",
          "[runtime][emissive][transparent][gpu]") {
    TempDirGuard tmp;
    write_text_file(tmp.dir / "floor.yun.mat.json",
                    R"({ "shader": "pbr_deferred", "scalars": { "roughness": 0.7, "metallic": 0.0 },
                         "vectors": { "base_color": [0.5, 0.5, 0.5, 1.0] } })");
    write_text_file(tmp.dir / "neon.yun.mat.json",
                    R"({ "shader": "pbr_deferred", "scalars": { "roughness": 0.8, "metallic": 0.0 },
                         "vectors": { "base_color": [0.1, 0.1, 0.1, 1.0], "emissive": [0.0, 5.0, 10.0] } })");
    const auto scene = tmp.dir / "glass.yun.scene.json";
    write_text_file(scene, kScene);

    write_text_file(tmp.dir / "pane.yun.mat.json",
                    R"({ "shader": "pbr_deferred", "scalars": { "roughness": 0.4, "metallic": 0.0 },
                         "vectors": { "base_color": [0.2, 0.9, 0.3, 1.0] } })");
    Frame opaque;
    if (!render(scene, opaque)) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    write_text_file(tmp.dir / "pane.yun.mat.json",
                    R"({ "shader": "pbr_deferred",
                         "scalars": { "roughness": 0.05, "metallic": 0.0, "transmission": 0.95, "ior": 1.5,
                                      "absorption_distance": 0.5 },
                         "vectors": { "base_color": [0.2, 0.9, 0.3, 1.0] } })");
    Frame glass;
    REQUIRE(render(scene, glass));

    CHECK(opaque.validation_errors == 0u);
    CHECK(glass.validation_errors == 0u);
    yr::u32 non_finite = 0;
    yr::f32 max_blue = 0.0f;
    yr::f32 red_at_max_blue = 0.0f;
    yr::u32 changed = 0;
    for (std::size_t i = 0; i < glass.hdr.size(); ++i) {
        const auto& g = glass.hdr[i];
        const auto& o = opaque.hdr[i];
        non_finite += std::isfinite(g[0] + g[1] + g[2] + g[3]) ? 0u : 1u;
        if (g[2] > max_blue) {
            max_blue = g[2];
            red_at_max_blue = g[0];
        }
        changed += (std::abs(g[0] - o[0]) + std::abs(g[1] - o[1]) + std::abs(g[2] - o[2]) > 0.05f) ? 1u : 0u;
    }
    INFO("max blue " << max_blue << " (red " << red_at_max_blue << "), pixels changed by glass " << changed);
    CHECK(non_finite == 0u);
    // Full-color HDR neon survives the G-Buffer (the old scalar path capped it at albedo 0.1).
    CHECK(max_blue > 8.0f);
    CHECK(red_at_max_blue < 1.0f);
    // The transmissive pane is drawn by the transparent pass: it no longer looks like the opaque one.
    CHECK(changed > 50u);
}

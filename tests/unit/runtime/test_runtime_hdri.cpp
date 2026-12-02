#include <catch2/catch_test_macros.hpp>

#include "yunreal/asset/image_io.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr yr::u32 kSize = 128;

struct Rgb {
    int r = 0;
    int g = 0;
    int b = 0;
};

std::filesystem::path make_temp_dir() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    auto dir = std::filesystem::temp_directory_path() / ("yr_runtime_hdri_" + std::to_string(stamp));
    std::filesystem::create_directories(dir);
    return dir;
}

// Upper hemisphere strong red, lower hemisphere strong blue.
void write_split_hdri(const std::filesystem::path& path) {
    constexpr yr::u32 w = 64;
    constexpr yr::u32 h = 32;
    std::vector<yr::f32> px(static_cast<size_t>(w) * h * 4u);
    for (yr::u32 y = 0; y < h; ++y) {
        const bool upper = y < h / 2u;
        for (yr::u32 x = 0; x < w; ++x) {
            yr::f32* p = &px[(static_cast<size_t>(y) * w + x) * 4u];
            p[0] = upper ? 6.0f : 0.1f;
            p[1] = 0.1f;
            p[2] = upper ? 0.1f : 6.0f;
            p[3] = 1.0f;
        }
    }
    REQUIRE(yr::asset::write_hdr_rgba32f(path.string(), w, h, px).has_value());
}

// Camera looks along -Z at a sphere; the top rows of the frame are sky ~25 degrees above the
// horizon. No sun, fog, bloom or TAA so IBL and background dominate the image.
std::filesystem::path write_scene(const std::filesystem::path& dir,
                                  std::string_view name,
                                  std::string_view environment_hdri) {
    std::string settings = R"("settings": { "fixed_dt": 0.016666668, "seed": 1)";
    if (!environment_hdri.empty()) {
        settings += R"(, "environment_hdri": ")" + std::string(environment_hdri) + "\"";
    }
    settings += " },";
    const auto path = dir / name;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << R"({ "version": "1.0", )" << settings << R"(
  "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 0, 2.5] },
        "Camera": { "fov_deg": 60.0, "near_plane": 0.1, "far_plane": 100.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-45, 0, 0] },
        "DirectionalLight": { "intensity_lux": 0.0, "cast_shadows": false },
        "PostProcessVolume": { "bloom_enabled": false, "taa_enabled": false,
                               "volumetric_fog_enabled": false } } },
    { "id": "Ball", "components": { "Transform": { "position": [0, 0, 0] },
        "MeshRenderer": { "mesh": "procedural://uv_sphere", "visible": true } } }
  ]
})";
    REQUIRE(out.good());
    return path;
}

struct Frame {
    Rgb sky;
    Rgb ball;
};

Frame render(yr::runtime::EngineRuntime& rt, const std::filesystem::path& scene) {
    REQUIRE(rt.load_scene_file(scene).has_value());
    auto stats = rt.render_frame();
    REQUIRE(stats.has_value());
    CHECK(stats->validation_errors == 0u);
    auto bytes = rt.rhi_device()->readback_texture(rt.last_lit_texture());
    REQUIRE(bytes.has_value());
    REQUIRE(bytes->size() == static_cast<size_t>(kSize) * kSize * 4u);
    auto at = [&](yr::u32 x, yr::u32 y) {
        const size_t i = (static_cast<size_t>(y) * kSize + x) * 4u;
        return Rgb{(*bytes)[i], (*bytes)[i + 1], (*bytes)[i + 2]};
    };
    // Sky: top-centre row. Ball: upper part of the sphere, whose normal leans toward the sky.
    return Frame{.sky = at(kSize / 2u, 2u), .ball = at(kSize / 2u, kSize / 2u - 10u)};
}

} // namespace

TEST_CASE("Runtime: settings.environment_hdri drives IBL and the skybox",
          "[runtime][gpu][ibl][hdri]") {
    const auto dir = make_temp_dir();
    write_split_hdri(dir / "split.hdr");
    const auto default_scene = write_scene(dir, "default.yun.scene.json", "");
    const auto hdri_scene = write_scene(dir, "hdri.yun.scene.json", "split.hdr");
    const auto missing_scene = write_scene(dir, "missing.yun.scene.json", "nope/missing.hdr");

    {
        yr::runtime::EngineRuntime rt;
        auto init = rt.initialize({.headless = true,
                                   .enable_validation = true,
                                   .enable_rhi = true,
                                   .enable_physics = false,
                                   .enable_audio = false,
                                   .enable_animation = false,
                                   .enable_scripts = false,
                                   .width = kSize,
                                   .height = kSize});
        if (!init) {
            std::filesystem::remove_all(dir);
            SKIP("Headless Vulkan runtime unavailable: " << init.error().message);
        }

        const Frame base = render(rt, default_scene);
        const Frame hdri = render(rt, hdri_scene);
        INFO("default sky " << base.sky.r << "," << base.sky.g << "," << base.sky.b
                            << " ball " << base.ball.r << "," << base.ball.g << "," << base.ball.b);
        INFO("hdri sky " << hdri.sky.r << "," << hdri.sky.g << "," << hdri.sky.b
                         << " ball " << hdri.ball.r << "," << hdri.ball.g << "," << hdri.ball.b);

        // Procedural atmosphere is blue; the HDRI's upper hemisphere is red.
        CHECK(base.sky.b > base.sky.r);
        CHECK(hdri.sky.r > hdri.sky.b + 60);
        // IBL: the sky-facing part of the ball picks up the red HDRI.
        CHECK(hdri.ball.r > hdri.ball.b);
        CHECK(hdri.ball.r - hdri.ball.b > base.ball.r - base.ball.b + 20);

        // A missing HDRI must not fail the load: it falls back to the procedural sky.
        const Frame fallback = render(rt, missing_scene);
        CHECK(fallback.sky.b > fallback.sky.r);

        // Switching back to the default scene restores the procedural look.
        const Frame again = render(rt, default_scene);
        CHECK(std::abs(again.sky.r - base.sky.r) <= 3);
        CHECK(std::abs(again.sky.b - base.sky.b) <= 3);
        CHECK(rt.rhi_device()->validation_error_count() == 0u);
    }
    std::filesystem::remove_all(dir);
}

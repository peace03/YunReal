// GPU: the same scene rendered through three look presets looks different, and the live scene is
// untouched afterwards.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/asset/image_io.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <glaze/glaze.hpp>
#include <string>

namespace {

namespace fs = std::filesystem;

constexpr const char* kScene = R"({ "version": "1.0", "entities": [
  { "id": "Main", "components": { "Transform": { "position": [0, 1.6, 7], "rotation_euler_deg": [-8, 0, 0] },
      "Camera": { "fov_deg": 60.0, "primary": true } } },
  { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-45, 30, 0] },
      "DirectionalLight": { "intensity_lux": 30000.0, "shadow_max_distance": 80.0 } } },
  { "id": "Floor", "components": { "Transform": { "position": [0, -0.1, 0], "scale": [30, 0.2, 30] },
      "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } },
  { "id": "Tall", "components": { "Transform": { "position": [-1.5, 1.5, 0], "scale": [0.6, 3, 0.6] },
      "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } },
  { "id": "Wide", "components": { "Transform": { "position": [1.5, 0.4, 1], "scale": [2, 0.8, 0.5] },
      "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } } ] })";

struct Mean {
    double r = 0, g = 0, b = 0;
};

Mean mean_rgb(const fs::path& png) {
    const auto img = yr::asset::load_image_rgba8(png.string());
    REQUIRE(img.has_value());
    Mean m;
    const std::size_t n = static_cast<std::size_t>(img->width) * img->height;
    for (std::size_t i = 0; i < n; ++i) {
        m.r += img->pixels[i * 4];
        m.g += img->pixels[i * 4 + 1];
        m.b += img->pixels[i * 4 + 2];
    }
    return {m.r / static_cast<double>(n), m.g / static_cast<double>(n), m.b / static_cast<double>(n)};
}

double mean_abs_diff(const fs::path& a, const fs::path& b) {
    const auto ia = yr::asset::load_image_rgba8(a.string());
    const auto ib = yr::asset::load_image_rgba8(b.string());
    REQUIRE(ia.has_value());
    REQUIRE(ib.has_value());
    REQUIRE(ia->pixels.size() == ib->pixels.size());
    double sum = 0.0;
    for (std::size_t i = 0; i < ia->pixels.size(); ++i) {
        sum += std::abs(int(ia->pixels[i]) - int(ib->pixels[i]));
    }
    return sum / static_cast<double>(ia->pixels.size());
}

std::string entities_of(yr::runtime::EngineRuntime& rt) {
    const auto doc = yr::ecs::parse_scene_document(*yr::ecs::save_scene_json(rt.world()));
    REQUIRE(doc.has_value());
    std::string out;
    REQUIRE_FALSE(glz::write_json(doc->entities, out));
    return out;
}

std::string quoted(const fs::path& p) {
    std::string out;
    REQUIRE_FALSE(glz::write_json(p.generic_string(), out));
    return out;
}

} // namespace

TEST_CASE("Look presets change the rendered image and leave the live scene untouched",
          "[runtime][look][capture][gpu]") {
    const fs::path dir = fs::temp_directory_path() /
                         ("yr_look_gpu_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir);
    const fs::path scene = dir / "look.yun.scene.json";
    std::ofstream(scene, std::ios::binary) << kScene;

    yr::runtime::EngineRuntime rt;
    if (!rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = false,
                        .enable_audio = false, .enable_animation = false, .enable_scripts = false,
                        .enable_rt_gi = false, .enable_particles = false, .width = 192, .height = 108})) {
        std::error_code ec;
        fs::remove_all(dir, ec);
        SKIP("Headless Vulkan runtime unavailable");
    }
    REQUIRE(rt.load_scene_file(scene).has_value());
    auto& reg = rt.mcp_registry();
    const std::string before = entities_of(rt);

    const auto shot = [&](const std::string& name, const std::string& look) {
        const fs::path out = dir / name;
        const auto res = reg.invoke("render.capture_aov",
                                    R"({"width":192,"height":108,"aovs":["lit"],"frames":24,"output_dir":)" +
                                        quoted(out) + (look.empty() ? "" : R"(,"look_preset":")" + look + "\"") + "}");
        REQUIRE(res.has_value());
        return out / "lit.png";
    };
    const auto base = shot("base", "");
    const auto studio = shot("studio", "studio_pbr");
    CHECK(entities_of(rt) == before);
    const auto golden = shot("golden", "cine_golden_hour");
    CHECK(entities_of(rt) == before);
    const auto haze = shot("haze", "jeju_morning_haze");
    CHECK(entities_of(rt) == before);
    const auto after = shot("after", "");

    const double d_sg = mean_abs_diff(studio, golden);
    const double d_sh = mean_abs_diff(studio, haze);
    const double d_gh = mean_abs_diff(golden, haze);
    const Mean ms = mean_rgb(studio);
    const Mean mg = mean_rgb(golden);
    const Mean mh = mean_rgb(haze);
    WARN("look pixel diff studio-golden=" << d_sg << " studio-haze=" << d_sh << " golden-haze=" << d_gh);
    WARN("mean RGB studio=(" << ms.r << "," << ms.g << "," << ms.b << ") golden=(" << mg.r << "," << mg.g << ","
                             << mg.b << ") haze=(" << mh.r << "," << mh.g << "," << mh.b << ")");
    CHECK(d_sg > 3.0);
    CHECK(d_sh > 3.0);
    CHECK(d_gh > 2.0);
    // The golden hour grade is warmer than the neutral studio look.
    CHECK(mg.r / (std::max)(mg.b, 1.0) > ms.r / (std::max)(ms.b, 1.0) + 0.05);
    // No contamination: the default render before and after is the same.
    CHECK(mean_abs_diff(base, after) < 1.0);
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
    rt.shutdown();
    std::error_code ec;
    fs::remove_all(dir, ec);
}

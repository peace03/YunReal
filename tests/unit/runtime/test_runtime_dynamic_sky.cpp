// ECR-G07 runtime acceptance: T1 everything-off is bit-identical, T11 sunset sweep without jumps
// and with a warming / cooling ambient, T12 frozen clouds while paused and a hole-free 4K capture.
// Every run ends with zero validation errors (T13).
#include <catch2/catch_test_macros.hpp>

#include "yunreal/asset/image_io.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

constexpr yr::u32 kW = 96;
constexpr yr::u32 kH = 64;

struct TempDir {
    std::filesystem::path dir;
    TempDir() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() / ("yr_runtime_dynsky_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

/// Camera 2 m up, 5 deg above the horizon over a large rough grey ground; sun at `elev` deg.
std::filesystem::path write_scene(const TempDir& tmp, const std::string& sky, yr::f32 elev) {
    std::ofstream(tmp.dir / "ground.yun.mat.json", std::ios::binary | std::ios::trunc)
        << R"({ "shader": "pbr_deferred", "scalars": { "roughness": 0.8, "metallic": 0.0 },
               "vectors": { "base_color": [0.5, 0.5, 0.5, 1.0] } })";
    const auto path = tmp.dir / "dynsky.yun.scene.json";
    std::ofstream(path, std::ios::binary | std::ios::trunc) << R"({ "version": "1.0",
  "settings": { "fixed_dt": 0.016666668, "seed": 1 },
  "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 2, 6], "rotation_euler_deg": [5, 0, 0] },
        "Camera": { "fov_deg": 60.0, "near_plane": 0.1, "far_plane": 5000.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [)" << -elev << R"(, 150, 0] },
        "DirectionalLight": { "intensity_lux": 60000.0, "cast_shadows": false } } },
    { "id": "Sky", "components": { "SkyAtmosphere": )" << sky << R"(,
        "PostProcessVolume": { "bloom_enabled": false, "taa_enabled": false, "volumetric_fog_enabled": false } } },
    { "id": "Ground", "components": { "Transform": { "position": [0, -0.5, 0], "scale": [400, 1, 400] },
        "MeshRenderer": { "mesh": "procedural://cube", "material": "ground.yun.mat.json", "visible": true } } }
  ]
})";
    return path;
}

bool start(yr::runtime::EngineRuntime& rt, const std::filesystem::path& scene) {
    if (!rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = false,
                        .enable_audio = false, .enable_animation = false, .enable_scripts = false,
                        .enable_rt_gi = false, .enable_particles = false, .width = kW, .height = kH})) {
        return false;
    }
    REQUIRE(rt.load_scene_file(scene).has_value());
    return true;
}

/// hdr_lit as rgb floats (finite).
std::vector<yr::f32> hdr(yr::runtime::EngineRuntime& rt) {
    rt.rhi_device()->wait_idle();
    auto rb = rt.rhi_device()->readback_texture(rt.aov_texture("hdr_lit"));
    REQUIRE(rb.has_value());
    REQUIRE(rb->size() == static_cast<std::size_t>(kW) * kH * 8u);
    std::vector<yr::f32> out(static_cast<std::size_t>(kW) * kH * 3u);
    for (std::size_t i = 0; i < static_cast<std::size_t>(kW) * kH; ++i) {
        for (std::size_t c = 0; c < 3; ++c) {
            yr::u16 h = 0;
            std::memcpy(&h, rb->data() + i * 8u + c * 2u, 2u);
            REQUIRE((h & 0x7C00u) != 0x7C00u);
            out[i * 3 + c] = glm::unpackHalf1x16(h);
        }
    }
    return out;
}

/// Mean colour of rows [row0, kH) (all rows by default).
std::array<double, 3> mean_rgb(const std::vector<yr::f32>& rgb, yr::u32 row0 = 0) {
    std::array<double, 3> m{};
    const std::size_t first = static_cast<std::size_t>(row0) * kW * 3u;
    for (std::size_t i = first; i < rgb.size(); ++i) m[i % 3] += rgb[i];
    for (auto& v : m) v /= static_cast<double>((rgb.size() - first) / 3);
    return m;
}

double luminance(const std::array<double, 3>& c) { return 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]; }

double mean_abs_diff(const std::vector<yr::f32>& a, const std::vector<yr::f32>& b) {
    double s = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) s += std::abs(a[i] - b[i]);
    return s / static_cast<double>(a.size());
}

} // namespace

TEST_CASE("ECR-G07 T1: dynamic sky and clouds off render bit-identically to the default sky",
          "[runtime][atmosphere][gpu]") {
    const auto run = [](const std::string& sky, std::vector<yr::f32>& out) {
        TempDir tmp;
        yr::runtime::EngineRuntime rt;
        if (!start(rt, write_scene(tmp, sky, 30.0f))) return false;
        REQUIRE(rt.render_frame().has_value());
        REQUIRE(rt.render_frame().has_value());
        out = hdr(rt);
        CHECK(rt.rhi_device()->validation_error_count() == 0u);
        rt.shutdown();
        return true;
    };
    std::vector<yr::f32> plain, tuned;
    if (!run("{}", plain)) SKIP("Headless Vulkan runtime unavailable");
    REQUIRE(run(R"({ "dynamic_sky": false, "cloud_enabled": false, "cloud_coverage": 1.0, "cloud_density": 3.0,
                    "cloud_wind": [80, 20], "moon_intensity": 0.5, "cloud_shadow_strength": 1.0 })",
                tuned));
    CHECK(plain == tuned);
}

TEST_CASE("ECR-G07 T11: sun sweep 30 -> -6 deg is smooth and shifts the colour temperature",
          "[runtime][atmosphere][gpu]") {
    TempDir tmp;
    yr::runtime::EngineRuntime rt;
    if (!start(rt, write_scene(tmp, R"({ "dynamic_sky": true })", 30.0f))) SKIP("Headless Vulkan runtime unavailable");
    constexpr int kFrames = 240;
    double prev_lum = 0.0, max_step = 0.0;
    std::array<double, 3> at30{}, at3{}, at_m6{};
    for (int i = 0; i <= kFrames; ++i) {
        const yr::f32 elev = 30.0f - 36.0f * static_cast<yr::f32>(i) / static_cast<yr::f32>(kFrames);
        rt.world().raw().lookup("Sun").get_mut<yr::ecs::Transform>().rotation_euler_deg[0] = -elev;
        REQUIRE(rt.render_frame().has_value());
        const auto img = hdr(rt);
        const auto c = mean_rgb(img);
        const auto g = mean_rgb(img, kH * 3u / 4u); // ground only
        const double lum = luminance(c);
        REQUIRE(lum > 0.0);
        if (i > 0) max_step = std::max(max_step, std::abs(std::log(lum / prev_lum)));
        prev_lum = lum;
        if (i == 0) at30 = g;
        if (i == 180) at3 = g;     // 30 - 36 * 0.75 = 3 deg
        if (i == kFrames) at_m6 = g;
    }
    INFO("max adjacent log-luminance step " << max_step);
    CHECK(max_step < 0.25);                                // no frame-to-frame pops
    CHECK(at3[0] / at3[2] > at30[0] / at30[2]);            // golden hour is warmer than midday
    CHECK(at_m6[2] / at_m6[0] > at3[2] / at3[0]);          // blue hour is cooler than sunset
    CHECK(luminance(at_m6) < luminance(at3));
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
    rt.shutdown();
}

TEST_CASE("ECR-G07 T12: clouds freeze with sim time and a 4K capture has no holes",
          "[runtime][atmosphere][clouds][gpu]") {
    TempDir tmp;
    yr::runtime::EngineRuntime rt;
    const std::string sky = R"({ "dynamic_sky": true, "cloud_enabled": true, "cloud_coverage": 0.6,
                                 "cloud_wind": [400, 0] })";
    if (!start(rt, write_scene(tmp, sky, 35.0f))) SKIP("Headless Vulkan runtime unavailable");
    rt.world().raw().lookup("Cam").get_mut<yr::ecs::Transform>().rotation_euler_deg[0] = 30.0f; // mostly sky
    const auto settle = [&] {
        for (int i = 0; i < 32; ++i) REQUIRE(rt.render_frame().has_value()); // whole Bayer cycles
        return hdr(rt);
    };
    const auto a = settle();
    const auto b = settle(); // no sim step: the cloud field must not move
    REQUIRE(rt.step_simulation(120, 1.0f / 60.0f, 42).has_value());
    const auto c = settle(); // 2 s of 400 m/s wind
    const double frozen = mean_abs_diff(a, b);
    const double moved = mean_abs_diff(b, c);
    INFO("frozen " << frozen << " moved " << moved);
    CHECK(frozen < 1e-3 * std::max(luminance(mean_rgb(a)), 1e-3));
    CHECK(moved > 10.0 * frozen);

    const auto png = tmp.dir / "clouds_4k.png";
    REQUIRE(rt.capture_screenshot(3840, 2160, png).has_value());
    auto img = yr::asset::load_image_rgba8(png.string());
    REQUIRE(img.has_value());
    REQUIRE(img->width == 3840u);
    REQUIRE(img->height == 2160u);
    std::size_t black = 0;
    for (std::size_t i = 0; i < img->pixels.size(); i += 4) {
        if (img->pixels[i] == 0 && img->pixels[i + 1] == 0 && img->pixels[i + 2] == 0) ++black;
    }
    CHECK(black == 0u);
    REQUIRE(rt.render_frame().has_value()); // live size restored
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
    rt.shutdown();
}

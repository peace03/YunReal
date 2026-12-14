// SkyAtmosphere.time_of_day_h: the solar position replaces the DirectionalLight rotation, so the
// morning sun lights the east (+X) side of a ball and the evening sun the west side, whatever the
// light entity's rotation; north_heading_deg turns the compass.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/runtime/engine_runtime.hpp"

#include <glm/gtc/packing.hpp>

#include <array>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

namespace fs = std::filesystem;
constexpr yr::u32 kSize = 64;

struct TempDir {
    fs::path dir;
    TempDir() {
        dir = fs::temp_directory_path() /
              ("yr_time_of_day_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

/// Camera along -Z at a ball; sun only (no IBL, no fog). The light points straight down.
fs::path write_scene(const fs::path& dir, const std::string& name, const std::string& sky) {
    const fs::path path = dir / name;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << R"({ "version": "1.0", "settings": { "fixed_dt": 0.016666668, "seed": 1 },
  "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 0.8, 2.5] },
        "Camera": { "fov_deg": 60.0, "near_plane": 0.1, "far_plane": 100.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-90, 0, 0] },
        "DirectionalLight": { "intensity_lux": 20000.0, "cast_shadows": false },
        "PostProcessVolume": { "bloom_enabled": false, "taa_enabled": false, "volumetric_fog_enabled": false,
                               "aerial_perspective_strength": 0.0, "auto_exposure_enabled": false } } },
    { "id": "Sky", "components": { "SkyAtmosphere": { "ibl_intensity": 0.0)"
        << (sky.empty() ? "" : ", ") << sky << R"( } } },
    { "id": "Ball", "components": { "Transform": { "position": [0, 0, 0] },
        "MeshRenderer": { "mesh": "procedural://uv_sphere" } } }
  ]
})";
    REQUIRE(out.good());
    return path;
}

/// Mean hdr_lit luminance-ish (green) of the ball's left and right flanks.
std::array<float, 2> flanks(yr::runtime::EngineRuntime& rt, const fs::path& scene) {
    REQUIRE(rt.load_scene_file(scene).has_value());
    auto stats = rt.render_frame();
    REQUIRE(stats.has_value());
    CHECK(stats->validation_errors == 0u);
    rt.rhi_device()->wait_idle();
    auto rb = rt.rhi_device()->readback_texture(rt.aov_texture("hdr_lit"));
    REQUIRE(rb.has_value());
    REQUIRE(rb->size() >= std::size_t{kSize} * kSize * 8u);
    const auto mean = [&](yr::u32 cx, yr::u32 cy) {
        float sum = 0.0f;
        for (yr::u32 y = cy - 2u; y < cy + 2u; ++y) {
            for (yr::u32 x = cx - 2u; x < cx + 2u; ++x) {
                yr::u16 h = 0;
                std::memcpy(&h, rb->data() + (std::size_t{y} * kSize + x) * 8u + 2u, 2u);
                sum += glm::unpackHalf1x16(h) / 16.0f;
            }
        }
        return sum;
    };
    return {mean(kSize / 2u - 6u, kSize / 2u + 10u), mean(kSize / 2u + 6u, kSize / 2u + 10u)};
}

} // namespace

TEST_CASE("Runtime: SkyAtmosphere time_of_day_h moves the sun off the DirectionalLight rotation",
          "[runtime][gpu][sky][time_of_day]") {
    TempDir tmp;
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = false,
                        .enable_audio = false, .enable_animation = false, .enable_scripts = false,
                        .enable_rt_gi = false, .enable_particles = false, .enable_hot_reload = false,
                        .width = kSize, .height = kSize})) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    const auto overhead = flanks(rt, write_scene(tmp.dir, "off.yun.scene.json", ""));
    const auto morning = flanks(rt, write_scene(tmp.dir, "am.yun.scene.json",
                                                R"("time_of_day_h": 8.0, "latitude_deg": 0.0, "day_of_year": 80.0)"));
    const auto evening = flanks(rt, write_scene(tmp.dir, "pm.yun.scene.json",
                                                R"("time_of_day_h": 16.0, "latitude_deg": 0.0, "day_of_year": 80.0)"));
    const auto turned = flanks(rt, write_scene(tmp.dir, "turned.yun.scene.json",
                                               R"("time_of_day_h": 8.0, "latitude_deg": 0.0, "day_of_year": 80.0, "north_heading_deg": 180.0)"));
    INFO("overhead " << overhead[0] << "/" << overhead[1] << " morning " << morning[0] << "/" << morning[1]
                     << " evening " << evening[0] << "/" << evening[1] << " turned " << turned[0] << "/" << turned[1]);
    // Off: the light's straight-down rotation lights both flanks alike.
    CHECK(std::abs(overhead[0] - overhead[1]) <= 0.1f * std::max(overhead[0], overhead[1]));
    // 8 h: sun in the east (+X, screen right); 16 h: in the west; north at +Z mirrors the morning.
    CHECK(morning[1] > 3.0f * morning[0]);
    CHECK(evening[0] > 3.0f * evening[1]);
    CHECK(turned[0] > 3.0f * turned[1]);
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
}

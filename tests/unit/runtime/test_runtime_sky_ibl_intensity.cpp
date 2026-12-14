// SkyAtmosphere sky_intensity / sky_tint / ibl_intensity: the visible sky and the image-based light
// scale apart from each other and from the exposure; the defaults keep the previous image.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/asset/image_io.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <glm/gtc/packing.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
constexpr yr::u32 kSize = 64;

struct TempDir {
    fs::path dir;
    TempDir() {
        dir = fs::temp_directory_path() /
              ("yr_sky_ibl_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

/// Uniform grey-blue sky HDRI (the whole sphere): IBL and background both come from it.
void write_hdri(const fs::path& path) {
    std::vector<yr::f32> px(64u * 32u * 4u);
    for (std::size_t i = 0; i < px.size(); i += 4) {
        px[i] = 1.5f;
        px[i + 1] = 2.0f;
        px[i + 2] = 3.0f;
        px[i + 3] = 1.0f;
    }
    REQUIRE(yr::asset::write_hdr_rgba32f(path.string(), 64u, 32u, px).has_value());
}

/// Camera looking along -Z at a ball in the lower half; the top rows are sky. No sun, so the ball is
/// lit by IBL only. `sky` is the SkyAtmosphere body ("" = no SkyAtmosphere entity).
fs::path write_scene(const fs::path& dir, const std::string& name, bool hdri, const std::string& sky, float ev = 0.0f) {
    const fs::path path = dir / name;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << R"({ "version": "1.0", "settings": { "fixed_dt": 0.016666668, "seed": 1)"
        << (hdri ? R"(, "environment_hdri": "sky.hdr")" : "") << R"( },
  "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 0.8, 2.5] },
        "Camera": { "fov_deg": 60.0, "near_plane": 0.1, "far_plane": 100.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-45, 0, 0] },
        "DirectionalLight": { "intensity_lux": 0.0, "cast_shadows": false },
        "PostProcessVolume": { "bloom_enabled": false, "taa_enabled": false, "volumetric_fog_enabled": false,
                               "aerial_perspective_strength": 0.0, "auto_exposure_enabled": false,
                               "exposure_ev": )" << ev << R"( } } },)"
        << (sky.empty() ? std::string() : R"(
    { "id": "Sky", "components": { "SkyAtmosphere": { )" + sky + " } } },") << R"(
    { "id": "Ball", "components": { "Transform": { "position": [0, 0, 0] },
        "MeshRenderer": { "mesh": "procedural://uv_sphere" } } }
  ]
})";
    REQUIRE(out.good());
    return path;
}

struct Frame {
    std::array<float, 3> sky;  ///< hdr_lit, top rows (linear, before exposure)
    std::array<float, 3> ball; ///< hdr_lit, ball centre
};

Frame render(yr::runtime::EngineRuntime& rt, const fs::path& scene) {
    REQUIRE(rt.load_scene_file(scene).has_value());
    auto stats = rt.render_frame();
    REQUIRE(stats.has_value());
    CHECK(stats->validation_errors == 0u);
    rt.rhi_device()->wait_idle();
    auto rb = rt.rhi_device()->readback_texture(rt.aov_texture("hdr_lit"));
    REQUIRE(rb.has_value());
    REQUIRE(rb->size() >= std::size_t{kSize} * kSize * 8u);
    // Mean of a 4 x 4 block around (x, y).
    const auto mean = [&](yr::u32 cx, yr::u32 cy) {
        std::array<float, 3> sum{};
        for (yr::u32 y = cy - 2u; y < cy + 2u; ++y) {
            for (yr::u32 x = cx - 2u; x < cx + 2u; ++x) {
                for (std::size_t k = 0; k < 3; ++k) {
                    yr::u16 h = 0;
                    std::memcpy(&h, rb->data() + (std::size_t{y} * kSize + x) * 8u + k * 2u, 2u);
                    sum[k] += glm::unpackHalf1x16(h) / 16.0f;
                }
            }
        }
        return sum;
    };
    return Frame{.sky = mean(kSize / 2u, 4u), .ball = mean(kSize / 2u, kSize / 2u + 10u)};
}

bool near(float a, float b, float rel) {
    return std::abs(a - b) <= rel * std::max(std::abs(b), 1e-4f);
}

} // namespace

TEST_CASE("Runtime: SkyAtmosphere sky_intensity / sky_tint / ibl_intensity scale sky and IBL separately",
          "[runtime][gpu][ibl][sky]") {
    TempDir tmp;
    write_hdri(tmp.dir / "sky.hdr");
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = false,
                        .enable_audio = false, .enable_animation = false, .enable_scripts = false,
                        .enable_rt_gi = false, .enable_particles = false, .enable_hot_reload = false,
                        .width = kSize, .height = kSize})) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    for (const bool hdri : {true, false}) {
        INFO((hdri ? "environment_hdri" : "procedural sky"));
        const Frame none = render(rt, write_scene(tmp.dir, "none.yun.scene.json", hdri, ""));
        const Frame base = render(rt, write_scene(tmp.dir, "base.yun.scene.json", hdri, R"("dynamic_sky": false)"));
        const Frame dim_sky = render(rt, write_scene(tmp.dir, "dim.yun.scene.json", hdri, R"("sky_intensity": 0.5)"));
        const Frame tint = render(rt, write_scene(tmp.dir, "tint.yun.scene.json", hdri,
                                                  R"("sky_tint": [1.0, 0.5, 0.25])"));
        const Frame dim_ibl = render(rt, write_scene(tmp.dir, "ibl.yun.scene.json", hdri, R"("ibl_intensity": 0.25)"));
        const Frame bright = render(rt, write_scene(tmp.dir, "ev.yun.scene.json", hdri, R"("sky_intensity": 0.5)", 1.0f));
        INFO("base sky " << base.sky[0] << "," << base.sky[1] << "," << base.sky[2] << " ball " << base.ball[0] << ","
                         << base.ball[1] << "," << base.ball[2]);
        INFO("dim sky " << dim_sky.sky[1] << " ball " << dim_sky.ball[1] << " | ibl sky " << dim_ibl.sky[1] << " ball "
                        << dim_ibl.ball[1] << " | tint sky " << tint.sky[0] << "," << tint.sky[1] << ","
                        << tint.sky[2]);
        REQUIRE(base.sky[1] > 1e-3f);
        REQUIRE(base.ball[1] > 1e-3f);
        for (std::size_t k = 0; k < 3; ++k) {
            // Defaults (or no SkyAtmosphere at all) keep the previous image.
            CHECK(near(none.sky[k], base.sky[k], 0.01f));
            CHECK(near(none.ball[k], base.ball[k], 0.01f));
            // sky_intensity halves the visible sky only; the IBL-lit ball stays.
            CHECK(near(dim_sky.sky[k], 0.5f * base.sky[k], 0.03f));
            CHECK(near(dim_sky.ball[k], base.ball[k], 0.02f));
            // ibl_intensity scales the IBL-lit ball only; the sky stays.
            CHECK(near(dim_ibl.ball[k], 0.25f * base.ball[k], 0.05f));
            CHECK(near(dim_ibl.sky[k], base.sky[k], 0.01f));
            // hdr_lit is before the exposure: exposure_ev leaves it as the same scene without it.
            CHECK(near(bright.sky[k], dim_sky.sky[k], 0.01f));
        }
        constexpr std::array<float, 3> kTint{1.0f, 0.5f, 0.25f};
        for (std::size_t k = 0; k < 3; ++k) {
            CHECK(near(tint.sky[k], kTint[k] * base.sky[k], 0.03f));
            CHECK(near(tint.ball[k], base.ball[k], 0.02f));
        }
    }
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
}

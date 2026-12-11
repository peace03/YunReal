// ECR-G05/G06 runtime acceptance: WaterSurface maps onto PbrWaterData, every visible WaterSurface
// draws in the pbr_water pass (bounded ones only inside bounds_xz), and the horizon ocean survives
// sky atmosphere and fog.
#include <catch2/catch_test_macros.hpp>

#include "runtime_internal.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <limits>
#include <memory>
#include <string_view>
#include <thread>
#include <vector>

#include <spdlog/sinks/callback_sink.h>
#include <spdlog/spdlog.h>

namespace {

constexpr yr::u32 kW = 96;
constexpr yr::u32 kH = 64;

struct Frame {
    std::vector<yr::f32> lum;
    bool water_pass = false;
    std::vector<std::string> passes;
    yr::u32 validation_errors = 0;
    bool ray_query = false;
};

/// Camera 5 m above the sea looking 4 degrees down, sun, sky atmosphere, fog, plus `water` entities.
std::string scene(const std::string& water) {
    return R"({ "version": "1.0", "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 5, 0], "rotation_euler_deg": [-4, 0, 0] },
        "Camera": { "fov_deg": 60.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-35, 30, 0] },
        "DirectionalLight": { "intensity_lux": 60000.0, "cast_shadows": false } } },
    { "id": "Sky", "components": { "SkyAtmosphere": {},
        "PostProcessVolume": { "volumetric_fog_enabled": true, "fog_density": 0.02 } } })" +
           water + "\n] }";
}

std::string water_entity(const char* id, bool visible, float sea, const char* extra = "") {
    return std::string(",\n    { \"id\": \"") + id + "\", \"components\": { \"WaterSurface\": { \"visible\": " +
           (visible ? "true" : "false") + ", \"sea_level_y\": " + std::to_string(sea) + extra + " } } }";
}

Frame render(const std::string& text, const std::filesystem::path& screenshot = {}) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto dir = std::filesystem::temp_directory_path() / ("yr_runtime_water_" + std::to_string(stamp));
    std::filesystem::create_directories(dir);
    const auto path = dir / "water.yun.scene.json";
    std::ofstream(path, std::ios::binary) << text;
    Frame out;
    {
        yr::runtime::EngineRuntime rt;
        REQUIRE(rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true,
                               .enable_physics = false, .enable_audio = false, .enable_animation = false,
                               .enable_scripts = false, .enable_rt_gi = false, .enable_particles = false,
                               .width = kW, .height = kH}));
        REQUIRE(rt.load_scene_file(path).has_value());
        REQUIRE(rt.render_frame().has_value());
        auto report = rt.profile_frame(1);
        REQUIRE(report.has_value());
        out.water_pass = std::any_of(report->passes.begin(), report->passes.end(),
                                     [](const auto& p) { return p.pass_name == "pbr_water"; });
        for (const auto& p : report->passes) {
            out.passes.push_back(p.pass_name);
        }
        out.ray_query = rt.rhi_device()->capabilities().ray_query_supported;
        rt.rhi_device()->wait_idle();
        auto rb = rt.rhi_device()->readback_texture(rt.aov_texture("hdr_lit"));
        REQUIRE(rb.has_value());
        REQUIRE(rb->size() >= kW * kH * 8u);
        out.lum.resize(kW * kH);
        for (std::size_t i = 0; i < out.lum.size(); ++i) {
            std::array<yr::f32, 3> c{};
            for (std::size_t k = 0; k < 3; ++k) {
                yr::u16 h = 0;
                std::memcpy(&h, rb->data() + i * 8u + k * 2u, 2u);
                c[k] = glm::unpackHalf1x16(h);
            }
            out.lum[i] = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
        }
        if (!screenshot.empty()) {
            REQUIRE(rt.capture_screenshot(960, 540, screenshot).has_value());
        }
        out.validation_errors = rt.rhi_device()->validation_error_count();
        rt.shutdown();
    }
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    return out;
}

yr::f32 max_rel_diff(const Frame& a, const Frame& b) {
    yr::f32 m = 0.0f;
    for (std::size_t i = 0; i < a.lum.size(); ++i) {
        m = std::max(m, std::abs(a.lum[i] - b.lum[i]) / std::max(std::max(a.lum[i], b.lum[i]), 1e-3f));
    }
    return m;
}

/// Largest relative luminance difference inside rows [y0, y1) x columns [x0, x1).
yr::f32 region_diff(const Frame& a, const Frame& b, yr::u32 y0, yr::u32 y1, yr::u32 x0, yr::u32 x1) {
    yr::f32 m = 0.0f;
    for (yr::u32 y = y0; y < y1; ++y) {
        for (yr::u32 x = x0; x < x1; ++x) {
            const std::size_t i = static_cast<std::size_t>(y) * kW + x;
            m = std::max(m, std::abs(a.lum[i] - b.lum[i]) / std::max(std::max(a.lum[i], b.lum[i]), 1e-3f));
        }
    }
    return m;
}

std::filesystem::path evidence_path(const char* name) {
    const char* dir = std::getenv("YR_WATER_EVIDENCE_DIR");
    return dir != nullptr && *dir != '\0' ? std::filesystem::path(dir) / name : std::filesystem::path{};
}

} // namespace

TEST_CASE("WaterSurface maps onto PbrWaterData", "[runtime][water]") {
    yr::ecs::WaterSurface s{};
    s.sea_level_y = -1.5f;
    s.wave_mode = "fft";
    s.reflection_mode = "ibl";
    s.clipmap_levels = 40u;
    s.wet_darken = 0.3f;
    auto d = yr::runtime::detail::water_render_data(s, 12.0f);
    CHECK(d.sea_level_y == -1.5f);
    CHECK(d.time_seconds == 12.0f);
    CHECK(d.wave_mode == yr::render::WaterWaveMode::Fft);
    CHECK(d.reflection_mode == yr::render::WaterReflectionMode::Ibl);
    CHECK(d.clipmap_levels == 12u);
    CHECK(d.wet_darken == 0.3f);
    CHECK(d.wave_height_m == s.wave_height_m);
    CHECK(!d.foam_tex.is_valid());
    for (auto [mode, expected] : {std::pair{"ssr", yr::render::WaterReflectionMode::Ssr},
                                  std::pair{"planar", yr::render::WaterReflectionMode::Planar},
                                  std::pair{"rt", yr::render::WaterReflectionMode::Rt},
                                  std::pair{"bogus", yr::render::WaterReflectionMode::Ssr}}) {
        s.reflection_mode = mode;
        CHECK(yr::runtime::detail::water_render_data(s, 0.0f).reflection_mode == expected);
    }
    s.wave_mode = "bogus";
    CHECK(yr::runtime::detail::water_render_data(s, 0.0f).wave_mode == yr::render::WaterWaveMode::Gerstner);
}

TEST_CASE("Runtime ocean: visible WaterSurfaces, horizon survives sky and fog", "[runtime][water][vulkan]") {
    const Frame ocean = render(scene(water_entity("Sea", true, 0.0f)));
    const Frame hidden = render(scene(water_entity("Sea", false, 0.0f)));
    CHECK(ocean.water_pass);
    CHECK_FALSE(hidden.water_pass);

    // Rows just below the horizon (~row 28) are open ocean hundreds of meters away: after the sky
    // and fog passes they must still differ from the water-less sky there.
    yr::u32 changed = 0, total = 0;
    for (yr::u32 y = 31; y < 36; ++y) {
        for (yr::u32 x = 0; x < kW; ++x) {
            const std::size_t i = static_cast<std::size_t>(y) * kW + x;
            ++total;
            changed += std::abs(ocean.lum[i] - hidden.lum[i]) > 0.02f * std::max(hidden.lum[i], 1e-3f) ? 1u : 0u;
        }
    }
    INFO("horizon pixels changed " << changed << "/" << total);
    CHECK(changed * 10u >= total * 9u);

    // Every visible WaterSurface renders: an invisible one is skipped, two visible ones both draw.
    const Frame skip_invisible = render(scene(water_entity("A", false, -2.0f) + water_entity("B", true, 0.0f)));
    const Frame low_only = render(scene(water_entity("A", true, -2.0f)));
    const Frame both = render(scene(water_entity("A", true, -2.0f) + water_entity("B", true, 0.0f)));
    CHECK(max_rel_diff(skip_invisible, ocean) < 1e-3f);
    CHECK(max_rel_diff(both, low_only) > 0.05f);
    CHECK(max_rel_diff(low_only, ocean) > 0.05f);
    for (const Frame* f : {&ocean, &hidden, &skip_invisible, &low_only, &both}) {
        CHECK(f->validation_errors == 0u);
    }
}

TEST_CASE("Runtime water: an ocean and a bounded lake render together, each with its own level",
          "[runtime][water][vulkan]") {
    // Ocean 2 m below a calm green lake clamped to x [-20, 20], z [-60, -15] in front of the camera
    // (screen rows ~33-46 at 96 x 64; its far edge spans only the middle columns).
    const std::string lake = water_entity(
        "Lake", true, 0.0f,
        R"(, "wave_height_m": 0.05, "wave_length_m": 6.0, "scatter_color": [0.05, 0.35, 0.12],
             "absorption_rgb": [0.9, 0.2, 0.5], "bounds_xz": [-20.0, -60.0, 20.0, -15.0])");
    const std::string ocean = water_entity("Sea", true, -2.0f, R"(, "wave_mode": "fft", "wave_height_m": 1.2)");
    const std::filesystem::path shot = evidence_path("water_ocean_and_rect_lake.png");
    const Frame ocean_only = render(scene(ocean));
    const Frame with_lake = render(scene(lake + ocean), shot); // lake listed first: oceans sort first
    const Frame lake_only = render(scene(lake));
    CHECK(with_lake.water_pass);
    // Inside the lake rectangle the lake is drawn over the ocean ...
    CHECK(region_diff(with_lake, ocean_only, 37, 44, 40, 56) > 0.05f);
    // ... outside it (near water below the lake's z range, far sides) the ocean is untouched.
    CHECK(region_diff(with_lake, ocean_only, 52, 64, 0, kW) < 2e-3f);
    CHECK(region_diff(with_lake, ocean_only, 33, 37, 0, 6) < 2e-3f); // far rows: the lake is narrower than the view
    // The lake alone is clamped: the water-less rows below it differ from the ocean scene.
    CHECK(region_diff(lake_only, ocean_only, 52, 64, 0, kW) > 0.05f);
    for (const Frame* f : {&ocean_only, &with_lake, &lake_only}) {
        CHECK(f->validation_errors == 0u);
    }
}

TEST_CASE("Runtime water: a disc lake around its Transform with a soft rim over the ocean",
          "[runtime][water][vulkan][disc]") {
    // Lake disc: center (0, -35), radius 15 m (z -50..-20), 4 m soft rim, own absorption/foam/caustics.
    const std::string lake = std::string(",\n    { \"id\": \"Lake\", \"components\": { \"Transform\": "
                                         "{ \"position\": [0, 0, -35] }, \"WaterSurface\": { \"sea_level_y\": 0.0, ") +
                             R"("radius_m": 15.0, "edge_softness_m": 4.0, "wave_height_m": 0.05, "wave_length_m": 3.0,
                                "absorption_rgb": [0.9, 0.12, 0.35], "scatter_color": [0.04, 0.3, 0.1],
                                "shore_foam_intensity": 0.2, "caustics_intensity": 0.5 } } })";
    const std::string ocean = water_entity("Sea", true, -2.0f, R"(, "wave_mode": "fft", "wave_height_m": 1.2)");
    const Frame ocean_only = render(scene(ocean));
    const Frame with_lake = render(scene(lake + ocean), evidence_path("water_ocean_and_disc_lake.png"));
    std::string hard = lake;
    hard.replace(hard.find("\"edge_softness_m\": 4.0"), 22, "\"edge_softness_m\": 0.0");
    const Frame hard_rim = render(scene(hard + ocean));
    CHECK(region_diff(with_lake, ocean_only, 36, 41, 44, 52) > 0.05f); // lake center
    CHECK(region_diff(with_lake, ocean_only, 52, 64, 0, kW) < 2e-3f);  // nearer than z -20: ocean
    CHECK(region_diff(with_lake, ocean_only, 33, 37, 0, 6) < 2e-3f);   // far sides: ocean
    // The soft rim blends the lake into the ocean: it differs from a hard rim near the edge only.
    CHECK(region_diff(with_lake, hard_rim, 30, 52, 0, kW) > 0.05f);
    CHECK(region_diff(with_lake, hard_rim, 38, 40, 46, 50) < 0.02f); // refraction/SSR see the rim a little
    for (const Frame* f : {&ocean_only, &with_lake, &hard_rim}) {
        CHECK(f->validation_errors == 0u);
    }
}

TEST_CASE("Runtime water reflection modes: planar/rt add their passes only when selected", "[runtime][water][vulkan]") {
    // A cube above the sea gives the RT scene one instance (no --rt-gi: the runtime starts an
    // acceleration-structure-only RT-GI pipeline for reflection_mode "rt").
    const std::string cube = R"(,
    { "id": "Box", "components": { "Transform": { "position": [0, 2, -12], "scale": [2, 2, 2] },
        "MeshRenderer": { "mesh": "procedural://cube" } } })";
    const auto with_mode = [&](const char* mode) {
        return render(scene(cube + water_entity("Sea", true, 0.0f,
                                                (std::string(", \"reflection_mode\": \"") + mode + "\"").c_str())));
    };
    const auto has = [](const Frame& f, const char* name) {
        return std::find(f.passes.begin(), f.passes.end(), name) != f.passes.end();
    };
    const Frame ssr = with_mode("ssr");
    const Frame planar = with_mode("planar");
    const Frame rt = with_mode("rt");
    for (const Frame* f : {&ssr, &planar, &rt}) {
        CHECK(f->water_pass);
        CHECK(f->validation_errors == 0u);
    }
    CHECK_FALSE(has(ssr, "pbr_water_planar_project"));
    CHECK_FALSE(has(ssr, "pbr_water_rt_trace"));
    CHECK(has(planar, "pbr_water_planar_clear"));
    CHECK(has(planar, "pbr_water_planar_project"));
    CHECK(has(planar, "pbr_water_planar_resolve"));
    CHECK_FALSE(has(planar, "pbr_water_rt_trace"));
    // RT-GI trace passes stay off: only the water traces.
    CHECK_FALSE(has(rt, "rt_reflections"));
    CHECK_FALSE(has(rt, "rt_composite"));
    if (rt.ray_query) {
        CHECK(has(rt, "pbr_water_rt_trace"));
    } else {
        CHECK_FALSE(has(rt, "pbr_water_rt_trace"));
        CHECK(max_rel_diff(rt, ssr) == 0.0f); // no ray query: "rt" renders as "ssr"
    }
}

TEST_CASE("Runtime water reflection switches rt -> ssr -> rt in one runtime", "[runtime][water][vulkan]") {
    // Switching away from "rt" tears the acceleration-structure-only RT-GI down; switching back
    // rebuilds it and the water traces again, with the sync-validated device staying clean.
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto dir = std::filesystem::temp_directory_path() / ("yr_runtime_water_switch_" + std::to_string(stamp));
    std::filesystem::create_directories(dir);
    const auto path = dir / "water.yun.scene.json";
    std::ofstream(path, std::ios::binary) << scene(R"(,
    { "id": "Box", "components": { "Transform": { "position": [0, 2, -12], "scale": [2, 2, 2] },
        "MeshRenderer": { "mesh": "procedural://cube" } } })" +
                                                   water_entity("Sea", true, 0.0f, ", \"reflection_mode\": \"rt\""));
    {
        yr::runtime::EngineRuntime rt;
        REQUIRE(rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true,
                               .enable_physics = false, .enable_audio = false, .enable_animation = false,
                               .enable_scripts = false, .enable_rt_gi = false, .enable_particles = false,
                               .width = kW, .height = kH}));
        REQUIRE(rt.load_scene_file(path).has_value());
        const bool ray_query = rt.rhi_device()->capabilities().ray_query_supported;
        for (const char* mode : {"rt", "ssr", "rt"}) {
            rt.world().raw().each([&](yr::ecs::WaterSurface& w) { w.reflection_mode = mode; });
            REQUIRE(rt.render_frame().has_value());
            auto report = rt.profile_frame(1);
            REQUIRE(report.has_value());
            const auto has = [&](const char* name) {
                return std::any_of(report->passes.begin(), report->passes.end(),
                                   [&](const auto& p) { return p.pass_name == name; });
            };
            const bool traced = ray_query && std::string(mode) == "rt";
            INFO("mode " << mode << " ray_query " << ray_query);
            CHECK(has("pbr_water"));
            CHECK(has("pbr_water_rt_trace") == traced);
            // The accel-only RT-GI exists only while "rt" is selected (torn down on ssr, rebuilt after).
            CHECK((rt.last_frame_stats().rt_instances > 0u) == traced);
        }
        CHECK(rt.rhi_device()->validation_error_count() == 0u);
        rt.shutdown();
    }
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Runtime shore foam mask: file stamp reload and terrain spacing check", "[runtime][water][vulkan][mask]") {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto dir = std::filesystem::temp_directory_path() / ("yr_runtime_water_mask_" + std::to_string(stamp));
    std::filesystem::create_directories(dir);
    // 33 x 33 ramp along +X: h = 2 - 0.25 * local_x (sea level 0 at local x 8), terrain origin (-16, -16).
    {
        std::string r16(33u * 33u * 2u, '\0');
        for (yr::u32 z = 0; z < 33u; ++z) {
            for (yr::u32 x = 0; x < 33u; ++x) {
                const auto v = static_cast<yr::u16>(std::lround((9.0 - 0.25 * x) / 10.0 * 65535.0));
                std::memcpy(r16.data() + (z * 33u + x) * 2u, &v, 2u);
            }
        }
        std::ofstream(dir / "height.r16", std::ios::binary) << r16;
    }
    const auto png = [&](yr::u8 red) {
        yr::asset::ImageRgba8 img{.width = 4, .height = 4};
        img.pixels.assign(4u * 4u * 4u, 255u);
        for (yr::u32 i = 0; i < 16u; ++i) img.pixels[i * 4u] = red;
        REQUIRE(yr::asset::write_png_rgba8((dir / "mask.png").string(), img).has_value());
    };
    std::ofstream(dir / "scene.yun.scene.json", std::ios::binary) << R"({ "version": "1.0", "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 20, 0], "rotation_euler_deg": [-90, 0, 0] },
        "Camera": { "fov_deg": 60.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-60, 30, 0] },
        "DirectionalLight": { "intensity_lux": 60000.0, "cast_shadows": false } } },
    { "id": "Ground", "components": { "Transform": { "position": [-16, 0, -16] },
        "Terrain": { "heightmap": "height.r16", "heightmap_width": 33, "heightmap_height": 33,
                     "sample_spacing_m": 1.0, "height_scale": 10.0, "height_offset": -7.0, "layers": [ {} ] } } },
    { "id": "Sea", "components": { "WaterSurface": { "wave_height_m": 0.0, "choppiness": 0.0,
        "shore_foam_depth_m": 1.5, "shore_foam_intensity": 0.0, "crest_foam_intensity": 0.0,
        "reflection_mode": "ibl", "caustics_intensity": 0.0, "wet_darken": 0.0, "wet_roughness_drop": 0.0,
        "shore_foam_mask": "mask.png" } } }
] })";
    struct LogCapture {
        std::vector<std::string> lines;
        std::shared_ptr<spdlog::logger> logger = yr::get_logger();
        std::shared_ptr<spdlog::sinks::callback_sink_st> sink = std::make_shared<spdlog::sinks::callback_sink_st>(
            [this](const spdlog::details::log_msg& msg) { lines.emplace_back(msg.payload.data(), msg.payload.size()); });
        LogCapture() { logger->sinks().push_back(sink); }
        ~LogCapture() { std::erase(logger->sinks(), sink); }
        LogCapture(const LogCapture&) = delete;
        LogCapture& operator=(const LogCapture&) = delete;
        [[nodiscard]] std::size_t count(std::string_view needle) const {
            return static_cast<std::size_t>(std::count_if(
                lines.begin(), lines.end(), [&](const std::string& l) { return l.find(needle) != std::string::npos; }));
        }
    } log;
    {
        yr::runtime::EngineRuntime rt;
        if (auto init = rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true,
                                       .enable_physics = false, .enable_audio = false, .enable_animation = false,
                                       .enable_scripts = false, .enable_rt_gi = false, .enable_particles = false,
                                       .enable_hot_reload = false, .width = kW, .height = kH});
            !init) {
            SKIP("Headless Vulkan runtime unavailable: " << yr::describe(init.error()));
        }
        REQUIRE(rt.load_scene_file(dir / "scene.yun.scene.json").has_value());
        auto sea = [&]() -> yr::ecs::WaterSurface& { return rt.world().raw().lookup("Sea").get_mut<yr::ecs::WaterSurface>(); };
        // Mean hdr_lit luminance after a few frames (shore foam brightens the shallow band a lot).
        const auto mean_lum = [&] {
            for (int i = 0; i < 4; ++i) REQUIRE(rt.render_frame().has_value());
            rt.rhi_device()->wait_idle();
            auto rb = rt.rhi_device()->readback_texture(rt.aov_texture("hdr_lit"));
            REQUIRE(rb.has_value());
            REQUIRE(rb->size() >= kW * kH * 8u);
            double sum = 0.0;
            for (std::size_t i = 0; i < std::size_t{kW} * kH; ++i) {
                std::array<yr::f32, 3> c{};
                for (std::size_t k = 0; k < 3; ++k) {
                    yr::u16 h = 0;
                    std::memcpy(&h, rb->data() + i * 8u + k * 2u, 2u);
                    c[k] = glm::unpackHalf1x16(h);
                }
                sum += 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2];
            }
            return sum / (double{kW} * kH);
        };
        const double off = mean_lum(); // intensity 0
        sea().shore_foam_intensity = 1.0f;
        const double missing = mean_lum(); // no mask file yet: unmasked foam
        INFO("off " << off << " missing-file foam " << missing);
        REQUIRE(missing > off * 1.02);
        const double foam = missing - off;

        png(0u); // the file appears later: the content stamp (re-checked about once a second) uploads it
        std::this_thread::sleep_for(std::chrono::milliseconds(1100));
        const double black = mean_lum();
        INFO("black " << black);
        CHECK(std::abs(black - off) < 0.2 * foam);

        std::this_thread::sleep_for(std::chrono::milliseconds(1100)); // a new mtime
        png(255u);                                                    // same path, new content
        std::this_thread::sleep_for(std::chrono::milliseconds(1100));
        const double white = mean_lum();
        INFO("white " << white);
        CHECK(white - off > 0.5 * foam);

        // A Terrain whose sample_spacing_m is not > 0 gives no splat UV: warned once, mask ignored.
        for (const float bad : {0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN()}) {
            rt.world().raw().lookup("Ground").get_mut<yr::ecs::Terrain>().sample_spacing_m = bad;
            REQUIRE(rt.render_frame().has_value());
        }
        CHECK(log.count("shore_foam_mask needs a Terrain with sample_spacing_m > 0") == 1u);
        CHECK(rt.rhi_device()->validation_error_count() == 0u);
        rt.shutdown();
    }
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

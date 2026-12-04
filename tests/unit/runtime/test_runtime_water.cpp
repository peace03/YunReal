// ECR-G05/G06 runtime acceptance: WaterSurface maps onto PbrWaterData, the scene's first visible
// WaterSurface draws the pbr_water pass, and the horizon ocean survives sky atmosphere and fog.
#include <catch2/catch_test_macros.hpp>

#include "runtime_internal.hpp"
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

Frame render(const std::string& text) {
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

TEST_CASE("Runtime ocean: first visible WaterSurface, horizon survives sky and fog", "[runtime][water][vulkan]") {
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

    // Only the first visible WaterSurface renders: an invisible one is skipped, a later one ignored.
    const Frame skip_invisible = render(scene(water_entity("A", false, -2.0f) + water_entity("B", true, 0.0f)));
    const Frame low_only = render(scene(water_entity("A", true, -2.0f)));
    const Frame first_wins = render(scene(water_entity("A", true, -2.0f) + water_entity("B", true, 0.0f)));
    CHECK(max_rel_diff(skip_invisible, ocean) < 1e-3f);
    CHECK(max_rel_diff(first_wins, low_only) < 1e-3f);
    CHECK(max_rel_diff(low_only, ocean) > 0.05f);
    for (const Frame* f : {&ocean, &hidden, &skip_invisible, &low_only, &first_wins}) {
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

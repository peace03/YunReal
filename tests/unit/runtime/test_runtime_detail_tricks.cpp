// Item 176 low-cost photoreal finish through the full runtime RDG: every feature is off by default
// (the image stays within the frame-to-frame noise floor), and each one, switched on, changes only
// what it should. Bit-exact identity against the previous build is checked by the A/B captures of
// docs/experiments/detail_tricks_2026 (the per-frame noise of GTAO / shadows keeps a floor here).
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/components.hpp"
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
        dir = std::filesystem::temp_directory_path() / ("yr_runtime_detail_tricks_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

// A glossy cube (left), a window cube (right, interior material) on a floor; TAA off so frames are
// deterministic.
constexpr std::string_view kScene = R"({
  "version": "1.0",
  "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 1, 5] },
        "Camera": { "fov_deg": 60.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-40, 30, 0] },
        "DirectionalLight": { "intensity_lux": 60000.0, "cast_shadows": true } } },
    { "id": "Sky", "components": { "PostProcessVolume": { "taa_enabled": false, "bloom_enabled": false,
        "volumetric_fog_enabled": false } } },
    { "id": "Floor", "components": { "Transform": { "position": [0, -0.1, 0], "scale": [10, 0.2, 10] },
        "MeshRenderer": { "mesh": "procedural://cube", "material": "floor.yun.mat.json", "visible": true } } },
    { "id": "A", "components": { "Transform": { "position": [-1.2, 0.6, 0] },
        "MeshRenderer": { "mesh": "procedural://cube", "material": "gloss.yun.mat.json", "visible": true } } },
    { "id": "B", "components": { "Transform": { "position": [1.2, 0.6, 0] },
        "MeshRenderer": { "mesh": "procedural://cube", "material": "window.yun.mat.json", "visible": true } } }
  ]
})";

constexpr std::string_view kGloss = R"({"shader":"pbr_deferred","scalars":{"metallic":0.0,"roughness":0.25},
  "vectors":{"base_color":[0.6,0.6,0.6,1]}})";
constexpr std::string_view kFloor = R"({"shader":"pbr_deferred","scalars":{"metallic":0.0,"roughness":0.8},
  "vectors":{"base_color":[0.5,0.5,0.5,1]}})";

constexpr yr::u32 kW = 96;
constexpr yr::u32 kH = 64;

using Image = std::vector<unsigned char>;

Image render(yr::runtime::EngineRuntime& rt, int frames) {
    for (int f = 0; f < frames; ++f) {
        REQUIRE(rt.render_frame().has_value());
    }
    rt.rhi_device()->wait_idle();
    auto rb = rt.rhi_device()->readback_texture(rt.aov_texture("final_ldr"));
    REQUIRE(rb.has_value());
    REQUIRE(rb->size() >= kW * kH * 4u);
    return Image(rb->begin(), rb->begin() + kW * kH * 4u);
}

/// Mean absolute RGB difference (0..255) inside [x0, x1) x [y0, y1).
double diff(const Image& a, const Image& b, int x0, int x1, int y0, int y1) {
    double sum = 0.0;
    int n = 0;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const std::size_t i = (static_cast<std::size_t>(y) * kW + static_cast<std::size_t>(x)) * 4u;
            for (int c = 0; c < 3; ++c) {
                sum += std::abs(static_cast<int>(a[i + c]) - static_cast<int>(b[i + c]));
            }
            ++n;
        }
    }
    return sum / (3.0 * n);
}

double mean(const Image& a, int x0, int x1, int y0, int y1) {
    double sum = 0.0;
    int n = 0;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const std::size_t i = (static_cast<std::size_t>(y) * kW + static_cast<std::size_t>(x)) * 4u;
            sum += a[i] + a[i + 1] + a[i + 2];
            ++n;
        }
    }
    return sum / (3.0 * n);
}

void write(const std::filesystem::path& p, std::string_view text) {
    std::ofstream out(p, std::ios::binary);
    out << text;
}

template <typename F>
void with_volume(yr::runtime::EngineRuntime& rt, F&& edit) {
    flecs::entity sky = rt.world().raw().lookup("Sky");
    REQUIRE(sky.is_valid());
    yr::ecs::PostProcessVolume v = sky.get<yr::ecs::PostProcessVolume>();
    edit(v);
    sky.set<yr::ecs::PostProcessVolume>(v);
}

bool has_pass(yr::runtime::EngineRuntime& rt, std::string_view name) {
    return std::ranges::any_of(rt.last_pass_reports(), [&](const auto& p) { return p.pass_name == name; });
}

} // namespace

TEST_CASE("Runtime: item 176 finish features are off by default and each changes its target",
          "[runtime][detail_tricks][gpu]") {
    TempDirGuard tmp;
    write(tmp.dir / "scene.yun.scene.json", kScene);
    write(tmp.dir / "gloss.yun.mat.json", kGloss);
    write(tmp.dir / "floor.yun.mat.json", kFloor);
    // Starts as the plain glossy material; switched to the interior window further below.
    write(tmp.dir / "window.yun.mat.json", kGloss);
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
    REQUIRE(rt.load_scene_file(tmp.dir / "scene.yun.scene.json").has_value());
    const Image base = render(rt, 4);
    const Image base2 = render(rt, 4);
    const double noise = diff(base, base2, 0, kW, 0, kH); // per-frame noise floor without TAA / grain
    REQUIRE(noise < 0.2);
    const double same = 2.0 * noise + 0.05;
    CHECK_FALSE(has_pass(rt, "light_shafts"));

    SECTION("explicit zeros keep the image") {
        with_volume(rt, [](auto& v) {
            v.surface_detail = 0.0f;
            v.rock_detail = 0.0f;
            v.film_grain = 0.0f;
        });
        CHECK(diff(base, render(rt, 4), 0, kW, 0, kH) < same);
    }
    SECTION("surface finish varies the cubes, the opt-out material stays") {
        write(tmp.dir / "floor.yun.mat.json", R"({"shader":"pbr_deferred","scalars":{"metallic":0.0,"roughness":0.8,
          "surface_detail":0},"vectors":{"base_color":[0.5,0.5,0.5,1]}})");
        with_volume(rt, [](auto& v) { v.surface_detail = 1.0f; });
        const Image on = render(rt, 4);
        CHECK(diff(base, on, 20, 45, 22, 48) > 0.3); // glossy cube A: macro variation, smudges
        CHECK(diff(base, on, 0, kW, 58, kH) < same + 0.1); // floor strip in front: opted out
    }
    SECTION("film grain is animated noise over the whole frame") {
        with_volume(rt, [](auto& v) { v.film_grain = 1.0f; });
        const Image g1 = render(rt, 1);
        const Image g2 = render(rt, 1);
        CHECK(diff(base, g1, 0, kW, 0, kH) > 1.0);
        CHECK(diff(g1, g2, 0, kW, 0, kH) > 1.0);
        CHECK(std::abs(mean(base, 0, kW, 0, kH) - mean(g1, 0, kW, 0, kH)) < 2.0); // zero-mean
    }
    SECTION("interior mapping shows a lit room behind the window cube") {
        write(tmp.dir / "window.yun.mat.json", R"({"shader":"pbr_deferred","scalars":{"metallic":0.0,"roughness":0.05,
          "interior_depth":1.0,"interior_light":40.0,"interior_curtains":0.5},
          "vectors":{"base_color":[0.6,0.6,0.6,1],"interior_room_size":[1.0,1.0]}})");
        const Image room = render(rt, 4);
        CHECK(diff(base, room, 52, 72, 22, 48) > 3.0);
        CHECK(diff(base, room, 15, 40, 22, 48) < same + 0.1); // cube A untouched
    }
    SECTION("a procedural grime decal darkens only its box; a light shaft adds light") {
        std::string with_decal(kScene);
        with_decal.insert(with_decal.rfind(']'), R"(, { "id": "Grime", "components": {
            "Transform": { "position": [0, 0, 1.5], "scale": [2, 0.5, 2] },
            "Decal": { "kind": "grime", "pattern_scale_m": 0.5 } } })");
        write(tmp.dir / "decal.yun.scene.json", with_decal);
        REQUIRE(rt.load_scene_file(tmp.dir / "decal.yun.scene.json").has_value());
        const Image cracked = render(rt, 4);
        CHECK(mean(cracked, 30, 66, 44, kH) < mean(base, 30, 66, 44, kH) - 0.5);
        CHECK(diff(base, cracked, 0, 20, 0, 30) < same + 0.1);
        REQUIRE(rt.load_scene_file(tmp.dir / "scene.yun.scene.json").has_value());

        flecs::entity s = rt.world().raw().entity("Shaft");
        s.set<yr::ecs::Transform>({.position = {0.0f, 1.5f, 1.0f}, .scale = {0.8f, 3.0f, 0.8f}});
        s.set<yr::ecs::LightShaft>({.intensity = 4.0f});
        const Image shaft = render(rt, 4);
        CHECK(has_pass(rt, "light_shafts"));
        CHECK(mean(shaft, 40, 56, 10, 40) > mean(base, 40, 56, 10, 40) + 2.0);
        CHECK(diff(base, shaft, 0, 12, 0, kH) < same + 0.1);
        s.destruct();
        render(rt, 3); // pass timings trail the submission by a frame
        CHECK_FALSE(has_pass(rt, "light_shafts"));
    }
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
    rt.shutdown();
}

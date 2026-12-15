// Cheap-fake ①: a VfxEffect sprite layer with `flipbook` plays the engine-baked fluid atlas on one
// card (shape from the bake, not the procedural mask); `source: ""` is bit-identical to no field.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/runtime/engine_runtime.hpp"

#include <algorithm>
#include <chrono>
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
        dir = std::filesystem::temp_directory_path() / ("yr_runtime_flipbook_test_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

constexpr yr::u32 kW = 128;
constexpr yr::u32 kH = 96;
constexpr int kFrames = 6;

void write_file(const std::filesystem::path& path, std::string_view text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

/// One static 2.5 m card at (0, 1.5, 0) in front of the camera; `flipbook` is spliced into the layer.
std::filesystem::path write_scene(const std::filesystem::path& dir, std::string_view name, std::string_view flipbook,
                                  bool with_effect = true) {
    const std::string recipe = std::string(R"({ "version": "0", "name": "card", "seed": 3,
      "bounds": { "min": [-1.3, -1.3, -1.3], "max": [1.3, 1.3, 1.3] },
      "layers": [ { "name": "flame", "renderer": "sprite", "count": 1, "lifetime_sec": 60.0, "blend": "additive",
                    "emitter": { "shape": "point", "speed": [0, 0] }, "size": [2.5, 2.5], "soft": 0.0,
                    "color_start": [1.0, 0.5, 0.2, 1.0], "color_end": [1.0, 0.5, 0.2, 1.0], "intensity": 2.0)") +
                               std::string(flipbook) + " } ] }";
    write_file(dir / (std::string(name) + ".yun.vfx.json"), recipe);
    std::string scene = R"({ "version": "1.0", "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 1.5, 6] }, "Camera": { "fov_deg": 60.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-50, 30, 0] },
        "DirectionalLight": { "intensity_lux": 3000.0, "cast_shadows": true } } },
    { "id": "Wall", "components": { "Transform": { "position": [0, 1.5, -6], "scale": [30, 20, 0.4] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } })";
    if (with_effect) {
        scene += R"(,
    { "id": "Fx", "components": { "Transform": { "position": [0, 1.5, 0] },
        "VfxEffect": { "recipe": ")" + std::string(name) + R"(.yun.vfx.json", "tier": "high", "enabled": true } } })";
    }
    scene += "\n] }";
    const auto path = dir / (std::string(name) + ".yun.scene.json");
    write_file(path, scene);
    return path;
}

std::vector<yr::u8> render(const std::filesystem::path& scene) {
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize({.headless = true,
                        .enable_validation = true,
                        .enable_rhi = true,
                        .enable_physics = false,
                        .enable_audio = false,
                        .enable_animation = false,
                        .enable_scripts = false,
                        .enable_rt_gi = false,
                        .enable_particles = true,
                        .width = kW,
                        .height = kH})) {
        return {};
    }
    REQUIRE(rt.load_scene_file(scene).has_value());
    for (int i = 0; i < kFrames; ++i) REQUIRE(rt.render_frame().has_value());
    rt.rhi_device()->wait_idle();
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
    auto rb = rt.rhi_device()->readback_texture(rt.aov_texture("lit"));
    REQUIRE(rb.has_value());
    return *rb;
}

/// Summed RGB increase over `base` in rows [y0, y1) of the card's columns.
long long added(const std::vector<yr::u8>& img, const std::vector<yr::u8>& base, yr::u32 y0, yr::u32 y1) {
    long long sum = 0;
    for (yr::u32 y = y0; y < y1; ++y) {
        for (yr::u32 x = 48; x < 80; ++x) {
            for (yr::u32 c = 0; c < 3; ++c) {
                const std::size_t i = (static_cast<std::size_t>(y) * kW + x) * 4u + c;
                sum += std::max(0, int(img[i]) - int(base[i]));
            }
        }
    }
    return sum;
}

} // namespace

TEST_CASE("Runtime VFX flipbook: an empty source is bit-identical to no flipbook field",
          "[runtime][vfx][flipbook][gpu]") {
    TempDirGuard tmp;
    const auto plain = render(write_scene(tmp.dir, "plain", ""));
    if (plain.empty()) SKIP("Headless Vulkan runtime unavailable");
    const auto off = render(write_scene(tmp.dir, "off", R"(, "flipbook": { "source": "" })"));
    CHECK(off == plain);
}

TEST_CASE("Runtime VFX flipbook: a fire card takes the baked flame shape (bottom-heavy, not the round mask)",
          "[runtime][vfx][flipbook][gpu]") {
    TempDirGuard tmp;
    const auto base = render(write_scene(tmp.dir, "base", "", false));
    if (base.empty()) SKIP("Headless Vulkan runtime unavailable");
    const auto mask = render(write_scene(tmp.dir, "mask", ""));
    const auto fire = render(write_scene(tmp.dir, "fire", R"(, "flipbook": { "source": "fire", "resolution": 32 })"));
    // The card spans rows ~31..65 around the centre row 48.
    const long long mask_top = added(mask, base, 31, 48), mask_bottom = added(mask, base, 48, 65);
    const long long fire_top = added(fire, base, 31, 48), fire_bottom = added(fire, base, 48, 65);
    INFO("mask top " << mask_top << " bottom " << mask_bottom << " | fire top " << fire_top << " bottom " << fire_bottom);
    CHECK(mask_bottom < 2 * mask_top); // the procedural soft mask is symmetric
    CHECK(fire_bottom > 0);
    CHECK(fire_bottom > 2 * fire_top); // the baked flame rises from the bottom of the card
    CHECK(fire != mask);
}

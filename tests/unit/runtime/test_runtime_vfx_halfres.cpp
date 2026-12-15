// Cheap-fake ⑤: a VfxEffect recipe with `resolution: "half"` draws offscreen at half resolution and
// is composited by a depth-aware upsample: it looks like the full-resolution draw and leaks no smoke
// over an opaque pole standing in front of it (no halo); `"full"` is bit-identical to no field.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/runtime/engine_runtime.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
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
        dir = std::filesystem::temp_directory_path() / ("yr_runtime_halfres_test_" + std::to_string(stamp));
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

/// A static 2.5 m alpha card at (0, 1.5, 0); `resolution` is spliced into the recipe. `pole` puts a
/// thin opaque box 2 m in front of the card, over its middle.
std::filesystem::path write_scene(const std::filesystem::path& dir, std::string_view name, std::string_view resolution,
                                  bool with_effect, bool pole) {
    const std::string recipe = R"({ "version": "0", "name": "card", "seed": 3)" + std::string(resolution) + R"(,
      "bounds": { "min": [-1.3, -1.3, -1.3], "max": [1.3, 1.3, 1.3] },
      "layers": [ { "name": "smoke", "renderer": "sprite", "count": 1, "lifetime_sec": 60.0, "blend": "alpha",
                    "emitter": { "shape": "point", "speed": [0, 0] }, "size": [2.5, 2.5], "soft": 0.0,
                    "color_start": [0.2, 0.6, 1.0, 0.9], "color_end": [0.2, 0.6, 1.0, 0.9], "intensity": 2.0 } ] })";
    write_file(dir / (std::string(name) + ".yun.vfx.json"), recipe);
    std::string scene = R"({ "version": "1.0", "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 1.5, 6] }, "Camera": { "fov_deg": 60.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-50, 30, 0] },
        "DirectionalLight": { "intensity_lux": 3000.0, "cast_shadows": true } } },
    { "id": "Wall", "components": { "Transform": { "position": [0, 1.5, -6], "scale": [30, 20, 0.4] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } })";
    if (pole) {
        scene += R"(,
    { "id": "Pole", "components": { "Transform": { "position": [0, 1.5, 2], "scale": [0.3, 6, 0.3] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } })";
    }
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

int diff(const std::vector<yr::u8>& a, const std::vector<yr::u8>& b, std::size_t px) {
    int d = 0;
    for (std::size_t c = 0; c < 3; ++c) d += std::abs(int(a[px * 4u + c]) - int(b[px * 4u + c]));
    return d;
}

} // namespace

TEST_CASE("Runtime VFX half resolution: \"full\" is bit-identical to no resolution field", "[runtime][vfx][halfres][gpu]") {
    TempDirGuard tmp;
    const auto plain = render(write_scene(tmp.dir, "plain", "", true, false));
    if (plain.empty()) SKIP("Headless Vulkan runtime unavailable");
    const auto full = render(write_scene(tmp.dir, "full", R"(, "resolution": "full")", true, false));
    CHECK(full == plain);
}

TEST_CASE("Runtime VFX half resolution: same card, no smoke over a nearer opaque pole",
          "[runtime][vfx][halfres][gpu]") {
    TempDirGuard tmp;
    const auto pole = render(write_scene(tmp.dir, "pole", "", false, true));
    if (pole.empty()) SKIP("Headless Vulkan runtime unavailable");
    const auto bare = render(write_scene(tmp.dir, "bare", "", true, false)); // the card, no pole
    const auto full = render(write_scene(tmp.dir, "full", "", true, true));
    const auto half = render(write_scene(tmp.dir, "half", R"(, "resolution": "half")", true, true));
    long long card_full = 0, card_half = 0, leak_half = 0;
    int pole_px = 0;
    for (std::size_t px = 0; px < static_cast<std::size_t>(kW) * kH; ++px) {
        // The pole hides the card: the card shows without the pole, the full-res draw leaves the
        // pole untouched (edge pixels the TAA blends with the card are neither).
        const int under = diff(full, pole, px);
        if (diff(bare, pole, px) > 30 && under == 0) {
            ++pole_px;
            leak_half += diff(half, pole, px);
        } else {
            card_full += under;
            card_half += diff(half, pole, px);
        }
    }
    INFO("pole px " << pole_px << " | card full " << card_full << " half " << card_half << " | leak " << leak_half);
    REQUIRE(pole_px > 100);
    REQUIRE(card_full > 10000);
    CHECK(half != full);                                          // the half-resolution path ran
    CHECK(std::abs(card_half - card_full) * 33 < card_full);      // same card within 3 % (no gap at the pole)
    CHECK(leak_half * 50 < card_full);                            // no halo over the pole
}

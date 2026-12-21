// Item 213 (Phase E3): Terrain3D-style control map. A 32-layer control map renders through the
// control variant of the clipmap G-Buffer pass (base / overlay / blend per texel, hole bit), and at
// 1080p its terrain_gbuffer cost is compared with the 8-layer two-splat-map path.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/asset/image_io.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct TempDirGuard {
    std::filesystem::path dir;
    TempDirGuard() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() / ("yr_runtime_terrain_control_test_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

void write_bytes(const std::filesystem::path& path, const void* data, std::size_t size) {
    std::ofstream out(path, std::ios::out | std::ios::trunc | std::ios::binary);
    REQUIRE(out.is_open());
    out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
}

void write_r16(const std::filesystem::path& path, yr::u32 n) {
    std::vector<yr::u16> q(static_cast<std::size_t>(n) * n);
    for (yr::u32 z = 0; z < n; ++z) {
        for (yr::u32 x = 0; x < n; ++x) {
            const yr::f32 fx = static_cast<yr::f32>(x), fz = static_cast<yr::f32>(z);
            const yr::f32 h = 0.5f + 0.25f * std::sin(fx * 0.031f) * std::cos(fz * 0.027f) + 0.1f * std::sin(fx * 0.13f + fz * 0.07f);
            q[static_cast<std::size_t>(z) * n + x] = static_cast<yr::u16>(std::lround(h * 65535.0f));
        }
    }
    write_bytes(path, q.data(), q.size() * sizeof(yr::u16));
}

void write_png(const std::filesystem::path& path, yr::u32 res, const std::function<std::array<yr::u8, 4>(yr::u32, yr::u32)>& fn) {
    yr::asset::ImageRgba8 img{.width = res, .height = res};
    img.pixels.resize(static_cast<std::size_t>(res) * res * 4u);
    for (yr::u32 y = 0; y < res; ++y) {
        for (yr::u32 x = 0; x < res; ++x) {
            const auto c = fn(x, y);
            std::copy(c.begin(), c.end(), img.pixels.begin() + (static_cast<std::ptrdiff_t>(y) * res + x) * 4);
        }
    }
    REQUIRE(yr::asset::write_png_rgba8(path.string(), img).has_value());
}

/// Layer l: a distinct hue (golden-angle hue walk) with a height pattern in alpha.
std::array<yr::u8, 3> layer_color(yr::u32 l) {
    const yr::f32 h = std::fmod(static_cast<yr::f32>(l) * 0.618034f, 1.0f) * 6.0f;
    const auto ch = [&](yr::f32 o) {
        const yr::f32 k = std::fmod(o + h, 6.0f);
        return static_cast<yr::u8>(40.0f + 180.0f * std::clamp(std::min(k, 4.0f - k), 0.0f, 1.0f));
    };
    return {ch(5.0f), ch(3.0f), ch(1.0f)};
}

void write_layers(const std::filesystem::path& dir, yr::u32 count, yr::u32 res) {
    for (yr::u32 l = 0; l < count; ++l) {
        const auto c = layer_color(l);
        write_png(dir / ("layer" + std::to_string(l) + ".png"), res, [&](yr::u32 x, yr::u32 y) {
            return std::array<yr::u8, 4>{c[0], c[1], c[2], static_cast<yr::u8>((x * 7u + y * 3u + l * 50u) % 256u)};
        });
    }
}

/// Control map: base layer by 16-texel cells, overlay layer offset by 7, blend ramps within a cell;
/// `holes`: the hole bit on every texel.
void write_control(const std::filesystem::path& path, yr::u32 n, yr::u32 layers, bool holes) {
    std::vector<yr::u32> c(static_cast<std::size_t>(n) * n);
    for (yr::u32 z = 0; z < n; ++z) {
        for (yr::u32 x = 0; x < n; ++x) {
            const yr::u32 base = ((x / 16u) * 5u + (z / 16u) * 3u) % layers;
            const yr::u32 overlay = (base + 7u) % layers;
            const yr::u32 blend = ((x % 16u) * 16u + (z % 16u)) & 255u;
            c[static_cast<std::size_t>(z) * n + x] = (base << 27u) | (overlay << 22u) | (blend << 14u) | (holes ? 4u : 0u);
        }
    }
    write_bytes(path, c.data(), c.size() * sizeof(yr::u32));
}

/// Two splat maps over 8 layers (same cell layout as the control map, two layers per pixel).
void write_splats(const std::filesystem::path& dir) {
    for (yr::u32 m = 0; m < 2u; ++m) {
        write_png(dir / ("splat" + std::to_string(m) + ".png"), 512, [&](yr::u32 x, yr::u32 y) {
            const yr::u32 base = ((x / 16u) * 5u + (y / 16u) * 3u) % 8u;
            const yr::u32 overlay = (base + 7u) % 8u;
            const yr::u8 blend = static_cast<yr::u8>(((x % 16u) * 16u + (y % 16u)) & 255u);
            std::array<yr::u8, 4> w{};
            for (yr::u32 k = 0; k < 4u; ++k) {
                const yr::u32 layer = m * 4u + k;
                yr::u32 v = 0;
                if (layer == base) v += 255u - blend;
                if (layer == overlay) v += blend;
                w[k] = static_cast<yr::u8>(std::min(v, 255u));
            }
            return w;
        });
    }
}

std::string scene_json(yr::u32 n, std::string_view camera, std::string_view terrain_extra) {
    return std::string(R"({
  "version": "1.0",
  "entities": [
    { "id": "Cam", "components": { "Transform": )") + std::string(camera) + R"(,
        "Camera": { "fov_deg": 60.0, "far_plane": 4000.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-40, 30, 0] },
        "DirectionalLight": { "intensity_lux": 80000.0, "cast_shadows": true } } },
    { "id": "Ground", "components": { "Transform": { "position": [-100, -20, -100] },
      "Terrain": { "heightmap": "height.r16", "heightmap_width": )" + std::to_string(n) +
           R"(, "heightmap_height": )" + std::to_string(n) + R"(, "sample_spacing_m": 1.0, "height_scale": 40.0)" +
           std::string(terrain_extra) + R"( } } }
  ]
})";
}

std::string layers_json(yr::u32 count, yr::f32 tiling) {
    std::string s = R"(, "layers": [)";
    for (yr::u32 l = 0; l < count; ++l) {
        s += (l ? ", " : "") + std::string(R"({ "albedo": "layer)") + std::to_string(l) + R"(.png", "tiling_m": )" +
             std::to_string(tiling) + " }";
    }
    return s + "]";
}

} // namespace

TEST_CASE("Runtime: a 32-layer Terrain control map renders base / overlay blends and cuts holes",
          "[runtime][terrain][gpu]") {
    TempDirGuard tmp;
    constexpr yr::u32 kN = 257, kW = 160, kH = 96;
    write_r16(tmp.dir / "height.r16", kN);
    write_layers(tmp.dir, 32, 16);
    write_control(tmp.dir / "control.r32", kN, 32, false);
    write_control(tmp.dir / "holes.r32", kN, 32, true);
    const auto scene = tmp.dir / "control.yun.scene.json";
    const std::string terrain = layers_json(32, 4.0f) + R"(, "control_map": "control.r32", "cliff_layer": 31)";
    {
        std::ofstream out(scene, std::ios::binary);
        out << scene_json(kN, R"({ "position": [0, 40, 60], "rotation_euler_deg": [-30, 0, 0] })", terrain);
    }
    yr::runtime::EngineRuntime rt;
    if (auto init = rt.initialize({.headless = true,
                                   .enable_validation = true,
                                   .enable_rhi = true,
                                   .enable_physics = false,
                                   .enable_audio = false,
                                   .enable_animation = false,
                                   .enable_scripts = false,
                                   .enable_particles = false,
                                   .enable_hot_reload = false,
                                   .width = kW,
                                   .height = kH});
        !init) {
        SKIP("Headless Vulkan runtime unavailable: " << yr::describe(init.error()));
    }
    REQUIRE(rt.load_scene_file(scene).has_value());
    const auto albedo_stats = [&](std::size_t& covered, std::size_t& hues) {
        const auto report = rt.profile_frame(1);
        REQUIRE(report.has_value());
        CHECK(report->validation_errors == 0u);
        CHECK(std::ranges::any_of(report->passes, [](const auto& p) { return p.pass_name == "terrain_gbuffer"; }));
        rt.rhi_device()->wait_idle();
        auto albedo = rt.rhi_device()->readback_texture(rt.aov_texture("albedo"));
        REQUIRE(albedo.has_value());
        std::set<yr::u32> quantized;
        covered = 0;
        for (std::size_t y = kH / 2u; y < kH; ++y) {
            for (std::size_t x = 0; x < kW; ++x) {
                const std::size_t i = (y * kW + x) * 4u;
                if ((*albedo)[i + 3] == 0u) continue;
                ++covered;
                quantized.insert(((*albedo)[i] / 32u) << 16u | ((*albedo)[i + 1] / 32u) << 8u | ((*albedo)[i + 2] / 32u));
            }
        }
        hues = quantized.size();
    };
    std::size_t covered = 0, hues = 0;
    albedo_stats(covered, hues);
    INFO("covered " << covered << ", quantized colors " << hues);
    CHECK(covered == (kH / 2u) * kW);
    CHECK(hues >= 24u); // many of the 32 layers and their blends are visible

    // Hole bit on every texel: the G-Buffer pass draws no terrain pixel.
    rt.world().raw().lookup("Ground").get_mut<yr::ecs::Terrain>().control_map = "holes.r32";
    albedo_stats(covered, hues);
    CHECK(covered == 0u);
}

TEST_CASE("Runtime: 32-layer control map G-Buffer cost vs 8-layer splat maps at 1080p",
          "[runtime][terrain][gpu][perf]") {
    TempDirGuard tmp;
    constexpr yr::u32 kN = 2049;
    write_r16(tmp.dir / "height.r16", kN);
    write_layers(tmp.dir, 32, 512);
    write_control(tmp.dir / "control.r32", kN, 32, false);
    write_splats(tmp.dir);
    const auto scene = tmp.dir / "control.yun.scene.json";
    {
        std::ofstream out(scene, std::ios::binary);
        out << scene_json(kN, R"({ "position": [900, 40, 900] })",
                          layers_json(8, 0.5f) + R"(, "splatmaps": ["splat0.png", "splat1.png"], "cliff_layer": 3)");
    }
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize({.headless = true,
                        .enable_validation = false,
                        .enable_rhi = true,
                        .enable_physics = false,
                        .enable_audio = false,
                        .enable_animation = false,
                        .enable_scripts = false,
                        .enable_particles = false,
                        .enable_hot_reload = false,
                        .width = 1920,
                        .height = 1080})) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    const auto& caps = rt.rhi_device()->capabilities();
    if (caps.dedicated_vram_bytes < (2ull << 30u)) SKIP("1080p terrain budget applies to discrete GPUs");
    REQUIRE(rt.load_scene_file(scene).has_value());
    const flecs::entity cam = rt.world().raw().lookup("Cam");
    struct View {
        const char* name;
        std::array<yr::f32, 3> position;
        std::array<yr::f32, 3> rotation;
    };
    const std::array<View, 3> views{{{"horizon", {900.0f, 30.0f, 900.0f}, {-5.0f, 30.0f, 0.0f}},
                                     {"oblique", {500.0f, 80.0f, 500.0f}, {-25.0f, 135.0f, 0.0f}},
                                     {"top_down", {1000.0f, 400.0f, 1000.0f}, {-89.0f, 0.0f, 0.0f}}}};
    const auto measure = [&](const View& v) {
        auto& tr = cam.get_mut<yr::ecs::Transform>();
        tr.position = v.position;
        tr.rotation_euler_deg = v.rotation;
        double best = -1.0;
        for (int attempt = 0; attempt < 5; ++attempt) { // best of five: a shared GPU only adds time
            const auto report = rt.profile_frame(3);
            REQUIRE(report.has_value());
            for (const auto& p : report->passes) {
                if (p.pass_name == "terrain_gbuffer" && (best < 0.0 || p.gpu_time_ms < best)) best = p.gpu_time_ms;
            }
        }
        return best;
    };
    std::array<double, 3> splat{}, control{};
    for (std::size_t i = 0; i < views.size(); ++i) splat[i] = measure(views[i]);
    auto& terrain = rt.world().raw().lookup("Ground").get_mut<yr::ecs::Terrain>();
    terrain.layers.clear();
    for (yr::u32 l = 0; l < 32u; ++l) terrain.layers.push_back({.albedo = "layer" + std::to_string(l) + ".png", .tiling_m = 0.5f});
    terrain.control_map = "control.r32";
    terrain.cliff_layer = 31;
    for (std::size_t i = 0; i < views.size(); ++i) control[i] = measure(views[i]);
    for (std::size_t i = 0; i < views.size(); ++i) {
        WARN(views[i].name << ": terrain_gbuffer splat8 " << splat[i] << " ms, control32 " << control[i] << " ms, delta "
                           << control[i] - splat[i] << " ms (" << caps.adapter_name << ")");
        REQUIRE(splat[i] >= 0.0);
        REQUIRE(control[i] >= 0.0);
        CHECK(control[i] - splat[i] <= 0.2); // PLAN E3: +0.2 ms over the 8-layer path
    }
}

// ECR-G01/G02 runtime acceptance: a scene Terrain loads its .r16 heightmap and layer PNGs, gets an
// automatic Jolt heightfield collider (physics and ctx.raycast agree with the heightmap), renders
// through the clipmap G-Buffer/CSM passes and meets the 1080p terrain_gbuffer budget.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "runtime_internal.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/physics/physics_world.hpp"
#include "yunreal/render/terrain_clipmap.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <spdlog/sinks/callback_sink.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

struct TempDirGuard {
    std::filesystem::path dir;
    TempDirGuard() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() / ("yr_runtime_terrain_test_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

void write_text_file(const std::filesystem::path& path, std::string_view text) {
    std::ofstream out(path, std::ios::out | std::ios::trunc | std::ios::binary);
    REQUIRE(out.is_open());
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

/// Normalized (0..1) hills; the scene maps them to meters with height_scale.
yr::f32 hills(yr::f32 x, yr::f32 z) {
    return 0.5f + 0.25f * std::sin(x * 0.031f) * std::cos(z * 0.027f) + 0.1f * std::sin(x * 0.13f + z * 0.07f);
}

/// Writes a 16-bit LE heightmap and returns the quantized normalized samples.
std::vector<yr::f32> write_r16(const std::filesystem::path& path, yr::u32 n) {
    std::vector<yr::f32> values(static_cast<std::size_t>(n) * n);
    std::vector<unsigned char> bytes(values.size() * 2u);
    for (yr::u32 z = 0; z < n; ++z) {
        for (yr::u32 x = 0; x < n; ++x) {
            const auto q = static_cast<yr::u16>(std::lround(hills(static_cast<yr::f32>(x), static_cast<yr::f32>(z)) * 65535.0f));
            const std::size_t i = static_cast<std::size_t>(z) * n + x;
            values[i] = static_cast<yr::f32>(q) / 65535.0f;
            bytes[i * 2u] = static_cast<unsigned char>(q & 0xFFu);
            bytes[i * 2u + 1u] = static_cast<unsigned char>(q >> 8u);
        }
    }
    write_text_file(path, std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    return values;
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

/// Four layers (red, green, blue, gray checker) at `res` px, one splat map mixing all four.
void write_layers(const std::filesystem::path& dir, yr::u32 res) {
    const std::array<std::array<yr::u8, 4>, 4> colors{{{200, 40, 40, 255}, {40, 200, 40, 255}, {40, 40, 200, 255},
                                                       {128, 128, 128, 255}}};
    for (yr::u32 l = 0; l < 4; ++l) {
        write_png(dir / ("layer" + std::to_string(l) + ".png"), res, [&](yr::u32 x, yr::u32 y) {
            auto c = colors[l];
            c[3] = static_cast<yr::u8>(((x * 7u + y * 3u + l * 50u) % 256u)); // height variation
            return c;
        });
    }
    write_png(dir / "splat.png", 128, [](yr::u32 x, yr::u32 y) {
        const auto w = [](yr::f32 v) { return static_cast<yr::u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f); };
        const yr::f32 fx = static_cast<yr::f32>(x) / 127.0f;
        const yr::f32 fy = static_cast<yr::f32>(y) / 127.0f;
        return std::array<yr::u8, 4>{w(1.0f - fx), w(fx), w(fy), w(1.0f - fy)};
    });
}

std::string terrain_scene(yr::u32 n, yr::f32 spacing, std::string_view camera, bool layers) {
    const std::string layer_json = layers ? R"(,
        "splatmaps": ["splat.png"],
        "layers": [ { "albedo": "layer0.png", "tiling_m": 0.5 }, { "albedo": "layer1.png", "tiling_m": 0.5 },
                    { "albedo": "layer2.png", "tiling_m": 0.5 }, { "albedo": "layer3.png", "tiling_m": 0.5 } ],
        "cliff_layer": 3)"
                                          : "";
    return std::string(R"({
  "version": "1.0",
  "entities": [
    { "id": "Cam", "components": { )") + std::string(camera) + R"(
        "Camera": { "fov_deg": 60.0, "far_plane": 4000.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-40, 30, 0] },
        "DirectionalLight": { "intensity_lux": 80000.0, "cast_shadows": true } } },
    { "id": "Ground", "components": { "Transform": { "position": [-100, -20, -100] },
      "Terrain": { "heightmap": "height.r16", "heightmap_width": )" + std::to_string(n) +
           R"(, "heightmap_height": )" + std::to_string(n) + R"(, "sample_spacing_m": )" + std::to_string(spacing) +
           R"(, "height_scale": 40.0, "height_offset": 0.0, "layer": 2)" + layer_json + R"( } } },
    { "id": "Probe", "components": { "Transform": { "position": [10, 80, 10] },
        "ScriptComponent": { "module_path": "probe.ts", "enabled": true } } }
  ]
})";
}

struct LogCapture {
    std::vector<std::string> lines;
    std::shared_ptr<spdlog::logger> logger = yr::get_logger();
    std::shared_ptr<spdlog::sinks::callback_sink_st> sink = std::make_shared<spdlog::sinks::callback_sink_st>(
        [this](const spdlog::details::log_msg& msg) { lines.emplace_back(msg.payload.data(), msg.payload.size()); });
    LogCapture() { logger->sinks().push_back(sink); }
    ~LogCapture() { std::erase(logger->sinks(), sink); }
    LogCapture(const LogCapture&) = delete;
    LogCapture& operator=(const LogCapture&) = delete;
    [[nodiscard]] long count(std::string_view needle) const {
        return static_cast<long>(std::ranges::count_if(lines, [&](const std::string& l) { return l.find(needle) != std::string::npos; }));
    }
};

bool has_pass(const std::vector<yr::ai_bridge::PassTimingReport>& passes, std::string_view prefix) {
    return std::any_of(passes.begin(), passes.end(), [&](const auto& p) { return p.pass_name.starts_with(prefix); });
}

} // namespace

TEST_CASE("Runtime: Terrain gets a heightfield collider that physics and ctx.raycast agree on",
          "[runtime][terrain][physics][script]") {
    TempDirGuard tmp;
    constexpr yr::u32 kN = 257;
    const auto normalized = write_r16(tmp.dir / "height.r16", kN);
    // Probe casts straight down once and parks itself on the hit point (scale.x = 2 marks the terrain id).
    write_text_file(tmp.dir / "probe.ts", R"(
let done = false;
export function onUpdate(ctx: any, dt: number): void {
    if (done) return;
    const t = ctx.getTransform();
    const down = ctx.raycast(t.position, [0, -1, 0], 200);
    if (!down.hit) return;
    done = true;
    t.position = down.point;
    t.scale = [down.entity === "Ground" ? 2 : 1, 1, 1];
    ctx.setTransform(t);
}
)");    const auto scene = tmp.dir / "terrain.yun.scene.json";
    write_text_file(scene, terrain_scene(kN, 1.0f, R"("Transform": { "position": [0, 40, 0] },)", false));

    yr::runtime::EngineRuntime rt;
    REQUIRE(rt.initialize({.headless = true,
                           .enable_rhi = false,
                           .enable_physics = true,
                           .enable_audio = false,
                           .enable_animation = false,
                           .enable_scripts = true,
                           .enable_particles = false,
                           .enable_hot_reload = false})
                .has_value());
    REQUIRE(rt.load_scene_file(scene).has_value());
    REQUIRE(rt.step_simulation(2, 1.0f / 60.0f, 42).has_value());

    const flecs::entity ground = rt.world().raw().lookup("Ground");
    REQUIRE(ground.is_valid());
    const auto& probe = rt.world().raw().lookup("Probe").get<yr::ecs::Transform>();
    CHECK(probe.scale[0] == 2.0f); // ctx.raycast resolved the terrain entity
    const yr::f32 probe_expected = -20.0f + 40.0f * yr::render::terrain::sample_heightfield(normalized, kN, kN, 1.0f, 110.0f, 110.0f);
    CHECK(probe.position[1] == Catch::Approx(probe_expected).margin(0.05f));

    yr::physics::PhysicsWorld* pw = rt.physics_world();
    REQUIRE(pw != nullptr);
    yr::f32 worst = 0.0f;
    for (const yr::f32 x : {3.25f, 57.5f, 120.75f, 199.1f, 250.0f}) {
        for (const yr::f32 z : {7.75f, 64.0f, 133.3f, 255.5f}) {
            const auto hit = pw->raycast(yr::Vec3(x - 100.0f, 100.0f, z - 100.0f), yr::Vec3(0.0f, -1.0f, 0.0f), 300.0f);
            REQUIRE(hit.has_value());
            CHECK(hit->user_data == ground.id());
            const yr::f32 expected =
                -20.0f + 40.0f * yr::render::terrain::sample_heightfield(normalized, kN, kN, 1.0f, x, z);
            worst = std::max(worst, std::abs(hit->point.y - expected));
        }
    }
    INFO("worst collider height error " << worst << " m");
    CHECK(worst < 0.05f);
    // Query layer bit 2 only: a layer-1 query misses the terrain.
    CHECK_FALSE(pw->raycast(yr::Vec3(0.0f, 100.0f, 0.0f), yr::Vec3(0.0f, -1.0f, 0.0f), 300.0f,
                            yr::physics::QueryFilter{.layer_mask = 1u})
                    .has_value());
}

TEST_CASE("Runtime: Terrain renders through the clipmap G-Buffer and CSM passes", "[runtime][terrain][gpu]") {
    TempDirGuard tmp;
    constexpr yr::u32 kN = 257;
    (void)write_r16(tmp.dir / "height.r16", kN);
    write_layers(tmp.dir, 64);
    write_text_file(tmp.dir / "probe.ts", "export function onUpdate(ctx: any, dt: number): void {}\n");
    const auto scene = tmp.dir / "terrain.yun.scene.json";
    write_text_file(scene, terrain_scene(kN, 1.0f,
                                         R"("Transform": { "position": [0, 40, 60], "rotation_euler_deg": [-30, 0, 0] },)",
                                         true));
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
                        .width = 160,
                        .height = 96});
        !init) {
        SKIP("Headless Vulkan runtime unavailable: " << yr::describe(init.error()));
    }
    REQUIRE(rt.load_scene_file(scene).has_value());
    const auto report = rt.profile_frame(1);
    REQUIRE(report.has_value());
    CHECK(has_pass(report->passes, "terrain_gbuffer"));
    CHECK(has_pass(report->passes, "terrain_shadow_"));
    CHECK(report->validation_errors == 0u);

    rt.rhi_device()->wait_idle();
    auto albedo = rt.rhi_device()->readback_texture(rt.aov_texture("albedo"));
    REQUIRE(albedo.has_value());
    // Lower half of the view looks at the terrain: covered (alpha 1) and colored by the layers.
    std::size_t covered = 0, colored = 0, total = 0;
    for (std::size_t y = 48; y < 96; ++y) {
        for (std::size_t x = 0; x < 160; ++x) {
            const std::size_t i = (y * 160u + x) * 4u;
            ++total;
            covered += (*albedo)[i + 3] > 0u ? 1u : 0u;
            const int r = (*albedo)[i], g = (*albedo)[i + 1], b = (*albedo)[i + 2];
            colored += std::max({r, g, b}) - std::min({r, g, b}) > 20 ? 1u : 0u;
        }
    }
    INFO("covered " << covered << " colored " << colored << " of " << total);
    CHECK(covered == total);
    CHECK(colored * 2u > total);

    // Hiding the terrain removes its passes.
    rt.world().raw().lookup("Ground").get_mut<yr::ecs::Terrain>().visible = false;
    const auto hidden = rt.profile_frame(1);
    REQUIRE(hidden.has_value());
    CHECK_FALSE(has_pass(hidden->passes, "terrain_gbuffer"));
}

TEST_CASE("Runtime: a failed Terrain asset build releases its textures and recovers", "[runtime][terrain][gpu]") {
    TempDirGuard tmp;
    constexpr yr::u32 kN = 129;
    (void)write_r16(tmp.dir / "height.r16", kN);
    write_layers(tmp.dir, 64);
    std::filesystem::remove(tmp.dir / "layer1.png");
    const auto scene = tmp.dir / "terrain.yun.scene.json";
    write_text_file(scene, terrain_scene(kN, 1.0f,
                                         R"("Transform": { "position": [0, 40, 60], "rotation_euler_deg": [-30, 0, 0] },)",
                                         true));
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
                                   .width = 96,
                                   .height = 64});
        !init) {
        SKIP("Headless Vulkan runtime unavailable: " << yr::describe(init.error()));
    }
    REQUIRE(rt.load_scene_file(scene).has_value());
    // layer1.png is missing: the build fails after the height texture was created; the frame
    // renders without terrain and nothing dangles.
    for (int i = 0; i < 3; ++i) {
        const auto report = rt.profile_frame(1);
        REQUIRE(report.has_value());
        CHECK_FALSE(has_pass(report->passes, "terrain_gbuffer"));
        CHECK(report->validation_errors == 0u);
    }
    // Pointing the layer at an existing texture changes the asset signature and rebuilds.
    auto& terrain = rt.world().raw().lookup("Ground").get_mut<yr::ecs::Terrain>();
    terrain.layers[1].albedo = "layer2.png";
    const auto fixed = rt.profile_frame(1);
    REQUIRE(fixed.has_value());
    CHECK(has_pass(fixed->passes, "terrain_gbuffer"));
    CHECK(fixed->validation_errors == 0u);
}

TEST_CASE("Runtime: Terrain layers of different resolutions are resampled to the largest",
          "[runtime][terrain][gpu]") {
    TempDirGuard tmp;
    constexpr yr::u32 kN = 129;
    (void)write_r16(tmp.dir / "height.r16", kN);
    write_layers(tmp.dir, 64);
    write_png(tmp.dir / "layer1.png", 32, [](yr::u32, yr::u32) { return std::array<yr::u8, 4>{0, 255, 0, 255}; });
    write_png(tmp.dir / "layer2.png", 128, [](yr::u32, yr::u32) { return std::array<yr::u8, 4>{0, 0, 255, 255}; });
    const auto scene = tmp.dir / "terrain.yun.scene.json";
    write_text_file(scene, terrain_scene(kN, 1.0f,
                                         R"("Transform": { "position": [0, 40, 60], "rotation_euler_deg": [-30, 0, 0] },)",
                                         true));
    LogCapture log;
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
                                   .width = 96,
                                   .height = 64});
        !init) {
        SKIP("Headless Vulkan runtime unavailable: " << yr::describe(init.error()));
    }
    REQUIRE(rt.load_scene_file(scene).has_value());
    const auto report = rt.profile_frame(1);
    REQUIRE(report.has_value());
    CHECK(has_pass(report->passes, "terrain_gbuffer"));
    CHECK(report->validation_errors == 0u);
    CHECK(log.count("Terrain not rendered") == 0);
}

TEST_CASE("Runtime: compress_layers block-compresses the layer arrays and reports the VRAM",
          "[runtime][terrain][gpu]") {
    TempDirGuard tmp;
    constexpr yr::u32 kN = 129;
    (void)write_r16(tmp.dir / "height.r16", kN);
    write_layers(tmp.dir, 64);
    const auto scene = tmp.dir / "terrain.yun.scene.json";
    write_text_file(scene, terrain_scene(kN, 1.0f,
                                         R"("Transform": { "position": [0, 40, 60], "rotation_euler_deg": [-30, 0, 0] },)",
                                         true));
    LogCapture log;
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
                                   .width = 96,
                                   .height = 64});
        !init) {
        SKIP("Headless Vulkan runtime unavailable: " << yr::describe(init.error()));
    }
    REQUIRE(rt.load_scene_file(scene).has_value());
    const auto frame = [&] {
        const auto report = rt.profile_frame(1);
        REQUIRE(report.has_value());
        CHECK(has_pass(report->passes, "terrain_gbuffer"));
        CHECK(report->validation_errors == 0u);
        rt.rhi_device()->wait_idle();
        auto albedo = rt.rhi_device()->readback_texture(rt.aov_texture("albedo"));
        REQUIRE(albedo.has_value());
        return std::pair{rt.last_frame_stats().terrain_texture_bytes, std::move(*albedo)};
    };
    const auto [raw_bytes, raw] = frame();
    auto& terrain = rt.world().raw().lookup("Ground").get_mut<yr::ecs::Terrain>();
    terrain.compress_layers = true;
    const auto [bc_bytes, bc] = frame();
    // Fixed part: 129^2 R32F heights + 128^2 splat RGBA8 with mips. Layers: 4 slices of 64^2 with mips,
    // 12 bytes per texel RGBA8 vs 2 bytes BC3 + BC1 + BC1 (the 1x1 / 2x2 mips round up to a block).
    constexpr yr::u64 kFixed = 129u * 129u * 4u + 21845u * 4u;
    constexpr yr::u64 kLayerTexels = 4u * (4096u + 1024u + 256u + 64u + 16u + 4u + 1u);
    CHECK(raw_bytes == kFixed + kLayerTexels * 12u);
    CHECK(bc_bytes == kFixed + 4u * 2u * (256u + 64u + 16u + 4u + 1u + 1u + 1u) * 16u);
    CHECK(log.count("layer arrays") == 2);
    CHECK(log.count("BC3/BC1") == 1);
    // Same picture up to the BC quantization.
    REQUIRE(raw.size() == bc.size());
    double diff = 0.0;
    for (std::size_t i = 0; i < raw.size(); ++i) diff += std::abs(int(raw[i]) - int(bc[i]));
    INFO("mean abs diff " << diff / static_cast<double>(raw.size()));
    CHECK(diff / static_cast<double>(raw.size()) < 6.0);
    CHECK(raw != bc);
}

TEST_CASE("Runtime: compress_layers falls back to RGBA8 with one warning without BC support", "[runtime][terrain]") {
    LogCapture log;
    bool warned = false;
    CHECK(yr::runtime::detail::terrain_use_bc(true, true, warned));
    CHECK_FALSE(yr::runtime::detail::terrain_use_bc(false, false, warned));
    CHECK_FALSE(warned);
    CHECK_FALSE(yr::runtime::detail::terrain_use_bc(true, false, warned));
    CHECK_FALSE(yr::runtime::detail::terrain_use_bc(true, false, warned));
    CHECK(warned);
    CHECK(log.count("compress_layers ignored") == 1);
}

TEST_CASE("Runtime: Terrain G-Buffer pass fits the 1080p budget on a discrete GPU",
          "[runtime][terrain][gpu][perf]") {
    TempDirGuard tmp;
    constexpr yr::u32 kN = 2049; // 2 km at 1 m
    (void)write_r16(tmp.dir / "height.r16", kN);
    write_layers(tmp.dir, 512); // 512 px over 0.5 m = 1024 px/m near-field detail
    // 2048 px detail normal over the 2 km terrain (hashed tilts up to ~27 degrees).
    write_png(tmp.dir / "macro_normal.png", 2048, [](yr::u32 x, yr::u32 y) {
        const yr::u32 h = (x * 0x8da6b343u) ^ (y * 0xd8163841u);
        return std::array<yr::u8, 4>{static_cast<yr::u8>(64u + (h >> 8u) % 128u), static_cast<yr::u8>(64u + (h >> 16u) % 128u),
                                     230, 255};
    });
    STATIC_REQUIRE(yr::render::terrain::detail_texels_per_meter(512, 0.5f) >= 1024.0f);
    write_text_file(tmp.dir / "probe.ts", "export function onUpdate(ctx: any, dt: number): void {}\n");
    const auto scene = tmp.dir / "terrain.yun.scene.json";
    write_text_file(scene, terrain_scene(kN, 1.0f, R"("Transform": { "position": [900, 40, 900] },)", true));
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
    if (caps.dedicated_vram_bytes < (2ull << 30u)) {
        SKIP("Terrain 1080p budget applies to discrete GPUs (" << caps.adapter_name << ")");
    }
    REQUIRE(rt.load_scene_file(scene).has_value());
    const flecs::entity cam = rt.world().raw().lookup("Cam");
    REQUIRE(cam.is_valid());
    struct View {
        const char* name;
        std::array<yr::f32, 3> position;
        std::array<yr::f32, 3> rotation;
    };
    const std::array<View, 3> views{{{"horizon", {900.0f, 30.0f, 900.0f}, {-5.0f, 30.0f, 0.0f}},
                                     {"oblique", {500.0f, 80.0f, 500.0f}, {-25.0f, 135.0f, 0.0f}},
                                     {"top_down", {1000.0f, 400.0f, 1000.0f}, {-89.0f, 0.0f, 0.0f}}}};
    // The default and anti-tiling (second fetch in the transition bands) states meet the budget. The
    // stress pair puts cliffs on nearly every slope (threshold 0.99), without / with the macro normal and
    // 16 m steep detail (three more normal fetches on almost every pixel): the pair only bounds the
    // feature's added cost, since the triplanar cliff everywhere alone nears the budget.
    struct State {
        const char* name;
        bool anti_tiling;
        yr::f32 cliff_threshold;
        bool macro;
    };
    const std::array<State, 4> states{{{"", false, 0.82f, false},
                                       {" anti_tiling", true, 0.82f, false},
                                       {" cliffs", false, 0.99f, false},
                                       {" cliffs macro_normal steep", false, 0.99f, true}}};
    std::array<double, 3> cliffs_ms{};
    for (const State& st : states) for (std::size_t vi = 0; vi < views.size(); ++vi) { // states outer: two rebuilds
        const View& v = views[vi];
        auto& terrain = rt.world().raw().lookup("Ground").get_mut<yr::ecs::Terrain>();
        terrain.anti_tiling = st.anti_tiling;
        terrain.cliff_slope_threshold = st.cliff_threshold;
        terrain.macro_normal = st.macro ? "macro_normal.png" : "";
        terrain.steep_detail_tiling_m = st.macro ? 16.0f : 0.0f;
        auto& tr = cam.get_mut<yr::ecs::Transform>();
        tr.position = v.position;
        tr.rotation_euler_deg = v.rotation;
        // Best of three profiles: a shared GPU (other processes) only ever adds time.
        double gbuffer_ms = -1.0, shadow_ms = 0.0;
        for (int attempt = 0; attempt < 3; ++attempt) {
            const auto report = rt.profile_frame(3);
            REQUIRE(report.has_value());
            double g = -1.0, sh = 0.0;
            for (const auto& p : report->passes) {
                if (p.pass_name == "terrain_gbuffer") g = p.gpu_time_ms;
                if (p.pass_name.starts_with("terrain_shadow_")) sh += p.gpu_time_ms;
            }
            if (g >= 0.0 && (gbuffer_ms < 0.0 || g < gbuffer_ms)) {
                gbuffer_ms = g;
                shadow_ms = sh;
            }
        }
        UNSCOPED_INFO(v.name << st.name << ": terrain_gbuffer " << gbuffer_ms << " ms, terrain shadows " << shadow_ms << " ms ("
                             << caps.adapter_name << ")");
        WARN(v.name << st.name << ": terrain_gbuffer " << gbuffer_ms << " ms, terrain shadows " << shadow_ms << " ms");
        REQUIRE(gbuffer_ms >= 0.0);
        if (st.cliff_threshold < 0.9f) {
            CHECK(gbuffer_ms < 2.0);
        } else if (!st.macro) {
            cliffs_ms[vi] = gbuffer_ms;
        } else {
            CHECK(gbuffer_ms - cliffs_ms[vi] < 0.6); // macro normal + steep detail, worst case
        }
    }
}

TEST_CASE("Runtime: a second Terrain is ignored with one warning naming it", "[runtime][terrain][gpu]") {
    TempDirGuard tmp;
    constexpr yr::u32 kN = 65;
    (void)write_r16(tmp.dir / "height.r16", kN);
    std::string scene_json = terrain_scene(kN, 1.0f, R"("Transform": { "position": [0, 40, 0] },)", false);
    const std::string probe = R"(,
    { "id": "Probe")";
    REQUIRE(scene_json.find(probe) != std::string::npos);
    scene_json.replace(scene_json.find(probe), probe.size(), R"(,
    { "id": "Ground2", "components": { "Transform": { "position": [300, 0, 0] },
      "Terrain": { "heightmap": "height.r16", "heightmap_width": 65, "heightmap_height": 65 } } },
    { "id": "Probe")");
    const auto scene = tmp.dir / "terrain.yun.scene.json";
    write_text_file(scene, scene_json);
    write_text_file(tmp.dir / "probe.ts", "export function onUpdate(ctx: any, dt: number): void {}\n");

    LogCapture log;
    yr::runtime::EngineRuntime rt;
    if (auto init = rt.initialize({.headless = true,
                                   .enable_rhi = true,
                                   .enable_physics = false,
                                   .enable_audio = false,
                                   .enable_animation = false,
                                   .enable_scripts = false,
                                   .enable_particles = false,
                                   .enable_hot_reload = false,
                                   .width = 64,
                                   .height = 64});
        !init) {
        SKIP("Headless Vulkan runtime unavailable: " << yr::describe(init.error()));
    }
    REQUIRE(rt.load_scene_file(scene).has_value());
    for (int i = 0; i < 3; ++i) REQUIRE(rt.profile_frame(1).has_value());
    const auto count = std::ranges::count_if(log.lines, [](const std::string& l) {
        return l.find("Ground2") != std::string::npos && l.find("ignored") != std::string::npos;
    });
    CHECK(count == 1); // once, not per frame
    CHECK(std::ranges::none_of(log.lines, [](const std::string& l) {
        return l.find("'Ground'") != std::string::npos; // the rendered one is not reported
    }));

    const auto warnings = [&] {
        return std::ranges::count_if(log.lines, [](const std::string& l) {
            return l.find("Ground2") != std::string::npos && l.find("ignored") != std::string::npos;
        });
    };
    // Reloading the scene recreates Ground2: it warns again (once), the list does not carry over.
    REQUIRE(rt.load_scene_file(scene).has_value());
    for (int i = 0; i < 3; ++i) REQUIRE(rt.profile_frame(1).has_value());
    CHECK(warnings() == 2);
    // Dropping its Terrain forgets it; adding one back is a new ignored Terrain.
    flecs::entity g2 = rt.world().raw().lookup("Ground2");
    REQUIRE(g2.is_valid());
    const yr::ecs::Terrain kept = g2.get<yr::ecs::Terrain>();
    g2.remove<yr::ecs::Terrain>();
    REQUIRE(rt.profile_frame(1).has_value());
    g2.set<yr::ecs::Terrain>(kept);
    for (int i = 0; i < 2; ++i) REQUIRE(rt.profile_frame(1).has_value());
    CHECK(warnings() == 3);
}

TEST_CASE("Runtime: a bad macro_normal is skipped with a warning and same-path edits are re-read",
          "[runtime][terrain][gpu][macro_normal]") {
    TempDirGuard tmp;
    constexpr yr::u32 kN = 65;
    (void)write_r16(tmp.dir / "height.r16", kN);
    write_text_file(tmp.dir / "probe.ts", "export function onUpdate(ctx: any, dt: number): void {}\n");
    const auto scene = tmp.dir / "terrain.yun.scene.json";
    write_layers(tmp.dir, 64);
    write_text_file(scene, terrain_scene(kN, 1.0f, R"("Transform": { "position": [0, 40, 0] },)", true));
    LogCapture log;
    yr::runtime::EngineRuntime rt;
    if (auto init = rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true,
                                   .enable_physics = false, .enable_audio = false, .enable_animation = false,
                                   .enable_scripts = false, .enable_particles = false, .enable_hot_reload = false,
                                   .width = 64, .height = 64});
        !init) {
        SKIP("Headless Vulkan runtime unavailable: " << yr::describe(init.error()));
    }
    REQUIRE(rt.load_scene_file(scene).has_value());
    const auto frames = [&](int n) {
        for (int i = 0; i < n; ++i) {
            const auto r = rt.profile_frame(1);
            REQUIRE(r.has_value());
            CHECK(has_pass(r->passes, "terrain_gbuffer")); // the terrain renders throughout
            CHECK(r->validation_errors == 0u);
        }
    };
    rt.world().raw().lookup("Ground").get_mut<yr::ecs::Terrain>().macro_normal = "macro_n.png";
    frames(3);
    CHECK(log.count("Terrain macro_normal skipped") == 1); // missing file: once, not per frame
    CHECK(log.count("Terrain not rendered") == 0);
    // Same path, now a valid image: picked up within a second (content stamp), no new warning.
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    write_png(tmp.dir / "macro_n.png", 16, [](yr::u32, yr::u32) { return std::array<yr::u8, 4>{128, 128, 255, 255}; });
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    frames(2);
    CHECK(log.count("Terrain macro_normal skipped") == 1);
    // Same path, now not an image: rebuilt again, warned again, still rendered.
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    write_text_file(tmp.dir / "macro_n.png", "not a png");
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    frames(2);
    CHECK(log.count("Terrain macro_normal skipped") == 2);
}

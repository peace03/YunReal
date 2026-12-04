// ECR-G02 SVT runtime acceptance: the .yun.vt page pack format, 600 frames of fast camera motion
// streaming pages from disk (per-frame CPU time < 2 ms, <= 8 uploads per frame, LRU eviction, no
// black pixel in any frame) and a scene Terrain.virtual_texture_pack rendered by EngineRuntime.
#include <catch2/catch_test_macros.hpp>

#include "../pbr/terrain_test_helpers.hpp"
#include "cmd_vt.hpp"
#include "runtime_terrain_vt.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <string>
#include <string_view>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <intrin.h>
#endif

using namespace yr;
namespace tvt = yr::render::terrain_vt;

namespace {

struct TempDirGuard {
    std::filesystem::path dir;
    TempDirGuard() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() / ("yr_runtime_terrain_vt_" + std::to_string(stamp));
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

/// CPU time of the calling thread in ms. Wall time under a parallel ctest run also counts the
/// time other processes hold this core, which is not streaming cost.
class ThreadCpuClock {
public:
    ThreadCpuClock() {
#ifdef _WIN32
        // QueryThreadCycleTime counts TSC ticks: calibrate ticks per ms against steady_clock.
        const auto t0 = std::chrono::steady_clock::now();
        const u64 c0 = __rdtsc();
        while (std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(20)) {
        }
        const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
        ticks_per_ms_ = static_cast<f64>(__rdtsc() - c0) / ms;
#endif
    }
    [[nodiscard]] f64 now_ms() const {
#ifdef _WIN32
        ULONG64 cycles = 0;
        QueryThreadCycleTime(GetCurrentThread(), &cycles);
        return static_cast<f64>(cycles) / ticks_per_ms_;
#else
        return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
#endif
    }

private:
    f64 ticks_per_ms_ = 1.0;
};

/// Bright everywhere (every channel >= 100), mip-coded in blue.
std::array<u8, 4> vt_texel(u32 mip, u32 x, u32 y) {
    return {static_cast<u8>(100u + (x * 7u) % 120u), static_cast<u8>(100u + (y * 5u) % 120u),
            static_cast<u8>(std::min(100u + 40u * mip, 250u)), 255u};
}

} // namespace

TEST_CASE("Runtime SVT: .yun.vt page packs round-trip from memory and disk", "[runtime][terrain][vt]") {
    auto bytes = runtime::vt::build_vt_pack(256, vt_texel); // 2x2 + 1 pages
    REQUIRE(bytes.has_value());
    auto mem = runtime::vt::VtPageSource::from_memory(*bytes);
    REQUIRE(mem.has_value());
    const auto& h = (*mem)->header();
    CHECK(h.virtual_size == 256u);
    CHECK(h.mip_count == 2u);
    CHECK(h.page_count == 5u);
    CHECK(bytes->size() == sizeof(runtime::vt::VtPackHeader) + 5u * 8u + 5u * runtime::vt::kPageBytes);

    // Page (1, 0) of mip 0: payload texel k is virtual x = 128 + k; the 4 px border repeats the
    // neighbor page on the left and clamps at the right edge of the virtual texture.
    auto page = (*mem)->read_page(0, 1, 0);
    REQUIRE(page.has_value());
    const auto texel_at = [&](u32 i, u32 j) {
        const usize o = (static_cast<usize>(j) * tvt::kPagePayload + i) * 4u;
        return std::array<u8, 4>{(*page)[o], (*page)[o + 1], (*page)[o + 2], (*page)[o + 3]};
    };
    CHECK(texel_at(4, 4) == vt_texel(0, 128, 0));
    CHECK(texel_at(0, 10) == vt_texel(0, 124, 6));
    CHECK(texel_at(135, 135) == vt_texel(0, 255, 131));
    auto root = (*mem)->read_page(1, 0, 0);
    REQUIRE(root.has_value());
    CHECK(std::array<u8, 4>{(*root)[0], (*root)[1], (*root)[2], (*root)[3]} == vt_texel(1, 0, 0));
    CHECK_FALSE((*mem)->read_page(2, 0, 0).has_value());
    CHECK_FALSE((*mem)->read_page(0, 2, 0).has_value());

    TempDirGuard tmp;
    REQUIRE(runtime::vt::write_vt_pack_file(tmp.dir / "t.yun.vt", 256, vt_texel).has_value());
    auto disk = runtime::vt::VtPageSource::open_file(tmp.dir / "t.yun.vt");
    REQUIRE(disk.has_value());
    for (u32 m = 0; m < 2u; ++m) {
        for (u32 y = 0; y < (2u >> m); ++y) {
            for (u32 x = 0; x < (2u >> m); ++x) {
                CHECK(*(*disk)->read_page(m, x, y) == *(*mem)->read_page(m, x, y));
            }
        }
    }
    CHECK_FALSE(runtime::vt::build_vt_pack(100, vt_texel).has_value());
    CHECK_FALSE(runtime::vt::build_vt_pack(65536, vt_texel).has_value());
    auto bad = *bytes;
    bad[0] = 'X';
    CHECK_FALSE(runtime::vt::VtPageSource::from_memory(bad).has_value());
    // Page offsets must point at page data: not into the header or offset table, not past the end.
    const auto with_first_offset = [&](u64 value) {
        auto b = *bytes;
        std::memcpy(b.data() + sizeof(runtime::vt::VtPackHeader), &value, sizeof(value));
        return b;
    };
    const u64 data_start = sizeof(runtime::vt::VtPackHeader) + 5u * sizeof(u64);
    CHECK_FALSE(runtime::vt::VtPageSource::from_memory(with_first_offset(0)).has_value());
    CHECK_FALSE(runtime::vt::VtPageSource::from_memory(with_first_offset(data_start - 1u)).has_value());
    CHECK_FALSE(
        runtime::vt::VtPageSource::from_memory(with_first_offset(bytes->size() - runtime::vt::kPageBytes + 1u)).has_value());
    CHECK(runtime::vt::VtPageSource::from_memory(with_first_offset(data_start)).has_value());
    bytes->resize(bytes->size() - 1u);
    CHECK_FALSE(runtime::vt::VtPageSource::from_memory(*bytes).has_value());
    CHECK_FALSE(runtime::vt::VtPageSource::open_file(tmp.dir / "missing.yun.vt").has_value());
}

TEST_CASE("Runtime SVT: a page uploaded this frame is not the LRU victim of the same update",
          "[runtime][terrain][vt][gpu]") {
    auto device = terrain_test::make_device();
    if (!device) {
        WARN("Skipping SVT LRU test: no Vulkan device");
        return;
    }
    auto bytes = runtime::vt::build_vt_pack(512, vt_texel); // 4x4 pages at mip 0
    REQUIRE(bytes.has_value());
    auto source = runtime::vt::VtPageSource::from_memory(std::move(*bytes));
    REQUIRE(source.has_value());
    runtime::vt::VtStreamer vt;
    // Root + 2 streamed slots.
    REQUIRE(vt.init(*device, *source, {.max_uploads_per_frame = 8, .max_physical_pages = 3, .srgb = false}).has_value());
    REQUIRE(vt.capacity() == 3u);
    const auto page = [](u32 x) { return tvt::pack_page_id(0, x, 0); };
    // Loads run on the worker; give them time so the next update() uploads them together.
    const auto let_loads_finish = [] { std::this_thread::sleep_for(std::chrono::milliseconds(200)); };

    const std::array<u32, 2> ab{page(0), page(1)};
    vt.update(*device, ab);
    let_loads_finish();
    vt.update(*device, {});
    REQUIRE(vt.stats().uploads == 2u);
    REQUIRE(vt.resolved_mip(0, 0, 0) == 0u);
    REQUIRE(vt.resolved_mip(0, 1, 0) == 0u);

    const std::array<u32, 2> cd{page(2), page(3)};
    vt.update(*device, cd);
    let_loads_finish();
    // A is used this frame, B is stale: the first of C/D to upload replaces B. The other one then
    // finds only pages used this frame (A, and the page uploaded a moment ago) and waits; it must
    // not evict the page this update just uploaded.
    const std::array<u32, 1> a{page(0)};
    vt.update(*device, a);
    CHECK(vt.stats().uploads == 1u);
    CHECK(vt.stats().evictions == 1u);
    CHECK(vt.resolved_mip(0, 0, 0) == 0u); // A
    CHECK(vt.resolved_mip(0, 1, 0) != 0u); // B evicted
    const bool c = vt.resolved_mip(0, 2, 0) == 0u;
    const bool d = vt.resolved_mip(0, 3, 0) == 0u;
    CHECK(c != d); // exactly one of C/D resident
    CHECK(device->validation_error_count() == 0u);
    device->wait_idle();
    vt.destroy(*device);
}

TEST_CASE("Runtime SVT: 600 frames of fast camera motion stream pages within budget, never black",
          "[runtime][terrain][vt][gpu]") {
    terrain_test::TerrainRig rig;
    if (!rig.init(false, 256, 1.0f, Vec3(0.0f), [](f32, f32) { return 0.0f; })) return;
    TempDirGuard tmp;
    const auto pack = tmp.dir / "terrain.yun.vt";
    REQUIRE(runtime::vt::write_vt_pack_file(pack, 2048, vt_texel).has_value()); // 16x16 pages, 5 mips
    auto source = runtime::vt::VtPageSource::open_file(pack);
    REQUIRE(source.has_value());
    runtime::vt::VtStreamer vt;
    REQUIRE(vt.init(*rig.device, *source, {.max_uploads_per_frame = 8, .max_physical_pages = 40, .srgb = false}).has_value());
    REQUIRE(vt.capacity() == 40u);

    // Top-down at 12 m (13 px/m over 8 texels/m: mip 0, 16 m pages), three laps of a 90 m circle:
    // ~2.8 m per frame, about 170 m/s at 60 fps. ~70 distinct mip-0 pages > 40 cache slots.
    constexpr u32 kFrames = 600;
    constexpr u32 kHold = 40;
    const ThreadCpuClock cpu_clock;
    f64 worst_ms = 0.0;      // thread CPU time (the budget)
    f64 worst_wall_ms = 0.0; // reported only
    u32 worst_uploads = 0;
    usize black = 0, uncovered = 0;
    Vec3 eye{};
    for (u32 f = 0; f < kFrames + kHold; ++f) {
        const f32 a = 2.0f * std::numbers::pi_v<f32> * 3.0f * static_cast<f32>(std::min(f, kFrames)) / kFrames;
        eye = Vec3(127.5f + 90.0f * std::cos(a), 12.0f, 127.5f + 90.0f * std::sin(a));
        const auto t0 = std::chrono::steady_clock::now();
        const f64 c0 = cpu_clock.now_ms();
        const auto ids = rig.pbr.take_terrain_vt_feedback(*rig.device);
        vt.update(*rig.device, ids);
        const f64 ms = cpu_clock.now_ms() - c0;
        worst_wall_ms = std::max(
            worst_wall_ms, std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count());
        auto d = terrain_test::terrain_data(rig.heights, 256, 256, 1.0f, Vec3(0.0f));
        vt.apply(d);
        rig.pbr.set_terrain(d);
        worst_ms = std::max(worst_ms, ms);
        worst_uploads = std::max(worst_uploads, vt.stats().uploads);

        rig.gbuffer(terrain_test::camera_at(eye, eye - Vec3(0.0f, 12.0f, 0.0f), rig.width, rig.height));
        auto albedo = rig.device->readback_texture(rig.bundle.targets.albedo);
        REQUIRE(albedo.has_value());
        for (usize i = 0; i < albedo->size(); i += 4u) {
            uncovered += (*albedo)[i + 3] == 0u ? 1u : 0u;
            black += std::max({(*albedo)[i], (*albedo)[i + 1], (*albedo)[i + 2]}) < 32u ? 1u : 0u;
        }
    }
    const auto& s = vt.stats();
    INFO("worst streaming CPU " << worst_ms << " ms, worst uploads " << worst_uploads << ", total uploads "
                                << s.total_uploads << ", evictions " << s.evictions << ", resident " << s.resident);
    WARN("SVT streaming: worst " << worst_ms << " ms CPU (" << worst_wall_ms << " ms wall) per frame, "
                                 << s.total_uploads << " uploads, " << s.evictions << " evictions");
    CHECK(worst_ms < 2.0);
    CHECK(worst_uploads <= 8u);
    CHECK(s.total_uploads > 40u); // more pages than cache slots went through the cache
    CHECK(s.evictions > 0u);      // ... so LRU replaced some
    CHECK(s.resident == 40u);
    CHECK(uncovered == 0u);
    CHECK(black == 0u);
    // After holding still, the page under the camera is resident at mip 0.
    const u32 px = static_cast<u32>(eye.x / 255.0f * 16.0f), py = static_cast<u32>(eye.z / 255.0f * 16.0f);
    CHECK(vt.resolved_mip(0, px, py) == 0u);
    CHECK(rig.device->validation_error_count() == 0u);
    rig.device->wait_idle();
    vt.destroy(*rig.device);
}

TEST_CASE("Runtime SVT: Terrain.virtual_texture_pack streams into the rendered terrain", "[runtime][terrain][vt][gpu]") {
    TempDirGuard tmp;
    constexpr u32 kN = 257;
    write_text_file(tmp.dir / "height.r16", std::string(static_cast<usize>(kN) * kN * 2u, '\0'));
    REQUIRE(runtime::vt::write_vt_pack_file(tmp.dir / "terrain.yun.vt", 2048, vt_texel).has_value());
    const auto scene = tmp.dir / "vt.yun.scene.json";
    write_text_file(scene, R"({
  "version": "1.0",
  "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [128, 30, 128], "rotation_euler_deg": [-89.9, 0, 0] },
        "Camera": { "fov_deg": 60.0, "far_plane": 1000.0, "primary": true } } },
    { "id": "Ground", "components": { "Transform": { "position": [0, 0, 0] },
      "Terrain": { "heightmap": "height.r16", "heightmap_width": 257, "heightmap_height": 257,
        "sample_spacing_m": 1.0, "height_scale": 10.0, "layers": [ { "tiling_m": 2.0 } ],
        "detail_fade_start_m": 0.0, "detail_fade_end_m": 1.0, "virtual_texture_pack": "terrain.yun.vt" } } }
  ]
})");
    runtime::EngineRuntime rt;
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
        SKIP("Headless Vulkan runtime unavailable: " << describe(init.error()));
    }
    REQUIRE(rt.load_scene_file(scene).has_value());
    // Frames in flight: feedback arrives a few frames late and pages load on the worker.
    for (int i = 0; i < 60; ++i) REQUIRE(rt.render_frame().has_value());
    const auto report = rt.profile_frame(1);
    REQUIRE(report.has_value());
    CHECK(std::any_of(report->passes.begin(), report->passes.end(),
                      [](const auto& p) { return p.pass_name == "terrain_vt_feedback"; }));
    CHECK(report->validation_errors == 0u);
    rt.rhi_device()->wait_idle();
    auto albedo = rt.rhi_device()->readback_texture(rt.aov_texture("albedo"));
    REQUIRE(albedo.has_value());
    usize black = 0;
    for (usize i = 0; i < albedo->size(); i += 4u) {
        black += ((*albedo)[i + 3] == 0u || std::max({(*albedo)[i], (*albedo)[i + 1], (*albedo)[i + 2]}) < 16u) ? 1u : 0u;
    }
    CHECK(black == 0u);
    // 30 m top-down: 2.8 virtual texels per pixel -> mip 1 (sRGB blue 140 -> linear ~67), not the
    // root's mip 4 (250 -> ~244) it starts from.
    const usize center = (48u * 160u + 80u) * 4u;
    INFO("center albedo " << int((*albedo)[center]) << "," << int((*albedo)[center + 1]) << ","
                          << int((*albedo)[center + 2]));
    CHECK(std::abs(int((*albedo)[center + 2]) - 67) <= 8);
}

TEST_CASE("yunreal_cli vt build turns an image into a .yun.vt pack", "[runtime][terrain][vt]") {
    TempDirGuard tmp;
    asset::ImageRgba8 img{.width = 300, .height = 200};
    for (u32 y = 0; y < img.height; ++y) {
        for (u32 x = 0; x < img.width; ++x) {
            img.pixels.insert(img.pixels.end(), {static_cast<u8>(x % 256u), static_cast<u8>(y % 256u), 7, 255});
        }
    }
    const auto png = tmp.dir / "macro.png";
    REQUIRE(asset::write_png_rgba8(png.string(), img).has_value());

    CHECK(cli::default_vt_size(300, 200) == 512u);
    CHECK(cli::default_vt_size(128, 1) == 128u);
    CHECK(cli::default_vt_size(4096, 4096) == 4096u);
    CHECK(cli::default_vt_size(32768, 32768) == 32768u);
    CHECK(cli::default_vt_size(32769, 16) == 0u); // past the limit: refused, never silently shrunk
    const std::string out = (tmp.dir / "macro.yun.vt").string();
    const std::string png_arg = png.string();
    std::array<std::string_view, 4> args{"build", png_arg, "--out", out};
    REQUIRE(cli::handle_vt(args) == 0);
    auto pack = runtime::vt::VtPageSource::open_file(tmp.dir / "macro.yun.vt");
    REQUIRE(pack.has_value());
    CHECK((*pack)->header().virtual_size == 512u);
    CHECK((*pack)->header().mip_count == 3u); // 4x4, 2x2, 1x1 pages
    CHECK((*pack)->header().page_count == 21u);
    CHECK(std::filesystem::file_size(tmp.dir / "macro.yun.vt") == 32u + 21u * 8u + 21u * runtime::vt::kPageBytes);
    auto page = (*pack)->read_page(0, 0, 0);
    REQUIRE(page.has_value());
    const auto at = [&](u32 i, u32 j) {
        const u8* p = page->data() + (static_cast<usize>(j) * tvt::kPagePayload + i) * 4u;
        return std::array<u8, 4>{p[0], p[1], p[2], p[3]};
    };
    CHECK(at(tvt::kPageBorder, tvt::kPageBorder) == std::array<u8, 4>{0, 0, 7, 255}); // virtual (0, 0)
    CHECK(at(0, 0) == at(tvt::kPageBorder, tvt::kPageBorder));                       // clamped border

    // Explicit size, and the errors.
    auto r = cli::build_vt_from_image(png, tmp.dir / "small.yun.vt", 256);
    REQUIRE(r.has_value());
    CHECK(r->source_width == 300u);
    CHECK(r->virtual_size == 256u);
    CHECK(r->page_count == 5u);
    CHECK_FALSE(cli::build_vt_from_image(png, tmp.dir / "bad.yun.vt", 300).has_value());
    CHECK_FALSE(cli::build_vt_from_image(tmp.dir / "missing.png", tmp.dir / "m.yun.vt", 0).has_value());
    std::array<std::string_view, 1> no_out{"build"};
    CHECK(cli::handle_vt(no_out) == 1);

    // The input is never the output, and a failed build leaves an existing pack untouched.
    CHECK_FALSE(cli::build_vt_from_image(png, png, 0).has_value());
    CHECK_FALSE(cli::build_vt_from_image(png, tmp.dir / "." / "macro.png", 0).has_value());
    CHECK(asset::load_image_rgba8(png.string()).has_value());
    const auto before = std::filesystem::file_size(tmp.dir / "small.yun.vt");
    CHECK_FALSE(cli::build_vt_from_image(tmp.dir / "missing.png", tmp.dir / "small.yun.vt", 0).has_value());
    CHECK(std::filesystem::file_size(tmp.dir / "small.yun.vt") == before);
    // A successful rebuild replaces it and leaves no temporary behind.
    REQUIRE(cli::build_vt_from_image(png, tmp.dir / "small.yun.vt", 512).has_value());
    CHECK(std::filesystem::file_size(tmp.dir / "small.yun.vt") > before);
    CHECK_FALSE(std::filesystem::exists(tmp.dir / "small.yun.vt.tmp"));
}

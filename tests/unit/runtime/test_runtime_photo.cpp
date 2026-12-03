// ECR-U06/U03 runtime acceptance: ctx.setTimeScale(0) freezes physics, particles and fixed hooks
// while a free camera keeps moving; 4K screenshots with/without an overlay restore the live size;
// a render-only CameraOffset never touches the physics state.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/asset/image_io.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/platform/user_store.hpp"
#include "yunreal/runtime/engine_runtime.hpp"
#include "yunreal/script/script_engine.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <array>
#include <chrono>
#include <cstdlib>
#include <limits>
#include <utility>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct TempDirGuard {
    std::filesystem::path dir;
    explicit TempDirGuard(std::string_view tag) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() /
              ("yr_runtime_photo_" + std::string(tag) + "_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

void write_text(const std::filesystem::path& path, std::string_view text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    out << text;
}

/// Camera runs `script`; a ball falls on a floor and an emitter spawns particles.
std::filesystem::path write_scene(const std::filesystem::path& dir, std::string_view script) {
    const auto scene = dir / "photo.yun.scene.json";
    write_text(scene, std::string(R"({
  "version": "1.0",
  "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 2, 8] },
        "Camera": { "fov_deg": 60.0, "primary": true },
        "ScriptComponent": { "module_path": ")") + std::string(script) + R"(", "enabled": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-50, 20, 0] },
        "DirectionalLight": { "intensity_lux": 60000.0, "cast_shadows": false } } },
    { "id": "Floor", "components": { "Transform": { "position": [0, -0.5, 0], "scale": [20, 1, 20] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true },
        "RigidBody": { "motion_type": "static" },
        "Collider": { "shape": "box", "half_extents": [10, 0.5, 10] } } },
    { "id": "Ball", "components": { "Transform": { "position": [0, 4, 0] },
        "MeshRenderer": { "mesh": "procedural://uv_sphere", "visible": true },
        "RigidBody": { "motion_type": "dynamic", "mass": 1.0 },
        "Collider": { "shape": "sphere", "radius": 0.5 } } },
    { "id": "Sparks", "components": { "Transform": { "position": [1, 1, 0] },
        "ParticleEmitter": { "rate_per_sec": 120.0, "enabled": true } } }
  ]
})");
    return scene;
}

/// Free camera: moves +x by the real frame time; scale records (dt, onFixedUpdate calls, timeScale).
constexpr std::string_view kFreeCamTs = R"(
import type { ScriptContext } from "./yunreal";
let fixedCalls = 0;
export function onFixedUpdate(ctx: ScriptContext, dt: number): void { fixedCalls++; }
export function onUpdate(ctx: ScriptContext, dt: number): void {
    const tr = ctx.getTransform();
    tr.position = [tr.position[0] + ctx.unscaledDt, tr.position[1], tr.position[2]];
    tr.scale = [dt, fixedCalls, ctx.timeScale];
    ctx.setTransform(tr);
}
)";

yr::runtime::RuntimeConfig make_config(bool particles, yr::u32 w = 96, yr::u32 h = 64) {
    return {.headless = true,
            .enable_validation = true,
            .enable_rhi = true,
            .enable_physics = true,
            .enable_audio = false,
            .enable_animation = false,
            .enable_scripts = true,
            .enable_particles = particles,
            .enable_hot_reload = false,
            .width = w,
            .height = h};
}

std::array<yr::f32, 3> position_of(yr::runtime::EngineRuntime& rt, const char* id) {
    const flecs::entity e = rt.world().raw().lookup(id);
    REQUIRE(e.is_valid());
    return e.get<yr::ecs::Transform>().position;
}

std::array<yr::f32, 3> scale_of(yr::runtime::EngineRuntime& rt, const char* id) {
    return rt.world().raw().lookup(id).get<yr::ecs::Transform>().scale;
}

/// YR_USER_DATA_DIR -> a temp dir for the lifetime of the object.
struct UserDataDir : TempDirGuard {
    UserDataDir() : TempDirGuard("userdata") { SetEnvironmentVariableW(L"YR_USER_DATA_DIR", dir.c_str()); }
    ~UserDataDir() { SetEnvironmentVariableW(L"YR_USER_DATA_DIR", nullptr); }
};

/// Width/height from the IHDR chunk of a PNG file.
std::pair<yr::u32, yr::u32> png_size(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in.is_open());
    unsigned char h[24]{};
    in.read(reinterpret_cast<char*>(h), sizeof(h));
    REQUIRE(in.gcount() == 24);
    REQUIRE(h[0] == 0x89);
    REQUIRE(h[1] == 'P');
    const auto be = [&](int o) {
        return (yr::u32(h[o]) << 24) | (yr::u32(h[o + 1]) << 16) | (yr::u32(h[o + 2]) << 8) | yr::u32(h[o + 3]);
    };
    return {be(16), be(20)};
}

} // namespace

TEST_CASE("Runtime: setTimeScale(0) freezes physics, particles and fixed hooks; the free camera moves",
          "[runtime][photo][ecr-u06][gpu]") {
    TempDirGuard tmp("pause");
    write_text(tmp.dir / "cam.ts", kFreeCamTs);
    const auto scene = write_scene(tmp.dir, "cam.ts");
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize(make_config(true))) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    REQUIRE(rt.load_scene_file(scene).has_value());
    CHECK(rt.time_scale() == 1.0f);

    constexpr yr::f32 kDt = 1.0f / 60.0f;
    REQUIRE(rt.step_simulation(10, kDt, 42).has_value());
    for (int i = 0; i < 20; ++i) {
        REQUIRE(rt.render_frame().has_value());
    }
    CHECK(scale_of(rt, "Cam")[1] == Catch::Approx(10.0f)); // onFixedUpdate once per step

    auto* scripts = rt.script_engine();
    REQUIRE(scripts != nullptr);
    scripts->set_time_scale(0.0f); // what ctx.setTimeScale(0) stores
    CHECK(rt.time_scale() == 0.0f);
    auto frozen = rt.step_simulation(1, kDt, 42);
    REQUIRE(frozen.has_value());
    const yr::u64 hash0 = frozen->physics_state_hash;
    const auto ball0 = position_of(rt, "Ball");
    const yr::f32 cam_x0 = position_of(rt, "Cam")[0];
    REQUIRE(rt.render_frame().has_value());
    const yr::u32 alive0 = rt.render_frame()->alive_particles;
    CHECK(alive0 > 0u);

    auto paused = rt.step_simulation(30, kDt, 42); // whole calls stay paused
    REQUIRE(paused.has_value());
    REQUIRE(rt.step_paused(0.05f).has_value());
    REQUIRE(rt.step_paused(0.05f).has_value());
    for (int i = 0; i < 8; ++i) {
        CHECK(rt.render_frame()->alive_particles == alive0);
    }
    CHECK(paused->physics_state_hash == hash0);
    CHECK(paused->total_sim_steps == 10u);
    CHECK(position_of(rt, "Ball") == ball0);
    CHECK(scale_of(rt, "Cam")[0] == 0.0f);                  // onUpdate dt = 0
    CHECK(scale_of(rt, "Cam")[1] == Catch::Approx(10.0f));  // no onFixedUpdate while paused
    CHECK(scale_of(rt, "Cam")[2] == 0.0f);                  // ctx.timeScale
    CHECK(position_of(rt, "Cam")[0] == Catch::Approx(cam_x0 + 30 * kDt + 0.1f).margin(1e-4));
    CHECK_FALSE(rt.step_paused(-1.0f).has_value());
    CHECK_FALSE(rt.step_paused(std::numeric_limits<yr::f32>::quiet_NaN()).has_value());

    scripts->set_time_scale(1.0f);
    auto resumed = rt.step_simulation(10, kDt, 42);
    REQUIRE(resumed.has_value());
    CHECK(resumed->total_sim_steps == 20u);
    CHECK(resumed->physics_state_hash != hash0);
    CHECK(position_of(rt, "Ball")[1] < ball0[1]);
    CHECK(scale_of(rt, "Cam")[0] == Catch::Approx(kDt));
    REQUIRE(rt.render_frame().has_value());
    CHECK(rt.render_frame()->alive_particles != alive0);

    // Slow motion: sim dt stays fixed, unscaledDt reports the real time per step.
    scripts->set_time_scale(0.5f);
    const yr::f32 cam_x1 = position_of(rt, "Cam")[0];
    REQUIRE(rt.step_simulation(4, kDt, 42).has_value());
    CHECK(position_of(rt, "Cam")[0] == Catch::Approx(cam_x1 + 4 * 2 * kDt).margin(1e-4));

    // A pause never leaks into the next scene.
    scripts->set_time_scale(0.0f);
    REQUIRE(rt.load_scene_file(scene).has_value());
    CHECK(rt.time_scale() == 1.0f);
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("Runtime: setCameraOffset is render-only and leaves the physics hash unchanged",
          "[runtime][photo][ecr-u03][gpu]") {
    constexpr std::string_view kOffsetTs = R"(
import type { ScriptContext } from "./yunreal";
let t = 0;
export function onUpdate(ctx: ScriptContext, dt: number): void {
    t += dt;
    ctx.setCameraOffset({ position: [0.3 * Math.sin(t * 9), 0.2, 0], rotationDeg: [2, 0, 5] });
}
)";
    constexpr std::string_view kPlainTs = R"(
import type { ScriptContext } from "./yunreal";
export function onUpdate(ctx: ScriptContext, dt: number): void {}
)";
    const auto run = [&](std::string_view ts, std::vector<unsigned char>& image) -> yr::u64 {
        TempDirGuard tmp("offset");
        write_text(tmp.dir / "cam.ts", ts);
        const auto scene = write_scene(tmp.dir, "cam.ts");
        yr::runtime::EngineRuntime rt;
        if (!rt.initialize(make_config(false))) {
            return 0;
        }
        REQUIRE(rt.load_scene_file(scene).has_value());
        auto step = rt.step_simulation(45, 1.0f / 60.0f, 7);
        REQUIRE(step.has_value());
        REQUIRE(rt.render_frame().has_value());
        rt.rhi_device()->wait_idle();
        auto rb = rt.rhi_device()->readback_texture(rt.aov_texture("final_ldr"));
        REQUIRE(rb.has_value());
        image.assign(rb->begin(), rb->end());
        const flecs::entity cam = rt.world().raw().lookup("Cam");
        CHECK(cam.has<yr::ecs::CameraOffset>() == (ts == kOffsetTs));
        CHECK(rt.rhi_device()->validation_error_count() == 0u);
        return step->physics_state_hash;
    };
    std::vector<unsigned char> with_offset;
    std::vector<unsigned char> plain;
    const yr::u64 a = run(kOffsetTs, with_offset);
    if (a == 0) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    const yr::u64 b = run(kPlainTs, plain);
    CHECK(a == b);
    REQUIRE(with_offset.size() == plain.size());
    CHECK(with_offset != plain); // the offset does move the rendered view
}

TEST_CASE("Runtime: 4K screenshot writes a PNG, composites the overlay and restores the live size",
          "[runtime][photo][screenshot][ecr-u06][gpu]") {
    UserDataDir user_data;
    TempDirGuard tmp("shot");
    write_text(tmp.dir / "cam.ts", kFreeCamTs);
    const auto scene = write_scene(tmp.dir, "cam.ts");
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize(make_config(true))) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    REQUIRE(rt.load_scene_file(scene).has_value());
    REQUIRE(rt.step_simulation(5, 1.0f / 60.0f, 42).has_value());
    REQUIRE(rt.render_frame().has_value());
    rt.script_engine()->set_time_scale(0.0f);
    const auto steps_before = rt.step_simulation(1, 1.0f / 60.0f, 42)->total_sim_steps;

    auto dir = yr::platform::resolve_screenshot_dir("PhotoGame");
    REQUIRE(dir.has_value());
    CHECK(dir->parent_path() == user_data.dir / "PhotoGame");
    CHECK_FALSE(yr::platform::resolve_screenshot_dir("../evil").has_value());
    CHECK_FALSE(yr::platform::resolve_screenshot_dir("").has_value());

    const auto png_4k = *dir / "shot_4k.png";
    REQUIRE(rt.capture_screenshot(3840, 2160, png_4k).has_value());
    CHECK(png_size(png_4k) == std::pair<yr::u32, yr::u32>{3840u, 2160u});

    // The live size is back and rendering continues without validation errors.
    REQUIRE(rt.render_frame().has_value());
    const auto extent = rt.rhi_device()->texture_extent(rt.aov_texture("final_ldr"));
    CHECK(extent.x == 96u);
    CHECK(extent.y == 64u);
    CHECK(rt.step_simulation(1, 1.0f / 60.0f, 42)->total_sim_steps == steps_before); // still paused

    // Overlay (stands in for the HUD when hideUI=false): a white 16x16 block in the corner.
    constexpr yr::u32 kW = 320;
    constexpr yr::u32 kH = 180;
    const auto clean = *dir / "clean.png";
    const auto ui = *dir / "ui.png";
    REQUIRE(rt.capture_screenshot(kW, kH, clean).has_value());
    int overlay_calls = 0;
    const yr::runtime::EngineRuntime::CaptureOverlayFn overlay =
        [&](yr::rhi::IRhiDevice& device, yr::rhi::TextureHandle target, yr::u32 w, yr::u32 h)
        -> yr::Result<void> {
        ++overlay_calls;
        CHECK(w == kW);
        CHECK(h == kH);
        device.wait_idle();
        auto px = device.readback_texture(target);
        if (!px) {
            return std::unexpected(px.error());
        }
        for (yr::u32 y = 0; y < 16; ++y) {
            for (yr::u32 x = 0; x < 16 * 4; ++x) {
                (*px)[y * w * 4 + x] = 255;
            }
        }
        return device.upload_texture(target, *px);
    };
    REQUIRE(rt.capture_screenshot(kW, kH, ui, overlay).has_value());
    CHECK(overlay_calls == 1);
    auto a = yr::asset::load_image_rgba8(clean.string());
    auto b = yr::asset::load_image_rgba8(ui.string());
    REQUIRE(a.has_value());
    REQUIRE(b.has_value());
    REQUIRE(a->pixels.size() == b->pixels.size());
    double block_diff = 0.0;
    double rest_diff = 0.0;
    for (yr::u32 y = 0; y < kH; ++y) {
        for (yr::u32 x = 0; x < kW; ++x) {
            const std::size_t i = (std::size_t(y) * kW + x) * 4u;
            const double d = std::abs(int(a->pixels[i]) - int(b->pixels[i]));
            (x < 16 && y < 16 ? block_diff : rest_diff) += d;
        }
    }
    CHECK(block_diff / 256.0 > 20.0); // the overlay is in the PNG
    CHECK(rest_diff / double(kW * kH - 256) < 1.0); // the frozen frame is otherwise identical

    // Invalid requests fail without touching the live size.
    CHECK_FALSE(rt.capture_screenshot(8, 8, *dir / "tiny.png").has_value());
    CHECK_FALSE(rt.capture_screenshot(9000, 100, *dir / "huge.png").has_value());
    CHECK_FALSE(rt.capture_screenshot(64, 64, {}).has_value());
    REQUIRE(rt.render_frame().has_value());
    CHECK(rt.rhi_device()->texture_extent(rt.aov_texture("final_ldr")).x == 96u);
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
}

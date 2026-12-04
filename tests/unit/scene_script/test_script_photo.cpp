// ECR-U06/U03 script API: ctx.setTimeScale / timeScale / unscaledDt, get/setPostProcess with
// validation, setCameraOffset as a transient component and captureScreenshot request rules,
// plus the ECR-G03 ctx.getFoliageStats() host-pushed counters.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/platform/input_actions.hpp"
#include "yunreal/platform/user_store.hpp"
#include "yunreal/script/script_engine.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <string_view>

namespace fs = std::filesystem;
using namespace yr;

namespace {

struct TempDir {
    fs::path dir;
    explicit TempDir(std::string_view tag) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = fs::temp_directory_path() / ("yr_script_photo_" + std::string(tag) + "_" + std::to_string(stamp));
        fs::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

struct UserDataDir : TempDir {
    UserDataDir() : TempDir("userdata") { SetEnvironmentVariableW(L"YR_USER_DATA_DIR", dir.c_str()); }
    ~UserDataDir() { SetEnvironmentVariableW(L"YR_USER_DATA_DIR", nullptr); }
};

void write_file(const fs::path& path, std::string_view content) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
}

fs::path find_sdk_ts_dir() {
    fs::path dir = fs::current_path();
    std::error_code ec;
    for (int depth = 0; depth < 12 && !dir.empty(); ++depth) {
        if (fs::is_regular_file(dir / "sdk" / "ts" / "node_modules" / ".bin" / "tsc.cmd", ec)) {
            return dir / "sdk" / "ts";
        }
        if (dir.parent_path() == dir) {
            break;
        }
        dir = dir.parent_path();
    }
    return {};
}

std::unique_ptr<script::IScriptEngine> make_engine() {
    const auto sdk_dir = find_sdk_ts_dir();
    REQUIRE(!sdk_dir.empty());
    auto engine = script::create_quickjs_script_engine(
        script::ScriptEngineDesc{.ts_sdk_dir = sdk_dir, .enable_hot_reload = false});
    REQUIRE(engine.has_value());
    return std::move(*engine);
}

constexpr std::string_view kPhotoTs = R"(
import type { ScriptContext } from "./yunreal";
export function onUpdate(ctx: ScriptContext, dt: number): void {
    let ok = 0;
    ctx.setTimeScale(9);
    if (ctx.timeScale === 4) ok |= 1;
    ctx.setTimeScale(-2);
    if (ctx.timeScale === 0) ok |= 2;
    let threw = false;
    try { ctx.setTimeScale(NaN); } catch (e) { threw = e instanceof RangeError; }
    if (threw && ctx.timeScale === 0) ok |= 4;
    ctx.setTimeScale(0.5);
    if (ctx.timeScale === 0.5) ok |= 8;
    if (Math.abs(ctx.unscaledDt - 0.04) < 1e-6) ok |= 16;
    const pp = ctx.getPostProcess();
    if (pp !== undefined && Math.abs(pp.vignette_intensity! - 0.15) < 1e-6 && pp.dof_enabled === false &&
        pp.lut_texture === "") ok |= 32;
    if (ctx.setPostProcess({ dof_enabled: true, aperture_f_stop: 1.4, focus_distance_m: 3,
                             white_balance: [1.1, 1, 0.9] })) ok |= 64;
    if (!ctx.setPostProcess({ aperture_f_stop: 0.1 })) ok |= 128;           // out of range
    if (!ctx.setPostProcess({ bogus_field: 1 } as any)) ok |= 256;          // unknown key
    if (!ctx.setPostProcess({ vignette_intensity: "x" } as any)) ok |= 512; // wrong type
    if (!ctx.setPostProcess(null as any) && !ctx.setPostProcess([1] as any)) ok |= 1024;
    if (!ctx.setPostProcess({ histogram_low_percentile: 0.8, histogram_high_percentile: 0.5 })) ok |= 2048;
    ctx.setCameraOffset({ position: [0, 0.1, 100], rotationDeg: [0, 0, 3] });
    let offThrew = false;
    try { ctx.setCameraOffset({ position: [NaN, 0, 0] }); } catch (e) { offThrew = true; }
    if (offThrew) ok |= 4096;
    const tr = ctx.getTransform();
    tr.position = [ok, 0, 0];
    ctx.setTransform(tr);
}
)";

constexpr std::string_view kNoVolumeTs = R"(
import type { ScriptContext } from "./yunreal";
export function onUpdate(ctx: ScriptContext, dt: number): void {
    let ok = 0;
    if (ctx.getPostProcess() === undefined) ok |= 1;
    if (!ctx.setPostProcess({ dof_enabled: true })) ok |= 2;
    ctx.setCameraOffset({});
    const tr = ctx.getTransform();
    tr.position = [ok, ctx.timeScale, dt];
    ctx.setTransform(tr);
}
)";

// Bit per call: invalid requests and a second pending request return false.
constexpr std::string_view kShotTs = R"(
import type { ScriptContext } from "./yunreal";
let frame = 0;
export function onUpdate(ctx: ScriptContext, dt: number): void {
    frame++;
    const results = frame === 1
        ? [ctx.captureScreenshot({ width: 15 }), ctx.captureScreenshot({ width: 1920.5 }),
           ctx.captureScreenshot({ format: "jpg" as any }), ctx.captureScreenshot({ height: 9000 }),
           ctx.captureScreenshot("big" as any),
           ctx.captureScreenshot({ width: 3840, height: 2160, hideUI: false }), ctx.captureScreenshot()]
        : [ctx.captureScreenshot()];
    let bits = 0;
    results.forEach((r, i) => { if (r) bits |= 1 << i; });
    const tr = ctx.getTransform();
    tr.position = [bits, frame, 0];
    ctx.setTransform(tr);
}
)";

} // namespace

TEST_CASE("Script: time scale, post-process access and camera offsets", "[script][photo][ecr-u06]") {
    TempDir tmp("api");
    auto engine = make_engine();
    write_file(tmp.dir / "photo.ts", kPhotoTs);
    write_file(tmp.dir / "novol.ts", kNoVolumeTs);

    ecs::World world;
    flecs::entity volume = world.create_entity("volume");
    volume.set<ecs::PostProcessVolume>({});
    flecs::entity cam = world.create_entity("cam");
    cam.set<ecs::Transform>({});
    cam.set<ecs::Camera>({});
    CHECK(engine->time_scale() == 1.0f);
    REQUIRE(engine->attach_entity_script(world, cam, tmp.dir / "photo.ts").has_value());
    engine->set_unscaled_dt(0.04f);
    REQUIRE(engine->step_update(world, 0.02f).has_value());
    CHECK(cam.get<ecs::Transform>().position[0] == Catch::Approx(8191.0f)); // all 13 checks
    CHECK(engine->time_scale() == 0.5f);

    const auto& v = volume.get<ecs::PostProcessVolume>();
    CHECK(v.dof_enabled);
    CHECK(v.aperture_f_stop == Catch::Approx(1.4f)); // invalid calls left the valid update alone
    CHECK(v.focus_distance_m == Catch::Approx(3.0f));
    CHECK(v.white_balance[0] == Catch::Approx(1.1f));
    CHECK(v.vignette_intensity == Catch::Approx(0.15f));
    CHECK(v.histogram_low_percentile == Catch::Approx(0.1f));

    const ecs::CameraOffset* off = cam.try_get<ecs::CameraOffset>();
    REQUIRE(off != nullptr);
    CHECK(off->position[1] == Catch::Approx(0.1f));
    CHECK(off->position[2] == Catch::Approx(10.0f)); // clamped to 10 m
    CHECK(off->rotation_deg[2] == Catch::Approx(3.0f));

    // Host-side clamping mirrors the script one.
    engine->set_time_scale(std::numeric_limits<f32>::infinity());
    CHECK(engine->time_scale() == 1.0f);
    engine->set_time_scale(7.0f);
    CHECK(engine->time_scale() == 4.0f);

    // Without a volume: undefined / false; an empty offset removes the component.
    auto engine2 = make_engine();
    ecs::World bare;
    flecs::entity cam2 = bare.create_entity("cam2");
    cam2.set<ecs::Transform>({});
    cam2.set<ecs::CameraOffset>({.position = {1, 0, 0}});
    engine2->set_time_scale(0.0f);
    REQUIRE(engine2->attach_entity_script(bare, cam2, tmp.dir / "novol.ts").has_value());
    REQUIRE(engine2->step_update(bare, 0.0f).has_value());
    CHECK(cam2.get<ecs::Transform>().position[0] == Catch::Approx(3.0f));
    CHECK(cam2.get<ecs::Transform>().position[1] == 0.0f); // paused
    CHECK_FALSE(cam2.has<ecs::CameraOffset>());
}

TEST_CASE("Script: captureScreenshot validates options and keeps one request pending",
          "[script][photo][screenshot][ecr-u06]") {
    UserDataDir user_data;
    TempDir tmp("shot");
    write_file(tmp.dir / "shot.ts", kShotTs);

    SECTION("not connected to a project: always false") {
        auto engine = make_engine();
        ecs::World world;
        flecs::entity e = world.create_entity("shooter");
        e.set<ecs::Transform>({});
        REQUIRE(engine->attach_entity_script(world, e, tmp.dir / "shot.ts").has_value());
        REQUIRE(engine->step_update(world, 0.016f).has_value());
        CHECK(e.get<ecs::Transform>().position[0] == 0.0f);
        CHECK_FALSE(engine->take_screenshot_request().has_value());
    }
    SECTION("connected: one valid request, then a default one after it was taken") {
        auto store = platform::UserStore::open("ShotGame");
        REQUIRE(store.has_value());
        platform::InputActionSystem input;
        auto engine = make_engine();
        engine->set_host_services(&*store, &input);
        ecs::World world;
        flecs::entity e = world.create_entity("shooter");
        e.set<ecs::Transform>({});
        REQUIRE(engine->attach_entity_script(world, e, tmp.dir / "shot.ts").has_value());
        REQUIRE(engine->step_update(world, 0.016f).has_value());
        CHECK(e.get<ecs::Transform>().position[0] == Catch::Approx(32.0f)); // only bit 5 (4K, UI)
        auto req = engine->take_screenshot_request();
        REQUIRE(req.has_value());
        CHECK(req->width == 3840u);
        CHECK(req->height == 2160u);
        CHECK_FALSE(req->hide_ui);
        CHECK_FALSE(engine->take_screenshot_request().has_value());

        REQUIRE(engine->step_update(world, 0.016f).has_value());
        CHECK(e.get<ecs::Transform>().position[0] == Catch::Approx(1.0f));
        req = engine->take_screenshot_request();
        REQUIRE(req.has_value());
        CHECK(req->width == 3840u);
        CHECK(req->hide_ui); // default hides the HUD
        engine->set_host_services(nullptr, nullptr);
    }
}

TEST_CASE("Script: ctx.getFoliageStats returns the host-pushed counters", "[script][foliage][ecr-g03]") {
    TempDir tmp("foliage");
    auto engine = make_engine();
    write_file(tmp.dir / "stats.ts", R"(
import type { ScriptContext } from "./yunreal";
export function onUpdate(ctx: ScriptContext, dt: number): void {
    const s = ctx.getFoliageStats();
    const tr = ctx.getTransform();
    tr.position = [s.valid ? 1 : 0, s.totalInstances + s.culledInstances + s.impostorInstances,
                   s.drawCalls * 100 + s.shadowDrawCalls];
    ctx.setTransform(tr);
}
)");
    ecs::World world;
    flecs::entity e = world.create_entity("e");
    e.set<ecs::Transform>({});
    REQUIRE(engine->attach_entity_script(world, e, tmp.dir / "stats.ts").has_value());

    // Before the host pushes anything: an all-zero, invalid object.
    REQUIRE(engine->step_update(world, 0.016f).has_value());
    CHECK(e.get<ecs::Transform>().position[0] == 0.0f);
    CHECK(e.get<ecs::Transform>().position[1] == 0.0f);

    engine->set_foliage_stats({.total_instances = 1000, .visible_instances = 700, .culled_instances = 300,
                               .lod_instances = {500, 150, 60}, .draw_calls = 6, .shadow_draw_calls = 12,
                               .valid = true});
    REQUIRE(engine->step_update(world, 0.016f).has_value());
    CHECK(e.get<ecs::Transform>().position[0] == 1.0f);
    CHECK(e.get<ecs::Transform>().position[1] == Catch::Approx(1360.0f));
    CHECK(e.get<ecs::Transform>().position[2] == Catch::Approx(612.0f));
}

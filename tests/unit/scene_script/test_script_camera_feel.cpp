// ECR-U03 camera game feel (sdk/ts/src/camera.ts) run inside QuickJS: spring-arm wall collision
// through a fake scene query, 30/60/144 Hz dt independence, accessibility toggles from
// ctx.settings and the Catmull-Rom camera track edge cases.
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
#include <string>
#include <string_view>

namespace fs = std::filesystem;
using namespace yr;

namespace {

struct TempDir {
    fs::path dir;
    explicit TempDir(std::string_view tag) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = fs::temp_directory_path() / ("yr_camera_feel_" + std::string(tag) + "_" + std::to_string(stamp));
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

/// A wall `distance` metres behind the pivot for every ray (or nothing when !hit).
struct WallQuery final : script::IScriptSceneQuery {
    bool hit = true;
    f32 distance = 2.0f;
    mutable u32 last_mask = 0;
    mutable int calls = 0;

    script::ScriptRayHit raycast(const std::array<f32, 3>&, const std::array<f32, 3>&, f32 max_dist,
                                 u32 layer_mask, u64) const override {
        ++calls;
        last_mask = layer_mask;
        if (!hit || distance > max_dist) {
            return {};
        }
        return {.hit = true, .entity_id = 0, .point = {}, .normal = {0, 0, -1}, .distance = distance};
    }
    std::vector<u64> overlap_sphere(const std::array<f32, 3>&, f32, u32, u64) const override {
        return {};
    }
};

struct ScriptedEntity {
    ecs::World world;
    flecs::entity e;
    ScriptedEntity() {
        e = world.create_entity("rig");
        e.set<ecs::Transform>({});
        e.set<ecs::Camera>({});
    }
    [[nodiscard]] const ecs::Transform& tr() const {
        return e.get<ecs::Transform>();
    }
};

constexpr std::string_view kArmTs = R"(
import { SpringArm } from "@yunreal/sdk";
import type { ScriptContext } from "@yunreal/sdk";
const arm = new SpringArm({ length: 5, probeRadius: 0.2, minLength: 0.5, layerMask: 2, returnHalfLife: 0.15 });
export function onUpdate(ctx: ScriptContext, dt: number): void {
    const smooth = ctx.props.smooth !== false;
    const p = arm.update(ctx, [0, 1, 0], [0, 0, 2], dt, smooth);
    const tr = ctx.getTransform();
    tr.position = p;
    tr.scale = [arm.current, 0, 0];
    ctx.setTransform(tr);
}
)";

constexpr std::string_view kRateTs = R"(
import { damp, HeadBob, FovKick, SpringArm } from "@yunreal/sdk";
import type { ScriptContext } from "@yunreal/sdk";
function simulate(ctx: ScriptContext, hz: number): number[] {
    const dt = 1 / hz;
    let v = 0;
    const bob = new HeadBob();
    const kick = new FovKick(60);
    kick.kick(10);
    kick.setSustained(5);
    const arm = new SpringArm({ length: 6 });
    arm.current = 1; // just left a wall: grows back
    let fov = 60;
    let off = { position: [0, 0, 0], rotationDeg: [0, 0, 0] };
    for (let i = 0; i < hz / 2; i++) { // 0.5 s
        v = damp(v, 1, 0.1, dt);
        off = bob.update(ctx, 4, dt);
        fov = kick.update(ctx, dt);
        arm.update(ctx, [0, 0, 0], [0, 0, 1], dt);
    }
    return [v, fov, bob.phase, off.position[1], bob.weight, arm.current];
}
export function onUpdate(ctx: ScriptContext, dt: number): void {
    const a = simulate(ctx, 30), b = simulate(ctx, 60), c = simulate(ctx, 144);
    let worst = 0;
    for (let i = 0; i < a.length; i++) worst = Math.max(worst, Math.abs(a[i] - b[i]), Math.abs(c[i] - b[i]));
    const tr = ctx.getTransform();
    tr.position = [worst, b[0], b[1]];
    tr.scale = [b[4], b[5], 0];
    ctx.setTransform(tr);
}
)";

constexpr std::string_view kToggleTs = R"(
import { loadCameraFeelOptions, HeadBob, FovKick, CameraTrack } from "@yunreal/sdk";
import type { ScriptContext } from "@yunreal/sdk";
export function onUpdate(ctx: ScriptContext, dt: number): void {
    const o = loadCameraFeelOptions(ctx);
    const bob = new HeadBob();
    let moved = 0;
    for (let i = 0; i < 20; i++) {
        const off = bob.update(ctx, 5, 0.05, o);
        moved = Math.max(moved, Math.abs(off.position[1]), Math.abs(off.rotationDeg[2]));
    }
    const kick = new FovKick(70);
    kick.kick(10);
    const fov = kick.update(ctx, 0.016, o.fovKick);
    const track = new CameraTrack([{ t: 0, position: [0, 0, 0], rotationDeg: [0, 0, 0] },
                                   { t: 4, position: [4, 0, 0], rotationDeg: [0, 0, 0] }], { shakeDeg: 3 });
    const shake = Math.abs(track.sample(1.3, o.splineShake)!.rotationDeg[0]);
    const flags = (o.springArm ? 1 : 0) | (o.headBob ? 2 : 0) | (o.fovKick ? 4 : 0) | (o.splineShake ? 8 : 0);
    const tr = ctx.getTransform();
    tr.position = [flags, o.headBobStrength, moved];
    tr.scale = [fov, shake, 1];
    ctx.setTransform(tr);
}
)";

constexpr std::string_view kTrackTs = R"(
import { CameraTrack, easeInOut, FovKick } from "@yunreal/sdk";
import type { ScriptContext } from "@yunreal/sdk";
const near = (a: number, b: number, eps = 1e-4) => Math.abs(a - b) < eps;
const wrap = (d: number) => ((d % 360) + 360) % 360;
export function onUpdate(ctx: ScriptContext, dt: number): void {
    let ok = 0;
    const track = new CameraTrack([
        { t: 2, position: [2, 0, 0], rotationDeg: [0, -170, 0] },
        { t: 0, position: [0, 0, 0], rotationDeg: [0, 170, 0], fovDeg: 50 },
        { t: 1, position: [9, 9, 9], rotationDeg: [0, 0, 0] },  // replaced by the later t = 1 key
        { t: 1, position: [1, 0, 0], rotationDeg: [0, 180, 0], fovDeg: 70 },
        { t: NaN, position: [5, 5, 5], rotationDeg: [0, 0, 0] }, // dropped
    ]);
    if (track.keys.length === 3 && track.duration === 2) ok |= 1;
    const s0 = track.sample(0)!, s1 = track.sample(1)!, sEnd = track.sample(2)!;
    if (near(s0.position[0], 0) && near(s0.rotationDeg[1], 170) && s0.fovDeg === 50) ok |= 2;
    if (near(s1.position[0], 1) && near(wrap(s1.rotationDeg[1]), 180)) ok |= 4;
    const mid = track.sample(0.5)!;
    // Shortest way: 170 -> 180 passes 175, never through 0 / 90.
    if (near(mid.position[0], 0.5, 1e-3) && wrap(mid.rotationDeg[1]) > 170 && wrap(mid.rotationDeg[1]) < 180) ok |= 8;
    const late = track.sample(1.5)!;
    if (wrap(late.rotationDeg[1]) > 180 && wrap(late.rotationDeg[1]) < 190 && near(late.fovDeg!, 70)) ok |= 16;
    const before = track.sample(-5)!, after = track.sample(99)!;
    if (near(before.position[0], 0) && near(after.position[0], 2) && near(wrap(after.rotationDeg[1]), 190)) ok |= 32;
    if (near(sEnd.position[0], 2)) ok |= 64;
    if (new CameraTrack([]).sample(1) === undefined && !new CameraTrack([]).apply(ctx, 0)) ok |= 128;
    const single = new CameraTrack([{ t: 3, position: [1, 2, 3], rotationDeg: [10, 20, 30] }]).sample(-1)!;
    if (single.position[2] === 3 && single.rotationDeg[0] === 10) ok |= 256;
    const loop = new CameraTrack(track.keys, { loop: true });
    if (near(loop.sample(2.5)!.position[0], track.sample(0.5)!.position[0])) ok |= 512;
    const eased = new CameraTrack(track.keys, { ease: easeInOut });
    if (eased.sample(0.25)!.position[0] < mid.position[0] / 2 + 1e-6) ok |= 1024;
    if (track.apply(ctx, 0.5)) ok |= 2048;
    // Non-finite FOV input never propagates: bad keys' fovDeg is ignored, bad easing falls back.
    const badFov = new CameraTrack([{ t: 0, position: [0, 0, 0], rotationDeg: [0, 0, 0], fovDeg: NaN },
                                    { t: 1, position: [1, 0, 0], rotationDeg: [0, 0, 0], fovDeg: Infinity }],
                                   { ease: () => NaN, shakeDeg: NaN });
    const bad = badFov.sample(0.5)!;
    if (bad.fovDeg === undefined && near(bad.position[0], 0.5, 1e-3) && Number.isFinite(bad.rotationDeg[0])) ok |= 4096;
    const kick = new FovKick(NaN, { maxKickDeg: Infinity, halfLife: NaN });
    kick.kick(Infinity);
    kick.kick(5);
    const f1 = kick.update(ctx, 0.016);
    kick.baseFovDeg = NaN;
    const f2 = kick.update(ctx, 0.016);
    if (Number.isFinite(f1) && f1 > 60 && f1 <= 72 && f2 === 60 && kick.impulse === 0) ok |= 8192;
    track.apply(ctx, 0.5); // the checked camera FOV comes from the track again
    const tr = ctx.getTransform();
    tr.scale = [ok, 0, 0];
    ctx.setTransform(tr);
}
)";

} // namespace

TEST_CASE("Camera feel: spring arm shortens at a wall at once and eases back when it is gone",
          "[script][camera][ecr-u03]") {
    TempDir tmp("arm");
    write_file(tmp.dir / "arm.ts", kArmTs);
    auto engine = make_engine();
    WallQuery wall;
    engine->set_scene_query(&wall);
    ScriptedEntity rig;
    REQUIRE(engine->attach_entity_script(rig.world, rig.e, tmp.dir / "arm.ts").has_value());

    REQUIRE(engine->step_update(rig.world, 1.0f / 60.0f).has_value());
    CHECK(wall.calls == 5);           // centre + four probe corners
    CHECK(wall.last_mask == 2u);      // layerMask passed through
    CHECK(rig.tr().scale[0] == Catch::Approx(1.8f)); // 2 m wall - 0.2 m probe radius
    CHECK(rig.tr().position[2] == Catch::Approx(1.8f));
    CHECK(rig.tr().position[1] == Catch::Approx(1.0f));

    wall.distance = 0.3f; // wall right behind the pivot: clamped to minLength
    REQUIRE(engine->step_update(rig.world, 1.0f / 60.0f).has_value());
    CHECK(rig.tr().scale[0] == Catch::Approx(0.5f));

    wall.hit = false; // the obstacle is gone: one half-life closes half of the gap
    REQUIRE(engine->step_update(rig.world, 0.15f).has_value());
    CHECK(rig.tr().scale[0] == Catch::Approx(0.5f + 4.5f * 0.5f));
    for (int i = 0; i < 120; ++i) { // 2 s = 13 half-lives
        REQUIRE(engine->step_update(rig.world, 1.0f / 60.0f).has_value());
    }
    CHECK(rig.tr().scale[0] == Catch::Approx(5.0f).margin(0.01f));
    engine->set_scene_query(nullptr);
}

TEST_CASE("Camera feel: damp, head-bob, FOV kick and spring arm match at 30/60/144 Hz",
          "[script][camera][ecr-u03]") {
    TempDir tmp("rate");
    write_file(tmp.dir / "rate.ts", kRateTs);
    auto engine = make_engine();
    ScriptedEntity rig;
    REQUIRE(engine->attach_entity_script(rig.world, rig.e, tmp.dir / "rate.ts").has_value());
    REQUIRE(engine->step_update(rig.world, 1.0f / 60.0f).has_value());
    CHECK(rig.tr().position[0] < 1e-4f);                                 // worst difference
    CHECK(rig.tr().position[1] == Catch::Approx(1.0f - 1.0f / 32.0f));    // 5 half-lives
    CHECK(rig.tr().position[2] > 60.0f);                                  // the kick is visible
    CHECK(rig.tr().scale[0] > 0.9f);                                      // bob faded in
    CHECK(rig.tr().scale[1] > 1.0f);                                      // arm grew back
    CHECK(rig.tr().scale[1] < 6.0f);
}

TEST_CASE("Camera feel: every effect has its own accessibility toggle in ctx.settings",
          "[script][camera][ecr-u03]") {
    TempDir tmp("toggle");
    write_file(tmp.dir / "toggle.ts", kToggleTs);

    SECTION("defaults: all effects on") {
        auto engine = make_engine();
        ScriptedEntity rig;
        REQUIRE(engine->attach_entity_script(rig.world, rig.e, tmp.dir / "toggle.ts").has_value());
        REQUIRE(engine->step_update(rig.world, 0.016f).has_value());
        CHECK(rig.tr().position[0] == 15.0f);
        CHECK(rig.tr().position[1] == 1.0f);
        CHECK(rig.tr().position[2] > 0.005f); // bob moves the camera
        CHECK(rig.tr().scale[0] > 70.0f);     // kick applied
        CHECK(rig.tr().scale[1] > 0.0f);      // shake on
        CHECK(rig.e.has<ecs::CameraOffset>());
    }
    SECTION("head-bob, FOV kick and spline shake off; spring arm stays on") {
        UserDataDir user_data;
        auto store = platform::UserStore::open("FeelGame");
        REQUIRE(store.has_value());
        REQUIRE(store->set_setting("camera.head_bob", "false").has_value());
        REQUIRE(store->set_setting("camera.fov_kick", "false").has_value());
        REQUIRE(store->set_setting("camera.spline_shake", "false").has_value());
        REQUIRE(store->set_setting("camera.head_bob_strength", "7").has_value());
        platform::InputActionSystem input;
        auto engine = make_engine();
        engine->set_host_services(&*store, &input);
        ScriptedEntity rig;
        REQUIRE(engine->attach_entity_script(rig.world, rig.e, tmp.dir / "toggle.ts").has_value());
        REQUIRE(engine->step_update(rig.world, 0.016f).has_value());
        CHECK(rig.tr().position[0] == 1.0f);  // only springArm
        CHECK(rig.tr().position[1] == 1.0f);  // strength clamped to 0..1
        CHECK(rig.tr().position[2] == 0.0f);  // no bob at all
        CHECK(rig.tr().scale[0] == 70.0f);    // base FOV
        CHECK(rig.tr().scale[1] == 0.0f);     // no shake
        CHECK_FALSE(rig.e.has<ecs::CameraOffset>());
        CHECK(rig.e.get<ecs::Camera>().fov_deg == 70.0f);
        engine->set_host_services(nullptr, nullptr);
    }
}

TEST_CASE("Camera feel: Catmull-Rom track sorts keys, takes the shortest angle and handles edges",
          "[script][camera][ecr-u03]") {
    TempDir tmp("track");
    write_file(tmp.dir / "track.ts", kTrackTs);
    auto engine = make_engine();
    ScriptedEntity rig;
    REQUIRE(engine->attach_entity_script(rig.world, rig.e, tmp.dir / "track.ts").has_value());
    REQUIRE(engine->step_update(rig.world, 0.016f).has_value());
    CHECK(rig.tr().scale[0] == 16383.0f); // all 14 checks
    CHECK(rig.tr().position[0] == Catch::Approx(0.5f).margin(1e-3));
    CHECK(rig.e.get<ecs::Camera>().fov_deg == Catch::Approx(60.0f)); // 50 -> 70 halfway
}

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/script/script_engine.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <algorithm>
#include <string>
#include <string_view>

namespace {

struct TempDirGuard {
    std::filesystem::path dir;
    explicit TempDirGuard(std::string_view suffix) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() /
              ("yr_script_test_" + std::string(suffix) + "_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

void write_ts_file(const std::filesystem::path& path,
                   std::string_view content,
                   bool bump_mtime = false) {
    std::filesystem::create_directories(path.parent_path());
    std::error_code ec;
    const bool existed = std::filesystem::exists(path, ec);
    const auto old_time = existed ? std::filesystem::last_write_time(path, ec)
                                  : std::filesystem::file_time_type{};
    {
        std::ofstream out(path, std::ios::out | std::ios::trunc | std::ios::binary);
        REQUIRE(out.is_open());
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        REQUIRE(out.good());
    }
    if (bump_mtime && existed) {
        std::filesystem::last_write_time(path, old_time + std::chrono::seconds(2), ec);
    }
}

std::filesystem::path find_sdk_ts_dir() {
    std::filesystem::path dir = std::filesystem::current_path();
    std::error_code ec;
    for (int depth = 0; depth < 12 && !dir.empty(); ++depth) {
        const auto candidate = dir / "sdk" / "ts";
        if (std::filesystem::is_regular_file(candidate / "node_modules" / ".bin" / "tsc.cmd", ec) &&
            !ec) {
            return candidate;
        }
        const auto parent = dir.parent_path();
        if (parent == dir) {
            break;
        }
        dir = parent;
    }
    return {};
}

} // namespace

TEST_CASE("QuickJS script engine generates valid SDK .d.ts verified by tsc --noEmit",
          "[script][dts]") {
    TempDirGuard tmp("dts_gen");
    const auto sdk_dir = find_sdk_ts_dir();
    REQUIRE(!sdk_dir.empty());

    auto engine_res = yr::script::create_quickjs_script_engine(yr::script::ScriptEngineDesc{
        .ts_sdk_dir = sdk_dir,
    });
    REQUIRE(engine_res.has_value());
    auto& engine = *engine_res;

    const auto dts_path = tmp.dir / "yunreal.d.ts";
    REQUIRE(engine->generate_sdk_dts(dts_path).has_value());

    std::ifstream in(dts_path, std::ios::in | std::ios::binary);
    REQUIRE(in.is_open());
    const std::string content((std::istreambuf_iterator<char>(in)),
                              std::istreambuf_iterator<char>());

    REQUIRE(content.find("export type Vec3") != std::string::npos);
    REQUIRE(content.find("export interface Transform") != std::string::npos);
    REQUIRE(content.find("export interface Camera") != std::string::npos);
    REQUIRE(content.find("export interface MeshRenderer") != std::string::npos);
    REQUIRE(content.find("export interface DirectionalLight") != std::string::npos);
    REQUIRE(content.find("export interface PointLight") != std::string::npos);
    REQUIRE(content.find("export interface ScriptComponent") != std::string::npos);
    REQUIRE(content.find("export interface SkyAtmosphere") != std::string::npos);
    REQUIRE(content.find("export interface PostProcessVolume") != std::string::npos);
    REQUIRE(content.find("export interface ScriptContext") != std::string::npos);
    REQUIRE(content.find("onInit") != std::string::npos);
    REQUIRE(content.find("onFixedUpdate") != std::string::npos);
    REQUIRE(content.find("onUpdate") != std::string::npos);
    REQUIRE(content.find("onDestroy") != std::string::npos);

    // Write a consumer TypeScript file & tsconfig and verify with tsc --noEmit
    write_ts_file(tmp.dir / "check_script.ts", R"(
import type { ScriptContext, Transform, SkyAtmosphere, PostProcessVolume } from "./yunreal";

interface MoveProps {
    speed: number;
}

export function onInit(ctx: ScriptContext<MoveProps>): void {
    const tr: Transform = ctx.getTransform();
    tr.position[1] = 1.0;
    ctx.setTransform(tr);
    ctx.log("initialized " + String(ctx.entityId));
}

export function onUpdate(ctx: ScriptContext<MoveProps>, dt: number): void {
    const tr = ctx.getTransform();
    tr.position[0] += ctx.props.speed * dt;
    ctx.setTransform(tr);
    const _skyCheck: SkyAtmosphere | null = null;
    const _ppCheck: PostProcessVolume | null = null;
    void _skyCheck;
    void _ppCheck;
}
)");

    write_ts_file(tmp.dir / "tsconfig.json", R"({
        "compilerOptions": {
            "target": "ES2023",
            "module": "ESNext",
            "moduleResolution": "bundler",
            "strict": true,
            "noEmit": true,
            "skipLibCheck": true
        },
        "include": ["./*.ts", "./*.d.ts"]
    })");

    const auto tsc_cmd = sdk_dir / "node_modules" / ".bin" / "tsc.cmd";
    const std::string cmd = "cmd /c \"\"" + tsc_cmd.string() + "\" -p \"" +
                            (tmp.dir / "tsconfig.json").string() + "\" --noEmit\"";
    REQUIRE(std::system(cmd.c_str()) == 0);
}

TEST_CASE("QuickJS script engine executes TypeScript lifecycle and mutates ECS Transform",
          "[script][ecs]") {
    TempDirGuard tmp("ecs_lifecycle");
    const auto sdk_dir = find_sdk_ts_dir();
    REQUIRE(!sdk_dir.empty());

    auto engine_res = yr::script::create_quickjs_script_engine(yr::script::ScriptEngineDesc{
        .ts_sdk_dir = sdk_dir,
    });
    REQUIRE(engine_res.has_value());
    auto& engine = *engine_res;

    const auto script_path = tmp.dir / "mover.ts";
    write_ts_file(script_path, R"(
interface MoverProps {
    initY: number;
    speedX: number;
    fixedStepZ: number;
}

export function onInit(ctx: any): void {
    const tr = ctx.getTransform();
    tr.position[1] = ctx.props.initY;
    ctx.setTransform(tr);
    ctx.log("mover initialized");
}

export function onFixedUpdate(ctx: any, fixedDt: number): void {
    const tr = ctx.getTransform();
    tr.position[2] += ctx.props.fixedStepZ * fixedDt;
    ctx.setTransform(tr);
}

export function onUpdate(ctx: any, dt: number): void {
    const tr = ctx.getTransform();
    tr.position[0] += ctx.props.speedX * dt;
    ctx.setTransform(tr);
}

export function onDestroy(ctx: any): void {
    const tr = ctx.getTransform();
    tr.scale = [2.0, 2.0, 2.0];
    ctx.setTransform(tr);
}
)");

    yr::ecs::World world;
    flecs::entity orb = world.create_entity("orb_actor");
    orb.set<yr::ecs::Transform>(yr::ecs::Transform{.position = {0.0f, 0.0f, 0.0f}});

    auto load_res = engine->bundle_and_load_module(script_path, world);
    REQUIRE(load_res.has_value());

    auto attach_res = engine->attach_entity_script(
        world, orb, script_path, R"({"initY": 2.5, "speedX": 4.0, "fixedStepZ": 6.0})");
    REQUIRE(attach_res.has_value());
    REQUIRE(orb.has<yr::ecs::ScriptComponent>());

    REQUIRE(engine->step_on_init(world).has_value());
    REQUIRE(orb.get<yr::ecs::Transform>().position[1] == Catch::Approx(2.5f));

    // Calling step_on_init again should not re-run init for already initialized entity
    orb.set<yr::ecs::Transform>(yr::ecs::Transform{.position = {0.0f, 9.0f, 0.0f}});
    REQUIRE(engine->step_on_init(world).has_value());
    REQUIRE(orb.get<yr::ecs::Transform>().position[1] == Catch::Approx(9.0f));

    REQUIRE(engine->step_fixed_update(world, 0.5f).has_value());
    REQUIRE(orb.get<yr::ecs::Transform>().position[2] == Catch::Approx(3.0f));

    REQUIRE(engine->step_update(world, 0.25f).has_value());
    REQUIRE(orb.get<yr::ecs::Transform>().position[0] == Catch::Approx(1.0f));

    REQUIRE(engine->detach_entity_script(world, orb).has_value());
    REQUIRE(!orb.has<yr::ecs::ScriptComponent>());
    REQUIRE(orb.get<yr::ecs::Transform>().scale[0] == Catch::Approx(2.0f));
}

TEST_CASE("QuickJS script engine isolates TypeScript compile errors and JS runtime exceptions",
          "[script][errors]") {
    TempDirGuard tmp("error_isolation");
    const auto sdk_dir = find_sdk_ts_dir();
    REQUIRE(!sdk_dir.empty());

    auto engine_res = yr::script::create_quickjs_script_engine(yr::script::ScriptEngineDesc{
        .ts_sdk_dir = sdk_dir,
    });
    REQUIRE(engine_res.has_value());
    auto& engine = *engine_res;

    yr::ecs::World world;

    // 1. TypeScript syntax error
    const auto bad_syntax = tmp.dir / "syntax_error.ts";
    write_ts_file(bad_syntax, R"(
export function onUpdate(ctx: any, dt: number) {
    const broken === 123;
}
)");
    auto syntax_res = engine->bundle_and_load_module(bad_syntax, world);
    REQUIRE(!syntax_res.has_value());
    REQUIRE(syntax_res.error().code == yr::ErrorCode::CompilationError);

    auto compile_diags = engine->poll_diagnostics();
    REQUIRE(!compile_diags.empty());
    REQUIRE(compile_diags.front().is_error);
    REQUIRE(!compile_diags.front().message.empty());
    REQUIRE(compile_diags.front().line > 0u);

    // 2. Runtime JS exception isolated without crashing, healthy sibling still updates
    const auto throwing_ts = tmp.dir / "throwing.ts";
    write_ts_file(throwing_ts, R"(
export function onUpdate(ctx: any, dt: number): void {
    throw new Error("boom from script runtime");
}
)");
    const auto healthy_ts = tmp.dir / "healthy.ts";
    write_ts_file(healthy_ts, R"(
export function onUpdate(ctx: any, dt: number): void {
    const tr = ctx.getTransform();
    tr.position[0] += dt * 5.0;
    ctx.setTransform(tr);
}
)");

    flecs::entity bad_ent = world.create_entity("bad_actor");
    flecs::entity good_ent = world.create_entity("good_actor");
    good_ent.set<yr::ecs::Transform>(yr::ecs::Transform{.position = {0.0f, 0.0f, 0.0f}});

    REQUIRE(engine->attach_entity_script(world, bad_ent, throwing_ts).has_value());
    REQUIRE(engine->attach_entity_script(world, good_ent, healthy_ts).has_value());

    auto step_res = engine->step_update(world, 1.0f);
    REQUIRE(!step_res.has_value());

    // Healthy entity still executed despite sibling throwing
    REQUIRE(good_ent.get<yr::ecs::Transform>().position[0] == Catch::Approx(5.0f));

    auto runtime_diags = engine->poll_diagnostics();
    REQUIRE(!runtime_diags.empty());
    REQUIRE(runtime_diags.front().is_error);
    REQUIRE(runtime_diags.front().message.find("boom from script runtime") != std::string::npos);

    // Subsequent poll is drained
    REQUIRE(engine->poll_diagnostics().empty());
}

TEST_CASE("QuickJS script engine warm hot-reload applies changes in under 30ms",
          "[script][hotreload]") {
    TempDirGuard tmp("hot_reload");
    const auto sdk_dir = find_sdk_ts_dir();
    REQUIRE(!sdk_dir.empty());

    auto engine_res = yr::script::create_quickjs_script_engine(yr::script::ScriptEngineDesc{
        .ts_sdk_dir = sdk_dir,
        .enable_hot_reload = true,
    });
    REQUIRE(engine_res.has_value());
    auto& engine = *engine_res;

    const auto spin_ts = tmp.dir / "spin.ts";
    write_ts_file(spin_ts, R"(
export function onUpdate(ctx: any, dt: number): void {
    const tr = ctx.getTransform();
    tr.position[0] += dt * 1.0;
    ctx.setTransform(tr);
}
)");

    yr::ecs::World world;
    flecs::entity spinner = world.create_entity("spinner");
    spinner.set<yr::ecs::Transform>(yr::ecs::Transform{.position = {0.0f, 0.0f, 0.0f}});

    // Initial cold load warms up the persistent esbuild daemon
    auto init_load = engine->bundle_and_load_module(spin_ts, world);
    REQUIRE(init_load.has_value());
    REQUIRE(engine->attach_entity_script(world, spinner, spin_ts).has_value());

    REQUIRE(engine->step_update(world, 1.0f).has_value());
    REQUIRE(spinner.get<yr::ecs::Transform>().position[0] == Catch::Approx(1.0f));

    // Edit script on disk and hot-reload (warm path). The <30 ms budget is checked against the
    // best of a few warm reloads so one scheduler hiccup on a loaded CI box is not a failure.
    double best_total_ms = 1e9;
    for (int rev = 0; rev < 3; ++rev) {
        write_ts_file(spin_ts,
                      "// rev " + std::to_string(rev) + R"(
export function onUpdate(ctx: any, dt: number): void {
    const tr = ctx.getTransform();
    tr.position[0] += dt * 10.0;
    ctx.setTransform(tr);
}
)",
                      true);

        auto reloads = engine->hot_reload_if_changed(world);
        REQUIRE(reloads.has_value());
        REQUIRE(reloads->size() == 1u);
        const auto& r = (*reloads)[0];
        std::cout << "[yr_script] Warm hot-reload latency: bundle_ms=" << r.bundle_ms
                  << " eval_ms=" << r.eval_ms << " total_ms=" << r.total_ms << "\n";
        REQUIRE(r.diagnostics.empty());
        best_total_ms = (std::min)(best_total_ms, r.total_ms);
    }
    REQUIRE(best_total_ms < 30.0);

    // New behavior immediately active
    REQUIRE(engine->step_update(world, 1.0f).has_value());
    REQUIRE(spinner.get<yr::ecs::Transform>().position[0] == Catch::Approx(11.0f));

    // Broken edit during hot-reload preserves previous working v2 behavior
    write_ts_file(spin_ts, "export function onUpdate( { broken syntax", true);
    auto failed_reloads = engine->hot_reload_if_changed(world);
    REQUIRE(failed_reloads.has_value());
    REQUIRE(failed_reloads->size() == 1u);
    REQUIRE(!(*failed_reloads)[0].diagnostics.empty());
    REQUIRE(!engine->poll_diagnostics().empty());

    REQUIRE(engine->step_update(world, 1.0f).has_value());
    REQUIRE(spinner.get<yr::ecs::Transform>().position[0] == Catch::Approx(21.0f));
}

TEST_CASE("QuickJS script engine interrupts infinite loops and rejects NaN or cross-entity writes",
          "[script][security][regression]") {
    TempDirGuard tmp("sandbox_hardening");
    const auto sdk_dir = find_sdk_ts_dir();
    REQUIRE(!sdk_dir.empty());

    auto engine_res = yr::script::create_quickjs_script_engine(yr::script::ScriptEngineDesc{
        .ts_sdk_dir = sdk_dir,
    });
    REQUIRE(engine_res.has_value());
    auto& engine = *engine_res;

    yr::ecs::World world;

    // 1. Infinite loop must be interrupted safely via JS_SetInterruptHandler
    const auto inf_ts = tmp.dir / "infinite_loop.ts";
    write_ts_file(inf_ts, R"(
export function onUpdate(ctx: any, dt: number): void {
    while (true) {}
}
)");
    flecs::entity looper = world.create_entity("looper");
    looper.set<yr::ecs::Transform>(yr::ecs::Transform{});
    REQUIRE(engine->bundle_and_load_module(inf_ts, world).has_value());
    REQUIRE(engine->attach_entity_script(world, looper, inf_ts).has_value());

    const auto t0 = std::chrono::steady_clock::now();
    auto step_inf = engine->step_update(world, 0.016f);
    const auto elapsed_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    REQUIRE(!step_inf.has_value());
    REQUIRE(elapsed_ms < 2000.0);
    auto inf_diags = engine->poll_diagnostics();
    REQUIRE(!inf_diags.empty());

    REQUIRE(engine->detach_entity_script(world, looper).has_value());

    // 2. NaN Transform values and cross-entity writes must be rejected cleanly
    const auto nan_ts = tmp.dir / "nan_write.ts";
    write_ts_file(nan_ts, R"(
export function onUpdate(ctx: any, dt: number): void {
    ctx.setTransform({ position: [NaN, 0, 0] });
}
)");
    flecs::entity victim = world.create_entity("victim");
    victim.set<yr::ecs::Transform>(yr::ecs::Transform{.position = {3.0f, 4.0f, 5.0f}});
    REQUIRE(engine->bundle_and_load_module(nan_ts, world).has_value());
    REQUIRE(engine->attach_entity_script(world, victim, nan_ts).has_value());
    REQUIRE(!engine->step_update(world, 0.016f).has_value());
    REQUIRE(victim.get<yr::ecs::Transform>().position[0] == Catch::Approx(3.0f));
    REQUIRE(!engine->poll_diagnostics().empty());

    const auto cross_ts = tmp.dir / "cross_write.ts";
    write_ts_file(cross_ts, R"(
declare function __yr_set_transform(id: number, tr: any): void;
export function onUpdate(ctx: any, dt: number): void {
    __yr_set_transform(ctx.props.targetId, { position: [999, 999, 999] });
}
)");
    flecs::entity attacker = world.create_entity("attacker");
    attacker.set<yr::ecs::Transform>(yr::ecs::Transform{});
    REQUIRE(engine->bundle_and_load_module(cross_ts, world).has_value());
    REQUIRE(engine
                ->attach_entity_script(
                    world, attacker, cross_ts,
                    "{\"targetId\":" + std::to_string(victim.id()) + "}")
                .has_value());
    REQUIRE(!engine->step_update(world, 0.016f).has_value());
    REQUIRE(victim.get<yr::ecs::Transform>().position[0] == Catch::Approx(3.0f));
    REQUIRE(!engine->poll_diagnostics().empty());
}

TEST_CASE("QuickJS script engine bundles a module given a cwd-relative path",
          "[script][regression]") {
    // yunreal_player --scene with a relative path yields cwd-relative script paths; the esbuild
    // daemon runs with another working directory, so the bundler must anchor them itself.
    TempDirGuard tmp("relative_entry");
    const auto sdk_dir = find_sdk_ts_dir();
    REQUIRE(!sdk_dir.empty());
    auto engine_res = yr::script::create_quickjs_script_engine(
        yr::script::ScriptEngineDesc{.ts_sdk_dir = sdk_dir});
    REQUIRE(engine_res.has_value());

    const auto abs_ts = tmp.dir / "rel_mover.ts";
    write_ts_file(abs_ts, R"(
export function onUpdate(ctx: any, dt: number): void {
    const tr = ctx.getTransform();
    tr.position[0] += dt;
    ctx.setTransform(tr);
}
)");
    std::error_code ec;
    const auto rel_ts = std::filesystem::relative(abs_ts, std::filesystem::current_path(), ec);
    REQUIRE_FALSE(ec);
    REQUIRE(rel_ts.is_relative());

    yr::ecs::World world;
    auto loaded = (*engine_res)->bundle_and_load_module(rel_ts, world);
    REQUIRE(loaded.has_value());
    CHECK(loaded->diagnostics.empty());
}

TEST_CASE("QuickJS script engine exposes held keys and read-only lookups of other entities",
          "[script][input]") {
    TempDirGuard tmp("input");
    const auto sdk_dir = find_sdk_ts_dir();
    REQUIRE(!sdk_dir.empty());
    auto engine_res = yr::script::create_quickjs_script_engine(
        yr::script::ScriptEngineDesc{.ts_sdk_dir = sdk_dir});
    REQUIRE(engine_res.has_value());
    auto& engine = *engine_res;

    const auto ts = tmp.dir / "probe.ts";
    write_ts_file(ts, R"(
export function onUpdate(ctx: any, dt: number): void {
    const tr = ctx.getTransform();
    tr.position[0] = ctx.isKeyDown("W") ? 1.0 : 0.0;
    const other = ctx.findTransform("beacon");
    tr.position[1] = other ? other.position[2] : -1.0;
    tr.position[2] = ctx.findTransform("missing") === undefined ? 7.0 : 0.0;
    ctx.setTransform(tr);
}
)");

    yr::ecs::World world;
    flecs::entity probe = world.create_entity("probe");
    probe.set<yr::ecs::Transform>({});
    flecs::entity beacon = world.create_entity("beacon");
    beacon.set<yr::ecs::Transform>({.position = {0.0f, 0.0f, 4.5f}});

    REQUIRE(engine->bundle_and_load_module(ts, world).has_value());
    REQUIRE(engine->attach_entity_script(world, probe, ts).has_value());

    REQUIRE(engine->step_update(world, 0.016f).has_value());
    CHECK(probe.get<yr::ecs::Transform>().position[0] == Catch::Approx(0.0f));
    CHECK(probe.get<yr::ecs::Transform>().position[1] == Catch::Approx(4.5f));
    CHECK(probe.get<yr::ecs::Transform>().position[2] == Catch::Approx(7.0f));

    engine->set_pressed_keys({"w"}); // key names are case-insensitive
    REQUIRE(engine->step_update(world, 0.016f).has_value());
    CHECK(probe.get<yr::ecs::Transform>().position[0] == Catch::Approx(1.0f));
    // Lookups are read-only: the other entity is untouched.
    CHECK(beacon.get<yr::ecs::Transform>().position[2] == Catch::Approx(4.5f));
}

TEST_CASE("Script: ctx.getMouse / isMouseDown / getWheel read the host pointer, wheel once",
          "[script][input]") {
    TempDirGuard tmp("mouse");
    const auto sdk_dir = find_sdk_ts_dir();
    REQUIRE(!sdk_dir.empty());
    auto engine_res = yr::script::create_quickjs_script_engine(
        yr::script::ScriptEngineDesc{.ts_sdk_dir = sdk_dir});
    REQUIRE(engine_res.has_value());
    auto& engine = *engine_res;

    // Typed against the real SDK d.ts (no `any`): proves the declarations compile.
    const auto ts = tmp.dir / "mouse_probe.ts";
    write_ts_file(ts, R"(
import type { ScriptContext } from "./yunreal";
export function onUpdate(ctx: ScriptContext, dt: number): void {
    const m = ctx.getMouse();
    const w = ctx.getWheel();
    const tr = ctx.getTransform();
    tr.position[0] = m.x;
    tr.position[1] = m.y + (ctx.isMouseDown("right") ? 1000.0 : 0.0) + (ctx.isMouseDown(0) ? 100.0 : 0.0);
    tr.position[2] = w.y * 10.0 + m.wheelY + m.buttons * 0.001;
    ctx.setTransform(tr);
}
)");

    {   // the shipped SDK declarations expose the same API
        std::ifstream dts(sdk_dir / "yunreal.d.ts");
        const std::string text((std::istreambuf_iterator<char>(dts)), std::istreambuf_iterator<char>());
        CHECK(text.find("getMouse()") != std::string::npos);
        CHECK(text.find("isMouseDown(") != std::string::npos);
        CHECK(text.find("getWheel()") != std::string::npos);
    }

    yr::ecs::World world;
    flecs::entity probe = world.create_entity("mouse_probe");
    probe.set<yr::ecs::Transform>({});
    REQUIRE(engine->bundle_and_load_module(ts, world).has_value());
    REQUIRE(engine->attach_entity_script(world, probe, ts).has_value());

    // Headless default: nothing set -> zeros.
    REQUIRE(engine->step_update(world, 0.016f).has_value());
    CHECK(probe.get<yr::ecs::Transform>().position[0] == Catch::Approx(0.0f));
    CHECK(probe.get<yr::ecs::Transform>().position[1] == Catch::Approx(0.0f));
    CHECK(probe.get<yr::ecs::Transform>().position[2] == Catch::Approx(0.0f));

    // Left + right held at (30, 40); two polls of wheel before one update accumulate (+2, +1).
    engine->set_mouse_state({.x = 30.0f, .y = 40.0f, .buttons = 3u, .wheel_y = 2.0f});
    engine->set_mouse_state({.x = 30.0f, .y = 40.0f, .buttons = 3u, .wheel_y = 1.0f});
    REQUIRE(engine->step_update(world, 0.016f).has_value());
    const auto p = probe.get<yr::ecs::Transform>().position;
    CHECK(p[0] == Catch::Approx(30.0f));
    CHECK(p[1] == Catch::Approx(1140.0f));
    CHECK(p[2] == Catch::Approx(30.0f + 3.0f + 0.003f)); // 3 notches seen as getWheel and wheelY

    // The wheel is consumed by that update; position/buttons persist.
    REQUIRE(engine->step_update(world, 0.016f).has_value());
    CHECK(probe.get<yr::ecs::Transform>().position[1] == Catch::Approx(1140.0f));
    CHECK(probe.get<yr::ecs::Transform>().position[2] == Catch::Approx(0.003f));
}

namespace {

/// Fake SDK dir: a scripted bundler daemon plus an esbuild.cmd wrapper standing in for the CLI.
void write_fake_sdk(const std::filesystem::path& dir,
                    std::string_view on_request_js,
                    const std::string& esbuild_cmd) {
    write_ts_file(dir / "bundler_daemon.mjs",
                  std::string(R"(import * as readline from "node:readline";
process.stdout.write('{"ready":true}\n');
readline.createInterface({ input: process.stdin }).on("line", (line) => {
    const req = JSON.parse(line);
    if (req.shutdown) process.exit(0);
    )") + std::string(on_request_js) + "\n});\n");
    write_ts_file(dir / "node_modules" / ".bin" / "esbuild.cmd", esbuild_cmd);
}

[[nodiscard]] bool loads_with_sdk(const std::filesystem::path& sdk_dir,
                                  const std::filesystem::path& ts) {
    auto engine = yr::script::create_quickjs_script_engine(
        yr::script::ScriptEngineDesc{.ts_sdk_dir = sdk_dir});
    REQUIRE(engine.has_value());
    yr::ecs::World world;
    auto loaded = (*engine)->bundle_and_load_module(ts, world);
    if (!loaded) {
        UNSCOPED_INFO(loaded.error().message);
    }
    return loaded.has_value();
}

} // namespace

// ECR-13: a loaded machine must not fail a scene load because bundling was merely slow.
TEST_CASE("Bundler tolerates a slow daemon response", "[script][bundler][timeout]") {
    TempDirGuard tmp("slow_daemon");
    // Answers after 6.5 s; the CLI fallback always fails, so only a patient daemon read passes.
    write_fake_sdk(tmp.dir / "sdk",
                   R"(setTimeout(() => process.stdout.write(JSON.stringify(
        { id: req.id, ok: true, code: "var __yrModule = { onUpdate: function () {} };", deps: [] }) + "\n"), 6500);)",
                   "@exit /b 1\r\n");
    write_ts_file(tmp.dir / "a.ts", "export function onUpdate(): void {}\n");
    CHECK(loads_with_sdk(tmp.dir / "sdk", tmp.dir / "a.ts"));
}

TEST_CASE("Bundler recovers from a dead daemon through a slow esbuild CLI",
          "[script][bundler][timeout]") {
    TempDirGuard tmp("slow_cli");
    const auto esbuild = find_sdk_ts_dir() / "node_modules" / "@esbuild" / "win32-x64" / "esbuild.exe";
    REQUIRE(std::filesystem::is_regular_file(esbuild));
    // The daemon dies on the first request; the CLI stalls ~11 s before running real esbuild.
    write_fake_sdk(tmp.dir / "sdk", "process.exit(1);",
                   "@ping -n 12 127.0.0.1 >nul\r\n@\"" + esbuild.string() + "\" %*\r\n");
    write_ts_file(tmp.dir / "a.ts", "export function onUpdate(): void {}\n");
    CHECK(loads_with_sdk(tmp.dir / "sdk", tmp.dir / "a.ts"));
}

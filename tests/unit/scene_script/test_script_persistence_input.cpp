// ECR-U07/U02 script API: ctx.save / ctx.settings over a real UserStore (YR_USER_DATA_DIR temp
// dir), ctx.input over a host-fed InputActionSystem, ctx.quit / setQuitOnEscape, and the d.ts
// generator staying byte-identical to sdk/ts/yunreal.d.ts (D1).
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

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace fs = std::filesystem;
using namespace yr;

namespace {

struct TempDir {
    fs::path dir;
    explicit TempDir(std::string_view suffix) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = fs::temp_directory_path() / ("yr_script_pi_" + std::string(suffix) + "_" + std::to_string(stamp));
        fs::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

/// YR_USER_DATA_DIR -> a temp dir for the lifetime of the object.
struct UserDataDir : TempDir {
    UserDataDir() : TempDir("userdata") { SetEnvironmentVariableW(L"YR_USER_DATA_DIR", dir.c_str()); }
    ~UserDataDir() { SetEnvironmentVariableW(L"YR_USER_DATA_DIR", nullptr); }
};

std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void write_file(const fs::path& path, std::string_view content) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
}

fs::path find_sdk_ts_dir() {
    fs::path dir = fs::current_path();
    std::error_code ec;
    for (int depth = 0; depth < 12 && !dir.empty(); ++depth) {
        const auto candidate = dir / "sdk" / "ts";
        if (fs::is_regular_file(candidate / "node_modules" / ".bin" / "tsc.cmd", ec)) {
            return candidate;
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
    auto engine = script::create_quickjs_script_engine({.ts_sdk_dir = sdk_dir, .enable_hot_reload = false});
    REQUIRE(engine.has_value());
    return std::move(*engine);
}

platform::Event key(std::string name, bool down) {
    return {.type = down ? platform::EventType::KeyDown : platform::EventType::KeyUp, .key_name = std::move(name)};
}

constexpr std::string_view kSaveSettingsTs = R"(
import type { ScriptContext } from "./yunreal";
export function onUpdate(ctx: ScriptContext): void {
    let ok = 0;
    if (ctx.save.write("slot1", { hp: 3 }, { version: 1 })) ok |= 1;
    const v1 = ctx.save.read<{ hp: number }>("slot1");
    if (v1 !== undefined && v1.hp === 3) ok |= 2;
    let calls = 0;
    const v2 = ctx.save.read<{ hp: number; mp: number }>("slot1", {
        version: 2,
        migrate: (d, from) => { calls++; return { hp: (d as { hp: number }).hp, mp: from * 10 }; },
    });
    if (v2 !== undefined && v2.hp === 3 && v2.mp === 10 && calls === 1) ok |= 4;
    if (ctx.save.write("slot2", [1, 2], { version: 5 })) ok |= 8;
    try { ctx.save.read("slot2", { version: 4 }); } catch (e) { if (e instanceof RangeError) ok |= 16; }
    if (ctx.save.read("missing") === undefined) ok |= 32;
    if (!ctx.save.write("../evil", 1) && !ctx.save.write("CON", 1)) ok |= 64;
    if (ctx.settings.get("input.invert_y", false) === false) ok |= 128;
    if (ctx.settings.set("game.name", "hero") && ctx.settings.get("game.name", "") === "hero") ok |= 256;
    if (ctx.settings.get("game.name", 0) === 0) ok |= 512; // type mismatch -> fallback
    if (!ctx.settings.set("audio.master_volume", 2) && !ctx.settings.set("video.width", 10.5)) ok |= 1024;
    if (ctx.settings.set("audio.master_volume", 0.5) && ctx.settings.get("audio.master_volume", 1) === 0.5) ok |= 2048;
    if (!ctx.settings.set("input.bindings", { movement: 3 })) ok |= 4096;
    const tr = ctx.getTransform();
    tr.position = [ok, 0, 0];
    ctx.setTransform(tr);
}
)";

constexpr std::string_view kDefaultsTs = R"(
import type { ScriptContext } from "./yunreal";
export function onUpdate(ctx: ScriptContext): void {
    let ok = 0;
    ctx.input.define("movement", { jump: { bindings: ["key:space"] } });
    ctx.input.setContext("ui");
    if (!ctx.save.write("slot", { a: 1 })) ok |= 1;
    if (ctx.save.read("slot") === undefined) ok |= 2;
    if (ctx.settings.get("audio.master_volume", 7) === 7) ok |= 4;
    if (!ctx.settings.set("audio.master_volume", 0.5)) ok |= 8;
    if (!ctx.input.action("jump") && !ctx.input.actionPressed("jump")) ok |= 16;
    if (ctx.input.actionAxis("jump") === 0) ok |= 32;
    if (ctx.input.lastInputDevice() === "keyboard_mouse") ok |= 64;
    if (ctx.input.bindingsOf("jump").length === 0) ok |= 128;
    ctx.input.startRebind("movement", "jump");
    ctx.input.resetBindings();
    ctx.input.rumble(1, 1, 100);
    if (!ctx.input.isRebinding()) ok |= 256;
    const tr = ctx.getTransform();
    tr.position = [ok, 0, 0];
    ctx.setTransform(tr);
}
)";

constexpr std::string_view kInputTs = R"(
import type { ScriptContext } from "./yunreal";
let frame = 0;
export function onInit(ctx: ScriptContext): void {
    ctx.input.define("movement", {
        jump: { bindings: ["key:space", "pad:a"] },
        move_x: { kind: "axis", bindings: ["key:d", "-key:a"] },
        look_y: { kind: "delta", bindings: ["mouse:y"] },
    });
    ctx.input.define("ui", { confirm: { bindings: ["key:return"] } });
}
export function onUpdate(ctx: ScriptContext): void {
    frame++;
    const i = ctx.input;
    const tr = ctx.getTransform();
    tr.position = [(i.action("jump") ? 1 : 0) + (i.actionPressed("jump") ? 2 : 0), i.actionAxis("move_x"), i.actionAxis("look_y")];
    tr.scale = [i.lastInputDevice() === "gamepad" ? 1 : 0, i.isRebinding() ? 1 : 0, frame];
    ctx.setTransform(tr);
    if (frame === 2) {
        ctx.settings.set("input.invert_y", true);
        ctx.settings.set("input.mouse_sensitivity", 2);
    } else if (frame === 3) {
        i.startRebind("movement", "jump");
    } else if (frame === 5) {
        i.rumble(2, 0.5, 100);
        i.resetBindings();
        i.setContext("ui");
        ctx.setQuitOnEscape(false);
        ctx.quit();
    }
}
)";

} // namespace

TEST_CASE("Script: ctx.save and ctx.settings persist through the host UserStore",
          "[script][ecr-u07]") {
    UserDataDir user_data;
    TempDir tmp("save");
    auto store = platform::UserStore::open("ScriptSaveGame");
    REQUIRE(store.has_value());
    platform::InputActionSystem input;
    auto engine = make_engine();
    engine->set_host_services(&*store, &input);

    const auto ts = tmp.dir / "save.ts";
    write_file(ts, kSaveSettingsTs);
    ecs::World world;
    flecs::entity e = world.create_entity("saver");
    e.set<ecs::Transform>({});
    REQUIRE(engine->attach_entity_script(world, e, ts).has_value());
    REQUIRE(engine->step_update(world, 0.016f).has_value());
    CHECK(e.get<ecs::Transform>().position[0] == Catch::Approx(8191.0f)); // all 13 checks

    // The newer save was rejected without being touched; values are on disk for the next run.
    const fs::path slot2 = store->root() / "saves" / "slot2.sav.json";
    const std::string before = slurp(slot2);
    auto reread = store->read_save("slot2", 9);
    REQUIRE(reread.has_value());
    CHECK(reread->data_version == 5u);
    CHECK(slurp(slot2) == before);
    auto reopened = platform::UserStore::open("ScriptSaveGame");
    REQUIRE(reopened.has_value());
    CHECK(reopened->get_setting("game.name") == std::optional<std::string>("\"hero\""));
    CHECK(reopened->get_setting("audio.master_volume") == std::optional<std::string>("0.5"));
    CHECK_FALSE(fs::exists(store->root().parent_path() / "evil.sav.json"));
}

TEST_CASE("Script: save, settings and input fall back to defaults without host services",
          "[script][ecr-u07][ecr-u02]") {
    TempDir tmp("defaults");
    auto engine = make_engine();
    const auto ts = tmp.dir / "defaults.ts";
    write_file(ts, kDefaultsTs);
    ecs::World world;
    flecs::entity e = world.create_entity("plain");
    e.set<ecs::Transform>({});
    REQUIRE(engine->attach_entity_script(world, e, ts).has_value());
    REQUIRE(engine->step_update(world, 0.016f).has_value());
    CHECK(e.get<ecs::Transform>().position[0] == Catch::Approx(511.0f));
    CHECK(engine->quit_on_escape());
    CHECK_FALSE(engine->quit_requested());
    CHECK(engine->take_rumble_request().has_value()); // queued; a headless host just drains it
}

TEST_CASE("Script: ctx.input reads host-fed actions, rebinds persist and settings apply live",
          "[script][ecr-u02][ecr-u07]") {
    UserDataDir user_data;
    TempDir tmp("input");
    auto store = platform::UserStore::open("ScriptInputGame");
    REQUIRE(store.has_value());
    platform::InputActionSystem input;
    auto engine = make_engine();
    engine->set_host_services(&*store, &input);

    const auto ts = tmp.dir / "input.ts";
    write_file(ts, kInputTs);
    ecs::World world;
    flecs::entity e = world.create_entity("player");
    e.set<ecs::Transform>({});
    REQUIRE(engine->attach_entity_script(world, e, ts).has_value());
    REQUIRE(engine->step_on_init(world).has_value());
    auto step = [&] {
        REQUIRE(engine->step_update(world, 0.016f).has_value());
        return e.get<ecs::Transform>();
    };

    // Frame 1: jump goes down, A held, mouse moves 5 down.
    input.handle_event(key("space", true));
    input.handle_event(key("a", true));
    input.handle_event({.type = platform::EventType::MouseMove, .mouse_dy = 5.0f});
    auto t = step();
    CHECK(t.position[0] == Catch::Approx(3.0f)); // held + pressed
    CHECK(t.position[1] == Catch::Approx(-1.0f));
    CHECK(t.position[2] == Catch::Approx(5.0f));
    CHECK(t.scale[0] == Catch::Approx(0.0f)); // keyboard_mouse

    // Frame 2: edge and delta were consumed by end_step; the script turns on invert + 2x.
    t = step();
    CHECK(t.position[0] == Catch::Approx(1.0f));
    CHECK(t.position[2] == Catch::Approx(0.0f));
    CHECK(input.settings.invert_y);
    CHECK(input.settings.mouse_sensitivity == Catch::Approx(2.0f));

    // Frame 3: look applies the new settings; the script starts a rebind of jump.
    input.handle_event({.type = platform::EventType::MouseMove, .mouse_dy = 5.0f});
    t = step();
    CHECK(t.position[2] == Catch::Approx(-10.0f));
    CHECK(input.is_rebinding());

    // Frame 4: "e" is captured and saved; a pad press switches the last device.
    input.handle_event(key("e", true));
    input.handle_event({.type = platform::EventType::GamepadConnected, .gamepad_id = 1});
    input.handle_event({.type = platform::EventType::GamepadButtonDown, .gamepad_id = 1, .gamepad_button = 0});
    t = step();
    CHECK(t.scale[0] == Catch::Approx(1.0f));
    CHECK(t.scale[1] == Catch::Approx(0.0f));
    const auto jump = input.bindings_of("jump");
    CHECK(std::ranges::find(jump, "key:e") != jump.end());
    CHECK(std::ranges::find(jump, "key:space") == jump.end());
    const auto saved = store->get_setting("input.bindings");
    REQUIRE(saved.has_value());
    CHECK(saved->find("key:e") != std::string::npos);

    {   // Restart: a fresh InputActionSystem gets the stored settings and rebinds on attach.
        platform::InputActionSystem restarted;
        auto engine2 = make_engine();
        engine2->set_host_services(&*store, &restarted);
        CHECK(restarted.settings.invert_y);
        CHECK(restarted.settings.mouse_sensitivity == Catch::Approx(2.0f));
        CHECK(restarted.overrides_json().find("key:e") != std::string::npos);
        engine2->set_host_services(nullptr, nullptr);
    }

    // Frame 5: rumble (clamped), reset (persisted), context switch, quit controls.
    CHECK_FALSE(engine->quit_requested());
    CHECK(engine->quit_on_escape());
    step();
    const auto rumble = engine->take_rumble_request();
    REQUIRE(rumble.has_value());
    CHECK(rumble->low_freq == Catch::Approx(1.0f));
    CHECK(rumble->high_freq == Catch::Approx(0.5f));
    CHECK(rumble->duration_ms == 100u);
    CHECK_FALSE(engine->take_rumble_request().has_value());
    CHECK(store->get_setting("input.bindings") == std::optional<std::string>("{}"));
    CHECK(input.context() == "ui");
    CHECK(engine->quit_requested());
    CHECK_FALSE(engine->quit_on_escape());
    engine->set_host_services(nullptr, nullptr);
}

TEST_CASE("D1: generated SDK d.ts matches sdk/ts/yunreal.d.ts and types the new APIs",
          "[script][dts][ecr-u07][ecr-u02]") {
    TempDir tmp("dts");
    const auto sdk_dir = find_sdk_ts_dir();
    REQUIRE(!sdk_dir.empty());
    auto engine = make_engine();
    const auto dts = tmp.dir / "yunreal.d.ts";
    REQUIRE(engine->generate_sdk_dts(dts).has_value());

    auto strip_cr = [](std::string s) {
        std::erase(s, '\r'); // the checkout may use CRLF (core.autocrlf)
        return s;
    };
    const std::string generated = slurp(dts);
    CHECK(generated.find('\r') == std::string::npos);
    CHECK(generated == strip_cr(slurp(sdk_dir / "yunreal.d.ts")));
    for (const char* api : {"readonly save: ScriptSave", "readonly settings: ScriptSettings",
                            "readonly input: ScriptInput", "setQuitOnEscape(enabled: boolean)", "quit(): void",
                            "actionPressed(name: string)", "lastInputDevice(): InputDeviceKind", "migrate?:",
                            "readonly ui: ScriptUi", "toast(text: string"}) {
        INFO(api);
        CHECK(generated.find(api) != std::string::npos);
    }

    write_file(tmp.dir / "consumer.ts", R"(
import type { ScriptContext, InputActionDef } from "./yunreal";
interface Progress { level: number; coins: number }
export function onInit(ctx: ScriptContext): void {
    const jump: InputActionDef = { bindings: ["key:space", "pad:a"] };
    ctx.input.define("movement", { jump, move_x: { kind: "axis", bindings: ["key:d", "-key:a"] } });
    ctx.input.setContext("movement");
    const p = ctx.save.read<Progress>("slot1", {
        version: 2,
        migrate: (d: unknown, from: number): Progress => ({ level: from, coins: (d as { coins: number }).coins }),
    });
    const ok: boolean = ctx.save.write("slot1", p ?? { level: 1, coins: 0 }, { version: 2 });
    const sens: number = ctx.settings.get("input.mouse_sensitivity", 1);
    const set: boolean = ctx.settings.set("audio.master_volume", 0.8);
    ctx.setQuitOnEscape(!ok || !set || sens < 0);
}
export function onUpdate(ctx: ScriptContext, dt: number): void {
    const i = ctx.input;
    const device: "keyboard_mouse" | "gamepad" = i.lastInputDevice();
    const x: number = i.actionAxis("move_x") * dt;
    if (i.actionPressed("jump") && i.action("jump") && device === "gamepad") i.rumble(0.5, 0.5, 80);
    const prompts: string[] = i.bindingsOf("jump");
    if (!i.isRebinding() && prompts.length === 0 && x > 0) i.startRebind("movement", "jump", "key:space");
    if (x < -100) { i.resetBindings(); ctx.quit(); }
}
)");
    write_file(tmp.dir / "tsconfig.json", R"({
        "compilerOptions": { "target": "ES2023", "module": "ESNext", "moduleResolution": "bundler",
                             "strict": true, "noEmit": true, "skipLibCheck": false },
        "include": ["./*.ts", "./*.d.ts"]
    })");
    const auto tsc_cmd = sdk_dir / "node_modules" / ".bin" / "tsc.cmd";
    const std::string cmd = "cmd /c \"\"" + tsc_cmd.string() + "\" -p \"" + (tmp.dir / "tsconfig.json").string() +
                            "\" --noEmit\"";
    CHECK(std::system(cmd.c_str()) == 0);
}

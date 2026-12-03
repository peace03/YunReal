// ECR-U01 ctx.ui command queue (limits, coalescing, toast clamping) and ECR-U08 hold <-> toggle
// input latches, accessibility setting ranges and input.toggle_actions persistence.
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
using namespace yr::platform;

namespace {

struct TempDir {
    fs::path dir;
    explicit TempDir(std::string_view tag) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = fs::temp_directory_path() / ("yr_script_ui_" + std::string(tag) + "_" + std::to_string(stamp));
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
        const fs::path parent = dir.parent_path();
        if (parent == dir) break;
        dir = parent;
    }
    return {};
}

std::unique_ptr<script::IScriptEngine> make_engine() {
    auto engine = script::create_quickjs_script_engine({.ts_sdk_dir = find_sdk_ts_dir(), .enable_hot_reload = false});
    REQUIRE(engine.has_value());
    return std::move(*engine);
}

// Frame 1: bit per check. Frame 2: clear, then count how many toasts fit in the queue.
constexpr std::string_view kUiTs = R"(
import type { ScriptContext } from "./yunreal";
let frame = 0;
export function onUpdate(ctx: ScriptContext, dt: number): void {
    frame++;
    let ok = 0;
    let fit = 0;
    if (frame === 1) {
        if (ctx.ui.draw("hud", { type: "text", text: "one" })) ok |= 1;
        if (ctx.ui.draw("hud", { type: "text", text: "two" })) ok |= 2; // coalesced with the first
        if (!ctx.ui.draw("", { type: "panel" })) ok |= 4;
        if (!ctx.ui.draw("x".repeat(65), { type: "panel" })) ok |= 8;
        if (ctx.ui.toast("hi", { seconds: 100 })) ok |= 16;
        if (!ctx.ui.toast("")) ok |= 32;
        if (!ctx.ui.toast("y".repeat(513))) ok |= 64;
        if (ctx.ui.toast("lo", { seconds: 0 })) ok |= 128;
        ctx.ui.remove("gone");
    } else {
        ctx.ui.draw("dropped", { type: "panel" });
        ctx.ui.clear();
        for (let i = 0; i < 300; i++) if (ctx.ui.toast("t")) fit++;
    }
    const tr = ctx.getTransform();
    tr.position = [ok, fit, frame];
    ctx.setTransform(tr);
}
)";

Event key(std::string name, bool down) {
    return Event{.type = down ? EventType::KeyDown : EventType::KeyUp, .key_name = std::move(name)};
}
Event pad_button(GamepadButton b, bool down, u32 id = 1) {
    return Event{.type = down ? EventType::GamepadButtonDown : EventType::GamepadButtonUp,
                 .gamepad_id = id,
                 .gamepad_button = static_cast<u8>(b)};
}

InputActionSystem toggle_system() {
    InputActionSystem in;
    in.define("movement", {
        {.name = "crouch", .kind = ActionKind::Button, .bindings = {"key:c", "pad:b"}},
        {.name = "jump", .kind = ActionKind::Button, .bindings = {"key:space"}},
    });
    in.define("ui", {{.name = "confirm", .kind = ActionKind::Button, .bindings = {"key:return"}}});
    in.set_context("movement");
    in.handle_event(Event{.type = EventType::GamepadConnected, .gamepad_id = 1});
    in.set_toggle_actions({"crouch"});
    return in;
}

/// Press (and optionally release) `name`, then end the step.
void tap(InputActionSystem& in, const char* name, bool release = true) {
    in.handle_event(key(name, true));
    if (release) in.handle_event(key(name, false));
    in.end_step();
}

} // namespace

TEST_CASE("Script: ctx.ui queues draw/remove/clear/toast within limits", "[script][ui][ecr-u01]") {
    TempDir tmp("queue");
    write_file(tmp.dir / "ui.ts", kUiTs);
    auto engine = make_engine();
    ecs::World world;
    flecs::entity e = world.create_entity("hud");
    e.set<ecs::Transform>({});
    REQUIRE(engine->attach_entity_script(world, e, tmp.dir / "ui.ts").has_value());

    REQUIRE(engine->step_update(world, 0.016f).has_value());
    CHECK(e.get<ecs::Transform>().position[0] == Catch::Approx(255.0f));
    auto cmds = engine->take_ui_commands();
    REQUIRE(cmds.size() == 4u); // hud (coalesced), two toasts, remove
    using Kind = script::ScriptUiCommand::Kind;
    CHECK(cmds[0].kind == Kind::Draw);
    CHECK(cmds[0].id == "hud");
    CHECK(cmds[0].json.find("\"two\"") != std::string::npos);
    CHECK(cmds[1].kind == Kind::Toast);
    CHECK(cmds[1].json == "hi");
    CHECK(cmds[1].seconds == Catch::Approx(30.0f)); // clamped
    CHECK(cmds[2].seconds == Catch::Approx(0.5f));
    CHECK(cmds[3].kind == Kind::Remove);
    CHECK(cmds[3].id == "gone");
    CHECK(engine->take_ui_commands().empty()); // drained

    REQUIRE(engine->step_update(world, 0.016f).has_value());
    CHECK(e.get<ecs::Transform>().position[1] == Catch::Approx(255.0f)); // 256 slots, the clear takes one
    cmds = engine->take_ui_commands();
    REQUIRE(cmds.size() == 256u);
    CHECK(cmds[0].kind == Kind::Clear); // the earlier draw was discarded by the clear
}

TEST_CASE("Input: toggle actions latch per press and clear on context, settings and focus loss",
          "[input_actions][toggle][ecr-u08]") {
    SECTION("keyboard: each press flips, release is ignored; hold actions stay hold") {
        auto in = toggle_system();
        tap(in, "c");
        CHECK(in.action("crouch"));
        CHECK(in.latched("crouch"));
        in.handle_event(key("c", true));
        CHECK_FALSE(in.action("crouch")); // second press turns it off while still held
        in.handle_event(key("c", false));
        CHECK_FALSE(in.action("crouch"));
        in.end_step();
        in.handle_event(key("space", true));
        CHECK(in.action("jump"));
        in.handle_event(key("space", false));
        CHECK_FALSE(in.action("jump"));
    }
    SECTION("gamepad press latches; a disconnect releases it") {
        auto in = toggle_system();
        in.handle_event(pad_button(GamepadButton::East, true));
        in.handle_event(pad_button(GamepadButton::East, false));
        CHECK(in.action("crouch"));
        in.handle_event(Event{.type = EventType::GamepadDisconnected, .gamepad_id = 1});
        CHECK_FALSE(in.action("crouch"));
    }
    SECTION("context switch clears the latch") {
        auto in = toggle_system();
        tap(in, "c");
        REQUIRE(in.action("crouch"));
        in.set_context("ui");
        in.set_context("movement");
        CHECK_FALSE(in.action("crouch"));
    }
    SECTION("settings change: dropping the action from toggle_actions releases it") {
        auto in = toggle_system();
        tap(in, "c");
        REQUIRE(in.action("crouch"));
        in.set_toggle_actions({});
        CHECK_FALSE(in.action("crouch"));
        in.handle_event(key("c", true));
        CHECK(in.action("crouch")); // back to hold
        in.handle_event(key("c", false));
        CHECK_FALSE(in.action("crouch"));
    }
    SECTION("focus loss clears the latch") {
        auto in = toggle_system();
        tap(in, "c");
        REQUIRE(in.action("crouch"));
        in.handle_event(Event{.type = EventType::FocusLost});
        CHECK_FALSE(in.action("crouch"));
    }
}

TEST_CASE("Settings: accessibility and display keys are range-checked", "[script][settings][ecr-u08]") {
    using script::is_valid_setting;
    CHECK(is_valid_setting("video.window_mode", R"("borderless")"));
    CHECK_FALSE(is_valid_setting("video.window_mode", R"("maximized")"));
    CHECK(is_valid_setting("video.vsync", "false"));
    CHECK_FALSE(is_valid_setting("video.vsync", "1"));
    CHECK(is_valid_setting("video.max_fps", "0"));
    CHECK(is_valid_setting("video.max_fps", "144"));
    CHECK_FALSE(is_valid_setting("video.max_fps", "20"));
    CHECK_FALSE(is_valid_setting("video.max_fps", "361"));
    CHECK_FALSE(is_valid_setting("video.max_fps", "60.5"));
    CHECK(is_valid_setting("ui.scale", "0.5"));
    CHECK(is_valid_setting("ui.scale", "2"));
    CHECK_FALSE(is_valid_setting("ui.scale", "2.5"));
    CHECK(is_valid_setting("accessibility.color_filter", R"("tritanopia")"));
    CHECK_FALSE(is_valid_setting("accessibility.color_filter", R"("mono")"));
    CHECK(is_valid_setting("accessibility.color_filter_mode", R"("correct")"));
    CHECK_FALSE(is_valid_setting("accessibility.color_filter_strength", "1.5"));
    CHECK(is_valid_setting("accessibility.motion_blur", "false"));
    CHECK(is_valid_setting("subtitle.size", "48"));
    CHECK_FALSE(is_valid_setting("subtitle.size", "8"));
    CHECK_FALSE(is_valid_setting("subtitle.background_opacity", "-0.1"));
    CHECK(is_valid_setting("input.toggle_actions", R"(["crouch","aim"])"));
    CHECK_FALSE(is_valid_setting("input.toggle_actions", R"([""])"));
    CHECK_FALSE(is_valid_setting("input.toggle_actions", R"("crouch")"));
    CHECK(is_valid_setting("video.preset", R"("high")")); // stored only (D4)
}

TEST_CASE("Settings: input.toggle_actions persists and applies on host attach", "[script][settings][toggle][ecr-u08]") {
    UserDataDir user_data;
    {
        auto store = UserStore::open("ToggleGame");
        REQUIRE(store.has_value());
        REQUIRE(store->set_setting("input.toggle_actions", R"(["crouch"])").has_value());
    }
    auto store = UserStore::open("ToggleGame"); // a restarted game
    REQUIRE(store.has_value());
    auto in = toggle_system();
    in.set_toggle_actions({});
    auto engine = make_engine();
    engine->set_host_services(&*store, &in);
    REQUIRE(in.settings.toggle_actions.size() == 1u);
    CHECK(in.settings.toggle_actions[0] == "crouch");
    tap(in, "c");
    CHECK(in.action("crouch"));

    // Emptied or invalid (= deleted) setting: the old list is dropped and the latch released.
    REQUIRE(store->set_setting("input.toggle_actions", "[]").has_value());
    engine->set_host_services(&*store, &in);
    CHECK(in.settings.toggle_actions.empty());
    CHECK_FALSE(in.action("crouch"));
    REQUIRE(store->set_setting("input.toggle_actions", R"(["crouch"])").has_value());
    engine->set_host_services(&*store, &in);
    REQUIRE(in.settings.toggle_actions.size() == 1u);
    REQUIRE(store->set_setting("input.toggle_actions", "7").has_value());
    engine->set_host_services(&*store, &in);
    CHECK(in.settings.toggle_actions.empty());
    engine->set_host_services(nullptr, nullptr);
}

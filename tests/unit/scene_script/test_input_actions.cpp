#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/platform/input_actions.hpp"
#include "yunreal/platform/user_store.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <chrono>
#include <cmath>
#include <filesystem>

using Catch::Approx;
using namespace yr;
using namespace yr::platform;

namespace {

Event key(std::string name, bool down) {
    return Event{.type = down ? EventType::KeyDown : EventType::KeyUp, .key_name = std::move(name)};
}
Event mouse_move(f32 dx, f32 dy) {
    return Event{.type = EventType::MouseMove, .mouse_dx = dx, .mouse_dy = dy};
}
Event pad_button(GamepadButton b, bool down, u32 id = 1) {
    return Event{.type = down ? EventType::GamepadButtonDown : EventType::GamepadButtonUp,
                 .gamepad_id = id,
                 .gamepad_button = static_cast<u8>(b)};
}
Event pad_axis(GamepadAxis a, f32 v, u32 id = 1) {
    return Event{.type = EventType::GamepadAxis, .gamepad_id = id, .gamepad_axis = static_cast<u8>(a), .gamepad_value = v};
}

/// `overrides` are loaded BEFORE the default define(), like a restarted game would.
InputActionSystem movement_system(std::string_view overrides = {}) {
    InputActionSystem in;
    if (!overrides.empty()) REQUIRE(in.load_overrides_json(overrides).has_value());
    in.define("movement", {
        {.name = "jump", .kind = ActionKind::Button, .bindings = {"key:space", "pad:a"}},
        {.name = "sprint", .kind = ActionKind::Button, .bindings = {"key:shift", "pad:lefttrigger"}},
        {.name = "interact", .kind = ActionKind::Button, .bindings = {"key:e", "pad:x"}},
        {.name = "move_x", .kind = ActionKind::Axis, .bindings = {"-key:a", "key:d", "pad:leftx"}},
        {.name = "look_x", .kind = ActionKind::Delta, .bindings = {"mouse:x", "pad:rightx"}},
        {.name = "look_y", .kind = ActionKind::Delta, .bindings = {"mouse:y", "pad:righty"}},
    });
    in.set_context("movement");
    in.handle_event(Event{.type = EventType::GamepadConnected, .gamepad_id = 1});
    return in;
}

} // namespace

TEST_CASE("Input I1: normalization, stick deadzone, curve, triggers", "[input_actions]") {
    const InputSettings s;
    CHECK(normalize_gamepad_axis(-32768) == -1.0f);
    CHECK(normalize_gamepad_axis(32767) == 1.0f);
    CHECK(normalize_gamepad_axis(0) == 0.0f);

    CHECK(apply_stick_deadzone({0.15f, 0.0f}, s) == Vec2(0.0f));
    CHECK(apply_stick_deadzone({0.1f, 0.1f}, s) == Vec2(0.0f)); // circular: |v| = 0.141
    CHECK(apply_stick_deadzone({0.95f, 0.0f}, s).x == Approx(1.0f));
    CHECK(apply_stick_deadzone({1.0f, 0.0f}, s).x == Approx(1.0f));
    CHECK(apply_stick_deadzone({0.55f, 0.0f}, s).x == Approx(std::pow(0.5f, 1.5f)));
    const Vec2 diag = apply_stick_deadzone({0.7071f, -0.7071f}, s);
    CHECK(diag.x == Approx(0.7071f).margin(1e-3));
    CHECK(diag.y == Approx(-0.7071f).margin(1e-3));
    CHECK(apply_stick_deadzone({-1.0f, -1.0f}, s).x == Approx(-0.7071f).margin(1e-3)); // clamped to unit

    CHECK(apply_trigger_deadzone(0.05f, s) == 0.0f);
    CHECK(apply_trigger_deadzone(1.0f, s) == Approx(1.0f));
    CHECK(apply_trigger_deadzone(0.525f, s) == Approx(0.5f));

    // Trigger as a button: press 0.5, release 0.4 (after the deadzone).
    InputActionSystem in = movement_system();
    in.handle_event(pad_axis(GamepadAxis::LeftTrigger, 0.5f)); // 0.474 < 0.5
    CHECK_FALSE(in.action("sprint"));
    in.handle_event(pad_axis(GamepadAxis::LeftTrigger, 0.6f));
    CHECK(in.action("sprint"));
    in.handle_event(pad_axis(GamepadAxis::LeftTrigger, 0.45f)); // 0.421 >= 0.4 keeps it held
    CHECK(in.action("sprint"));
    in.handle_event(pad_axis(GamepadAxis::LeftTrigger, 0.4f)); // 0.368 releases
    CHECK_FALSE(in.action("sprint"));

    in.handle_event(pad_axis(GamepadAxis::LeftX, -1.0f));
    CHECK(in.action_axis("move_x") == Approx(-1.0f));
    in.handle_event(pad_axis(GamepadAxis::LeftX, 0.1f));
    CHECK(in.action_axis("move_x") == 0.0f);
}

TEST_CASE("Input I2: last device switching", "[input_actions]") {
    InputActionSystem in = movement_system();
    in.handle_event(Event{.type = EventType::GamepadConnected, .gamepad_id = 1});
    CHECK(in.last_device() == InputDevice::KeyboardMouse);
    in.handle_event(pad_axis(GamepadAxis::RightX, 0.1f)); // drift inside the deadzone
    CHECK(in.last_device() == InputDevice::KeyboardMouse);
    in.handle_event(pad_button(GamepadButton::South, true));
    CHECK(in.last_device() == InputDevice::Gamepad);
    in.handle_event(mouse_move(1.0f, 0.5f)); // jitter under 2 px
    CHECK(in.last_device() == InputDevice::Gamepad);
    in.handle_event(mouse_move(3.0f, 0.0f));
    CHECK(in.last_device() == InputDevice::KeyboardMouse);
    in.handle_event(pad_axis(GamepadAxis::LeftX, 0.8f));
    CHECK(in.last_device() == InputDevice::Gamepad);
    in.handle_event(key("w", true));
    CHECK(in.last_device() == InputDevice::KeyboardMouse);
    in.handle_event(Event{.type = EventType::MouseWheel, .wheel_y = 1.0f});
    CHECK(in.last_device() == InputDevice::KeyboardMouse);

    in.handle_event(pad_axis(GamepadAxis::LeftTrigger, 1.0f));
    CHECK(in.last_device() == InputDevice::Gamepad);
    CHECK(in.action("jump"));
    CHECK(in.action("sprint"));
    in.handle_event(Event{.type = EventType::GamepadDisconnected, .gamepad_id = 1});
    CHECK_FALSE(in.action("jump"));   // no stuck button
    CHECK_FALSE(in.action("sprint")); // no stuck trigger
    CHECK(in.action_axis("move_x") == 0.0f);
    CHECK(in.last_device() == InputDevice::KeyboardMouse);
}

TEST_CASE("Input I3: edges and deltas are consumed once per step", "[input_actions]") {
    InputActionSystem in = movement_system();
    in.handle_event(key("space", true));
    CHECK(in.action_pressed("jump"));
    CHECK(in.action("jump"));
    in.end_step(); // step 1 of a two-step frame
    CHECK_FALSE(in.action_pressed("jump"));
    CHECK(in.action("jump"));
    in.handle_event(key("space", true)); // OS key repeat is not a new press
    CHECK_FALSE(in.action_pressed("jump"));

    // Frame with zero steps: mouse motion accumulates until the next step.
    in.handle_event(mouse_move(5.0f, 1.0f));
    in.handle_event(mouse_move(5.0f, 1.0f));
    CHECK(in.action_axis("look_x") == Approx(10.0f));
    CHECK(in.action_axis("look_y") == Approx(2.0f));
    in.end_step();
    CHECK(in.action_axis("look_x") == 0.0f); // second step sees nothing

    // Tap inside one frame: the press is still observed by the next step.
    in.handle_event(key("e", true));
    in.handle_event(key("e", false));
    CHECK(in.action_pressed("interact"));
    CHECK_FALSE(in.action("interact"));
    in.end_step();
    CHECK_FALSE(in.action_pressed("interact"));

    // Shift binding matches either physical shift.
    in.handle_event(key("left shift", true));
    in.handle_event(key("right shift", true));
    in.handle_event(key("left shift", false));
    CHECK(in.action("sprint"));
    in.handle_event(key("right shift", false));
    CHECK_FALSE(in.action("sprint"));

    in.handle_event(key("a", true));
    CHECK(in.action_axis("move_x") == Approx(-1.0f));
    in.handle_event(key("d", true));
    CHECK(in.action_axis("move_x") == 0.0f);
}

TEST_CASE("Input I4: one active context, held buttons need a re-press", "[input_actions]") {
    InputActionSystem in = movement_system();
    in.define("ui", {{.name = "confirm", .kind = ActionKind::Button, .bindings = {"key:space", "pad:a"}}});
    CHECK(in.context() == "movement");
    in.handle_event(key("space", true));
    CHECK(in.action("jump"));
    CHECK_FALSE(in.action("confirm")); // inactive context

    in.set_context("ui");
    CHECK_FALSE(in.action("jump"));
    CHECK_FALSE(in.action("confirm"));         // still held from movement
    CHECK_FALSE(in.action_pressed("confirm"));
    in.handle_event(key("space", false));
    in.handle_event(key("space", true));
    CHECK(in.action("confirm"));
    CHECK(in.action_pressed("confirm"));

    // define() again with identical content (hot reload) changes nothing.
    in.define("ui", {{.name = "confirm", .kind = ActionKind::Button, .bindings = {"key:space", "pad:a"}}});
    CHECK(in.action("confirm"));
}

TEST_CASE("Input I5: rebinding survives a restart and beats default define", "[input_actions]") {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("yr_input_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(dir);
    SetEnvironmentVariableW(L"YR_USER_DATA_DIR", dir.c_str());
    {
        InputActionSystem in = movement_system();
        auto store = UserStore::open("RebindGame");
        REQUIRE(store.has_value());

        in.start_rebind("movement", "jump");
        CHECK(in.is_rebinding());
        in.handle_event(key("escape", true));
        CHECK_FALSE(in.is_rebinding());
        auto cancelled = in.take_rebind_result();
        REQUIRE(cancelled.has_value());
        CHECK(cancelled->cancelled);
        CHECK(in.bindings_of("jump") == std::vector<std::string>{"key:space", "pad:a"});
        in.handle_event(key("escape", false));

        in.start_rebind("movement", "jump");
        in.handle_event(key("e", true));
        CHECK_FALSE(in.is_rebinding());
        CHECK_FALSE(in.action("jump"));          // the capturing press is swallowed
        CHECK_FALSE(in.action_pressed("jump"));
        CHECK_FALSE(in.action_pressed("interact"));
        const auto result = in.take_rebind_result();
        REQUIRE(result.has_value());
        CHECK(result->binding == "key:e");
        CHECK(result->conflicts == std::vector<std::string>{"interact"}); // reported, not resolved
        CHECK(in.bindings_of("jump") == std::vector<std::string>{"pad:a", "key:e"});
        CHECK(in.bindings_of("interact") == std::vector<std::string>{"key:e", "pad:x"});

        // Pad rebind with an explicit target keeps the keyboard binding.
        in.start_rebind("movement", "move_x", "pad:leftx");
        in.handle_event(pad_axis(GamepadAxis::RightX, 0.9f));
        CHECK(in.bindings_of("move_x") == std::vector<std::string>{"-key:a", "key:d", "pad:rightx+"});

        REQUIRE(store->set_setting("input.bindings", in.overrides_json()).has_value());
    }
    {
        auto store = UserStore::open("RebindGame");
        REQUIRE(store.has_value());
        const auto saved = store->get_setting("input.bindings");
        REQUIRE(saved.has_value());
        InputActionSystem in = movement_system(*saved);
        CHECK(in.bindings_of("jump") == std::vector<std::string>{"pad:a", "key:e"});
        in.handle_event(key("space", true));
        CHECK_FALSE(in.action("jump"));
        in.handle_event(key("e", true));
        CHECK(in.action("jump"));
        CHECK(in.action("interact"));

        in.reset_bindings();
        CHECK(in.bindings_of("jump") == std::vector<std::string>{"key:space", "pad:a"});
        CHECK_FALSE(in.load_overrides_json("{oops").has_value());
    }
    SetEnvironmentVariableW(L"YR_USER_DATA_DIR", nullptr);
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Input I6: sensitivity and invert-Y only affect look actions", "[input_actions]") {
    InputActionSystem in = movement_system();
    in.settings.mouse_sensitivity = 2.0f;
    in.settings.gamepad_sensitivity = 0.5f;
    in.settings.invert_y = true;
    const Event move = mouse_move(3.0f, 4.0f);
    in.handle_event(move);
    CHECK(in.action_axis("look_x") == Approx(6.0f));
    CHECK(in.action_axis("look_y") == Approx(-8.0f));
    CHECK(move.mouse_dx == 3.0f); // raw event (ctx.getMouse) is untouched
    CHECK(move.mouse_dy == 4.0f);
    in.end_step();

    in.handle_event(pad_axis(GamepadAxis::RightX, 1.0f));
    const f32 per_step = in.settings.stick_look_speed * in.settings.step_dt * 0.5f;
    CHECK(in.action_axis("look_x") == Approx(per_step));
    in.end_step();
    CHECK(in.action_axis("look_x") == Approx(per_step)); // sticks are continuous, every step
    in.handle_event(pad_axis(GamepadAxis::RightX, 0.0f));
    in.handle_event(pad_axis(GamepadAxis::RightY, 1.0f));
    CHECK(in.action_axis("look_y") == Approx(-per_step));

    in.handle_event(key("d", true));
    CHECK(in.action_axis("move_x") == Approx(1.0f)); // movement axis ignores sensitivity/invert
}

TEST_CASE("Input I2b: disconnect clears every pad state and late events cannot resurrect it", "[input_actions]") {
    InputActionSystem in = movement_system();
    in.handle_event(pad_button(GamepadButton::South, true));
    in.handle_event(pad_axis(GamepadAxis::LeftTrigger, 1.0f));
    in.handle_event(pad_axis(GamepadAxis::LeftX, 1.0f));
    in.handle_event(pad_axis(GamepadAxis::RightX, 1.0f));
    REQUIRE(in.action_pressed("jump"));
    REQUIRE(in.action("sprint"));
    REQUIRE(in.action_axis("move_x") == Approx(1.0f));

    in.handle_event(Event{.type = EventType::GamepadDisconnected, .gamepad_id = 1});
    CHECK_FALSE(in.action("jump"));
    CHECK_FALSE(in.action_pressed("jump")); // edge from the removed pad is dropped too
    CHECK_FALSE(in.action("sprint"));
    CHECK(in.action_axis("move_x") == 0.0f);
    CHECK(in.action_axis("look_x") == 0.0f);
    CHECK(in.last_device() == InputDevice::KeyboardMouse);

    // Late events after removal (or from a pad never connected) are ignored.
    in.handle_event(pad_axis(GamepadAxis::LeftX, 1.0f));
    in.handle_event(pad_axis(GamepadAxis::LeftTrigger, 1.0f));
    in.handle_event(pad_button(GamepadButton::South, true));
    in.handle_event(pad_button(GamepadButton::East, true, 7));
    CHECK_FALSE(in.action("jump"));
    CHECK_FALSE(in.action_pressed("jump"));
    CHECK_FALSE(in.action("sprint"));
    CHECK(in.action_axis("move_x") == 0.0f);
    CHECK(in.last_device() == InputDevice::KeyboardMouse);

    // Reconnecting starts from a clean pad: no stale axes or held buttons.
    in.handle_event(Event{.type = EventType::GamepadConnected, .gamepad_id = 1});
    CHECK(in.action_axis("move_x") == 0.0f);
    CHECK_FALSE(in.action("sprint"));
    in.handle_event(pad_button(GamepadButton::South, false)); // stray release is harmless
    in.handle_event(pad_button(GamepadButton::South, true));
    CHECK(in.action_pressed("jump"));
    CHECK(in.last_device() == InputDevice::Gamepad);
}

TEST_CASE("Input context stack: UI > cutscene > vehicle > movement", "[input_actions][context_stack]") {
    InputActionSystem in = movement_system();
    in.define("vehicle", {{.name = "boost", .bindings = {"key:space"}}});
    in.define("ui", {{.name = "accept", .bindings = {"key:space", "pad:a"}}});
    in.set_context("movement");

    in.push_context("vehicle", input_priority::kVehicle);
    in.handle_event(key("space", true));
    CHECK(in.action_pressed("boost"));
    CHECK_FALSE(in.action("jump")); // the shared binding is consumed by the higher layer
    in.handle_event(key("d", true));
    CHECK(in.action_axis("move_x") == 1.0f); // unclaimed bindings fall through
    in.handle_event(key("space", false));
    in.handle_event(key("d", false));
    in.end_step();

    in.push_context("ui", input_priority::kUi, true);
    CHECK(in.context_stack() == std::vector<std::string>{"ui", "vehicle", "movement"});
    in.handle_event(key("space", true));
    CHECK(in.action_pressed("accept"));
    CHECK_FALSE(in.action("boost"));
    in.handle_event(key("d", true));
    CHECK(in.action_axis("move_x") == 0.0f); // a modal layer blocks everything below
    in.pop_context("ui");
    CHECK_FALSE(in.action("boost"));        // held across the switch: release first
    CHECK(in.action_axis("move_x") == 0.0f);
    in.handle_event(key("space", false));
    in.handle_event(key("space", true));
    CHECK(in.action_pressed("boost"));
}

TEST_CASE("Input triggers: tap, hold, double tap, chord", "[input_actions][context_stack]") {
    InputActionSystem in;
    in.settings.step_dt = 0.1f;
    in.define("movement", {
        {.name = "tap", .bindings = {"key:t"}, .trigger = Trigger::Tap},
        {.name = "hold", .bindings = {"key:h"}, .trigger = Trigger::Hold, .trigger_s = 0.3f},
        {.name = "double", .bindings = {"key:g"}, .trigger = Trigger::DoubleTap},
        {.name = "chord", .bindings = {"key:ctrl&key:s"}},
    });
    const auto steps = [&](int n) { for (int i = 0; i < n; ++i) in.end_step(); };
    const auto tap = [&](const char* k) { in.handle_event(key(k, true)); in.handle_event(key(k, false)); };

    tap("t");
    in.end_step();
    CHECK(in.action_pressed("tap"));
    in.end_step();
    CHECK_FALSE(in.action_pressed("tap"));
    in.handle_event(key("t", true));
    steps(5);
    in.handle_event(key("t", false));
    in.end_step();
    CHECK_FALSE(in.action_pressed("tap")); // held too long

    CHECK(in.hold_progress("hold") == 0.0f);
    in.handle_event(key("h", true));
    steps(2);
    CHECK_FALSE(in.action("hold"));
    CHECK(in.hold_progress("hold") > 0.5f); // Phase I-4
    CHECK(in.hold_progress("hold") < 0.8f);
    CHECK(in.hold_progress("tap") == 0.0f);
    CHECK(in.hold_progress("nothing") == 0.0f);
    in.end_step();
    CHECK(in.action_pressed("hold"));
    CHECK(in.hold_progress("hold") == 1.0f);
    in.end_step();
    CHECK_FALSE(in.action_pressed("hold")); // fires once
    CHECK(in.action("hold"));               // and stays on until released
    in.handle_event(key("h", false));
    in.end_step();
    CHECK_FALSE(in.action("hold"));
    CHECK(in.hold_progress("hold") == 0.0f);

    tap("g");
    in.end_step();
    CHECK_FALSE(in.action_pressed("double"));
    tap("g");
    in.end_step();
    CHECK(in.action_pressed("double"));
    steps(10);
    tap("g");
    in.end_step();
    CHECK_FALSE(in.action_pressed("double"));

    in.handle_event(key("left ctrl", true));
    CHECK_FALSE(in.action("chord"));
    in.handle_event(key("s", true));
    CHECK(in.action_pressed("chord"));
}

TEST_CASE("Input modifiers: swizzle, curve, scale", "[input_actions][context_stack]") {
    InputActionSystem in;
    in.define("movement", {
        {.name = "move", .kind = ActionKind::Axis2,
         .bindings = {"-key:a", "key:d", "key:w>y", "-key:s>y", "pad:leftx", "-pad:lefty>y"}},
        {.name = "soft", .kind = ActionKind::Axis, .bindings = {"pad:rightx"}, .curve = 2.0f, .scale = 3.0f},
    });
    in.handle_event(Event{.type = EventType::GamepadConnected, .gamepad_id = 1});
    in.handle_event(key("w", true));
    in.handle_event(key("a", true));
    CHECK(in.action_axis2("move") == Vec2(-1.0f, 1.0f));
    in.handle_event(key("w", false));
    in.handle_event(key("a", false));
    in.handle_event(pad_axis(GamepadAxis::LeftY, -1.0f)); // stick up
    CHECK(in.action_axis2("move").y == Approx(1.0f));
    in.handle_event(pad_axis(GamepadAxis::RightX, 0.55f));
    const f32 v = apply_stick_deadzone({0.55f, 0.0f}, in.settings).x;
    CHECK(in.action_axis("soft") == Approx(v * v * 3.0f));
}

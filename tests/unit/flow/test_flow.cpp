#include "test_temp.hpp"

#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/flow/game_flow.hpp"
#include "yunreal/platform/input_actions.hpp"
#include "yunreal/platform/user_store.hpp"
#include "yunreal/ui/localization.hpp"
#include "yunreal/ui/rmlui_backend.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cstdlib>
#include <string>
#include <vector>

using namespace yr;
using namespace yr::flow;
using namespace yr::ui;

namespace {

void send_key(platform::InputActionSystem& input, GameFlowStack& flow, std::string_view key_name) {
    platform::Event down{};
    down.type = platform::EventType::KeyDown;
    down.key_name = std::string(key_name);
    input.handle_event(down);
    if (auto nav = PlatformInputContextPort::poll_nav_action(input)) {
        (void)flow.handle_nav(*nav);
    }
    input.end_step();

    platform::Event up{};
    up.type = platform::EventType::KeyUp;
    up.key_name = std::string(key_name);
    input.handle_event(up);
    input.end_step();
    flow.update(0.016f);
}

void send_pad(platform::InputActionSystem& input, GameFlowStack& flow, std::string_view btn_name) {
    using platform::GamepadButton;
    GamepadButton btn = GamepadButton::South;
    if (btn_name == "a") btn = GamepadButton::South;
    else if (btn_name == "b") btn = GamepadButton::East;
    else if (btn_name == "start") btn = GamepadButton::Start;
    else if (btn_name == "dpup") btn = GamepadButton::DpadUp;
    else if (btn_name == "dpdown") btn = GamepadButton::DpadDown;
    else if (btn_name == "dpleft") btn = GamepadButton::DpadLeft;
    else if (btn_name == "dpright") btn = GamepadButton::DpadRight;
    else if (btn_name == "leftshoulder") btn = GamepadButton::LeftShoulder;
    else if (btn_name == "rightshoulder") btn = GamepadButton::RightShoulder;

    platform::Event down{};
    down.type = platform::EventType::GamepadButtonDown;
    down.gamepad_id = 1;
    down.gamepad_button = static_cast<u8>(btn);
    input.handle_event(down);
    if (auto nav = PlatformInputContextPort::poll_nav_action(input)) {
        (void)flow.handle_nav(*nav);
    }
    input.end_step();

    platform::Event up{};
    up.type = platform::EventType::GamepadButtonUp;
    up.gamepad_id = 1;
    up.gamepad_button = static_cast<u8>(btn);
    input.handle_event(up);
    input.end_step();
    flow.update(0.016f);
}

} // namespace

TEST_CASE("AtomicFlowTransaction rolls back both input and audio on failure, restores on OnFocusLost/OnPop", "[flow][g1b]") {
    platform::InputActionSystem input;
    PlatformInputContextPort::register_default_flow_contexts(input);
    input.set_context("gameplay");
    input.handle_event({.type = platform::EventType::GamepadConnected, .gamepad_id = 1});

    audio::AudioEngine audio_eng;
    REQUIRE(audio_eng.initialize({.backend = audio::AudioBackend::Null}).has_value());

    PlatformInputContextPort input_port(&input);
    AudioSnapshotController audio_ctrl(&audio_eng);
    auto ui = create_null_ui_backend();
    REQUIRE(ui->initialize({.width = 1280, .height = 720, .headless_no_gpu = true}).has_value());

    GameFlowStack flow(ui.get(), &input_port, &audio_ctrl);
    REQUIRE(flow.initialize(ScreenId::Gameplay).has_value());

    CHECK(flow.top_screen() == ScreenId::Gameplay);
    CHECK(input.context_stack() == std::vector<std::string>{"gameplay"});
    CHECK(audio_ctrl.current().name == "gameplay");
    const f32 gameplay_vol = audio_eng.master_volume();

    // 1. Push Pause over Gameplay: G1-a priority layer blocks lower gameplay bindings & ducks audio.
    REQUIRE(flow.push(ScreenId::Pause).has_value());
    CHECK(flow.top_screen() == ScreenId::Pause);
    CHECK(input.context_stack() == std::vector<std::string>{"ui_pause", "gameplay"});
    CHECK(audio_ctrl.current().name == "pause");
    CHECK(audio_eng.master_volume() < gameplay_vol);
    CHECK(flow.simulation_paused());

    // Verify G1-a block_lower masks gameplay movement while paused
    platform::Event d_down{};
    d_down.type = platform::EventType::KeyDown;
    d_down.key_name = "d";
    input.handle_event(d_down);
    CHECK(input.action_axis("move_x") == 0.0f); // blocked by ui_pause layer!
    platform::Event d_up = d_down;
    d_up.type = platform::EventType::KeyUp;
    input.handle_event(d_up);
    input.end_step();

    // 2. Inject audio failure during Push Settings -> atomic rollback leaves Pause intact!
    audio_ctrl.fail_next_apply_for_test(true);
    auto failed_push = flow.push(ScreenId::Settings);
    CHECK_FALSE(failed_push.has_value());
    CHECK(flow.top_screen() == ScreenId::Pause);
    CHECK(input.context_stack() == std::vector<std::string>{"ui_pause", "gameplay"});
    CHECK(audio_ctrl.current().name == "pause");
    CHECK(flow.status().transactions.rollbacks == 1u);

    // 3. Inject audio failure during OnPop -> atomic rollback keeps Pause & input stack intact!
    audio_ctrl.fail_next_apply_for_test(true);
    auto failed_pop = flow.pop();
    CHECK_FALSE(failed_pop.has_value());
    CHECK(flow.top_screen() == ScreenId::Pause);
    CHECK(input.context_stack() == std::vector<std::string>{"ui_pause", "gameplay"});
    CHECK(flow.status().transactions.rollbacks == 2u);

    // 4. Real OnPop restores Gameplay input stack AND audio snapshot atomically
    REQUIRE(flow.pop().has_value());
    CHECK(flow.top_screen() == ScreenId::Gameplay);
    CHECK(input.context_stack() == std::vector<std::string>{"gameplay"});
    CHECK(audio_ctrl.current().name == "gameplay");
    CHECK(audio_eng.master_volume() == gameplay_vol);
    CHECK_FALSE(flow.simulation_paused());

    // Gameplay move_x works again immediately after OnPop!
    input.handle_event(d_down);
    CHECK(input.action_axis("move_x") > 0.5f);
    input.handle_event(d_up);
    input.end_step();

    // 5. OnFocusLost / OnFocusGained atomic transaction
    REQUIRE(flow.on_window_focus_lost().has_value());
    CHECK(input.context_stack().front() == "ui_focus_lost");
    CHECK(audio_ctrl.current().muted);
    CHECK(audio_eng.master_volume() == 0.0f);
    CHECK(flow.simulation_paused());

    REQUIRE(flow.on_window_focus_gained().has_value());
    CHECK(input.context_stack() == std::vector<std::string>{"gameplay"});
    CHECK(audio_ctrl.current().name == "gameplay");
    CHECK(audio_eng.master_volume() == gameplay_vol);
    CHECK_FALSE(flow.simulation_paused());

    audio_eng.shutdown();
}

TEST_CASE("Pause and focus loss keep the layers a gameplay script pushed", "[flow][g1_5]") {
    platform::InputActionSystem input;
    PlatformInputContextPort::register_default_flow_contexts(input);
    using platform::ActionKind;
    input.define("movement", {{.name = "look_x", .kind = ActionKind::Delta, .bindings = {"mouse:x"}},
                              {.name = "fire", .bindings = {"key:f"}}});
    input.define("timeline", {{.name = "scrub", .kind = ActionKind::Axis, .bindings = {"key:right"}}});
    input.define("ui", {{.name = "confirm", .bindings = {"key:e"}}});

    PlatformInputContextPort port(&input);
    AudioSnapshotController audio_ctrl;
    auto ui = create_null_ui_backend();
    REQUIRE(ui->initialize({.width = 1280, .height = 720, .headless_no_gpu = true}).has_value());
    GameFlowStack flow(ui.get(), &port, &audio_ctrl);
    flow.set_host_profile({.gameplay_context = "movement", .system_layer = true, .host_gameplay = true});
    std::vector<std::string> events;
    f32 progress = 0.0f;
    std::string load_error;
    flow.set_host_hooks({
        .capture_baseline_and_current_scene = []() -> Result<std::pair<std::string, std::string>> {
            return std::pair<std::string, std::string>{
                R"({"version":"1.0","entities":[{"id":"P","components":{"Transform":{"position":[0,0,0]}}}]})",
                R"({"version":"1.0","entities":[{"id":"P","components":{"Transform":{"position":[1,0,0]}}}]})"};
        },
        .poll_loading_progress = [&] { return progress; },
        .begin_session = [&](const SessionRequest& r) -> Result<void> {
            events.push_back("begin:" + r.play_state_json);
            return {};
        },
        .loading_error = [&] { return load_error; },
        .session_started = [&]() -> Result<void> { events.push_back("started"); return {}; },
        .session_ended = [&] { events.push_back("ended"); },
        .capture_play_state = []() -> Result<std::string> { return std::string(R"({"cursor":3})"); },
    });
    REQUIRE(flow.initialize(ScreenId::Title).has_value());
    CHECK_FALSE(flow.wants_cursor_lock());

    // A load that finishes while the window has no focus waits for the focus to come back.
    REQUIRE(flow.handle_action("title.new_game"));
    CHECK(flow.top_screen() == ScreenId::Loading);
    REQUIRE(flow.on_window_focus_lost().has_value());
    progress = 1.0f;
    flow.update(0.016f);
    CHECK(flow.top_screen() == ScreenId::Loading);
    REQUIRE(flow.on_window_focus_gained().has_value());
    flow.update(0.016f);
    CHECK(flow.top_screen() == ScreenId::Gameplay);
    CHECK(events == std::vector<std::string>{"begin:", "started"});
    CHECK(flow.wants_cursor_lock());
    CHECK(input.context_stack() == std::vector<std::string>{"flow_system", "movement"});

    // Script layers stay below the pause key and survive Pause -> Settings -> back, and focus loss.
    input.push_context("timeline", 10, true);
    input.push_context("ui", 30, true);
    const auto playing = input.layers();
    const auto playing_audio = audio_ctrl.current();
    CHECK(input.context_stack() == std::vector<std::string>{"flow_system", "ui", "timeline", "movement"});
    send_key(input, flow, "escape");
    CHECK(flow.top_screen() == ScreenId::Pause);
    input.handle_event({.type = platform::EventType::KeyDown, .key_name = "e"});
    CHECK_FALSE(input.action_pressed("confirm")); // the script menu under Pause hears nothing
    input.handle_event({.type = platform::EventType::KeyUp, .key_name = "e"});
    input.end_step();
    REQUIRE(flow.push(ScreenId::Settings).has_value());
    REQUIRE(flow.on_window_focus_lost().has_value());
    CHECK(input.context_stack().front() == "ui_focus_lost");
    CHECK_FALSE(flow.handle_nav(UiNavAction::Cancel));
    REQUIRE(flow.on_window_focus_gained().has_value());
    REQUIRE(flow.pop().has_value());
    send_key(input, flow, "escape");
    CHECK(flow.top_screen() == ScreenId::Gameplay);
    CHECK(input.layers() == playing);
    CHECK(input.context() == "movement");
    CHECK(audio_ctrl.current() == playing_audio);

    // Failed transitions change neither side, script layers included.
    audio_ctrl.fail_next_apply_for_test(true);
    CHECK_FALSE(flow.push(ScreenId::Pause).has_value());
    CHECK(input.layers() == playing);

    // Mouse motion made behind a menu does not reach the camera afterwards.
    input.pop_context("ui");
    input.pop_context("timeline");
    REQUIRE(flow.push(ScreenId::Pause).has_value());
    input.handle_event({.type = platform::EventType::MouseMove, .mouse_dx = 50.0f});
    CHECK(input.action_axis("look_x") == 0.0f);
    REQUIRE(flow.pop().has_value());
    CHECK(input.action_axis("look_x") == 0.0f);
    input.handle_event({.type = platform::EventType::MouseMove, .mouse_dx = 7.0f});
    CHECK(input.action_axis("look_x") == 7.0f);
    input.end_step();

    // The script state travels through a save slot; a failed load returns to the title.
    REQUIRE(flow.save_current_to_slot(0).has_value());
    REQUIRE(flow.push(ScreenId::Pause).has_value());
    REQUIRE(flow.push(ScreenId::SaveLoad).has_value());
    progress = 0.5f;
    const bool loading = flow.handle_action("saveload.load");
    INFO(flow.status_message());
    REQUIRE(loading);
    CHECK(events.back() == R"(begin:{"cursor":3})");
    load_error = "broken";
    flow.update(0.016f);
    CHECK(flow.top_screen() == ScreenId::Title);
    CHECK(events.back() == "ended");
    CHECK(flow.status_message().find("broken") != std::string::npos);
    CHECK(input.layers().size() == 1u); // only ui_title

    // Ending by the script.
    load_error.clear();
    progress = 1.0f;
    REQUIRE(flow.handle_action("title.new_game"));
    flow.update(0.016f);
    input.push_context("cutscene", 20, true);
    REQUIRE(flow.finish_game({.id = "x", .params = {{"n", "2"}}}).has_value());
    CHECK(flow.top_screen() == ScreenId::Ending);
    CHECK(input.context_stack().front() == "ui_ending");
    CHECK(events.back() == "ended");
    REQUIRE(flow.handle_action("ending.title"));
    CHECK(flow.top_screen() == ScreenId::Title);
}

TEST_CASE("Keyboard and gamepad only full walkthrough: Title -> Save/Load -> Loading -> Gameplay -> Pause -> Settings -> Ending + 0 overflow across ko/en/ja/de", "[flow][g1b]") {
    // Isolated temp UserStore for real delta save slots and settings persistence
    const auto temp_dir = yr::test::unique_temp_dir("g1b_flow_walkthrough");
    _putenv_s("YR_USER_DATA_DIR", temp_dir.string().c_str());
    auto store = platform::UserStore::open("yunreal_g1b_test");
    REQUIRE(store.has_value());

    // Real ECS baseline & mutated scene for delta save verification
    ecs::World baseline_world;
    auto e_base = baseline_world.create_entity("hero");
    e_base.set<ecs::Transform>({.position = {0.0f, 1.0f, 0.0f}});
    auto baseline_json = ecs::save_scene_json(baseline_world, {});
    REQUIRE(baseline_json.has_value());

    ecs::World live_world;
    auto e_live = live_world.create_entity("hero");
    e_live.set<ecs::Transform>({.position = {12.5f, 1.0f, -4.0f}});
    auto live_json = ecs::save_scene_json(live_world, {});
    REQUIRE(live_json.has_value());
    std::string applied_loaded_scene;

    platform::InputActionSystem input;
    PlatformInputContextPort::register_default_flow_contexts(input);
    input.set_context("gameplay");
    input.handle_event({.type = platform::EventType::GamepadConnected, .gamepad_id = 1});

    audio::AudioEngine audio_eng;
    REQUIRE(audio_eng.initialize({.backend = audio::AudioBackend::Null}).has_value());

    PlatformInputContextPort input_port(&input);
    AudioSnapshotController audio_ctrl(&audio_eng);
    auto ui = create_rmlui_backend();
    REQUIRE(ui->initialize({.width = 1280, .height = 720, .initial_locale = "ko", .headless_no_gpu = true}).has_value());

    GameFlowStack flow(ui.get(), &input_port, &audio_ctrl, &*store);
    flow.set_host_hooks({
        .capture_baseline_and_current_scene = [&]() -> Result<std::pair<std::string, std::string>> {
            return std::pair<std::string, std::string>{*baseline_json, *live_json};
        },
        .apply_loaded_scene = [&](std::string_view merged) -> Result<void> {
            applied_loaded_scene = std::string(merged);
            return {};
        },
    });

    // The longest adapter line has to fit the Settings screen in all four locales (Phase G4-c).
    flow.set_host_profile({.adapter_label = "NVIDIA GeForce RTX 3080 Ti Laptop GPU, 16 GB, ray tracing (off: --force-no-rt)",
                           .recommended_preset = GraphicsPreset::Medium});
    REQUIRE(flow.initialize(ScreenId::Title).has_value());
    CHECK(flow.top_screen() == ScreenId::Title);
    CHECK(ui->focused_element_id() == "btn_new_game");

    const std::vector<std::string> all_locales = {"ko", "en", "ja", "de"};

    // Verify 0 overflow on Title across all 4 locales
    {
        const auto qa = run_localization_overflow_qa(*ui, "title", all_locales);
        CHECK(qa.passed);
        CHECK(qa.total_overflows == 0u);
    }

    // Keyboard: Down -> Save/Load, Enter -> push SaveLoad
    send_key(input, flow, "down");
    CHECK(ui->focused_element_id() == "btn_save_load");
    send_key(input, flow, "return");
    CHECK(flow.top_screen() == ScreenId::SaveLoad);
    {
        const auto qa = run_localization_overflow_qa(*ui, "saveload", all_locales);
        CHECK(qa.passed);
        CHECK(qa.total_overflows == 0u);
    }

    // Gamepad: D-Pad down x3 from full-width slot -> lands spatially on center btn_do_save
    // (never on "load", which would throw the running game away), A -> save delta slot 1!
    send_pad(input, flow, "dpdown"); // slot 1
    send_pad(input, flow, "dpdown"); // slot 2
    send_pad(input, flow, "dpdown"); // btn_do_save (spatially centered under btn_slot_2)
    CHECK(ui->focused_element_id() == "btn_do_save");
    send_pad(input, flow, "a");
    const auto slot0 = flow.save_slots().inspect_slot("slot_1");
    CHECK(slot0.occupied);
    CHECK(slot0.changed_entities >= 1u);
    CHECK(slot0.delta_bytes > 0u);

    // Gamepad: D-Pad left -> btn_do_load, A -> Loading -> Gameplay!
    send_pad(input, flow, "dpleft");
    CHECK(ui->focused_element_id() == "btn_do_load");
    send_pad(input, flow, "a");
    CHECK(flow.top_screen() == ScreenId::Loading);
    {
        const auto qa = run_localization_overflow_qa(*ui, "loading", all_locales);
        CHECK(qa.passed);
        CHECK(qa.total_overflows == 0u);
    }

    // Advance loading to 100% -> transitions to Gameplay and applies loaded delta scene!
    for (int i = 0; i < 10; ++i) flow.update(0.1f);
    CHECK(flow.top_screen() == ScreenId::Gameplay);
    CHECK(!applied_loaded_scene.empty());
    CHECK(applied_loaded_scene.find("12.5") != std::string::npos);
    {
        const auto qa = run_localization_overflow_qa(*ui, "gameplay", all_locales);
        CHECK(qa.passed);
        CHECK(qa.total_overflows == 0u);
    }

    // Gamepad Start -> push Pause over Gameplay
    send_pad(input, flow, "start");
    CHECK(flow.top_screen() == ScreenId::Pause);
    CHECK(flow.simulation_paused());
    {
        const auto qa = run_localization_overflow_qa(*ui, "pause", all_locales);
        CHECK(qa.passed);
        CHECK(qa.total_overflows == 0u);
    }

    // Keyboard: Down x2 -> btn_pause_settings, Enter -> push Settings
    send_key(input, flow, "down"); // saveload
    send_key(input, flow, "down"); // settings
    CHECK(ui->focused_element_id() == "btn_pause_settings");
    send_key(input, flow, "return");
    CHECK(flow.top_screen() == ScreenId::Settings);
    {
        const auto qa = run_localization_overflow_qa(*ui, "settings", all_locales);
        CHECK(qa.passed);
        CHECK(qa.total_overflows == 0u);
    }

    // Cycle resolution (A), window mode (Down, A), preset (Down, A), master vol (Down, A),
    // music vol (Down, A), subtitles (Down, A), locale (Down, A), then Apply (Down, A)!
    CHECK(ui->focused_element_id() == "btn_set_res");
    send_pad(input, flow, "a"); // 1280x720 -> 1600x900
    send_pad(input, flow, "dpdown");
    send_pad(input, flow, "a"); // windowed -> borderless
    send_pad(input, flow, "dpdown");
    send_pad(input, flow, "a"); // High -> Ultra
    send_pad(input, flow, "dpdown");
    send_pad(input, flow, "a"); // master vol
    send_pad(input, flow, "dpdown");
    send_pad(input, flow, "a"); // music vol
    send_pad(input, flow, "dpdown");
    send_pad(input, flow, "a"); // subtitles off
    send_pad(input, flow, "dpdown");
    send_pad(input, flow, "a"); // mouse sensitivity 1.0 -> 1.25
    send_pad(input, flow, "dpdown");
    send_pad(input, flow, "dpdown"); // stick sensitivity unchanged
    CHECK(ui->focused_element_id() == "btn_set_invert_y");
    send_pad(input, flow, "a"); // invert Y on
    send_pad(input, flow, "dpdown");
    send_pad(input, flow, "a"); // ko -> en
    // Phase K: the comfort screen edits the same draft and comes back to it.
    send_pad(input, flow, "dpdown");
    CHECK(ui->focused_element_id() == "btn_settings_camera");
    send_pad(input, flow, "a");
    CHECK(flow.top_screen() == ScreenId::CameraComfort);
    CHECK(run_localization_overflow_qa(*ui, "camera_comfort", all_locales).passed);
    REQUIRE(ui->focused_element_id() == "sld_shake");
    send_pad(input, flow, "a"); // nothing to confirm on a slider
    send_key(input, flow, "left");
    send_key(input, flow, "left"); // 100 -> 90 %
    CHECK(ui->focused_element_id() == "sld_shake");
    send_key(input, flow, "down");
    CHECK(ui->focused_element_id() == "sld_head_bob");
    CHECK(flow.handle_action("camera.slide", "head_bob:=0")); // dragged to the left end
    CHECK_FALSE(flow.handle_action("camera.slide", "no_such:=0"));
    CHECK(flow.handle_action("camera.slide", "fov:+3")); // default -> 50 -> 55 -> 60
    CHECK(flow.handle_action("camera.toggle_horizon_lock"));
    CHECK(flow.settings().comfort == camera::Comfort{}); // nothing applied yet
    CHECK(flow.handle_action("flow.back"));
    CHECK(flow.top_screen() == ScreenId::Settings);
    CHECK(ui->focus_element("settings", "btn_settings_apply"));
    CHECK(ui->focused_element_id() == "btn_settings_apply");
    send_pad(input, flow, "a"); // Apply & pop back to Pause!

    CHECK(flow.top_screen() == ScreenId::Pause);
    CHECK(flow.settings().width == 1600u);
    CHECK(flow.settings().window_mode == platform::WindowMode::Borderless);
    CHECK(flow.settings().graphics_preset == GraphicsPreset::Ultra);
    CHECK_FALSE(flow.settings().subtitles_enabled);
    CHECK(flow.settings().locale == "en");
    CHECK(flow.settings().mouse_sensitivity == 1.25f);
    CHECK(flow.settings().gamepad_sensitivity == 1.0f);
    CHECK(flow.settings().invert_y);
    CHECK(store->get_setting("input.invert_y") == "true");
    CHECK(std::abs(flow.settings().comfort.shake - 0.9f) < 1.0e-5f);
    CHECK(flow.settings().comfort.head_bob == 0.0f);
    CHECK(flow.settings().comfort.fov_deg == 60.0f);
    CHECK(flow.settings().comfort.horizon_lock);
    CHECK(store->get_setting("camera.horizon_lock") == "true");

    // Pause -> Ending via keyboard navigation (Down x3 -> btn_pause_ending, Enter)
    send_key(input, flow, "down"); // saveload
    send_key(input, flow, "down"); // settings
    send_key(input, flow, "down"); // ending
    CHECK(ui->focused_element_id() == "btn_pause_ending");
    send_key(input, flow, "return");
    CHECK(flow.top_screen() == ScreenId::Ending);
    {
        const auto qa = run_localization_overflow_qa(*ui, "ending", all_locales);
        CHECK(qa.passed);
        CHECK(qa.total_overflows == 0u);
    }

    // Ending -> Title via Gamepad A on btn_ending_title
    CHECK(ui->focused_element_id() == "btn_ending_title");
    send_pad(input, flow, "a");
    CHECK(flow.top_screen() == ScreenId::Title);

    audio_eng.shutdown();
    _putenv_s("YR_USER_DATA_DIR", "");
}

TEST_CASE("Credits screen shows the game's asset credits and stays hidden without them", "[flow][credits]") {
    platform::InputActionSystem input;
    audio::AudioEngine audio_eng;
    REQUIRE(audio_eng.initialize({.backend = audio::AudioBackend::Null}).has_value());
    PlatformInputContextPort input_port(&input);
    PlatformInputContextPort::register_default_flow_contexts(input);
    input.set_context("gameplay");
    AudioSnapshotController audio_ctrl(&audio_eng);
    auto ui = create_rmlui_backend();
    REQUIRE(ui->initialize({.width = 1280, .height = 720, .headless_no_gpu = true}).has_value());

    StringTable table = make_default_frontend_strings();
    const std::vector<std::string> locales = {"ko", "en", "ja", "de"};
    const bool with_credits = GENERATE(false, true);
    if (with_credits) {
        for (const std::string& locale : locales) {
            table.set(locale, "credits.text",
                      "SimReady Assets by NVIDIA, CC BY 4.0\nhttps://huggingface.co/datasets/nvidia/simready-assets");
        }
    }
    ui->load_string_table(table);

    GameFlowStack flow(ui.get(), &input_port, &audio_ctrl);
    REQUIRE(flow.initialize(ScreenId::Title).has_value());
    CHECK(ui->focus_element("title", "btn_settings"));
    send_key(input, flow, "down");
    CHECK(ui->focused_element_id() == (with_credits ? "btn_credits" : "btn_ending"));
    if (with_credits) {
        send_key(input, flow, "return");
        CHECK(flow.top_screen() == ScreenId::Credits);
        CHECK(flow.status().active_screen == "credits");
        CHECK(run_localization_overflow_qa(*ui, "credits", locales).passed);
        CHECK(flow.handle_action("flow.back"));
        CHECK(flow.top_screen() == ScreenId::Title);
    }
    audio_eng.shutdown();
}

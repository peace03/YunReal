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

    // Gamepad: D-Pad down x3 from full-width slot -> lands spatially on center btn_do_load,
    // then D-Pad left -> btn_do_save, A -> save delta slot 1!
    send_pad(input, flow, "dpdown"); // slot 1
    send_pad(input, flow, "dpdown"); // slot 2
    send_pad(input, flow, "dpdown"); // btn_do_load (spatially centered under btn_slot_2)
    CHECK(ui->focused_element_id() == "btn_do_load");
    send_pad(input, flow, "dpleft"); // btn_do_save
    CHECK(ui->focused_element_id() == "btn_do_save");
    send_pad(input, flow, "a");
    const auto slot0 = flow.save_slots().inspect_slot("slot_1");
    CHECK(slot0.occupied);
    CHECK(slot0.changed_entities >= 1u);
    CHECK(slot0.delta_bytes > 0u);

    // Gamepad: D-Pad right -> btn_do_load, A -> Loading -> Gameplay!
    send_pad(input, flow, "dpright");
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
    send_pad(input, flow, "a"); // ko -> en
    send_pad(input, flow, "dpdown"); // lands spatially on btn_settings_back (right side under btn_set_locale)
    CHECK(ui->focused_element_id() == "btn_settings_back");
    send_pad(input, flow, "dpleft"); // btn_settings_apply
    CHECK(ui->focused_element_id() == "btn_settings_apply");
    send_pad(input, flow, "a"); // Apply & pop back to Pause!

    CHECK(flow.top_screen() == ScreenId::Pause);
    CHECK(flow.settings().width == 1600u);
    CHECK(flow.settings().window_mode == platform::WindowMode::Borderless);
    CHECK(flow.settings().graphics_preset == GraphicsPreset::Ultra);
    CHECK_FALSE(flow.settings().subtitles_enabled);
    CHECK(flow.settings().locale == "en");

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

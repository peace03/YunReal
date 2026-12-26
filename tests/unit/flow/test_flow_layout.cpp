// Phase I-3: every frontend screen follows the layout rules in every language and window size:
// no text overflow, focusable targets of at least 44 px with 8 px between them, 5% safe area.
#include "test_temp.hpp"

#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/flow/game_flow.hpp"
#include "yunreal/platform/input_actions.hpp"
#include "yunreal/platform/user_store.hpp"
#include "yunreal/ui/rmlui_backend.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <string>
#include <vector>

using namespace yr;
using namespace yr::flow;

namespace {

struct Size {
    u32 w;
    u32 h;
};

void check_layout(const ui::UiOverflowReport& r, const std::string& where) {
    std::string found;
    for (const auto& v : r.layout_violations) found += "\n  " + v;
    for (const auto& o : r.items) found += "\n  overflow " + o.element_id + " '" + o.text_preview + "'";
    INFO(where << found);
    CHECK(r.checked_elements > 0u);
    CHECK(r.overflow_count == 0u);
    CHECK(r.layout_violations.empty());
}

} // namespace

TEST_CASE("reference_dp_ratio keeps 1 dp = 1 px from 720p to 1080p", "[flow][ui][i3]") {
    CHECK(ui::reference_dp_ratio(1280, 720) == 1.0f);
    CHECK(ui::reference_dp_ratio(1920, 1080) == 1.0f);
    CHECK(ui::reference_dp_ratio(1600, 900) == 1.0f);
    CHECK(ui::reference_dp_ratio(3440, 1440) == Catch::Approx(1440.0f / 1080.0f)); // ultrawide: the height decides
    CHECK(ui::reference_dp_ratio(3840, 2160) == 2.0f);
    CHECK(ui::reference_dp_ratio(640, 360) == 0.5f);
}

TEST_CASE("Frontend screens: 0 overflow, 44 px targets, 5% safe area in ko/en/ja/de", "[flow][ui][i3]") {
    const auto temp_dir = yr::test::unique_temp_dir("i3_flow_layout");
    _putenv_s("YR_USER_DATA_DIR", temp_dir.string().c_str());
    auto store = platform::UserStore::open("yunreal_i3_test");
    REQUIRE(store.has_value());
    ecs::World world;
    world.create_entity("hero").set<ecs::Transform>({});
    const auto baseline = ecs::save_scene_json(world, {});
    REQUIRE(baseline.has_value());

    platform::InputActionSystem input;
    PlatformInputContextPort::register_default_flow_contexts(input);
    input.set_context("gameplay");
    audio::AudioEngine audio;
    REQUIRE(audio.initialize({.backend = audio::AudioBackend::Null}).has_value());
    PlatformInputContextPort input_port(&input);
    AudioSnapshotController audio_ctrl(&audio);
    auto ui = ui::create_rmlui_backend();
    REQUIRE(ui->initialize({.width = 1280, .height = 720, .initial_locale = "ko", .headless_no_gpu = true}).has_value());
    GameFlowStack flow(ui.get(), &input_port, &audio_ctrl, &*store);
    flow.set_host_hooks({.capture_baseline_and_current_scene = [&]() -> Result<std::pair<std::string, std::string>> {
        return std::pair<std::string, std::string>{*baseline, *baseline};
    }});
    REQUIRE(flow.initialize(ScreenId::Title).has_value());
    for (u32 slot = 0; slot < 3u; ++slot) REQUIRE(flow.save_current_to_slot(slot).has_value()); // the long rows

    constexpr std::array<Size, 4> kSizes{{{1280, 720}, {1920, 1080}, {2560, 1440}, {3440, 1440}}};
    constexpr std::array<const char*, 4> kLocales{"ko", "en", "ja", "de"};
    constexpr std::array<const char*, 8> kDocs{"title", "saveload", "loading", "gameplay", "pause", "settings", "camera_comfort", "ending"};
    constexpr std::array<GraphicsPreset, 4> kPresets{GraphicsPreset::Low, GraphicsPreset::Medium, GraphicsPreset::High,
                                                     GraphicsPreset::Ultra};
    for (const Size size : kSizes) {
        ui->set_viewport(size.w, size.h, ui::reference_dp_ratio(size.w, size.h));
        for (const char* locale : kLocales) {
            FlowSettings s = flow.settings();
            s.locale = locale;
            s.comfort = {.reticle = true, .speed_vignette = 1.0f}; // widest values, every bar visible
            for (const GraphicsPreset preset : kPresets) { // each preset has its own hint text
                s.graphics_preset = preset;
                REQUIRE(flow.apply_settings(s, false).has_value());
                flow.update(0.016f);
                for (const char* doc : kDocs) {
                    if (preset != GraphicsPreset::Low && std::string_view(doc) != "settings") continue;
                    ui->show_document(doc, true);
                    const auto r = ui->audit_layout_overflow(doc);
                    check_layout(r, std::string(doc) + " " + locale + " " + std::to_string(size.w) + "x" + std::to_string(size.h));
                    if (r.target_count > 0u) CHECK(r.min_target_px >= 44.0f);
                    if (r.target_count > 1u) CHECK(r.min_target_gap_px >= 7.99f);
                    ui->show_document(doc, false);
                }
            }
        }
    }
    CHECK(ui->stats().var_missing_warnings == 0u);
    CHECK(ui->stats().var_cycle_warnings == 0u);
}

TEST_CASE("Layout audit reports small, crowded and unsafe targets", "[flow][ui][i3]") {
    auto ui = ui::create_rmlui_backend();
    REQUIRE(ui->initialize({.width = 1280, .height = 720, .headless_no_gpu = true}).has_value());
    REQUIRE(ui->load_document("bad", R"(<rml><head><style>
        body { width: 100%; height: 100%; font-family: "yr-ui"; font-size: 20px; }
        button { display: block; position: absolute; width: 200px; height: 30px; focus: auto; tab-index: auto; }
        #edge { left: 4px; top: 200px; height: 48px; } #a { left: 300px; top: 200px; } #b { left: 300px; top: 232px; }
        </style></head><body><button id="edge">x</button><button id="a">x</button><button id="b">x</button></body></rml>)").has_value());
    ui->show_document("bad", true);
    ui->update(0.016f);
    const auto r = ui->audit_layout_overflow("bad");
    CHECK(r.target_count == 3u);
    CHECK(r.min_target_px == Catch::Approx(30.0f));
    CHECK(r.min_target_gap_px == Catch::Approx(2.0f));
    std::string all;
    for (const auto& v : r.layout_violations) all += v + "\n";
    INFO(all);
    CHECK(all.find("edge") != std::string::npos); // outside the 5% safe area
    CHECK(r.layout_violations.size() >= 4u);      // safe area, two small targets, one gap
}

TEST_CASE("A slider follows press and drag, keys step it", "[flow][ui][phase_k]") {
    auto ui = ui::create_rmlui_backend();
    REQUIRE(ui->initialize({.width = 1280, .height = 720, .headless_no_gpu = true}).has_value());
    std::vector<std::string> args;
    ui->set_action_callback([&](std::string_view action, std::string_view arg) { args.push_back(std::string(action) + " " + std::string(arg)); });
    REQUIRE(ui->load_document("s", R"(<rml><head><style>
        body { width: 100%; height: 100%; font-family: "yr-ui"; font-size: 20px; } div { display: block; }
        button { display: block; position: absolute; left: 100px; top: 100px; width: 400px; height: 48px; drag: drag; tab-index: auto; }
        .slider-track { position: absolute; left: 100px; top: 20px; width: 200px; height: 8px; }
        </style></head><body><button id="a" data-slider="1" data-action="go" data-arg="v"><div class="slider-track"/></button></body></rml>)").has_value());
    ui->show_document("s", true);
    ui->update(0.016f);
    const auto last = [&] { return args.empty() ? -1.0f : std::strtof(args.back().substr(args.back().find('=') + 1).c_str(), nullptr); };
    ui->process_mouse_move(250.0f, 124.0f); // the track covers x 200..400
    ui->process_mouse_button(0, true);
    REQUIRE(args.size() == 1u);
    CHECK(args.back().starts_with("go v:="));
    CHECK(last() == Catch::Approx(0.25f));
    ui->process_mouse_move(260.0f, 124.0f);
    ui->process_mouse_move(350.0f, 124.0f);
    CHECK(last() == Catch::Approx(0.75f));
    ui->process_mouse_move(900.0f, 400.0f); // off the slider while the button is down
    CHECK(last() == Catch::Approx(1.0f));
    ui->process_mouse_button(0, false);
    const usize n = args.size();
    ui->process_mouse_move(210.0f, 124.0f);
    CHECK(args.size() == n);
    REQUIRE(ui->focus_element("s", "a"));
    (void)ui->process_nav(ui::UiNavAction::Left);
    CHECK(args.back() == "go v:-1");
    (void)ui->process_nav(ui::UiNavAction::Confirm);
    CHECK(args.size() == n + 1u);
}

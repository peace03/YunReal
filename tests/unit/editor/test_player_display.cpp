// ECR-U08 acceptance: FPS pacer, color-blind filter (CPU reference and the GPU present pass
// within +-2/255, bit-identical when off), settings persistence under YR_USER_DATA_DIR and the
// loading overlay tree.
#include <catch2/catch_test_macros.hpp>

#include "frame_pacer.hpp"
#include "player_loading.hpp"
#include "player_settings.hpp"
#include "player_ui_layout.hpp"
#include "swapchain_blit.hpp"

#include "yunreal/platform/user_store.hpp"
#include "yunreal/platform/window.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

using namespace yr;
using namespace yr::player;

namespace {

struct UserDataDir {
    std::filesystem::path dir;
    UserDataDir() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() / ("yr_player_settings_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
        SetEnvironmentVariableW(L"YR_USER_DATA_DIR", dir.c_str());
    }
    ~UserDataDir() {
        SetEnvironmentVariableW(L"YR_USER_DATA_DIR", nullptr);
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

constexpr ColorFilter kFilters[] = {ColorFilter::Protanopia, ColorFilter::Deuteranopia, ColorFilter::Tritanopia};
constexpr ColorFilterMode kModes[] = {ColorFilterMode::Simulate, ColorFilterMode::Correct};

std::array<u8, 3> test_color(u32 i) {
    return {static_cast<u8>(i * 37u), static_cast<u8>(i * 91u + 17u), static_cast<u8>(i * 13u + 101u)};
}

} // namespace

TEST_CASE("Frame pacer: fixed cadence, late-frame reset and unlimited", "[player][pacer][ecr-u08]") {
    CHECK(pace_frame(0, 123, 456).sleep_ns == 0);
    CHECK(pace_frame(0, 123, 456).next_deadline_ns == 0);

    constexpr i64 kPeriod = 1'000'000'000LL / 60;
    const FramePace first = pace_frame(60, 1'000, 0);
    CHECK(first.sleep_ns == 0);
    CHECK(first.next_deadline_ns == 1'000 + kPeriod);

    const FramePace early = pace_frame(60, first.next_deadline_ns - 5'000'000, first.next_deadline_ns);
    CHECK(early.sleep_ns == 5'000'000);
    CHECK(early.next_deadline_ns == first.next_deadline_ns + kPeriod); // cadence, no drift

    const FramePace slightly_late = pace_frame(60, first.next_deadline_ns + 1'000'000, first.next_deadline_ns);
    CHECK(slightly_late.sleep_ns == 0);
    CHECK(slightly_late.next_deadline_ns == first.next_deadline_ns + kPeriod);

    const i64 way_late = first.next_deadline_ns + 3 * kPeriod;
    const FramePace reset = pace_frame(60, way_late, first.next_deadline_ns);
    CHECK(reset.sleep_ns == 0);
    CHECK(reset.next_deadline_ns == way_late + kPeriod); // no burst to catch up

    // 100 simulated frames at a 144 cap with instant work take 100 periods.
    i64 now = 0;
    i64 deadline = 0;
    for (int i = 0; i < 100; ++i) {
        const FramePace p = pace_frame(144, now, deadline);
        now += p.sleep_ns;
        deadline = p.next_deadline_ns;
    }
    CHECK(std::llabs(now - 99 * (1'000'000'000LL / 144)) < 1'000);
}

TEST_CASE("Color filter CPU: neutral colors stay put, strength 0 is identity", "[player][colorfilter][ecr-u08]") {
    for (const auto f : kFilters) {
        for (const auto m : kModes) {
            const ColorMatrix mat = color_filter_matrix(f, m, 1.0f);
            for (const u8 g : {u8{0}, u8{64}, u8{128}, u8{200}, u8{255}}) {
                const auto out = apply_color_filter(mat, {g, g, g});
                for (const u8 c : out) CHECK(std::abs(int(c) - int(g)) <= 1);
            }
            const ColorMatrix zero = color_filter_matrix(f, m, 0.0f);
            for (u32 i = 0; i < 64; ++i) CHECK(apply_color_filter(zero, test_color(i)) == test_color(i));
        }
        // Simulation collapses red/green (protan/deutan) or blue/yellow (tritan) differences.
        const ColorMatrix sim = color_filter_matrix(f, ColorFilterMode::Simulate, 1.0f);
        CHECK(apply_color_filter(sim, {255, 0, 0}) != std::array<u8, 3>{255, 0, 0});
    }
    CHECK(color_filter_matrix(ColorFilter::Off, ColorFilterMode::Correct, 1.0f) ==
          color_filter_matrix(ColorFilter::Protanopia, ColorFilterMode::Simulate, 0.0f));
}

TEST_CASE("Color filter GPU: present pass matches the CPU reference; off is bit-identical",
          "[player][colorfilter][gpu][ecr-u08]") {
    auto device_res = rhi::create_rhi_device({.headless = true, .enable_validation = true});
    if (!device_res) {
        SKIP("Headless Vulkan unavailable: " << device_res.error().message);
    }
    rhi::IRhiDevice& device = **device_res;
    constexpr u32 kW = 16;
    constexpr u32 kH = 16;
    std::vector<u8> src_px(kW * kH * 4u);
    for (u32 i = 0; i < kW * kH; ++i) {
        const auto c = test_color(i);
        src_px[i * 4u + 0] = c[0];
        src_px[i * 4u + 1] = c[1];
        src_px[i * 4u + 2] = c[2];
        src_px[i * 4u + 3] = 255;
    }
    auto src = device.create_texture({.width = kW, .height = kH, .format = rhi::Format::RGBA8_UNORM, .debug_name = "cf_src"});
    auto back = device.create_texture(
        {.width = kW, .height = kH, .format = rhi::Format::RGBA8_UNORM, .render_target = true, .debug_name = "cf_back"});
    REQUIRE(src.has_value());
    REQUIRE(back.has_value());
    REQUIRE(device.upload_texture(*src, src_px).has_value());

    SwapchainBlitter blitter;
    if (auto init = blitter.initialize(device, rhi::Format::RGBA8_UNORM); !init) {
        SKIP("Blit shaders unavailable: " << init.error().message);
    }
    auto present = [&] {
        auto target = blitter.frame_target(device, *back, kW, kH);
        REQUIRE(target.has_value());
        CHECK((*target == *back) == !blitter.filter_active()); // off: straight into the backbuffer
        REQUIRE(blitter.blit(device, *src, *target, kW, kH).has_value());
        REQUIRE(blitter.resolve(device, *back, kW, kH).has_value());
        device.wait_idle();
        auto px = device.readback_texture(*back);
        REQUIRE(px.has_value());
        return *px;
    };

    blitter.set_color_filter(std::nullopt);
    CHECK((present() == src_px));

    for (const auto f : kFilters) {
        for (const auto m : kModes) {
            const ColorMatrix mat = color_filter_matrix(f, m, 0.8f);
            blitter.set_color_filter(mat);
            const auto px = present();
            int worst = 0;
            for (u32 i = 0; i < kW * kH; ++i) {
                const auto want = apply_color_filter(mat, test_color(i));
                for (int c = 0; c < 3; ++c) worst = std::max(worst, std::abs(int(px[i * 4u + c]) - int(want[c])));
            }
            INFO("filter " << int(f) << " mode " << int(m));
            CHECK(worst <= 2);
        }
    }
    blitter.set_color_filter(std::nullopt);
    CHECK((present() == src_px)); // turning it off again restores the direct path
    CHECK(device.validation_error_count() == 0u);

    blitter.destroy(device);
    device.destroy_texture(*src);
    device.destroy_texture(*back);
}

TEST_CASE("Player settings persist in YR_USER_DATA_DIR; out-of-range values fall back",
          "[player][settings][ecr-u08]") {
    UserDataDir user_data;
    CHECK(read_player_settings(nullptr).vsync);
    {
        auto store = platform::UserStore::open("DisplayGame");
        REQUIRE(store.has_value());
        const std::string before = settings_signature(&*store);
        for (const auto& [k, v] : std::initializer_list<std::pair<const char*, const char*>>{
                 {"video.window_mode", R"("borderless")"},
                 {"video.vsync", "false"},
                 {"video.max_fps", "144"},
                 {"ui.scale", "1.5"},
                 {"accessibility.color_filter", R"("deuteranopia")"},
                 {"accessibility.color_filter_mode", R"("correct")"},
                 {"accessibility.color_filter_strength", "0.75"},
                 {"accessibility.motion_blur", "false"},
                 {"subtitle.enabled", "false"},
                 {"subtitle.size", "40"},
                 {"subtitle.background_opacity", "0.25"},
                 {"input.toggle_actions", R"(["crouch","aim"])"},
             }) {
            REQUIRE(store->set_setting(k, v).has_value());
        }
        CHECK(settings_signature(&*store) != before);
    }
    auto store = platform::UserStore::open("DisplayGame"); // restart
    REQUIRE(store.has_value());
    PlayerSettings s = read_player_settings(&*store);
    CHECK(s.window_mode == platform::WindowMode::Borderless);
    CHECK_FALSE(s.vsync);
    CHECK(s.max_fps == 144u);
    CHECK(s.ui_scale == 1.5f);
    CHECK(s.color_filter == ColorFilter::Deuteranopia);
    CHECK(s.color_filter_mode == ColorFilterMode::Correct);
    CHECK(s.color_filter_strength == 0.75f);
    CHECK_FALSE(s.motion_blur);
    CHECK_FALSE(s.subtitles);
    CHECK(s.subtitle_size == 40.0f);
    CHECK(s.subtitle_background_opacity == 0.25f);
    CHECK(s.toggle_actions == std::vector<std::string>{"crouch", "aim"});
    REQUIRE(color_filter_of(s).has_value());
    CHECK(*color_filter_of(s) == color_filter_matrix(ColorFilter::Deuteranopia, ColorFilterMode::Correct, 0.75f));

    // A hand-edited file with out-of-range values: each one falls back to its default.
    for (const auto& [k, v] : std::initializer_list<std::pair<const char*, const char*>>{
             {"video.window_mode", R"("maximized")"}, {"video.max_fps", "20"}, {"ui.scale", "9"},
             {"accessibility.color_filter", R"("mono")"}, {"subtitle.size", "500"},
             {"input.toggle_actions", R"("crouch")"}}) {
        REQUIRE(store->set_setting(k, v).has_value());
    }
    s = read_player_settings(&*store);
    CHECK(s.window_mode == platform::WindowMode::Windowed);
    CHECK(s.max_fps == 0u);
    CHECK(s.ui_scale == 1.0f);
    CHECK(s.color_filter == ColorFilter::Off);
    CHECK_FALSE(color_filter_of(s).has_value());
    CHECK(s.subtitle_size == 32.0f);
    CHECK(s.toggle_actions.empty()); // an invalid list never keeps the previous one
    CHECK_FALSE(s.vsync); // valid keys are unaffected
    REQUIRE(store->set_setting("input.toggle_actions", "[]").has_value());
    CHECK(read_player_settings(&*store).toggle_actions.empty());

    // Headless window / device: applying display settings is a safe no-op.
    auto window = platform::create_window({.headless = true});
    REQUIRE(window.has_value());
    auto device = rhi::create_rhi_device({.headless = true, .enable_validation = true});
    if (device) {
        SwapchainBlitter blitter;
        PlayerSettings prev = s;
        prev.width = 800;
        s.width = 1024;
        s.height = 768;
        apply_display_settings(s, nullptr, **window, **device, blitter);
        apply_display_settings(s, &prev, **window, **device, blitter);
        CHECK_FALSE(blitter.filter_active());
        CHECK((*device)->validation_error_count() == 0u);
    }
}

TEST_CASE("Loading overlay: a valid ctx.ui tree with done / total and a proportional bar",
          "[player][loading][ecr-u08]") {
    auto quarter = parse_ui_tree(loading_tree_json({.done = 1, .total = 4, .finished = false}));
    REQUIRE(quarter.has_value());
    REQUIRE(quarter->children.size() == 3u);
    CHECK(quarter->children[1].text.find("1 / 4") != std::string::npos);
    const auto& track = quarter->children[2];
    REQUIRE(track.children.size() == 1u);
    CHECK(track.children[0].size[0] == 225.0f);
    auto empty = parse_ui_tree(loading_tree_json({.done = 0, .total = 0}));
    REQUIRE(empty.has_value());
    CHECK(empty->children[2].children[0].size[0] == 900.0f);
}

TEST_CASE("Loading screen: Escape and window close end it, other keys do not",
          "[player][loading][ecr-u08]") {
    platform::Event esc;
    esc.type = platform::EventType::KeyDown;
    esc.key_code = 27;
    CHECK(loading_event_quits(esc));
    platform::Event quit;
    quit.type = platform::EventType::Quit;
    CHECK(loading_event_quits(quit));
    platform::Event w;
    w.type = platform::EventType::KeyDown;
    w.key_code = 'w';
    CHECK_FALSE(loading_event_quits(w));
    esc.type = platform::EventType::KeyUp;
    CHECK_FALSE(loading_event_quits(esc));
}

// ECR-U01 acceptance: anchor/stack layout at six resolutions, hostile ctx.ui JSON, HUD tree and
// toast lifetime, world prompt projection/edge clamp/fade, compass/minimap math, dynamic Hangul
// glyphs with a 4K re-bake and the GPU composite of a UI tree.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "player_hud.hpp"
#include "player_ui_font.hpp"
#include "player_ui_layout.hpp"
#include "player_ui_widgets.hpp"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <iostream>
#include <string>
#include <vector>

using namespace yr;
using namespace yr::player;
using Catch::Approx;

namespace {

/// Monospace stand-in for ImGui text metrics.
const UiTextMeasure kMeasure = [](std::string_view text, f32 px, f32) {
    return std::array<f32, 2>{static_cast<f32>(text.size()) * px * 0.5f, px};
};

UiNode parse_ok(std::string_view json) {
    auto r = parse_ui_tree(json);
    INFO(json);
    REQUIRE(r.has_value());
    return std::move(*r);
}

script::ScriptUiCommand draw_cmd(std::string id, std::string json) {
    return {.kind = script::ScriptUiCommand::Kind::Draw, .id = std::move(id), .json = std::move(json)};
}

/// Camera at the origin looking down -Z; 90 degree vertical FOV; clip.w = -z.
runtime::CameraView forward_camera(f32 aspect) {
    runtime::CameraView c;
    c.view_proj = {1.0f / aspect, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, -1, 0, 0, 0.1f, 0};
    c.valid = true;
    return c;
}

std::string nested(int levels) {
    std::string s;
    for (int i = 0; i < levels; ++i) s += R"({"type":"panel","children":[)";
    s += R"({"type":"panel"})";
    for (int i = 0; i < levels; ++i) s += "]}";
    return s;
}

} // namespace

TEST_CASE("UI layout: nine anchors stay on screen with the right size at six resolutions",
          "[player][ui][layout][ecr-u01]") {
    const std::pair<u32, u32> screens[] = {{1280, 720}, {1920, 1080}, {2560, 1440},
                                           {3840, 2160}, {1920, 1200}, {2560, 1080}};
    for (const auto& [w, h] : screens) {
        for (const f32 user : {0.5f, 1.0f, 2.0f}) {
            const f32 scale = ui_scale_for(w, h, user);
            CHECK(scale == Approx(std::min(w / 1920.0f, h / 1080.0f) * user));
            for (int i = 0; i < 9; ++i) {
                const f32 ax = static_cast<f32>(i % 3) * 0.5f;
                const f32 ay = static_cast<f32>(i / 3) * 0.5f;
                const UiNode node = parse_ok(std::format(
                    R"({{"type":"panel","anchor":[{},{}],"size":[200,100],"background":[1,0,0,1]}})", ax, ay));
                std::vector<UiLayoutItem> out;
                layout_ui(node, {0, 0, static_cast<f32>(w), static_cast<f32>(h)}, scale, kMeasure, out);
                REQUIRE(out.size() == 1u);
                const UiRect r = out[0].rect;
                INFO(w << "x" << h << " user " << user << " anchor " << ax << "," << ay);
                CHECK(r.w == Approx(200.0f * scale));
                CHECK(r.w / r.h == Approx(2.0f)); // aspect preserved
                CHECK(r.x >= -0.01f);
                CHECK(r.y >= -0.01f);
                CHECK(r.x + r.w <= static_cast<f32>(w) + 0.01f);
                CHECK(r.y + r.h <= static_cast<f32>(h) + 0.01f);
                CHECK(r.x == Approx(ax * (static_cast<f32>(w) - r.w)).margin(0.01));
                CHECK(r.y == Approx(ay * (static_cast<f32>(h) - r.h)).margin(0.01));
            }
        }
    }
}

TEST_CASE("UI layout: stacks place children in order with gap, padding and cross alignment",
          "[player][ui][layout][ecr-u01]") {
    const UiNode column = parse_ok(R"({"type":"stack","direction":"column","gap":10,"padding":5,"align":"center",
        "children":[{"type":"panel","size":[100,20]},{"type":"panel","size":[50,30]},{"type":"text","text":"abcd","fontSize":20}]})");
    std::vector<UiLayoutItem> out;
    layout_ui(column, {0, 0, 1920, 1080}, 1.0f, kMeasure, out);
    REQUIRE(out.size() == 4u);
    CHECK(out[0].rect.w == Approx(110.0f));             // widest child + padding
    CHECK(out[0].rect.h == Approx(20 + 30 + 20 + 20 + 10)); // children + 2 gaps + padding
    CHECK(out[1].rect.x == Approx(5.0f));
    CHECK(out[1].rect.y == Approx(5.0f));
    CHECK(out[2].rect.x == Approx(5.0f + 25.0f)); // centred: (100 - 50) / 2
    CHECK(out[2].rect.y == Approx(5.0f + 20.0f + 10.0f));
    CHECK(out[3].rect.y == Approx(5.0f + 20.0f + 10.0f + 30.0f + 10.0f));
    CHECK(out[3].rect.w == Approx(40.0f)); // measured text

    const UiNode row = parse_ok(R"({"type":"stack","direction":"row","gap":4,"align":"end","anchor":[1,1],
        "children":[{"type":"panel","size":[10,40]},{"type":"panel","size":[20,10]}]})");
    out.clear();
    layout_ui(row, {0, 0, 1920, 1080}, 2.0f, kMeasure, out);
    REQUIRE(out.size() == 3u);
    CHECK(out[0].rect.x + out[0].rect.w == Approx(1920.0f)); // bottom-right anchored
    CHECK(out[0].rect.y + out[0].rect.h == Approx(1080.0f));
    CHECK(out[2].rect.x == Approx(out[1].rect.x + 20.0f + 8.0f));
    CHECK(out[2].rect.y + out[2].rect.h == Approx(1080.0f)); // aligned to the end
}

TEST_CASE("UI parse: broken, oversized and hostile trees are rejected", "[player][ui][parse][ecr-u01]") {
    CHECK(parse_ui_tree(R"({"type":"compass","anchor":[0.5,0],"markers":[{"worldPos":[1,2,3],"label":"A"}]})"));
    CHECK(parse_ui_tree(nested(15)).has_value());
    const std::string bad[] = {
        "{",
        "",
        std::string(100000, '['),
        nested(17),                                     // deeper than 16
        R"({"type":"button"})",                        // unknown type
        R"({"type":"panel","bogus":1})",               // unknown key
        R"({"type":"panel","size":[1e999,1]})",        // non-finite
        R"({"type":"panel","size":[-5,1]})",           // out of range
        R"({"type":"text","text":"x","fontSize":0})",  // out of range
        R"({"type":"compass","fovDeg":1000})",
        "{\"type\":\"text\",\"text\":\"" + std::string(kUiMaxJsonBytes, 'a') + "\"}", // > 256 KiB
    };
    for (const auto& json : bad) {
        INFO(json.substr(0, 80));
        CHECK_FALSE(parse_ui_tree(json).has_value());
    }
    std::string many = R"({"type":"panel","children":[)";
    for (u32 i = 0; i < kUiMaxNodes; ++i) many += std::string(i ? "," : "") + R"({"type":"panel"})";
    CHECK_FALSE(parse_ui_tree(many + "]}").has_value()); // 513 nodes
}

TEST_CASE("HUD: ctx.ui trees upsert/remove/clear, invalid trees are counted, toasts expire",
          "[player][hud][ui][ecr-u01]") {
    PlayerHudOverlay hud;
    using Kind = script::ScriptUiCommand::Kind;
    const std::vector<script::ScriptUiCommand> first = {
        draw_cmd("a", R"({"type":"text","text":"1"})"), draw_cmd("b", R"({"type":"panel"})"),
        draw_cmd("bad", R"({"type":"nope"})"), {.kind = Kind::Toast, .json = "hello", .seconds = 1.0f}};
    CHECK(hud.apply_ui_commands(first) == 1u);
    CHECK(hud.ui_tree_count() == 2u);
    CHECK(hud.find_ui_tree("bad") == nullptr);
    CHECK(hud.apply_ui_commands(std::vector{draw_cmd("a", R"({"type":"text","text":"2"})")}) == 0u);
    REQUIRE(hud.find_ui_tree("a") != nullptr);
    CHECK(hud.find_ui_tree("a")->root.text == "2");
    CHECK(hud.ui_tree_count() == 2u);
    hud.apply_ui_commands(std::vector{script::ScriptUiCommand{.kind = Kind::Remove, .id = "b"}});
    CHECK(hud.ui_tree_count() == 1u);

    REQUIRE(hud.toasts().size() == 1u);
    hud.update({.dt = 0.6f});
    hud.update({.dt = std::nanf("")}); // ignored
    CHECK(hud.toasts().size() == 1u);
    hud.update({.dt = 0.6f});
    CHECK(hud.toasts().empty());

    hud.apply_ui_commands(std::vector{script::ScriptUiCommand{.kind = Kind::Clear}});
    CHECK(hud.ui_tree_count() == 0u);
}

TEST_CASE("HUD: toasts and trees are capped", "[player][hud][ui][ecr-u01]") {
    PlayerHudOverlay hud;
    using Kind = script::ScriptUiCommand::Kind;
    std::vector<script::ScriptUiCommand> cmds;
    for (int i = 0; i < 40; ++i) cmds.push_back({.kind = Kind::Toast, .json = std::to_string(i)});
    for (int i = 0; i < 70; ++i) cmds.push_back(draw_cmd("t" + std::to_string(i), R"({"type":"panel"})"));
    CHECK(hud.apply_ui_commands(cmds) == 6u); // trees past the cap are rejected
    REQUIRE(hud.toasts().size() == kMaxToasts);
    CHECK(hud.toasts().front().text == "8"); // the oldest toasts made room
    CHECK(hud.toasts().back().text == "39");
    CHECK(hud.ui_tree_count() == kMaxUiTrees);
    CHECK(hud.find_ui_tree("t64") == nullptr);
    // At the cap an existing id still updates in place.
    CHECK(hud.apply_ui_commands(std::vector{draw_cmd("t0", R"({"type":"text","text":"x"})")}) == 0u);
    CHECK(hud.find_ui_tree("t0")->root.text == "x");
}

TEST_CASE("UI font cache: common Hangul is pre-registered, rare syllables trigger a rebuild",
          "[player][ui][font][ecr-u01]") {
    UiFontCache fonts;
    CHECK(fonts.requested(U'이')); // U+C774
    CHECK(fonts.requested(U'다')); // U+B2E4
    CHECK_FALSE(fonts.requested(U'뷁'));
    ImFontAtlas atlas;
    CHECK(fonts.build_if_needed(atlas)); // first bake
    CHECK((atlas.Fonts[0]->GetFontBaked(atlas.Fonts[0]->LegacySize)->FindGlyphNoFallback(static_cast<ImWchar>(0xC774)) != nullptr ||
          !std::filesystem::exists("C:/Windows/Fonts/malgun.ttf")));
    // An everyday sentence (U+C548 U+B155 U+D558 U+C138 U+C694) needs no rebuild ...
    fonts.request("안녕하세요", 24.0f);
    CHECK_FALSE(fonts.build_if_needed(atlas));
    // ... a rare syllable does.
    fonts.request("뷁", 24.0f);
    CHECK(fonts.build_if_needed(atlas));
    CHECK(fonts.requested(U'뷁'));
}

TEST_CASE("World prompts: centre, edge clamp, behind the camera and distance fade", "[player][ui][prompt][ecr-u01]") {
    constexpr f32 kW = 1920.0f;
    constexpr f32 kH = 1080.0f;
    constexpr f32 kMargin = 40.0f;
    const runtime::CameraView cam = forward_camera(kW / kH);
    auto place = [&](std::array<f32, 3> p, bool clamp = true) {
        return place_world_prompt(cam, p, kW, kH, kMargin, 15.0f, 25.0f, clamp);
    };

    const auto centre = place({0, 0, -5});
    CHECK(centre.visible);
    CHECK_FALSE(centre.clamped);
    CHECK(centre.x == Approx(kW / 2));
    CHECK(centre.y == Approx(kH / 2));
    CHECK(centre.alpha == 1.0f);
    CHECK(centre.distance == Approx(5.0f));
    CHECK(place({0, 2, -5}).y < kH / 2); // up is up

    const auto left = place({-100, 0, -5});
    CHECK(left.clamped);
    CHECK(left.x == Approx(kMargin));
    CHECK(std::cos(left.arrow_rad) < -0.99f);
    const auto right = place({100, 0, -5});
    CHECK(right.x == Approx(kW - kMargin));
    CHECK_FALSE(place({100, 0, -5}, false).visible); // no clamping: hidden

    const auto behind = place({0, 0, 5});
    CHECK(behind.clamped);
    CHECK(behind.x == Approx(kW / 2));
    CHECK(behind.y == Approx(kH - kMargin)); // straight behind -> bottom centre
    const auto behind_right = place({3, 0, 5});
    CHECK(behind_right.clamped);
    CHECK(behind_right.x == Approx(kW - kMargin)); // no mirroring to the left
    const auto side = place({1, 0, 0}); // w == 0
    CHECK(side.clamped);
    CHECK(std::isfinite(side.x));
    CHECK(side.x == Approx(kW - kMargin));

    CHECK(place({0, 0, -20}).alpha == Approx(0.5f));
    CHECK(place({0, 0, -30}).alpha == 0.0f);
}

TEST_CASE("Compass, minimap and UI image paths", "[player][ui][compass][ecr-u01]") {
    const std::array<f32, 3> o{0, 0, 0};
    CHECK(bearing_deg(o, {0, 0, -10}) == Approx(0.0f).margin(1e-4));
    CHECK(bearing_deg(o, {10, 0, 0}) == Approx(90.0f));
    CHECK(bearing_deg(o, {0, 0, 10}) == Approx(180.0f));
    CHECK(bearing_deg(o, {-10, 0, 0}) == Approx(270.0f));
    CHECK(compass_offset(0, 90, 180).value() == Approx(0.5f));
    CHECK(compass_offset(0, 270, 180).value() == Approx(-0.5f));
    CHECK(compass_offset(90, 90, 180).value() == Approx(0.0f).margin(1e-5));
    CHECK(compass_offset(270, 0, 180).value() == Approx(0.5f));
    CHECK_FALSE(compass_offset(180, 0, 180).has_value());
    CHECK(compass_offset(350, 10, 90).value() == Approx(20.0f / 90.0f)); // wraps through north

    const auto uv = minimap_uv({25, 0, -50}, {-50, -50}, {50, 50});
    CHECK(uv[0] == Approx(0.75f));
    CHECK(uv[1] == Approx(0.0f));

    const std::filesystem::path dir = "C:/game/scenes";
    CHECK(resolve_ui_image(dir, "ui/map.png").has_value());
    CHECK(resolve_ui_image(dir, "ui/MAP.PNG").has_value());
    CHECK_FALSE(resolve_ui_image(dir, "../secret.png"));
    CHECK_FALSE(resolve_ui_image(dir, "ui/../../x.png"));
    CHECK_FALSE(resolve_ui_image(dir, "C:/Windows/x.png"));
    CHECK_FALSE(resolve_ui_image(dir, "/abs.png"));
    CHECK_FALSE(resolve_ui_image(dir, "ui/map.exe"));
    CHECK_FALSE(resolve_ui_image({}, "ui/map.png"));
}

TEST_CASE("HUD GPU: UI trees composite over the frame, subtitles follow the settings, Hangul bakes on demand",
          "[player][hud][ui][gpu][ecr-u01]") {
    auto device_res = rhi::create_rhi_device({.headless = true, .enable_validation = true});
    if (!device_res) {
        SKIP("Headless Vulkan unavailable: " << device_res.error().message);
    }
    rhi::IRhiDevice& device = **device_res;
    constexpr u32 kW = 384;
    constexpr u32 kH = 216;
    auto tex = device.create_texture(
        {.width = kW, .height = kH, .format = rhi::Format::RGBA8_UNORM, .render_target = true, .debug_name = "ui_target"});
    REQUIRE(tex.has_value());
    PlayerHudOverlay hud;
    if (auto init = hud.initialize(device); !init) {
        SKIP("HUD overlay unavailable (shaders?): " << init.error().message);
    }
    const std::vector<u8> black(static_cast<std::size_t>(kW) * kH * 4u, 0);
    auto frame_at = [&](u32 w, u32 h, rhi::TextureHandle target) {
        if (!target.is_valid()) {
            REQUIRE(device.upload_texture(*tex, black).has_value());
            target = *tex;
        }
        REQUIRE(hud.render(device, target, rhi::Format::RGBA8_UNORM, w, h).has_value());
        device.wait_idle();
    };
    auto frame = [&] { frame_at(kW, kH, {}); };
    auto pixels = [&] {
        auto px = device.readback_texture(*tex);
        REQUIRE(px.has_value());
        return *px;
    };
    auto at = [](const std::vector<u8>& px, u32 x, u32 y) { return &px[(static_cast<std::size_t>(y) * kW + x) * 4u]; };

    // A red panel centred on the 1080p virtual canvas (scale 0.2 here).
    hud.apply_ui_commands(std::vector{draw_cmd(
        "box", R"({"type":"panel","anchor":[0.5,0.5],"size":[400,200],"background":[1,0,0,1]})")});
    frame();
    auto px = pixels();
    CHECK(at(px, kW / 2, kH / 2)[0] == 255);
    CHECK(at(px, kW / 2, kH / 2)[1] == 0);
    CHECK(at(px, 2, 2)[0] == 0); // outside the panel: untouched
    hud.apply_ui_commands(std::vector{script::ScriptUiCommand{.kind = script::ScriptUiCommand::Kind::Clear}});

    // Subtitles: drawn when enabled, nothing at all when disabled.
    hud.apply_ui_commands(std::vector{draw_cmd(
        "sub", R"({"type":"subtitle","anchor":[0.5,1],"offset":[0,-40],"text":"subtitle text","align":"center"})")});
    hud.set_options({.subtitles = true, .subtitle_size = 48.0f, .subtitle_background_opacity = 1.0f});
    frame();
    CHECK((pixels() != black));
    CHECK(hud.find_ui_tree("sub")->root.font_size == 48.0f); // restyled from the settings
    hud.set_options({.subtitles = false});
    frame();
    CHECK((pixels() == black));
    hud.set_options({});

    // Dynamic Hangul: a rare syllable is baked once some tree shows it.
    if (std::filesystem::exists("C:/Windows/Fonts/malgun.ttf")) {
        constexpr char32_t kRare = 0xBDC1; // U+BDC1
        hud.apply_ui_commands(std::vector{draw_cmd("ko", R"({"type":"text","text":"\ubdc1 \ud14c\uc2a4\ud2b8","fontSize":32})")});
        frame();
        CHECK(hud.font_has_glyph(kRare));
        CHECK(hud.font_has_glyph(0xD14C)); // U+D14C
        CHECK(hud.font_baked_px() <= 24.0f); // 32 virtual px at scale 0.2: small bucket

        // 4K: 32 virtual px at scale 2 -> the atlas is re-baked at 64 px.
        auto big = device.create_texture({.width = 3840,
                                          .height = 2160,
                                          .format = rhi::Format::RGBA8_UNORM,
                                          .render_target = true,
                                          .debug_name = "ui_4k"});
        REQUIRE(big.has_value());
        frame_at(3840, 2160, *big);
        CHECK(hud.font_baked_px() == 64.0f);
        CHECK(hud.font_has_glyph(kRare));
        device.destroy_texture(*big);
    }

    // ~100 nodes: CPU cost of one HUD frame (logged; the 0.5 ms budget is a release-build check).
    std::string many = R"({"type":"stack","anchor":[0,0],"children":[)";
    for (int i = 0; i < 100; ++i) many += std::format(R"({}{{"type":"text","text":"item {}","fontSize":16}})", i ? "," : "", i);
    hud.apply_ui_commands(std::vector{draw_cmd("many", many + "]}")});
    frame(); // warm-up (glyph bake)
    const auto t0 = std::chrono::steady_clock::now();
    frame();
    const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::cout << "[ui] 100-node HUD frame (debug, incl. GPU wait): " << ms << " ms\n";
    CHECK(ms < 250.0);
    CHECK(device.validation_error_count() == 0u);

    hud.destroy(device);
    device.destroy_texture(*tex);
}

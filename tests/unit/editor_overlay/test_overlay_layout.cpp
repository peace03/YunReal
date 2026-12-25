// Phase I-3: overlay layout (nothing covers anything), the message area, and the Korean font.
#include "yunreal/editor_overlay/editor_overlay.hpp"
#include "yunreal/editor_overlay/tool_style.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <catch2/catch_test_macros.hpp>
#include <imgui.h>
#include <imgui_internal.h>

#include <array>
#include <string>
#include <vector>

using namespace yr;
using namespace yr::editor_overlay;

namespace {

[[nodiscard]] bool overlap(const OverlayRect& a, const OverlayRect& b) {
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

struct Size {
    f32 w;
    f32 h;
};
constexpr std::array<Size, 4> kSizes{{{1280, 720}, {1920, 1080}, {2560, 1080}, {3440, 1440}}};

} // namespace

TEST_CASE("Overlay layout: no subset of the panels overlaps", "[editor_overlay][i3]") {
    EditorOverlay overlay;
    REQUIRE(overlay.find_panel("transform_gizmo") != nullptr); // registers the default panels
    std::vector<PanelDock> all;
    for (const auto& p : overlay.panels()) {
        all.push_back(p->dock());
        CHECK(p->dock().column != PanelDock::Column::Floating);
    }
    REQUIRE(all.size() == 7u);
    for (const Size s : kSizes) {
        for (const f32 bottom : {0.0f, 104.0f}) { // with and without four error lines
            for (u32 mask = 1; mask < (1u << all.size()); ++mask) {
                std::vector<PanelDock> docks;
                for (usize i = 0; i < all.size(); ++i) {
                    if ((mask >> i) & 1u) docks.push_back(all[i]);
                }
                const auto r = layout_panels(docks, s.w, s.h, 40.0f, bottom);
                REQUIRE(r.size() == docks.size());
                for (usize i = 0; i < r.size(); ++i) {
                    INFO(s.w << "x" << s.h << " mask " << mask << " panel " << i);
                    REQUIRE(r[i].x >= tool_style::kGap);
                    REQUIRE(r[i].x + r[i].w <= s.w - tool_style::kGap);
                    REQUIRE(r[i].y >= 40.0f + tool_style::kGap);
                    REQUIRE(r[i].y + r[i].h <= s.h - bottom - tool_style::kGap);
                    REQUIRE(r[i].w >= 280.0f);
                    REQUIRE(r[i].h >= 72.0f);
                    for (usize j = 0; j < i; ++j) REQUIRE_FALSE(overlap(r[i], r[j]));
                }
            }
        }
    }
    // A floating panel keeps its own placement.
    const std::array<PanelDock, 1> floating{};
    CHECK(layout_panels(floating, 1280.0f, 720.0f, 40.0f, 0.0f)[0] == OverlayRect{});
}

TEST_CASE("Bundled tool font has Hangul, Latin-1 and kana", "[editor_overlay][i3][font]") {
    REQUIRE_FALSE(tool_style::korean_font_path().empty());
    ImGuiContext* previous = ImGui::GetCurrentContext();
    ImGuiContext* ctx = ImGui::CreateContext();
    ImGui::SetCurrentContext(ctx);
    REQUIRE(tool_style::add_font(*ImGui::GetIO().Fonts));
    ImFont* font = ImGui::GetIO().Fonts->Fonts[0];
    // U+AC00, U+D7A3, U+BDC1 (rare), a-umlaut, sharp s, hiragana a, multiplication sign
    for (const ImWchar c : {0xAC00, 0xD7A3, 0xBDC1, 0xE4, 0xDF, 0x3042, 0xD7}) CHECK(font->IsGlyphInFont(c));
    ImGui::DestroyContext(ctx);
    ImGui::SetCurrentContext(previous);
}

TEST_CASE("Overlay top bar is one row high: the scene shows right below it", "[editor_overlay][gpu][i3]") {
    runtime::EngineRuntime rt;
    runtime::RuntimeConfig cfg{};
    cfg.headless = true;
    cfg.enable_validation = true;
    cfg.width = 1920;
    cfg.height = 1080;
    cfg.enable_scripts = false;
    if (auto init = rt.initialize(cfg); !init) SKIP("Headless Vulkan unavailable: " << init.error().message);
    auto* dev = rt.rhi_device();
    EditorOverlay overlay;
    overlay.set_enabled(true);
    REQUIRE(overlay.find_panel("transform_gizmo") != nullptr); // registers the default panels
    for (const auto& p : overlay.panels()) p->set_visible(false);
    const auto differs_from_scene = [&](u32 y) {
        REQUIRE(rt.render_frame().has_value());
        const auto scene = dev->readback_texture(rt.last_lit_texture());
        OverlayRenderParams p{};
        p.world = &rt.world();
        p.color_target = rt.last_lit_texture();
        p.width = cfg.width;
        p.height = cfg.height;
        REQUIRE(overlay.render(*dev, p).has_value());
        const auto drawn = dev->readback_texture(rt.last_lit_texture());
        REQUIRE(scene.has_value());
        REQUIRE(drawn.has_value());
        const usize at = (usize{y} * cfg.width + 1800u) * 4u;
        return (*scene)[at] != (*drawn)[at] || (*scene)[at + 1] != (*drawn)[at + 1];
    };
    (void)differs_from_scene(20); // the height is measured on the first frame
    CHECK(differs_from_scene(20));
    CHECK_FALSE(differs_from_scene(44));
    CHECK(dev->validation_error_count() == 0u);
    overlay.shutdown(dev);
    rt.shutdown();
}

TEST_CASE("Overlay messages stay visible and Korean glyphs are uploaded on demand", "[editor_overlay][gpu][i3]") {
    runtime::EngineRuntime rt;
    runtime::RuntimeConfig cfg{};
    cfg.headless = true;
    cfg.enable_validation = true;
    cfg.width = 1280;
    cfg.height = 720;
    cfg.enable_scripts = false;
    if (auto init = rt.initialize(cfg); !init) SKIP("Headless Vulkan unavailable: " << init.error().message);
    auto* dev = rt.rhi_device();
    EditorOverlay overlay;
    overlay.set_enabled(true);
    REQUIRE(overlay.find_panel("transform_gizmo") != nullptr); // registers the default panels
    REQUIRE(overlay.panels().size() == 7u);
    for (const auto& p : overlay.panels()) p->set_visible(true);

    std::vector<std::string> alerts;
    // Pixels that are light red (the message text) in the bottom rows.
    const auto draw = [&] {
        for (int i = 0; i < 3; ++i) {
            REQUIRE(rt.render_frame().has_value());
            OverlayRenderParams p{};
            p.world = &rt.world();
            p.commands = &rt.edit_commands();
            p.color_target = rt.last_lit_texture();
            p.depth_target = rt.aov_texture("depth");
            p.width = cfg.width;
            p.height = cfg.height;
            p.alerts = alerts;
            REQUIRE(overlay.render(*dev, p).has_value());
        }
        const auto px = dev->readback_texture(rt.last_lit_texture());
        REQUIRE(px.has_value());
        usize red = 0;
        for (usize i = usize{1280} * 640u * 4u; i < px->size(); i += 4u) {
            red += (*px)[i] > 200u && (*px)[i + 1] > 130u && (*px)[i + 1] < 215u && (*px)[i + 2] > 130u && (*px)[i + 2] < 215u;
        }
        return red;
    };
    CHECK(draw() < 20u);
    alerts = {"[hot reload] material: " + std::string(400, 'x')}; // longer than the screen is wide
    const usize latin = draw();
    CHECK(latin > 1000u);
    // New syllables on later frames: the texture grows and is replaced without validation errors.
    alerts.emplace_back("[hot reload] script: \xEA\xB0\x80\xEB\x82\x98\xEB\x8B\xA4\xEB\x9D\xBC\xEB\xA7\x88\xEB\xB0\x94\xEC\x82\xAC");
    CHECK(draw() > latin + 200u);
    std::string many;
    for (u32 c = 0xAC00; c < 0xAC00 + 11172u; c += 14u) {
        many += static_cast<char>(0xE0 | (c >> 12u));
        many += static_cast<char>(0x80 | ((c >> 6u) & 0x3Fu));
        many += static_cast<char>(0x80 | (c & 0x3Fu));
        if (many.size() % 240u == 0u) {
            alerts.back() = many;
            many.clear();
            (void)draw();
        }
    }
    CHECK(dev->validation_error_count() == 0u);
    overlay.shutdown(dev);
    CHECK(dev->validation_error_count() == 0u);
    rt.shutdown();
}

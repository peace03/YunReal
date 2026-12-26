// Split view of the editor viewport: nothing while off, pixel-exact sides, divider drag, page export. No window.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/core/source_path.hpp"
#include "yunreal/editor/editor_app.hpp"

#include <imgui_internal.h>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <vector>

namespace {

namespace fs = std::filesystem;
using yr::runtime::DebugView;
using Image = std::vector<yr::u8>;

struct SplitEditor {
    yr::editor::EditorApp app;

    [[nodiscard]] bool start(yr::u32 width, yr::u32 height) {
        const fs::path repo = yr::source_path(__FILE__).parent_path().parent_path().parent_path().parent_path();
        yr::editor::EditorConfig cfg{};
        cfg.headless = true;
        cfg.enable_audio = false;
        cfg.width = width;
        cfg.height = height;
        cfg.initial_scene = repo / "samples/03_vertical_slice/scenes/arena.yun.scene.json";
        return app.initialize(cfg).has_value();
    }
    void frames(int n) {
        for (int i = 0; i < n; ++i) REQUIRE(app.tick_and_render_frame().has_value());
    }
    [[nodiscard]] Image pixels() {
        auto rgba = app.readback_composite_rgba8();
        REQUIRE(rgba.has_value());
        return std::move(*rgba);
    }
    /// Image rectangle of the viewport panel (2 px window padding).
    [[nodiscard]] static ImRect viewport() {
        const ImGuiWindow* w = ImGui::FindWindowByName("3D Viewport");
        REQUIRE(w != nullptr);
        return w->WorkRect;
    }
    void mouse(float x, float y, bool down) {
        ImGui::GetIO().AddMousePosEvent(x, y);
        ImGui::GetIO().AddMouseButtonEvent(0, down);
        frames(2);
    }
    /// Optional review captures: YR_SPLIT_SHOTS=<folder>.
    void shot(const std::string& name) {
        if (const char* out = std::getenv("YR_SPLIT_SHOTS"); out != nullptr) {
            REQUIRE(app.export_composite_png(fs::path(out) / name).has_value());
        }
    }
};

/// Pixels that differ in columns [x0, x1) of `rect`.
[[nodiscard]] std::size_t differing(const Image& a, const Image& b, std::size_t width, const ImRect& rect, float x0, float x1) {
    REQUIRE(a.size() == b.size());
    std::size_t n = 0;
    for (auto y = static_cast<std::size_t>(rect.Min.y); y < static_cast<std::size_t>(rect.Max.y); ++y) {
        for (auto x = static_cast<std::size_t>((std::max)(x0, rect.Min.x)); x < static_cast<std::size_t>((std::min)(x1, rect.Max.x)); ++x) {
            const std::size_t i = (y * width + x) * 4u;
            n += a[i] != b[i] || a[i + 1u] != b[i + 1u] || a[i + 2u] != b[i + 2u] ? 1u : 0u;
        }
    }
    return n;
}

} // namespace

TEST_CASE("Editor split view: off is untouched, the right side stays the final render", "[editor][split_view][gpu]") {
    SplitEditor plain, split; // two editors in step: temporal effects make frame N comparable only to frame N
    constexpr yr::u32 kW = 1280, kH = 720;
    if (!plain.start(kW, kH)) SKIP("Headless Vulkan editor unavailable");
    REQUIRE(split.start(kW, kH));
    const auto step = [&](int n) {
        plain.frames(n);
        split.frames(n);
    };
    step(4);
    const ImRect rect = SplitEditor::viewport();
    REQUIRE(rect.GetWidth() > 400.0f);
    CHECK(split.app.runtime().debug_view() == DebugView::Off);
    CHECK(differing(plain.pixels(), split.pixels(), kW, rect, rect.Min.x, rect.Max.x) == 0u);

    for (const DebugView view : {DebugView::Clay, DebugView::Wireframe}) {
        split.app.runtime().set_debug_view(view);
        for (const float position : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}) {
            split.app.set_split_position(position);
            step(2);
            const Image a = plain.pixels(), b = split.pixels();
            const float x = std::round(rect.Min.x + rect.GetWidth() * position);
            INFO("view " << static_cast<int>(view) << " at " << position);
            // Outside the divider (knob radius 13) and above the name tags every pixel of the right side is the final render.
            ImRect body = rect;
            body.Max.y -= 40.0f;
            CHECK(differing(a, b, kW, body, x + 14.0f, body.Max.x) == 0u);
            if (position > 0.0f) {
                const float area = (x - 14.0f - body.Min.x) * body.GetHeight();
                CHECK(static_cast<float>(differing(a, b, kW, body, body.Min.x, x - 14.0f)) > 0.5f * area);
            }
            split.shot((view == DebugView::Clay ? "clay_" : "wireframe_") + std::to_string(static_cast<int>(position * 100.0f)) + ".png");
        }
    }
    split.app.runtime().set_debug_view(DebugView::Off);
    step(2);
    CHECK(differing(plain.pixels(), split.pixels(), kW, rect, rect.Min.x, rect.Max.x) == 0u);
    CHECK(split.app.last_metrics().validation_errors == 0);
}

TEST_CASE("Editor split view: dragging the divider, menu and page export", "[editor][split_view][gpu]") {
    SplitEditor e;
    if (!e.start(1920, 1080)) SKIP("Headless Vulkan editor unavailable");
    e.app.select_entity("hero_drone");
    e.frames(3);
    CHECK_FALSE(e.app.export_split_compare().has_value()); // nothing to compare while off
    e.app.runtime().set_debug_view(DebugView::Clay);
    e.frames(2);

    const ImRect rect = SplitEditor::viewport();
    const float y = rect.Min.y + 0.8f * rect.GetHeight();
    const auto x_at = [&](float share) { return rect.Min.x + share * rect.GetWidth(); };
    const auto edits = e.app.live_sync_count();
    e.mouse(x_at(0.5f) + 6.0f, y, false);
    e.mouse(x_at(0.5f) + 6.0f, y, true); // grabbed off centre: no jump
    CHECK(e.app.split_position() == Catch::Approx(0.5f));
    e.mouse(x_at(0.3f) + 6.0f, y, true);
    CHECK(e.app.split_position() == Catch::Approx(0.3f).margin(0.002));
    e.mouse(rect.Min.x - 200.0f, y, true);
    CHECK(e.app.split_position() == 0.0f);
    e.mouse(rect.Min.x - 200.0f, y, false);
    e.mouse(rect.Min.x + 4.0f, y, false); // still reachable at the edge
    e.mouse(rect.Min.x + 4.0f, y, true);
    e.mouse(x_at(0.6f), y, true);
    e.mouse(x_at(0.6f), y, false);
    CHECK(e.app.split_position() == Catch::Approx(0.6f).margin(0.01));
    CHECK(e.app.live_sync_count() == edits); // the selected entity did not move

    const ImGuiWindow* toolbar = ImGui::FindWindowByName("Transport Toolbar");
    REQUIRE(toolbar != nullptr);
    ImGui::ActivateItemByID(const_cast<ImGuiWindow*>(toolbar)->GetID("###split_view"));
    e.frames(4);
    REQUIRE(ImGui::GetCurrentContext()->OpenPopupStack.Size > 0);
    e.shot("menu_1080p.png");

    const fs::path dir = fs::temp_directory_path() / ("yr_split_ui_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const char* keep = std::getenv("YR_SPLIT_SHOTS");
    const fs::path page = (keep != nullptr ? fs::path(keep) : dir) / "arena_clay.html";
    const auto saved = e.app.export_split_compare(page);
    INFO((saved ? std::string() : saved.error().message));
    REQUIRE(saved.has_value());
    CHECK(fs::file_size(*saved) > 6'000'000u); // two 1080p PNGs and the font
    e.frames(1);
    CHECK(e.app.last_metrics().validation_errors == 0);
    std::error_code ec;
    fs::remove_all(dir, ec);
}

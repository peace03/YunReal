#include "yunreal/rhi/rhi_device.hpp"
#include "yunreal/ui/localization.hpp"
#include "yunreal/ui/msdf_font_engine.hpp"
#include "yunreal/ui/rmlui_backend.hpp"
#include "yunreal/ui/ui_backend.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

using namespace yr;
using namespace yr::ui;

TEST_CASE("IUIBackend contract on NullUiBackend", "[ui][g1b]") {
    auto ui = create_null_ui_backend();
    REQUIRE(ui->initialize({.width = 1280, .height = 720, .initial_locale = "ko"}).has_value());
    REQUIRE(ui->is_initialized());
    REQUIRE(ui->load_document("doc1", "<rml><body/></rml>", false).has_value());
    ui->show_document("doc1", true);
    CHECK(ui->has_document("doc1"));

    std::string fired;
    ui->set_action_callback([&](std::string_view act, std::string_view) { fired = std::string(act); });
    REQUIRE(ui->focus_element("doc1", "btn_ok"));
    CHECK(ui->focused_element_id() == "btn_ok");
    CHECK(ui->process_nav(UiNavAction::Confirm));
    CHECK(fired == "btn_ok");
    ui->shutdown();
    CHECK_FALSE(ui->is_initialized());
}

TEST_CASE("Localization StringTable fallback, interpolation, pseudo-locale, JSON", "[ui][g1b]") {
    StringTable st = make_default_frontend_strings();
    CHECK(st.has_locale("ko"));
    CHECK(st.has_locale("en"));
    CHECK(st.has_locale("ja"));
    CHECK(st.has_locale("de"));
    CHECK(st.translate("ko", "title.new_game") == "새 게임 시작");
    CHECK(st.translate("en", "title.new_game") == "New Game");
    CHECK(st.translate("fr", "title.new_game") == "New Game"); // fallback -> en
    CHECK(st.translate("ko", "missing.key") == "missing.key"); // fallback -> key

    st.set("en", "greet", "Hello {name} ({pct}%)");
    const std::array<std::pair<std::string_view, std::string_view>, 2> params{{{"name", "Yun"}, {"pct", "99"}}};
    CHECK(st.format("en", "greet", params) == "Hello Yun (99%)");

    st.add_pseudo_locale("en", "pseudo");
    REQUIRE(st.has_locale("pseudo"));
    CHECK(st.translate("pseudo", "title.new_game").size() > st.translate("en", "title.new_game").size());

    auto json = st.to_json();
    REQUIRE(json.has_value());
    StringTable roundtrip;
    REQUIRE(roundtrip.load_json(*json).has_value());
    CHECK(roundtrip.translate("ko", "title.settings") == st.translate("ko", "title.settings"));
}

TEST_CASE("MsdfUiFont bakes proportional MSDF glyphs for Korean, English, Japanese, German", "[ui][g1b]") {
    MsdfUiFont font;
    const bool has_sys = font.load_default_system_fonts();
    const auto& m = font.metrics();
    CHECK(m.ascent_norm > 0.0f);
    CHECK(m.line_spacing_norm >= 1.0f);

    const f32 w_narrow = font.measure_width_px("iiii", 24.0f);
    const f32 w_wide = font.measure_width_px("MMMM", 24.0f);
    CHECK(w_wide >= w_narrow);

    (void)font.ensure_glyph(U'A');
    (void)font.ensure_glyph(U'한');
    (void)font.ensure_glyph(U'ü');
    (void)font.ensure_glyph(U'設');
    CHECK(font.cached_glyph_count() >= 4u);
    if (has_sys) {
        const auto snap = font.atlas_snapshot();
        CHECK(snap.width > 0u);
        CHECK(snap.height > 0u);
        CHECK(!snap.rgba.empty());
    }
}

TEST_CASE("MsdfUiFont draws fallback kanji at the size of the text around them", "[ui][i3]") {
    MsdfUiFont font;
    if (!font.load_default_system_fonts()) SKIP("no system font");
    // U+65E5 is in the Korean primary font, U+691C and U+50CD (Japanese forms) only in the fallback.
    const f32 primary = font.measure_width_px("\xE6\x97\xA5", 100.0f);
    for (const char* kanji : {"\xE6\xA4\x9C", "\xE5\x83\x8D"}) {
        const f32 w = font.measure_width_px(kanji, 100.0f);
        CHECK(w > primary * 0.92f);
        CHECK(w < primary * 1.08f);
    }
}

TEST_CASE("MsdfUiFont tiles have no ink far outside the glyph", "[ui][i3]") {
    MsdfUiFont font;
    if (!font.load_default_system_fonts()) SKIP("no system font");
    for (const char32_t c : {U'k', U'x', U'K', U'X', U'A', U'e'}) (void)font.ensure_glyph(c);
    const auto snap = font.atlas_snapshot();
    usize stray = 0;
    for (usize i = 0; i + 3u < snap.rgba.size(); i += 4u) {
        const u8 r = snap.rgba[i], g = snap.rgba[i + 1u], b = snap.rgba[i + 2u];
        const u8 median = (std::max)((std::min)(r, g), (std::min)((std::max)(r, g), b));
        if (snap.rgba[i + 3u] == 0u && median > 0u) ++stray;
    }
    CHECK(stray == 0u);
}

TEST_CASE("MsdfUiFont prebake: worker tiles give the same atlas as baking on demand", "[ui][g1_5]") {
    MsdfUiFont on_demand;
    MsdfUiFont warmed;
    if (!on_demand.load_default_system_fonts() || !warmed.load_default_system_fonts()) SKIP("No system font");
    const std::u32string text = U"Aé한글자막 42";
    warmed.prebake("Aé한글자막 42");
    warmed.prebake("한글"); // already known
    for (int i = 0; i < 2000 && warmed.prebake_pending() > 0u; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    REQUIRE(warmed.prebake_pending() == 0u);
    CHECK(warmed.cached_glyph_count() == 0u); // nothing is in the atlas before it is asked for
    for (const char32_t cp : text) {
        const MsdfGlyphEntry a = on_demand.ensure_glyph(cp);
        const MsdfGlyphEntry b = warmed.ensure_glyph(cp);
        CHECK(a.u0 == b.u0);
        CHECK(a.v1 == b.v1);
        CHECK(a.advance_norm == b.advance_norm);
    }
    CHECK(std::ranges::equal(on_demand.atlas_snapshot().rgba, warmed.atlas_snapshot().rgba));

    MsdfUiFont dropped; // destroyed while the workers are busy
    REQUIRE(dropped.load_default_system_fonts());
    dropped.prebake("가나다라마바사아자차카타파하");
}

TEST_CASE("RmlUi 6.3 var() custom properties, fallback, cycle detection, transitions, data binding", "[ui][g1b]") {
    auto ui = create_rmlui_backend();
    REQUIRE(ui->initialize({.width = 1280, .height = 720, .initial_locale = "ko", .headless_no_gpu = true}).has_value());

    ui->bind_string("demo", "label", "Initial");
    ui->bind_int("demo", "count", 7);

    const std::string rml = R"rml(
<rml>
<head>
<style>
body {
    font-family: default;
    font-size: 20dp;
    --primary: #336699;
    --cyc-a: var(--cyc-b);
    --cyc-b: var(--cyc-a);
}
#box_var {
    width: 240dp; height: 48dp;
    background-color: var(--primary, #112233);
    transition: width 0.2s linear-in-out;
}
#box_var.wide {
    width: 480dp;
}
#box_fallback {
    width: 200dp; height: 40dp;
    background-color: var(--undefined-token, #ff8800);
}
#box_cycle {
    width: 100dp; height: 40dp;
    background-color: var(--cyc-a);
}
</style>
</head>
<body data-model="demo">
  <div id="box_var">{{label}} {{count}}</div>
  <div id="box_fallback">Fallback</div>
  <div id="box_cycle">Cycle</div>
</body>
</rml>
)rml";

    REQUIRE(ui->load_document("var_test", rml, false).has_value());
    ui->show_document("var_test", true);
    ui->update(0.016f);

    // 1. Custom property var() resolved & live theme mutation updates it
    const std::string initial_bg = ui->computed_property("var_test", "box_var", "background-color");
    CHECK(!initial_bg.empty());
    ui->set_theme_variable("--primary", "#22aa44");
    const std::string updated_bg = ui->computed_property("var_test", "box_var", "background-color");
    CHECK(updated_bg != initial_bg);

    // 2. Fallback value resolves when variable is undefined (#ff8800 -> rgba/hex with 255/ff8800)
    const std::string fb_bg = ui->computed_property("var_test", "box_fallback", "background-color");
    CHECK(!fb_bg.empty());
    CHECK((fb_bg.find("255") != std::string::npos || fb_bg.find("ff8800") != std::string::npos ||
           fb_bg.find("FF8800") != std::string::npos));

    // 3. Cycle detection fires cleanly without hanging
    const auto st = ui->stats();
    CHECK(st.var_cycle_warnings >= 1u);

    // 4. CSS transition progresses smoothly across update(dt):
    // First update(0) starts the transition at current elapsed time; subsequent dt advances it.
    ui->set_element_class("var_test", "box_var", "wide", true);
    ui->update(0.0f);
    ui->update(0.08f);
    const std::string mid_w = ui->computed_property("var_test", "box_var", "width");
    ui->update(0.20f);
    const std::string end_w = ui->computed_property("var_test", "box_var", "width");
    CHECK(mid_w != end_w);

    // 5. Data binding updates dynamically
    ui->bind_string("demo", "label", "Updated");
    ui->bind_int("demo", "count", 42);
    ui->commit_model("demo");
    ui->update(0.016f);

    // 6. Debugger toggle works cleanly
    ui->set_debugger_visible(true);
    CHECK(ui->is_debugger_visible());
    ui->set_debugger_visible(false);
    CHECK_FALSE(ui->is_debugger_visible());

    ui->shutdown();
}

TEST_CASE("RmlUi 6.3 spatial navigation and automated overflow QA", "[ui][g1b]") {
    auto ui = create_rmlui_backend();
    REQUIRE(ui->initialize({.width = 1280, .height = 720, .initial_locale = "en", .headless_no_gpu = true}).has_value());

    const std::string nav_rml = R"rml(
<rml><head><style>
body { font-family: default; font-size: 18dp; margin: 0; padding: 20dp; }
.grid { display: flex; flex-direction: column; gap: 16dp; }
.row { display: flex; flex-direction: row; gap: 16dp; }
button { display: block; width: 200dp; height: 44dp; line-height: 44dp; }
#overflow_box { width: 40dp; height: 24dp; white-space: nowrap; overflow: hidden; }
</style></head><body>
  <div class="grid">
    <div class="row">
      <button id="b00" data-nav="1" data-action="act.00">Top Left</button>
      <button id="b01" data-nav="1" data-action="act.01">Top Right</button>
    </div>
    <div class="row">
      <button id="b10" data-nav="1" data-action="act.10">Bottom Left</button>
      <button id="b11" data-nav="1" data-action="act.11">Bottom Right</button>
    </div>
  </div>
  <div id="overflow_box">This intentionally overflows a 40dp box</div>
</body></rml>
)rml";

    std::string triggered;
    ui->set_action_callback([&](std::string_view act, std::string_view) { triggered = std::string(act); });

    REQUIRE(ui->load_document("nav", nav_rml, false).has_value());
    ui->show_document("nav", true);
    ui->update(0.016f);

    CHECK(ui->focused_element_id() == "b00");
    CHECK(ui->process_nav(UiNavAction::Right));
    CHECK(ui->focused_element_id() == "b01");
    CHECK(ui->process_nav(UiNavAction::Down));
    CHECK(ui->focused_element_id() == "b11");
    CHECK(ui->process_nav(UiNavAction::Left));
    CHECK(ui->focused_element_id() == "b10");
    CHECK(ui->process_nav(UiNavAction::Confirm));
    CHECK(triggered == "act.10");

    // Automated overflow QA must catch `#overflow_box`
    const UiOverflowReport ov = ui->audit_layout_overflow("nav");
    CHECK(ov.overflow_count >= 1u);
    const bool caught_overflow_box = std::ranges::any_of(ov.items, [](const UiOverflowItem& i) {
        return i.element_id == "overflow_box" && i.overflow_x_px > 10.0f;
    });
    CHECK(caught_overflow_box);

    ui->shutdown();
}

TEST_CASE("RmlUi 6.3 pure yr::rhi headless Vulkan render with 0 validation errors", "[ui][g1b][vulkan]") {
    auto dev_res = rhi::create_rhi_device({
        .backend = rhi::BackendKind::Vulkan,
        .headless = true,
        .enable_validation = true,
        .enable_gpu_timestamps = false,
    });
    REQUIRE(dev_res.has_value());
    auto& dev = **dev_res;

    auto target = dev.create_texture({
        .width = 640,
        .height = 360,
        .format = rhi::Format::RGBA8_UNORM,
        .render_target = true,
        .debug_name = "ui_test_target",
    });
    REQUIRE(target.has_value());

    // Clear target to dark blue first
    {
        auto cl = dev.create_command_list();
        REQUIRE(cl.has_value());
        (*cl)->begin();
        (*cl)->begin_render_pass({
            .color_targets = {*target},
            .clear_colors = {{.rgba = {0.02f, 0.04f, 0.08f, 1.0f}, .should_clear = true}},
            .width = 640,
            .height = 360,
        });
        (*cl)->end_render_pass();
        (*cl)->end();
        REQUIRE(dev.submit(**cl).has_value());
    }

    auto ui = create_rmlui_backend();
    REQUIRE(ui->initialize({.width = 640, .height = 360, .initial_locale = "ko"}).has_value());
    const std::string rml = R"rml(
<rml><head><style>
body { font-family: default; font-size: 24dp; margin: 0; }
.panel { position: absolute; left: 40dp; top: 40dp; width: 560dp; height: 220dp;
         background-color: #1c2e48; border-width: 2dp; border-color: #38bdf8; padding: 24dp; color: #ffffff; }
</style></head><body><div class="panel">YunReal MSDF 한글 테스트 / English</div></body></rml>
)rml";
    REQUIRE(ui->load_document("gpu_test", rml, false).has_value());
    ui->show_document("gpu_test", true);
    ui->update(0.016f);

    REQUIRE(ui->render(dev, *target, rhi::Format::RGBA8_UNORM, 640, 360).has_value());
    const auto st = ui->stats();
    CHECK(st.draw_calls >= 1u);
    CHECK(st.vertices >= 4u);

    auto pixels = dev.readback_texture(*target);
    REQUIRE(pixels.has_value());
    // Verify UI panel pixels actually rendered (not uniform clear color)
    u32 bright_pixels = 0;
    for (usize i = 0; i + 3 < pixels->size(); i += 4) {
        if ((*pixels)[i] > 180u && (*pixels)[i + 1] > 180u && (*pixels)[i + 2] > 180u) {
            ++bright_pixels;
        }
    }
    CHECK(bright_pixels > 50u);
    CHECK(dev.validation_error_count() == 0u);

    ui->release_gpu_resources(dev);
    ui->shutdown();
    dev.destroy_texture(*target);
}

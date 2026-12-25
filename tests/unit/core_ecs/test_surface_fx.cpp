// Phase I-4 effect components: off by default, range checks, scene round trip, dissolve threshold.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/ecs/surface_fx.hpp"
#include "yunreal/ecs/world.hpp"

#include <cmath>
#include <limits>

using namespace yr::ecs;

TEST_CASE("SurfaceFx / ScreenFx: defaults are valid and off", "[ecs][fx]") {
    const SurfaceFx s{};
    CHECK(validate_surface_fx(s).has_value());
    CHECK_FALSE((s.dissolve.enabled || s.fluid.enabled || s.see_through.enabled));
    const ScreenFx f{};
    CHECK(validate_screen_fx(f).has_value());
    CHECK_FALSE((f.reveal.enabled || f.distortion.enabled || f.backdrop.enabled || f.transition.enabled));
}

TEST_CASE("SurfaceFx / ScreenFx: bad values name their field", "[ecs][fx]") {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const auto bad_surface = [](auto edit, const char* field) {
        SurfaceFx s{};
        edit(s);
        const auto r = validate_surface_fx(s);
        INFO(field);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().message.find(field) != std::string::npos);
    };
    bad_surface([](SurfaceFx& s) { s.dissolve.progress = 1.5f; }, "progress");
    bad_surface([&](SurfaceFx& s) { s.dissolve.edge_intensity = nan; }, "edge_intensity");
    bad_surface([](SurfaceFx& s) { s.dissolve.mask = "holes"; }, "mask");
    bad_surface([](SurfaceFx& s) { s.dissolve.noise_scale_m = 0.0f; }, "noise_scale_m");
    bad_surface([](SurfaceFx& s) { s.fluid.source = "lava"; }, "source");
    bad_surface([](SurfaceFx& s) { s.fluid.resolution = 100; }, "resolution");
    bad_surface([](SurfaceFx& s) { s.fluid.viscosity = -0.1f; }, "viscosity");
    bad_surface([](SurfaceFx& s) { s.see_through.opacity = 2.0f; }, "opacity");
    const auto bad_screen = [](auto edit, const char* field) {
        ScreenFx s{};
        edit(s);
        const auto r = validate_screen_fx(s);
        INFO(field);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().message.find(field) != std::string::npos);
    };
    bad_screen([](ScreenFx& s) { s.reveal.cover = "blur"; }, "cover");
    bad_screen([](ScreenFx& s) { s.reveal.layer = "hud"; }, "layer");
    bad_screen([](ScreenFx& s) { s.distortion.kind = "wind"; }, "kind");
    bad_screen([](ScreenFx& s) { s.distortion.strength = 3.0f; }, "strength");
    bad_screen([](ScreenFx& s) { s.backdrop.resolution = 0; }, "resolution");
    bad_screen([](ScreenFx& s) { s.transition.duration_s = 0.0f; }, "duration_s");
}

TEST_CASE("fx_threshold: 0 keeps everything, 1 removes everything, monotonic", "[ecs][fx]") {
    for (const float edge : {0.0f, 0.08f, 0.5f, 1.0f}) {
        const FxThreshold none = fx_threshold(0.0f, edge);
        CHECK(none.t + none.band <= 0.0f); // m >= 0 is neither cut nor glowing
        CHECK(fx_threshold(1.0f, edge).t > 1.0f);
        float last = none.t;
        for (float p = 0.05f; p <= 1.0f; p += 0.05f) {
            const float t = fx_threshold(p, edge).t;
            CHECK(t > last);
            last = t;
        }
    }
}

TEST_CASE("SurfaceFx / ScreenFx survive the scene codec; other scenes are unchanged", "[ecs][scene][fx]") {
    World world;
    REQUIRE(load_scene_json(world, R"({"version":"1.0","entities":[
        {"id":"box","components":{"Transform":{},"SurfaceFx":{"dissolve":{"enabled":true,"progress":0.25,"mask":"sweep",
            "stealth":0.5},"fluid":{"source":"smoke","viscosity":0.7}}}},
        {"id":"fx","components":{"ScreenFx":{"distortion":{"enabled":true,"kind":"underwater"},
            "transition":{"enabled":true,"hold_action":"warp"}}}}]})")
                .has_value());
    auto saved = save_scene_json(world, SceneSettings{});
    REQUIRE(saved.has_value());
    World again;
    REQUIRE(load_scene_json(again, *saved).has_value());
    const auto& s = again.raw().lookup("box").get<SurfaceFx>();
    CHECK(s.dissolve.enabled);
    CHECK(s.dissolve.progress == 0.25f);
    CHECK(s.dissolve.mask == "sweep");
    CHECK(s.dissolve.stealth == 0.5f);
    CHECK(s.fluid.source == "smoke");
    CHECK(s.fluid.viscosity == 0.7f);
    CHECK(s.see_through.opacity == SeeThroughFx{}.opacity);
    const auto& f = again.raw().lookup("fx").get<ScreenFx>();
    CHECK(f.distortion.kind == "underwater");
    CHECK(f.transition.hold_action == "warp");

    World plain;
    REQUIRE(load_scene_json(plain, R"({"version":"1.0","entities":[{"id":"a","components":{"Transform":{}}}]})").has_value());
    auto text = save_scene_json(plain, SceneSettings{});
    REQUIRE(text.has_value());
    CHECK(text->find("Fx") == std::string::npos);
}

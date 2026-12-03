// ECR-G08 PostProcessVolume photo fields: off-by-default (existing scenes render unchanged),
// scene round trip including the LUT path and white balance, and CameraOffset staying transient.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/ecs/world.hpp"

#include <string>

TEST_CASE("PostProcessVolume G08 fields default off and round-trip through the scene codec",
          "[ecs][scene][postfx][g08]") {
    const yr::ecs::PostProcessVolume d{};
    CHECK_FALSE(d.auto_exposure_enabled);
    CHECK_FALSE(d.dof_enabled);
    CHECK_FALSE(d.motion_blur_enabled);
    CHECK(d.lens_flare_intensity == 0.0f);
    CHECK(d.lut_texture.empty());
    CHECK(d.vignette_intensity == 0.15f);
    CHECK(d.chromatic_aberration == 0.0f);
    CHECK(d.white_balance == std::array<yr::f32, 3>{1.0f, 1.0f, 1.0f});

    yr::ecs::World world;
    const std::string json = R"({"version":"1.0","entities":[{"id":"vol","components":{"PostProcessVolume":{
        "auto_exposure_enabled":true,"min_ev":-2.0,"max_ev":12.0,"histogram_low_percentile":0.2,
        "dof_enabled":true,"focus_distance_m":4.5,"aperture_f_stop":1.4,"motion_blur_enabled":true,
        "shutter_angle_deg":90.0,"lens_flare_intensity":0.5,"vignette_intensity":0.3,
        "chromatic_aberration":0.004,"white_balance":[1.1,1.0,0.9],"lut_texture":"luts/warm.png",
        "lut_intensity":0.75}}}]})";
    REQUIRE(yr::ecs::load_scene_json(world, json).has_value());
    flecs::entity vol = world.raw().lookup("vol");
    vol.set<yr::ecs::CameraOffset>({.position = {0.0f, 0.1f, 0.0f}});
    auto saved = yr::ecs::save_scene_json(world, yr::ecs::SceneSettings{});
    REQUIRE(saved.has_value());
    CHECK(saved->find("CameraOffset") == std::string::npos); // render-only, never saved

    yr::ecs::World world2;
    REQUIRE(yr::ecs::load_scene_json(world2, *saved).has_value());
    const auto& pp = world2.raw().lookup("vol").get<yr::ecs::PostProcessVolume>();
    CHECK(pp.auto_exposure_enabled);
    CHECK(pp.min_ev == -2.0f);
    CHECK(pp.max_ev == 12.0f);
    CHECK(pp.histogram_low_percentile == 0.2f);
    CHECK(pp.histogram_high_percentile == 0.9f); // untouched default
    CHECK(pp.dof_enabled);
    CHECK(pp.focus_distance_m == 4.5f);
    CHECK(pp.aperture_f_stop == 1.4f);
    CHECK(pp.motion_blur_enabled);
    CHECK(pp.shutter_angle_deg == 90.0f);
    CHECK(pp.lens_flare_intensity == 0.5f);
    CHECK(pp.vignette_intensity == 0.3f);
    CHECK(pp.chromatic_aberration == 0.004f);
    CHECK(pp.white_balance[0] == 1.1f);
    CHECK(pp.white_balance[2] == 0.9f);
    CHECK(pp.lut_texture == "luts/warm.png");
    CHECK(pp.lut_intensity == 0.75f);
}

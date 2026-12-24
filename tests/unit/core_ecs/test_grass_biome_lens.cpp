// Phase H-b: grass biome presets (load, overlay, range checks) and the lens droplet model.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/grass_biome.hpp"
#include "yunreal/ecs/lens_droplets.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/ecs/world.hpp"

#include <algorithm>
#include <cmath>
#include <string>

using Catch::Approx;
using yr::f32;
using namespace yr::ecs;

namespace {

LensState run(LensState s, const PostProcessVolume& v, const LensInput& in, f32 seconds) {
    for (f32 t = 0.0f; t < seconds; t += 1.0f / 60.0f) advance_lens(s, v, in, 1.0f / 60.0f);
    return s;
}

} // namespace

TEST_CASE("Grass biome presets: the four shipped files load and look different", "[ecs][grass][biome]") {
    const auto biomes = list_grass_biomes(grass_biome_dir());
    REQUIRE(biomes.size() == 4u);
    CHECK(biomes[0].name == "autumn_gold");
    CHECK(biomes[1].name == "dry_steppe");
    CHECK(biomes[2].name == "meadow");
    CHECK(biomes[3].name == "swamp_reed");
    std::vector<GrassField> fields;
    for (const auto& b : biomes) {
        CHECK_FALSE(b.description.empty());
        GrassField f{};
        f.seed = 77u; // not part of a biome: must survive
        f.max_blades = 1234u;
        f.layer_density[2] = 0.25f;
        REQUIRE(apply_grass_params(f, b.params_json).has_value());
        CHECK(f.seed == 77u);
        CHECK(f.max_blades == 1234u);
        CHECK(f.layer_density[2] == 0.25f);
        fields.push_back(f);
    }
    for (std::size_t i = 0; i < fields.size(); ++i) {
        for (std::size_t j = i + 1; j < fields.size(); ++j) CHECK(fields[i].tip_color != fields[j].tip_color);
    }
    CHECK(fields[3].max_height_m > 2.0f * fields[2].max_height_m); // reeds tower over the meadow
}

TEST_CASE("Grass parameters: bad input is an error and changes nothing", "[ecs][grass][biome]") {
    GrassField f{};
    f.width_m = 0.02f;
    for (const char* bad : {R"({"width_m":-1})", R"({"width_m":0.03,"colour":[1,1,1]})", R"({"tip_color":[1,-1,0]})",
                            R"({"min_height_m":2,"max_height_m":1})", R"({"width_m":"wide"})", "[]", "{"}) {
        INFO(bad);
        CHECK_FALSE(apply_grass_params(f, bad).has_value());
        CHECK(f.width_m == 0.02f);
        CHECK(f.max_height_m == GrassField{}.max_height_m);
    }
    REQUIRE(apply_grass_params(f, R"({"tip_taper":2.5})").has_value());
    CHECK(f.tip_taper == 2.5f);
    CHECK(f.width_m == 0.02f);
    CHECK(validate_grass_field(GrassField{}).has_value());
    CHECK_FALSE(load_grass_biome("no/such.yun.grass.json").has_value());
    CHECK(list_grass_biomes("no/such/folder").empty());
}

TEST_CASE("Lens droplets: off stays empty, rain wets by pitch and cover, evaporation clears", "[ecs][lens]") {
    PostProcessVolume v{};
    CHECK_FALSE(v.lens_droplets_enabled); // off by default
    CHECK_FALSE(run({.wet = 0.5f, .splash = 1.0f}, v, {.rain = 1.0f}, 0.1f).active());

    v.lens_droplets_enabled = true;
    CHECK_FALSE(run({}, v, {.rain = 0.0f}, 2.0f).active()); // dry weather
    const f32 up = run({}, v, {.rain = 1.0f, .forward_y = 0.7f}, 10.0f).wet;
    const f32 level = run({}, v, {.rain = 1.0f, .forward_y = 0.0f}, 10.0f).wet;
    const f32 down = run({}, v, {.rain = 1.0f, .forward_y = -0.9f}, 10.0f).wet;
    CHECK(up > level + 0.2f);
    CHECK(level > down + 0.2f);
    CHECK(run({}, v, {.rain = 0.4f}, 10.0f).wet < 0.5f * level);
    CHECK_FALSE(run({}, v, {.rain = 1.0f, .indoor = 1.0f}, 10.0f).active()); // under a roof
    CHECK(run({}, v, {.rain = 1.0f, .indoor = 0.6f}, 10.0f).wet < 0.5f * level);

    const LensState wet = run({}, v, {.rain = 1.0f}, 10.0f);
    CHECK(run(wet, v, {}, v.lens_droplets_evaporation_s).wet < 0.06f * wet.wet);
    const LensState dry = run(wet, v, {}, 3.0f * v.lens_droplets_evaporation_s);
    CHECK_FALSE(dry.active());
    CHECK(dry.flow == 0.0f);
}

TEST_CASE("Lens droplets: camera.splash water and dust", "[ecs][lens]") {
    PostProcessVolume v{};
    v.lens_droplets_enabled = true;
    LensSplashKind k{};
    REQUIRE(parse_lens_splash_kind("dust", k));
    CHECK(k == LensSplashKind::Dust);
    CHECK_FALSE(parse_lens_splash_kind("mud", k));
    LensState s{};
    splash_lens(s, LensSplashKind::Water, 0.8f, {2.0f, NAN});
    CHECK(s.splash == 0.8f);
    CHECK(s.splash_uv == std::array<f32, 2>{1.0f, 0.5f}); // clamped, NaN-safe
    splash_lens(s, LensSplashKind::Water, 0.2f, {0.5f, 0.5f});
    CHECK(s.splash == 0.8f); // a weaker splash never dries the lens
    CHECK(s.splash_count == 2u);
    splash_lens(s, LensSplashKind::Water, NAN, {0.5f, 0.5f});
    CHECK(s.splash_count == 2u);

    LensState d{};
    splash_lens(d, LensSplashKind::Dust, 1.0f, {0.5f, 0.5f});
    const LensState later = run(d, v, {}, 3.0f);
    CHECK(later.dust > run(s, v, {}, 3.0f).splash);                        // dust outlasts water
    CHECK(run(d, v, {.rain = 1.0f}, 5.0f).dust < run(d, v, {}, 5.0f).dust); // rain washes it off
}

TEST_CASE("PostProcessVolume lens droplet fields survive the scene codec", "[ecs][scene][lens]") {
    World world;
    REQUIRE(load_scene_json(world, R"({"version":"1.0","entities":[{"id":"vol","components":{"PostProcessVolume":{
        "lens_droplets_enabled":true,"lens_droplets_amount":0.5,"lens_droplets_evaporation_s":12.0}}}]})")
                .has_value());
    auto saved = save_scene_json(world, SceneSettings{});
    REQUIRE(saved.has_value());
    World again;
    REQUIRE(load_scene_json(again, *saved).has_value());
    const auto& v = again.raw().lookup("vol").get<PostProcessVolume>();
    CHECK(v.lens_droplets_enabled);
    CHECK(v.lens_droplets_amount == 0.5f);
    CHECK(v.lens_droplets_evaporation_s == 12.0f);
    CHECK(v.lens_droplets_size == 1.0f);
}

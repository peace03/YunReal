// ECR-G03/G04 scene contract: FoliageField and WindSettings round-trip through the scene codec,
// are inspectable, and the scene schema lists every field the codec writes.
#include <catch2/catch_test_macros.hpp>

#include <array>

#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/core/source_path.hpp"

#include <filesystem>
#include <fstream>
#include <glaze/glaze.hpp>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::string read_repo_schema() {
    auto p = yr::source_path(__FILE__).parent_path();
    for (int i = 0; i < 6 && !std::filesystem::exists(p / "schemas"); ++i) {
        p = p.parent_path();
    }
    std::ifstream f(p / "schemas" / "yun.scene.schema.json");
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

/// Every key glaze writes for `value` appears in the schema after `"<section>"`.
template <typename T>
void check_schema_lists_fields(const T& value, const std::string& section_name) {
    std::string written;
    REQUIRE_FALSE(glz::write_json(value, written));
    glz::generic parsed;
    REQUIRE_FALSE(glz::read_json(parsed, written));
    const std::string schema = read_repo_schema();
    const auto pos = schema.find('"' + section_name + '"');
    REQUIRE(pos != std::string::npos);
    const std::string section = schema.substr(pos);
    for (const auto& [key, v] : parsed.get_object()) {
        INFO(section_name << "." << key);
        CHECK(section.find('"' + key + '"') != std::string::npos);
    }
}

} // namespace

TEST_CASE("FoliageField and WindSettings round-trip through the scene codec", "[ecs][scene][foliage]") {
    yr::ecs::World world;
    const std::string json = R"({"version":"1.0","entities":[
        {"id":"island","components":{"Transform":{},
            "FoliageField":{"seed":7,"max_instances":1234,"area_min":[1.0,2.0],"area_max":[30.0,40.0],
                "placement_masks":["masks/m0.png"],"respect_holes":true,
                "species":[{"mesh":"plants/fern.glb","lod1_mesh":"plants/fern_lod1.glb","density_per_m2":2.5,
                            "splat_layer":2,"min_normal_y":0.9,"cast_shadows":false,"leaf_jitter":0.25},
                           {"mesh":"plants/tree.glb","impostor_distance_m":120.0,"placements_on_terrain":false,
                            "placements":[{"position":[1.0,2.0,3.0],"yaw_deg":45.0,"scale":1.5},
                                          {"position":[4.0,0.0,6.0]}]}]}}},
        {"id":"weather","components":{"WindSettings":{"direction":[0.0,1.0],"strength":2.0,"gust_strength":0.1,
            "interaction_radius_m":1.5,"enabled":false}}}]})";
    REQUIRE(yr::ecs::load_scene_json(world, json).has_value());
    const auto check = [](yr::ecs::World& w) {
        auto island = w.raw().lookup("island");
        REQUIRE(island.has<yr::ecs::FoliageField>());
        const yr::ecs::FoliageField& f = island.get<yr::ecs::FoliageField>();
        CHECK(f.seed == 7u);
        CHECK(f.max_instances == 1234u);
        CHECK(f.area_max[1] == 40.0f);
        REQUIRE(f.species.size() == 2u);
        CHECK(f.species[0].lod1_mesh == "plants/fern_lod1.glb");
        CHECK(f.species[0].density_per_m2 == 2.5f);
        CHECK(f.species[0].splat_layer == 2);
        CHECK_FALSE(f.species[0].cast_shadows);
        CHECK(f.species[0].leaf_jitter == 0.25f);
        CHECK(f.species[1].impostor_distance_m == 120.0f);
        CHECK(f.species[1].cull_distance_m == 400.0f); // default kept
        CHECK(f.species[0].placements.empty());
        CHECK(f.species[0].placements_on_terrain);
        CHECK_FALSE(f.species[1].placements_on_terrain);
        REQUIRE(f.species[1].placements.size() == 2u);
        CHECK(f.species[1].placements[0].position == std::array<float, 3>{1.0f, 2.0f, 3.0f});
        CHECK(f.species[1].placements[0].yaw_deg == 45.0f);
        CHECK(f.species[1].placements[0].scale == 1.5f);
        CHECK(f.species[1].placements[1].scale == 1.0f); // default
        CHECK(f.visible);
        CHECK(f.placement_masks == std::vector<std::string>{"masks/m0.png"});
        CHECK(f.respect_holes);
        CHECK_FALSE(yr::ecs::FoliageField{}.respect_holes); // scatter over holes by default
        const yr::ecs::WindSettings& wind = w.raw().lookup("weather").get<yr::ecs::WindSettings>();
        CHECK(wind.direction[1] == 1.0f);
        CHECK(wind.strength == 2.0f);
        CHECK(wind.interaction_radius_m == 1.5f);
        CHECK(wind.turbulence_scale_m == 24.0f);
        CHECK_FALSE(wind.enabled);
    };
    check(world);
    auto saved = yr::ecs::save_scene_json(world, yr::ecs::SceneSettings{});
    REQUIRE(saved.has_value());
    yr::ecs::World world2;
    REQUIRE(yr::ecs::load_scene_json(world2, *saved).has_value());
    check(world2);

    for (const char* filter : {"foliagefield", "windsettings"}) {
        auto inspected = yr::ecs::inspect_world_json(world, filter);
        REQUIRE(inspected.has_value());
        CHECK(inspected->find(std::string(filter) == "foliagefield" ? "\"island\"" : "\"weather\"") != std::string::npos);
    }
    CHECK(yr::ecs::World::json_schema_for<yr::ecs::FoliageField>().has_value());
    CHECK(yr::ecs::World::json_schema_for<yr::ecs::WindSettings>().has_value());
}

TEST_CASE("yun.scene.schema.json lists every FoliageField and WindSettings field", "[ecs][scene][foliage][schema]") {
    check_schema_lists_fields(yr::ecs::FoliageField{}, "FoliageField");
    check_schema_lists_fields(yr::ecs::FoliageSpecies{}, "FoliageField");
    check_schema_lists_fields(yr::ecs::FoliagePlacement{}, "FoliageField");
    check_schema_lists_fields(yr::ecs::WindSettings{}, "WindSettings");
}

TEST_CASE("GrassField round-trips through the scene codec and the schema lists its fields", "[ecs][scene][grass]") {
    yr::ecs::World world;
    const std::string json = R"({"version":"1.0","entities":[
        {"id":"ground","components":{"Transform":{},
            "GrassField":{"density_per_m2":120.0,"radius_m":20.0,"layer_density":[1.0,0.5,0.0,0.0,0.0,0.0,0.0,0.25],
                "base_color":[0.1,0.2,0.05],"recover_time_s":3.5,"max_blades":1000,"seed":9,"visible":false}}}]})";
    REQUIRE(yr::ecs::load_scene_json(world, json).has_value());
    const auto check = [](yr::ecs::World& w) {
        auto ground = w.raw().lookup("ground");
        REQUIRE(ground.has<yr::ecs::GrassField>());
        const yr::ecs::GrassField& g = ground.get<yr::ecs::GrassField>();
        CHECK(g.density_per_m2 == 120.0f);
        CHECK(g.radius_m == 20.0f);
        CHECK(g.layer_density[1] == 0.5f);
        CHECK(g.layer_density[7] == 0.25f);
        CHECK(g.base_color[1] == 0.2f);
        CHECK(g.recover_time_s == 3.5f);
        CHECK(g.max_blades == 1000u);
        CHECK(g.seed == 9u);
        CHECK_FALSE(g.visible);
        CHECK(g.fade_m == yr::ecs::GrassField{}.fade_m); // default kept
    };
    check(world);
    auto saved = yr::ecs::save_scene_json(world, yr::ecs::SceneSettings{});
    REQUIRE(saved.has_value());
    yr::ecs::World world2;
    REQUIRE(yr::ecs::load_scene_json(world2, *saved).has_value());
    check(world2);
    auto inspected = yr::ecs::inspect_world_json(world, "grassfield");
    REQUIRE(inspected.has_value());
    CHECK(inspected->find("\"ground\"") != std::string::npos);
    CHECK(yr::ecs::World::json_schema_for<yr::ecs::GrassField>().has_value());
    check_schema_lists_fields(yr::ecs::GrassField{}, "GrassField");
}

TEST_CASE("SurfaceWetness round-trips through the scene codec and the schema lists its fields", "[ecs][scene][wetness]") {
    yr::ecs::World world;
    const std::string json = R"({"version":"1.0","entities":[
        {"id":"rain","components":{"SurfaceWetness":{"wetness":0.8,"puddle_coverage":0.45,"puddle_scale_m":4.0,
            "hollow_depth_m":0.1,"rain_intensity":0.6,"ripple_size_m":0.5,"enabled":false}}}]})";
    REQUIRE(yr::ecs::load_scene_json(world, json).has_value());
    const auto check = [](yr::ecs::World& w) {
        auto rain = w.raw().lookup("rain");
        REQUIRE(rain.has<yr::ecs::SurfaceWetness>());
        const yr::ecs::SurfaceWetness& s = rain.get<yr::ecs::SurfaceWetness>();
        CHECK(s.wetness == 0.8f);
        CHECK(s.puddle_coverage == 0.45f);
        CHECK(s.puddle_scale_m == 4.0f);
        CHECK(s.hollow_depth_m == 0.1f);
        CHECK(s.rain_intensity == 0.6f);
        CHECK(s.ripple_size_m == 0.5f);
        CHECK_FALSE(s.enabled);
        CHECK(s.puddle_roughness == yr::ecs::SurfaceWetness{}.puddle_roughness); // default kept
    };
    check(world);
    auto saved = yr::ecs::save_scene_json(world, yr::ecs::SceneSettings{});
    REQUIRE(saved.has_value());
    yr::ecs::World world2;
    REQUIRE(yr::ecs::load_scene_json(world2, *saved).has_value());
    check(world2);
    auto inspected = yr::ecs::inspect_world_json(world, "surfacewetness");
    REQUIRE(inspected.has_value());
    CHECK(inspected->find("\"rain\"") != std::string::npos);
    CHECK(yr::ecs::World::json_schema_for<yr::ecs::SurfaceWetness>().has_value());
    check_schema_lists_fields(yr::ecs::SurfaceWetness{}, "SurfaceWetness");
}

TEST_CASE("Waterfall round-trips through the scene codec and the schema lists its fields", "[ecs][scene][waterfall]") {
    yr::ecs::World world;
    const std::string json = R"({"version":"1.0","entities":[
        {"id":"falls","components":{"Transform":{"position":[1.0,2.0,3.0]},
            "Waterfall":{"path":[[0.0,6.0,0.0],[0.0,5.6,0.4],[0.0,0.0,1.2]],"width_m":2.5,"spread":1.8,
                         "lip_speed_mps":2.0,"stretch":0.7,"water_color":[0.3,0.4,0.5],"pool_foam_radius_m":3.0,
                         "enabled":false}}}]})";
    REQUIRE(yr::ecs::load_scene_json(world, json).has_value());
    const auto check = [](yr::ecs::World& w) {
        auto falls = w.raw().lookup("falls");
        REQUIRE(falls.has<yr::ecs::Waterfall>());
        const yr::ecs::Waterfall& f = falls.get<yr::ecs::Waterfall>();
        REQUIRE(f.path.size() == 3u);
        CHECK(f.path[1][2] == 0.4f);
        CHECK(f.width_m == 2.5f);
        CHECK(f.spread == 1.8f);
        CHECK(f.lip_speed_mps == 2.0f);
        CHECK(f.stretch == 0.7f);
        CHECK(f.water_color[2] == 0.5f);
        CHECK(f.pool_foam_radius_m == 3.0f);
        CHECK_FALSE(f.enabled);
        CHECK(f.flow_cycle_s == yr::ecs::Waterfall{}.flow_cycle_s); // default kept
    };
    check(world);
    auto saved = yr::ecs::save_scene_json(world, yr::ecs::SceneSettings{});
    REQUIRE(saved.has_value());
    yr::ecs::World world2;
    REQUIRE(yr::ecs::load_scene_json(world2, *saved).has_value());
    check(world2);
    auto inspected = yr::ecs::inspect_world_json(world, "waterfall");
    REQUIRE(inspected.has_value());
    CHECK(inspected->find("\"falls\"") != std::string::npos);
    CHECK(yr::ecs::World::json_schema_for<yr::ecs::Waterfall>().has_value());
    check_schema_lists_fields(yr::ecs::Waterfall{}, "Waterfall");
    check_schema_lists_fields(yr::ecs::WaterSurface{}, "WaterSurface");
}

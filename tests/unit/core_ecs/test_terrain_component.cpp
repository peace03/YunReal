#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/core/source_path.hpp"

#include <filesystem>
#include <fstream>
#include <glaze/glaze.hpp>
#include <sstream>
#include <string>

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

} // namespace

TEST_CASE("Terrain component round-trips through the scene codec", "[ecs][scene][terrain]") {
    yr::ecs::World world;
    const std::string json = R"({"version":"1.0","entities":[{"id":"island","components":{
        "Transform":{"position":[-900.0,0.0,-520.0]},
        "Terrain":{"heightmap":"terrain/h.r16","heightmap_width":1701,"heightmap_height":1041,
                   "height_scale":250.0,"height_offset":-5.0,"splatmaps":["terrain/s0.png","terrain/s1.png"],
                   "layers":[{"albedo":"grass.png","normal":"grass_n.png","orm":"grass_orm.png",
                              "height":"grass_h.png","tiling_m":2.0},
                             {"albedo":"rock.png","tiling_m":4.0}],
                   "cliff_layer":1,"cliff_slope_threshold":0.8,"macro_albedo":"terrain/macro.png",
                   "clipmap_levels":8,"cast_shadows":false,"layer":4,"macro_tint_strength":0.6,"anti_tiling":true,"compress_layers":true,
                   "macro_normal":"terrain/macro_n.png","macro_normal_strength":0.75,"steep_detail_tiling_m":16.0,
                   "holes":[{"min":[10.0,20.0],"max":[30.5,40.0],"cut_collider":true},{"min":[1,2],"max":[3,4]}]}}}]})";
    REQUIRE(yr::ecs::load_scene_json(world, json).has_value());
    auto e = world.raw().lookup("island");
    REQUIRE(e.is_valid());
    REQUIRE(e.has<yr::ecs::Terrain>());
    const yr::ecs::Terrain& t = e.get<yr::ecs::Terrain>();
    CHECK(t.heightmap_width == 1701u);
    CHECK(t.height_scale == 250.0f);
    REQUIRE(t.layers.size() == 2u);
    CHECK(t.layers[1].albedo == "rock.png");
    CHECK(t.layers[1].tiling_m == 4.0f);
    CHECK(t.layers[1].normal.empty());
    CHECK(t.splatmaps.size() == 2u);
    CHECK(t.clipmap_levels == 8u);
    CHECK(t.clipmap_cell_m == 0.5f); // default kept
    CHECK_FALSE(t.cast_shadows);
    CHECK(t.generate_collider);
    CHECK(t.macro_tint_strength == 0.6f);
    CHECK(t.macro_tint_blur_m == 0.0f); // default kept
    CHECK(t.anti_tiling);
    CHECK(t.compress_layers);
    REQUIRE(t.holes.size() == 2u);
    CHECK(t.holes[0].max[0] == 30.5f);
    CHECK(t.holes[0].cut_collider);
    CHECK_FALSE(t.holes[1].cut_collider);

    auto saved = yr::ecs::save_scene_json(world, yr::ecs::SceneSettings{});
    REQUIRE(saved.has_value());
    yr::ecs::World world2;
    REQUIRE(yr::ecs::load_scene_json(world2, *saved).has_value());
    const yr::ecs::Terrain& t2 = world2.raw().lookup("island").get<yr::ecs::Terrain>();
    CHECK(t2.heightmap == t.heightmap);
    CHECK(t2.layers.size() == 2u);
    CHECK(t2.layers[0].height == "grass_h.png");
    CHECK(t2.macro_albedo == "terrain/macro.png");
    CHECK(t2.layer == 4u);
    CHECK(t2.macro_tint_strength == 0.6f);
    CHECK(t2.anti_tiling);
    CHECK(t2.macro_normal == "terrain/macro_n.png");
    CHECK(t2.macro_normal_strength == 0.75f);
    CHECK(t2.steep_detail_tiling_m == 16.0f);
    CHECK(t2.steep_detail_strength == 1.0f); // default kept
    CHECK(yr::ecs::Terrain{}.macro_normal.empty()); // macro normal and steep detail off by default
    CHECK(yr::ecs::Terrain{}.steep_detail_tiling_m == 0.0f);
    CHECK_FALSE(yr::ecs::Terrain{}.anti_tiling); // off by default
    CHECK_FALSE(yr::ecs::Terrain{}.compress_layers);
    CHECK(t2.compress_layers);
    REQUIRE(t2.holes.size() == 2u);
    CHECK(t2.holes[0].min[1] == 20.0f);
    CHECK(t2.holes[0].cut_collider);

    auto inspected = yr::ecs::inspect_world_json(world, "terrain");
    REQUIRE(inspected.has_value());
    CHECK(inspected->find("\"island\"") != std::string::npos);
    CHECK(yr::ecs::World::json_schema_for<yr::ecs::Terrain>().has_value());
}

TEST_CASE("yun.scene.schema.json lists every Terrain field the codec writes", "[ecs][scene][terrain][schema]") {
    yr::ecs::Terrain terrain;
    terrain.layers.push_back({});
    terrain.holes.push_back({});
    std::string written;
    REQUIRE_FALSE(glz::write_json(terrain, written));
    glz::generic parsed;
    REQUIRE_FALSE(glz::read_json(parsed, written));
    const std::string schema = read_repo_schema();
    const auto terrain_pos = schema.find("\"Terrain\"");
    REQUIRE(terrain_pos != std::string::npos);
    const std::string section = schema.substr(terrain_pos);
    for (const auto& [key, value] : parsed.get_object()) {
        INFO(key);
        CHECK(section.find('"' + key + '"') != std::string::npos);
    }
    for (const char* layer_key : {"albedo", "normal", "orm", "height", "tiling_m", "min", "max", "cut_collider"}) {
        CHECK(section.find('"' + std::string(layer_key) + '"') != std::string::npos);
    }
}

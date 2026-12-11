#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/core/source_path.hpp"

#include <array>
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

TEST_CASE("WaterSurface component round-trips through the scene codec", "[ecs][scene][water]") {
    yr::ecs::World world;
    const std::string json = R"({"version":"1.0","entities":[{"id":"ocean","components":{
        "Transform":{"position":[0.0,0.0,0.0]},
        "WaterSurface":{"sea_level_y":-1.5,"wave_mode":"fft","wave_height_m":1.8,"wind_dir_deg":35.0,
                        "absorption_rgb":[0.5,0.08,0.03],"foam_texture":"water/foam.png",
                        "reflection_mode":"planar","clipmap_levels":8,"wet_band_m":0.9,
                        "bounds_xz":[-10.0,-20.0,30.0,40.0],"radius_m":20.0,"edge_softness_m":2.5}}}]})";
    REQUIRE(yr::ecs::load_scene_json(world, json).has_value());
    auto e = world.raw().lookup("ocean");
    REQUIRE(e.is_valid());
    REQUIRE(e.has<yr::ecs::WaterSurface>());
    const yr::ecs::WaterSurface& w = e.get<yr::ecs::WaterSurface>();
    CHECK(w.sea_level_y == -1.5f);
    CHECK(w.wave_mode == "fft");
    CHECK(w.wave_height_m == 1.8f);
    CHECK(w.absorption_rgb[0] == 0.5f);
    CHECK(w.reflection_mode == "planar");
    CHECK(w.clipmap_levels == 8u);
    CHECK(w.wave_length_m == 40.0f); // default kept
    CHECK(w.visible);

    auto saved = yr::ecs::save_scene_json(world, yr::ecs::SceneSettings{});
    REQUIRE(saved.has_value());
    yr::ecs::World world2;
    REQUIRE(yr::ecs::load_scene_json(world2, *saved).has_value());
    const yr::ecs::WaterSurface& w2 = world2.raw().lookup("ocean").get<yr::ecs::WaterSurface>();
    CHECK(w2.foam_texture == "water/foam.png");
    CHECK(w2.wind_dir_deg == 35.0f);
    CHECK(w2.wet_band_m == 0.9f);
    CHECK(w2.absorption_rgb[2] == 0.03f);
    CHECK(w2.bounds_xz == std::array<float, 4>{-10.0f, -20.0f, 30.0f, 40.0f});
    CHECK(w2.radius_m == 20.0f);
    CHECK(w2.edge_softness_m == 2.5f);

    auto inspected = yr::ecs::inspect_world_json(world, "watersurface");
    REQUIRE(inspected.has_value());
    CHECK(inspected->find("\"ocean\"") != std::string::npos);
    CHECK(yr::ecs::World::json_schema_for<yr::ecs::WaterSurface>().has_value());
}

TEST_CASE("yun.scene.schema.json lists every WaterSurface field the codec writes", "[ecs][scene][water][schema]") {
    std::string written;
    REQUIRE_FALSE(glz::write_json(yr::ecs::WaterSurface{}, written));
    glz::generic parsed;
    REQUIRE_FALSE(glz::read_json(parsed, written));
    const std::string schema = read_repo_schema();
    const auto pos = schema.find("\"WaterSurface\"");
    REQUIRE(pos != std::string::npos);
    const std::string section = schema.substr(pos, schema.find("\"Script\"", pos) - pos);
    for (const auto& [key, value] : parsed.get_object()) {
        INFO(key);
        CHECK(section.find('"' + key + '"') != std::string::npos);
    }
}

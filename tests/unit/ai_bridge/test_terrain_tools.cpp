// terrain.generate over MCP: confined atomic writes of the heightmap and its maps, overwrite
// refusal, recipe_path and the Terrain fields of the response.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/asset/heightmap.hpp"
#include "yunreal/asset/image_io.hpp"

#include <glaze/glaze.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

namespace fs = std::filesystem;

struct Project {
    fs::path base, root, scene;
    yr::ecs::World world;
    std::unique_ptr<yr::ai_bridge::IMcpToolRegistry> registry = yr::ai_bridge::create_mcp_registry();

    Project() {
        base = fs::temp_directory_path() /
               ("yr_terraintools_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        root = base / "project";
        scene = root / "scenes";
        fs::create_directories(scene);
        yr::ai_bridge::McpEngineHooks hooks;
        hooks.active_scene_dir = [this] { return scene; };
        hooks.writable_roots = {root};
        yr::ai_bridge::register_default_tools(*registry, world, std::move(hooks));
    }
    ~Project() {
        std::error_code ec;
        fs::remove_all(base, ec);
    }
    yr::Result<std::string> call(const std::string& args) { return registry->invoke("terrain.generate", args); }
};

glz::generic parse(const std::string& json) {
    glz::generic doc{};
    REQUIRE_FALSE(glz::read_json(doc, json));
    return doc;
}

constexpr const char* kRecipe =
    R"({"width":65,"height":65,"sample_spacing_m":4,"origin":[-128,-128],"seed":3,)"
    R"("ops":[{"type":"mountain","center":[64,0],"radius_m":60,"height_m":120,"ridged":0.5,"feature_size_m":60},)"
    R"({"type":"noise","amplitude_m":3,"feature_size_m":30},)"
    R"({"type":"erode","droplets":3000},)"
    R"({"type":"basin","center":[-60,-60],"radius_m":30,"height_m":0,"depth_m":5,"falloff_m":10},)"
    R"({"type":"flatten","center":[0,0],"radius_m":10,"falloff_m":10,"height_m":1}],)"
    R"("layers":[{"layer":0,"max_slope_deg":35,"color":[0.12,0.2,0.1],"bump_m":1.5},)"
    R"({"layer":2,"min_slope_deg":35,"color":[0.4,0.4,0.42]},)"
    R"({"layer":3,"max_height_m":0.5,"color":[0.35,0.33,0.3]}],)"
    R"("map_size":64,"ao_strength":0.5})";

} // namespace

TEST_CASE("terrain.generate writes the heightmap, maps and preview with the Terrain fields",
          "[ai_bridge][terrain_tools]") {
    Project p;
    const std::string args = std::string(R"({"recipe":)") + kRecipe +
                             R"(,"heightmap_path":"terrain/gen.r16","splatmap_paths":["terrain/gen_splat.png"],)"
                             R"("macro_albedo_path":"terrain/gen_macro.png","macro_normal_path":"terrain/gen_normal.png",)"
                             R"("preview_path":"terrain/gen_preview.png","preview_size":32})";
    const auto r = p.call(args);
    REQUIRE(r.has_value());
    const auto doc = parse(*r);
    CHECK(doc["heightmap"].get_string() == "terrain/gen.r16");
    CHECK(doc["heightmap_width"].get_number() == 65.0);
    CHECK(doc["sample_spacing_m"].get_number() == 4.0);
    CHECK(doc["transform_position"][0].get_number() == -128.0);
    CHECK(doc["transform_position"][2].get_number() == -128.0);
    CHECK(doc["extent_m"][0].get_number() == 256.0);
    CHECK(doc["map_size"].get_number() == 64.0);
    CHECK(doc["splatmaps"].get_array().size() == 1);
    CHECK(doc["max_height_m"].get_number() > 60.0);
    CHECK(doc["min_height_m"].get_number() < 0.0); // the lake basin
    const double offset = doc["height_offset"].get_number();
    const double scale = doc["height_scale"].get_number();
    CHECK(offset == Catch::Approx(doc["min_height_m"].get_number()));

    // The .r16 decodes back to the flattened clearing (1 m) at the centre sample.
    const auto hm = yr::asset::load_heightmap(p.scene / "terrain/gen.r16", 65, 65);
    REQUIRE(hm.has_value());
    CHECK(offset + scale * hm->values[32 * 65 + 32] == Catch::Approx(1.0).margin(0.01));
    for (const char* png : {"terrain/gen_splat.png", "terrain/gen_macro.png", "terrain/gen_normal.png"}) {
        const auto img = yr::asset::load_image_rgba8((p.scene / png).string());
        REQUIRE(img.has_value());
        CHECK(img->width == 64);
    }
    const auto preview = yr::asset::load_image_rgba8((p.scene / "terrain/gen_preview.png").string());
    REQUIRE(preview.has_value());
    CHECK(preview->width == 32);

    // Same outputs again: refused without overwrite, accepted with it.
    const auto again = p.call(args);
    REQUIRE_FALSE(again.has_value());
    CHECK(again.error().code == yr::ErrorCode::AlreadyExists);
    std::string over = args;
    over.insert(over.size() - 1, R"(,"overwrite":true)");
    CHECK(p.call(over).has_value());
}

TEST_CASE("terrain.generate reads recipe_path and refuses bad requests", "[ai_bridge][terrain_tools]") {
    Project p;
    std::ofstream(p.scene / "valley.terrain.json") << kRecipe;
    const auto r = p.call(R"({"recipe_path":"valley.terrain.json","heightmap_path":"v.r16"})");
    REQUIRE(r.has_value());
    CHECK(fs::file_size(p.scene / "v.r16") == 65u * 65u * 2u);
    CHECK(parse(*r)["splatmaps"].get_array().empty());

    // Outside the project, wrong suffix, both / neither recipe, unknown op, unknown key.
    const std::string outside = (p.base / "outside.r16").generic_string();
    CHECK_FALSE(p.call(std::string(R"({"recipe":)") + kRecipe + R"(,"heightmap_path":")" + outside + R"("})").has_value());
    CHECK_FALSE(p.call(std::string(R"({"recipe":)") + kRecipe + R"(,"heightmap_path":"h.raw"})").has_value());
    CHECK_FALSE(p.call(std::string(R"({"recipe":)") + kRecipe + R"(,"recipe_path":"valley.terrain.json","heightmap_path":"a.r16"})").has_value());
    CHECK_FALSE(p.call(R"({"heightmap_path":"a.r16"})").has_value());
    CHECK_FALSE(p.call(R"({"recipe":{"ops":[{"type":"volcano"}]},"heightmap_path":"a.r16"})").has_value());
    CHECK_FALSE(p.call(R"({"recipe":{"widht":65},"heightmap_path":"a.r16"})").has_value());
    // Rules on layers 4-7 need a second splatmap path; nothing is written when it is missing.
    CHECK_FALSE(p.call(R"({"recipe":{"width":9,"height":9,"layers":[{"layer":5}]},"heightmap_path":"b.r16","splatmap_paths":["b.png"]})").has_value());
    CHECK_FALSE(fs::exists(p.scene / "b.r16"));
}

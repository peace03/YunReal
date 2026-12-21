// Item 211 (Phase E1): mesh.optimize and noise.generate over MCP.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/asset/mesh_codec.hpp"
#include "yunreal/asset/mesh_optimize.hpp"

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
               ("yr_e1tools_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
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
};

glz::generic parse(const std::string& json) {
    glz::generic doc{};
    REQUIRE_FALSE(glz::read_json(doc, json));
    return doc;
}

} // namespace

TEST_CASE("mesh.optimize reports order, LODs, meshlets and codec and writes the cache / LOD GLBs", "[ai_bridge][e1]") {
    Project p;
    yr::asset::SceneAsset s;
    s.meshes.push_back(yr::asset::create_procedural_uv_sphere(1.0f, 48, 64));
    s.instances.push_back({.mesh_index = 0});
    auto glb = yr::asset::encode_scene_glb(s);
    REQUIRE(glb.has_value());
    {
        std::ofstream f(p.scene / "ball.glb", std::ios::binary);
        f.write(reinterpret_cast<const char*>(glb->data()), static_cast<std::streamsize>(glb->size()));
    }
    auto r = p.registry->invoke("mesh.optimize",
                                R"({"source_path":"ball.glb","runs":1,"cache_path":"cache/ball.yrscene","lod_glb_dir":"lods"})");
    if (!r) FAIL(r.error().message << " | " << r.error().detail);
    auto d = parse(*r);
    REQUIRE(d["meshes"].get_array().size() == 1);
    auto& m = d["meshes"][0];
    CHECK(m["loader_order"]["acmr"].get_number() <= 0.75);
    REQUIRE(m["lods"].get_array().size() == 3);
    CHECK(std::abs(m["lods"][1]["ratio"].get_number() - 0.5) <= 0.05);
    CHECK(std::abs(m["lods"][2]["ratio"].get_number() - 0.25) <= 0.05);
    CHECK(m["meshlets"]["meshlets"].get_number() > 0);
    CHECK(d["quantized_ratio"].get_number() < d["lossless_ratio"].get_number());
    CHECK(d["written"].get_array().size() == 4);
    CHECK(fs::is_regular_file(p.scene / "cache" / "ball.yrscene"));
    CHECK(fs::is_regular_file(p.scene / "lods" / "ball_lod2.glb"));
    auto cached = yr::asset::read_scene_cache((p.scene / "cache" / "ball.yrscene").string());
    REQUIRE(cached.has_value());
    CHECK(cached->meshes.size() == 1);

    CHECK_FALSE(p.registry->invoke("mesh.optimize", R"({"source_path":"ball.txt"})").has_value());
    CHECK_FALSE(p.registry->invoke("mesh.optimize", R"({"source_path":"ball.glb","cache_path":"x.bin"})").has_value());
}

TEST_CASE("noise.generate is deterministic, validates names and writes a PNG", "[ai_bridge][e1]") {
    Project p;
    const std::string args =
        R"({"seed":42,"frequency":0.02,"fractal":"fbm","octaves":3,"width":64,"height":48,"png_path":"noise/n.png"})";
    auto a = p.registry->invoke("noise.generate", args);
    auto b = p.registry->invoke("noise.generate", args);
    REQUIRE(a.has_value());
    REQUIRE(b.has_value());
    auto da = parse(*a);
    CHECK(da["hash"].get_string() == parse(*b)["hash"].get_string());
    CHECK(da["width"].get_number() == 64);
    CHECK(da["min"].get_number() >= -1.05);
    CHECK(da["max"].get_number() <= 1.05);
    CHECK(fs::is_regular_file(p.scene / "noise" / "n.png"));
    CHECK_FALSE(p.registry->invoke("noise.generate", R"({"type":"simplex"})").has_value());
    CHECK_FALSE(p.registry->invoke("noise.generate", R"({"width":0})").has_value());
    CHECK_FALSE(p.registry->invoke("noise.generate", R"({"png_path":"n.jpg"})").has_value());
}

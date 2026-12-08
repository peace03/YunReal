// asset.convert_generated: scene-relative results and the asset tools' path confinement.
#include <catch2/catch_test_macros.hpp>

#include "synthetic_pbr_glb.hpp"
#include "yunreal/ai_bridge/mcp_server.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace {

namespace fs = std::filesystem;

struct Project {
    fs::path base, root, scene, outside;
    yr::ecs::World world;
    std::unique_ptr<yr::ai_bridge::IMcpToolRegistry> registry = yr::ai_bridge::create_mcp_registry();

    Project() {
        base = fs::temp_directory_path() /
               ("yr_gentool_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        root = base / "project";
        scene = root / "scenes";
        outside = base / "outside";
        fs::create_directories(scene);
        fs::create_directories(outside);
#ifdef _WIN32
        const std::string cmd =
            "cmd /c mklink /J \"" + (root / "link").string() + "\" \"" + outside.string() + "\" >nul";
        REQUIRE(std::system(cmd.c_str()) == 0);
#else
        fs::create_directory_symlink(outside, root / "link");
#endif
        yr::ai_bridge::McpEngineHooks hooks;
        hooks.active_scene_dir = [this] { return scene; };
        hooks.allowed_path_roots = {root};
        yr::ai_bridge::register_default_tools(*registry, world, std::move(hooks));
    }
    ~Project() {
        std::error_code ec;
        fs::remove(root / "link", ec); // the junction first, never its target's content through it
        fs::remove_all(base, ec);
    }
    yr::Result<std::string> convert(const std::string& args) {
        return registry->invoke("asset.convert_generated", args);
    }
};

} // namespace

TEST_CASE("asset.convert_generated converts inside the project and refuses to leave it",
          "[ai_bridge][generated]") {
    Project p;
    const auto glb = yr::test::synthetic_pbr_glb(p.base, 40, 60, 16);
    glb.write(p.root / "raw" / "orb.glb");
    glb.write(p.outside / "orb.glb");

    const auto done = p.convert(R"({"source_path":"../raw/orb.glb","dest_dir":"../assets/orb","max_triangles":1000})");
    REQUIRE(done.has_value());
    INFO(*done);
    CHECK(done->find(R"("mesh":"../assets/orb/orb.glb")") != std::string::npos);
    CHECK(done->find(R"("material":"../assets/orb/orb.yun.mat.json")") != std::string::npos);
    CHECK(done->find(R"("budget_met":true)") != std::string::npos);
    CHECK(fs::exists(p.root / "assets" / "orb" / "orb_albedo.dds"));

    for (const char* args : {
             R"({"source_path":"../../outside/orb.glb","dest_dir":"../a"})",
             R"({"source_path":"../link/orb.glb","dest_dir":"../a"})",
             R"({"source_path":"../raw/orb.glb","dest_dir":"../../outside"})",
             R"({"source_path":"../raw/orb.glb","dest_dir":"../link/a"})",
             R"({"source_path":"../raw/orb.glb","dest_dir":"../a","textures":{"albedo":"../../outside/x.png"}})",
             R"({"source_path":"../raw/orb.glb","dest_dir":"../a","textures":{"albdo":"../x.png"}})",
             R"({"source_path":"../raw/orb.gltf","dest_dir":"../a"})",
             R"({"source_path":"../raw/orb.glb"})",
         }) {
        INFO(args);
        const auto refused = p.convert(args);
        REQUIRE_FALSE(refused.has_value());
        CHECK(refused.error().code == yr::ErrorCode::InvalidArgument);
    }
    CHECK_FALSE(fs::exists(p.outside / "orb.yun.mat.json"));
    CHECK_FALSE(fs::exists(p.outside / "a"));
}

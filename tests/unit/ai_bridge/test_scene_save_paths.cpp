// scene.save never leaves its trusted folders, including through a junction / directory link.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/mcp_server.hpp"

#include <glaze/glaze.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace {

namespace fs = std::filesystem;

// scene/ is the trusted folder, outside/ is not; scene/link points at outside/.
struct LinkedDirs {
    fs::path base;
    fs::path scene;
    fs::path outside;
    LinkedDirs() {
        base = fs::temp_directory_path() /
               ("yr_savepath_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        scene = base / "scene";
        outside = base / "outside";
        fs::create_directories(scene);
        fs::create_directories(outside);
#ifdef _WIN32
        // Junctions need no privilege, unlike directory symlinks.
        const std::string cmd =
            "cmd /c mklink /J \"" + (scene / "link").string() + "\" \"" + outside.string() + "\" >nul";
        REQUIRE(std::system(cmd.c_str()) == 0);
#else
        fs::create_directory_symlink(outside, scene / "link");
#endif
    }
    ~LinkedDirs() {
        std::error_code ec;
        fs::remove(scene / "link", ec); // the link itself, before the recursive delete
        fs::remove_all(base, ec);
    }
};

bool save(yr::ai_bridge::IMcpToolRegistry& registry, const fs::path& path) {
    std::string quoted;
    REQUIRE_FALSE(glz::write_json(path.generic_string(), quoted));
    return registry.invoke("scene.save", R"({"scene_path":)" + quoted + "}").has_value();
}

} // namespace

TEST_CASE("scene.save without allowed roots stays in the scene folder or cwd", "[ai_bridge][scene_save][paths]") {
    LinkedDirs dirs;
    yr::ecs::World world;
    yr::ai_bridge::McpEngineHooks hooks;
    hooks.active_scene_dir = [&dirs] { return dirs.scene; };
    auto registry = yr::ai_bridge::create_mcp_registry();
    yr::ai_bridge::register_default_tools(*registry, world, std::move(hooks));

    CHECK(save(*registry, dirs.scene / "ok.json"));
    CHECK(save(*registry, dirs.scene / "sub" / "ok.json"));
    CHECK_FALSE(save(*registry, dirs.scene / "link" / "escape.json"));
    CHECK_FALSE(save(*registry, dirs.scene / "link" / "deeper" / "escape.json"));
    CHECK_FALSE(save(*registry, dirs.outside / "escape.json"));
    CHECK_FALSE(save(*registry, "../escape.json"));
    CHECK(fs::is_empty(dirs.outside));

    // A relative path keeps meaning "under the working directory".
    const fs::path relative = "yr_savepath_relative.json";
    CHECK(save(*registry, relative));
    CHECK(fs::remove(relative));
}

TEST_CASE("scene.save with allowed roots rejects a link that leaves them", "[ai_bridge][scene_save][paths]") {
    LinkedDirs dirs;
    yr::ecs::World world;
    yr::ai_bridge::McpEngineHooks hooks;
    hooks.allowed_path_roots = {dirs.scene};
    hooks.active_scene_dir = [&dirs] { return dirs.outside; }; // must not widen explicit roots
    auto registry = yr::ai_bridge::create_mcp_registry();
    yr::ai_bridge::register_default_tools(*registry, world, std::move(hooks));

    CHECK(save(*registry, dirs.scene / "ok.json"));
    CHECK_FALSE(save(*registry, dirs.scene / "link" / "escape.json"));
    CHECK_FALSE(save(*registry, dirs.outside / "escape.json"));
    CHECK(fs::is_empty(dirs.outside));
}

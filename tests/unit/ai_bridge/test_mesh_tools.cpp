// mesh.generate / mesh.lint: confined atomic .glb writes, strict refusal, DoS limits and the
// structured lint report over MCP.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/mcp_server.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

namespace fs = std::filesystem;

constexpr const char* kTable = R"({"materials":{"oak":{"base_color":[0.5,0.35,0.2]}},"parts":[
 {"name":"leg0","material":"oak","shape":{"op":"translate","offset":[-0.45,0.35,-0.25],"children":[{"op":"box","size":[0.05,0.7,0.05]}]}},
 {"name":"leg1","material":"oak","shape":{"op":"translate","offset":[0.45,0.35,-0.25],"children":[{"op":"box","size":[0.05,0.7,0.05]}]}},
 {"name":"leg2","material":"oak","shape":{"op":"translate","offset":[-0.45,0.35,0.25],"children":[{"op":"box","size":[0.05,0.7,0.05]}]}},
 {"name":"leg3","material":"oak","shape":{"op":"translate","offset":[0.45,0.35,0.25],"children":[{"op":"box","size":[0.05,0.7,0.05]}]}},
 {"name":"top","material":"oak","shape":{"op":"translate","offset":[0,0.72,0],"children":[{"op":"box","size":[1,0.04,0.6]}]}}]})";

/// The table with a vase hovering 4 cm above its top.
std::string floating_vase() {
    std::string json = kTable;
    json.insert(json.rfind(']'), R"(,{"name":"vase","shape":{"op":"translate","offset":[0,0.83,0],"children":[{"op":"box","size":[0.1,0.1,0.1]}]}})");
    return json;
}

struct Project {
    fs::path base, root, scene, outside;
    yr::ecs::World world;
    std::unique_ptr<yr::ai_bridge::IMcpToolRegistry> registry = yr::ai_bridge::create_mcp_registry();

    Project() {
        base = fs::temp_directory_path() /
               ("yr_meshtools_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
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
        hooks.writable_roots = {root};
        yr::ai_bridge::register_default_tools(*registry, world, std::move(hooks));
    }
    ~Project() {
        std::error_code ec;
        fs::remove(root / "link", ec);
        fs::remove_all(base, ec);
    }
    yr::Result<std::string> call(const char* tool, const std::string& args) { return registry->invoke(tool, args); }
    bool fails(const char* tool, const std::string& args, yr::ErrorCode code) {
        const auto r = call(tool, args);
        return !r && r.error().code == code;
    }
};

glz::generic parse(const std::string& json) {
    glz::generic doc{};
    REQUIRE_FALSE(glz::read_json(doc, json));
    return doc;
}

} // namespace

TEST_CASE("mesh.generate writes a linted watertight .glb inside the project", "[ai_bridge][mesh_tools]") {
    Project p;
    const auto names = p.registry->list_tools();
    CHECK(std::ranges::any_of(names, [](const auto& t) { return t.name == "mesh.generate"; }));
    CHECK(std::ranges::any_of(names, [](const auto& t) { return t.name == "mesh.lint"; }));

    const std::string args = std::string(R"({"output_path":"props/table.glb","recipe":)") + kTable + "}";
    const auto r = p.call("mesh.generate", args);
    REQUIRE(r.has_value());
    auto doc = parse(*r);
    CHECK(doc["ok"].get_boolean());
    CHECK(doc["exported"].get_boolean());
    CHECK(doc["path"].get_string() == "props/table.glb");
    CHECK(doc["part_count"].get_number() == 5);
    CHECK(doc["triangle_count"].get_number() == 60);
    CHECK(doc["lint"]["defects"].get_array().empty());
    CHECK(doc["total_ms"].get_number() >= doc["build_ms"].get_number());
    REQUIRE(fs::exists(p.scene / "props" / "table.glb"));
    CHECK(fs::file_size(p.scene / "props" / "table.glb") == static_cast<std::uintmax_t>(doc["bytes"].get_number()));

    // Never replaced unless asked.
    CHECK(p.fails("mesh.generate", args, yr::ErrorCode::AlreadyExists));
    const std::string again = std::string(R"({"overwrite":true,"output_path":"props/table.glb","recipe":)") + kTable + "}";
    CHECK(p.call("mesh.generate", again).has_value());

    // The exported file lints clean from the .glb itself (welded by position).
    const auto from_glb = p.call("mesh.lint", R"({"glb_path":"props/table.glb"})");
    REQUIRE(from_glb.has_value());
    doc = parse(*from_glb);
    CHECK(doc["source"].get_string() == "glb");
    CHECK(doc["ok"].get_boolean());
    CHECK(doc["part_count"].get_number() == 5);
    CHECK(doc["lint"]["contact_count"].get_number() == 4);

    // A recipe file works the same way.
    {
        std::ofstream out(p.scene / "table.recipe.json", std::ios::binary);
        out << kTable;
    }
    CHECK(p.call("mesh.generate", R"({"output_path":"table2.glb","recipe_path":"table.recipe.json"})").has_value());
    CHECK(fs::exists(p.scene / "table2.glb"));
}

TEST_CASE("mesh.generate strict refuses defects and mesh.lint reports them", "[ai_bridge][mesh_tools]") {
    Project p;
    const std::string vase = floating_vase();
    const auto refused = p.call("mesh.generate", R"({"strict":true,"output_path":"vase.glb","recipe":)" + vase + "}");
    REQUIRE(refused.has_value());
    auto doc = parse(*refused);
    CHECK_FALSE(doc["ok"].get_boolean());
    CHECK_FALSE(doc["exported"].get_boolean());
    CHECK_FALSE(fs::exists(p.scene / "vase.glb"));
    auto& defects = doc["lint"]["defects"].get_array();
    REQUIRE(defects.size() == 1);
    CHECK(defects[0]["type"].get_string() == "floating");
    CHECK(defects[0]["part"].get_string() == "vase");
    CHECK(defects[0]["other_part"].get_string() == "top");
    CHECK(std::abs(defects[0]["value"].get_number() - 0.04) < 1e-5);
    CHECK_FALSE(defects[0]["hint"].get_string().empty());

    // Without strict the defective prop is still exported, with the same report.
    const auto lenient = p.call("mesh.generate", R"({"output_path":"vase.glb","recipe":)" + vase + "}");
    REQUIRE(lenient.has_value());
    CHECK(parse(*lenient)["exported"].get_boolean());

    const auto linted = p.call("mesh.lint", R"({"recipe":)" + vase + "}");
    REQUIRE(linted.has_value());
    doc = parse(*linted);
    CHECK(doc["source"].get_string() == "recipe");
    CHECK(doc["lint"]["defects"].get_array().size() == 1);
    // Lint overrides: anchoring the vase makes it supported.
    const auto anchored = p.call("mesh.lint", R"({"lint":{"anchored_parts":["vase"]},"recipe":)" + vase + "}");
    REQUIRE(anchored.has_value());
    CHECK(parse(*anchored)["ok"].get_boolean());
}

TEST_CASE("mesh tools stay inside the project and refuse oversized input", "[ai_bridge][mesh_tools][security]") {
    Project p;
    const std::string recipe = std::string(R"(,"recipe":)") + kTable + "}";
    CHECK(p.fails("mesh.generate", R"({"output_path":"../../outside/x.glb")" + recipe, yr::ErrorCode::InvalidArgument));
    CHECK(p.fails("mesh.generate", R"({"output_path":"../link/x.glb")" + recipe, yr::ErrorCode::InvalidArgument));
    CHECK(p.fails("mesh.generate", R"({"output_path":"x.obj")" + recipe, yr::ErrorCode::InvalidArgument));
    CHECK(p.fails("mesh.generate", R"({"output_path":"x.glb.exe")" + recipe, yr::ErrorCode::InvalidArgument));
    {
        std::ofstream out(p.outside / "r.json", std::ios::binary);
        out << kTable;
    }
    CHECK(p.fails("mesh.generate", R"({"output_path":"x.glb","recipe_path":"../link/r.json"})",
                  yr::ErrorCode::InvalidArgument));
    CHECK(p.fails("mesh.generate", R"({"output_path":"x.glb","recipe_path":"r.json")" + recipe,
                  yr::ErrorCode::InvalidArgument)); // both sources
    CHECK(p.fails("mesh.generate", R"({"output_path":"x.glb"})", yr::ErrorCode::InvalidArgument));
    CHECK(p.fails("mesh.lint", R"({"recipe_path":"notes.txt"})", yr::ErrorCode::InvalidArgument));
    CHECK(p.fails("mesh.lint", R"({"glb_path":"../../outside/a.glb"})", yr::ErrorCode::InvalidArgument));
    CHECK(fs::exists(p.outside / "r.json"));
    CHECK(std::distance(fs::directory_iterator(p.outside), fs::directory_iterator{}) == 1);

    // A .glb whose buffer lives elsewhere (through the junction) is not followed.
    {
        std::string json = R"({"asset":{"version":"2.0"},"buffers":[{"uri":"../link/x.bin","byteLength":4}]})";
        while (json.size() % 4 != 0) json += ' ';
        const auto u32le = [](std::uint32_t v) {
            return std::string{char(v & 0xFF), char((v >> 8) & 0xFF), char((v >> 16) & 0xFF), char(v >> 24)};
        };
        std::ofstream out(p.scene / "external.glb", std::ios::binary);
        out << "glTF" << u32le(2) << u32le(static_cast<std::uint32_t>(20 + json.size()))
            << u32le(static_cast<std::uint32_t>(json.size())) << "JSON" << json;
    }
    CHECK(p.fails("mesh.lint", R"({"glb_path":"external.glb"})", yr::ErrorCode::InvalidArgument));

    // Deep nesting and oversized requests are refused before parsing.
    std::string deep(4000, '[');
    CHECK(p.fails("mesh.lint", R"({"recipe":)" + deep + "}", yr::ErrorCode::InvalidArgument));
    const std::string huge = R"({"recipe":{"parts":[],"pad":")" + std::string(2u << 20, 'a') + "\"}}";
    CHECK(p.fails("mesh.lint", huge, yr::ErrorCode::InvalidArgument));
    // The recipe limits apply through MCP (segments above 128).
    CHECK_FALSE(p.call("mesh.lint", R"({"recipe":{"parts":[{"name":"s","shape":{"op":"sphere","radius":1,"segments":4096}}]}})")
                    .has_value());
    CHECK_FALSE(fs::exists(p.scene / "x.glb"));
}

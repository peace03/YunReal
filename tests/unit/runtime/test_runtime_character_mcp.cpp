// Item 207 (D1-a review): MCP character.drive rejects malicious input (non-finite speed, NaN-like /
// huge / too many waypoints) before touching any entity; a valid request still applies.

#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <glaze/glaze.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

#ifdef YR_RUNTIME_HAS_PHASE3

namespace {

namespace fs = std::filesystem;

std::string rpc(yr::ai_bridge::IMcpToolRegistry& reg, std::string_view tool, std::string_view args) {
    return yr::ai_bridge::handle_json_rpc_message(
        reg, R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":")" + std::string(tool) +
                 R"(","arguments":)" + std::string(args) + "}}");
}

bool ok(const std::string& resp) { return resp.find(R"("isError":false)") != std::string::npos; }

yr::ecs::SkinnedCharacter walker(yr::ai_bridge::IMcpToolRegistry& reg) {
    auto inspected = reg.invoke("scene.inspect", "{}");
    REQUIRE(inspected.has_value());
    yr::ecs::SceneDocument doc{};
    REQUIRE_FALSE(glz::read<glz::opts{.error_on_unknown_keys = false}>(doc, *inspected));
    yr::ecs::SkinnedCharacter out{};
    bool found = false;
    for (const auto& e : doc.entities) {
        if (e.id == "walker" && e.components->skinned_character) {
            out = *e.components->skinned_character;
            found = true;
        }
    }
    CHECK(found);
    return out;
}

} // namespace

TEST_CASE("MCP character.drive rejects NaN-like speeds and huge paths (item 207)", "[runtime][mcp][character][207]") {
    const fs::path dir = fs::temp_directory_path() /
                         ("yr_char_mcp_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir);
    std::ofstream(dir / "c.yun.scene.json") << R"({
  "version": "1.0",
  "entities": [
    { "id": "walker", "components": { "Transform": { "position": [0.0, 0.0, 0.0] },
      "SkinnedCharacter": { "character": "none.character.json", "path": [[0, 0, 0], [2, 0, 0]], "speed_mps": 1.2 } } }
  ]
})";
    yr::runtime::EngineRuntime rt;
    REQUIRE(rt.initialize({.headless = true, .enable_rhi = false, .enable_audio = false, .enable_hot_reload = false})
                .has_value());
    REQUIRE(rt.load_scene_file(dir / "c.yun.scene.json").has_value());
    auto& reg = rt.mcp_registry();

    CHECK_FALSE(ok(rpc(reg, "character.drive", R"({"speed_mps": 1e39})")));
    CHECK_FALSE(ok(rpc(reg, "character.drive", R"({"path": [[0, 0, 0], [1e30, 0, 0]]})")));
    std::string many = R"({"path": [)";
    for (int i = 0; i < 1025; ++i) many += (i ? ",[" : "[") + std::to_string(i % 7) + ",0,0]";
    many += "]}";
    CHECK_FALSE(ok(rpc(reg, "character.drive", many)));
    // Rejected requests changed nothing (also not the speed sent next to a bad path).
    CHECK_FALSE(ok(rpc(reg, "character.drive", R"({"speed_mps": 2.0, "path": [[1e30, 0, 0]]})")));
    auto c = walker(reg);
    CHECK(c.path.size() == 2u);
    CHECK(c.speed_mps == 1.2f);

    REQUIRE(ok(rpc(reg, "character.drive", R"({"speed_mps": 2.0, "path": [[0, 0, 0], [3, 0, 1], [5, 0, 5]]})")));
    c = walker(reg);
    CHECK(c.path.size() == 3u);
    CHECK(c.speed_mps == 2.0f);
    CHECK(c.garments.empty()); // Phase I-1b: off unless asked for
    REQUIRE(ok(rpc(reg, "character.drive", R"({"garments": "a.garment.json,b.garment.json"})")));
    CHECK(walker(reg).garments == "a.garment.json,b.garment.json");
    REQUIRE(ok(rpc(reg, "character.drive", R"({"garments": ""})")));
    CHECK(walker(reg).garments.empty());
    CHECK(walker(reg).hair.empty()); // Phase J-1: off unless asked for
    REQUIRE(ok(rpc(reg, "character.drive", R"({"hair": "a.hair.json"})")));
    CHECK(walker(reg).hair == "a.hair.json");
    REQUIRE(ok(rpc(reg, "character.drive", R"({"hair": ""})")));
    CHECK(walker(reg).hair.empty());
    CHECK(walker(reg).skin.empty()); // Phase J-3: off unless asked for
    REQUIRE(ok(rpc(reg, "character.drive", R"({"skin": "a.skin.json"})")));
    CHECK(walker(reg).skin == "a.skin.json");
    REQUIRE(ok(rpc(reg, "character.drive", R"({"skin": ""})")));
    CHECK(walker(reg).skin.empty());
    CHECK(walker(reg).face.empty()); // Phase J-4: off unless asked for
    REQUIRE(ok(rpc(reg, "character.drive", R"({"face": "a.face.json"})")));
    CHECK(walker(reg).face == "a.face.json");
    REQUIRE(ok(rpc(reg, "character.drive", R"({"face": ""})")));
    CHECK(walker(reg).face.empty());
    std::error_code ec;
    fs::remove_all(dir, ec);
}

#endif

#include <catch2/catch_test_macros.hpp>

#include "yunreal/scene/scene_manager.hpp"
#include "yunreal/script/script_engine.hpp"

#include <glaze/glaze.hpp>

TEST_CASE("SceneManager & IScriptEngine contract stubs compile cleanly", "[scene][script][contract]") {
    constexpr const char* kPrefabJson = R"({
        "$schema": "../../schemas/yun.prefab.schema.json",
        "version": "1.0",
        "name": "OrbitalSphere",
        "root": {
            "id": "sphere_root",
            "components": {
                "Transform": { "position": [0.0, 1.0, 0.0] },
                "ScriptComponent": { "module_path": "scripts/spin.ts", "enabled": true }
            }
        }
    })";

    yr::scene::PrefabDocument doc;
    const auto ec = glz::read_json(doc, kPrefabJson);
    REQUIRE(!ec);
    REQUIRE(doc.version == "1.0");
    REQUIRE(doc.root.id == "sphere_root");
    REQUIRE(doc.root.components.has_value());
    REQUIRE(doc.root.components->script.has_value());

    yr::scene::SceneManager scene_mgr;
    yr::ecs::World world;
    auto patch_ret = scene_mgr.patch_scene_atomic(world, "[]");
    REQUIRE(!patch_ret.has_value());
    REQUIRE(patch_ret.error().code == yr::ErrorCode::NotImplemented);

    auto script_ret = yr::script::create_quickjs_script_engine({});
    REQUIRE(!script_ret.has_value());
    REQUIRE(script_ret.error().code == yr::ErrorCode::NotImplemented);
}

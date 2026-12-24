#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/scene/scene_manager.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <glaze/glaze.hpp>
#include <string>
#include <string_view>

namespace {

struct TempDirGuard {
    std::filesystem::path dir;
    explicit TempDirGuard(std::string_view suffix) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() /
              ("yr_scene_test_" + std::string(suffix) + "_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

void write_text_file(const std::filesystem::path& path,
                     std::string_view text,
                     bool bump_mtime = false) {
    std::filesystem::create_directories(path.parent_path());
    std::error_code ec;
    const bool existed = std::filesystem::exists(path, ec);
    const auto old_time = existed ? std::filesystem::last_write_time(path, ec)
                                  : std::filesystem::file_time_type{};
    {
        std::ofstream out(path, std::ios::out | std::ios::trunc | std::ios::binary);
        REQUIRE(out.is_open());
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        REQUIRE(out.good());
    }
    if (bump_mtime && existed) {
        const auto next_time = old_time + std::chrono::seconds(2);
        std::filesystem::last_write_time(path, next_time, ec);
    }
}

} // namespace

TEST_CASE("SceneManager loads prefabs, resolves base_prefab inheritance, and rejects cycles",
          "[scene][prefab]") {
    TempDirGuard tmp("prefab_inherit");

    const auto base_path = tmp.dir / "base_orb.yun.prefab.json";
    write_text_file(base_path, R"({
        "$schema": "../../schemas/yun.prefab.schema.json",
        "version": "1.0",
        "name": "BaseOrb",
        "root": {
            "id": "orb_root",
            "name": "BaseOrbRoot",
            "components": {
                "Transform": { "position": [0.0, 1.0, 0.0], "scale": [1.0, 1.0, 1.0] },
                "MeshRenderer": { "mesh": "procedural://uv_sphere", "material": "gold.yun.mat.json" },
                "SkyAtmosphere": { "sun_intensity": 25.0 },
                "PostProcessVolume": { "bloom_intensity": 0.12, "exposure_ev": 0.5 }
            }
        },
        "children": [
            {
                "id": "halo_ring",
                "name": "HaloRing",
                "components": {
                    "Transform": { "position": [0.0, 0.5, 0.0] }
                }
            }
        ]
    })");

    const auto derived_path = tmp.dir / "hero_orb.yun.prefab.json";
    write_text_file(derived_path, R"({
        "version": "1.0",
        "name": "HeroOrb",
        "base_prefab": "base_orb.yun.prefab.json",
        "root": {
            "id": "hero_orb_root",
            "components": {
                "Transform": { "position": [2.0, 3.0, 4.0] },
                "ScriptComponent": { "module_path": "scripts/spin.ts", "props_json": "{\"rpm\":30}", "enabled": true }
            }
        },
        "children": [
            {
                "id": "satellite",
                "parent": "halo_ring",
                "components": {
                    "Transform": { "position": [1.0, 0.0, 0.0] }
                }
            }
        ]
    })");

    yr::scene::SceneManager mgr;
    auto loaded = mgr.load_prefab(derived_path);
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->name == "HeroOrb");
    REQUIRE(loaded->root.components.has_value());
    REQUIRE(loaded->root.components->transform.has_value());
    REQUIRE(loaded->root.components->transform->position[0] == Catch::Approx(2.0f));
    REQUIRE(loaded->root.components->mesh_renderer.has_value());
    REQUIRE(loaded->root.components->mesh_renderer->mesh == "procedural://uv_sphere");
    REQUIRE(loaded->root.components->script.has_value());
    REQUIRE(loaded->root.components->sky_atmosphere.has_value());
    REQUIRE(loaded->root.components->sky_atmosphere->sun_intensity == Catch::Approx(25.0f));
    REQUIRE(loaded->root.components->post_process_volume.has_value());
    REQUIRE(loaded->root.components->post_process_volume->exposure_ev == Catch::Approx(0.5f));
    REQUIRE(loaded->children.has_value());
    REQUIRE(loaded->children->size() == 2u);

    yr::ecs::World world;
    yr::ecs::SceneComponents inst_overrides;
    inst_overrides.transform = yr::ecs::Transform{.position = {9.0f, 8.0f, 7.0f}};

    auto inst_a = mgr.instantiate_prefab(world, *loaded, "hero_a", inst_overrides);
    REQUIRE(inst_a.has_value());
    REQUIRE(inst_a->is_alive());
    auto prefab_target = inst_a->target(flecs::IsA);
    REQUIRE(prefab_target.is_valid());
    REQUIRE(prefab_target.has(flecs::Prefab));
    REQUIRE(inst_a->has<yr::ecs::Transform>());
    REQUIRE(inst_a->get<yr::ecs::Transform>().position[0] == Catch::Approx(9.0f));
    REQUIRE(inst_a->has<yr::ecs::ScriptComponent>());
    REQUIRE(inst_a->has<yr::ecs::SkyAtmosphere>());
    REQUIRE(inst_a->has<yr::ecs::PostProcessVolume>());

    // ChildOf hierarchy check (including nested satellite -> halo_ring -> hero_a)
    flecs::entity halo = inst_a->lookup("halo_ring");
    REQUIRE(halo.is_valid());
    REQUIRE(halo.has(flecs::ChildOf, *inst_a));
    flecs::entity sat = halo.lookup("satellite");
    REQUIRE(sat.is_valid());
    REQUIRE(sat.has(flecs::ChildOf, halo));

    // Second instance without override retains prefab default Transform
    auto inst_b = mgr.instantiate_prefab(world, *loaded, "hero_b");
    REQUIRE(inst_b.has_value());
    REQUIRE(inst_b->get<yr::ecs::Transform>().position[0] == Catch::Approx(2.0f));

    // Circular base_prefab inheritance (A -> B -> A) must return InvalidArgument
    const auto cycle_a = tmp.dir / "cycle_a.yun.prefab.json";
    const auto cycle_b = tmp.dir / "cycle_b.yun.prefab.json";
    write_text_file(cycle_a, R"({
        "version": "1.0",
        "base_prefab": "cycle_b.yun.prefab.json",
        "root": { "id": "a" }
    })");
    write_text_file(cycle_b, R"({
        "version": "1.0",
        "base_prefab": "cycle_a.yun.prefab.json",
        "root": { "id": "b" }
    })");

    auto cycle_res = mgr.load_prefab(cycle_a);
    REQUIRE(!cycle_res.has_value());
    REQUIRE(cycle_res.error().code == yr::ErrorCode::InvalidArgument);
}

TEST_CASE("SceneManager patch_scene_atomic applies /settings patches to the caller's settings",
          "[scene][patch]") {
    yr::ecs::World world;
    yr::scene::SceneManager mgr;
    yr::ecs::SceneSettings settings;
    settings.seed = 7;
    REQUIRE(mgr.patch_scene_atomic(world, R"([{"op":"add","path":"/settings/environment_hdri","value":"a.hdr"}])",
                                   &settings)
                .has_value());
    CHECK(settings.environment_hdri == "a.hdr");
    CHECK(settings.seed == 7);
}

TEST_CASE("SceneManager patch_scene_atomic applies valid patches and rolls back on failure",
          "[scene][patch]") {
    yr::ecs::World world;
    constexpr const char* kInitialScene = R"({
        "version": "1.0",
        "entities": [
            {
                "id": "sun",
                "name": "SunLight",
                "components": {
                    "Transform": { "position": [0.0, 10.0, 0.0] },
                    "DirectionalLight": { "intensity_lux": 90000.0 }
                }
            },
            {
                "id": "hero",
                "name": "HeroSphere",
                "components": {
                    "Transform": { "position": [1.0, 2.0, 3.0] }
                }
            }
        ]
    })";
    REQUIRE(yr::ecs::load_scene_json(world, kInitialScene).has_value());

    yr::scene::SceneManager mgr;

    // Locate hero index in serialized scene JSON to patch deterministically
    auto exported = yr::ecs::save_scene_json(world);
    REQUIRE(exported.has_value());
    const bool hero_first = exported->find("\"id\": \"hero\"") < exported->find("\"id\": \"sun\"");
    const std::string hero_idx = hero_first ? "0" : "1";

    const std::string valid_patch =
        R"([{"op":"replace","path":"/entities/)" + hero_idx +
        R"(/components/Transform/position","value":[42.0, 5.0, -3.0]}])";
    auto patch_ok = mgr.patch_scene_atomic(world, valid_patch);
    REQUIRE(patch_ok.has_value());

    flecs::entity hero = world.raw().lookup("hero");
    REQUIRE(hero.is_valid());
    REQUIRE(hero.get<yr::ecs::Transform>().position[0] == Catch::Approx(42.0f));
    REQUIRE(hero.get<yr::ecs::Transform>().position[1] == Catch::Approx(5.0f));
    REQUIRE(hero.get<yr::ecs::Transform>().position[2] == Catch::Approx(-3.0f));

    // Invalid patch (nonexistent JSON pointer path) must fail without damaging World
    auto bad_path_res = mgr.patch_scene_atomic(
        world, R"([{"op":"replace","path":"/entities/99/components/Transform/position","value":[0,0,0]}])");
    REQUIRE(!bad_path_res.has_value());

    hero = world.raw().lookup("hero");
    REQUIRE(hero.is_valid());
    REQUIRE(hero.get<yr::ecs::Transform>().position[0] == Catch::Approx(42.0f));

    // Patch introducing a broken parent reference fails staging validation and preserves live World
    auto bad_parent_res = mgr.patch_scene_atomic(
        world,
        R"([{"op":"add","path":"/entities/-","value":{"id":"orphan","parent":"does_not_exist"}}])");
    REQUIRE(!bad_parent_res.has_value());
    REQUIRE(!world.raw().lookup("orphan").is_valid());
    REQUIRE(world.raw().lookup("hero").is_valid());
    REQUIRE(world.raw().lookup("hero").get<yr::ecs::Transform>().position[0] == Catch::Approx(42.0f));
}

TEST_CASE("SceneManager watch_file reloads valid changes and isolates broken JSON edits",
          "[scene][watch]") {
    TempDirGuard tmp("scene_watch");
    const auto scene_path = tmp.dir / "live.yun.scene.json";

    write_text_file(scene_path, R"({
        "version": "1.0",
        "entities": [
            {
                "id": "cube",
                "components": { "Transform": { "position": [1.0, 0.0, 0.0] } }
            }
        ]
    })");

    yr::ecs::World world;
    REQUIRE(yr::ecs::load_scene_file(world, scene_path).has_value());

    yr::scene::SceneManager mgr;
    mgr.watch_file(scene_path);

    // No changes yet
    auto empty_events = mgr.poll_and_reload(world);
    REQUIRE(empty_events.has_value());
    REQUIRE(empty_events->empty());

    // Valid edit -> live world updated
    write_text_file(scene_path, R"({
        "version": "1.0",
        "entities": [
            {
                "id": "cube",
                "components": { "Transform": { "position": [7.5, 2.0, 0.0] } }
            }
        ]
    })",
                    true);

    auto ok_events = mgr.poll_and_reload(world);
    REQUIRE(ok_events.has_value());
    REQUIRE(ok_events->size() == 1u);
    REQUIRE((*ok_events)[0].succeeded);
    REQUIRE(world.raw().lookup("cube").get<yr::ecs::Transform>().position[0] == Catch::Approx(7.5f));

    // Broken JSON edit -> live world preserved, failed event reported
    write_text_file(scene_path, "{ invalid json !!!", true);
    auto err_events = mgr.poll_and_reload(world);
    REQUIRE(err_events.has_value());
    REQUIRE(err_events->size() == 1u);
    REQUIRE(!(*err_events)[0].succeeded);
    REQUIRE(!(*err_events)[0].error_message.empty());
    REQUIRE(world.raw().lookup("cube").is_valid());
    REQUIRE(world.raw().lookup("cube").get<yr::ecs::Transform>().position[0] == Catch::Approx(7.5f));

    // Unwatch stops further events
    mgr.unwatch_file(scene_path);
    write_text_file(scene_path, R"({"version":"1.0","entities":[]})", true);
    auto after_unwatch = mgr.poll_and_reload(world);
    REQUIRE(after_unwatch.has_value());
    REQUIRE(after_unwatch->empty());
}

TEST_CASE("SceneManager patch_scene_atomic preserves duplicate prefab children, tags, and IsA inheritance",
          "[scene][prefab][patch][regression]") {
    TempDirGuard tmp("multi_prefab_patch");
    const auto prefab_path = tmp.dir / "car.yun.prefab.json";
    write_text_file(prefab_path, R"({
        "version": "1.0",
        "name": "CarPrefab",
        "root": {
            "id": "car",
            "tags": ["Vehicle", "Renderable"],
            "components": {
                "Transform": { "position": [0.0, 0.0, 0.0] },
                "MeshRenderer": { "mesh": "procedural://cube", "material": "mat/car.yun.mat.json" }
            }
        },
        "children": [
            {
                "id": "wheel",
                "name": "FrontWheel",
                "tags": ["WheelTag"],
                "components": {
                    "Transform": { "position": [1.0, 0.0, 0.0] }
                }
            },
            {
                "id": "hubcap",
                "parent": "wheel",
                "components": {
                    "Transform": { "position": [0.1, 0.0, 0.0] }
                }
            }
        ]
    })");

    yr::scene::SceneManager mgr;
    auto prefab_res = mgr.load_prefab(prefab_path);
    REQUIRE(prefab_res.has_value());

    yr::ecs::World world;
    auto car1 = mgr.instantiate_prefab(world, *prefab_res, "car_1");
    auto car2 = mgr.instantiate_prefab(world, *prefab_res, "car_2");
    REQUIRE(car1.has_value());
    REQUIRE(car2.has_value());

    // Duplicate instance_name must fail with AlreadyExists
    auto dup = mgr.instantiate_prefab(world, *prefab_res, "car_1");
    REQUIRE(!dup.has_value());
    REQUIRE(dup.error().code == yr::ErrorCode::AlreadyExists);

    auto exported = yr::ecs::save_scene_json(world);
    REQUIRE(exported.has_value());

    // Verify car_2 inherits Transform instead of owning it, and patch another entity/override
    REQUIRE(!car2->owns<yr::ecs::Transform>());
    flecs::entity extra = world.create_entity("beacon");
    extra.set<yr::ecs::Transform>(yr::ecs::Transform{.position = {0.0f, 5.0f, 0.0f}});

    exported = yr::ecs::save_scene_json(world);
    REQUIRE(exported.has_value());
    yr::ecs::SceneDocument doc;
    REQUIRE(!glz::read_json(doc, *exported));

    int beacon_idx = -1;
    for (int i = 0; i < static_cast<int>(doc.entities.size()); ++i) {
        if (doc.entities[static_cast<size_t>(i)].id == "beacon") {
            beacon_idx = i;
            break;
        }
    }
    REQUIRE(beacon_idx >= 0);

    const std::string patch =
        R"([{"op":"replace","path":"/entities/)" + std::to_string(beacon_idx) +
        R"(/components/Transform/position","value":[0.0, 12.0, 0.0]}])";
    REQUIRE(mgr.patch_scene_atomic(world, patch).has_value());

    REQUIRE(world.raw().lookup("beacon").get<yr::ecs::Transform>().position[1] == Catch::Approx(12.0f));

    flecs::entity r1 = world.raw().lookup("car_1");
    flecs::entity r2 = world.raw().lookup("car_2");
    REQUIRE(r1.is_valid());
    REQUIRE(r2.is_valid());
    REQUIRE(r1.target(flecs::IsA).is_valid());
    REQUIRE(r2.target(flecs::IsA).is_valid());
    REQUIRE(!r2.owns<yr::ecs::Transform>());

    flecs::entity w1 = r1.lookup("wheel");
    flecs::entity w2 = r2.lookup("wheel");
    REQUIRE(w1.is_valid());
    REQUIRE(w2.is_valid());
    REQUIRE(w1.lookup("hubcap").is_valid());
    REQUIRE(w2.lookup("hubcap").is_valid());

    // Verify tag entities survived patch_scene_atomic
    flecs::entity tag_scope = world.raw().lookup("::yr::yr_tags");
    REQUIRE(tag_scope.is_valid());
    flecs::entity wheel_tag = tag_scope.lookup("WheelTag");
    REQUIRE(wheel_tag.is_valid());
    REQUIRE(w1.has(wheel_tag));
    REQUIRE(w2.has(wheel_tag));
}

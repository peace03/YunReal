#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/prefab/command_stack.hpp"
#include "yunreal/prefab/prefab_registry.hpp"
#include "yunreal/prefab/schema_validator.hpp"

#include <string>
#include <unordered_map>

using namespace yr;
using namespace yr::prefab;

namespace {

PrefabAsset make_bulb_prefab() {
    PrefabAsset p{};
    p.guid = make_prefab_guid("prop/bulb");
    p.name = "Bulb";
    p.nodes.push_back(PrefabNode{
        .node_guid = "bulb_root",
        .name = "BulbRoot",
        .components_json = R"({"Transform":{"position":[0,2.5,0],"rotation_euler_deg":[0,0,0],"scale":[0.2,0.2,0.2]},"PointLight":{"color":[1.0,0.9,0.7],"intensity_lumens":1200.0,"radius":8.0}})",
    });
    return p;
}

PrefabAsset make_lamp_prefab(const std::string& bulb_guid) {
    PrefabAsset p{};
    p.guid = make_prefab_guid("prop/street_lamp");
    p.name = "StreetLamp";
    p.nodes.push_back(PrefabNode{
        .node_guid = "lamp_root",
        .name = "LampPost",
        .components_json = R"({"Transform":{"position":[0,0,0],"rotation_euler_deg":[0,0,0],"scale":[1,1,1]},"MeshRenderer":{"mesh":"procedural://cube","material":"materials/iron.yun.mat.json"}})",
    });
    p.nodes.push_back(PrefabNode{
        .node_guid = "head",
        .name = "LampHead",
        .parent_node_guid = "lamp_root",
        .nested_prefab_guid = bulb_guid,
        .nested_overrides = {
            PropertyOverride{
                .target_node_path = "",
                .property_path = "/PointLight/radius",
                .op = "replace",
                .value_json = "12.0",
            },
        },
        .components_json = R"({"Transform":{"position":[0,3.2,0]}})",
    });
    return p;
}

} // namespace

TEST_CASE("Prefab: sparse nested prefabs store only source GUID and changed paths", "[prefab][g2a]") {
    PrefabRegistry reg;
    ecs::World world;

    const PrefabAsset bulb = make_bulb_prefab();
    const PrefabAsset lamp = make_lamp_prefab(bulb.guid);
    REQUIRE(reg.register_prefab(bulb).has_value());
    REQUIRE(reg.register_prefab(lamp).has_value());

    PrefabInstanceDesc inst_a{};
    inst_a.instance_guid = "inst_lamp_a";
    inst_a.source_prefab_guid = lamp.guid;
    inst_a.entity_id = "lamp_a";
    inst_a.overrides = {
        {.target_node_path = "", .property_path = "/Transform/position", .op = "replace", .value_json = "[4.0,0.0,1.0]"},
        {.target_node_path = "head", .property_path = "/PointLight/intensity_lumens", .op = "replace", .value_json = "3500.0"},
    };

    PrefabInstanceDesc inst_b{};
    inst_b.instance_guid = "inst_lamp_b";
    inst_b.source_prefab_guid = lamp.guid;
    inst_b.entity_id = "lamp_b";
    inst_b.overrides = {
        {.target_node_path = "", .property_path = "/Transform/position/0", .op = "replace", .value_json = "-4.0"},
    };

    // Serialized instance stores only source GUID + sparse overrides (not full component copies).
    auto inst_a_json = to_json(inst_a);
    REQUIRE(inst_a_json.has_value());
    CHECK(validate_prefab_json(*inst_a_json).valid);
    CHECK(inst_a_json->find("MeshRenderer") == std::string::npos);
    CHECK(inst_a_json->find(lamp.guid) != std::string::npos);

    auto res_a = reg.instantiate_into_world(inst_a, world);
    auto res_b = reg.instantiate_into_world(inst_b, world);
    REQUIRE(res_a.has_value());
    REQUIRE(res_b.has_value());
    REQUIRE(res_a->size() == 2u);
    REQUIRE(res_b->size() == 2u);

    // Stable entity IDs and flecs handles recorded before source edit.
    const std::string stable_guid_head_a = (*res_a)[1].stable_guid_hex;
    const flecs::entity root_a_ent = world.raw().lookup("lamp_a");
    REQUIRE(root_a_ent.is_valid());
    const u64 root_a_flecs_id = root_a_ent.id();
    const flecs::entity head_a_ent = root_a_ent.lookup("lamp_a__head");
    REQUIRE(head_a_ent.is_valid());
    const u64 head_a_flecs_id = head_a_ent.id();
    CHECK(head_a_ent.get<ecs::PointLight>().intensity_lumens == Catch::Approx(3500.0f));
    CHECK(head_a_ent.get<ecs::PointLight>().radius == Catch::Approx(12.0f)); // from lamp's nested_override

    // Edit deeply nested source prefab (bulb): change color AND intensity_lumens.
    // inst_a overrode intensity_lumens (must stay 3500) but did NOT override color (must update!).
    // inst_b overrode neither (both must update!).
    auto prop_color = reg.edit_source_property(bulb.guid, "bulb_root", "/PointLight/color", "[0.2,0.7,1.0]", &world);
    REQUIRE(prop_color.has_value());
    CHECK(prop_color->affected_instances == 2u);

    auto prop_lum = reg.edit_source_property(bulb.guid, "bulb_root", "/PointLight/intensity_lumens", "2200.0", &world);
    REQUIRE(prop_lum.has_value());
    CHECK(prop_lum->affected_instances == 2u);

    // Verify stable flecs IDs and stable GUIDs survived propagation.
    const flecs::entity root_a_after = world.raw().lookup("lamp_a");
    const flecs::entity head_a_after = root_a_after.lookup("lamp_a__head");
    const flecs::entity head_b_after = world.raw().lookup("lamp_b").lookup("lamp_b__head");
    REQUIRE(root_a_after.is_valid());
    REQUIRE(head_a_after.is_valid());
    REQUIRE(head_b_after.is_valid());
    CHECK(root_a_after.id() == root_a_flecs_id);
    CHECK(head_a_after.id() == head_a_flecs_id);

    auto resolved_a_after = reg.resolve_instance_by_guid("inst_lamp_a");
    REQUIRE(resolved_a_after.has_value());
    CHECK((*resolved_a_after)[1].stable_guid_hex == stable_guid_head_a);

    // inst_a kept intensity override (3500) and received new color (0.2, 0.7, 1.0).
    CHECK(head_a_after.get<ecs::PointLight>().intensity_lumens == Catch::Approx(3500.0f));
    CHECK(head_a_after.get<ecs::PointLight>().color[0] == Catch::Approx(0.2f));
    CHECK(head_a_after.get<ecs::PointLight>().color[2] == Catch::Approx(1.0f));

    // inst_b received BOTH new color and new intensity (2200), while keeping position.x = -4.
    CHECK(head_b_after.get<ecs::PointLight>().intensity_lumens == Catch::Approx(2200.0f));
    CHECK(head_b_after.get<ecs::PointLight>().color[0] == Catch::Approx(0.2f));
    CHECK(world.raw().lookup("lamp_b").get<ecs::Transform>().position[0] == Catch::Approx(-4.0f));

    // Setting an override back to the exact source value prunes it automatically (strictly sparse).
    auto prev = reg.set_instance_override("inst_lamp_a", "head", "/PointLight/intensity_lumens", "2200.0", &world);
    REQUIRE(prev.has_value());
    CHECK(reg.find_instance("inst_lamp_a")->overrides.size() == 1u);

    // Apply an override back to source and verify propagation to sibling instance.
    REQUIRE(reg.set_instance_override("inst_lamp_a", "", "/MeshRenderer/material",
                                      R"("materials/brass.yun.mat.json")", &world).has_value());
    auto applied = reg.apply_override_to_source("inst_lamp_a", "", "/MeshRenderer/material", &world);
    REQUIRE(applied.has_value());
    CHECK(world.raw().lookup("lamp_b").get<ecs::MeshRenderer>().material == "materials/brass.yun.mat.json");
}

TEST_CASE("Prefab: cycle detection, sparse diffing, and library round-trip", "[prefab][g2a]") {
    PrefabRegistry reg;
    PrefabAsset a{};
    a.guid = "pf_a";
    a.name = "A";
    a.nodes.push_back({.node_guid = "r", .name = "R", .components_json = "{}"});
    REQUIRE(reg.register_prefab(a).has_value());

    PrefabAsset b{};
    b.guid = "pf_b";
    b.name = "B";
    b.nodes.push_back({.node_guid = "r", .name = "R", .nested_prefab_guid = "pf_a", .components_json = "{}"});
    REQUIRE(reg.register_prefab(b).has_value());

    // Making pf_a nest pf_b must be rejected as a cycle.
    a.nodes[0].nested_prefab_guid = "pf_b";
    CHECK_FALSE(reg.register_prefab(a).has_value());

    // Sparse leaf diffing.
    const std::string base = R"({"Transform":{"position":[0,0,0],"scale":[1,1,1]},"PointLight":{"intensity_lumens":1000}})";
    const std::string edit = R"({"Transform":{"position":[0,2.5,0],"scale":[1,1,1]},"PointLight":{"intensity_lumens":1000}})";
    auto diffs = PrefabRegistry::diff_sparse_overrides("root", base, edit);
    REQUIRE(diffs.has_value());
    REQUIRE(diffs->size() == 1u);
    CHECK((*diffs)[0].property_path == "/Transform/position/1");
    CHECK((*diffs)[0].value_json == "2.5");

    // Library JSON export/import round-trip.
    auto lib_json = reg.export_library_json();
    REQUIRE(lib_json.has_value());
    CHECK(validate_prefab_json(*lib_json).valid);
    PrefabRegistry reg2;
    REQUIRE(reg2.import_library_json(*lib_json).has_value());
    CHECK(reg2.list_prefabs().size() == 2u);
}

TEST_CASE("CommandStack: Do/Undo/Redo, continuous drag Merge, transactions, and JSON round-trip",
          "[prefab][undo][g2a]") {
    ecs::World world;
    PrefabRegistry prefabs;
    std::unordered_map<std::string, std::string> sub_props{{"renderer.exposure_ev", "0.0"}};

    flecs::entity crate = world.raw().entity("hero_crate");
    crate.set<ecs::Transform>({.position = {0.0f, 1.0f, 0.0f}, .scale = {1.0f, 1.0f, 1.0f}});

    CommandStack stack(64, 500);
    stack.set_executor(make_world_edit_executor(
        &world, &prefabs,
        [&](std::string_view sub, std::string_view key, std::string_view val) -> Result<void> {
            sub_props[std::string(sub) + "." + std::string(key)] = std::string(val);
            return {};
        }));

    // 1. Continuous drag: 20 frames with same merge_key within 500ms collapse into 1 Undo step.
    for (int i = 1; i <= 20; ++i) {
        const f32 prev_x = static_cast<f32>(i - 1) * 0.1f;
        const f32 next_x = static_cast<f32>(i) * 0.1f;
        EditCommand cmd{};
        cmd.label = "Move hero_crate";
        cmd.source = "gizmo";
        cmd.timestamp_ms = 1000u + static_cast<u64>(i) * 16u;
        cmd.merge_key = "gizmo:translate:hero_crate:1";
        cmd.ops.push_back(EditOp{
            .kind = "set_property",
            .target_id = "hero_crate",
            .property_path = "/Transform/position",
            .before_json = "[" + std::to_string(prev_x) + ",1.0,0.0]",
            .after_json = "[" + std::to_string(next_x) + ",1.0,0.0]",
        });
        REQUIRE(stack.execute(std::move(cmd), true).has_value());
    }
    CHECK(stack.stats().undo_depth == 1u);
    CHECK(stack.stats().total_merged == 19u);
    CHECK(crate.get<ecs::Transform>().position[0] == Catch::Approx(2.0f));

    // 2. Subsystem property edit recorded on the same stack.
    EditCommand sub_cmd{};
    sub_cmd.label = "F3-A Exposure";
    sub_cmd.source = "inspector";
    sub_cmd.timestamp_ms = 2000u;
    sub_cmd.ops.push_back(EditOp{
        .kind = "set_subsystem_property",
        .target_id = "renderer",
        .property_path = "exposure_ev",
        .before_json = R"("0.0")",
        .after_json = R"("1.25")",
    });
    REQUIRE(stack.execute(std::move(sub_cmd), false).has_value());
    CHECK(sub_props["renderer.exposure_ev"] == "1.25");
    CHECK(stack.stats().undo_depth == 2u);

    // 3. Export history JSON, validate against schema, replay onto a brand-new world!
    auto hist_json = stack.export_history_json();
    REQUIRE(hist_json.has_value());
    CHECK(validate_edit_command_json(*hist_json).valid);

    ecs::World replay_world;
    flecs::entity replay_crate = replay_world.raw().entity("hero_crate");
    replay_crate.set<ecs::Transform>({.position = {0.0f, 1.0f, 0.0f}, .scale = {1.0f, 1.0f, 1.0f}});
    std::unordered_map<std::string, std::string> replay_sub{{"renderer.exposure_ev", "0.0"}};
    CommandStack replay_stack;
    replay_stack.set_executor(make_world_edit_executor(
        &replay_world, &prefabs,
        [&](std::string_view sub, std::string_view key, std::string_view val) -> Result<void> {
            replay_sub[std::string(sub) + "." + std::string(key)] = std::string(val);
            return {};
        }));
    REQUIRE(replay_stack.import_history_json(*hist_json, true).has_value());
    CHECK(replay_crate.get<ecs::Transform>().position[0] == Catch::Approx(2.0f));
    CHECK(replay_sub["renderer.exposure_ev"] == "1.25");

    // 4. Undo both steps -> exact original state restored; Redo brings them back.
    REQUIRE(stack.undo().has_value());
    CHECK(sub_props["renderer.exposure_ev"] == "0.0");
    REQUIRE(stack.undo().has_value());
    CHECK(crate.get<ecs::Transform>().position[0] == Catch::Approx(0.0f));
    CHECK_FALSE(stack.can_undo());
    CHECK(stack.can_redo());

    REQUIRE(stack.redo().has_value());
    CHECK(crate.get<ecs::Transform>().position[0] == Catch::Approx(2.0f));
    REQUIRE(stack.redo().has_value());
    CHECK(sub_props["renderer.exposure_ev"] == "1.25");

    // 5. Schema validator rejects malformed edit commands.
    CHECK_FALSE(validate_edit_command_json(R"({"schema_version":"9.9","label":"","source":"bad","ops":[]})").valid);
    CHECK_FALSE(validate_edit_command_json(R"({"schema_version":"1.0","label":"x","source":"ai_mcp","ops":[{"kind":"set_property","target_id":"e","property_path":"no_leading_slash","before_json":"0","after_json":"1"}]})").valid);
}

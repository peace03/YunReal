#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/asset/image_io.hpp"
#include "yunreal/core/source_path.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/editor_overlay/editor_overlay.hpp"
#include "yunreal/prefab/schema_validator.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <glaze/glaze.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <string>
#include <vector>

using namespace yr;
using namespace yr::editor_overlay;

namespace {

[[nodiscard]] std::filesystem::path find_repo_file(const std::filesystem::path& rel) {
    auto search_up = [&](std::filesystem::path cur) -> std::filesystem::path {
        std::error_code ec;
        for (int depth = 0; depth < 10 && !cur.empty(); ++depth) {
            const auto cand = cur / rel;
            if (std::filesystem::is_regular_file(cand, ec) && !ec) {
                return cand.lexically_normal();
            }
            const auto parent = cur.parent_path();
            if (parent == cur) break;
            cur = parent;
        }
        return {};
    };
    std::error_code ec;
    if (auto h = search_up(std::filesystem::current_path(ec)); !h.empty()) return h;
    return search_up(yr::source_path(__FILE__).parent_path());
}

[[nodiscard]] GizmoCamera camera_from_runtime(const runtime::EngineRuntime& rt, u32 w, u32 h) {
    const runtime::CameraView cv = rt.camera_view();
    GizmoCamera g{};
    if (cv.valid) {
        std::memcpy(glm::value_ptr(g.view_proj), cv.view_proj.data(), sizeof(cv.view_proj));
        g.position = {cv.position[0], cv.position[1], cv.position[2]};
        g.width = w;
        g.height = h;
        g.valid = true;
    }
    return g;
}

[[nodiscard]] std::size_t count_diff_pixels(const std::vector<u8>& a, const std::vector<u8>& b) {
    const std::size_t n = (std::min)(a.size(), b.size()) / 4u;
    std::size_t diff = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t off = i * 4u;
        if (a[off] != b[off] || a[off + 1] != b[off + 1] || a[off + 2] != b[off + 2]) {
            ++diff;
        }
    }
    return diff;
}

} // namespace

TEST_CASE("EditorOverlay: off by default has zero GPU cost and 0 pixel difference",
          "[editor_overlay][gpu][g2a]") {
    const auto arena = find_repo_file("samples/03_vertical_slice/scenes/arena.yun.scene.json");
    REQUIRE_FALSE(arena.empty());

    runtime::EngineRuntime rt;
    runtime::RuntimeConfig cfg{};
    cfg.headless = true;
    cfg.enable_validation = true;
    cfg.width = 320;
    cfg.height = 180;
    cfg.enable_scripts = false;
    auto init = rt.initialize(cfg);
    if (!init) SKIP("Headless Vulkan unavailable: " << init.error().message);
    REQUIRE(rt.load_scene_file(arena).has_value());

    for (int i = 0; i < 3; ++i) REQUIRE(rt.render_frame().has_value());
    auto* dev = rt.rhi_device();
    REQUIRE(dev != nullptr);
    const u64 pso_before = dev->pipeline_create_counters().created;
    auto clean_rgba = dev->readback_texture(rt.last_lit_texture());
    REQUIRE(clean_rgba.has_value());

    // Default-constructed EditorOverlay is OFF: zero GPU init, zero pipelines, zero pixels changed.
    EditorOverlay overlay;
    CHECK_FALSE(overlay.is_enabled());
    CHECK_FALSE(overlay.is_gpu_initialized());

    OverlayRenderParams p{};
    p.world = &rt.world();
    p.camera = camera_from_runtime(rt, cfg.width, cfg.height);
    p.color_target = rt.last_lit_texture();
    p.depth_target = rt.aov_texture("depth");
    p.width = cfg.width;
    p.height = cfg.height;

    auto res = overlay.render(*dev, p);
    REQUIRE(res.has_value());
    CHECK_FALSE(res->rendered);
    CHECK_FALSE(overlay.is_gpu_initialized());
    CHECK(dev->pipeline_create_counters().created == pso_before);

    auto after_rgba = dev->readback_texture(rt.last_lit_texture());
    REQUIRE(after_rgba.has_value());
    CHECK(count_diff_pixels(*clean_rgba, *after_rgba) == 0u);
    CHECK(*clean_rgba == *after_rgba);
    CHECK(dev->validation_error_count() == 0u);

    overlay.shutdown(dev);
    rt.shutdown();
}

TEST_CASE("EditorOverlay: depth test toggle (HW-Z vs X-Ray), gizmos, imGuIZMO.quat, and F3-A plug-in",
          "[editor_overlay][gpu][g2a]") {
    const auto arena = find_repo_file("samples/03_vertical_slice/scenes/arena.yun.scene.json");
    REQUIRE_FALSE(arena.empty());

    runtime::EngineRuntime rt;
    runtime::RuntimeConfig cfg{};
    cfg.headless = true;
    cfg.enable_validation = true;
    cfg.width = 640;
    cfg.height = 360;
    cfg.enable_scripts = false;
    auto init = rt.initialize(cfg);
    if (!init) SKIP("Headless Vulkan unavailable: " << init.error().message);
    REQUIRE(rt.load_scene_file(arena).has_value());
    REQUIRE(rt.step_simulation(2u, cfg.fixed_dt, cfg.seed).has_value());
    for (int i = 0; i < 3; ++i) REQUIRE(rt.render_frame().has_value());

    auto* dev = rt.rhi_device();
    REQUIRE(dev != nullptr);

    // 1. Place a thick wall mesh in front of the camera and test DebugLineRenderer HW-Z vs X-Ray.
    // Arena camera is at (0, 2.6, 8) looking toward -Z; floor & props are in front.
    // Put a bright magenta line well below the arena floor (y = -2.0) where the floor occludes it.
    DebugLineRenderer line_r;
    REQUIRE(line_r.initialize(*dev).has_value());
    DebugLineBatcher batch;
    batch.add_line(Vec3(-3.0f, -2.0f, 0.0f), Vec3(3.0f, -2.0f, 0.0f), pack_rgba8(255, 0, 255, 255), false);
    batch.add_line(Vec3(-3.0f, -2.0f, -1.0f), Vec3(3.0f, -2.0f, -1.0f), pack_rgba8(255, 0, 255, 255), false);
    const auto gcam = camera_from_runtime(rt, cfg.width, cfg.height);
    std::array<f32, 16> vp_arr{};
    std::memcpy(vp_arr.data(), glm::value_ptr(gcam.view_proj), sizeof(vp_arr));

    REQUIRE(rt.render_frame().has_value());
    auto st_depth_on = line_r.render(*dev, rt.last_lit_texture(), rhi::Format::RGBA8_UNORM,
                                     rt.aov_texture("depth"), cfg.width, cfg.height, vp_arr, batch, true, 4.0f);
    REQUIRE(st_depth_on.has_value());
    CHECK(st_depth_on->used_hardware_depth);
    auto img_depth_on = dev->readback_texture(rt.last_lit_texture());
    REQUIRE(img_depth_on.has_value());

    REQUIRE(rt.render_frame().has_value());
    auto st_xray = line_r.render(*dev, rt.last_lit_texture(), rhi::Format::RGBA8_UNORM,
                                 rt.aov_texture("depth"), cfg.width, cfg.height, vp_arr, batch, false, 4.0f);
    REQUIRE(st_xray.has_value());
    CHECK_FALSE(st_xray->used_hardware_depth);
    auto img_xray = dev->readback_texture(rt.last_lit_texture());
    REQUIRE(img_xray.has_value());

    // Under the floor, HW depth test occludes the magenta line; X-Ray reveals it!
    CHECK(count_diff_pixels(*img_depth_on, *img_xray) > 50u);
    line_r.destroy(*dev);

    // 2. Full EditorOverlay frame with physics + lights + bounds + gizmo + imGuIZMO.quat + F3-A panel.
    EditorOverlay overlay;
    overlay.set_enabled(true);
    overlay.select_entity("hero_drone");
    overlay.debug_flags().physics = true;
    overlay.debug_flags().lights = true;
    overlay.debug_flags().bounds = true;
    overlay.debug_flags().depth_test = true;
    if (auto* f3a = overlay.find_panel("f3a_subsystem_inspector")) {
        f3a->set_visible(true);
    }

    OverlayRenderParams op{};
    op.world = &rt.world();
    op.prefabs = &rt.prefab_registry();
    op.commands = &rt.edit_commands();
    op.physics_world = rt.physics_world();
    op.navmesh = rt.navmesh();
    op.ensure_subsystem_inspector = [&rt]() { return rt.ensure_subsystem_inspector(); };
    op.camera = camera_from_runtime(rt, cfg.width, cfg.height);
    op.color_target = rt.last_lit_texture();
    op.depth_target = rt.aov_texture("depth");
    op.width = cfg.width;
    op.height = cfg.height;
    op.timestamp_ms = 1000u;

    REQUIRE(rt.render_frame().has_value());
    auto ostats = overlay.render(*dev, op);
    REQUIRE(ostats.has_value());
    CHECK(ostats->rendered);
    CHECK(ostats->visible_panels == 5u);
    CHECK(ostats->imgui_vertices > 200u);
    CHECK(ostats->imgui_draw_calls >= 2u);
    CHECK(ostats->lines.depth_tested_segments > 0u);
    CHECK(ostats->lines.overlay_segments > 0u);
    CHECK(dev->validation_error_count() == 0u);

    overlay.shutdown(dev);
    rt.shutdown();
}

TEST_CASE("Runtime MCP: sparse prefab tools and edit.apply/undo/redo/history round-trip",
          "[editor_overlay][mcp][g2a]") {
    runtime::EngineRuntime rt;
    runtime::RuntimeConfig cfg{};
    cfg.headless = true;
    cfg.enable_rhi = false;
    cfg.enable_scripts = false;
    cfg.enable_audio = false;
    REQUIRE(rt.initialize(cfg).has_value());

    auto call = [&](std::string_view tool, std::string_view args) {
        return rt.mcp_registry().invoke(tool, args);
    };

    const std::string prefab_json = R"({
        "kind":"prefab_asset","version":"2.0","guid":"pf_crate","name":"Crate",
        "nodes":[{"node_guid":"root","name":"CrateRoot","components_json":"{\"Transform\":{\"position\":[0,1,0],\"rotation_euler_deg\":[0,0,0],\"scale\":[1,1,1]},\"PointLight\":{\"color\":[1,1,1],\"intensity_lumens\":800,\"radius\":6}}"}]
    })";
    REQUIRE(call("prefab.register", prefab_json).has_value());

    const std::string inst1 = R"({
        "kind":"prefab_instance","version":"2.0","instance_guid":"ci_1","source_prefab_guid":"pf_crate","entity_id":"crate_1",
        "overrides":[{"target_node_path":"","property_path":"/Transform/position","op":"replace","value_json":"[2,1,0]"}]
    })";
    const std::string inst2 = R"({
        "kind":"prefab_instance","version":"2.0","instance_guid":"ci_2","source_prefab_guid":"pf_crate","entity_id":"crate_2",
        "overrides":[{"target_node_path":"","property_path":"/PointLight/intensity_lumens","op":"replace","value_json":"2500"}]
    })";
    REQUIRE(call("prefab.instantiate", inst1).has_value());
    REQUIRE(call("prefab.instantiate", inst2).has_value());

    // Source edit propagates to crate_1 (did not override intensity), keeps crate_2's override (2500).
    auto src_edit = call("prefab.source_edit",
                         R"({"prefab_guid":"pf_crate","node_guid":"root","property_path":"/PointLight/intensity_lumens","value_json":"1400"})");
    REQUIRE(src_edit.has_value());
    CHECK(rt.world().raw().lookup("crate_1").get<ecs::PointLight>().intensity_lumens == Catch::Approx(1400.0f));
    CHECK(rt.world().raw().lookup("crate_2").get<ecs::PointLight>().intensity_lumens == Catch::Approx(2500.0f));

    // Apply a schema-validated EditCommand via MCP, undo, redo, and round-trip history JSON.
    const std::string edit_cmd = R"({
        "schema_version":"1.0","label":"Raise crate_1","source":"ai_mcp","merge_key":"mcp:move:crate_1",
        "ops":[{"kind":"set_property","target_id":"crate_1","property_path":"/Transform/position/1","before_json":"1","after_json":"4.5"}]
    })";
    REQUIRE(call("edit.apply", edit_cmd).has_value());
    CHECK(rt.world().raw().lookup("crate_1").get<ecs::Transform>().position[1] == Catch::Approx(4.5f));

    auto hist = call("edit.history", "{}");
    REQUIRE(hist.has_value());
    CHECK(prefab::validate_edit_command_json(*hist).valid);

    REQUIRE(call("edit.undo", "{}").has_value());
    CHECK(rt.world().raw().lookup("crate_1").get<ecs::Transform>().position[1] == Catch::Approx(1.0f));

    REQUIRE(call("edit.redo", "{}").has_value());
    CHECK(rt.world().raw().lookup("crate_1").get<ecs::Transform>().position[1] == Catch::Approx(4.5f));

    rt.shutdown();
}

TEST_CASE("GizmoController: interactive 3D Translate & Bounds drag merges into 1 Undo step",
          "[editor_overlay][gizmo][g2a]") {
    ecs::World world;
    prefab::PrefabRegistry prefabs;
    prefab::CommandStack stack(64, 500);
    stack.set_executor(prefab::make_world_edit_executor(&world, &prefabs));

    flecs::entity box = world.raw().entity("target_box");
    box.set<ecs::Transform>({.position = {0.0f, 0.0f, 0.0f}, .scale = {1.0f, 1.0f, 1.0f}});
    box.set<ecs::Collider>({.shape = "box", .half_extents = {0.5f, 0.5f, 0.5f}});

    // Camera at (0, 0, 5) looking at origin (-Z) with standard perspective projection.
    GizmoCamera cam{};
    cam.width = 1280;
    cam.height = 720;
    cam.position = {0.0f, 0.0f, 5.0f};
    cam.view = glm::lookAt(cam.position, Vec3(0.0f, 0.0f, 0.0f), Vec3(0.0f, 1.0f, 0.0f));
    cam.proj = glm::perspective(glm::radians(60.0f), 1280.0f / 720.0f, 0.1f, 100.0f);
    cam.view_proj = cam.proj * cam.view;
    cam.valid = true;

    auto project = [&](const Vec3& pt) -> Vec2 {
        const Vec4 clip = cam.view_proj * Vec4(pt, 1.0f);
        const Vec3 ndc = Vec3(clip) / clip.w;
        return {(ndc.x * 0.5f + 0.5f) * 1280.0f, (0.5f - ndc.y * 0.5f) * 720.0f};
    };

    GizmoController gizmo;
    DebugLineBatcher batch;
    // Pick entity at screen center.
    CHECK(gizmo.pick_entity(world, cam, project(Vec3(0.0f, 0.0f, 0.0f))) == "target_box");

    // 1. Translate drag along +X axis across 5 frames -> collapses into 1 merged Undo step.
    gizmo.set_mode(GizmoMode::Translate);
    const Vec2 x_mid = project(Vec3(0.4f, 0.0f, 0.0f));
    auto r0 = gizmo.update_and_emit(world, "target_box", cam,
                                    {.mouse_pos = x_mid, .left_down = true, .left_pressed = true, .timestamp_ms = 1000u},
                                    batch, &stack);
    CHECK(r0.dragging);
    CHECK(r0.active_axis_label == "X");
    for (int f = 1; f <= 5; ++f) {
        const Vec2 mp = {x_mid.x + static_cast<f32>(f) * 18.0f, x_mid.y};
        auto rf = gizmo.update_and_emit(world, "target_box", cam,
                                        {.mouse_pos = mp, .left_down = true, .timestamp_ms = 1000u + static_cast<u64>(f) * 16u},
                                        batch, &stack);
        CHECK(rf.modified);
    }
    (void)gizmo.update_and_emit(world, "target_box", cam,
                                {.mouse_pos = {x_mid.x + 90.0f, x_mid.y}, .left_down = false, .left_released = true, .timestamp_ms = 1100u},
                                batch, &stack);
    CHECK(box.get<ecs::Transform>().position[0] > 0.3f);
    CHECK(stack.stats().undo_depth == 1u);
    CHECK(stack.stats().total_merged == 4u);

    // Undo restores exact origin.
    REQUIRE(stack.undo().has_value());
    CHECK(box.get<ecs::Transform>().position[0] == Catch::Approx(0.0f));

    // 2. Bounds drag on +X face handle -> resizes Collider.half_extents[0] and Undoes cleanly.
    gizmo.set_mode(GizmoMode::Bounds);
    const Vec2 face_px = project(Vec3(0.5f, 0.0f, 0.0f));
    auto b0 = gizmo.update_and_emit(world, "target_box", cam,
                                    {.mouse_pos = face_px, .left_down = true, .left_pressed = true, .timestamp_ms = 2000u},
                                    batch, &stack);
    CHECK(b0.dragging);
    CHECK(b0.active_axis_label == "+X");
    auto b1 = gizmo.update_and_emit(world, "target_box", cam,
                                    {.mouse_pos = {face_px.x + 60.0f, face_px.y}, .left_down = true, .timestamp_ms = 2016u},
                                    batch, &stack);
    CHECK(b1.modified);
    CHECK(box.get<ecs::Collider>().half_extents[0] > 0.65f);
    REQUIRE(stack.undo().has_value());
    CHECK(box.get<ecs::Collider>().half_extents[0] == Catch::Approx(0.5f));
}

// Hidden visual-evidence capture generator for Phase G2-a portfolio & owner archive.
// Invoke explicitly: yr_editor_overlay_tests.exe "[.g2a_capture]"
TEST_CASE("Phase G2-a: capture visual evidence PNGs into LOCALAPPDATA\\YunReal\\phase_g2_shots",
          "[.g2a_capture]") {
    const char* local_app = std::getenv("LOCALAPPDATA");
    REQUIRE(local_app != nullptr);
    const std::filesystem::path shot_dir =
        std::filesystem::path(local_app) / "YunReal" / "phase_g2_shots";
    std::filesystem::create_directories(shot_dir);

    const auto arena = find_repo_file("samples/03_vertical_slice/scenes/arena.yun.scene.json");
    REQUIRE_FALSE(arena.empty());

    runtime::EngineRuntime rt;
    runtime::RuntimeConfig cfg{};
    cfg.headless = true;
    cfg.enable_validation = true;
    cfg.width = 1280;
    cfg.height = 720;
    cfg.enable_scripts = false;
    REQUIRE(rt.initialize(cfg).has_value());
    REQUIRE(rt.load_scene_file(arena).has_value());

    // Register a nested sparse prefab + 2 instances so the outliner displays real sparse overrides.
    prefab::PrefabAsset beacon_bulb{};
    beacon_bulb.guid = prefab::make_prefab_guid("g2a/beacon_bulb");
    beacon_bulb.name = "BeaconBulb";
    beacon_bulb.nodes.push_back({
        .node_guid = "bulb",
        .name = "BulbLight",
        .components_json = R"({"Transform":{"position":[0,1.4,0],"scale":[0.25,0.25,0.25]},"MeshRenderer":{"mesh":"procedural://sphere"},"PointLight":{"color":[0.3,0.85,1.0],"intensity_lumens":2400.0,"radius":5.0}})",
    });
    prefab::PrefabAsset beacon_post{};
    beacon_post.guid = prefab::make_prefab_guid("g2a/beacon_post");
    beacon_post.name = "BeaconPost";
    beacon_post.nodes.push_back({
        .node_guid = "base",
        .name = "PostBase",
        .components_json = R"({"Transform":{"position":[0,0.6,0],"scale":[0.5,1.2,0.5]},"MeshRenderer":{"mesh":"procedural://cube"},"RigidBody":{"motion_type":"static"},"Collider":{"shape":"box","half_extents":[0.25,0.6,0.25]}})",
    });
    beacon_post.nodes.push_back({
        .node_guid = "top",
        .name = "TopBulb",
        .parent_node_guid = "base",
        .nested_prefab_guid = beacon_bulb.guid,
        .components_json = R"({"Transform":{"position":[0,0.8,0]}})",
    });
    REQUIRE(rt.prefab_registry().register_prefab(beacon_bulb).has_value());
    REQUIRE(rt.prefab_registry().register_prefab(beacon_post).has_value());

    prefab::PrefabInstanceDesc b1{};
    b1.instance_guid = "inst_beacon_left";
    b1.source_prefab_guid = beacon_post.guid;
    b1.entity_id = "beacon_left";
    b1.overrides = {
        {.target_node_path = "", .property_path = "/Transform/position", .op = "replace", .value_json = "[-3.2,0.6,1.5]"},
        {.target_node_path = "top", .property_path = "/PointLight/color", .op = "replace", .value_json = "[1.0,0.45,0.2]"},
    };
    prefab::PrefabInstanceDesc b2{};
    b2.instance_guid = "inst_beacon_right";
    b2.source_prefab_guid = beacon_post.guid;
    b2.entity_id = "beacon_right";
    b2.overrides = {
        {.target_node_path = "", .property_path = "/Transform/position", .op = "replace", .value_json = "[3.2,0.6,1.5]"},
    };
    REQUIRE(rt.prefab_registry().instantiate_into_world(b1, rt.world()).has_value());
    REQUIRE(rt.prefab_registry().instantiate_into_world(b2, rt.world()).has_value());

    // Build an AiNavigation entity so Recast NavMesh generates real walkable polygons for debug capture!
    flecs::entity nav_ent = rt.world().raw().entity("g2a_nav_mesh");
    nav_ent.set<ecs::AiNavigation>({.cell_size_m = 0.25f, .tile_size_m = 6.0f});

    REQUIRE(rt.step_simulation(3u, cfg.fixed_dt, cfg.seed).has_value());

    // Record 2 Undo/Redo history entries (one merged gizmo drag, one AI MCP override) for the History panel.
    for (int i = 0; i < 4; ++i) {
        prefab::EditCommand c{};
        c.label = "Move beacon_left";
        c.source = "gizmo";
        c.timestamp_ms = 1000u + static_cast<u64>(i) * 32u;
        c.merge_key = "gizmo:translate:beacon_left:1";
        c.ops.push_back({.kind = "set_property", .target_id = "beacon_left",
                         .property_path = "/Transform/position",
                         .before_json = "[-3.2,0.6,1.5]", .after_json = "[-3.0,0.6,1.5]"});
        REQUIRE(rt.edit_commands().record_applied(std::move(c), true).has_value());
    }
    {
        prefab::EditCommand c{};
        c.label = "MCP Tune beacon_left color";
        c.source = "ai_mcp";
        c.timestamp_ms = 2000u;
        c.ops.push_back({.kind = "set_prefab_override", .target_id = "inst_beacon_left",
                         .node_path = "top", .property_path = "/PointLight/color",
                         .before_json = "[0.3,0.85,1.0]", .after_json = "[1.0,0.45,0.2]"});
        REQUIRE(rt.edit_commands().record_applied(std::move(c), false).has_value());
    }

    auto* dev = rt.rhi_device();
    REQUIRE(dev != nullptr);

    auto save_lit = [&](const char* filename) {
        auto rgba = dev->readback_texture(rt.last_lit_texture());
        REQUIRE(rgba.has_value());
        asset::ImageRgba8 img{.width = cfg.width, .height = cfg.height, .pixels = std::move(*rgba)};
        REQUIRE(asset::write_png_rgba8((shot_dir / filename).string(), img).has_value());
    };

    for (int i = 0; i < 8; ++i) REQUIRE(rt.render_frame().has_value());

    // Shot 1: Overlay OFF baseline.
    save_lit("g2a_01_overlay_off_baseline.png");

    EditorOverlay overlay;
    overlay.set_enabled(true);
    overlay.select_entity("hero_drone");
    auto make_params = [&]() {
        OverlayRenderParams op{};
        op.world = &rt.world();
        op.prefabs = &rt.prefab_registry();
        op.commands = &rt.edit_commands();
        op.physics_world = rt.physics_world();
        op.navmesh = rt.navmesh();
        op.ensure_subsystem_inspector = [&rt]() { return rt.ensure_subsystem_inspector(); };
        op.camera = camera_from_runtime(rt, cfg.width, cfg.height);
        op.color_target = rt.last_lit_texture();
        op.depth_target = rt.aov_texture("depth");
        op.width = cfg.width;
        op.height = cfg.height;
        op.timestamp_ms = 3000u;
        return op;
    };

    // Shot 2: Overlay ON with Transform Gizmo + Dear ImGui 1.93.1 + imGuIZMO.quat v4.0 + Sparse Prefabs + History.
    overlay.gizmo().set_mode(GizmoMode::Translate);
    overlay.debug_flags().physics = false;
    overlay.debug_flags().navmesh = false;
    overlay.debug_flags().lights = true;
    overlay.debug_flags().bounds = true;
    overlay.debug_flags().depth_test = true;
    // Warm up 2 frames so ImGui layouts settle cleanly.
    for (int i = 0; i < 2; ++i) {
        REQUIRE(rt.render_frame().has_value());
        REQUIRE(overlay.render(*dev, make_params()).has_value());
    }
    save_lit("g2a_02_gizmo_quat_prefab.png");

    // Shot 3: Debug lines (Jolt Physics + Recast NavMesh + Lights + Bounds) with Hardware Depth Test ON.
    overlay.debug_flags().physics = true;
    overlay.debug_flags().navmesh = true;
    overlay.debug_flags().lights = true;
    overlay.debug_flags().bounds = true;
    overlay.debug_flags().depth_test = true;
    overlay.debug_flags().line_width_px = 2.0f;
    REQUIRE(rt.render_frame().has_value());
    REQUIRE(overlay.render(*dev, make_params()).has_value());
    save_lit("g2a_03_debug_lines_depth_on.png");

    // Shot 4: Same debug lines with Hardware Depth Test OFF (X-Ray mode).
    overlay.debug_flags().depth_test = false;
    REQUIRE(rt.render_frame().has_value());
    REQUIRE(overlay.render(*dev, make_params()).has_value());
    save_lit("g2a_04_debug_lines_xray_off.png");

    // Shot 5: Bounds Gizmo (6 face handles) + F3-A Subsystem Inspector plug-in panel open.
    overlay.gizmo().set_mode(GizmoMode::Bounds);
    overlay.debug_flags().depth_test = true;
    overlay.debug_flags().navmesh = true;
    overlay.debug_flags().physics = false;
    overlay.debug_flags().lights = false;
    if (auto* outliner = overlay.find_panel("prefab_outliner")) {
        outliner->set_visible(false);
    }
    if (auto* f3a = overlay.find_panel("f3a_subsystem_inspector")) {
        f3a->set_visible(true);
    }
    for (int i = 0; i < 2; ++i) {
        REQUIRE(rt.render_frame().has_value());
        REQUIRE(overlay.render(*dev, make_params()).has_value());
    }
    save_lit("g2a_05_f3a_inspector_bounds_gizmo.png");

    CHECK(dev->validation_error_count() == 0u);
    overlay.shutdown(dev);
    rt.shutdown();
}

TEST_CASE("EditorOverlay: Biome Grass and Lens Droplets panels", "[editor_overlay][gpu][h_b]") {
    const auto arena = find_repo_file("samples/03_vertical_slice/scenes/arena.yun.scene.json");
    REQUIRE_FALSE(arena.empty());
    runtime::EngineRuntime rt;
    runtime::RuntimeConfig cfg{};
    cfg.headless = true;
    cfg.enable_validation = true;
    cfg.width = 1280;
    cfg.height = 720;
    cfg.enable_scripts = false;
    if (auto init = rt.initialize(cfg); !init) SKIP("Headless Vulkan unavailable: " << init.error().message);
    REQUIRE(rt.load_scene_file(arena).has_value());
    auto* dev = rt.rhi_device();

    EditorOverlay overlay;
    overlay.set_enabled(true);
    std::string kind;
    const auto draw = [&](u32 w, u32 h) {
        REQUIRE(rt.render_frame().has_value());
        OverlayRenderParams p{};
        p.world = &rt.world();
        p.commands = &rt.edit_commands();
        p.color_target = rt.last_lit_texture();
        p.depth_target = rt.aov_texture("depth");
        p.width = w;
        p.height = h;
        p.camera_splash = [&](std::string_view k, f32) { kind = std::string(k); };
        auto st = overlay.render(*dev, p);
        REQUIRE(st.has_value());
        return *st;
    };
    for (const char* id : {"grass_biome", "lens_droplets"}) {
        auto* panel = overlay.find_panel(id);
        REQUIRE(panel != nullptr);
        CHECK_FALSE(panel->visible()); // closed until asked for
    }
    for (const auto& p : overlay.panels()) p->set_visible(false);
    const u32 closed = draw(1280, 720).imgui_vertices;
    overlay.find_panel("grass_biome")->set_visible(true);
    CHECK(draw(1280, 720).imgui_vertices > closed); // no terrain: the hint
    // With terrain and grass the sliders show; a preset-sized edit undoes as one step.
    auto ground = rt.world().raw().entity("hb_ground");
    ground.set<ecs::Terrain>({});
    ground.set<ecs::GrassField>({});
    overlay.find_panel("lens_droplets")->set_visible(true);
    CHECK(draw(1280, 720).imgui_vertices > closed + 1000u);
    CHECK(kind.empty());

    ecs::GrassField next = ground.get<ecs::GrassField>();
    std::string before;
    std::string after;
    REQUIRE_FALSE(glz::write_json(next, before));
    next.width_m = 0.03f;
    next.tip_color = {0.6f, 0.3f, 0.1f};
    REQUIRE_FALSE(glz::write_json(next, after));
    ground.set<ecs::GrassField>(next);
    prefab::EditCommand cmd{};
    cmd.label = "Biome";
    cmd.source = "human";
    cmd.ops.push_back({.kind = "set_property", .target_id = "hb_ground", .property_path = "/GrassField",
                       .before_json = before, .after_json = after});
    REQUIRE(rt.edit_commands().record_applied(std::move(cmd), true).has_value());
    REQUIRE(rt.edit_commands().undo().has_value());
    CHECK(ground.get<ecs::GrassField>().width_m == ecs::GrassField{}.width_m);
    REQUIRE(rt.edit_commands().redo().has_value());
    CHECK(ground.get<ecs::GrassField>().tip_color[0] == 0.6f);
    CHECK(dev->validation_error_count() == 0u);
    overlay.shutdown(dev);
    rt.shutdown();
}

TEST_CASE("Phase H-b: capture the look panels into LOCALAPPDATA\\YunReal\\phase_h_shots", "[.hb_capture]") {
    const char* local_app = std::getenv("LOCALAPPDATA");
    REQUIRE(local_app != nullptr);
    const auto shot_dir = std::filesystem::path(local_app) / "YunReal" / "phase_h_shots";
    std::filesystem::create_directories(shot_dir);
    const auto demo = find_repo_file("samples/grass/biome_demo.yun.scene.json");
    REQUIRE_FALSE(demo.empty());
    for (const auto [w, h] : {std::array<u32, 2>{1280u, 720u}, std::array<u32, 2>{1920u, 1080u}}) {
        runtime::EngineRuntime rt;
        runtime::RuntimeConfig cfg{};
        cfg.headless = true;
        cfg.enable_validation = true;
        cfg.width = w;
        cfg.height = h;
        cfg.enable_scripts = false;
        REQUIRE(rt.initialize(cfg).has_value());
        REQUIRE(rt.load_scene_file(demo).has_value());
        REQUIRE(rt.mcp_registry().invoke("grass.set", R"({"preset":"autumn_gold"})").has_value());
        REQUIRE(rt.mcp_registry().invoke("camera.lens", R"({"enabled":true})").has_value());
        EditorOverlay overlay;
        overlay.set_enabled(true);
        auto* dev = rt.rhi_device();
        // Over the default panels (nothing may overlap), then both together.
        for (const char* id : {"grass_biome", "lens_droplets"}) {
            overlay.find_panel(id)->set_visible(true);
            for (int i = 0; i < 16; ++i) {
                REQUIRE(rt.render_frame().has_value());
                OverlayRenderParams op{};
                op.world = &rt.world();
                op.commands = &rt.edit_commands();
                op.color_target = rt.last_lit_texture();
                op.depth_target = rt.aov_texture("depth");
                op.width = w;
                op.height = h;
                op.camera_splash = [&](std::string_view k, f32 v) { (void)rt.splash_camera(k, v); };
                REQUIRE(overlay.render(*dev, op).has_value());
            }
            auto px = dev->readback_texture(rt.last_lit_texture());
            REQUIRE(px.has_value());
            const auto path = shot_dir / ("hb_overlay_" + std::string(id) + "_" + std::to_string(h) + "p.png");
            REQUIRE(asset::write_png_rgba8(path.string(), {.width = w, .height = h, .pixels = std::move(*px)}).has_value());
        }
        CHECK(dev->validation_error_count() == 0u);
        overlay.shutdown(dev);
        rt.shutdown();
    }
}

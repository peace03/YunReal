// Item 229 (Phase F3-A): runtime MCP tool `level.generate_modular` connecting yr_level_gen to the
// live ECS world, Recast/Detour NavMesh (AiWorld), and Jolt PhysicsWorld. Zero cost until invoked.

#include "runtime_internal.hpp"

#include "yunreal/level_gen/dungeon_generator.hpp"
#include "yunreal/level_gen/trim_level.hpp"

#include <glaze/glaze.hpp>

#include <chrono>
#include <cmath>
#include <format>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace yr::runtime {

namespace level_gen_json {

constexpr glz::opts kLenient{.error_on_unknown_keys = false};

struct GenerateParams {
    u64 seed = 42;
    u32 room_count = 10;
    f32 unit_size_m = 4.0f;
    f32 room_height_m = 3.5f;
    f32 wall_thickness_m = 0.24f;
    f32 door_width_m = 1.8f;
    f32 door_height_m = 2.4f;
    std::string ceiling_mode = "solid"; ///< solid | open
    std::string door_policy = "typed";  ///< typed | any
    f32 loop_probability = 0.25f;
    u32 min_goal_depth = 3;
    bool forbid_same_template_adjacent = false;
    bool prefer_corridor_between_chambers = true;
    bool add_props = true;
    bool enable_navmesh = true;
    bool apply_to_scene = true;
    bool verify_navmesh = true;
    std::string floor_material;
    std::string wall_material;
    std::string ceiling_material;
    std::string trim_material;
    std::string prop_material;
    std::string beacon_material;
    std::string save_path;
    std::string trim_sheet;      ///< Phase H-d trim_sheet.json; empty = per-role materials (unchanged)
    std::string trim_mesh_path;  ///< .glb to write; empty = next to save_path, else <scene dir>/generated/
    f32 trim_decals = 0.0f;
    f32 surface_detail = 0.0f;
    std::vector<level_gen::RoomTemplate> templates;
};

/// Phase H-d (only with trim_sheet).
struct TrimSummary {
    std::string mesh_path;
    std::string material;
    std::string sheet;
    std::string sheet_license;
    u64 triangles = 0;
    f32 texels_per_meter = 0.0f;
    f32 density_min = 0.0f; ///< measured on the built mesh (texels per meter)
    f32 density_max = 0.0f;
    u64 triangles_outside_strip = 0;
    std::vector<std::pair<std::string, f32>> strip_area_m2;
    u32 replaced_mesh_entities = 0;
    u32 decals = 0;
    f64 build_ms = 0.0; ///< mesh, .glb write and scene edit
};

struct RoomSummary {
    u32 id = 0;
    std::string template_id;
    std::string role;
    std::array<i32, 3> grid_origin{0, 0, 0};
    std::array<i32, 3> world_size{1, 1, 1};
    u32 rotation_deg = 0;
    u32 depth = 0;
    std::array<f32, 3> world_center{0.0f, 0.0f, 0.0f};
    bool nav_reachable = false;
    f32 nav_path_m = 0.0f;
};

struct DoorSummary {
    u32 id = 0;
    u32 room_a = 0;
    u32 room_b = 0;
    std::string door_type;
    std::array<f32, 3> world_position{0.0f, 0.0f, 0.0f};
    bool along_x = false;
    bool is_loop = false;
    bool doorway_clear = false;
};

struct GenerateResponse {
    bool ok = true;
    u64 seed = 0;
    u64 layout_hash = 0;
    f64 generation_ms = 0.0;
    f64 scene_build_ms = 0.0;
    u32 room_count = 0;
    u32 door_count = 0;
    u32 loop_count = 0;
    u32 entity_count = 0;
    u32 start_room_id = 0;
    u32 goal_room_id = 0;
    u32 goal_depth = 0;
    u32 overlap_count = 0;
    u32 aabb_overlap_count = 0;
    u32 graph_reachable_rooms = 0;
    bool all_graph_reachable = false;
    bool applied_to_scene = false;
    bool nav_verified = false;
    u32 nav_tiles = 0;
    u32 nav_polys = 0;
    f64 nav_build_ms = 0.0;
    u32 nav_reachable_rooms = 0;
    bool all_nav_reachable = false;
    f32 start_to_goal_path_m = 0.0f;
    bool physics_verified = false;
    u32 physics_bodies = 0;
    u32 floor_hits = 0;
    u32 doorway_clear_count = 0;
    u32 doorway_total = 0;
    std::string saved_path;
    std::vector<RoomSummary> rooms;
    std::vector<DoorSummary> doors;
    std::optional<TrimSummary> trim;
};

/// `target` as a key the scene can store: relative to its folder when both share a drive.
[[nodiscard]] std::string scene_key(const std::filesystem::path& target, const std::filesystem::path& scene_dir) {
    std::error_code ec;
    const auto base = std::filesystem::absolute(scene_dir, ec).lexically_normal();
    const auto rel = target.lexically_relative(base);
    const std::u8string key = (rel.empty() ? target : rel).generic_u8string(); // '/' in scene files
    return {reinterpret_cast<const char*>(key.data()), key.size()};
}

using ToolPathFn = std::function<Result<std::filesystem::path>(const std::string&)>;

/// Phase H-d: builds the merged trim mesh, writes it and swaps the document's visuals.
[[nodiscard]] Result<TrimSummary> apply_level_trim(ecs::SceneDocument& doc, const level_gen::LevelLayout& layout,
                                                   const level_gen::GeneratorConfig& cfg, const GenerateParams& p,
                                                   const std::filesystem::path& active_scene_dir,
                                                   const std::filesystem::path& save_target,
                                                   const ToolPathFn& f2a_tool_path) {
    namespace fs = std::filesystem;
    const auto t0 = std::chrono::steady_clock::now();
    auto sheet_path = f2a_tool_path(p.trim_sheet);
    if (!sheet_path) return std::unexpected(sheet_path.error());
    std::error_code ec;
    if (!fs::is_regular_file(*sheet_path, ec)) { // repo-relative, like material paths
        const fs::path repo = detail::resolve_scene_asset_path(active_scene_dir, p.trim_sheet);
        if (repo.empty()) return make_error(ErrorCode::NotFound, "level.generate_modular: trim_sheet not found", p.trim_sheet);
        sheet_path = fs::absolute(repo, ec).lexically_normal();
    }
    auto sheet = asset::load_trim_sheet(*sheet_path);
    if (!sheet) return std::unexpected(sheet.error());
    auto mesh = level_gen::build_trim_mesh(layout, cfg, *sheet);
    if (!mesh) return std::unexpected(mesh.error());

    const fs::path scene_dir = save_target.empty() ? active_scene_dir : save_target.parent_path();
    fs::path mesh_path;
    if (!p.trim_mesh_path.empty()) {
        auto resolved = f2a_tool_path(p.trim_mesh_path);
        if (!resolved) return std::unexpected(resolved.error());
        if (resolved->extension() != ".glb") {
            return make_error(ErrorCode::InvalidArgument, "level.generate_modular: trim_mesh_path must end in .glb");
        }
        mesh_path = *resolved;
    } else {
        const std::string name = std::format("level_trim_{:016x}.glb", layout.layout_hash);
        auto resolved = f2a_tool_path(detail::path_to_utf8(fs::absolute(scene_dir, ec) / "generated" / name));
        if (!resolved) return std::unexpected(resolved.error());
        mesh_path = *resolved;
    }
    if (auto r = asset::write_trim_glb(*mesh, mesh_path); !r) return std::unexpected(r.error());

    const auto key = [&](const std::string& file) {
        return scene_key(sheet_path->parent_path() / detail::path_from_utf8(file), scene_dir);
    };
    const level_gen::TrimSceneOptions options{.mesh = scene_key(mesh_path, scene_dir),
                                              .material = key(sheet->material),
                                              .albedo = key(sheet->maps.albedo.path),
                                              .normal = key(sheet->maps.normal.path),
                                              .decal_density = p.trim_decals,
                                              .surface_detail = p.surface_detail};
    auto applied = level_gen::apply_trim_visuals(doc, layout, *sheet, options);
    if (!applied) return std::unexpected(applied.error());
    auto stats = asset::measure_trim_mesh(*mesh, *sheet);
    return TrimSummary{
        .mesh_path = options.mesh,
        .material = options.material,
        .sheet = sheet->name,
        .sheet_license = sheet->license.spdx,
        .triangles = stats.triangles,
        .texels_per_meter = sheet->texels_per_meter,
        .density_min = stats.density_min,
        .density_max = stats.density_max,
        .triangles_outside_strip = stats.outside_strip,
        .strip_area_m2 = std::move(stats.area_m2),
        .replaced_mesh_entities = applied->removed_mesh_entities,
        .decals = applied->decals,
        .build_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count(),
    };
}

} // namespace level_gen_json

void EngineRuntime::Impl::register_level_gen_tools(ai_bridge::IMcpToolRegistry& registry,
                                                   EngineRuntime& runtime) {
    registry.register_tool(
        {.name = "level.generate_modular",
         .description =
             "Item 229 (Phase F3-A) deterministic modular room-door indoor level generator (ProceduralDungeon MIT "
             "pattern). Assembles non-overlapping rooms connected via typed door sockets, builds a canonical "
             ".yun.scene.json with deduplicated walls/doorframes/colliders/lighting/AiNavigation, optionally applies "
             "it to the live runtime, and verifies graph reachability, Recast NavMesh paths to every room, and Jolt "
             "floor/doorway collisions. trim_sheet (Phase H-d, a trim_sheet.json) replaces the per-box materials with "
             "one merged mesh whose walls, floors, columns, door frames, baseboards, ceiling trim, pipes and vents use "
             "the strips of that single sheet at constant texel density; trim_decals (0-1) and surface_detail (0-1) "
             "break up repetition with deferred decals and the procedural macro / imperfection finish.",
         .input_schema_json =
             R"({"type":"object","properties":{"seed":{"type":"integer","default":42},"room_count":{"type":"integer","minimum":2,"maximum":64,"default":10},"unit_size_m":{"type":"number","minimum":2.2,"maximum":16,"default":4.0},"room_height_m":{"type":"number","minimum":2.4,"maximum":10,"default":3.5},"wall_thickness_m":{"type":"number","default":0.24},"door_width_m":{"type":"number","default":1.8},"door_height_m":{"type":"number","default":2.4},"ceiling_mode":{"type":"string","enum":["solid","open"],"default":"solid"},"door_policy":{"type":"string","enum":["typed","any"],"default":"typed"},"loop_probability":{"type":"number","minimum":0,"maximum":1,"default":0.25},"min_goal_depth":{"type":"integer","minimum":1,"default":3},"forbid_same_template_adjacent":{"type":"boolean","default":false},"prefer_corridor_between_chambers":{"type":"boolean","default":true},"add_props":{"type":"boolean","default":true},"enable_navmesh":{"type":"boolean","default":true},"apply_to_scene":{"type":"boolean","default":true},"verify_navmesh":{"type":"boolean","default":true},"floor_material":{"type":"string"},"wall_material":{"type":"string"},"ceiling_material":{"type":"string"},"trim_material":{"type":"string"},"prop_material":{"type":"string"},"beacon_material":{"type":"string"},"save_path":{"type":"string"},"trim_sheet":{"type":"string"},"trim_mesh_path":{"type":"string"},"trim_decals":{"type":"number","minimum":0,"maximum":1,"default":0},"surface_detail":{"type":"number","minimum":0,"maximum":1,"default":0}}})"},
        [this, &runtime](std::string_view params) -> Result<std::string> {
            level_gen_json::GenerateParams p{};
            if (!params.empty() && glz::read<level_gen_json::kLenient>(p, params)) {
                return make_error(ErrorCode::ParseError, "Failed to parse level.generate_modular parameters.");
            }

            level_gen::GeneratorConfig cfg{};
            cfg.seed = p.seed;
            cfg.room_count = p.room_count;
            cfg.unit_size_m = p.unit_size_m;
            cfg.room_height_m = p.room_height_m;
            cfg.wall_thickness_m = p.wall_thickness_m;
            cfg.door_width_m = p.door_width_m;
            cfg.door_height_m = p.door_height_m;
            cfg.ceiling_mode = p.ceiling_mode;
            cfg.add_props = p.add_props;
            cfg.enable_navmesh = p.enable_navmesh;
            cfg.door_policy.mode = p.door_policy;
            cfg.door_policy.loop_probability = p.loop_probability;
            cfg.door_policy.min_goal_depth = p.min_goal_depth;
            cfg.door_policy.forbid_same_template_adjacent = p.forbid_same_template_adjacent;
            cfg.door_policy.prefer_corridor_between_chambers = p.prefer_corridor_between_chambers;
            cfg.floor_material = p.floor_material;
            cfg.wall_material = p.wall_material;
            cfg.ceiling_material = p.ceiling_material;
            cfg.trim_material = p.trim_material;
            cfg.prop_material = p.prop_material;
            cfg.beacon_material = p.beacon_material;
            cfg.templates = std::move(p.templates);
            if (p.trim_sheet.empty() && (!p.trim_mesh_path.empty() || p.trim_decals != 0.0f || p.surface_detail != 0.0f)) {
                return make_error(ErrorCode::InvalidArgument,
                                  "level.generate_modular: trim_mesh_path, trim_decals and surface_detail need trim_sheet.");
            }

            auto layout = level_gen::generate_modular_level(cfg);
            if (!layout) return std::unexpected(layout.error());

            const auto tb0 = std::chrono::steady_clock::now();
            auto doc = level_gen::build_scene_document(*layout, cfg);
            if (!doc) return std::unexpected(doc.error());

            std::filesystem::path save_target;
            if (!p.save_path.empty()) {
                auto resolved = f2a_tool_path(p.save_path);
                if (!resolved) return std::unexpected(resolved.error());
                save_target = *resolved;
            }
            std::optional<level_gen_json::TrimSummary> trim;
            if (!p.trim_sheet.empty()) {
                auto applied = level_gen_json::apply_level_trim(
                    *doc, *layout, cfg, p, active_scene_dir, save_target,
                    [this](const std::string& path) { return f2a_tool_path(path); });
                if (!applied) return std::unexpected(applied.error());
                trim = std::move(*applied);
            }

            std::string scene_json;
            if (glz::write_json(*doc, scene_json)) {
                return make_error(ErrorCode::ParseError, "level.generate_modular: failed to serialize scene.");
            }
            const f64 scene_build_ms =
                std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - tb0).count();

            level_gen_json::GenerateResponse resp{};
            resp.ok = layout->verification.valid;
            resp.trim = std::move(trim);
            resp.seed = layout->seed;
            resp.layout_hash = layout->layout_hash;
            resp.generation_ms = layout->generation_ms;
            resp.scene_build_ms = scene_build_ms;
            resp.room_count = static_cast<u32>(layout->rooms.size());
            resp.door_count = static_cast<u32>(layout->doors.size());
            resp.loop_count = layout->loop_count;
            resp.entity_count = static_cast<u32>(doc->entities.size());
            resp.start_room_id = layout->start_room_id;
            resp.goal_room_id = layout->goal_room_id;
            resp.goal_depth = layout->verification.goal_depth;
            resp.overlap_count = layout->verification.overlap_count;
            resp.aabb_overlap_count = layout->verification.aabb_overlap_count;
            resp.graph_reachable_rooms = layout->verification.reachable_rooms;
            resp.all_graph_reachable = layout->verification.all_reachable;
            resp.doorway_total = static_cast<u32>(layout->doors.size());

            resp.rooms.reserve(layout->rooms.size());
            for (const auto& r : layout->rooms) {
                resp.rooms.push_back(level_gen_json::RoomSummary{
                    .id = r.id,
                    .template_id = r.template_id,
                    .role = r.role,
                    .grid_origin = r.grid_origin,
                    .world_size = r.world_size,
                    .rotation_deg = r.rotation_steps * 90u,
                    .depth = r.depth,
                    .world_center = r.world_center,
                });
            }
            resp.doors.reserve(layout->doors.size());
            for (const auto& d : layout->doors) {
                resp.doors.push_back(level_gen_json::DoorSummary{
                    .id = d.id,
                    .room_a = d.room_a,
                    .room_b = d.room_b,
                    .door_type = d.door_type,
                    .world_position = d.world_position,
                    .along_x = d.along_x,
                    .is_loop = d.is_loop,
                });
            }

            if (p.apply_to_scene) {
                if (!initialized) {
                    return make_error(ErrorCode::InvalidArgument, "EngineRuntime is not initialized.");
                }
                const std::filesystem::path base_path =
                    save_target.empty() ? active_scene_path : save_target;
                auto activated = activate_scene(base_path, [&](ecs::World& w) {
                    return ecs::load_scene_json(w, scene_json);
                });
                if (!activated) return std::unexpected(activated.error());
                resp.applied_to_scene = true;

#ifdef YR_RUNTIME_HAS_PHASE3
                // Step 1 fixed tick so physics & AiWorld NavMesh synchronize from the new ECS world.
                if (p.verify_navmesh || physics_initialized) {
                    if (auto sr = runtime.step_simulation(1, 1.0f / 60.0f, layout->seed); !sr) {
                        return std::unexpected(sr.error());
                    }
                }
                if (p.verify_navmesh && ai_in_scene && ai.navmesh().valid()) {
                    resp.nav_verified = true;
                    resp.nav_tiles = ai.stats().nav_tiles;
                    resp.nav_polys = ai.stats().nav_polys;
                    resp.nav_build_ms = ai.stats().nav_build_ms;
                    const auto& sr = layout->rooms[layout->start_room_id];
                    const Vec3 start_p(sr.world_center[0], sr.world_min[1], sr.world_center[2]);
                    for (usize i = 0; i < layout->rooms.size(); ++i) {
                        const auto& rm = layout->rooms[i];
                        const Vec3 dst(rm.world_center[0], rm.world_min[1], rm.world_center[2]);
                        const nav::NavPath np = ai.path(start_p, dst);
                        const bool reached = np.found && np.complete;
                        resp.rooms[i].nav_reachable = reached;
                        resp.rooms[i].nav_path_m = np.length_m;
                        if (reached) ++resp.nav_reachable_rooms;
                        if (rm.id == layout->goal_room_id && reached) {
                            resp.start_to_goal_path_m = np.length_m;
                        }
                    }
                    resp.all_nav_reachable = (resp.nav_reachable_rooms == resp.room_count);
                }
                if (physics_initialized) {
                    resp.physics_verified = true;
                    resp.physics_bodies = physics_world.stats().bodies;
                    for (const auto& rm : layout->rooms) {
                        const Vec3 origin(rm.world_center[0], rm.world_min[1] + 2.0f, rm.world_center[2]);
                        const auto hit = physics_world.raycast(origin, Vec3(0.0f, -1.0f, 0.0f), 3.0f);
                        if (hit && hit->point.y >= rm.world_min[1] - 0.05f &&
                            hit->point.y <= rm.world_min[1] + 0.12f) {
                            ++resp.floor_hits;
                        }
                    }
                    for (usize i = 0; i < layout->doors.size(); ++i) {
                        const auto& d = layout->doors[i];
                        const f32 y = d.world_position[1] + 1.0f;
                        const Vec3 pa((static_cast<f32>(d.cell_a[0]) + 0.5f) * cfg.unit_size_m, y,
                                      (static_cast<f32>(d.cell_a[2]) + 0.5f) * cfg.unit_size_m);
                        const Vec3 pb((static_cast<f32>(d.cell_b[0]) + 0.5f) * cfg.unit_size_m, y,
                                      (static_cast<f32>(d.cell_b[2]) + 0.5f) * cfg.unit_size_m);
                        const Vec3 delta = pb - pa;
                        const f32 dist = glm::length(delta);
                        const bool clear = (dist > 1e-3f) && !physics_world.raycast(pa, delta / dist, dist).has_value();
                        resp.doors[i].doorway_clear = clear;
                        if (clear) ++resp.doorway_clear_count;
                    }
                }
#else
                (void)runtime;
#endif
            }

            if (!save_target.empty()) {
                ecs::World temp_world;
                if (auto r = ecs::instantiate_scene_document(temp_world, *doc); !r) {
                    return std::unexpected(r.error());
                }
                if (auto r = ecs::save_scene_file(temp_world, save_target, *doc->settings); !r) {
                    return std::unexpected(r.error());
                }
                resp.saved_path = detail::path_to_utf8(save_target);
            }

            std::string out;
            if (glz::write_json(resp, out)) {
                return make_error(ErrorCode::ParseError, "Failed to serialize level.generate_modular response.");
            }
            return out;
        });
}

} // namespace yr::runtime

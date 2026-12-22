// Item 229 (Phase F3-A): converts a verified LevelLayout into a canonical `.yun.scene.json`
// SceneDocument with deduplicated walls, walkable door apertures, aligned Jolt/Recast box colliders,
// per-room lighting, architectural props, AiNavigation, and interior/overview cameras.

#include "yunreal/level_gen/dungeon_generator.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <unordered_map>

namespace yr::level_gen {

namespace {

constexpr f32 kSlabThickness = 0.20f;
constexpr f32 kRadToDeg = 57.29577951308232f;

struct EdgeKey {
    i32 x = 0;
    i32 y = 0;
    i32 z = 0;
    bool along_x = false; // false = Z-normal wall on north face of (x,y,z); true = X-normal wall on west face of (x,y,z)

    auto operator<=>(const EdgeKey&) const noexcept = default;
};

struct EdgeInfo {
    bool has_door = false;
    std::string door_type;
    std::string wall_material;
    std::string trim_material;
};

[[nodiscard]] EdgeKey canonical_edge(const std::array<i32, 3>& cell, Direction dir) noexcept {
    switch (dir) {
    case Direction::North: return EdgeKey{cell[0], cell[1], cell[2], false};
    case Direction::South: return EdgeKey{cell[0], cell[1], cell[2] + 1, false};
    case Direction::West: return EdgeKey{cell[0], cell[1], cell[2], true};
    case Direction::East: return EdgeKey{cell[0] + 1, cell[1], cell[2], true};
    }
    return EdgeKey{cell[0], cell[1], cell[2], false};
}

[[nodiscard]] const std::string& pick_mat(const std::string& room_mat, const std::string& global_mat) noexcept {
    return room_mat.empty() ? global_mat : room_mat;
}

// Emits a static box collider parent (scale 1,1,1 so PhysicsWorld and AiWorld agree 1:1) and a
// visual procedural://cube child scaled to 2 * half_extents.
void add_static_box(ecs::SceneDocument& doc,
                    std::string id,
                    const std::array<f32, 3>& center,
                    const std::array<f32, 3>& half_extents,
                    const std::string& material,
                    bool cast_shadows = true,
                    const std::string& mesh = "procedural://cube") {
    ecs::SceneComponents parent_c{};
    parent_c.transform = ecs::Transform{.position = center};
    parent_c.rigid_body = ecs::RigidBody{.motion_type = "static"};
    parent_c.collider = ecs::Collider{.shape = "box", .half_extents = half_extents};
    doc.entities.push_back(ecs::SceneEntityDesc{
        .id = id,
        .name = id,
        .components = parent_c,
    });

    ecs::SceneComponents mesh_c{};
    mesh_c.transform = ecs::Transform{
        .position = {0.0f, 0.0f, 0.0f},
        .scale = {half_extents[0] * 2.0f, half_extents[1] * 2.0f, half_extents[2] * 2.0f},
    };
    mesh_c.mesh_renderer = ecs::MeshRenderer{
        .mesh = mesh,
        .material = material,
        .cast_shadows = cast_shadows,
        .visible = true,
        .lod_enabled = false,
    };
    doc.entities.push_back(ecs::SceneEntityDesc{
        .id = id + "_mesh",
        .name = id + "_mesh",
        .parent = id,
        .components = mesh_c,
    });
}

// Visual-only box (ceiling fixtures, trim accents that should not block NavMesh/physics).
void add_visual_box(ecs::SceneDocument& doc,
                    std::string id,
                    const std::array<f32, 3>& center,
                    const std::array<f32, 3>& size,
                    const std::string& material,
                    const std::string& mesh = "procedural://cube",
                    bool cast_shadows = false) {
    ecs::SceneComponents c{};
    c.transform = ecs::Transform{.position = center, .scale = size};
    c.mesh_renderer = ecs::MeshRenderer{
        .mesh = mesh,
        .material = material,
        .cast_shadows = cast_shadows,
        .visible = true,
        .lod_enabled = false,
    };
    doc.entities.push_back(ecs::SceneEntityDesc{.id = id, .name = id, .components = c});
}

// Computes camera Euler degrees (pitch, yaw, roll=0) looking from `eye` toward `target`.
// Matches YunReal camera convention: forward at yaw=0 is -Z, positive yaw turns left (+Y up).
[[nodiscard]] std::array<f32, 3> look_at_euler_deg(const std::array<f32, 3>& eye,
                                                   const std::array<f32, 3>& target) noexcept {
    const f32 dx = target[0] - eye[0];
    const f32 dy = target[1] - eye[1];
    const f32 dz = target[2] - eye[2];
    const f32 horiz = std::sqrt(dx * dx + dz * dz);
    const f32 yaw = std::atan2(-dx, -dz) * kRadToDeg;
    const f32 pitch = std::atan2(dy, (std::max)(horiz, 1e-4f)) * kRadToDeg;
    return {pitch, yaw, 0.0f};
}

} // namespace

Result<ecs::SceneDocument> build_scene_document(const LevelLayout& layout, const GeneratorConfig& config) {
    if (layout.rooms.empty()) {
        return make_error(ErrorCode::InvalidArgument, "level_gen: cannot build scene from empty layout.");
    }

    ecs::SceneDocument doc{};
    doc.version = "1.0";
    doc.settings = ecs::SceneSettings{
        .fixed_dt = 1.0f / 60.0f,
        .seed = layout.seed,
        .gravity = {0.0f, -9.81f, 0.0f},
    };

    const f32 u = layout.unit_size_m;
    const f32 h = layout.room_height_m;
    const f32 wt = layout.wall_thickness_m;
    const f32 half_wt = wt * 0.5f;
    const f32 dw = std::clamp(layout.door_width_m, 0.9f, u - 0.5f);
    const f32 dh = std::clamp(layout.door_height_m, 2.0f, h - 0.2f);
    const bool open_ceiling = (config.ceiling_mode == "open");

    // 1. Environment & Post-process
    {
        ecs::SceneComponents sky_c{};
        sky_c.transform = ecs::Transform{};
        sky_c.sky_atmosphere = ecs::SkyAtmosphere{
            .sun_intensity = open_ceiling ? 12.0f : 4.0f,
            .sky_intensity = open_ceiling ? 0.65f : 0.25f,
            .ibl_intensity = open_ceiling ? 0.45f : 0.30f,
        };
        doc.entities.push_back(ecs::SceneEntityDesc{.id = "Sky", .name = "Sky", .components = sky_c});

        ecs::SceneComponents pp_c{};
        pp_c.transform = ecs::Transform{};
        pp_c.post_process_volume = ecs::PostProcessVolume{
            .bloom_enabled = true,
            .bloom_intensity = 0.06f,
            .taa_enabled = true,
            .exposure_ev = open_ceiling ? -0.4f : 0.6f,
            .volumetric_fog_enabled = false,
            .fog_density = 0.002f,
            .gtao_radius = 1.0f,
            .gtao_intensity = 1.1f,
            .vignette_intensity = 0.12f,
        };
        doc.entities.push_back(ecs::SceneEntityDesc{.id = "PostProcess", .name = "PostProcess", .components = pp_c});

        if (open_ceiling) {
            ecs::SceneComponents sun_c{};
            sun_c.transform = ecs::Transform{.rotation_euler_deg = {-58.0f, 35.0f, 0.0f}};
            sun_c.directional_light = ecs::DirectionalLight{
                .color = {0.95f, 0.97f, 1.0f},
                .intensity_lux = 22000.0f,
                .cast_shadows = true,
                .shadow_max_distance = 120.0f,
                .shadow_resolution = 1024,
            };
            doc.entities.push_back(ecs::SceneEntityDesc{.id = "OverviewSun", .name = "OverviewSun", .components = sun_c});
        }
    }

    // 2. Collect canonical boundary edges for all rooms (deduplicated so shared walls emit once).
    std::map<EdgeKey, EdgeInfo> edges;
    for (const PlacedRoom& r : layout.rooms) {
        const std::string& wall_m = pick_mat(r.theme.wall_material, config.wall_material);
        const std::string& trim_m = pick_mat(r.theme.trim_material, config.trim_material);
        const i32 ox = r.grid_origin[0];
        const i32 oy = r.grid_origin[1];
        const i32 oz = r.grid_origin[2];
        const i32 sx = r.world_size[0];
        const i32 sz = r.world_size[2];

        for (i32 dx = 0; dx < sx; ++dx) {
            edges.try_emplace(canonical_edge({ox + dx, oy, oz}, Direction::North),
                              EdgeInfo{.wall_material = wall_m, .trim_material = trim_m});
            edges.try_emplace(canonical_edge({ox + dx, oy, oz + sz - 1}, Direction::South),
                              EdgeInfo{.wall_material = wall_m, .trim_material = trim_m});
        }
        for (i32 dz = 0; dz < sz; ++dz) {
            edges.try_emplace(canonical_edge({ox, oy, oz + dz}, Direction::West),
                              EdgeInfo{.wall_material = wall_m, .trim_material = trim_m});
            edges.try_emplace(canonical_edge({ox + sx - 1, oy, oz + dz}, Direction::East),
                              EdgeInfo{.wall_material = wall_m, .trim_material = trim_m});
        }
    }

    for (const DoorConnection& d : layout.doors) {
        Direction dir{};
        if (!parse_dir(d.direction_a, dir)) continue;
        const EdgeKey key = canonical_edge(d.cell_a, dir);
        auto& info = edges[key];
        info.has_door = true;
        info.door_type = d.door_type;
    }

    // 3. Emit per-room floors, ceilings, lighting fixtures, and props.
    std::array<f32, 3> level_min{1e9f, 1e9f, 1e9f};
    std::array<f32, 3> level_max{-1e9f, -1e9f, -1e9f};

    for (const PlacedRoom& r : layout.rooms) {
        for (usize axis = 0; axis < 3; ++axis) {
            level_min[axis] = (std::min)(level_min[axis], r.world_min[axis]);
            level_max[axis] = (std::max)(level_max[axis], r.world_max[axis]);
        }

        const std::string prefix = "room_" + std::to_string(r.id);
        const f32 span_x = r.world_max[0] - r.world_min[0];
        const f32 span_z = r.world_max[2] - r.world_min[2];
        const f32 cx = r.world_center[0];
        const f32 cz = r.world_center[2];
        const f32 floor_y = r.world_min[1];
        const std::string& floor_m = pick_mat(r.theme.floor_material, config.floor_material);
        const std::string& ceil_m = pick_mat(r.theme.ceiling_material, config.ceiling_material);
        const std::string& prop_m = pick_mat(r.theme.prop_material, config.prop_material);
        const std::string& trim_m = pick_mat(r.theme.trim_material, config.trim_material);

        // Floor slab: top sits cleanly at y = floor_y (0.0 for ground level).
        add_static_box(doc, prefix + "_floor", {cx, floor_y - kSlabThickness * 0.5f, cz},
                       {span_x * 0.5f, kSlabThickness * 0.5f, span_z * 0.5f}, floor_m);

        // Ceiling slab (solid mode only).
        if (!open_ceiling) {
            add_static_box(doc, prefix + "_ceiling", {cx, floor_y + h + kSlabThickness * 0.5f, cz},
                           {span_x * 0.5f, kSlabThickness * 0.5f, span_z * 0.5f}, ceil_m);
            add_visual_box(doc, prefix + "_fixture", {cx, floor_y + h - 0.06f, cz}, {0.7f, 0.08f, 0.7f}, trim_m);
        }

        // Room point light
        ecs::SceneComponents lt_c{};
        lt_c.transform = ecs::Transform{.position = {cx, floor_y + h - 0.55f, cz}};
        lt_c.point_light = ecs::PointLight{
            .color = r.theme.light_color,
            .intensity_lumens = open_ceiling ? r.theme.light_intensity_lumens * 0.7f : r.theme.light_intensity_lumens,
            .radius = (std::max)(r.theme.light_radius, (std::max)(span_x, span_z) * 1.4f),
        };
        doc.entities.push_back(ecs::SceneEntityDesc{.id = prefix + "_light", .name = prefix + "_light", .components = lt_c});

        // Optional interior props placed safely away from doorway centerlines and room centers
        // so NavMesh walkability and floor raycasts stay unobstructed.
        if (config.add_props) {
            if (r.role == "goal") {
                // Walkable low dais (height 0.08m < agent_climb 0.35m) + floating beacon orb above head height.
                const std::string& bmat = config.beacon_material.empty() ? trim_m : config.beacon_material;
                add_static_box(doc, prefix + "_goal_dais", {cx, floor_y + 0.04f, cz}, {0.65f, 0.04f, 0.65f}, prop_m);
                add_visual_box(doc, prefix + "_goal_beacon", {cx, floor_y + 1.45f, cz}, {0.55f, 0.55f, 0.55f}, bmat,
                               "procedural://uv_sphere", false);
                add_static_box(doc, prefix + "_goal_pillar_a", {r.world_min[0] + 0.65f, floor_y + h * 0.5f, r.world_min[2] + 0.65f},
                               {0.24f, h * 0.5f, 0.24f}, trim_m);
                add_static_box(doc, prefix + "_goal_pillar_b", {r.world_max[0] - 0.65f, floor_y + h * 0.5f, r.world_max[2] - 0.65f},
                               {0.24f, h * 0.5f, 0.24f}, trim_m);
            } else if (r.role == "chamber" && r.world_size[0] >= 2 && r.world_size[2] >= 2) {
                // Corner architectural columns kept clear of cell doorway centerlines and room center.
                add_static_box(doc, prefix + "_pillar_a",
                               {r.world_min[0] + 0.65f, floor_y + h * 0.5f, r.world_min[2] + 0.65f},
                               {0.26f, h * 0.5f, 0.26f}, trim_m);
                add_static_box(doc, prefix + "_pillar_b",
                               {r.world_max[0] - 0.65f, floor_y + h * 0.5f, r.world_max[2] - 0.65f},
                               {0.26f, h * 0.5f, 0.26f}, trim_m);
                if (r.world_size[0] >= 3 || r.world_size[2] >= 3) {
                    add_static_box(doc, prefix + "_crate",
                                   {r.world_min[0] + 0.72f, floor_y + 0.40f, r.world_max[2] - 0.72f},
                                   {0.40f, 0.40f, 0.40f}, prop_m);
                }
            } else if (r.role == "start" && r.world_size[0] >= 2 && r.world_size[2] >= 2) {
                // Subtle floor pad marking the start spawn hub (non-blocking visual slab).
                add_visual_box(doc, prefix + "_spawn_pad", {cx, floor_y + 0.015f, cz}, {1.4f, 0.03f, 1.4f}, trim_m);
            }
        }
    }

    // 4. Emit deduplicated walls and doorway frames.
    u32 wall_idx = 0;
    for (const auto& [edge, info] : edges) {
        const f32 base_y = static_cast<f32>(edge.y) * h;
        const std::string tag = "wall_" + std::to_string(wall_idx++);
        if (!info.has_door) {
            if (!edge.along_x) {
                // Wall lies on Z = edge.z * u, spanning X in [edge.x * u, (edge.x + 1) * u].
                const f32 cx = (static_cast<f32>(edge.x) + 0.5f) * u;
                const f32 cz = static_cast<f32>(edge.z) * u;
                add_static_box(doc, tag, {cx, base_y + h * 0.5f, cz}, {u * 0.5f + half_wt, h * 0.5f, half_wt},
                               info.wall_material);
            } else {
                // Wall lies on X = edge.x * u, spanning Z in [edge.z * u, (edge.z + 1) * u].
                const f32 cx = static_cast<f32>(edge.x) * u;
                const f32 cz = (static_cast<f32>(edge.z) + 0.5f) * u;
                add_static_box(doc, tag, {cx, base_y + h * 0.5f, cz}, {half_wt, h * 0.5f, u * 0.5f + half_wt},
                               info.wall_material);
            }
            continue;
        }

        // Doorway opening: left jamb + right jamb + lintel header (leaves clear dw x dh opening).
        const f32 effective_dw = info.door_type == "wide" ? (std::min)(dw * 1.25f, u - 0.5f) : dw;
        const f32 jamb_len = 0.5f * (u - effective_dw);
        const f32 jamb_half = jamb_len * 0.5f;
        const f32 lintel_h = h - dh;

        if (!edge.along_x) {
            const f32 x0 = static_cast<f32>(edge.x) * u;
            const f32 x1 = x0 + u;
            const f32 cx = x0 + u * 0.5f;
            const f32 cz = static_cast<f32>(edge.z) * u;
            if (jamb_len > 0.05f) {
                add_static_box(doc, tag + "_jamb_l", {x0 + jamb_half, base_y + h * 0.5f, cz},
                               {jamb_half + half_wt * 0.5f, h * 0.5f, half_wt}, info.wall_material);
                add_static_box(doc, tag + "_jamb_r", {x1 - jamb_half, base_y + h * 0.5f, cz},
                               {jamb_half + half_wt * 0.5f, h * 0.5f, half_wt}, info.wall_material);
            }
            if (lintel_h > 0.05f) {
                add_static_box(doc, tag + "_lintel", {cx, base_y + dh + lintel_h * 0.5f, cz},
                               {effective_dw * 0.5f + 0.04f, lintel_h * 0.5f, half_wt}, info.trim_material);
            }
            // Threshold trim strip (non-colliding visual accent).
            add_visual_box(doc, tag + "_threshold", {cx, base_y + 0.01f, cz}, {effective_dw, 0.02f, wt + 0.14f},
                           info.trim_material);
        } else {
            const f32 z0 = static_cast<f32>(edge.z) * u;
            const f32 z1 = z0 + u;
            const f32 cx = static_cast<f32>(edge.x) * u;
            const f32 cz = z0 + u * 0.5f;
            if (jamb_len > 0.05f) {
                add_static_box(doc, tag + "_jamb_l", {cx, base_y + h * 0.5f, z0 + jamb_half},
                               {half_wt, h * 0.5f, jamb_half + half_wt * 0.5f}, info.wall_material);
                add_static_box(doc, tag + "_jamb_r", {cx, base_y + h * 0.5f, z1 - jamb_half},
                               {half_wt, h * 0.5f, jamb_half + half_wt * 0.5f}, info.wall_material);
            }
            if (lintel_h > 0.05f) {
                add_static_box(doc, tag + "_lintel", {cx, base_y + dh + lintel_h * 0.5f, cz},
                               {half_wt, lintel_h * 0.5f, effective_dw * 0.5f + 0.04f}, info.trim_material);
            }
            add_visual_box(doc, tag + "_threshold", {cx, base_y + 0.01f, cz}, {wt + 0.14f, 0.02f, effective_dw},
                           info.trim_material);
        }
    }

    // 5. AiNavigation entity for Recast/Detour NavMesh generation.
    if (config.enable_navmesh) {
        ecs::SceneComponents nav_c{};
        nav_c.transform = ecs::Transform{};
        nav_c.ai_navigation = ecs::AiNavigation{
            .enabled = true,
            .cell_size_m = 0.15f,
            .cell_height_m = 0.05f,
            .agent_radius_m = 0.35f,
            .agent_height_m = 1.8f,
            .agent_climb_m = 0.35f,
            .tile_size_m = (std::max)(4.0f, u),
        };
        doc.entities.push_back(ecs::SceneEntityDesc{.id = "LevelNavMesh", .name = "LevelNavMesh", .components = nav_c});
    }

    // 6. Cameras: MainCamera (interior FPV in start room aimed at first connected doorway),
    // OverviewCamera (high oblique framing the full level), GoalCamera (inside goal room).
    const PlacedRoom& start_room = layout.rooms[layout.start_room_id];
    const PlacedRoom& goal_room = layout.rooms[layout.goal_room_id];
    std::array<f32, 3> look_target = goal_room.world_center;
    for (const DoorConnection& d : layout.doors) {
        if (d.room_a == start_room.id || d.room_b == start_room.id) {
            look_target = d.world_position;
            break;
        }
    }
    const std::array<f32, 3> main_eye{start_room.world_center[0], start_room.world_min[1] + 1.65f,
                                      start_room.world_center[2]};
    const std::array<f32, 3> main_target{look_target[0], start_room.world_min[1] + 1.45f, look_target[2]};
    {
        ecs::SceneComponents cam_c{};
        cam_c.transform = ecs::Transform{
            .position = main_eye,
            .rotation_euler_deg = look_at_euler_deg(main_eye, main_target),
        };
        cam_c.camera = ecs::Camera{.fov_deg = 70.0f, .near_plane = 0.1f, .far_plane = 300.0f, .primary = !open_ceiling};
        doc.entities.push_back(ecs::SceneEntityDesc{.id = "MainCamera", .name = "MainCamera", .components = cam_c});
    }

    const std::array<f32, 3> mid{0.5f * (level_min[0] + level_max[0]),
                                 level_min[1],
                                 0.5f * (level_min[2] + level_max[2])};
    const f32 span = (std::max)(level_max[0] - level_min[0], level_max[2] - level_min[2]);
    const std::array<f32, 3> over_eye{mid[0], mid[1] + (std::max)(14.0f, span * 0.95f),
                                      mid[2] + (std::max)(10.0f, span * 0.58f)};
    {
        ecs::SceneComponents cam_c{};
        cam_c.transform = ecs::Transform{
            .position = over_eye,
            .rotation_euler_deg = look_at_euler_deg(over_eye, mid),
        };
        cam_c.camera = ecs::Camera{.fov_deg = 55.0f, .near_plane = 0.2f, .far_plane = 500.0f, .primary = open_ceiling};
        doc.entities.push_back(
            ecs::SceneEntityDesc{.id = "OverviewCamera", .name = "OverviewCamera", .components = cam_c});
    }

    // GoalCamera: positioned at the doorway into the goal room, looking toward the goal beacon.
    std::array<f32, 3> goal_eye{goal_room.world_center[0], goal_room.world_min[1] + 1.65f,
                                goal_room.world_center[2] + u * 0.65f};
    for (const DoorConnection& d : layout.doors) {
        if (d.room_a == goal_room.id || d.room_b == goal_room.id) {
            goal_eye = {d.world_position[0], goal_room.world_min[1] + 1.65f, d.world_position[2]};
            break;
        }
    }
    {
        ecs::SceneComponents cam_c{};
        cam_c.transform = ecs::Transform{
            .position = goal_eye,
            .rotation_euler_deg = look_at_euler_deg(goal_eye, {goal_room.world_center[0],
                                                               goal_room.world_min[1] + 1.25f,
                                                               goal_room.world_center[2]}),
        };
        cam_c.camera = ecs::Camera{.fov_deg = 68.0f, .near_plane = 0.1f, .far_plane = 300.0f, .primary = false};
        doc.entities.push_back(ecs::SceneEntityDesc{.id = "GoalCamera", .name = "GoalCamera", .components = cam_c});
    }

    return doc;
}

} // namespace yr::level_gen

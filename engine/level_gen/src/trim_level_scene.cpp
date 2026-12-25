// Phase H-d: swaps a generated scene's visual boxes for the merged trim mesh and breaks its
// repetition with existing engine features only (deferred decals, PostProcessVolume.surface_detail).

#include "yunreal/level_gen/trim_level.hpp"

#include "trim_level_internal.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace yr::level_gen {

namespace {

/// splitmix64: the same decals on every platform for a given layout seed.
struct Rng {
    u64 state;
    [[nodiscard]] f32 next() noexcept {
        u64 z = (state += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30u)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27u)) * 0x94D049BB133111EBull;
        return static_cast<f32>((z ^ (z >> 31u)) >> 40u) / 16777216.0f;
    }
};

[[nodiscard]] f32 yaw_of(const std::array<f32, 3>& n) noexcept {
    return std::atan2(n[0], n[2]) * 57.29577951308232f; // turns local +Z onto the wall normal
}

} // namespace

Result<TrimSceneReport> apply_trim_visuals(ecs::SceneDocument& doc, const LevelLayout& layout,
                                           const asset::TrimSheet& sheet,
                                           const TrimSceneOptions& options) {
    if (options.mesh.empty() || options.material.empty()) {
        return make_error(ErrorCode::InvalidArgument, "level_gen: trim visuals need a mesh and a material.");
    }
    for (const f32 v : {options.decal_density, options.surface_detail}) {
        if (!std::isfinite(v) || v < 0.0f || v > 1.0f) {
            return make_error(ErrorCode::InvalidArgument, "level_gen: trim_decals and surface_detail must be 0-1.");
        }
    }
    TrimSceneReport report;
    // Every generated box is replaced; the goal beacon sphere keeps its own (emissive) material.
    report.removed_mesh_entities = static_cast<u32>(std::erase_if(doc.entities, [](const ecs::SceneEntityDesc& e) {
        return e.components && e.components->mesh_renderer && e.components->mesh_renderer->mesh == "procedural://cube";
    }));
    for (ecs::SceneEntityDesc& e : doc.entities) {
        if (!e.components) continue;
        if (e.components->post_process_volume) e.components->post_process_volume->surface_detail = options.surface_detail;
        if (e.components->mesh_renderer && e.components->mesh_renderer->material.empty()) {
            e.components->mesh_renderer->material = options.material;
        }
    }
    ecs::SceneComponents shell{};
    shell.transform = ecs::Transform{};
    shell.mesh_renderer = ecs::MeshRenderer{.mesh = options.mesh, .material = options.material, .lod_enabled = false};
    doc.entities.push_back({.id = "LevelTrimShell", .name = "LevelTrimShell", .components = shell});
    if (options.decal_density <= 0.0f) return report;

    const auto add_decal = [&](const std::array<f32, 3>& pos, const std::array<f32, 3>& euler, f32 size_x, f32 size_z,
                               ecs::Decal decal) {
        const std::string id = "trim_decal_" + std::to_string(report.decals++);
        ecs::SceneComponents c{};
        // Shallow boxes: they reach the 4 cm of trim relief, not the other side of the wall.
        c.transform = ecs::Transform{.position = pos, .rotation_euler_deg = euler, .scale = {size_x, 0.16f, size_z}};
        c.decal = std::move(decal);
        doc.entities.push_back({.id = id, .name = id, .components = c});
    };
    Rng rng{layout.seed ^ 0x7472696Dull};
    const f32 density = options.decal_density;
    const f32 u = layout.unit_size_m;
    const f32 h = layout.room_height_m;
    const asset::TrimStrip* vent = asset::find_trim_strip(sheet, "vent");
    for (const auto& w : trim_detail::collect_wall_sides(layout)) {
        if (!w.interior) continue;
        const f32 roll[6] = {rng.next(), rng.next(), rng.next(), rng.next(), rng.next(), rng.next()};
        const u32 seed = static_cast<u32>(rng.next() * 65535.0f);
        const auto at = [&](f32 along, f32 height) {
            return std::array<f32, 3>{w.corner[0] + w.right[0] * along, w.corner[1] + height, w.corner[2] + w.right[2] * along};
        };
        // Local +Y (projection axis) on the wall normal, local +Z up the wall.
        const std::array<f32, 3> facing{-90.0f, yaw_of(w.normal) + 180.0f, 0.0f};
        if (roll[0] < density) {
            const f32 drop = 1.0f + 1.4f * roll[1]; // the shader fades the rim, so the box is generous
            add_decal(at(u * (0.25f + 0.5f * roll[2]), h - 0.12f - drop * 0.5f), facing, 1.6f + 1.8f * roll[4], drop,
                      {.color = {1.0f, 1.0f, 1.0f, 1.0f}, .kind = "water_stain", .pattern_scale_m = 0.7f + 0.6f * roll[1],
                       .seed = seed});
        }
        if (roll[3] < density) {
            add_decal(at(u * (0.2f + 0.6f * roll[5]), 0.45f), facing, 2.4f + 1.6f * roll[1], 1.7f,
                      {.color = {1.0f, 1.0f, 1.0f, 1.0f}, .kind = "grime", .pattern_scale_m = 1.1f, .seed = seed + 1u});
        }
        // One pitch of the sheet's own vent strip as a wall grille (trim-sheet decal, uv_rect). V runs
        // bottom to top: decal.slang's bitangent points down the box, so the flip keeps the relief lit
        // from the right side.
        if (vent != nullptr && !options.albedo.empty() && !w.has_door && roll[1] * 0.999f < density * 0.45f) {
            const f32 pitch = vent->pitch_m > 0.0f ? vent->pitch_m : sheet.width_m();
            const f32 u1 = pitch / sheet.width_m();
            add_decal(at(u * (0.3f + 0.4f * roll[4]), 0.62f), facing, pitch, sheet.strip_height_m(*vent),
                      {.albedo = options.albedo, .normal = options.normal, .roughness = 0.45f, .roughness_strength = 1.0f,
                       .sort_order = -1, .uv_rect = {0.0f, vent->v_max, u1, vent->v_min}});
        }
    }
    for (const PlacedRoom& r : layout.rooms) {
        for (i32 cx = 0; cx < r.world_size[0]; ++cx) {
            for (i32 cz = 0; cz < r.world_size[2]; ++cz) {
                const f32 pick = rng.next();
                const f32 jx = rng.next();
                const f32 jz = rng.next();
                const f32 turn = rng.next() * 360.0f;
                const u32 seed = static_cast<u32>(rng.next() * 65535.0f);
                if (pick >= density) continue;
                const bool crack = seed % 3u == 0u;
                const f32 size = crack ? 2.0f : 3.6f;
                add_decal({r.world_min[0] + (static_cast<f32>(cx) + 0.3f + 0.4f * jx) * u, r.world_min[1],
                           r.world_min[2] + (static_cast<f32>(cz) + 0.3f + 0.4f * jz) * u},
                          {0.0f, turn, 0.0f}, size, size,
                          {.color = {1.0f, 1.0f, 1.0f, crack ? 1.0f : 0.85f}, .kind = crack ? "crack" : "grime",
                           .pattern_scale_m = crack ? 0.8f : 1.3f, .seed = seed});
            }
        }
    }
    return report;
}

} // namespace yr::level_gen

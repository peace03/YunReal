#pragma once

// Stage 2.5 GPU-generated grass: every frame a compute pass places opaque cubic Bezier blades on a
// world-anchored jittered grid around the camera over the active PbrTerrainData (heights, splat
// layers, macro albedo), culls them (distance, frustum, slope, altitude, clump/patch noise) into
// two LOD lists, and two indirect draws write them into the G-Buffer. A top-down interaction
// render target (ping-pong RGBA16F, toroidally addressed in world space) is pressed by the
// interactors and recovers over time. The pure functions below are the CPU mirrors of
// shaders/pbr/grass_common.slang (tests compare them).
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/render/foliage.hpp"

#include <array>
#include <span>
#include <vector>

namespace yr::render {

inline constexpr u32 kGrassNearSegments = 7;  ///< LOD0 blade: 15 vertices, 13 triangles
inline constexpr u32 kGrassFarSegments = 3;   ///< LOD1 blade: 7 vertices, 5 triangles
inline constexpr u32 kGrassInteractionRes = 256;      ///< interaction RT texels per side
inline constexpr f32 kGrassInteractionTexelM = 0.125f; ///< => a 32 m window around the camera
inline constexpr u32 kGrassMaxGridDim = 2048;          ///< placement grid cells per side (cap)

/// Grass of one frame (over the terrain set with PbrPipeline::set_terrain; none = nothing drawn).
struct PbrGrassData {
    ecs::GrassField field{};
    FoliageWindState wind{};
    FoliageWindState prev_wind{};
    std::vector<FoliageInteractor> interactors; ///< at most kMaxFoliageInteractors press the RT
    std::array<f32, 3> to_sun{0.0f, 1.0f, 0.0f}; ///< direction to the sun (field.backlight)
    f32 delta_time_s = 0.0f; ///< interaction RT recovery step (0 = frozen, e.g. repeated captures)
};

/// GPU counters of one completed grass frame (read back without waiting).
struct GrassStats {
    u32 near_blades = 0; ///< LOD0 blades drawn
    u32 far_blades = 0;  ///< LOD1 blades drawn
    u32 dropped = 0;     ///< visible blades past the list capacity (raise max_blades)
    u32 grid_cells = 0;  ///< placement candidates dispatched
    bool valid = false;
};

namespace grass {

/// Placement grid of a frame: cell (origin + i) has its jittered candidate in [cell, cell + 1) * spacing.
struct Grid {
    f32 spacing_m = 1.0f;
    std::array<i32, 2> origin{0, 0};
    u32 dim = 0;
};

/// Grid of `field` around camera XZ: spacing = 1 / sqrt(density) (widened so dim <= kGrassMaxGridDim).
[[nodiscard]] Grid placement_grid(const ecs::GrassField& field, f32 camera_x, f32 camera_z) noexcept;

/// Share of the candidates kept at camera distance d (1 inside lod_distance_m, far_keep at radius_m).
[[nodiscard]] f32 distance_keep(const ecs::GrassField& field, f32 d) noexcept;

/// Blade height scale of the distance fade (1 inside radius - fade, 0 at the radius).
[[nodiscard]] f32 distance_height_scale(const ecs::GrassField& field, f32 d) noexcept;

/// PCG hash of the grass shaders (foliage_pcg) and a [0, 1) value of a cell + salt.
[[nodiscard]] u32 pcg(u32 v) noexcept;
[[nodiscard]] f32 cell_random(i32 x, i32 z, u32 seed, u32 salt) noexcept;

/// Jittered world XZ of placement cell (x, z).
[[nodiscard]] Vec2 cell_position(i32 x, i32 z, f32 spacing_m, u32 seed) noexcept;

/// Large-scale density patch factor 0-1 at world XZ (value noise, smoothstepped by patch_coverage).
[[nodiscard]] f32 patch_density(const ecs::GrassField& field, Vec2 p) noexcept;

/// Nearest small clump (Voronoi over a clump_size_m grid): its world center and [0, 1) id.
struct Clump {
    Vec2 center{0.0f};
    f32 id = 0.0f;
};
[[nodiscard]] Clump nearest_clump(const ecs::GrassField& field, Vec2 p) noexcept;

/// Root moved toward its clump center by clump_tightness (Voronoi cells are convex, so the root
/// stays in its own clump).
[[nodiscard]] Vec2 tighten_to_clump(Vec2 p, Vec2 center, f32 tightness) noexcept;
/// 0-1 weight of macro_color at world XZ (two octaves of value noise, contrast stretched).
[[nodiscard]] f32 macro_weight(const ecs::GrassField& field, Vec2 p) noexcept;
/// Blade width at t (0 root, 1 tip) relative to the root width.
[[nodiscard]] f32 width_profile(f32 t, f32 tip_taper) noexcept;

/// Cubic Bezier control points of a blade (root, two handles, tip), world space.
struct BladeCurve {
    std::array<Vec3, 4> p{};
};

/// Rest blade of height h, facing XZ direction `facing` (unit), leaning by `lean` radians toward it,
/// then pushed by the horizontal offset `push` (in blade heights; wind + interaction). The curve
/// length stays close to h for any push (the tip swings on a circle).
[[nodiscard]] BladeCurve blade_curve(Vec3 root, f32 h, Vec2 facing, f32 lean, f32 bend, Vec2 push) noexcept;
[[nodiscard]] Vec3 bezier(const BladeCurve& c, f32 t) noexcept;
[[nodiscard]] Vec3 bezier_tangent(const BladeCurve& c, f32 t) noexcept;
/// Polyline length of the curve over `steps` segments.
[[nodiscard]] f32 curve_length(const BladeCurve& c, u32 steps = 32) noexcept;

/// Interaction RT texel of a world XZ cell index (toroidal: same world cell -> same texel).
[[nodiscard]] std::array<u32, 2> interaction_texel(i32 cell_x, i32 cell_z) noexcept;
/// One RT update of a texel value (xz push, |v| <= 1): exponential recovery over dt, then the
/// strongest of it and every interactor's push away from its center.
[[nodiscard]] Vec2 interaction_update(Vec2 prev, Vec2 texel_center, f32 dt, f32 recover_time_s,
                                      f32 strength, std::span<const FoliageInteractor> interactors) noexcept;

} // namespace grass

} // namespace yr::render

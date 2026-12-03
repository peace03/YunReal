#pragma once

#include "yunreal/core/types.hpp"

#include <span>
#include <vector>

/// ECR-G01 geometry clipmap layout (pure CPU math, mirrored by shaders/pbr/terrain_common.slang).
///
/// Level l has cells of `base_cell * 2^l` meters and covers a 128 x 128-cell square whose min
/// corner snaps to a multiple of 2 cells, so every vertex sits on a fixed terrain-local grid (no
/// swimming). Level 0 is the full square (16 patches); each coarser level is the ring between its
/// square and the finer level's square (12 patches). The finer square lands 32 or 33 coarse cells
/// in, so ring patches are 31-33 quads wide instead of needing separate trim strips. Vertices
/// morph toward the coarser grid (odd vertices slide onto their lower even neighbor) by the
/// Chebyshev distance to the continuous camera position and are fully coarse well before the
/// level's outer edge, so neighboring levels meet without T-junction cracks.
namespace yr::render::terrain {

inline constexpr u32 kLevelCells = 128;
/// Shared patch mesh: kPatchMaxQuads^2 quads; smaller patches clamp the extra vertices away.
inline constexpr u32 kPatchMaxQuads = 33;
inline constexpr u32 kPatchVertsPerSide = kPatchMaxQuads + 1;
/// Morph band in level cells: starts at 48, fully coarse from 61 (a level's outer edge is always
/// more than 62 cells from the camera).
inline constexpr f32 kMorphStartCells = 48.0f;
inline constexpr f32 kMorphEndCells = 61.0f;
/// Upper bound on clipmap levels (12 levels of 0.5 m cells span ~131 km); larger requests clamp.
inline constexpr u32 kMaxLevels = 12;

struct ClipmapPatch {
    f32 origin_x = 0.0f; ///< terrain-local min corner (meters)
    f32 origin_z = 0.0f;
    f32 cell = 0.5f;     ///< quad size (meters)
    u32 level = 0;
    u32 quads_x = 32;
    u32 quads_z = 32;
};

/// Snapped min corner (one axis, terrain-local meters) of the 128-cell square of a level.
[[nodiscard]] f32 level_origin(f32 camera_local, f32 cell) noexcept;

/// All patches of `levels` levels (clamped to kMaxLevels) around the camera (terrain-local XZ).
[[nodiscard]] std::vector<ClipmapPatch> build_clipmap_patches(Vec2 camera_local, f32 base_cell, u32 levels);

/// Terrain-local XZ of grid vertex (i, j) of `patch` after geomorphing toward the next level.
[[nodiscard]] Vec2 morph_vertex(const ClipmapPatch& patch, u32 i, u32 j, Vec2 camera_local) noexcept;

/// Terrain placement used for culling: local (0, 0) sits at `origin`, the heightfield spans
/// [0, extent] in local XZ and [min_height, max_height] in local Y.
struct ClipmapBounds {
    Vec3 origin{0.0f};
    Vec2 extent{0.0f};
    f32 min_height = 0.0f;
    f32 max_height = 0.0f;
};

/// Patches whose world AABB overlaps the terrain extent and the clip volume of `view_proj`
/// (-w <= x, y <= w, w > 0), sorted front to back by distance to the camera.
[[nodiscard]] std::vector<ClipmapPatch> cull_and_sort_patches(std::span<const ClipmapPatch> patches,
                                                              const Mat4& view_proj,
                                                              const ClipmapBounds& bounds,
                                                              Vec2 camera_local);

/// Heightfield value at local (x, z) with the cell split (x, z) -> (x + 1, z + 1) that Jolt's
/// HeightFieldShape uses; outside samples clamp to the border.
[[nodiscard]] f32 sample_heightfield(std::span<const f32> heights, u32 width, u32 depth, f32 spacing,
                                     f32 x, f32 z) noexcept;

/// Detail texture density (texels per meter) of a layer tiled every `tiling_m` meters.
[[nodiscard]] constexpr f32 detail_texels_per_meter(u32 texture_resolution, f32 tiling_m) noexcept {
    return tiling_m > 0.0f ? static_cast<f32>(texture_resolution) / tiling_m : 0.0f;
}

} // namespace yr::render::terrain

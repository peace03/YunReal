#pragma once

// Item 205 (Phase D1-c): Voronoi pre-fracture with manifold (Apache-2.0). Seeds are scattered in
// the source bounds with a fixed seed (optionally pulled toward an impact point, the radial shard
// pattern of glass); each Voronoi cell is the bounding box trimmed by the bisector planes of its
// neighbours (nearest first, stopping once no farther seed can reach the cell: exact), then
// intersected with the source solid (skipped for a box source, the cell already lies inside).
// Pieces come out as flat-shaded triangle lists relative to their centroid (the body origin), with
// the convex hull points for a physics convex collider and the volume for the mass. Deterministic:
// the same source and desc give the same pieces bit for bit.

#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <vector>

namespace yr::forensics {

/// Closed, manifold triangle mesh (positions in the destructible's local space).
struct FractureSource {
    std::vector<Vec3> positions;
    std::vector<u32> indices;
    bool is_box = false; ///< axis-aligned box: cells need no final intersection
};

[[nodiscard]] FractureSource make_box_source(const Vec3& half_extents);

struct FractureDesc {
    u32 pieces = 64;
    u32 seed = 1;
    Vec3 impact_point{0.0f};  ///< local space
    f32 impact_bias = 0.0f;   ///< 0 uniform seeds .. 1 every seed near the impact (radial shards)
    f32 uv_scale = 1.0f;      ///< planar UV (local x/y) metres -> uv
};

struct FracturePiece {
    Vec3 center{0.0f};        ///< centroid in source space (the piece body origin)
    f32 volume = 0.0f;        ///< m^3
    u32 first_index = 0;      ///< range in FractureResult::indices
    u32 index_count = 0;
    std::vector<Vec3> hull;   ///< vertices relative to `center` (convex collider points)
    std::array<f32, 6> bounds{}; ///< local AABB relative to `center`
};

struct FractureResult {
    std::vector<asset::Vertex> vertices; ///< relative to their piece center, flat normals
    std::vector<u32> indices;            ///< into vertices
    std::vector<FracturePiece> pieces;
    f32 source_volume = 0.0f;
    f32 pieces_volume = 0.0f;
    u32 plane_trims = 0;                 ///< bisector trims over all cells
    f64 build_ms = 0.0;
};

/// Errors: empty / non-manifold source, pieces == 0 or > 1024.
[[nodiscard]] Result<FractureResult> fracture_voronoi(const FractureSource& source, const FractureDesc& desc);

} // namespace yr::forensics

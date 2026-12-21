#pragma once

// Item 213: watertightness of a set of chunk meshes. Vertices are welded by exact position bits (the
// mesher reproduces seam vertices bit for bit), then every undirected edge must be used by exactly
// two triangles in opposite directions. Edges lying in one face plane of `region` (the outer box of the
// streamed volume, where the surface is cut open on purpose) are not counted.

#include "yunreal/voxel/voxel_types.hpp"

#include <span>

namespace yr::voxel {

struct SeamReport {
    u64 triangles = 0;
    u64 vertices = 0;               ///< welded
    u64 open_edges = 0;             ///< used by one triangle
    u64 nonmanifold_edges = 0;      ///< used by three or more
    u64 orientation_mismatches = 0; ///< used twice in the same direction
    u64 region_boundary_edges = 0;  ///< skipped (cut by the region box)
    u64 degenerate_triangles = 0;   ///< two welded corners equal
};

[[nodiscard]] SeamReport check_seams(std::span<const VoxelMesh* const> meshes, const std::array<f32, 6>* region = nullptr);

} // namespace yr::voxel

#pragma once

// Item 213: physics copy of a chunk mesh. Collision needs neither normals nor the render density, so
// the triangles are simplified (meshoptimizer) within an absolute error; the open chunk border is
// locked, so neighbouring chunk colliders keep meeting edge to edge.

#include "yunreal/voxel/voxel_types.hpp"

#include <array>
#include <vector>

namespace yr::voxel {

struct ColliderMesh {
    std::vector<std::array<f32, 3>> positions;
    std::vector<u32> indices; ///< triangle list
};

/// `max_error_m` = 0: the plain positions / indices (no simplification).
[[nodiscard]] ColliderMesh collider_mesh(const VoxelMesh& mesh, f32 max_error_m);

} // namespace yr::voxel

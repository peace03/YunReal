#pragma once

// Item 213: chunk LOD selection. Coarsest-LOD root chunks cover a box around the camera (x/z within
// view_distance_m, y within the volume range); a chunk splits into its 8 children while the camera is
// closer to its box than split_factor x its size. A 2:1 balance pass splits any leaf two or more
// LODs coarser than a face neighbor, so transition cells only ever bridge one LOD step.

#include "yunreal/voxel/voxel_types.hpp"

#include <vector>

namespace yr::voxel {

struct LodSettings {
    u32 lod_count = 3; ///< 1..kMaxLods
    f32 voxel_size_m = 0.5f;
    f32 view_distance_m = 160.0f;
    f32 split_factor = 1.5f;
    f32 min_y_m = -64.0f;
    f32 max_y_m = 64.0f;
};

struct LeafSet {
    std::vector<ChunkKey> leaves;
    std::vector<u8> masks; ///< transition faces per leaf (TransitionFace bits)
    u32 balance_splits = 0;
    std::array<f32, 6> region{}; ///< world box covered by the roots (min xyz, max xyz)
};

[[nodiscard]] LeafSet select_leaves(const LodSettings& settings, const std::array<f32, 3>& camera);

/// Transition masks of `leaves` (a face gets a bit when the leaf covering the point just across it is
/// exactly one LOD coarser).
[[nodiscard]] std::vector<u8> transition_masks(const std::vector<ChunkKey>& leaves);

} // namespace yr::voxel

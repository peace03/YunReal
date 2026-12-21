#pragma once

// Item 213: Transvoxel chunk mesher (Lengyel 2010): Marching Cubes regular cells from the
// Transvoxel tables plus transition cells on the faces that border a chunk one LOD coarser.
//
// Vertices are interpolated from the lower to the higher world grid point of each edge, so a seam
// vertex has the same bits in every chunk and LOD that produces it. With transition_width 0 the
// transition cells lie in the chunk face (zero thickness): the fine face curve, the coarse face curve
// and the triangles between them close the seam whatever the neighbor layout. A positive width
// shrinks the regular cells along transition faces (the paper's layout). It moves a vertex on a
// face shared with a same-LOD chunk on one side only, so 0 is the default; the test layouts close
// with both widths (docs/experiments/phase_e3/LOG.md).

#include "yunreal/voxel/voxel_types.hpp"

namespace yr::voxel {

struct MeshOptions {
    f32 voxel_size_m = 0.5f;
    f32 transition_width = 0.0f; ///< share of a cell (0..0.5)
};

[[nodiscard]] VoxelMesh mesh_chunk(const ChunkData& data, const ChunkKey& key, u8 transition_mask,
                                   const MeshOptions& options);

} // namespace yr::voxel

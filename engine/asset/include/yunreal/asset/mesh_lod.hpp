#pragma once

#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <vector>

namespace yr::asset {

inline constexpr u32 kMeshLodCount = 3; ///< LOD0 (source), LOD1 (middle), LOD2 (far)

struct LodRange {
    u32 first_index = 0;
    u32 index_count = 0;
};

using LodRanges = std::array<LodRange, kMeshLodCount>;

/// Simplified index ranges of a MeshAsset. They reuse its vertex buffer: the GPU index buffer is
/// `mesh.indices` followed by `indices`, and every range addresses that concatenation.
struct MeshLods {
    std::vector<u32> indices;     ///< LOD1 / LOD2 indices only
    std::vector<LodRanges> parts; ///< one per submesh (one for a mesh without submeshes); empty = no LODs
};

struct MeshLodDesc {
    u32 min_triangles = 2000; ///< smaller meshes keep LOD0 only
    std::array<f32, 2> target_ratio{0.5f, 0.2f};
    std::array<f32, 2> target_error{0.01f, 0.05f}; ///< relative to the mesh extents (meshopt)
};

/// meshoptimizer simplification of every submesh range. A level that cannot drop at least 10% of
/// the previous one reuses it, so ranges are always drawable.
[[nodiscard]] MeshLods generate_mesh_lods(const MeshAsset& mesh, const MeshLodDesc& desc = {});

/// Whole-mesh LOD0 indices reduced to about `max_triangles` (Phase G4-c software ray scene): error-bounded
/// simplification first, topology-breaking clustering when that stops short. Unchanged when small enough
/// or when an index is out of range.
[[nodiscard]] std::vector<u32> simplify_indices(const MeshAsset& mesh, u32 max_triangles);

} // namespace yr::asset

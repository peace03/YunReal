#pragma once

// Skin topology helpers shared by rig QA (rig_qa.cpp) and skin weight edits (skin_weight_edit.cpp):
// bind-space joint positions, bone axes, branch (subtree) masks, welded mesh adjacency and the
// four-influence weight packing.

#include "yunreal/animation/rig_qa.hpp"

#include <array>
#include <span>
#include <utility>
#include <vector>

namespace yr::animation::rig_detail {

struct RigTopology {
    usize joint_count = 0;
    std::vector<i32> parent;
    std::vector<std::vector<u32>> children;
    std::vector<Vec3> bind_pos;   ///< joint origin, bind (model) space
    std::vector<Vec3> axis;       ///< unit bone direction (towards the main child; leaves: from the parent)
    std::vector<f32> length;      ///< bone length along `axis` (leaves: half the incoming bone)
    f32 model_height = 0.0f;      ///< largest extent of the mesh bounds
};

/// Validates the skin (1..kMaxRigJoints joints, parents in range and acyclic, finite invertible
/// inverse binds) and the mesh (sizes, limits, index / joint ranges, finite non-negative weights).
[[nodiscard]] Result<RigTopology> build_topology(std::span<const JointDesc> joints, std::span<const Mat4> inverse_bind,
                                                 const SkinnedMeshData& mesh);

/// mask[b] = 1 for b in the subtree of j (j included).
[[nodiscard]] std::vector<u8> subtree_mask(const RigTopology& topo, u32 j);

/// Influence with the largest weight (first on ties).
[[nodiscard]] u32 dominant_bone(const SkinnedMeshData& mesh, usize v) noexcept;

/// Sum of the weights on bones with mask[b] != 0.
[[nodiscard]] f32 masked_weight(const SkinnedMeshData& mesh, usize v, std::span<const u8> mask) noexcept;

/// Median distance of the vertices a bone dominates to its axis segment (0 when it dominates none).
[[nodiscard]] std::vector<f32> bone_radii(const RigTopology& topo, const SkinnedMeshData& mesh);

/// Parent-dominated vertices closer than this to joint j belong to j's joint region.
[[nodiscard]] f32 auto_near_radius(const RigTopology& topo, std::span<const f32> radii, u32 j, f32 scale) noexcept;

/// True when vertex v must not follow joint j: less than half of its weight is on j's subtree and
/// its largest other influence is not j's parent, or is the parent but farther than near_radius
/// from j (parent-owned vertices near the joint belong to the joint region).
[[nodiscard]] bool is_foreign(const RigTopology& topo, const SkinnedMeshData& mesh, usize v, std::span<const u8> subtree,
                              u32 j, f32 near_radius) noexcept;

/// Influence with the largest weight among the bones outside `mask` (joint_count when none).
[[nodiscard]] u32 rest_dominant(const SkinnedMeshData& mesh, usize v, std::span<const u8> mask) noexcept;

/// Two unit axes perpendicular to `axis`.
[[nodiscard]] std::pair<Vec3, Vec3> perpendicular_axes(const Vec3& axis) noexcept;

/// Vertex neighbours over the triangle edges; vertices at the same position are welded (they
/// share neighbours). Also the mean incident edge length and the vertex area (1/3 of incident
/// triangles) per vertex.
struct MeshAdjacency {
    std::vector<u32> offsets;   ///< size n + 1
    std::vector<u32> neighbors;
    std::vector<f32> mean_edge;
    std::vector<f32> area;
};
[[nodiscard]] MeshAdjacency build_adjacency(std::span<const Vec3> positions, std::span<const u32> indices);

/// Sparse weights of one vertex.
using WeightList = std::vector<std::pair<u32, f32>>;
[[nodiscard]] WeightList weights_of(const SkinnedMeshData& mesh, usize v);
/// Keeps the four largest positive weights, divides them by their sum and writes them back
/// (unused slots: joint 0, weight 0). Lists whose sum is not above 1e-6 leave the vertex unchanged.
void store_weights(SkinnedMeshData& mesh, usize v, WeightList list);

} // namespace yr::animation::rig_detail

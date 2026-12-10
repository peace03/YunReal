#pragma once

#include "yunreal/animation/auto_rig.hpp"
#include "yunreal/animation/gltf_rig.hpp"

#include <string>
#include <vector>

namespace yr::animation {

/// Bones x solid voxels (geodesic distance fields) and bones x vertices: both checked before work.
inline constexpr usize kMaxBindDistanceEntries = usize{1} << 26;

/// One bone segment per joint (palette order): vertices bind to the bones nearest to them.
struct BindBone {
    Vec3 head{0.0f};
    Vec3 tail{0.0f};
    i32 parent = -1; ///< bone index; when any bone has a parent, only the dominant bone's parent and
                     ///< children share a vertex, fading out at (thickness_a + thickness_b) from their joint
};

struct SkinBindOptions {
    std::string method = "geodesic"; ///< "geodesic" (interior voxel paths) | "euclidean" (straight-line baseline)
    u32 voxel_resolution = 128;
    /// Blend radius as a share of the mesh height: bones within d_min + R of a vertex share it with
    /// weight (1 - (d - d_min) / R)^2 before the top-4 cut and the division by the sum.
    f32 blend_ratio = 0.025f;
};

struct SkinBindStats {
    std::string method;
    f32 voxel_size = 0.0f;
    u32 solid_voxels = 0;
    u32 bones = 0;
    u32 fallback_vertices = 0; ///< geodesic: vertices with no solid voxel within 2 cells (Euclidean used)
    f32 blend_radius = 0.0f;
};

/// Linear blend skinning weights for a static mesh (bind pose = the mesh as given): per vertex the
/// distance to every bone segment, measured through the mesh interior (26-neighbour Dijkstra over
/// solid voxels, sampled trilinearly at the vertex; the straight distance when that line stays
/// inside the solid) or straight (baseline), minus the interior distance (body radius) at the
/// bone point nearest to the vertex. At most four
/// influences; weights are finite, >= 0 and divided by their sum (the normalize_skin_weights rule).
[[nodiscard]] Result<SkinnedMeshData> bind_skin(std::span<const Vec3> positions, std::span<const Vec3> normals,
                                                std::span<const u32> indices, std::span<const BindBone> bones,
                                                const SkinBindOptions& options = {}, SkinBindStats* stats = nullptr);

/// Bone segments of an auto rig result (joint -> bone tail).
[[nodiscard]] std::vector<BindBone> bind_bones(const AutoRigResult& rig);

} // namespace yr::animation

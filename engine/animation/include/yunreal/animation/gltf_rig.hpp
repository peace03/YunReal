#pragma once

#include "yunreal/animation/animation_system.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace yr::animation {

/// Bind-space vertices of the glTF primitives skinned by one skin (merged, one index list).
/// `joints` index the skin's joint list, which is also the SkeletonDesc / palette order.
struct SkinnedMeshData {
    std::string name;
    std::vector<Vec3> positions;
    std::vector<Vec3> normals;
    std::vector<std::array<u32, 4>> joints;
    std::vector<Vec4> weights; ///< divided by their sum; NaN, negative or all-zero rejects the file
    std::vector<u32> indices;
    std::vector<Vec2> uvs;     ///< TEXCOORD_0, empty when a primitive has none (Phase J-2b)
};

/// glTF skin + its animations, converted to the ozz-facing descriptors of this module.
struct GltfRig {
    std::string source_path;
    GltfSkinDesc skin;                   ///< skin joint order; parents remapped into the skin
    std::vector<ClipDesc> clips;         ///< one per glTF animation, tracks in skin joint order
    std::vector<SkinnedMeshData> meshes; ///< meshes of nodes that use this skin
    u32 ignored_channels = 0;            ///< channels on non-joint nodes, morph weights
};

struct GltfRigOptions {
    u32 skin_index = 0;
    bool load_meshes = true;
};

/// Reads a .gltf / .glb skin (joint hierarchy, inverse bind matrices), its TRS animations (LINEAR,
/// STEP, CUBICSPLINE values) and the skinned meshes. Ancestors of the skin root that are not joints
/// are folded into the root joint (bind pose and keys).
[[nodiscard]] Result<GltfRig> load_gltf_rig(const std::string& path, const GltfRigOptions& options = {});

/// Joint names in skeleton order (helper for name lookups).
[[nodiscard]] std::vector<std::string> joint_names(std::span<const JointDesc> joints);

/// Index of `name` in `joints`, or -1.
[[nodiscard]] i32 find_joint(std::span<const JointDesc> joints, std::string_view name) noexcept;

/// CPU reference linear blend skinning: out_positions[i] = sum_k w_k * (palette[j_k] * p_i).
/// Normals use the same blend of the palette's upper 3x3 and are renormalized. Joint indices past
/// the palette are rejected.
[[nodiscard]] Result<void> skin_vertices_lbs(std::span<const Mat4> palette,
                                             const SkinnedMeshData& mesh,
                                             std::vector<Vec3>& out_positions,
                                             std::vector<Vec3>* out_normals = nullptr);

} // namespace yr::animation

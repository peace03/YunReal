#pragma once

#include "yunreal/animation/animation_system.hpp"
#include "yunreal/animation/skin_weight_edit.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace yr::animation {

/// Voxel limits of auto rigging and skin binding: `voxel_resolution` cells span the largest mesh
/// extent; the padded grid may hold at most kMaxRigVoxelCells cells (checked before allocation).
inline constexpr u32 kMinRigVoxelResolution = 32;
inline constexpr u32 kMaxRigVoxelResolution = 256;
inline constexpr usize kMaxRigVoxelCells = usize{1} << 24;

/// Humanoid bone roles (= joint names, skeleton order, the P2 walker convention). Y up, the
/// character faces +Z, its left is +X. Positions (rest = translations only, identity rotations):
///  pelvis      root, midpoint of the two hips raised by 0.017 H
///  spine       pelvis + 0.25 (neck - pelvis), on the torso's front-back centre at that height
///  chest       pelvis + 0.60 (neck - pelvis), likewise
///  neck        base of the neck: narrowest neck point (centre line above the shoulders) lowered
///              by 0.3 x its radius
///  head        skull base: narrowest neck point raised by 1.0 x its radius (tail = top of the head)
///  thigh_*     hip joint: crotch height + 0.058 H, on the upper thigh centre line
///  shin_*      knee: leg centre line half way (in height) between hip and ankle
///  foot_*      ankle: leg centre line where the foot's front-back extent ends
///  toe_*       ball of the foot: 70% from the ankle to the toe tip, 0.45 of the ankle height
///  upperarm_*  shoulder joint: upper arm line extended to 0.0125 H outside the chest half width
///              (chest half width measured at 0.7 H)
///  forearm_*   elbow: 41% of the arm centre line from the shoulder to the finger tip
///  hand_*      wrist: 74.5% of the same line (bone tail = finger tip)
inline constexpr std::array<std::string_view, 19> kHumanoidRoles{
    "pelvis", "spine", "chest", "neck", "head", "thigh_l", "shin_l", "foot_l", "toe_l", "thigh_r",
    "shin_r", "foot_r", "toe_r", "upperarm_l", "forearm_l", "hand_l", "upperarm_r", "forearm_r", "hand_r"};
inline constexpr std::array<i32, 19> kHumanoidParents{-1, 0, 1, 2, 3, 0, 5, 6, 7, 0, 9, 10, 11, 2, 13, 14, 2, 16, 17};

/// A known joint position (model space) that replaces the estimate of `role`; derived joints
/// (pelvis, knee, toe, elbow, wrist, spine, chest) are computed from the overridden ones.
struct RigLandmark {
    std::string role;
    std::array<f32, 3> position{0.0f, 0.0f, 0.0f};
};

struct AutoRigOptions {
    u32 voxel_resolution = 128;
    std::vector<RigLandmark> landmarks;
    std::optional<std::array<f32, 3>> forward; ///< facing direction; empty = from the feet (toes point forward)
};

struct AutoRigResult {
    std::vector<JointDesc> joints;     ///< kHumanoidRoles order, parents kHumanoidParents
    std::vector<Mat4> inverse_bind;    ///< inverse of the rest model matrix (a translation)
    std::vector<Vec3> positions;       ///< joint origins, model space
    std::vector<Vec3> bone_tails;      ///< bone segment end per joint (main child or tip)
    std::array<f32, 3> lateral{1.0f, 0.0f, 0.0f}; ///< symmetry plane normal (towards the left)
    f32 symmetry_offset = 0.0f;        ///< plane: dot(p, lateral) = offset
    f32 symmetry_score = 0.0f;         ///< share of voxels whose mirror image is solid
    std::array<f32, 3> forward{0.0f, 0.0f, 1.0f};
    f32 height = 0.0f;
    f32 voxel_size = 0.0f;
    u32 solid_voxels = 0;
    std::vector<std::string> landmarks_applied;
    std::vector<std::string> notes;
};

/// Humanoid skeleton from a static T / A pose mesh (Y up, feet on the lowest point): voxelizes the
/// mesh, finds the symmetry plane (PCA lateral axis + mirror match) and the five extremities by
/// geodesic farthest-point growth from the torso core, traces distance-weighted centre lines to
/// them and places the role joints on those lines (see kHumanoidRoles).
[[nodiscard]] Result<AutoRigResult> auto_rig_humanoid(std::span<const Vec3> positions, std::span<const u32> indices,
                                                      const AutoRigOptions& options = {});

/// Static triangle mesh of a glTF file: every mesh primitive of the default scene, in world space
/// (node transforms applied), merged into one index list. Vertex order follows the file.
struct StaticMeshData {
    std::vector<Vec3> positions;
    std::vector<Vec3> normals;
    std::vector<u32> indices;
};
[[nodiscard]] Result<StaticMeshData> load_gltf_static_mesh(const std::string& path);

/// Copies `clip` (made for `source`) onto `target` by joint name. Rotations are retargeted in
/// model space so each target bone follows its source bone: local' = A_p^-1 * L * A_j, where A_j
/// turns the target rest bone direction onto the source one (identity when `align_rest` is off).
/// The root translation is scaled by the ratio of the root rest heights. Target joints without a
/// source keep their rest pose.
[[nodiscard]] Result<ClipDesc> retarget_clip_by_name(std::span<const JointDesc> source, const ClipDesc& clip,
                                                     std::span<const JointDesc> target, bool align_rest = true);

} // namespace yr::animation

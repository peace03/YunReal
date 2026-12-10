#pragma once

#include "yunreal/animation/animation_system.hpp"
#include "yunreal/animation/gltf_rig.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <string>
#include <vector>

namespace yr::animation {

/// One skin + one skinned mesh (+ optional clips) to write as glTF 2.0: joint nodes with their
/// rest TRS, a skin with inverseBindMatrices, a mesh with POSITION / NORMAL / JOINTS_0 (u16) /
/// WEIGHTS_0 (float) / indices (u32), and LINEAR animations of the non-empty clip channels.
/// load_gltf_rig reads the result back unchanged (joint order = skin order = palette order).
struct GltfRigExport {
    std::string name = "rig";
    std::vector<JointDesc> joints;   ///< parent indices into this list; rest TRS is the node TRS
    std::vector<Mat4> inverse_bind;  ///< empty = inverse of the rest model matrices
    SkinnedMeshData mesh;
    std::vector<ClipDesc> clips;     ///< tracks in joint order, key times strictly increasing
    std::array<f32, 4> base_color{0.78f, 0.62f, 0.48f, 1.0f};
    std::string generator = "YunReal gltf_rig_export";
};

/// Encodes `rig` as .glb bytes (`binary`) or as a .gltf JSON document with one embedded base64
/// buffer. Validates sizes (kMaxRigJoints, kMaxRigVertices, kMaxRigTriangles), index and joint
/// ranges, finite values and clip key order first.
[[nodiscard]] Result<std::string> encode_gltf_rig(const GltfRigExport& rig, bool binary);

/// encode_gltf_rig + write: `.glb` writes binary, anything else the embedded .gltf form.
[[nodiscard]] Result<void> write_gltf_rig(const std::string& path, const GltfRigExport& rig);

} // namespace yr::animation

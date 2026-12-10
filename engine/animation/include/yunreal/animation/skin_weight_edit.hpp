#pragma once

#include "yunreal/animation/animation_system.hpp"
#include "yunreal/animation/gltf_rig.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace yr::animation {

/// Skin rig limits shared by rig QA, weight edits, auto rigging and binding (checked before any
/// per-vertex or per-joint allocation).
inline constexpr usize kMaxRigJoints = 1024;
inline constexpr usize kMaxRigVertices = usize{1} << 20;
inline constexpr usize kMaxRigTriangles = usize{1} << 21;
inline constexpr usize kMaxWeightEditOps = 64;
inline constexpr usize kMaxWeightEditVertices = 65536; ///< `vertices` of one smooth op
inline constexpr u32 kMaxWeightEditPasses = 16;

/// One skin weight edit (aggregate: serialized as-is by the MCP tools). `op` selects the fields:
///  - "smooth": `vertices` (indices) or `center` + `radius` (m) select vertices; each of `passes`
///    Jacobi passes replaces a selected vertex's weights by the mean of its mesh neighbours'
///    (vertices welded by position count as one). Removes weight spikes.
///  - "isolate" (branch isolation): removes the weights of `bone`'s subtree from every vertex
///    foreign to that branch: less than half of its weight on the subtree and its largest other
///    influence not the bone's parent, or the parent but farther than `near_radius` (m, 0 =
///    automatic, the rig QA value) from the bone's joint. Stops a bending limb dragging other
///    branches along.
///  - "falloff" (attenuation curve): for vertices blended between `bone`'s subtree and its parent
///    only (0 < subtree weight < 1) near the bone axis, rewrites the subtree share as
///    smoothstep(-width/2, width/2, t), t = distance along the bone axis past the joint (m).
///    `width` 0 = automatic (2.5 bone radii). Narrows an over-wide blend (twist collapse).
/// Every op keeps at most four influences per vertex and renormalizes them (divide by the sum,
/// the normalize_skin_weights rule).
struct SkinWeightEditOp {
    std::string op;
    std::string bone;
    std::vector<u32> vertices;
    std::optional<std::array<f32, 3>> center;
    f32 radius = 0.0f;
    u32 passes = 3;
    f32 near_radius = 0.0f;
    f32 width = 0.0f;
};

/// Applies the edits in order to `mesh` (bind space). `joints` / `inverse_bind` describe the skin
/// (inverse_bind empty = rest pose from the joint TRS). The first invalid edit fails the call.
[[nodiscard]] Result<SkinnedMeshData> apply_skin_weight_edits(std::span<const JointDesc> joints,
                                                              std::span<const Mat4> inverse_bind,
                                                              SkinnedMeshData mesh,
                                                              std::span<const SkinWeightEditOp> ops);

} // namespace yr::animation

#pragma once

// Item 211 (Phase E1): skinned mesh LODs that respect bone weights. A position-only simplifier
// sees the bind pose, so it happily collapses edges across a joint crease whose two sides move
// apart once the limb bends. Here every vertex carries its displacement in a few reference poses
// (deform layer, LBS) as meshoptimizer attributes: a collapse is as expensive as the geometric
// error it would cause in those poses. Same vertex buffer, only the index ranges change.

#include "yunreal/animation/character_rig.hpp"
#include "yunreal/animation/gltf_rig.hpp"
#include "yunreal/core/result.hpp"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace yr::animation {

struct SkinnedLodDesc {
    std::array<f32, 2> ratios{0.3f, 0.1f}; ///< LOD1 / LOD2 triangle share (the runtime's URO LODs)
    f32 pose_weight = 1.0f;                ///< displacement attributes, in mesh-extent units
    f32 normal_weight = 0.5f;
};

struct SkinnedLods {
    std::array<std::vector<u32>, 2> indices; ///< LOD1, LOD2 (vertex-cache ordered)
    std::array<f32, 2> meshopt_error{0.0f, 0.0f};
    u32 poses = 0;                             ///< reference poses used (<= 9)
};

/// `poses`: clips sampled at t = 0 (e.g. the conditioner's qa_* poses); at most 9 are used.
[[nodiscard]] Result<SkinnedLods> generate_skinned_lods(const CharacterRig& rig, const SkinnedMeshData& mesh,
                                                       std::span<const ClipDesc> poses, const SkinnedLodDesc& desc = {});

/// Conditioner report: position-only LODs (generate_mesh_lods with the runtime's settings) vs
/// skinned LODs, worst limb cross-section loss per extreme pose (max of forearm / upper arm / thigh
/// with the deform layer) and its increase over LOD0.
struct SkinnedLodPose {
    std::string pose;
    f64 loss_lod0 = 0.0;
    std::array<f64, 2> loss_position_only{0.0, 0.0}; ///< LOD1, LOD2
    std::array<f64, 2> loss_skinned{0.0, 0.0};
    std::array<f64, 2> delta_position_only{0.0, 0.0}; ///< loss - loss_lod0
    std::array<f64, 2> delta_skinned{0.0, 0.0};
};

struct SkinnedLodReport {
    std::array<u32, 3> triangles_position_only{0, 0, 0};
    std::array<u32, 3> triangles_skinned{0, 0, 0};
    std::vector<SkinnedLodPose> poses;
    f64 max_delta_position_only = 0.0;
    f64 max_delta_skinned = 0.0;
    bool passed = true; ///< max_delta_skinned <= 0.05
    f64 ms = 0.0;
};

[[nodiscard]] Result<SkinnedLodReport> measure_skinned_lods(const CharacterRig& rig, const SkinnedMeshData& mesh,
                                                           std::span<const ClipDesc> poses, const SkinnedLodDesc& desc = {});

} // namespace yr::animation

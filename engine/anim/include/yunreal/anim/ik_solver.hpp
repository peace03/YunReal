#pragma once

// Phase G3-a (engine/anim): Model-space Two-Bone IK and Aim IK backed by ozz-animation v0.17
// IKTwoBoneJob (with NaN-safe softening) and IKAimJob.

#include "yunreal/anim/anim_asset.hpp"
#include "yunreal/anim/anim_types.hpp"
#include "yunreal/animation/animation_system.hpp"
#include "yunreal/core/result.hpp"

#include <span>
#include <vector>

namespace yr::anim {

struct TwoBoneIkRequest {
    std::string name;
    i32 start_joint = -1;
    i32 mid_joint = -1;
    i32 end_joint = -1;
    Vec3 target_model{0.0f};
    Vec3 pole_vector_model{0.0f, 0.0f, 1.0f};
    Vec3 mid_axis_local{0.0f, 0.0f, 1.0f};
    f32 soften = 0.97f;
    f32 twist_angle = 0.0f;
    f32 weight = 1.0f;
    bool enabled = true;
};

struct AimIkChainJoint {
    i32 joint = -1;
    f32 weight = 1.0f;
};

struct AimIkRequest {
    std::string name;
    std::vector<AimIkChainJoint> chain; ///< ordered parent -> child (e.g. spine_02, spine_03, neck, head)
    Vec3 target_model{0.0f, 1.5f, 2.0f};
    Vec3 forward_local{0.0f, 0.0f, 1.0f};
    Vec3 up_local{0.0f, 1.0f, 0.0f};
    Vec3 offset_local{0.0f};
    Vec3 pole_vector_model{0.0f, 1.0f, 0.0f};
    f32 twist_angle = 0.0f;
    f32 weight = 1.0f;
    bool enabled = true;
};

/// Solves a model-space two-bone IK constraint via ozz::animation::IKTwoBoneJob, updates local
/// rotations in `io_local`, and recomputes `io_model` via ozz LocalToModelJob.
[[nodiscard]] Result<IkSolveStatus> solve_ozz_two_bone_ik(const AnimLibrary& library,
                                                          const TwoBoneIkRequest& req,
                                                          std::span<animation::JointPose> io_local,
                                                          std::span<Mat4> io_model);

/// Solves a model-space multi-joint aim IK chain via ozz::animation::IKAimJob, updating `io_local`
/// and `io_model` incrementally so child joints aim from the updated parent orientation.
[[nodiscard]] Result<IkSolveStatus> solve_ozz_aim_ik(const AnimLibrary& library,
                                                     const AimIkRequest& req,
                                                     std::span<animation::JointPose> io_local,
                                                     std::span<Mat4> io_model);

} // namespace yr::anim

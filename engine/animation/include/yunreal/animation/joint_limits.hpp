#pragma once

// Phase J-2b: anatomical range-of-motion clamp of the animation joints. Each joint rotation since the
// bind pose is split into swing and twist about its bone; both are limited (hinges by the bend angle
// between the two bones). Off unless AnimatorInput::joint_limits is set.

#include "yunreal/animation/character_rig.hpp"

#include <span>
#include <vector>

namespace yr::animation {

struct JointLimit {
    u32 joint = 0;
    Vec3 axis{0.0f, 1.0f, 0.0f};  ///< bone direction, joint rest frame
    Vec3 upper{0.0f, 1.0f, 0.0f}; ///< parent bone direction, joint rest frame (hinges)
    bool hinge = false;
    f32 swing = 0.0f;             ///< rad; hinge: largest angle between the two bones
    f32 twist = 0.0f;             ///< rad, both ways
};

/// Limits for the engine humanoid joints this rig has (AAOS ranges, measured from the A-pose bind).
[[nodiscard]] std::vector<JointLimit> default_joint_limits(const CharacterRig& rig);

/// Clamps local rotations in place; returns how many joints were past a limit.
u32 apply_joint_limits(const CharacterRig& rig, std::span<const JointLimit> limits, std::span<JointPose> local) noexcept;

} // namespace yr::animation

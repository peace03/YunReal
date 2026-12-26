#pragma once

// Phase J-2: humanoid clip retargeting between bodies of different proportions (e.g. two MHR bodies,
// or the MPFB android and an MHR body). Works on rest poses with any local axes:
//  - each mapped joint takes the source joint's model-space rotation away from its rest pose; upper
//    arms, forearms, thighs and calves are first turned onto the source's rest direction, so an A-pose
//    clip plays on a T-pose rig. Spine, neck, hands and feet keep the target's own rest shape.
//  - root and pelvis travel and the ankle paths are scaled by the leg length ratio
//  - two-bone IK puts the ankles on the scaled paths, so a planted foot stays planted
// The result is an ordinary ClipDesc for the ozz path; its report is measured on ozz samples.

#include "yunreal/animation/animation_system.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <span>
#include <string>
#include <vector>

namespace yr::animation {

struct ClipRetargetOptions {
    /// {source joint, target joint} pairs for sources with other names; the rest map by equal names.
    std::vector<std::array<std::string, 2>> joint_map;
    bool plant_feet = true; ///< ankle IK (off = rotations only)
    f32 fps = 30.0f;        ///< output keys per second
};

struct ClipRetargetReport {
    std::string clip;
    u32 mapped_joints = 0;
    f32 leg_ratio = 1.0f;             ///< target / source leg length
    f64 max_ankle_error_m = 0.0;      ///< ozz-sampled ankle to its scaled source path
    f64 max_arm_angle_error_deg = 0.0; ///< upper arm and forearm direction, target against source
    f64 source_foot_slide_m = 0.0;    ///< motion QA slide of planted feet
    f64 target_foot_slide_m = 0.0;
};

struct RetargetedClip {
    ClipDesc clip;
    ClipRetargetReport report;
};

/// `target` needs the engine humanoid names (Root, pelvis, thigh_l, ...); the source needs pelvis, thighs,
/// calves and feet after `joint_map`. A source without a Root joint moves the pelvis only.
[[nodiscard]] Result<RetargetedClip> retarget_humanoid_clip(std::span<const JointDesc> source, const ClipDesc& clip,
                                                            std::span<const JointDesc> target,
                                                            const ClipRetargetOptions& options = {});

} // namespace yr::animation

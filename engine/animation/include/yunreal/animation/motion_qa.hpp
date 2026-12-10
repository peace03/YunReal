#pragma once

#include "yunreal/animation/animation_system.hpp"
#include "yunreal/animation/clip_edit.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace yr::animation {

/// Motion QA input limits, also enforced by sample_motion before it builds ozz data or allocates:
/// joints match the skeleton rule, frames cover 600 s at 240 fps, joint-frames bound the sample
/// memory and clip keys match the clip edit limit.
inline constexpr usize kMaxMotionJoints = 1024;
inline constexpr u32 kMaxMotionFrames = 144'001;
inline constexpr usize kMaxMotionJointFrames = usize{1} << 22;
inline constexpr usize kMaxMotionOptionList = 256; ///< feet, impacts, ignore_joints
inline constexpr usize kMaxMotionClipKeys = kMaxEditClipKeys; ///< keys over every channel of the sampled clip

/// Uniformly sampled poses of one clip (frame-major arrays: [frame * joint_count + joint]).
struct MotionSamples {
    f32 fps = 30.0f;
    u32 frame_count = 0;
    std::vector<std::string> joint_names;
    std::vector<i32> parents;
    std::vector<Quat> local_rotations; ///< parent space
    std::vector<Vec3> model_positions; ///< joint origins, model space (Y up)
    std::vector<Quat> model_rotations;
};

/// Samples `clip` with ozz (SamplingJob + LocalToModelJob) at `fps` from 0 to the clip end.
/// Input over the limits above is rejected before any ozz skeleton or animation is built.
[[nodiscard]] Result<MotionSamples> sample_motion(std::span<const JointDesc> skeleton, const ClipDesc& clip, f32 fps);

/// Contact points of one foot (e.g. ankle and toe joints).
struct MotionFoot {
    std::string name;
    std::vector<std::string> joints;
};

/// Intended hit: spans overlapping [time - radius, time + radius] are exempt.
struct MotionImpact {
    f32 time_sec = 0.0f;
    f32 radius_sec = 0.1f;
    std::string label;
};

struct MotionQaOptions {
    std::vector<MotionFoot> feet; ///< empty = auto (joints named foot/ankle/toe/ball with a side)
    std::vector<MotionImpact> impacts;
    std::vector<std::string> ignore_joints;
    std::string balance_joint;          ///< drift patch joint; empty = auto (upper-body child of the root)
    std::optional<f32> ground_height;   ///< empty = lowest contact point over the clip
    f32 contact_height_m = 0.03f;       ///< above the point's own lowest height
    f32 contact_guard_sec = 0.05f;      ///< popping / jerk ignore frames this close to touchdown / lift-off
    f32 popping_accel_limit = 250.0f;   ///< rad/s^2, local rotation angular acceleration
    f32 jerk_limit = 2500.0f;           ///< m/s^3, joint model-space position
    f32 slide_speed_mps = 0.2f;         ///< planted contact point horizontal speed
    f32 slide_min_dist_m = 0.03f;       ///< horizontal travel of one slide span
    f32 support_margin_m = 0.08f;       ///< COM may leave the support polygon by this much
    f32 foot_half_width_m = 0.05f;      ///< each contact point is a square of this half size
    f32 drift_min_sec = 0.1f;
    bool check_popping = true;
    bool check_jerk = true;
    bool check_slide = true;
    bool check_drift = true;
};

struct MotionSpan {
    std::string kind;   ///< "popping" | "jerk" | "foot_slide" | "com_drift"
    std::string target; ///< joint or foot name
    u32 frame_begin = 0;
    u32 frame_end = 0;  ///< inclusive
    f32 t0 = 0.0f;
    f32 t1 = 0.0f;
    f64 peak = 0.0;     ///< rad/s^2, m/s^3, slide travel m, drift distance m
    f64 limit = 0.0;
    bool exempt = false;
    std::string exempt_reason;
};

struct MotionFootStats {
    std::string name;
    f32 contact_ratio = 0.0f;
    u32 contact_spans = 0;
};

struct MotionQaReport {
    bool passed = true;
    u32 frame_count = 0;
    f32 fps = 0.0f;
    f32 ground_height = 0.0f;
    f64 max_angular_accel = 0.0; ///< over checked frames
    f64 max_jerk = 0.0;
    f64 max_slide_m = 0.0;
    f64 max_drift_m = 0.0;
    std::vector<MotionSpan> spans; ///< failures first (frame order), then exempt spans
    u32 exempt_count = 0;
    std::vector<MotionFootStats> feet;
    std::vector<std::string> notes;
    /// Edits that address the failures (ClipEditOp form: apply with apply_clip_edits).
    std::vector<ClipEditOp> suggested_edits;
};

/// Pure analysis of sampled motion: popping (angular acceleration spikes outside contact
/// transitions), jerk, foot slide (planted contact points moving) and centre-of-mass drift out of
/// the support polygon of the planted feet. Spans overlapping an impact window are exempt.
[[nodiscard]] Result<MotionQaReport> analyze_motion(const MotionSamples& samples, const MotionQaOptions& options);

} // namespace yr::animation

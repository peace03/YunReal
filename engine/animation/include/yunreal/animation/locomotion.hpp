#pragma once

// Item 202 (Phase D1-a): locomotion adjustments on top of a sampled pose. All functions are pure
// math on model-space data (no allocation): two-bone IK (analytic, default) and FABRIK
// (comparison), stride warping, orientation warping, distance matching, time warping toward an
// event marker, and the URO (update rate optimization) / animation LOD policy.

#include "yunreal/core/types.hpp"

#include <span>

namespace yr::animation {

/// Joint positions of a two-bone chain (hip -> knee -> ankle) in model space.
struct TwoBoneChain {
    Vec3 root{0.0f};
    Vec3 mid{0.0f};
    Vec3 end{0.0f};
};

struct TwoBoneIkResult {
    Quat root_delta{1.0f, 0.0f, 0.0f, 0.0f}; ///< model-space rotation to pre-multiply onto the root joint
    Quat mid_delta{1.0f, 0.0f, 0.0f, 0.0f};  ///< model-space rotation for the mid joint (after root_delta)
    Vec3 mid{0.0f};
    Vec3 end{0.0f};
    f32 error_m = 0.0f;                      ///< |end - target| after solving
    bool reached = true;
};

/// Analytic two-bone IK: keeps both bone lengths, bends in the plane of the current chain
/// (falls back to `pole` when the chain is straight), clamps the reach to `max_extension` of
/// the full length (soft knee lock avoidance).
[[nodiscard]] TwoBoneIkResult solve_two_bone_ik(const TwoBoneChain& chain, const Vec3& target, const Vec3& pole,
                                                f32 max_extension = 0.999f) noexcept;

/// FABRIK (forward and backward reaching) on the same three-point chain, `iterations` passes,
/// with a pole pull on the middle point each pass. Returns the same deltas as the analytic solver.
[[nodiscard]] TwoBoneIkResult solve_fabrik(const TwoBoneChain& chain, const Vec3& target, const Vec3& pole,
                                           u32 iterations = 8, f32 tolerance_m = 1e-4f) noexcept;

/// Stride warping: the clip plays at `rate` and the stride is scaled by `stride_scale` so that
/// clip_speed * rate * stride_scale == desired_speed. Rate first (clamped), stride takes the rest.
struct StrideWarp {
    f32 rate = 1.0f;
    f32 stride_scale = 1.0f;
};
[[nodiscard]] StrideWarp stride_warp(f32 desired_speed_mps, f32 clip_speed_mps, f32 min_rate = 0.85f,
                                     f32 max_rate = 1.2f, f32 min_stride = 0.6f, f32 max_stride = 1.4f) noexcept;

/// Orientation warping: the lower body yaws by `angle` toward the travel direction and the spine
/// chain counter-rotates so the chest keeps facing forward. Returns the per-joint yaw (rad) of
/// the pelvis (index 0) and of `spine_count` spine joints (distributed evenly).
struct OrientationWarp {
    f32 pelvis_yaw = 0.0f;
    f32 spine_yaw_each = 0.0f;
};
[[nodiscard]] OrientationWarp orientation_warp(f32 travel_angle_rad, u32 spine_count, f32 max_angle_rad = 1.0472f) noexcept;

/// Distance matching: the clip time at which the cumulative root distance (sampled at fps) equals
/// `distance_m` (clamped to the curve; monotone curves only).
[[nodiscard]] f32 distance_match_time(std::span<const f32> distance_m, f32 fps, f32 distance_target_m) noexcept;

/// Time warping: playback rate that brings the clip from `clip_time` to `event_time` exactly
/// when the gameplay moment arrives in `time_to_event` seconds (clamped to [min_rate, max_rate];
/// 1 once the event is passed or time_to_event <= 0).
[[nodiscard]] f32 time_warp_rate(f32 clip_time, f32 event_time, f32 time_to_event, f32 min_rate = 0.5f,
                                 f32 max_rate = 2.0f) noexcept;

/// URO / animation LOD: update interval (frames) from the character's projected screen height in
/// pixels, and what each level evaluates.
struct AnimLod {
    u32 interval = 1;      ///< evaluate every `interval` frames (1, 2, 4); others reuse the palette
    bool foot_ik = true;
    bool twist = true;
    bool warping = true;
};
struct AnimLodThresholds {
    f32 full_px = 300.0f;  ///< >= : every frame, everything on
    f32 half_px = 100.0f;  ///< >= : every 2nd frame, no foot IK
};
[[nodiscard]] AnimLod select_anim_lod(f32 screen_height_px, const AnimLodThresholds& t = {}) noexcept;
/// Projected height (pixels) of a `height_m` character at `distance_m` with a vertical FOV.
[[nodiscard]] f32 screen_height_px(f32 height_m, f32 distance_m, f32 fov_y_rad, u32 viewport_height) noexcept;

} // namespace yr::animation

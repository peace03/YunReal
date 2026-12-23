#pragma once

// Phase G3-a (engine/anim): Root motion sampling (Float3TrackSamplingJob / QuaternionTrackSamplingJob)
// and multi-layer blending via ozz::animation::MotionBlendingJob.

#include "yunreal/anim/anim_asset.hpp"
#include "yunreal/anim/anim_types.hpp"

#include <span>

namespace yr::anim {

struct RootMotionLayerInput {
    u32 clip_index = 0;
    f32 from_ratio = 0.0f; ///< unnormalized ratio before step
    f32 to_ratio = 0.0f;   ///< unnormalized ratio after step (may cross integer loop boundaries)
    f32 weight = 1.0f;
};

/// Samples a single clip's extracted root-motion delta between `from_ratio` and `to_ratio`
/// (handling forward/backward loop wrap-around cleanly via ozz TrackSamplingJob).
[[nodiscard]] RootMotionDelta sample_clip_root_motion(const AnimLibrary& library,
                                                      u32 clip_index,
                                                      f32 from_ratio,
                                                      f32 to_ratio) noexcept;

/// Samples and blends multiple active root-motion layers via ozz::animation::MotionBlendingJob.
[[nodiscard]] RootMotionDelta blend_root_motion(const AnimLibrary& library,
                                                std::span<const RootMotionLayerInput> layers) noexcept;

} // namespace yr::anim

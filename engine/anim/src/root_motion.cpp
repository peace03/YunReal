#include "yunreal/anim/root_motion.hpp"
#include "anim_internal.hpp"

#include <ozz/animation/runtime/motion_blending_job.h>
#include <ozz/animation/runtime/track_sampling_job.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace yr::anim {

namespace oa = ozz::animation;
namespace om = ozz::math;

namespace {

struct MotionPose {
    Vec3 pos{0.0f};
    Quat rot{1.0f, 0.0f, 0.0f, 0.0f};
};

[[nodiscard]] MotionPose sample_motion_pose(const BuiltClip& clip, f32 ratio) noexcept {
    MotionPose mp;
    const f32 r = std::clamp(ratio, 0.0f, 1.0f);
    if (clip.motion_pos) {
        om::Float3 p = om::Float3::zero();
        oa::Float3TrackSamplingJob job;
        job.track = clip.motion_pos.get();
        job.ratio = r;
        job.result = &p;
        if (job.Run()) mp.pos = Vec3(p.x, p.y, p.z);
    }
    if (clip.motion_rot) {
        om::Quaternion q = om::Quaternion::identity();
        oa::QuaternionTrackSamplingJob job;
        job.track = clip.motion_rot.get();
        job.ratio = r;
        job.result = &q;
        if (job.Run()) mp.rot = detail::normalize_quat_safe(Quat(q.w, q.x, q.y, q.z));
    }
    return mp;
}

/// Computes local-space delta from pose `a` to pose `b` so `a * delta == b`.
[[nodiscard]] RootMotionDelta diff_motion(const MotionPose& a, const MotionPose& b) noexcept {
    const Quat inv_a = glm::conjugate(a.rot);
    RootMotionDelta d;
    d.translation = inv_a * (b.pos - a.pos);
    d.rotation = detail::normalize_quat_safe(inv_a * b.rot);
    if (d.rotation.w < 0.0f) d.rotation = -d.rotation;
    return d;
}

[[nodiscard]] RootMotionDelta compose_motion(const RootMotionDelta& first, const RootMotionDelta& second) noexcept {
    RootMotionDelta out;
    out.translation = first.translation + first.rotation * second.translation;
    out.rotation = detail::normalize_quat_safe(first.rotation * second.rotation);
    if (out.rotation.w < 0.0f) out.rotation = -out.rotation;
    return out;
}

} // namespace

RootMotionDelta sample_clip_root_motion(const AnimLibrary& library,
                                        u32 clip_index,
                                        f32 from_ratio,
                                        f32 to_ratio) noexcept {
    const auto& lib = library.impl();
    if (clip_index >= lib.clips.size()) return {};
    const BuiltClip& clip = lib.clips[clip_index];
    if (!clip.info.has_root_motion || !std::isfinite(from_ratio) || !std::isfinite(to_ratio) ||
        from_ratio == to_ratio) {
        return {};
    }

    const i32 c0 = static_cast<i32>(std::floor(from_ratio));
    const i32 c1 = static_cast<i32>(std::floor(to_ratio));
    const f32 f0 = from_ratio - static_cast<f32>(c0);
    const f32 f1 = to_ratio - static_cast<f32>(c1);

    if (c0 == c1) {
        return diff_motion(sample_motion_pose(clip, f0), sample_motion_pose(clip, f1));
    }

    const MotionPose p_begin = sample_motion_pose(clip, 0.0f);
    const MotionPose p_end = sample_motion_pose(clip, 1.0f);

    if (to_ratio > from_ratio) {
        // Forward across one or more loop boundaries.
        RootMotionDelta acc = diff_motion(sample_motion_pose(clip, f0), p_end);
        const i32 full_loops = c1 - c0 - 1;
        if (full_loops > 0) {
            const RootMotionDelta loop_delta = diff_motion(p_begin, p_end);
            for (i32 i = 0; i < (std::min)(full_loops, 16); ++i) {
                acc = compose_motion(acc, loop_delta);
            }
        }
        return compose_motion(acc, diff_motion(p_begin, sample_motion_pose(clip, f1)));
    }

    // Backward across one or more loop boundaries.
    RootMotionDelta acc = diff_motion(sample_motion_pose(clip, f0), p_begin);
    const i32 full_loops = c0 - c1 - 1;
    if (full_loops > 0) {
        const RootMotionDelta rev_loop = diff_motion(p_end, p_begin);
        for (i32 i = 0; i < (std::min)(full_loops, 16); ++i) {
            acc = compose_motion(acc, rev_loop);
        }
    }
    return compose_motion(acc, diff_motion(p_end, sample_motion_pose(clip, f1)));
}

RootMotionDelta blend_root_motion(const AnimLibrary& library,
                                  std::span<const RootMotionLayerInput> layers) noexcept {
    if (layers.empty()) return {};

    constexpr usize kMaxLayers = 8;
    std::array<om::Transform, kMaxLayers> deltas{};
    std::array<oa::MotionBlendingJob::Layer, kMaxLayers> job_layers{};
    usize count = 0;

    for (const RootMotionLayerInput& in : layers) {
        if (count >= kMaxLayers) break;
        if (!(in.weight > 0.0f) || !std::isfinite(in.weight)) continue;
        const RootMotionDelta d = sample_clip_root_motion(library, in.clip_index, in.from_ratio, in.to_ratio);
        deltas[count].translation = {d.translation.x, d.translation.y, d.translation.z};
        deltas[count].rotation = {d.rotation.x, d.rotation.y, d.rotation.z, d.rotation.w};
        deltas[count].scale = {1.0f, 1.0f, 1.0f};
        job_layers[count].weight = in.weight;
        job_layers[count].delta = &deltas[count];
        ++count;
    }

    if (count == 0u) return {};

    om::Transform blended = om::Transform::identity();
    oa::MotionBlendingJob job;
    job.layers = {job_layers.data(), count};
    job.output = &blended;
    if (!job.Run()) return {};

    RootMotionDelta out;
    out.translation = Vec3(blended.translation.x, blended.translation.y, blended.translation.z);
    out.rotation = detail::normalize_quat_safe(Quat(blended.rotation.w, blended.rotation.x, blended.rotation.y,
                                                    blended.rotation.z));
    return out;
}

} // namespace yr::anim

#pragma once

#include "yunreal/animation/animation_system.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <span>
#include <string>
#include <string_view>

namespace yr::animation {

/// Edit limits: the input clip and every intermediate result stay within these (retime can
/// stretch a clip, and a window is resampled on the fps grid for every target joint).
inline constexpr f32 kMaxEditClipDurationSec = 600.0f;
inline constexpr usize kMaxEditClipKeys = usize{1} << 22; ///< keys over every channel

/// One keyframe edit of a ClipDesc (aggregate: serialized as-is by the MCP tools). `op` selects
/// the fields that apply; the others are ignored.
///  - "smooth": joint ("" = every joint), t0..t1, passes, fps. Resamples the window at `fps` and
///    runs `passes` [1 2 1]/4 filters on rotations and translations; keys at t0 and t1 stay fixed.
///  - "bridge": joint ("" = every joint), t0..t1, fps. Replaces the curve strictly inside the
///    window with a cubic Hermite curve through the values at t0 and t1 whose end slopes are the
///    one-frame differences just outside the window (bridge_sequence), so a spike or a jump
///    inside the window is removed while the motion around it keeps its speed.
///  - "rotate_delta": joint, t0..t1, axis (parent space), angle_deg, blend, blend_sec, fps.
///    rotation' = delta(w(t) * angle) * rotation.
///  - "translate_delta": joint, t0..t1, offset (parent space, m), blend, blend_sec, fps.
///    translation' = translation + w(t) * offset.
///  - "retime": t0..t1 played at `speed` (> 1 shortens the segment and the clip).
/// Blend weight w(t): "bump" (smoothstep in over blend_sec, 1, smoothstep out; 0 outside),
/// "ramp_hold" (smoothstep 0 -> 1 over t0..t1, then 1 to the end), "step" (1 on t0..t1).
struct ClipEditOp {
    std::string op;
    std::string joint;
    f32 t0 = 0.0f;
    f32 t1 = 0.0f;
    u32 passes = 4;
    std::array<f32, 3> axis{1.0f, 0.0f, 0.0f};
    f32 angle_deg = 0.0f;
    std::array<f32, 3> offset{0.0f, 0.0f, 0.0f};
    std::string blend = "bump";
    f32 blend_sec = 0.1f;
    f32 speed = 1.0f;
    f32 fps = 30.0f;
};

/// Weight of `op` at time t (see ClipEditOp). Exposed for tests and the motion QA patches.
[[nodiscard]] f32 clip_edit_weight(const ClipEditOp& op, f32 t) noexcept;

/// Applies one edit. `skeleton` gives joint names and the bind pose used for empty channels.
/// Clips over kMaxEditClipDurationSec or kMaxEditClipKeys (before or after the edit) are rejected.
[[nodiscard]] Result<ClipDesc> apply_clip_edit(std::span<const JointDesc> skeleton, const ClipDesc& clip,
                                               const ClipEditOp& op);

/// Applies the edits in order; the first invalid edit fails the whole call (nothing applied).
[[nodiscard]] Result<ClipDesc> apply_clip_edits(std::span<const JointDesc> skeleton, ClipDesc clip,
                                                std::span<const ClipEditOp> ops);

/// Linear (translation / scale) and nlerp (rotation) evaluation of one channel, as ozz samples
/// it; empty channels return `bind`.
[[nodiscard]] Vec3 sample_vec3_keys(std::span<const KeyframeVec3> keys, f32 t, const Vec3& bind) noexcept;
[[nodiscard]] Quat sample_quat_keys(std::span<const KeyframeQuat> keys, f32 t, const Quat& bind) noexcept;

/// Cubic Hermite bridge on a uniformly spaced sequence: values strictly between a and b (a < b)
/// are replaced by a curve through values[a] and values[b] whose end slopes are the one-step
/// differences outside the bridge (values[a] - values[a-1], values[b+1] - values[b]; zero where
/// the sequence ends). Rotations are bridged as rotation vectors relative to values[a].
void bridge_sequence(std::span<Vec3> values, usize a, usize b) noexcept;
void bridge_sequence(std::span<Quat> values, usize a, usize b) noexcept;

/// Total key count over every channel.
[[nodiscard]] usize clip_key_count(const ClipDesc& clip) noexcept;

} // namespace yr::animation

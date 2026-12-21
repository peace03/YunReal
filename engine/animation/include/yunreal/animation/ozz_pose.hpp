#pragma once

// Item 212 (Phase E2): ozz-animation SoA pose evaluation for the D1-a character runtime.
// OzzCharacterAnimations holds one ozz skeleton (built from a CharacterRig) and one runtime
// animation per clip, optionally reduced by the ozz AnimationOptimizer (keyframe compression).
// OzzPoseEvaluator is the per-instance part: SamplingJob (one context per layer slot) ->
// BlendingJob (per-joint weights = layer masks) -> LocalToModelJob, with the results converted to
// the rig's joint order (JointPose / Mat4) so the D1-a warping, foot IK, twist and palette code
// runs unchanged after it. No allocation per evaluation after construction.

#include "yunreal/animation/character_rig.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace yr::animation {

struct OzzPoseOptions {
    bool optimize = false;     ///< run ozz AnimationOptimizer (keyframe reduction) before building
    f32 tolerance_m = 0.0005f; ///< optimizer hierarchical tolerance (metres)
    f32 distance_m = 0.1f;     ///< optimizer error measuring distance from each joint (skinning reach)
};

struct OzzClipStats {
    std::string name;
    u64 source_keys = 0;      ///< keys of the source ClipDesc
    u64 source_bytes = 0;     ///< time + value floats of those keys (16 B T/S, 20 B R)
    u64 built_keys = 0;       ///< keys handed to the ozz AnimationBuilder (after the optimizer)
    u64 ozz_bytes = 0;        ///< ozz runtime Animation::size() (16-bit quantized keys + tables)
};

/// Per-joint layer weights in rig joint order (0..1).
struct OzzMask {
    std::vector<f32> weights;
};

/// Rig joint `joint` and its descendants at 1, everything else 0; `ramp` joints (e.g. the spine
/// below a reach layer) take the given weights instead.
[[nodiscard]] OzzMask make_subtree_mask(const CharacterRig& rig, std::string_view joint,
                                        std::span<const std::pair<std::string, f32>> ramp = {});

class OzzCharacterAnimations {
public:
    [[nodiscard]] static Result<std::shared_ptr<const OzzCharacterAnimations>> create(
        const CharacterRig& rig, std::span<const ClipDesc> clips, const OzzPoseOptions& options = {});

    ~OzzCharacterAnimations();
    OzzCharacterAnimations(const OzzCharacterAnimations&) = delete;
    OzzCharacterAnimations& operator=(const OzzCharacterAnimations&) = delete;

    [[nodiscard]] u32 joint_count() const noexcept;
    [[nodiscard]] u32 soa_count() const noexcept;
    [[nodiscard]] u32 clip_count() const noexcept;
    [[nodiscard]] f32 clip_duration(u32 clip) const noexcept;
    [[nodiscard]] std::span<const OzzClipStats> clip_stats() const noexcept;
    [[nodiscard]] const OzzPoseOptions& options() const noexcept;
    /// Skeleton + animations (ozz runtime sizes).
    [[nodiscard]] u64 data_bytes() const noexcept;

    struct Impl;
    [[nodiscard]] const Impl& impl() const noexcept { return *impl_; }

private:
    OzzCharacterAnimations();
    std::unique_ptr<Impl> impl_;
};

/// One blend layer: `clip` sampled at `time_sec` (clamped to the clip), or the snapshot pose
/// (`clip == kOzzSnapshot`, set by OzzPoseEvaluator::set_snapshot) for cross-fades.
inline constexpr i32 kOzzSnapshot = -2;

struct OzzLayer {
    i32 clip = -1;
    f32 time_sec = 0.0f;
    f32 weight = 1.0f;
    const OzzMask* mask = nullptr; ///< optional per-joint weights (rig order)
};

class OzzPoseEvaluator {
public:
    static constexpr u32 kMaxLayers = 4;

    explicit OzzPoseEvaluator(std::shared_ptr<const OzzCharacterAnimations> data);
    ~OzzPoseEvaluator();
    OzzPoseEvaluator(OzzPoseEvaluator&&) noexcept;
    OzzPoseEvaluator& operator=(OzzPoseEvaluator&&) noexcept;

    /// Samples and blends `layers` (1..kMaxLayers, weights normalized per joint by ozz), then
    /// writes local poses (rig order) and, when `out_model` is not empty, model matrices.
    /// `in_place_root` >= 0: that joint's translation x / z is zeroed after blending (in-place root).
    [[nodiscard]] Result<void> evaluate(std::span<const OzzLayer> layers, std::span<JointPose> out_local,
                                        std::span<Mat4> out_model, i32 in_place_root = -1);
    /// Stores a rig-order local pose as the snapshot layer (cross-fade source).
    void set_snapshot(std::span<const JointPose> local);
    /// Local -> model through ozz LocalToModelJob for an already modified rig-order pose.
    [[nodiscard]] Result<void> local_to_model(std::span<const JointPose> local, std::span<Mat4> out_model);

    /// SoA buffers + sampling contexts of this instance (bytes).
    [[nodiscard]] u64 instance_bytes() const noexcept;
    [[nodiscard]] const OzzCharacterAnimations& data() const noexcept;

private:
    struct State;
    std::unique_ptr<State> s_;
};

} // namespace yr::animation

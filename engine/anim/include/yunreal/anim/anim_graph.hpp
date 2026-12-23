#pragma once

// Phase G3-a (engine/anim): Unified ozz-animation v0.17 AnimGraph instance combining 1D/2D blend
// spaces, inertialization transitions, upper/lower-body bone mask & additive layers, model-space
// two-bone and aim IK, MotionExtractor/MotionBlendingJob root motion, iframe seek, and zero-miss
// rising/falling edge notifies. Zero steady-state heap allocations per evaluate().

#include "yunreal/anim/anim_asset.hpp"
#include "yunreal/anim/anim_types.hpp"
#include "yunreal/anim/blend_space.hpp"
#include "yunreal/anim/bone_mask.hpp"
#include "yunreal/anim/ik_solver.hpp"
#include "yunreal/anim/inertialization.hpp"
#include "yunreal/anim/notify_track.hpp"
#include "yunreal/anim/root_motion.hpp"
#include "yunreal/animation/character_rig.hpp"
#include "yunreal/core/result.hpp"

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace yr::anim {

[[nodiscard]] Result<AnimGraphDesc> parse_anim_graph_desc(std::string_view json);
[[nodiscard]] Result<std::string> write_anim_graph_desc(const AnimGraphDesc& desc);

/// Builds a ready-to-use AnimGraphDesc for a conditioned humanoid (skyline_android) with 1D/2D
/// locomotion blend space, upper-body reach mask, two-bone foot/hand IK, head/spine aim IK,
/// and footstep/VFX/hit-window notify windows.
[[nodiscard]] AnimGraphDesc make_default_humanoid_graph_desc(const animation::CharacterRig& rig);

class AnimGraphInstance {
public:
    [[nodiscard]] static Result<std::unique_ptr<AnimGraphInstance>> create(
        std::shared_ptr<const AnimLibrary> library,
        const AnimGraphDesc& desc,
        const animation::CharacterRig* twist_rig = nullptr);

    ~AnimGraphInstance();
    AnimGraphInstance(const AnimGraphInstance&) = delete;
    AnimGraphInstance& operator=(const AnimGraphInstance&) = delete;
    AnimGraphInstance(AnimGraphInstance&&) noexcept;
    AnimGraphInstance& operator=(AnimGraphInstance&&) noexcept;

    /// Sets a named scalar parameter (e.g. "speed", "strafe_x", "strafe_y", "upper_weight").
    void set_float(std::string_view name, f32 value);
    [[nodiscard]] f32 get_float(std::string_view name, f32 fallback = 0.0f) const noexcept;

    /// Requests a state transition using the configured (or overridden) transition mode & duration.
    [[nodiscard]] Result<void> transition_to(std::string_view state_name,
                                             f32 duration_sec = -1.0f,
                                             TransitionMode mode = TransitionMode::InertializeQuintic,
                                             bool override_mode = false);

    /// Deterministic random seek on the active state (uses ozz iframe keys for O(1) seek).
    /// By default suppresses notifies during scrub; pass `emit_notifies = true` to sweep edges.
    [[nodiscard]] Result<void> seek(f32 time_sec, bool emit_notifies = false);

    /// Updates a named Two-Bone IK target in model space.
    bool set_two_bone_ik(std::string_view name, bool enabled, Vec3 target_model,
                         Vec3 pole_vector_model, f32 weight = 1.0f, f32 soften = -1.0f);

    /// Updates a named Aim IK target in model space.
    bool set_aim_ik(std::string_view name, bool enabled, Vec3 target_model, f32 weight = 1.0f);

    /// Enables or disables runtime root motion extraction/blending output.
    void set_root_motion_enabled(bool enabled) noexcept;
    [[nodiscard]] bool root_motion_enabled() const noexcept;

    /// Advances the graph by `dt`, evaluates blend spaces + inertialization + bone masks + root
    /// motion + model-space IK + notifies, and builds the skinning palette. Allocation-free once
    /// constructed (except when notify event buffer grows past initial reserve).
    [[nodiscard]] Result<void> evaluate(f32 dt);

    [[nodiscard]] std::span<const animation::JointPose> local_poses() const noexcept;
    [[nodiscard]] std::span<const Mat4> model_matrices() const noexcept;
    [[nodiscard]] std::span<const Mat4> skinning_palette() const noexcept;
    [[nodiscard]] const AnimGraphStats& stats() const noexcept;
    [[nodiscard]] std::span<const AnimNotifyEvent> last_notifies() const noexcept;
    [[nodiscard]] std::span<const AnimNotifyEvent> notify_history() const noexcept;
    void clear_notify_history() noexcept;

    [[nodiscard]] const AnimLibrary& library() const noexcept;
    [[nodiscard]] const AnimGraphDesc& desc() const noexcept;

private:
    struct Impl;
    explicit AnimGraphInstance(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::anim

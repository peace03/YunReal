#pragma once

// Phase G3-a (engine/anim): Inertialization transitions (Bollo 2017 quintic polynomial &
// critically damped spring) plus classic crossfade reference mode. Allocation-free during update.

#include "yunreal/anim/anim_types.hpp"
#include "yunreal/animation/animation_system.hpp"

#include <span>
#include <vector>

namespace yr::anim {

class Inertializer {
public:
    explicit Inertializer(u32 joint_count = 0);

    void resize(u32 joint_count);
    void reset() noexcept;

    /// Captures the velocity and pose offset between the outgoing pose (`prev`, `prev_prev` separated
    /// by `prev_dt`) and the incoming `target` pose (with optional `target_prev` separated by `prev_dt`).
    /// Safe to call mid-transition (re-interruption blends smoothly from the current inertialized pose).
    void begin_transition(std::span<const animation::JointPose> prev,
                          std::span<const animation::JointPose> prev_prev,
                          f32 prev_dt,
                          std::span<const animation::JointPose> target,
                          f32 duration_sec,
                          TransitionMode mode = TransitionMode::InertializeQuintic,
                          std::span<const animation::JointPose> target_prev = {}) noexcept;

    /// Advances the transition by `dt` and writes the inertialized (or crossfaded) pose into `out`.
    /// When settled (`!active()`), copies `target` directly to `out` at zero extra cost.
    void apply(f32 dt, std::span<const animation::JointPose> target, std::span<animation::JointPose> out) noexcept;

    [[nodiscard]] bool active() const noexcept { return active_; }
    [[nodiscard]] f32 elapsed_sec() const noexcept { return elapsed_; }
    [[nodiscard]] f32 duration_sec() const noexcept { return duration_; }
    [[nodiscard]] TransitionMode mode() const noexcept { return mode_; }
    [[nodiscard]] u32 joint_count() const noexcept { return static_cast<u32>(joints_.size()); }

private:
    struct ScalarQuintic {
        f32 x0 = 0.0f;
        f32 v0 = 0.0f;
        f32 a0 = 0.0f;
        f32 A = 0.0f;
        f32 B = 0.0f;
        f32 C = 0.0f;
        f32 t1 = 0.0f;
    };

    struct JointState {
        // Translation / scale components (3 each)
        std::array<ScalarQuintic, 3> trans{};
        std::array<ScalarQuintic, 3> scale{};
        // Rotation: shortest-arc unit axis + scalar angle quintic
        Vec3 rot_axis{0.0f, 1.0f, 0.0f};
        ScalarQuintic rot_angle{};
        // Spring / crossfade snapshot
        Vec3 trans_off{0.0f}, trans_vel{0.0f};
        Vec3 scale_off{0.0f}, scale_vel{0.0f};
        f32 rot_off = 0.0f, rot_vel = 0.0f;
        animation::JointPose crossfade_from{};
    };

    static void init_quintic(ScalarQuintic& q, f32 x0, f32 v0, f32 duration) noexcept;
    [[nodiscard]] static f32 eval_quintic(const ScalarQuintic& q, f32 t) noexcept;
    static void step_spring(f32& x, f32& v, f32 halflife, f32 dt) noexcept;

    std::vector<JointState> joints_;
    TransitionMode mode_ = TransitionMode::InertializeQuintic;
    f32 elapsed_ = 0.0f;
    f32 duration_ = 0.0f;
    bool active_ = false;
};

} // namespace yr::anim

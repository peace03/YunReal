#pragma once

// Item 194 (Phase C1): first-person tactile grab. A soft constraint pulls the grabbed point of a
// dynamic body toward a hand anchor that the caller moves once per frame; within a frame of N fixed
// steps the anchor walks from its previous target to the new one in N equal sub-steps (hand anchor
// sub-step interpolation), so a 30 Hz frame drives the 60 Hz simulation smoothly.
//
// Two implementations (compared in docs/experiments/phase_c1/LOG.md):
//   Spring: Jolt SixDOF constraint with position motors (spring frequency / damping, force limit)
//           between a non-colliding kinematic hand body and the target. Implicit, stable.
//   Pd:     direct implementation, an explicit PD force at the grab point (clamped) per step.
// Both clamp the pull force and the target's speed and release past break_distance (a jammed
// object never accumulates energy).

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/physics/physics_world.hpp"

#include <optional>

namespace yr::physics_interact {

enum class GrabMode : u8 { Spring, Pd };

struct GrabSettings {
    GrabMode mode = GrabMode::Spring;
    f32 frequency_hz = 6.0f;
    f32 damping = 1.0f;
    f32 max_force_n = 500.0f;
    f32 max_linear_speed = 12.0f; ///< grabbed body speed clamp (m/s)
    f32 max_angular_speed = 20.0f; ///< rad/s
    f32 break_distance_m = 0.9f;  ///< hand <-> grab point separation that releases the grab
};

struct GrabStats {
    f32 separation_m = 0.0f;     ///< hand anchor <-> grab point after the last step
    f32 max_separation_m = 0.0f; ///< since begin()
    f32 force_n = 0.0f;          ///< Pd: applied force; Spring: motor impulse / dt of the last step
    u32 speed_clamps = 0;        ///< steps whose body speed was clamped
    bool broke = false;          ///< released by break_distance
};

class GrabConstraint {
public:
    GrabConstraint() = default;
    GrabConstraint(const GrabConstraint&) = delete;
    GrabConstraint& operator=(const GrabConstraint&) = delete;
    GrabConstraint(GrabConstraint&&) noexcept = default;
    GrabConstraint& operator=(GrabConstraint&&) noexcept = default;

    /// Grabs `target` (dynamic) at world point `grab_point`; the hand starts there.
    [[nodiscard]] Result<void> begin(physics::PhysicsWorld& world, physics::BodyHandle target,
                                     const Vec3& grab_point, const GrabSettings& settings);
    /// New hand target for the coming frame (world space).
    void set_hand_target(const Vec3& hand) noexcept;
    /// Call before each fixed step `step_index` of the `steps` steps of this frame.
    [[nodiscard]] Result<void> pre_step(physics::PhysicsWorld& world, u32 step_index, u32 steps, f32 dt);
    /// Call after each fixed step: clamps, separation, break. False once released.
    bool post_step(physics::PhysicsWorld& world, f32 dt);
    /// Releases; `release_velocity` (props: throw) replaces the body's linear velocity.
    void end(physics::PhysicsWorld& world, std::optional<Vec3> release_velocity = std::nullopt);

    [[nodiscard]] bool active() const noexcept { return active_; }
    [[nodiscard]] physics::BodyHandle target() const noexcept { return target_; }
    [[nodiscard]] Vec3 hand() const noexcept { return current_; }
    /// Hand anchor velocity over the last step (m/s).
    [[nodiscard]] Vec3 hand_velocity(f32 dt) const noexcept { return dt > 0.0f ? (current_ - previous_) / dt : Vec3(0.0f); }
    [[nodiscard]] Vec3 hand_target() const noexcept { return frame_target_; }
    /// World position of the grabbed point (follows the body).
    [[nodiscard]] Vec3 grab_point(const physics::PhysicsWorld& world) const;
    [[nodiscard]] const GrabStats& stats() const noexcept { return stats_; }
    [[nodiscard]] const GrabSettings& settings() const noexcept { return settings_; }

private:
    GrabSettings settings_{};
    GrabStats stats_{};
    physics::BodyHandle target_{};
    physics::BodyHandle hand_body_{};
    physics::ConstraintHandle joint_{};
    Vec3 local_point_{0.0f}; // grab point in the body's frame (relative to its position)
    Vec3 frame_start_{0.0f};
    Vec3 frame_target_{0.0f};
    Vec3 current_{0.0f};
    Vec3 previous_{0.0f};
    f32 mass_ = 1.0f;
    bool active_ = false;
};

} // namespace yr::physics_interact

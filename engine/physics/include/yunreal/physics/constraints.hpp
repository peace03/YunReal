#pragma once

// Item 194 (Phase C1): joints, contact impact events and simulation statistics of PhysicsWorld.
// All poses are world space and taken at creation time (Jolt EConstraintSpace::WorldSpace); an
// invalid BodyHandle stands for the static world.

#include "yunreal/core/handle.hpp"
#include "yunreal/core/types.hpp"

namespace yr::physics {

struct BodyTag;
using BodyHandle = Handle<BodyTag>;
struct ConstraintTag;
using ConstraintHandle = Handle<ConstraintTag>;

enum class ConstraintKind : u8 {
    Fixed,    ///< welds body_b to body_a at their current relative pose
    Point,    ///< ball joint at point_a
    Hinge,    ///< rotation about `axis` through point_a; value = angle (rad, 0 = creation pose)
    Slider,   ///< translation along `axis`; value = offset (m, 0 = creation pose)
    Distance, ///< rope / rod between point_a (on a) and point_b (on b); value = current length (m)
    Spring,   ///< soft pull of point_b (on b) toward point_a (on a): 6DOF position motors, free rotation
};

struct ConstraintDesc {
    ConstraintKind kind = ConstraintKind::Fixed;
    BodyHandle body_a{}; ///< invalid = static world
    BodyHandle body_b{};
    Vec3 point_a{0.0f};
    Vec3 point_b{0.0f}; ///< Distance / Spring: second anchor; ignored otherwise (point_a is used)
    Vec3 axis{0.0f, 1.0f, 0.0f};   ///< Hinge axis / Slider direction (normalized internally)
    Vec3 normal{1.0f, 0.0f, 0.0f}; ///< reference perpendicular to `axis` (orthogonalized internally)
    bool limits = false;           ///< Hinge (rad, within [-pi, pi]) / Slider (m) / Distance (m) range
    f32 limit_min = 0.0f;
    f32 limit_max = 0.0f;
    f32 max_friction = 0.0f;       ///< Hinge N*m / Slider N: joint friction (holds a door / drawer still)
    f32 spring_frequency_hz = 0.0f; ///< Distance: soft limits (0 = rigid); Spring: drive frequency (> 0)
    f32 spring_damping = 1.0f;
    f32 max_force = 0.0f;           ///< Spring: per-axis motor force limit in N (0 = unlimited)
    /// Item 195 Hinge / Slider position motor (machines: pressure doors, pistons). 0 = no motor
    /// (the joint stays passive); > 0 = spring frequency of the drive toward the target set with
    /// PhysicsWorld::set_constraint_motor_target (initially the creation pose).
    f32 motor_frequency_hz = 0.0f;
    f32 motor_damping = 1.0f;
    f32 motor_max_force = 0.0f;     ///< Slider N / Hinge N*m drive limit (0 = unlimited)
};

struct ConstraintState {
    f32 value = 0.0f;    ///< see ConstraintKind
    f32 velocity = 0.0f; ///< Hinge rad/s, Slider m/s (relative, along the axis)
    /// Largest constraint impulse magnitude of the last step (N*s): stress / breakage indicator.
    f32 impulse = 0.0f;
    bool enabled = true;
};

/// Contact impact events (off by default): new contacts with an estimated normal impulse
/// j = (1 + e) * v_n / (1/m_a + 1/m_b) of at least `min_impulse` N*s.
struct ImpactEventSettings {
    bool enabled = false;
    f32 min_impulse = 0.5f;
    u32 max_per_step = 64; ///< further impacts of a step are dropped (counted in PhysicsStats)
};

struct ContactImpact {
    BodyHandle body_a{};
    BodyHandle body_b{};
    u64 user_a = 0;
    u64 user_b = 0;
    Vec3 point{0.0f};
    Vec3 normal{0.0f, 1.0f, 0.0f}; ///< from a toward b
    f32 impulse = 0.0f;            ///< N*s (estimate at first contact)
    f32 normal_speed = 0.0f;       ///< approach speed along the normal, m/s
};

/// Extra dynamic-body settings not carried by ecs::RigidBody.
struct BodyMotionSettings {
    bool ccd = false;                 ///< Jolt EMotionQuality::LinearCast (thrown props)
    f32 max_linear_velocity = 0.0f;   ///< m/s, 0 = keep (Jolt default 500)
    f32 max_angular_velocity = 0.0f;  ///< rad/s, 0 = keep (Jolt default 0.25 * 60 * pi)
};

struct BodyMassInfo {
    f32 mass = 0.0f; ///< 0 for static / kinematic bodies
    Vec3 center_of_mass{0.0f};
};

struct PhysicsStats {
    u32 bodies = 0;
    u32 dynamic_bodies = 0;
    u32 active_bodies = 0; ///< awake (island sleep puts resting islands to sleep)
    u32 constraints = 0;
    f32 max_linear_speed = 0.0f;
    f32 max_angular_speed = 0.0f;
    bool non_finite = false;   ///< any body with a NaN / Inf pose or velocity
    u64 impacts_dropped = 0;   ///< over ImpactEventSettings::max_per_step since initialize()
};

} // namespace yr::physics

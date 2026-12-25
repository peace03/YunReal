#pragma once

// Item 194 (Phase C1): tactile mechanisms built on PhysicsWorld joints.
//   Door      hinge about `axis` through `pivot` with [limit_min, limit_max] rad and friction torque
//   Drawer    slider along `axis` with [limit_min, limit_max] m and friction force
//   Valve     free hinge; turns are accumulated by unwrapping the joint angle every step
//   CablePlug rope (max length) to a world anchor; snaps (welded) into its socket within snap radius
//   Prop      loose dynamic body switched to continuous collision (CCD) for throwing

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/physics/physics_world.hpp"

#include <optional>

namespace yr::physics_interact {

enum class MechanismKind : u8 { Prop, Door, Drawer, Valve, CablePlug };

/// "prop" | "door" | "drawer" | "valve" | "cable_plug"; nullopt for anything else.
[[nodiscard]] std::optional<MechanismKind> parse_mechanism_kind(std::string_view kind) noexcept;

struct MechanismDesc {
    MechanismKind kind = MechanismKind::Prop;
    physics::BodyHandle body{};
    Vec3 pivot{0.0f};             ///< world
    Vec3 axis{0.0f, 1.0f, 0.0f};  ///< world
    f32 limit_min = 0.0f;
    f32 limit_max = 1.75f;
    f32 friction = 2.0f;
    f32 target_turns = 2.0f;
    Vec3 cable_anchor{0.0f};
    f32 cable_length_m = 1.6f;
    std::optional<Vec3> socket;   ///< cable plug target (world)
    Quat socket_rotation{1.0f, 0.0f, 0.0f, 0.0f};
    f32 snap_radius_m = 0.08f;
    /// Door rad / drawer m / valve turns the body already has when the joint is made (a loaded save):
    /// the joint's zero is that pose, so value and limits are offset by it.
    f32 initial_value = 0.0f;
    bool initial_done = false;
};

enum class MechanismEvent : u8 { None, Opened, Closed, ValveDone, Plugged, Unplugged };

struct MechanismState {
    f32 value = 0.0f;         ///< door rad / drawer m / valve turns / plug distance to socket m
    f32 open_fraction = 0.0f; ///< door / drawer 0 closed .. 1 fully open; valve turns / target
    f32 joint_impulse = 0.0f; ///< N*s of the last step (stress)
    bool done = false;
    bool connected = false;   ///< cable plug welded into its socket
};

class Mechanism {
public:
    Mechanism() = default;
    Mechanism(const Mechanism&) = delete;
    Mechanism& operator=(const Mechanism&) = delete;
    Mechanism(Mechanism&&) noexcept = default;
    Mechanism& operator=(Mechanism&&) noexcept = default;

    [[nodiscard]] Result<void> create(physics::PhysicsWorld& world, const MechanismDesc& desc);
    void destroy(physics::PhysicsWorld& world);
    /// After every fixed step. Returns the event this step produced (None most of the time).
    MechanismEvent update(physics::PhysicsWorld& world, f32 dt, bool grabbed, f32 grab_separation_m);
    /// Cable plug: releases the weld (pulled out of the socket).
    void unplug(physics::PhysicsWorld& world);

    [[nodiscard]] const MechanismDesc& desc() const noexcept { return desc_; }
    [[nodiscard]] const MechanismState& state() const noexcept { return state_; }
    /// Valve turns from integrating the joint angular velocity (comparison with angle unwrapping).
    [[nodiscard]] f32 valve_turns_integrated() const noexcept { return integrated_turns_; }
    [[nodiscard]] bool created() const noexcept { return created_; }
    /// Is this mechanism pulled by the hand along a plane (door, drawer, valve) rather than carried?
    [[nodiscard]] bool is_mechanism() const noexcept {
        return desc_.kind == MechanismKind::Door || desc_.kind == MechanismKind::Drawer ||
               desc_.kind == MechanismKind::Valve;
    }

private:
    MechanismDesc desc_{};
    MechanismState state_{};
    physics::ConstraintHandle joint_{};
    physics::ConstraintHandle weld_{};
    f32 last_angle_ = 0.0f;
    f32 offset_ = 0.0f; ///< door / drawer value at the joint's zero
    f32 accumulated_rad_ = 0.0f;
    f32 integrated_turns_ = 0.0f;
    bool created_ = false;
};

} // namespace yr::physics_interact

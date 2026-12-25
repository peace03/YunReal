#include "yunreal/physics_interact/mechanism.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace yr::physics_interact {

namespace {

constexpr f32 kPi = std::numbers::pi_v<f32>;
constexpr f32 kUnplugPullM = 0.25f; ///< hand pulled this far from a welded plug unplugs it

[[nodiscard]] Vec3 any_perpendicular(const Vec3& axis) {
    return std::abs(axis.y) < 0.9f ? glm::cross(axis, Vec3(0, 1, 0)) : glm::cross(axis, Vec3(1, 0, 0));
}

} // namespace

std::optional<MechanismKind> parse_mechanism_kind(std::string_view kind) noexcept {
    if (kind == "prop") return MechanismKind::Prop;
    if (kind == "door") return MechanismKind::Door;
    if (kind == "drawer") return MechanismKind::Drawer;
    if (kind == "valve") return MechanismKind::Valve;
    if (kind == "cable_plug") return MechanismKind::CablePlug;
    return std::nullopt;
}

Result<void> Mechanism::create(physics::PhysicsWorld& world, const MechanismDesc& d) {
    destroy(world);
    desc_ = d;
    state_ = {};
    last_angle_ = accumulated_rad_ = integrated_turns_ = offset_ = 0.0f;
    const f32 axis_len = glm::length(d.axis);
    if (!std::isfinite(axis_len) || axis_len < 1e-6f) {
        return make_error(ErrorCode::InvalidArgument, "Mechanism axis must be finite and non-zero.");
    }
    const Vec3 axis = d.axis / axis_len;
    const f32 lo = std::min(d.limit_min, d.limit_max);
    const f32 hi = std::max(d.limit_min, d.limit_max);
    const f32 initial = std::isfinite(d.initial_value) ? d.initial_value : 0.0f;
    if (d.kind == MechanismKind::Door || d.kind == MechanismKind::Drawer) {
        offset_ = std::clamp(initial, (std::min)(lo, 0.0f), (std::max)(hi, 0.0f));
        state_.value = offset_;
        state_.done = d.initial_done;
    } else if (d.kind == MechanismKind::Valve) {
        accumulated_rad_ = initial * 2.0f * kPi;
        state_.value = initial;
        state_.done = d.initial_done;
    }
    physics::ConstraintDesc c{.body_b = d.body, .point_a = d.pivot, .point_b = d.pivot, .axis = axis,
                              .normal = any_perpendicular(axis), .max_friction = (std::max)(0.0f, d.friction)};
    switch (d.kind) {
    case MechanismKind::Prop: {
        auto r = world.set_body_motion(d.body, {.ccd = true, .max_linear_velocity = 30.0f, .max_angular_velocity = 40.0f});
        if (!r) return r;
        created_ = true;
        return {};
    }
    case MechanismKind::Door:
        c.kind = physics::ConstraintKind::Hinge;
        c.limit_min = std::clamp(lo - offset_, -kPi, 0.0f);
        c.limit_max = std::clamp(hi - offset_, 0.0f, kPi);
        c.limits = c.limit_max - c.limit_min > 1e-3f;
        break;
    case MechanismKind::Drawer:
        c.kind = physics::ConstraintKind::Slider;
        c.limit_min = (std::min)(lo - offset_, 0.0f);
        c.limit_max = (std::max)(hi - offset_, 0.0f);
        c.limits = c.limit_max - c.limit_min > 1e-4f;
        break;
    case MechanismKind::Valve:
        c.kind = physics::ConstraintKind::Hinge;
        break;
    case MechanismKind::CablePlug: {
        const auto s = world.body_state(d.body);
        if (!s) return std::unexpected(s.error());
        auto r = world.set_body_motion(d.body, {.ccd = true, .max_linear_velocity = 30.0f, .max_angular_velocity = 40.0f});
        if (!r) return r;
        c = physics::ConstraintDesc{.kind = physics::ConstraintKind::Distance,
                                    .body_b = d.body,
                                    .point_a = d.cable_anchor,
                                    .point_b = s->position,
                                    .limits = true,
                                    .limit_min = 0.0f,
                                    .limit_max = (std::max)(0.05f, d.cable_length_m)};
        break;
    }
    }
    auto joint = world.create_constraint(c);
    if (!joint) return std::unexpected(joint.error());
    joint_ = *joint;
    created_ = true;
    return {};
}

void Mechanism::destroy(physics::PhysicsWorld& world) {
    if (weld_.is_valid()) world.destroy_constraint(weld_);
    if (joint_.is_valid()) world.destroy_constraint(joint_);
    weld_ = {};
    joint_ = {};
    created_ = false;
}

void Mechanism::unplug(physics::PhysicsWorld& world) {
    if (weld_.is_valid()) {
        world.destroy_constraint(weld_);
        weld_ = {};
    }
    state_.connected = false;
    state_.done = false;
}

MechanismEvent Mechanism::update(physics::PhysicsWorld& world, f32 dt, bool grabbed, f32 grab_separation_m) {
    if (!created_) {
        return MechanismEvent::None;
    }
    MechanismEvent event = MechanismEvent::None;
    std::optional<physics::ConstraintState> cs;
    if (joint_.is_valid()) {
        if (auto r = world.constraint_state(joint_)) cs = *r;
    }
    if (cs) state_.joint_impulse = cs->impulse;
    switch (desc_.kind) {
    case MechanismKind::Prop:
        break;
    case MechanismKind::Door:
    case MechanismKind::Drawer: {
        if (!cs) break;
        state_.value = cs->value + offset_;
        const f32 span = (std::max)({std::abs(desc_.limit_min), std::abs(desc_.limit_max), 1e-3f});
        state_.open_fraction = std::clamp(std::abs(state_.value) / span, 0.0f, 1.0f);
        if (!state_.done && state_.open_fraction > 0.5f) {
            state_.done = true;
            event = MechanismEvent::Opened;
        } else if (state_.done && state_.open_fraction < 0.05f) {
            state_.done = false;
            event = MechanismEvent::Closed;
        }
        break;
    }
    case MechanismKind::Valve: {
        if (!cs) break;
        f32 delta = cs->value - last_angle_;
        // Jolt reports the hinge angle in (-pi, pi]: a jump of more than pi is a wrap.
        if (delta > kPi) delta -= 2.0f * kPi;
        if (delta < -kPi) delta += 2.0f * kPi;
        last_angle_ = cs->value;
        accumulated_rad_ += delta;
        integrated_turns_ += cs->velocity * dt / (2.0f * kPi);
        state_.value = accumulated_rad_ / (2.0f * kPi);
        const f32 target = (std::max)(desc_.target_turns, 1e-3f);
        state_.open_fraction = std::clamp(std::abs(state_.value) / target, 0.0f, 1.0f);
        if (!state_.done && std::abs(state_.value) >= target) {
            state_.done = true;
            event = MechanismEvent::ValveDone;
        }
        break;
    }
    case MechanismKind::CablePlug: {
        const auto s = world.body_state(desc_.body);
        if (!s || !desc_.socket) break;
        state_.value = glm::length(s->position - *desc_.socket);
        if (!state_.connected && state_.value <= desc_.snap_radius_m) {
            (void)world.set_body_transform(desc_.body, *desc_.socket, desc_.socket_rotation);
            (void)world.set_body_velocity(desc_.body, Vec3(0.0f), Vec3(0.0f));
            auto weld = world.create_constraint({.kind = physics::ConstraintKind::Fixed, .body_b = desc_.body});
            if (weld) {
                weld_ = *weld;
                state_.connected = true;
                state_.done = true;
                state_.value = 0.0f;
                event = MechanismEvent::Plugged;
            }
        } else if (state_.connected && grabbed && grab_separation_m > kUnplugPullM) {
            unplug(world);
            event = MechanismEvent::Unplugged;
        }
        state_.open_fraction = state_.connected ? 1.0f : 0.0f;
        break;
    }
    }
    return event;
}

} // namespace yr::physics_interact

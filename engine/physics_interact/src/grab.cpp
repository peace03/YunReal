#include "yunreal/physics_interact/grab.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace yr::physics_interact {

namespace {

[[nodiscard]] bool finite3(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

} // namespace

Result<void> GrabConstraint::begin(physics::PhysicsWorld& world, physics::BodyHandle target, const Vec3& grab_point,
                                   const GrabSettings& settings) {
    if (active_) {
        end(world);
    }
    if (!finite3(grab_point) || !(settings.frequency_hz > 0.0f) || !(settings.damping >= 0.0f) ||
        !(settings.max_force_n > 0.0f) || !(settings.break_distance_m > 0.0f) || !(settings.max_linear_speed > 0.0f) ||
        !(settings.max_angular_speed > 0.0f)) {
        return make_error(ErrorCode::InvalidArgument, "GrabSettings must be finite and positive.");
    }
    auto mass = world.body_mass(target);
    if (!mass) return std::unexpected(mass.error());
    if (!(mass->mass > 0.0f)) {
        return make_error(ErrorCode::InvalidArgument, "Only dynamic bodies can be grabbed.");
    }
    auto state = world.body_state(target);
    if (!state) return std::unexpected(state.error());

    settings_ = settings;
    stats_ = {};
    target_ = target;
    mass_ = mass->mass;
    local_point_ = glm::inverse(state->rotation) * (grab_point - state->position);
    frame_start_ = frame_target_ = current_ = previous_ = grab_point;
    hand_body_ = {};
    joint_ = {};

    if (settings.mode == GrabMode::Spring) {
        physics::BodyDesc hand;
        hand.body.motion_type = "kinematic";
        hand.collider.shape = "sphere";
        hand.collider.radius = 0.02f;
        hand.position = grab_point;
        hand.collides = false;
        auto hb = world.create_body(hand);
        if (!hb) return std::unexpected(hb.error());
        hand_body_ = *hb;
        auto joint = world.create_constraint(physics::ConstraintDesc{
            .kind = physics::ConstraintKind::Spring,
            .body_a = hand_body_,
            .body_b = target,
            .point_a = grab_point,
            .point_b = grab_point,
            .spring_frequency_hz = settings.frequency_hz,
            .spring_damping = settings.damping,
            .max_force = settings.max_force_n,
        });
        if (!joint) {
            world.destroy_body(hand_body_);
            hand_body_ = {};
            return std::unexpected(joint.error());
        }
        joint_ = *joint;
    }
    active_ = true;
    return {};
}

void GrabConstraint::set_hand_target(const Vec3& hand) noexcept {
    if (!finite3(hand)) {
        return;
    }
    frame_start_ = current_;
    frame_target_ = hand;
}

Vec3 GrabConstraint::grab_point(const physics::PhysicsWorld& world) const {
    const auto s = world.body_state(target_);
    return s ? s->position + s->rotation * local_point_ : current_;
}

Result<void> GrabConstraint::pre_step(physics::PhysicsWorld& world, u32 step_index, u32 steps, f32 dt) {
    if (!active_) {
        return {};
    }
    steps = (std::max)(steps, 1u);
    const f32 t = static_cast<f32>((std::min)(step_index + 1u, steps)) / static_cast<f32>(steps);
    previous_ = current_;
    current_ = frame_start_ + (frame_target_ - frame_start_) * t;
    if (settings_.mode == GrabMode::Spring) {
        return world.set_kinematic_target(hand_body_, current_, Quat(1.0f, 0.0f, 0.0f, 0.0f));
    }
    // Direct PD: F = m (w^2 (x_hand - x) + 2 zeta w (v_hand - v)), clamped. Explicit, so it uses the
    // whole body mass even where a joint makes the effective mass at the point much smaller.
    auto s = world.body_state(target_);
    auto mass = world.body_mass(target_);
    if (!s || !mass) {
        return make_error(ErrorCode::NotFound, "Grabbed body is gone.");
    }
    const Vec3 p = s->position + s->rotation * local_point_;
    const Vec3 v_point = s->linear_velocity + glm::cross(s->angular_velocity, p - mass->center_of_mass);
    const Vec3 v_hand = dt > 0.0f ? (current_ - previous_) / dt : Vec3(0.0f);
    const f32 w = 2.0f * std::numbers::pi_v<f32> * settings_.frequency_hz;
    Vec3 force = mass_ * (w * w * (current_ - p) + 2.0f * settings_.damping * w * (v_hand - v_point));
    const f32 len = glm::length(force);
    if (!std::isfinite(len)) {
        return make_error(ErrorCode::InvalidArgument, "Grab force is not finite.");
    }
    if (len > settings_.max_force_n) {
        force *= settings_.max_force_n / len;
    }
    stats_.force_n = glm::length(force);
    return world.add_force(target_, force, p);
}

bool GrabConstraint::post_step(physics::PhysicsWorld& world, f32 dt) {
    if (!active_) {
        return false;
    }
    auto s = world.body_state(target_);
    if (!s) {
        end(world);
        return false;
    }
    Vec3 v = s->linear_velocity;
    Vec3 w = s->angular_velocity;
    const f32 vl = glm::length(v);
    const f32 wl = glm::length(w);
    if (vl > settings_.max_linear_speed || wl > settings_.max_angular_speed) {
        if (vl > settings_.max_linear_speed) v *= settings_.max_linear_speed / vl;
        if (wl > settings_.max_angular_speed) w *= settings_.max_angular_speed / wl;
        (void)world.set_body_velocity(target_, v, w);
        ++stats_.speed_clamps;
    }
    if (settings_.mode == GrabMode::Spring && dt > 0.0f) {
        if (const auto cs = world.constraint_state(joint_)) {
            stats_.force_n = cs->impulse / dt;
        }
    }
    stats_.separation_m = glm::length(s->position + s->rotation * local_point_ - current_);
    stats_.max_separation_m = (std::max)(stats_.max_separation_m, stats_.separation_m);
    if (stats_.separation_m > settings_.break_distance_m) {
        stats_.broke = true;
        end(world);
        return false;
    }
    return true;
}

void GrabConstraint::end(physics::PhysicsWorld& world, std::optional<Vec3> release_velocity) {
    if (!active_) {
        return;
    }
    if (joint_.is_valid()) {
        world.destroy_constraint(joint_);
    }
    if (hand_body_.is_valid()) {
        world.destroy_body(hand_body_);
    }
    if (release_velocity && finite3(*release_velocity)) {
        if (const auto s = world.body_state(target_)) {
            (void)world.set_body_velocity(target_, *release_velocity, s->angular_velocity);
        }
    }
    joint_ = {};
    hand_body_ = {};
    active_ = false;
}

} // namespace yr::physics_interact

// Item 194 (Phase C1): direct body control (velocity, impulse, force, CCD / max velocity), ECS body
// lookup, impact event access and simulation statistics.
#include "physics_impl.hpp"

#include <algorithm>
#include <cmath>

namespace yr::physics {


Result<const BodySlot*> PhysicsWorld::Impl::dynamic_slot(BodyHandle handle) const {
    const BodySlot* slot = find(handle);
    if (slot == nullptr) {
        return make_error(ErrorCode::NotFound, "Invalid body handle.");
    }
    if (system->GetBodyInterface().GetMotionType(slot->id) != JPH::EMotionType::Dynamic) {
        return make_error(ErrorCode::InvalidArgument, "Operation needs a dynamic body.");
    }
    return slot;
}

std::optional<BodyHandle> PhysicsWorld::body_of_entity(u64 entity) const {
    const auto it = impl_->ecs_bodies.find(entity);
    if (it == impl_->ecs_bodies.end() || impl_->find(it->second) == nullptr) {
        return std::nullopt;
    }
    return it->second;
}

Result<BodyMassInfo> PhysicsWorld::body_mass(BodyHandle handle) const {
    const Impl& m = *impl_;
    const BodySlot* slot = m.find(handle);
    if (slot == nullptr) {
        return make_error(ErrorCode::NotFound, "Invalid body handle.");
    }
    const JPH::BodyLockRead lock(m.system->GetBodyLockInterface(), slot->id);
    if (!lock.Succeeded()) {
        return make_error(ErrorCode::NotFound, "Body is not readable.");
    }
    const JPH::Body& body = lock.GetBody();
    BodyMassInfo info;
    info.center_of_mass = to_glm(JPH::Vec3(body.GetCenterOfMassPosition()));
    if (body.IsDynamic()) {
        const f32 inv = body.GetMotionPropertiesUnchecked()->GetInverseMass();
        info.mass = inv > 0.0f ? 1.0f / inv : 0.0f;
    }
    return info;
}

Result<void> PhysicsWorld::set_body_velocity(BodyHandle handle, const Vec3& linear, const Vec3& angular) {
    Impl& m = *impl_;
    const BodySlot* slot = m.find(handle);
    if (slot == nullptr) {
        return make_error(ErrorCode::NotFound, "Invalid body handle.");
    }
    if (!finite_v(linear) || !finite_v(angular)) {
        return make_error(ErrorCode::InvalidArgument, "Velocity must be finite.");
    }
    m.system->GetBodyInterface().SetLinearAndAngularVelocity(slot->id, to_jph(linear), to_jph(angular));
    return {};
}

Result<void> PhysicsWorld::add_impulse(BodyHandle handle, const Vec3& impulse, const Vec3& point) {
    auto slot = impl_->dynamic_slot(handle);
    if (!slot) return std::unexpected(slot.error());
    if (!finite_v(impulse) || !finite_v(point)) {
        return make_error(ErrorCode::InvalidArgument, "Impulse and point must be finite.");
    }
    impl_->system->GetBodyInterface().AddImpulse((*slot)->id, to_jph(impulse), JPH::RVec3(to_jph(point)));
    return {};
}

Result<void> PhysicsWorld::add_force(BodyHandle handle, const Vec3& force, const Vec3& point) {
    auto slot = impl_->dynamic_slot(handle);
    if (!slot) return std::unexpected(slot.error());
    if (!finite_v(force) || !finite_v(point)) {
        return make_error(ErrorCode::InvalidArgument, "Force and point must be finite.");
    }
    impl_->system->GetBodyInterface().AddForce((*slot)->id, to_jph(force), JPH::RVec3(to_jph(point)),
                                               JPH::EActivation::Activate);
    return {};
}

Result<void> PhysicsWorld::set_body_motion(BodyHandle handle, const BodyMotionSettings& motion) {
    auto slot = impl_->dynamic_slot(handle);
    if (!slot) return std::unexpected(slot.error());
    if (!std::isfinite(motion.max_linear_velocity) || !std::isfinite(motion.max_angular_velocity) ||
        motion.max_linear_velocity < 0.0f || motion.max_angular_velocity < 0.0f) {
        return make_error(ErrorCode::InvalidArgument, "Max velocities must be finite and >= 0.");
    }
    JPH::BodyInterface& bi = impl_->system->GetBodyInterface();
    bi.SetMotionQuality((*slot)->id, motion.ccd ? JPH::EMotionQuality::LinearCast : JPH::EMotionQuality::Discrete);
    const JPH::BodyLockWrite lock(impl_->system->GetBodyLockInterface(), (*slot)->id);
    if (lock.Succeeded()) {
        JPH::MotionProperties* mp = lock.GetBody().GetMotionProperties();
        if (motion.max_linear_velocity > 0.0f) mp->SetMaxLinearVelocity(motion.max_linear_velocity);
        if (motion.max_angular_velocity > 0.0f) mp->SetMaxAngularVelocity(motion.max_angular_velocity);
    }
    return {};
}

void PhysicsWorld::set_impact_events(const ImpactEventSettings& settings) {
    ImpactListener& l = impl_->impact_listener;
    std::scoped_lock lock(l.mutex);
    l.settings = settings;
    l.settings.min_impulse = std::isfinite(settings.min_impulse) ? (std::max)(0.0f, settings.min_impulse) : 0.5f;
    l.raw.reserve(l.settings.max_per_step); // no allocation inside the step
}

std::span<const ContactImpact> PhysicsWorld::impacts() const {
    return impl_->impacts;
}

PhysicsStats PhysicsWorld::stats() const {
    const Impl& m = *impl_;
    PhysicsStats s;
    if (!m.initialized) {
        return s;
    }
    s.impacts_dropped = m.impact_listener.dropped;
    for (const ConstraintSlot& c : m.constraints) {
        s.constraints += c.alive ? 1u : 0u;
    }
    const JPH::BodyInterface& bi = m.system->GetBodyInterface();
    for (const BodySlot& b : m.bodies) {
        if (!b.alive) continue;
        ++s.bodies;
        if (bi.GetMotionType(b.id) != JPH::EMotionType::Dynamic) continue;
        ++s.dynamic_bodies;
        s.active_bodies += bi.IsActive(b.id) ? 1u : 0u;
        const Vec3 p = to_glm(bi.GetPosition(b.id));
        const Vec3 v = to_glm(bi.GetLinearVelocity(b.id));
        const Vec3 w = to_glm(bi.GetAngularVelocity(b.id));
        if (!finite_v(p) || !finite_v(v) || !finite_v(w)) {
            s.non_finite = true;
            continue;
        }
        s.max_linear_speed = (std::max)(s.max_linear_speed, glm::length(v));
        s.max_angular_speed = (std::max)(s.max_angular_speed, glm::length(w));
    }
    return s;
}

} // namespace yr::physics

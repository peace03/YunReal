// Item 194 (Phase C1): joints (hinge / slider / fixed / point / distance / 6DOF spring), body
// control (velocity, impulse, force, CCD), contact impact events and simulation statistics.
#include "physics_impl.hpp"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Constraints/DistanceConstraint.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/PointConstraint.h>
#include <Jolt/Physics/Constraints/SixDOFConstraint.h>
#include <Jolt/Physics/Constraints/SliderConstraint.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>
#include <cmath>
#include <numbers>

namespace yr::physics {

namespace {

[[nodiscard]] bool valid_axis(const Vec3& v) {
    const f32 l = glm::length(v);
    return std::isfinite(l) && l > 1e-6f;
}

/// Unit vector perpendicular to `axis`, as close to `hint` as possible.
[[nodiscard]] Vec3 perpendicular(const Vec3& axis, const Vec3& hint) {
    Vec3 n = hint - glm::dot(hint, axis) * axis;
    if (glm::length(n) < 1e-4f) {
        n = std::abs(axis.y) < 0.9f ? glm::cross(axis, Vec3(0, 1, 0)) : glm::cross(axis, Vec3(1, 0, 0));
    }
    return glm::normalize(n);
}

struct Pose {
    Vec3 p{0.0f};
    Quat q{1.0f, 0.0f, 0.0f, 0.0f};
};

[[nodiscard]] Pose pose_of(const JPH::BodyInterface& bi, const BodySlot* slot) {
    if (slot == nullptr) {
        return {};
    }
    return {to_glm(bi.GetPosition(slot->id)), to_glm(bi.GetRotation(slot->id))};
}

[[nodiscard]] f32 vec2_len(const JPH::Vector<2>& v) {
    return std::sqrt(v[0] * v[0] + v[1] * v[1]);
}

} // namespace

void ImpactListener::OnContactAdded(const JPH::Body& b1, const JPH::Body& b2, const JPH::ContactManifold& manifold,
                                    JPH::ContactSettings& cs) {
    if (!settings.enabled || b1.IsSensor() || b2.IsSensor() || manifold.mRelativeContactPointsOn1.empty()) {
        return;
    }
    const f32 inv1 = b1.IsDynamic() ? b1.GetMotionPropertiesUnchecked()->GetInverseMass() : 0.0f;
    const f32 inv2 = b2.IsDynamic() ? b2.GetMotionPropertiesUnchecked()->GetInverseMass() : 0.0f;
    if (!(inv1 + inv2 > 0.0f)) {
        return;
    }
    JPH::Vec3 point_offset = JPH::Vec3::sZero();
    for (const JPH::Vec3& p : manifold.mRelativeContactPointsOn1) {
        point_offset += p;
    }
    point_offset /= static_cast<float>(manifold.mRelativeContactPointsOn1.size());
    const JPH::RVec3 point = manifold.mBaseOffset + point_offset;
    const JPH::Vec3 n = manifold.mWorldSpaceNormal; // from body 1 toward body 2
    const f32 approach = (b1.GetPointVelocity(point) - b2.GetPointVelocity(point)).Dot(n);
    if (!(approach > 0.0f)) {
        return;
    }
    const f32 impulse = (1.0f + cs.mCombinedRestitution) * approach / (inv1 + inv2);
    if (!(impulse >= settings.min_impulse) || !std::isfinite(impulse)) {
        return;
    }
    std::scoped_lock lock(mutex);
    if (raw.size() >= settings.max_per_step) {
        ++dropped;
        return;
    }
    raw.push_back({b1.GetID(), b2.GetID(), to_glm(JPH::Vec3(point)), to_glm(n), impulse, approach});
}

void PhysicsWorld::Impl::resolve_impacts() {
    impacts.clear();
    const auto handle_of = [this](JPH::BodyID id, u64& user) -> BodyHandle {
        const auto it = id_to_slot.find(id.GetIndexAndSequenceNumber());
        if (it == id_to_slot.end()) {
            return {};
        }
        user = bodies[it->second].user_data;
        return BodyHandle{it->second, bodies[it->second].generation};
    };
    for (const RawImpact& r : impact_listener.raw) {
        ContactImpact c{.point = r.point, .normal = r.normal, .impulse = r.impulse, .normal_speed = r.normal_speed};
        c.body_a = handle_of(r.a, c.user_a);
        c.body_b = handle_of(r.b, c.user_b);
        impacts.push_back(c);
    }
    // Job threads report in any order: sort so equal inputs give equal event lists.
    std::ranges::sort(impacts, [](const ContactImpact& x, const ContactImpact& y) {
        if (x.body_a.index != y.body_a.index) return x.body_a.index < y.body_a.index;
        if (x.body_b.index != y.body_b.index) return x.body_b.index < y.body_b.index;
        return x.impulse > y.impulse;
    });
}

ConstraintSlot* PhysicsWorld::Impl::find(ConstraintHandle h) {
    if (h.index >= constraints.size()) return nullptr;
    ConstraintSlot& s = constraints[h.index];
    return (s.alive && s.generation == h.generation) ? &s : nullptr;
}

const ConstraintSlot* PhysicsWorld::Impl::find(ConstraintHandle h) const {
    if (h.index >= constraints.size()) return nullptr;
    const ConstraintSlot& s = constraints[h.index];
    return (s.alive && s.generation == h.generation) ? &s : nullptr;
}

void PhysicsWorld::Impl::remove_constraint(ConstraintHandle handle) {
    ConstraintSlot* slot = find(handle);
    if (slot == nullptr) return;
    system->RemoveConstraint(slot->constraint);
    // Wake the remaining body so it does not keep sleeping in its old constrained pose.
    for (const BodyHandle b : {slot->body_a, slot->body_b}) {
        if (const BodySlot* bs = find(b)) system->GetBodyInterface().ActivateBody(bs->id);
    }
    slot->constraint = nullptr;
    slot->alive = false;
    ++slot->generation;
    free_constraints.push_back(handle.index);
}

void PhysicsWorld::Impl::remove_constraints_of(BodyHandle body) {
    for (u32 i = 0; i < constraints.size(); ++i) {
        const ConstraintSlot& c = constraints[i];
        if (c.alive && (c.body_a == body || c.body_b == body)) {
            remove_constraint(ConstraintHandle{i, c.generation});
        }
    }
}

Result<ConstraintHandle> PhysicsWorld::create_constraint(const ConstraintDesc& d) {
    Impl& m = *impl_;
    if (!m.initialized) {
        return make_error(ErrorCode::InvalidArgument, "PhysicsWorld is not initialized.");
    }
    const BodySlot* a = m.find(d.body_a);
    const BodySlot* b = m.find(d.body_b);
    if ((d.body_a.is_valid() && a == nullptr) || (d.body_b.is_valid() && b == nullptr) || (a == nullptr && b == nullptr) ||
        a == b) {
        return make_error(ErrorCode::InvalidArgument, "Constraint needs one or two distinct live bodies.");
    }
    const bool needs_axis = d.kind == ConstraintKind::Hinge || d.kind == ConstraintKind::Slider;
    if (!finite_v(d.point_a) || !finite_v(d.point_b) || (needs_axis && (!valid_axis(d.axis) || !finite_v(d.normal))) ||
        !std::isfinite(d.limit_min) || !std::isfinite(d.limit_max) || !(d.max_friction >= 0.0f) ||
        !(d.spring_frequency_hz >= 0.0f) || !(d.spring_damping >= 0.0f) || !(d.max_force >= 0.0f) ||
        !(d.motor_frequency_hz >= 0.0f) || !(d.motor_damping >= 0.0f) || !(d.motor_max_force >= 0.0f)) {
        return make_error(ErrorCode::InvalidArgument, "Constraint values must be finite (friction, spring, force >= 0).");
    }
    if (d.limits && d.limit_min > d.limit_max) {
        return make_error(ErrorCode::InvalidArgument, "Constraint limit_min must be <= limit_max.");
    }
    const Vec3 axis = needs_axis ? glm::normalize(d.axis) : Vec3(0, 1, 0);
    const Vec3 normal = perpendicular(axis, d.normal);
    const JPH::Vec3 pa = to_jph(d.point_a);
    const JPH::Vec3 pb = to_jph(d.point_b);
    JPH::Ref<JPH::TwoBodyConstraintSettings> settings;
    switch (d.kind) {
    case ConstraintKind::Fixed: {
        auto* s = new JPH::FixedConstraintSettings();
        s->mAutoDetectPoint = true;
        settings = s;
        break;
    }
    case ConstraintKind::Point: {
        auto* s = new JPH::PointConstraintSettings();
        s->mPoint1 = s->mPoint2 = JPH::RVec3(pa);
        settings = s;
        break;
    }
    case ConstraintKind::Hinge: {
        if (d.limits && !(d.limit_min <= 0.0f && d.limit_min >= -std::numbers::pi_v<f32> && d.limit_max >= 0.0f &&
                          d.limit_max <= std::numbers::pi_v<f32> && d.limit_max > d.limit_min)) {
            return make_error(ErrorCode::InvalidArgument, "Hinge limits must satisfy -pi <= min <= 0 <= max <= pi, min < max.");
        }
        auto* s = new JPH::HingeConstraintSettings();
        s->mPoint1 = s->mPoint2 = JPH::RVec3(pa);
        s->mHingeAxis1 = s->mHingeAxis2 = to_jph(axis);
        s->mNormalAxis1 = s->mNormalAxis2 = to_jph(normal);
        if (d.limits) {
            s->mLimitsMin = d.limit_min;
            s->mLimitsMax = d.limit_max;
        }
        s->mMaxFrictionTorque = d.max_friction;
        if (d.motor_frequency_hz > 0.0f) {
            s->mMotorSettings.mSpringSettings = JPH::SpringSettings(JPH::ESpringMode::FrequencyAndDamping,
                                                                    d.motor_frequency_hz, d.motor_damping);
            if (d.motor_max_force > 0.0f) s->mMotorSettings.SetTorqueLimit(d.motor_max_force);
        }
        settings = s;
        break;
    }
    case ConstraintKind::Slider: {
        if (d.limits && !(d.limit_min <= 0.0f && d.limit_max >= 0.0f && d.limit_max > d.limit_min)) {
            return make_error(ErrorCode::InvalidArgument, "Slider limits must satisfy min <= 0 <= max, min < max.");
        }
        auto* s = new JPH::SliderConstraintSettings();
        s->mAutoDetectPoint = false;
        s->mPoint1 = s->mPoint2 = JPH::RVec3(pa);
        s->mSliderAxis1 = s->mSliderAxis2 = to_jph(axis);
        s->mNormalAxis1 = s->mNormalAxis2 = to_jph(normal);
        if (d.limits) {
            s->mLimitsMin = d.limit_min;
            s->mLimitsMax = d.limit_max;
        }
        s->mMaxFrictionForce = d.max_friction;
        if (d.motor_frequency_hz > 0.0f) {
            s->mMotorSettings.mSpringSettings = JPH::SpringSettings(JPH::ESpringMode::FrequencyAndDamping,
                                                                    d.motor_frequency_hz, d.motor_damping);
            if (d.motor_max_force > 0.0f) s->mMotorSettings.SetForceLimit(d.motor_max_force);
        }
        settings = s;
        break;
    }
    case ConstraintKind::Distance: {
        auto* s = new JPH::DistanceConstraintSettings();
        s->mPoint1 = JPH::RVec3(pa);
        s->mPoint2 = JPH::RVec3(pb);
        if (d.limits) {
            s->mMinDistance = (std::max)(0.0f, d.limit_min);
            s->mMaxDistance = d.limit_max;
        }
        s->mLimitsSpringSettings = JPH::SpringSettings(JPH::ESpringMode::FrequencyAndDamping, d.spring_frequency_hz,
                                                       d.spring_damping);
        settings = s;
        break;
    }
    case ConstraintKind::Spring: {
        if (!(d.spring_frequency_hz > 0.0f)) {
            return make_error(ErrorCode::InvalidArgument, "Spring constraint needs spring_frequency_hz > 0.");
        }
        auto* s = new JPH::SixDOFConstraintSettings();
        s->mPosition1 = JPH::RVec3(pa);
        s->mPosition2 = JPH::RVec3(pb);
        for (int i = 0; i < JPH::SixDOFConstraintSettings::EAxis::Num; ++i) {
            s->MakeFreeAxis(static_cast<JPH::SixDOFConstraintSettings::EAxis>(i));
        }
        for (int i = 0; i < 3; ++i) {
            JPH::MotorSettings& ms = s->mMotorSettings[i];
            ms.mSpringSettings = JPH::SpringSettings(JPH::ESpringMode::FrequencyAndDamping, d.spring_frequency_hz,
                                                     d.spring_damping);
            if (d.max_force > 0.0f) ms.SetForceLimit(d.max_force);
        }
        settings = s;
        break;
    }
    }
    // Jolt constraint settings default to EConstraintSpace::WorldSpace: the anchors above are world space.
    JPH::BodyInterface& bi = m.system->GetBodyInterface();
    JPH::TwoBodyConstraint* c = bi.CreateConstraint(settings.GetPtr(), a != nullptr ? a->id : JPH::BodyID(),
                                                    b != nullptr ? b->id : JPH::BodyID());
    if (c == nullptr) {
        return make_error(ErrorCode::Unknown, "Jolt could not create the constraint.");
    }
    if (d.kind == ConstraintKind::Spring) {
        auto* six = static_cast<JPH::SixDOFConstraint*>(c);
        for (int i = 0; i < 3; ++i) {
            six->SetMotorState(static_cast<JPH::SixDOFConstraintSettings::EAxis>(i), JPH::EMotorState::Position);
        }
        six->SetTargetPositionCS(JPH::Vec3::sZero());
    }
    const bool motor = d.motor_frequency_hz > 0.0f && (d.kind == ConstraintKind::Hinge || d.kind == ConstraintKind::Slider);
    if (motor && d.kind == ConstraintKind::Hinge) {
        auto* h = static_cast<JPH::HingeConstraint*>(c);
        h->SetMotorState(JPH::EMotorState::Position);
        h->SetTargetAngle(0.0f);
    } else if (motor) {
        auto* sl = static_cast<JPH::SliderConstraint*>(c);
        sl->SetMotorState(JPH::EMotorState::Position);
        sl->SetTargetPosition(0.0f);
    }
    m.system->AddConstraint(c);
    bi.ActivateConstraint(c);

    u32 index;
    if (!m.free_constraints.empty()) {
        index = m.free_constraints.back();
        m.free_constraints.pop_back();
    } else {
        index = static_cast<u32>(m.constraints.size());
        m.constraints.emplace_back();
    }
    ConstraintSlot& slot = m.constraints[index];
    const u32 generation = slot.generation;
    const Pose ta = pose_of(bi, a);
    const Pose tb = pose_of(bi, b);
    slot = ConstraintSlot{.constraint = c, .generation = generation, .alive = true, .kind = d.kind,
                          .body_a = a != nullptr ? d.body_a : BodyHandle{}, .body_b = b != nullptr ? d.body_b : BodyHandle{},
                          .local_a = glm::inverse(ta.q) * (d.point_a - ta.p),
                          .local_b = glm::inverse(tb.q) * (d.point_b - tb.p),
                          .axis_a = glm::inverse(ta.q) * axis,
                          .motor = motor};
    return ConstraintHandle{index, generation};
}

void PhysicsWorld::destroy_constraint(ConstraintHandle handle) {
    if (impl_->initialized) impl_->remove_constraint(handle);
}

Result<ConstraintState> PhysicsWorld::constraint_state(ConstraintHandle handle) const {
    const Impl& m = *impl_;
    const ConstraintSlot* slot = m.find(handle);
    if (slot == nullptr) {
        return make_error(ErrorCode::NotFound, "Invalid constraint handle.");
    }
    const JPH::BodyInterface& bi = m.system->GetBodyInterface();
    const BodySlot* a = m.find(slot->body_a);
    const BodySlot* b = m.find(slot->body_b);
    const Pose ta = pose_of(bi, a);
    const Pose tb = pose_of(bi, b);
    const Vec3 axis_world = ta.q * slot->axis_a;
    const auto lin = [&](const BodySlot* s) { return s ? to_glm(bi.GetLinearVelocity(s->id)) : Vec3(0.0f); };
    const auto ang = [&](const BodySlot* s) { return s ? to_glm(bi.GetAngularVelocity(s->id)) : Vec3(0.0f); };
    ConstraintState st;
    st.enabled = slot->constraint->GetEnabled();
    const JPH::Constraint* c = slot->constraint.GetPtr();
    switch (slot->kind) {
    case ConstraintKind::Fixed: {
        const auto* f = static_cast<const JPH::FixedConstraint*>(c);
        st.impulse = (std::max)(f->GetTotalLambdaPosition().Length(), f->GetTotalLambdaRotation().Length());
        break;
    }
    case ConstraintKind::Point:
        st.impulse = static_cast<const JPH::PointConstraint*>(c)->GetTotalLambdaPosition().Length();
        break;
    case ConstraintKind::Hinge: {
        const auto* h = static_cast<const JPH::HingeConstraint*>(c);
        st.value = h->GetCurrentAngle();
        st.velocity = glm::dot(ang(b) - ang(a), axis_world);
        st.impulse = (std::max)({h->GetTotalLambdaPosition().Length(), vec2_len(h->GetTotalLambdaRotation()),
                                 std::abs(h->GetTotalLambdaRotationLimits())});
        break;
    }
    case ConstraintKind::Slider: {
        const auto* s = static_cast<const JPH::SliderConstraint*>(c);
        st.value = s->GetCurrentPosition();
        st.velocity = glm::dot(lin(b) - lin(a), axis_world);
        st.impulse = (std::max)({vec2_len(s->GetTotalLambdaPosition()), s->GetTotalLambdaRotation().Length(),
                                 std::abs(s->GetTotalLambdaPositionLimits())});
        break;
    }
    case ConstraintKind::Distance:
    case ConstraintKind::Spring: {
        const Vec3 wa = ta.p + ta.q * slot->local_a;
        const Vec3 wb = tb.p + tb.q * slot->local_b;
        st.value = glm::length(wb - wa);
        st.impulse = slot->kind == ConstraintKind::Distance
                         ? std::abs(static_cast<const JPH::DistanceConstraint*>(c)->GetTotalLambdaPosition())
                         : static_cast<const JPH::SixDOFConstraint*>(c)->GetTotalLambdaMotorTranslation().Length();
        break;
    }
    }
    return st;
}

Result<void> PhysicsWorld::set_constraint_enabled(ConstraintHandle handle, bool enabled) {
    Impl& m = *impl_;
    ConstraintSlot* slot = m.find(handle);
    if (slot == nullptr) {
        return make_error(ErrorCode::NotFound, "Invalid constraint handle.");
    }
    slot->constraint->SetEnabled(enabled);
    m.system->GetBodyInterface().ActivateConstraint(slot->constraint.GetPtr());
    return {};
}

Result<void> PhysicsWorld::set_constraint_motor_target(ConstraintHandle handle, f32 target) {
    Impl& m = *impl_;
    ConstraintSlot* slot = m.find(handle);
    if (slot == nullptr) {
        return make_error(ErrorCode::NotFound, "Invalid constraint handle.");
    }
    if (!slot->motor || !std::isfinite(target)) {
        return make_error(ErrorCode::InvalidArgument, "Constraint has no motor or the target is not finite.");
    }
    if (slot->kind == ConstraintKind::Hinge) {
        static_cast<JPH::HingeConstraint*>(slot->constraint.GetPtr())->SetTargetAngle(target); // clamped by Jolt
    } else {
        static_cast<JPH::SliderConstraint*>(slot->constraint.GetPtr())->SetTargetPosition(target);
    }
    m.system->GetBodyInterface().ActivateConstraint(slot->constraint.GetPtr());
    return {};
}

} // namespace yr::physics

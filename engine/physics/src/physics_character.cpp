#include "physics_impl.hpp"

namespace yr::physics {

Result<CharacterHandle> PhysicsWorld::create_character(const CharacterDesc& desc) {
    Impl& m = *impl_;
    if (!m.initialized) {
        return make_error(ErrorCode::InvalidArgument, "PhysicsWorld is not initialized.");
    }
    if (!finite_v(desc.position) || !std::isfinite(desc.radius) || !std::isfinite(desc.height) ||
        !std::isfinite(desc.max_slope_deg) || !std::isfinite(desc.step_height) || desc.step_height < 0.0f) {
        return make_error(ErrorCode::InvalidArgument, "Character values must be finite.");
    }
    if (!(desc.radius > 0.0f) || !(desc.height > 2.0f * desc.radius)) {
        return make_error(ErrorCode::InvalidArgument, "Character needs radius > 0 and height > 2*radius.");
    }
    const f32 half_cylinder = 0.5f * desc.height - desc.radius;
    // Capsule is centered on the character origin; shift it up so the origin is at the feet.
    const JPH::RefConst<JPH::Shape> capsule = new JPH::CapsuleShape(half_cylinder, desc.radius);
    const JPH::RefConst<JPH::Shape> shape =
        JPH::RotatedTranslatedShapeSettings(JPH::Vec3(0, 0.5f * desc.height, 0), JPH::Quat::sIdentity(), capsule)
            .Create()
            .Get();
    if (shape == nullptr) {
        return make_error(ErrorCode::InvalidArgument, "Failed to create character shape.");
    }

    JPH::CharacterVirtualSettings settings;
    settings.mShape = shape;
    settings.mUp = JPH::Vec3::sAxisY();
    settings.mMaxSlopeAngle = JPH::DegreesToRadians(desc.max_slope_deg);
    settings.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -desc.radius);

    CharSlot slot;
    slot.character = new JPH::CharacterVirtual(&settings, to_jph(desc.position), JPH::Quat::sIdentity(), 0,
                                               m.system.get());
    slot.height = desc.height;
    slot.radius = desc.radius;
    slot.step_height = desc.step_height;
    m.characters.push_back(std::move(slot));
    return CharacterHandle{static_cast<u32>(m.characters.size() - 1), 1};
}

void PhysicsWorld::destroy_character(CharacterHandle handle) {
    (void)handle; // ECR-U04 stub
}

Result<void> PhysicsWorld::set_character_position(CharacterHandle handle, const Vec3& feet) {
    Impl& m = *impl_;
    if (handle.index >= m.characters.size() || handle.generation != 1) {
        return make_error(ErrorCode::NotFound, "Invalid character handle.");
    }
    if (!finite_v(feet)) {
        return make_error(ErrorCode::InvalidArgument, "Character position must be finite.");
    }
    m.characters[handle.index].character->SetPosition(JPH::RVec3(to_jph(feet)));
    m.characters[handle.index].character->SetLinearVelocity(JPH::Vec3::sZero());
    return {};
}

Result<CharacterStatus> PhysicsWorld::character_status(CharacterHandle handle) const {
    const Impl& m = *impl_;
    if (handle.index >= m.characters.size() || handle.generation != 1) {
        return make_error(ErrorCode::NotFound, "Invalid character handle.");
    }
    const JPH::CharacterVirtual& c = *m.characters[handle.index].character;
    CharacterStatus s;
    s.position = to_glm(JPH::Vec3(c.GetPosition()));
    s.velocity = to_glm(c.GetLinearVelocity());
    s.ground_normal = to_glm(c.GetGroundNormal());
    s.grounded = c.GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround;
    s.on_steep_slope = c.GetGroundState() == JPH::CharacterVirtual::EGroundState::OnSteepGround;
    return s;
}

Result<void> PhysicsWorld::move_character(CharacterHandle handle, const Vec3& desired_velocity, f32 dt,
                                          f32 jump_speed) {
    (void)jump_speed; // ECR-U04 stub
    Impl& m = *impl_;
    if (handle.index >= m.characters.size() || handle.generation != 1) {
        return make_error(ErrorCode::NotFound, "Invalid character handle.");
    }
    // dt 상한 0.25s: 비정상적으로 큰 값을 거부한다.
    if (!std::isfinite(dt) || !(dt > 0.0f) || dt > 0.25f || !finite_v(desired_velocity)) {
        return make_error(ErrorCode::InvalidArgument,
                          "move_character needs finite velocity and dt in (0, 0.25].");
    }
    CharSlot& slot = m.characters[handle.index];
    JPH::CharacterVirtual& c = *slot.character;
    const JPH::Vec3 gravity = m.system->GetGravity();
    const JPH::Vec3 ground_velocity = c.GetGroundVelocity();
    const JPH::Vec3 vertical(0, c.GetLinearVelocity().GetY(), 0);

    // Standing on ground: follow the ground; otherwise keep falling speed. Gravity is always applied.
    JPH::Vec3 velocity = (c.GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround &&
                          vertical.GetY() - ground_velocity.GetY() < 0.1f)
                             ? ground_velocity
                             : vertical;
    velocity += gravity * dt + to_jph(desired_velocity);
    c.SetLinearVelocity(velocity);

    JPH::CharacterVirtual::ExtendedUpdateSettings update;
    update.mWalkStairsStepUp = JPH::Vec3(0, slot.step_height, 0);
    c.ExtendedUpdate(dt, gravity, update,
                     m.system->GetDefaultBroadPhaseLayerFilter(layers::kMoving),
                     m.system->GetDefaultLayerFilter(layers::kMoving), JPH::BodyFilter{}, JPH::ShapeFilter{},
                     *m.temp);
    return {};
}

Result<Vec3> PhysicsWorld::character_position(CharacterHandle handle) const {
    const Impl& m = *impl_;
    if (handle.index >= m.characters.size() || handle.generation != 1) {
        return make_error(ErrorCode::NotFound, "Invalid character handle.");
    }
    return to_glm(JPH::Vec3(m.characters[handle.index].character->GetPosition()));
}

} // namespace yr::physics

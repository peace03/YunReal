#include "physics_impl.hpp"

#include <algorithm>

namespace yr::physics {

namespace {

using EGroundState = JPH::CharacterVirtual::EGroundState;

[[nodiscard]] bool valid_desc(const CharacterDesc& d) {
    for (f32 v : {d.radius, d.height, d.max_slope_deg, d.step_height, d.gravity_factor, d.coyote_time,
                  d.jump_buffer}) {
        if (!std::isfinite(v)) {
            return false;
        }
    }
    return finite_v(d.position) && d.step_height >= 0.0f && d.coyote_time >= 0.0f && d.jump_buffer >= 0.0f &&
           d.max_slope_deg >= 0.0f && d.max_slope_deg <= 90.0f;
}

} // namespace

Result<CharacterHandle> PhysicsWorld::create_character(const CharacterDesc& desc) {
    Impl& m = *impl_;
    if (!m.initialized) {
        return make_error(ErrorCode::InvalidArgument, "PhysicsWorld is not initialized.");
    }
    if (!valid_desc(desc)) {
        return make_error(ErrorCode::InvalidArgument,
                          "Character values must be finite (step/coyote/buffer >= 0, slope in [0, 90]).");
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
    // Contacts below the lower hemisphere center support the character.
    settings.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -desc.radius);
    // Triangle meshes (terrain, walls): ignore internal edges between adjacent triangles.
    settings.mEnhancedInternalEdgeRemoval = true;
    // Item 194 (Jolt 5.6): 5.6 applies the character padding fully on every sweep. With the 0.02 m
    // default the WalkStairs slide rides the round capsule bottom onto ledges taller than
    // step_height (a 0.3 m ledge with step_height 0.2 m was climbed). 5 mm keeps 5.5's step limit.
    settings.mCharacterPadding = 0.005f;

    u32 index;
    if (!m.free_characters.empty()) {
        index = m.free_characters.back();
        m.free_characters.pop_back();
    } else {
        index = static_cast<u32>(m.characters.size());
        m.characters.emplace_back();
    }
    CharSlot& slot = m.characters[index];
    const u32 generation = slot.generation;
    slot = CharSlot{};
    slot.generation = generation;
    slot.alive = true;
    slot.desc = desc;
    slot.character = new JPH::CharacterVirtual(&settings, to_jph(desc.position), JPH::Quat::sIdentity(),
                                               desc.user_data, m.system.get());
    return CharacterHandle{index, generation};
}

void PhysicsWorld::destroy_character(CharacterHandle handle) {
    Impl& m = *impl_;
    CharSlot* slot = m.find(handle);
    if (slot == nullptr) {
        return;
    }
    slot->character = nullptr;
    slot->alive = false;
    ++slot->generation;
    m.free_characters.push_back(handle.index);
    std::erase_if(m.ecs_characters, [&](const auto& kv) { return kv.second == handle; });
}

void PhysicsWorld::Impl::update_character(CharSlot& slot, const Vec3& desired_velocity, f32 dt, f32 jump_speed) {
    JPH::CharacterVirtual& c = *slot.character;
    const JPH::Vec3 up = JPH::Vec3::sAxisY();

    // Spawned or teleported with the feet below a walkable surface (e.g. a scene authored with a
    // guessed height): CharacterVirtual only resolves shallow penetration, so a capsule buried
    // deeper than its radius drops through terrain. Cast down from the top of the capsule and put
    // the feet on the first upward-facing surface inside the capsule height, once.
    if (!slot.spawn_resolved) {
        slot.spawn_resolved = true;
        const JPH::RVec3 feet = c.GetPosition();
        const JPH::RRayCast ray(feet + up * slot.desc.height, -up * slot.desc.height);
        JPH::RayCastResult hit;
        if (system->GetNarrowPhaseQuery().CastRay(ray, hit, system->GetDefaultBroadPhaseLayerFilter(layers::kMoving),
                                                  system->GetDefaultLayerFilter(layers::kMoving)) &&
            hit.mFraction > 0.0f && hit.mFraction < 1.0f) {
            const JPH::RVec3 point = ray.GetPointOnRay(hit.mFraction);
            JPH::BodyLockRead lock(system->GetBodyLockInterface(), hit.mBodyID);
            if (lock.Succeeded() &&
                lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, point).GetY() >= 0.5f) {
                c.SetPosition(point);
                c.SetLinearVelocity(JPH::Vec3::sZero());
            }
        }
    }
    const JPH::Vec3 gravity = system->GetGravity() * slot.desc.gravity_factor;

    // Moving platforms: refresh the ground velocity from the (kinematic) body under the feet.
    c.UpdateGroundVelocity();
    const JPH::Vec3 ground_velocity = c.GetGroundVelocity();
    const JPH::Vec3 vertical = c.GetLinearVelocity().Dot(up) * up;
    const bool moving_towards_ground = (vertical.GetY() - ground_velocity.GetY()) < 0.1f;
    const bool grounded = c.GetGroundState() == EGroundState::OnGround && moving_towards_ground;
    if (grounded) {
        slot.air_time = 0.0f;
        slot.jumped = false;
    }

    if (jump_speed > 0.0f) {
        slot.jump_buffer_left = slot.desc.jump_buffer;
        slot.buffered_jump_speed = jump_speed;
    }
    const bool jump_requested = slot.jump_buffer_left >= 0.0f;
    const bool can_jump = !slot.jumped && (grounded || slot.air_time <= slot.desc.coyote_time);

    // Standing on walkable ground: follow it; otherwise (air, steep slope) keep the vertical speed
    // so gravity accumulates and steep slopes slide.
    // Walkable ground adds no gravity: accumulating it would creep down slopes below max_slope;
    // ExtendedUpdate's stick-to-floor keeps the character on the ground instead.
    JPH::Vec3 velocity = grounded ? ground_velocity : vertical + gravity * dt;
    if (jump_requested && can_jump) {
        velocity.SetY((grounded ? ground_velocity.GetY() : 0.0f) + slot.buffered_jump_speed);
        slot.jumped = true;
        slot.jump_buffer_left = -1.0f;
    }

    // Horizontal input only; never push into slopes the character cannot walk up.
    const JPH::Vec3 desired = c.CancelVelocityTowardsSteepSlopes(
        JPH::Vec3(desired_velocity.x, 0.0f, desired_velocity.z));
    velocity += desired;
    c.SetLinearVelocity(velocity);

    JPH::CharacterVirtual::ExtendedUpdateSettings update;
    update.mStickToFloorStepDown = JPH::Vec3(0, -slot.desc.step_height, 0);
    update.mWalkStairsStepUp = JPH::Vec3(0, slot.desc.step_height, 0);
    c.ExtendedUpdate(dt, gravity, update, system->GetDefaultBroadPhaseLayerFilter(layers::kMoving),
                     system->GetDefaultLayerFilter(layers::kMoving), JPH::BodyFilter{}, JPH::ShapeFilter{},
                     *temp);

    if (!grounded) {
        slot.air_time = std::min(slot.air_time + dt, kNeverGrounded);
    }
    if (slot.jump_buffer_left >= 0.0f) {
        slot.jump_buffer_left -= dt;
    }
}

Result<void> PhysicsWorld::move_character(CharacterHandle handle, const Vec3& desired_velocity, f32 dt,
                                          f32 jump_speed) {
    Impl& m = *impl_;
    CharSlot* slot = m.find(handle);
    if (slot == nullptr) {
        return make_error(ErrorCode::NotFound, "Invalid character handle.");
    }
    // dt 상한 0.25s: 비정상적으로 큰 값을 거부한다.
    if (!std::isfinite(dt) || !(dt > 0.0f) || dt > 0.25f || !finite_v(desired_velocity) ||
        !std::isfinite(jump_speed) || jump_speed < 0.0f) {
        return make_error(ErrorCode::InvalidArgument,
                          "move_character needs finite velocity, jump >= 0 and dt in (0, 0.25].");
    }
    m.update_character(*slot, desired_velocity, dt, jump_speed);
    return {};
}

Result<void> PhysicsWorld::set_character_position(CharacterHandle handle, const Vec3& feet) {
    Impl& m = *impl_;
    CharSlot* slot = m.find(handle);
    if (slot == nullptr) {
        return make_error(ErrorCode::NotFound, "Invalid character handle.");
    }
    if (!finite_v(feet)) {
        return make_error(ErrorCode::InvalidArgument, "Character position must be finite.");
    }
    slot->character->SetPosition(to_jph(feet));
    slot->character->SetLinearVelocity(JPH::Vec3::sZero());
    slot->spawn_resolved = false;
    slot->air_time = kNeverGrounded;
    slot->jump_buffer_left = -1.0f;
    slot->jumped = false;
    return {};
}

Result<Vec3> PhysicsWorld::character_position(CharacterHandle handle) const {
    const CharSlot* slot = impl_->find(handle);
    if (slot == nullptr) {
        return make_error(ErrorCode::NotFound, "Invalid character handle.");
    }
    return to_glm(JPH::Vec3(slot->character->GetPosition()));
}

Result<CharacterStatus> PhysicsWorld::character_status(CharacterHandle handle) const {
    const CharSlot* slot = impl_->find(handle);
    if (slot == nullptr) {
        return make_error(ErrorCode::NotFound, "Invalid character handle.");
    }
    const JPH::CharacterVirtual& c = *slot->character;
    CharacterStatus s;
    s.position = to_glm(JPH::Vec3(c.GetPosition()));
    s.velocity = to_glm(c.GetLinearVelocity());
    s.ground_normal = to_glm(c.GetGroundNormal());
    s.grounded = c.GetGroundState() == EGroundState::OnGround;
    s.on_steep_slope = c.GetGroundState() == EGroundState::OnSteepGround;
    return s;
}

} // namespace yr::physics

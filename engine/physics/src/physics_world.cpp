#include "physics_impl.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace yr::physics {

PhysicsWorld::PhysicsWorld() : impl_(std::make_unique<Impl>()) {}
PhysicsWorld::~PhysicsWorld() = default;
PhysicsWorld::PhysicsWorld(PhysicsWorld&&) noexcept = default;
PhysicsWorld& PhysicsWorld::operator=(PhysicsWorld&&) noexcept = default;

Result<void> PhysicsWorld::initialize(const PhysicsWorldDesc& desc) {
    if (desc.max_bodies == 0 || desc.max_body_pairs == 0 || desc.max_contact_constraints == 0 ||
        !(desc.fixed_dt > 0.0f)) {
        return make_error(ErrorCode::InvalidArgument, "Invalid PhysicsWorldDesc.");
    }
    Impl& m = *impl_;
    m.shutdown();
    acquire_jolt_global();
    m.initialized = true; // from here shutdown() releases the global reference
    m.desc = desc;
    m.temp = std::make_unique<JPH::TempAllocatorImpl>(16u * 1024u * 1024u);
    if (desc.worker_threads == 0) {
        m.jobs = std::make_unique<JPH::JobSystemSingleThreaded>(JPH::cMaxPhysicsJobs);
    } else {
        m.jobs = std::make_unique<JPH::JobSystemThreadPool>(
            JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, static_cast<int>(desc.worker_threads));
    }
    m.system = std::make_unique<JPH::PhysicsSystem>();
    m.system->Init(desc.max_bodies, 0, desc.max_body_pairs, desc.max_contact_constraints,
                   m.bp_interface, m.object_vs_bp, m.object_pair);
    m.system->SetGravity(to_jph(desc.gravity));
    m.system->SetContactListener(&m.impact_listener);
    return {};
}

void PhysicsWorld::shutdown() {
    if (impl_) {
        impl_->shutdown();
    }
}

Vec3 PhysicsWorld::gravity() const noexcept {
    if (!impl_ || !impl_->initialized || !impl_->system) {
        return impl_ ? impl_->desc.gravity : Vec3{0.0f, -9.81f, 0.0f};
    }
    return to_glm(impl_->system->GetGravity());
}

Result<void> PhysicsWorld::set_gravity(const Vec3& g) {
    if (!finite_v(g)) {
        return make_error(ErrorCode::InvalidArgument, "PhysicsWorld::set_gravity requires finite vector.");
    }
    Impl& m = *impl_;
    m.desc.gravity = g;
    if (!m.initialized || !m.system) {
        return {};
    }
    m.system->SetGravity(to_jph(g));
    JPH::BodyInterface& bi = m.system->GetBodyInterface();
    for (const auto& slot : m.bodies) {
        if (slot.alive && bi.GetMotionType(slot.id) == JPH::EMotionType::Dynamic) {
            bi.ActivateBody(slot.id);
        }
    }
    return {};
}

namespace {

JPH::EMotionType motion_type_of(const std::string& s, bool& ok) {
    ok = true;
    if (s == "static") return JPH::EMotionType::Static;
    if (s == "kinematic") return JPH::EMotionType::Kinematic;
    if (s == "dynamic") return JPH::EMotionType::Dynamic;
    ok = false;
    return JPH::EMotionType::Static;
}

} // namespace

Result<BodyHandle> PhysicsWorld::create_body(const BodyDesc& desc) {
    Impl& m = *impl_;
    if (!m.initialized) {
        return make_error(ErrorCode::InvalidArgument, "PhysicsWorld is not initialized.");
    }
    if (!finite_v(desc.position) || !valid_quat(desc.rotation)) {
        return make_error(ErrorCode::InvalidArgument, "Body position/rotation must be finite (non-zero quaternion).");
    }
    {
        const auto& b = desc.body;
        const auto& cc = desc.collider;
        bool fin = true;
        for (f32 v : {b.mass, b.linear_damping, b.angular_damping, b.gravity_factor, cc.radius, cc.height,
                      cc.friction, cc.restitution, cc.half_extents[0], cc.half_extents[1], cc.half_extents[2]}) {
            fin = fin && std::isfinite(v);
        }
        if (!fin || b.linear_damping < 0.0f || b.angular_damping < 0.0f || cc.friction < 0.0f ||
            cc.restitution < 0.0f) {
            return make_error(ErrorCode::InvalidArgument, "Body/collider values must be finite and non-negative.");
        }
    }
    bool ok = false;
    const JPH::EMotionType motion = motion_type_of(desc.body.motion_type, ok);
    if (!ok) {
        return make_error(ErrorCode::InvalidArgument, "Unknown motion_type.", desc.body.motion_type);
    }
    if (motion == JPH::EMotionType::Dynamic && !(desc.body.mass > 0.0f)) {
        return make_error(ErrorCode::InvalidArgument, "Dynamic body needs mass > 0.");
    }

    const ecs::Collider& c = desc.collider;
    ShapeInfo info;
    JPH::ShapeRefC shape;
    if (c.shape == "box") {
        const Vec3 he(c.half_extents[0], c.half_extents[1], c.half_extents[2]);
        if (!(he.x > 0.0f && he.y > 0.0f && he.z > 0.0f)) {
            return make_error(ErrorCode::InvalidArgument, "Box half_extents must be > 0.");
        }
        info = {ShapeInfo::Kind::Box, he, 0.0f, 0.0f};
        const f32 convex = std::min(0.05f, std::min({he.x, he.y, he.z}));
        shape = new JPH::BoxShape(to_jph(he), convex);
    } else if (c.shape == "sphere") {
        if (!(c.radius > 0.0f)) {
            return make_error(ErrorCode::InvalidArgument, "Sphere radius must be > 0.");
        }
        info = {ShapeInfo::Kind::Sphere, Vec3(0.0f), c.radius, 0.0f};
        shape = new JPH::SphereShape(c.radius);
    } else if (c.shape == "capsule") {
        if (!(c.radius > 0.0f) || !(c.height > 0.0f)) {
            return make_error(ErrorCode::InvalidArgument, "Capsule radius/height must be > 0.");
        }
        // Collider::height is the cylinder segment length between the two hemisphere centers.
        info = {ShapeInfo::Kind::Capsule, Vec3(0.0f), c.radius, 0.5f * c.height};
        shape = new JPH::CapsuleShape(0.5f * c.height, c.radius);
    } else if (c.shape == "mesh" || c.shape == "convex") {
        if (c.shape == "mesh" && motion == JPH::EMotionType::Dynamic) {
            return make_error(ErrorCode::InvalidArgument, "Mesh colliders cannot be dynamic (use convex).");
        }
        if (desc.mesh_key.empty()) {
            return make_error(ErrorCode::InvalidArgument, "Mesh/convex collider needs a MeshRenderer.mesh.");
        }
        if (!finite_v(desc.scale) || std::abs(desc.scale.x * desc.scale.y * desc.scale.z) < 1e-12f) {
            return make_error(ErrorCode::InvalidArgument, "Mesh collider scale must be finite and non-zero.");
        }
        auto built = m.build_model_shape(desc.mesh_key, c.shape == "convex", desc.scale);
        if (!built) {
            return std::unexpected(built.error());
        }
        info = {ShapeInfo::Kind::Mesh, Vec3(0.0f), 0.0f, 0.0f};
        shape = *built;
    } else {
        return make_error(ErrorCode::InvalidArgument, "Unknown collider shape.", c.shape);
    }

    if (const Vec3 center(c.center[0], c.center[1], c.center[2]); center != Vec3(0.0f)) {
        // Item 195: shape offset from the entity origin (mesh shapes already bake their nodes).
        if (!finite_v(center)) return make_error(ErrorCode::InvalidArgument, "Collider.center must be finite.");
        auto offset = JPH::RotatedTranslatedShapeSettings(to_jph(center), JPH::Quat::sIdentity(), shape).Create();
        if (offset.HasError()) return make_error(ErrorCode::InvalidArgument, "Collider.center offset failed.", offset.GetError().c_str());
        shape = offset.Get();
    }
        if (!desc.collides && motion == JPH::EMotionType::Static) {
        return make_error(ErrorCode::InvalidArgument, "Non-colliding bodies must be kinematic or dynamic.");
    }
    const auto group = layers::from_group(c.group);
    if (!c.group.empty() && !group) {
        return make_error(ErrorCode::InvalidArgument, "Unknown Collider.group.", c.group);
    }
    JPH::ObjectLayer object_layer = motion == JPH::EMotionType::Static ? layers::kNonMoving : layers::kMoving;
    if (group && (motion != JPH::EMotionType::Static || *group == layers::kAiSensor)) object_layer = *group;
    if (!desc.collides) object_layer = layers::kNoCollide;
    JPH::BodyCreationSettings settings(shape, to_jph(desc.position), to_jph(desc.rotation), motion, object_layer);
    settings.mFriction = c.friction;
    settings.mRestitution = c.restitution;
    settings.mLinearDamping = desc.body.linear_damping;
    settings.mAngularDamping = desc.body.angular_damping;
    settings.mGravityFactor = desc.body.gravity_factor;
    settings.mAllowSleeping = desc.body.allow_sleeping;
    settings.mIsSensor = c.is_trigger;
    settings.mEnhancedInternalEdgeRemoval = c.enhanced_edges;
    settings.mUserData = desc.user_data;
    if (desc.motion.ccd) {
        settings.mMotionQuality = JPH::EMotionQuality::LinearCast;
    }
    if (std::isfinite(desc.motion.max_linear_velocity) && desc.motion.max_linear_velocity > 0.0f) {
        settings.mMaxLinearVelocity = desc.motion.max_linear_velocity;
    }
    if (std::isfinite(desc.motion.max_angular_velocity) && desc.motion.max_angular_velocity > 0.0f) {
        settings.mMaxAngularVelocity = desc.motion.max_angular_velocity;
    }
    if (motion == JPH::EMotionType::Dynamic) {
        settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        settings.mMassPropertiesOverride.mMass = desc.body.mass;
    } else if (motion == JPH::EMotionType::Kinematic && info.kind == ShapeInfo::Kind::Mesh) {
        // Triangle meshes have no volume: give kinematic mesh bodies explicit unit mass/inertia.
        settings.mOverrideMassProperties = JPH::EOverrideMassProperties::MassAndInertiaProvided;
        settings.mMassPropertiesOverride.SetMassAndInertiaOfSolidBox(JPH::Vec3::sReplicate(1.0f), 1.0f);
    }

    JPH::BodyInterface& bi = m.system->GetBodyInterface();
    const JPH::BodyID id = bi.CreateAndAddBody(
        settings, motion == JPH::EMotionType::Static ? JPH::EActivation::DontActivate
                                                     : JPH::EActivation::Activate);
    if (id.IsInvalid()) {
        return make_error(ErrorCode::OutOfMemory, "Jolt body limit reached.");
    }

    return m.add_body_slot(id, desc.user_data, info, desc.collides ? desc.collider.layer : 0u);
}

BodyHandle PhysicsWorld::Impl::add_body_slot(JPH::BodyID id, u64 user_data, const ShapeInfo& info, u32 layer) {
    u32 index;
    if (!free_bodies.empty()) {
        index = free_bodies.back();
        free_bodies.pop_back();
    } else {
        index = static_cast<u32>(bodies.size());
        bodies.emplace_back();
    }
    BodySlot& slot = bodies[index];
    slot = BodySlot{.id = id, .generation = slot.generation, .alive = true, .user_data = user_data,
                    .shape = info, .layer = layer};
    id_to_slot[id.GetIndexAndSequenceNumber()] = index;
    return BodyHandle{index, slot.generation};
}

void PhysicsWorld::Impl::remove_body(BodyHandle handle) {
    BodySlot* slot = find(handle);
    if (slot == nullptr) {
        return;
    }
    remove_constraints_of(handle); // joints hold raw Body pointers: they go first
    JPH::BodyInterface& bi = system->GetBodyInterface();
    bi.RemoveBody(slot->id);
    bi.DestroyBody(slot->id);
    id_to_slot.erase(slot->id.GetIndexAndSequenceNumber());
    slot->alive = false;
    ++slot->generation;
    free_bodies.push_back(handle.index);
}

void PhysicsWorld::destroy_body(BodyHandle handle) {
    impl_->remove_body(handle);
    std::erase_if(impl_->ecs_bodies, [&](const auto& kv) { return kv.second == handle; });
}

Result<BodyState> PhysicsWorld::body_state(BodyHandle handle) const {
    const Impl& m = *impl_;
    const BodySlot* slot = m.find(handle);
    if (slot == nullptr) {
        return make_error(ErrorCode::NotFound, "Invalid body handle.");
    }
    const JPH::BodyInterface& bi = m.system->GetBodyInterface();
    BodyState s;
    s.position = to_glm(bi.GetPosition(slot->id));
    s.rotation = to_glm(bi.GetRotation(slot->id));
    s.linear_velocity = to_glm(bi.GetLinearVelocity(slot->id));
    s.angular_velocity = to_glm(bi.GetAngularVelocity(slot->id));
    s.active = bi.IsActive(slot->id);
    return s;
}

Result<void> PhysicsWorld::set_body_transform(BodyHandle handle, const Vec3& position,
                                              const Quat& rotation) {
    Impl& m = *impl_;
    const BodySlot* slot = m.find(handle);
    if (slot == nullptr) {
        return make_error(ErrorCode::NotFound, "Invalid body handle.");
    }
    if (!finite_v(position) || !valid_quat(rotation)) {
        return make_error(ErrorCode::InvalidArgument, "Transform must be finite (non-zero quaternion).");
    }
    m.system->GetBodyInterface().SetPositionAndRotation(slot->id, to_jph(position), to_jph(rotation),
                                                        JPH::EActivation::Activate);
    return {};
}

Result<void> PhysicsWorld::set_kinematic_target(BodyHandle handle, const Vec3& position,
                                                const Quat& rotation) {
    Impl& m = *impl_;
    BodySlot* slot = m.find(handle);
    if (slot == nullptr) {
        return make_error(ErrorCode::NotFound, "Invalid body handle.");
    }
    if (!finite_v(position) || !valid_quat(rotation)) {
        return make_error(ErrorCode::InvalidArgument, "Kinematic target must be finite (non-zero quaternion).");
    }
    if (m.system->GetBodyInterface().GetMotionType(slot->id) != JPH::EMotionType::Kinematic) {
        return make_error(ErrorCode::InvalidArgument, "set_kinematic_target needs a kinematic body.");
    }
    slot->has_target = true;
    slot->target_position = position;
    slot->target_rotation = rotation;
    return {};
}

void PhysicsWorld::Impl::apply_kinematic_targets(f32 dt) {
    JPH::BodyInterface& bi = system->GetBodyInterface();
    for (BodySlot& s : bodies) {
        if (!s.alive) {
            continue;
        }
        if (s.has_target) {
            bi.MoveKinematic(s.id, to_jph(s.target_position), to_jph(s.target_rotation), dt);
            s.has_target = false;
            s.moved_last_step = true;
        } else if (s.moved_last_step) {
            // No new target: stop instead of drifting with the last MoveKinematic velocity.
            bi.SetLinearAndAngularVelocity(s.id, JPH::Vec3::sZero(), JPH::Vec3::sZero());
            s.moved_last_step = false;
        }
    }
}

void PhysicsWorld::set_mesh_provider(MeshProvider provider) {
    impl_->mesh_provider = std::move(provider);
}

Result<void> PhysicsWorld::step(f32 dt) {
    Impl& m = *impl_;
    if (!m.initialized) {
        return make_error(ErrorCode::InvalidArgument, "PhysicsWorld is not initialized.");
    }
    if (!std::isfinite(dt) || !(dt > 0.0f)) {
        return make_error(ErrorCode::InvalidArgument, "step dt must be finite and > 0.");
    }
    // Sub-step so that each collision step is at most fixed_dt (deterministic for equal inputs).
    // 한 호출당 substep 상한 16회, 초과하는 dt는 거부한다.
    constexpr int kMaxSteps = 16;
    const f32 raw_steps = std::ceil(dt / m.desc.fixed_dt - 1e-3f);
    if (!(raw_steps <= static_cast<f32>(kMaxSteps))) {
        return make_error(ErrorCode::InvalidArgument, "step dt exceeds the maximum of 16 substeps.");
    }
    const int steps = std::max(1, static_cast<int>(raw_steps));
    // Kinematic bodies first (their velocity is the characters' ground velocity), then ECS
    // characters, then the rigid-body world (Jolt CharacterVirtual sample order).
    m.apply_kinematic_targets(dt);
    const f32 sub_dt = dt / static_cast<f32>(steps);
    for (int i = 0; i < steps; ++i) {
        for (CharSlot& c : m.characters) {
            if (c.alive && c.entity != 0 && c.controller.enabled) {
                m.update_character(c, c.pending_velocity, sub_dt, i == 0 ? c.pending_jump : 0.0f);
            }
        }
    }
    for (CharSlot& c : m.characters) {
        c.pending_velocity = Vec3(0.0f);
        c.pending_jump = 0.0f;
    }
    m.impact_listener.raw.clear();
    const JPH::EPhysicsUpdateError err = m.system->Update(dt, steps, m.temp.get(), m.jobs.get());
    m.resolve_impacts();
    if (err != JPH::EPhysicsUpdateError::None) {
        return make_error(ErrorCode::Unknown, "Jolt update reported an error.",
                          std::to_string(static_cast<u32>(err)));
    }
    return {};
}

u64 PhysicsWorld::state_hash() const {
    const Impl& m = *impl_;
    u64 h = 14695981039346656037ull; // FNV-1a 64 offset basis
    const auto mix = [&h](f32 v) {
        u32 bits;
        std::memcpy(&bits, &v, sizeof bits);
        for (int i = 0; i < 4; ++i) {
            h = (h ^ ((bits >> (8 * i)) & 0xFFu)) * 1099511628211ull;
        }
    };
    if (!m.initialized) {
        return h;
    }
    const JPH::BodyInterface& bi = m.system->GetBodyInterface();
    for (const BodySlot& s : m.bodies) { // slot (creation) order
        if (!s.alive) {
            continue;
        }
        const JPH::Vec3 p = bi.GetPosition(s.id);
        const JPH::Quat q = bi.GetRotation(s.id);
        const JPH::Vec3 lv = bi.GetLinearVelocity(s.id);
        const JPH::Vec3 av = bi.GetAngularVelocity(s.id);
        for (f32 v : {p.GetX(), p.GetY(), p.GetZ(), q.GetX(), q.GetY(), q.GetZ(), q.GetW(),
                      lv.GetX(), lv.GetY(), lv.GetZ(), av.GetX(), av.GetY(), av.GetZ()}) {
            mix(v);
        }
    }
    for (const CharSlot& c : m.characters) { // slot order
        if (!c.alive) {
            continue;
        }
        const JPH::Vec3 p(c.character->GetPosition());
        const JPH::Vec3 v = c.character->GetLinearVelocity();
        for (f32 x : {p.GetX(), p.GetY(), p.GetZ(), v.GetX(), v.GetY(), v.GetZ(),
                      static_cast<f32>(c.character->GetGroundState()), c.air_time}) {
            mix(x);
        }
    }
    return h;
}

} // namespace yr::physics

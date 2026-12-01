#include "yunreal/physics/physics_world.hpp"

#include <Jolt/Jolt.h>

#include <Jolt/Physics/PhysicsSystem.h>

namespace yr::physics {

// Wave 2 (p3-physics-audio) replaces these stubs with the real Jolt implementation.
struct PhysicsWorld::Impl {
    PhysicsWorldDesc desc;
    bool initialized = false;
};

namespace {
std::unexpected<Error> stub_error() {
    return make_error(ErrorCode::NotImplemented, "PhysicsWorld is a Phase 3 Stage 1 stub.");
}
} // namespace

PhysicsWorld::PhysicsWorld() : impl_(std::make_unique<Impl>()) {}
PhysicsWorld::~PhysicsWorld() = default;
PhysicsWorld::PhysicsWorld(PhysicsWorld&&) noexcept = default;
PhysicsWorld& PhysicsWorld::operator=(PhysicsWorld&&) noexcept = default;

Result<void> PhysicsWorld::initialize(const PhysicsWorldDesc& desc) {
    if (desc.max_bodies == 0 || desc.fixed_dt <= 0.0f) {
        return make_error(ErrorCode::InvalidArgument, "Invalid PhysicsWorldDesc.");
    }
    impl_->desc = desc;
    impl_->initialized = true;
    return {};
}

void PhysicsWorld::shutdown() {
    impl_->initialized = false;
}

Result<BodyHandle> PhysicsWorld::create_body(const BodyDesc&) { return stub_error(); }
void PhysicsWorld::destroy_body(BodyHandle) {}
Result<BodyState> PhysicsWorld::body_state(BodyHandle) const { return stub_error(); }
Result<void> PhysicsWorld::set_body_transform(BodyHandle, const Vec3&, const Quat&) { return stub_error(); }
Result<u32> PhysicsWorld::sync_from_ecs(ecs::World&) { return stub_error(); }
Result<void> PhysicsWorld::sync_to_ecs(ecs::World&) const { return stub_error(); }
Result<void> PhysicsWorld::step(f32) { return stub_error(); }
u64 PhysicsWorld::state_hash() const { return 0; }
std::optional<RayHit> PhysicsWorld::raycast(const Vec3&, const Vec3&, f32) const { return std::nullopt; }
Result<CharacterHandle> PhysicsWorld::create_character(const CharacterDesc&) { return stub_error(); }
Result<void> PhysicsWorld::move_character(CharacterHandle, const Vec3&, f32) { return stub_error(); }
Result<Vec3> PhysicsWorld::character_position(CharacterHandle) const { return stub_error(); }
std::vector<DebugLine> PhysicsWorld::collect_debug_lines() const { return {}; }

} // namespace yr::physics

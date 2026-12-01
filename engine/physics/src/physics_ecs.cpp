#include "physics_impl.hpp"

namespace yr::physics {

namespace {
Quat euler_deg_to_quat(const std::array<f32, 3>& deg) {
    return Quat(glm::radians(Vec3(deg[0], deg[1], deg[2])));
}
} // namespace

Result<u32> PhysicsWorld::sync_from_ecs(ecs::World& world) {
    Impl& m = *impl_;
    u32 created = 0;
    std::optional<Error> failure;
    world.raw().each([&](flecs::entity e, const ecs::RigidBody& body, const ecs::Collider& collider,
                         const ecs::Transform& transform) {
        if (m.ecs_bodies.contains(e.id()) || failure) {
            return;
        }
        BodyDesc desc;
        desc.body = body;
        desc.collider = collider;
        desc.position = Vec3(transform.position[0], transform.position[1], transform.position[2]);
        desc.rotation = euler_deg_to_quat(transform.rotation_euler_deg);
        desc.user_data = e.id();
        auto handle = create_body(desc);
        if (!handle) {
            failure = handle.error();
            return;
        }
        m.ecs_bodies[e.id()] = *handle;
        ++created;
    });
    if (failure) {
        return std::unexpected<Error>(*failure);
    }
    return created;
}

Result<void> PhysicsWorld::sync_to_ecs(ecs::World& world) const {
    const Impl& m = *impl_;
    for (const auto& [entity_id, handle] : m.ecs_bodies) {
        const BodySlot* slot = m.find(handle);
        flecs::entity e(world.raw(), entity_id);
        if (slot == nullptr || !e.is_alive() || !e.has<ecs::Transform>()) {
            continue;
        }
        const JPH::BodyInterface& bi = m.system->GetBodyInterface();
        if (bi.GetMotionType(slot->id) != JPH::EMotionType::Dynamic) {
            continue; // static/kinematic transforms are owned by the ECS
        }
        ecs::Transform t = e.get<ecs::Transform>();
        const Vec3 p = to_glm(bi.GetPosition(slot->id));
        const Vec3 r = glm::degrees(glm::eulerAngles(to_glm(bi.GetRotation(slot->id))));
        t.position = {p.x, p.y, p.z};
        t.rotation_euler_deg = {r.x, r.y, r.z};
        e.set<ecs::Transform>(t);
    }
    return {};
}

} // namespace yr::physics

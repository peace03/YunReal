#include "physics_impl.hpp"

#include "yunreal/ecs/transform_math.hpp"

namespace yr::physics {

Result<u32> PhysicsWorld::sync_from_ecs(ecs::World& world) {
    Impl& m = *impl_;
    if (!m.initialized) {
        return make_error(ErrorCode::InvalidArgument, "PhysicsWorld is not initialized.");
    }
    // 삭제되었거나 RigidBody/Collider가 제거된 엔티티의 바디를 정리한다.
    std::vector<BodyHandle> stale;
    for (const auto& [entity_id, handle] : m.ecs_bodies) {
        flecs::entity e(world.raw(), entity_id);
        if (!e.is_alive() || !e.has<ecs::RigidBody>() || !e.has<ecs::Collider>()) {
            stale.push_back(handle);
        }
    }
    for (BodyHandle h : stale) {
        destroy_body(h);
    }

    u32 created = 0;
    std::optional<Error> failure;
    // 실패한 엔티티는 건너뛰되 순회는 계속하고 첫 오류만 보고한다 (정상 엔티티 차단 방지).
    world.raw().each([&](flecs::entity e, const ecs::RigidBody& body, const ecs::Collider& collider,
                         const ecs::Transform& transform) {
        if (const auto it = m.ecs_bodies.find(e.id()); it != m.ecs_bodies.end()) {
            // Kinematic bodies are owned by the ECS (scripts/animation): follow its pose each
            // sync, otherwise colliders and triggers stay frozen at their spawn position.
            const BodySlot* slot = m.find(it->second);
            JPH::BodyInterface& bi = m.system->GetBodyInterface();
            if (slot != nullptr && bi.GetMotionType(slot->id) == JPH::EMotionType::Kinematic) {
                bi.SetPositionAndRotation(
                    slot->id,
                    to_jph(Vec3(transform.position[0], transform.position[1], transform.position[2])),
                    to_jph(ecs::euler_yxz_deg_to_quat(transform.rotation_euler_deg)),
                    JPH::EActivation::Activate);
            }
            return;
        }
        BodyDesc desc;
        desc.body = body;
        desc.collider = collider;
        desc.position = Vec3(transform.position[0], transform.position[1], transform.position[2]);
        desc.rotation = ecs::euler_yxz_deg_to_quat(transform.rotation_euler_deg);
        desc.user_data = e.id();
        auto handle = create_body(desc);
        if (!handle) {
            if (!failure) failure = handle.error();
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
    if (!m.initialized) {
        return {};
    }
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
        t.position = {p.x, p.y, p.z};
        t.rotation_euler_deg = ecs::quat_to_euler_yxz_deg(to_glm(bi.GetRotation(slot->id)));
        e.set<ecs::Transform>(t);
    }
    return {};
}

} // namespace yr::physics

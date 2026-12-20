#include "physics_impl.hpp"

#include "yunreal/ecs/transform_math.hpp"

#include <cstring>

namespace yr::physics {

namespace {

/// ECS kinematic poses further than this from the body teleport instead of sweeping, so a
/// respawn never flings what stands on (or near) the body.
constexpr f32 kKinematicTeleportDistance = 2.0f;

[[nodiscard]] bool is_mesh_collider(const ecs::Collider& c) {
    return c.shape == "mesh" || c.shape == "convex";
}

struct EntityPose {
    Vec3 position{0.0f};
    Quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    Vec3 scale{1.0f};
};

[[nodiscard]] bool has_parent(flecs::entity e) {
    return e.target(flecs::ChildOf).is_valid();
}

/// World pose of the entity (parents applied). Primitive shapes ignore scale; mesh and convex
/// colliders keep the signed world scale (mirroring and zero scale are not normalized away, unlike
/// ecs::decompose_matrix) so create_body can mirror or reject them.
[[nodiscard]] EntityPose pose_of(flecs::entity e, const ecs::Transform& tr, const ecs::Collider& c) {
    if (!is_mesh_collider(c) && !has_parent(e)) {
        return {Vec3(tr.position[0], tr.position[1], tr.position[2]),
                ecs::euler_yxz_deg_to_quat(tr.rotation_euler_deg), Vec3(1.0f)};
    }
    const Trs w = decompose_trs(ecs::world_matrix(e, tr));
    return {w.t, w.r, is_mesh_collider(c) ? w.s : Vec3(1.0f)};
}

/// Inputs that decide whether create_body succeeds, as raw bytes (NaN compares equal to itself).
[[nodiscard]] std::string body_signature(const BodyDesc& d) {
    std::string sig = d.collider.shape + '\n' + d.mesh_key + '\n' + d.body.motion_type + '\n' + d.collider.group + '\n';
    const auto put = [&sig](f32 v) { sig.append(reinterpret_cast<const char*>(&v), sizeof v); };
    for (f32 v : {d.collider.half_extents[0], d.collider.half_extents[1], d.collider.half_extents[2],
                  d.collider.radius, d.collider.height, d.body.mass, d.scale.x, d.scale.y, d.scale.z,
                  d.collider.center[0], d.collider.center[1], d.collider.center[2]}) {
        put(v);
    }
    return sig;
}

/// Pre-validates a CharacterController (NaN-safe: every comparison is written so NaN fails).
[[nodiscard]] bool valid_controller(const ecs::CharacterController& cc, const Vec3& feet) {
    for (f32 v : {cc.radius, cc.height, cc.max_slope_deg, cc.step_height, cc.eye_height, cc.gravity_factor,
                  cc.coyote_time, cc.jump_buffer}) {
        if (!std::isfinite(v)) {
            return false;
        }
    }
    return finite_v(feet) && cc.radius > 0.0f && cc.height > 2.0f * cc.radius && cc.max_slope_deg >= 0.0f &&
           cc.max_slope_deg <= 90.0f && cc.step_height >= 0.0f && cc.coyote_time >= 0.0f && cc.jump_buffer >= 0.0f;
}

[[nodiscard]] bool same_character_shape(const ecs::CharacterController& a, const ecs::CharacterController& b) {
    return a.radius == b.radius && a.height == b.height && a.max_slope_deg == b.max_slope_deg;
}

[[nodiscard]] CharacterDesc character_desc_of(const ecs::CharacterController& cc, const Vec3& feet, u64 entity) {
    return CharacterDesc{.height = cc.height,
                         .radius = cc.radius,
                         .max_slope_deg = cc.max_slope_deg,
                         .step_height = cc.step_height,
                         .gravity_factor = cc.gravity_factor,
                         .coyote_time = cc.coyote_time,
                         .jump_buffer = cc.jump_buffer,
                         .position = feet,
                         .user_data = entity};
}

} // namespace

Result<u32> PhysicsWorld::sync_from_ecs(ecs::World& world) {
    Impl& m = *impl_;
    if (!m.initialized) {
        return make_error(ErrorCode::InvalidArgument, "PhysicsWorld is not initialized.");
    }
    // 삭제되었거나 RigidBody/Collider가 제거된 엔티티의 바디를 정리한다.
    std::vector<BodyHandle> stale;
    for (const auto& [entity_id, handle] : m.ecs_bodies) {
        flecs::entity e(world.raw(), entity_id);
        if (!e.is_alive() || !e.has<ecs::Collider>() ||
            (!e.has<ecs::RigidBody>() && !is_mesh_collider(e.get<ecs::Collider>()))) {
            stale.push_back(handle);
        }
    }
    for (BodyHandle h : stale) {
        destroy_body(h);
    }
    std::erase_if(m.failed_bodies, [&world](const auto& kv) { return !flecs::entity(world.raw(), kv.first).is_alive(); });
    std::erase_if(m.failed_characters, [&world](u64 id) { return !flecs::entity(world.raw(), id).is_alive(); });

    u32 created = 0;
    std::optional<Error> failure;
    // 실패한 엔티티는 건너뛰되 순회는 계속하고 첫 오류만 보고한다 (정상 엔티티 차단 방지).
    // 실패 입력은 기록해 두고, 입력이 바뀌기 전까지 재시도·재보고·자산 재로드를 하지 않는다.
    // RigidBody + Collider; mesh/convex colliders without a RigidBody are static.
    world.raw().each([&](flecs::entity e, const ecs::Collider& collider, const ecs::Transform& transform) {
        const bool has_body = e.has<ecs::RigidBody>();
        if (!has_body && !is_mesh_collider(collider)) {
            return;
        }
        const EntityPose pose = pose_of(e, transform, collider);
        const Vec3& position = pose.position;
        const Quat& rotation = pose.rotation;
        if (const auto it = m.ecs_bodies.find(e.id()); it != m.ecs_bodies.end()) {
            // Kinematic bodies are owned by the ECS (scripts/animation): follow its pose each
            // sync, otherwise colliders and triggers stay frozen at their spawn position. Small
            // moves sweep through MoveKinematic in the next step (carrying characters); large
            // jumps teleport immediately.
            BodySlot* slot = m.find(it->second);
            JPH::BodyInterface& bi = m.system->GetBodyInterface();
            if (slot != nullptr && bi.GetMotionType(slot->id) == JPH::EMotionType::Kinematic &&
                finite_v(position) && valid_quat(rotation)) {
                const Vec3 current = to_glm(bi.GetPosition(slot->id));
                if (glm::length(position - current) > kKinematicTeleportDistance) {
                    bi.SetPositionAndRotation(slot->id, to_jph(position), to_jph(rotation),
                                              JPH::EActivation::Activate);
                    bi.SetLinearAndAngularVelocity(slot->id, JPH::Vec3::sZero(), JPH::Vec3::sZero());
                    slot->has_target = false;
                } else {
                    slot->has_target = true;
                    slot->target_position = position;
                    slot->target_rotation = rotation;
                }
            }
            return;
        }
        BodyDesc desc;
        desc.body = has_body ? e.get<ecs::RigidBody>() : ecs::RigidBody{.motion_type = "static"};
        desc.collider = collider;
        if (desc.collider.group.empty() && desc.body.motion_type != "static" && e.has<ecs::Interactable>()) {
            desc.collider.group = "interactable";
        }
        desc.motion.ccd = desc.body.ccd;
        desc.scale = pose.scale;
        if (is_mesh_collider(collider) && !collider.mesh.empty()) {
            desc.mesh_key = collider.mesh; // Item 195: conditioned collision model
        } else if (is_mesh_collider(collider) && e.has<ecs::MeshRenderer>()) {
            desc.mesh_key = e.get<ecs::MeshRenderer>().mesh; // empty -> rejected, never a sphere
        }
        desc.position = position;
        desc.rotation = rotation;
        desc.user_data = e.id();
        std::string signature = body_signature(desc);
        if (const auto f = m.failed_bodies.find(e.id()); f != m.failed_bodies.end() && f->second == signature) {
            return; // known failure with unchanged inputs
        }
        auto handle = create_body(desc);
        if (!handle) {
            m.failed_bodies[e.id()] = std::move(signature);
            if (!failure) {
                failure = handle.error();
                failure->message += " (entity " + std::string(e.name().c_str()) + ")";
            }
            return;
        }
        m.failed_bodies.erase(e.id());
        m.ecs_bodies[e.id()] = *handle;
        ++created;
    });

    if (auto terrain_err = m.sync_terrains(world, created); terrain_err && !failure) {
        failure = std::move(terrain_err);
    }

    // Characters: create/destroy with their CharacterController, detect teleports and read input.
    std::vector<CharacterHandle> stale_chars;
    for (const auto& [entity_id, handle] : m.ecs_characters) {
        flecs::entity e(world.raw(), entity_id);
        if (!e.is_alive() || !e.has<ecs::CharacterController>() || !e.has<ecs::Transform>()) {
            stale_chars.push_back(handle);
        }
    }
    for (CharacterHandle h : stale_chars) {
        destroy_character(h);
    }
    world.raw().each([&](flecs::entity e, const ecs::CharacterController& cc, const ecs::Transform& tr) {
        const Vec3 feet(tr.position[0], tr.position[1] - cc.eye_height, tr.position[2]);
        if (!valid_controller(cc, feet)) {
            // Skipped (an existing character keeps its last valid parameters); reported once.
            if (m.failed_characters.insert(e.id()).second && !failure) {
                failure = Error{.code = ErrorCode::InvalidArgument,
                                .message = "Invalid CharacterController values (entity " +
                                           std::string(e.name().c_str()) + ")."};
            }
            return;
        }
        m.failed_characters.erase(e.id());
        CharSlot* slot = nullptr;
        if (const auto it = m.ecs_characters.find(e.id()); it != m.ecs_characters.end()) {
            slot = m.find(it->second);
            if (slot != nullptr && !same_character_shape(slot->controller, cc)) {
                destroy_character(it->second); // shape changed: rebuild below
                slot = nullptr;
            }
        }
        if (slot == nullptr) {
            auto handle = create_character(character_desc_of(cc, feet, e.id()));
            if (!handle) {
                if (m.failed_characters.insert(e.id()).second && !failure) failure = handle.error();
                return;
            }
            m.ecs_characters[e.id()] = *handle;
            slot = m.find(*handle);
            slot->entity = e.id();
        }
        const CharacterDesc d = character_desc_of(cc, feet, e.id());
        slot->controller = cc;
        slot->desc.step_height = d.step_height;
        slot->desc.gravity_factor = d.gravity_factor;
        slot->desc.coyote_time = d.coyote_time;
        slot->desc.jump_buffer = d.jump_buffer;
        if (!cc.enabled) {
            return; // the Transform is script-owned until re-enabled (then teleported to it)
        }
        // Teleport when the Transform differs from what sync_to_ecs last wrote.
        const auto expected = character_transform_position(to_glm(JPH::Vec3(slot->character->GetPosition())),
                                                           cc.eye_height);
        if (std::memcmp(expected.data(), tr.position.data(), sizeof(expected)) != 0) {
            (void)set_character_position(CharacterHandle{static_cast<u32>(slot - m.characters.data()),
                                                         slot->generation},
                                         feet);
        }
        if (e.has<ecs::CharacterInput>()) {
            const ecs::CharacterInput& in = e.get<ecs::CharacterInput>();
            const Vec3 v(in.velocity[0], 0.0f, in.velocity[2]);
            slot->pending_velocity = finite_v(v) ? v : Vec3(0.0f);
            slot->pending_jump = (std::isfinite(in.jump_speed) && in.jump_speed > 0.0f) ? in.jump_speed : 0.0f;
        }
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
        Vec3 p = to_glm(bi.GetPosition(slot->id));
        Quat q = to_glm(bi.GetRotation(slot->id));
        if (has_parent(e)) {
            // The body pose is world space: write it back relative to the parents, otherwise the
            // parent transform is applied twice on the next sync.
            const Mat4 parent_world = ecs::world_matrix(e, ecs::Transform{});
            const Trs local = decompose_trs(glm::inverse(parent_world) * (glm::translate(Mat4(1.0f), p) *
                                                                          glm::mat4_cast(q)));
            p = local.t;
            q = local.r;
        }
        t.position = {p.x, p.y, p.z};
        t.rotation_euler_deg = ecs::quat_to_euler_yxz_deg(q);
        e.set<ecs::Transform>(t);
    }
    for (const auto& [entity_id, handle] : m.ecs_characters) {
        const CharSlot* slot = m.find(handle);
        flecs::entity e(world.raw(), entity_id);
        if (slot == nullptr || !e.is_alive()) {
            continue;
        }
        e.remove<ecs::CharacterInput>(); // input is per step: no call = no movement
        const JPH::CharacterVirtual& c = *slot->character;
        ecs::CharacterState state;
        if (slot->controller.enabled) {
            const Vec3 feet = to_glm(JPH::Vec3(c.GetPosition()));
            if (e.has<ecs::Transform>()) {
                ecs::Transform t = e.get<ecs::Transform>();
                t.position = character_transform_position(feet, slot->controller.eye_height);
                e.set<ecs::Transform>(t);
            }
            const Vec3 v = to_glm(c.GetLinearVelocity());
            const Vec3 n = to_glm(c.GetGroundNormal());
            state.grounded = c.GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround;
            state.on_steep_slope = c.GetGroundState() == JPH::CharacterVirtual::EGroundState::OnSteepGround;
            state.velocity = {v.x, v.y, v.z};
            state.ground_normal = {n.x, n.y, n.z};
        }
        e.set<ecs::CharacterState>(state);
    }
    return {};
}

} // namespace yr::physics

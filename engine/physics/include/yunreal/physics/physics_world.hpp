#pragma once

#include "yunreal/core/handle.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/world.hpp"

#include <memory>
#include <optional>
#include <vector>

namespace yr::physics {

struct BodyTag;
struct CharacterTag;
using BodyHandle = Handle<BodyTag>;
using CharacterHandle = Handle<CharacterTag>;

struct PhysicsWorldDesc {
    u32 max_bodies = 4096;
    u32 max_body_pairs = 16384;
    u32 max_contact_constraints = 8192;
    u32 worker_threads = 0; // 0 = single-threaded deterministic stepping
    Vec3 gravity{0.0f, -9.81f, 0.0f};
    f32 fixed_dt = 1.0f / 60.0f;
};

struct BodyDesc {
    ecs::RigidBody body;
    ecs::Collider collider;
    Vec3 position{0.0f};
    Quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    u64 user_data = 0; // typically a flecs entity id
};

struct BodyState {
    Vec3 position{0.0f};
    Quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    Vec3 linear_velocity{0.0f};
    Vec3 angular_velocity{0.0f};
    bool active = false;
};

struct RayHit {
    BodyHandle body{};
    u64 user_data = 0;
    Vec3 point{0.0f};
    Vec3 normal{0.0f, 1.0f, 0.0f};
    f32 distance = 0.0f;
};

struct CharacterDesc {
    f32 height = 1.8f;
    f32 radius = 0.3f;
    f32 max_slope_deg = 45.0f;
    f32 step_height = 0.4f;
    Vec3 position{0.0f};
};

struct DebugLine {
    Vec3 from{0.0f};
    Vec3 to{0.0f};
    u32 color_rgba = 0x00FF00FFu;
};

/// Deterministic Jolt physics world (Jolt types are hidden behind Impl).
class PhysicsWorld {
public:
    PhysicsWorld();
    ~PhysicsWorld();

    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;
    PhysicsWorld(PhysicsWorld&&) noexcept;
    PhysicsWorld& operator=(PhysicsWorld&&) noexcept;

    [[nodiscard]] Result<void> initialize(const PhysicsWorldDesc& desc = {});
    void shutdown();

    [[nodiscard]] Result<BodyHandle> create_body(const BodyDesc& desc);
    void destroy_body(BodyHandle handle);
    [[nodiscard]] Result<BodyState> body_state(BodyHandle handle) const;
    [[nodiscard]] Result<void> set_body_transform(BodyHandle handle,
                                                  const Vec3& position,
                                                  const Quat& rotation);

    /// Creates bodies for ECS entities holding RigidBody + Collider (returns created count).
    [[nodiscard]] Result<u32> sync_from_ecs(ecs::World& world);
    /// Writes simulated transforms back to ecs::Transform.
    [[nodiscard]] Result<void> sync_to_ecs(ecs::World& world) const;

    /// Fixed-step simulation. Bit-identical for identical inputs (cross-platform deterministic).
    [[nodiscard]] Result<void> step(f32 dt);
    [[nodiscard]] u64 state_hash() const;

    [[nodiscard]] std::optional<RayHit> raycast(const Vec3& origin,
                                                const Vec3& direction,
                                                f32 max_distance) const;

    [[nodiscard]] Result<CharacterHandle> create_character(const CharacterDesc& desc);
    [[nodiscard]] Result<void> move_character(CharacterHandle handle,
                                              const Vec3& desired_velocity,
                                              f32 dt);
    [[nodiscard]] Result<Vec3> character_position(CharacterHandle handle) const;

    /// Wireframe collider lines for the PhysicsColliders AOV.
    [[nodiscard]] std::vector<DebugLine> collect_debug_lines() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::physics

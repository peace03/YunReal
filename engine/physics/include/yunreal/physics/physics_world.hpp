#pragma once

#include "yunreal/core/handle.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/physics/constraints.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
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
    /// "mesh"/"convex" colliders only: MeshProvider key and the scale baked into the shape
    /// (primitive shapes ignore it, like the ECS Transform.scale).
    std::string mesh_key;
    Vec3 scale{1.0f};
    /// Item 194: false = collides with nothing and is invisible to queries (grab hand anchors).
    bool collides = true;
    BodyMotionSettings motion{};
};

/// Triangle geometry of one mesh of a collision model (positions in mesh space).
struct MeshColliderMesh {
    std::vector<Vec3> positions;
    std::vector<u32> indices; // triangle list
};

/// One placement of a mesh inside the model (column-major node matrix relative to the entity).
struct MeshColliderInstance {
    u32 mesh_index = 0;
    Mat4 transform{1.0f};
};

/// Jolt shapes cooked ahead of time by cook_mesh_colliders() / cook_heightfield() (opaque).
struct CookedShapes;

/// CPU collision source for a MeshRenderer key. Providers drop non-solid primitives (alpha MASK,
/// transparent, transmission) before handing the geometry over.
struct MeshColliderSource {
    std::vector<MeshColliderMesh> meshes;
    std::vector<MeshColliderInstance> instances;
    std::shared_ptr<const CookedShapes> cooked{}; ///< optional; geometry above stays authoritative
};

/// Resolves a mesh key to collision geometry; nullptr = unavailable (the collider is skipped).
using MeshProvider =
    std::function<std::shared_ptr<const MeshColliderSource>(std::string_view mesh_key)>;

/// Heightfield samples of one ecs::Terrain in entity-local meters: sample (x, z) sits at
/// (x * spacing, heights[z * width + x], z * spacing) relative to Transform.position.
struct HeightfieldSource {
    u32 width = 0;
    u32 depth = 0;
    f32 spacing = 1.0f;
    std::vector<f32> heights;
    std::shared_ptr<const CookedShapes> cooked{}; ///< optional; used while the terrain's collider holes match
};

/// Item 236: builds the shapes a PhysicsWorld would otherwise build in sync_from_ecs(), so a loading
/// worker pays for it. Thread-safe and world-independent; the shapes are identical either way.
void cook_mesh_colliders(MeshColliderSource& source, bool mesh, bool convex);
[[nodiscard]] Result<void> cook_heightfield(HeightfieldSource& source, const ecs::Terrain& terrain);

/// Resolves a Terrain to its heights; nullptr = unavailable (no collider is created).
using HeightfieldProvider =
    std::function<std::shared_ptr<const HeightfieldSource>(const ecs::Terrain& terrain)>;

/// Scene query filter: Collider.layer bit mask, sensors and one excluded body owner.
struct QueryFilter {
    u32 layer_mask = 0xFFFFFFFFu;
    bool include_triggers = false;
    u64 ignore_user_data = 0; // 0 = exclude nothing (typically the calling entity id)
    /// Bodies whose second largest extent is below this (poles, stalks, wires) are ignored; 0 = none.
    f32 ignore_thin_m = 0.0f;
};

struct OverlapHit {
    BodyHandle body{};
    u64 user_data = 0;
};

struct BodyState {
    Vec3 position{0.0f};
    Quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    Vec3 linear_velocity{0.0f};
    Vec3 angular_velocity{0.0f};
    bool active = false;
};

struct BodyBounds {
    Vec3 min{0.0f};
    Vec3 max{0.0f};
};

struct Penetration {
    f32 depth = 0.0f;
    bool exact = true; ///< false: AABB overlap (both shapes are triangle meshes / heightfields)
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
    f32 max_slope_deg = 35.0f;
    f32 step_height = 0.2f;
    f32 gravity_factor = 1.0f;
    /// Seconds after leaving the ground during which a jump is still accepted.
    f32 coyote_time = 0.1f;
    /// Seconds a jump request is remembered until the character can jump.
    f32 jump_buffer = 0.1f;
    Vec3 position{0.0f}; // feet
    u64 user_data = 0;
};

struct CharacterStatus {
    Vec3 position{0.0f}; // feet
    Vec3 velocity{0.0f};
    Vec3 ground_normal{0.0f, 1.0f, 0.0f};
    bool grounded = false;       // standing on a walkable surface
    bool on_steep_slope = false; // touching ground steeper than max_slope_deg (slides)
};

struct DebugLine {
    Vec3 from{0.0f};
    Vec3 to{0.0f};
    u32 color_rgba = 0x00FF00FFu;
};

/// collect_debug_lines() color of mesh/convex bodies (drawn as world-space AABBs).
inline constexpr u32 kDebugColorMeshBounds = 0xFFA040FFu;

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

    /// Item 229: live world gravity query / override (wakes dynamic bodies on change).
    [[nodiscard]] Vec3 gravity() const noexcept;
    [[nodiscard]] Result<void> set_gravity(const Vec3& gravity);

    [[nodiscard]] Result<BodyHandle> create_body(const BodyDesc& desc);
    void destroy_body(BodyHandle handle);
    [[nodiscard]] Result<BodyState> body_state(BodyHandle handle) const;
    [[nodiscard]] Result<void> set_body_transform(BodyHandle handle,
                                                  const Vec3& position,
                                                  const Quat& rotation);
    /// Kinematic bodies: reach this pose by the end of the next step() (MoveKinematic, so
    /// characters standing on them are carried along).
    [[nodiscard]] Result<void> set_kinematic_target(BodyHandle handle,
                                                    const Vec3& position,
                                                    const Quat& rotation);

    /// Geometry source for "mesh"/"convex" colliders. Kept across initialize()/shutdown();
    /// the built-shape cache is cleared by both.
    void set_mesh_provider(MeshProvider provider);
    /// ECR-G09: cooks and caches the shared shapes of a "mesh"/"convex" collider of `mesh_key` from
    /// `source`. Thread-safe (streaming workers call it while the world steps); a later
    /// sync_from_ecs uses the cached shapes instead of the mesh provider. Requires initialize().
    [[nodiscard]] Result<void> prepare_mesh_shape(std::string_view mesh_key, const MeshColliderSource& source,
                                                  bool convex);
    /// Item 213: drops the cached shape of `mesh_key` (bodies already using it keep their reference).
    /// Thread-safe; for keys that are never reused (voxel chunk meshes are replaced, not edited).
    void release_mesh_shape(std::string_view mesh_key, bool convex);
    /// Height source for ecs::Terrain colliders (generate_collider): one static Jolt
    /// HeightFieldShape per terrain entity (user_data = entity id), rebuilt when the terrain's
    /// heightmap inputs, position, friction or layer change. Kept across initialize()/shutdown().
    void set_heightfield_provider(HeightfieldProvider provider);

    /// Creates bodies for ECS entities holding RigidBody + Collider (mesh/convex colliders need no
    /// RigidBody: static), Terrain heightfields and characters for CharacterController entities (returns created
    /// body count). Reads CharacterInput into the next step().
    [[nodiscard]] Result<u32> sync_from_ecs(ecs::World& world);
    /// Writes simulated transforms back to ecs::Transform, CharacterState for characters, and
    /// consumes CharacterInput.
    [[nodiscard]] Result<void> sync_to_ecs(ecs::World& world) const;

    /// Fixed-step simulation. Bit-identical for identical inputs (cross-platform deterministic).
    [[nodiscard]] Result<void> step(f32 dt);
    [[nodiscard]] u64 state_hash() const;

    /// Closest hit; sensors are skipped unless filter.include_triggers.
    [[nodiscard]] std::optional<RayHit> raycast(const Vec3& origin,
                                                const Vec3& direction,
                                                f32 max_distance,
                                                const QueryFilter& filter = {}) const;
    /// Item 195: broad phase only - bodies whose bounds touch the box (filtered like raycast),
    /// sorted by body index. Pair with raycast_bodies to reuse one broad phase over substeps.
    [[nodiscard]] std::vector<BodyHandle> bodies_in_aabb(const Vec3& min, const Vec3& max,
                                                         const QueryFilter& filter = {}) const;
    /// user_data of a live body (0 = stale handle).
    [[nodiscard]] u64 body_user_data(BodyHandle body) const;
    /// Item 195: narrow phase only - closest hit among `bodies` (stale handles are skipped).
    [[nodiscard]] std::optional<RayHit> raycast_bodies(std::span<const BodyHandle> bodies,
                                                       const Vec3& origin,
                                                       const Vec3& direction,
                                                       f32 max_distance) const;
    /// World AABB of a live body's shape.
    [[nodiscard]] std::optional<BodyBounds> body_bounds(BodyHandle body) const;
    /// How deep two bodies' shapes overlap right now (nullopt = they do not).
    [[nodiscard]] std::optional<Penetration> penetration(BodyHandle a, BodyHandle b) const;
    /// Item 208: sweeps a sphere of `radius` from `origin` along `direction` (normalized here) up to
    /// max_distance; closest hit (distance = sphere centre travel at first contact, 0 when it starts
    /// overlapping). Filtered like raycast.
    [[nodiscard]] std::optional<RayHit> cast_sphere(const Vec3& origin,
                                                    f32 radius,
                                                    const Vec3& direction,
                                                    f32 max_distance,
                                                    const QueryFilter& filter = {}) const;
    /// Bodies overlapping the sphere, one entry per body, sorted by (user_data, body index).
    [[nodiscard]] std::vector<OverlapHit> overlap_sphere(const Vec3& center,
                                                         f32 radius,
                                                         const QueryFilter& filter = {}) const;

    [[nodiscard]] Result<CharacterHandle> create_character(const CharacterDesc& desc);
    void destroy_character(CharacterHandle handle);
    /// Moves the character now: horizontal `desired_velocity` (y ignored) on top of gravity and
    /// the ground velocity. `jump_speed` > 0 requests a jump (buffered / coyote-time aware).
    [[nodiscard]] Result<void> move_character(CharacterHandle handle,
                                              const Vec3& desired_velocity,
                                              f32 dt,
                                              f32 jump_speed = 0.0f);
    /// Teleports the character (feet position) and resets its velocity.
    [[nodiscard]] Result<void> set_character_position(CharacterHandle handle, const Vec3& feet);
    [[nodiscard]] Result<Vec3> character_position(CharacterHandle handle) const;
    [[nodiscard]] Result<CharacterStatus> character_status(CharacterHandle handle) const;

    // --- Item 194 (Phase C1): joints, body control, impact events, statistics (physics_constraints.cpp)
    [[nodiscard]] Result<ConstraintHandle> create_constraint(const ConstraintDesc& desc);
    /// Also done automatically for every constraint of a destroyed body.
    void destroy_constraint(ConstraintHandle handle);
    [[nodiscard]] Result<ConstraintState> constraint_state(ConstraintHandle handle) const;
    /// Disabled constraints are skipped by the solver (kept for a later re-enable).
    [[nodiscard]] Result<void> set_constraint_enabled(ConstraintHandle handle, bool enabled);
    /// Item 195: drives a motorized Hinge (rad) / Slider (m) toward `target` (clamped to its limits)
    /// and wakes its bodies. Error for constraints created without motor_frequency_hz.
    [[nodiscard]] Result<void> set_constraint_motor_target(ConstraintHandle handle, f32 target);
    /// Body created for an ECS entity by sync_from_ecs (nullopt = none).
    [[nodiscard]] std::optional<BodyHandle> body_of_entity(u64 entity) const;
    [[nodiscard]] Result<BodyMassInfo> body_mass(BodyHandle handle) const;
    [[nodiscard]] Result<void> set_body_velocity(BodyHandle handle, const Vec3& linear, const Vec3& angular);
    /// Dynamic bodies: impulse (N*s) at a world point, wakes the body.
    [[nodiscard]] Result<void> add_impulse(BodyHandle handle, const Vec3& impulse, const Vec3& point);
    /// Dynamic bodies: force (N) at a world point applied during the next step only.
    [[nodiscard]] Result<void> add_force(BodyHandle handle, const Vec3& force, const Vec3& point);
    [[nodiscard]] Result<void> set_body_motion(BodyHandle handle, const BodyMotionSettings& motion);
    void set_impact_events(const ImpactEventSettings& settings);
    /// Impacts detected by the last step() (cleared at the start of each step).
    [[nodiscard]] std::span<const ContactImpact> impacts() const;
    [[nodiscard]] PhysicsStats stats() const;

    /// Wireframe collider lines for the PhysicsColliders AOV.
    [[nodiscard]] std::vector<DebugLine> collect_debug_lines() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::physics

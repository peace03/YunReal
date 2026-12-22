#pragma once

#include "yunreal/physics/physics_world.hpp"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <Jolt/Jolt.h>

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Constraints/TwoBodyConstraint.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <cmath>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace yr::physics {

namespace layers {
// Item 195 (Phase C2): object layers. kNonMoving / kMoving keep their historical ids (scenes that
// use no Collider.group map onto them only, so the old collision pairs are unchanged).
inline constexpr JPH::ObjectLayer kNonMoving = 0;   // STATIC
inline constexpr JPH::ObjectLayer kMoving = 1;      // DYNAMIC_PROP
/// Item 194: collides with nothing (grab hand anchors); lives in the moving broad phase tree.
inline constexpr JPH::ObjectLayer kNoCollide = 2;
inline constexpr JPH::ObjectLayer kInteractable = 3;
inline constexpr JPH::ObjectLayer kPlayer = 4;
inline constexpr JPH::ObjectLayer kAiSensor = 5;
inline constexpr JPH::ObjectLayer kDebris = 6;
inline constexpr u32 kNumObjectLayers = 7;
inline constexpr u32 kNumLayers = 2; // broad phase layers: NON_MOVING, MOVING

// Collision matrix (docs/architecture/05-physics: S P N I L A D).
inline constexpr bool kCollides[kNumObjectLayers][kNumObjectLayers] = {
    //  STATIC PROP  NOCOL  INTER  PLAYER SENSOR DEBRIS
    {false, true,  false, true,  true,  false, true },  // STATIC
    {true,  true,  false, true,  true,  true,  false},  // DYNAMIC_PROP
    {false, false, false, false, false, false, false},  // NO_COLLIDE
    {true,  true,  false, true,  true,  true,  false},  // INTERACTABLE
    {true,  true,  false, true,  true,  true,  false},  // PLAYER
    {false, true,  false, true,  true,  false, false},  // AI_SENSOR
    {true,  false, false, false, false, false, false},  // DEBRIS
};

[[nodiscard]] constexpr bool collides(JPH::ObjectLayer a, JPH::ObjectLayer b) {
    return a < kNumObjectLayers && b < kNumObjectLayers && kCollides[a][b];
}
[[nodiscard]] constexpr JPH::uint8 broad_phase_of(JPH::ObjectLayer layer) {
    return layer == kNonMoving ? JPH::uint8{0} : JPH::uint8{1};
}

/// Collider.group -> object layer ("" = automatic: static / interactable / prop).
[[nodiscard]] inline std::optional<JPH::ObjectLayer> from_group(std::string_view group) {
    if (group == "static") return kNonMoving;
    if (group == "prop" || group == "dynamic_prop") return kMoving;
    if (group == "interactable") return kInteractable;
    if (group == "player") return kPlayer;
    if (group == "ai_sensor") return kAiSensor;
    if (group == "debris") return kDebris;
    return std::nullopt;
}
} // namespace layers

class BpLayerInterface final : public JPH::BroadPhaseLayerInterface {
public:
    JPH::uint GetNumBroadPhaseLayers() const override { return layers::kNumLayers; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override {
        return JPH::BroadPhaseLayer(layers::broad_phase_of(layer));
    }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override {
        return static_cast<JPH::BroadPhaseLayer::Type>(layer) == 0 ? "NON_MOVING" : "MOVING";
    }
#endif
};

class ObjectVsBpFilter final : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer layer, JPH::BroadPhaseLayer bp) const override {
        const auto tree = static_cast<JPH::BroadPhaseLayer::Type>(bp);
        for (JPH::ObjectLayer other = 0; other < layers::kNumObjectLayers; ++other) {
            if (layers::broad_phase_of(other) == tree && layers::collides(layer, other)) return true;
        }
        return false;
    }
};

class ObjectPairFilter final : public JPH::ObjectLayerPairFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override { return layers::collides(a, b); }
};

struct ShapeInfo {
    enum class Kind { Box, Sphere, Capsule, Mesh } kind = Kind::Box; // Mesh: mesh/convex (AABB debug)
    Vec3 half_extents{0.5f};
    f32 radius = 0.5f;
    f32 half_height = 0.5f; // capsule cylinder half height
};

struct BodySlot {
    JPH::BodyID id;
    u32 generation = 1;
    bool alive = false;
    u64 user_data = 0;
    ShapeInfo shape;
    u32 layer = 1u; // Collider.layer query bit mask
    /// Kinematic pose to reach by the end of the next step (MoveKinematic).
    bool has_target = false;
    bool moved_last_step = false;
    Vec3 target_position{0.0f};
    Quat target_rotation{1.0f, 0.0f, 0.0f, 0.0f};
};

/// Built shapes of one MeshProvider model: one shared shape per mesh (null = no solid triangles).
struct CachedModelShape {
    std::vector<JPH::ShapeRefC> meshes;
    std::vector<MeshColliderInstance> instances;
    bool missing = false; ///< provider had no geometry: cached so the asset is not re-read
};

/// Translation / rotation / signed scale of an affine matrix (shear dropped). A mirrored matrix
/// (det < 0) keeps a proper rotation and flips scale.x; zero/tiny scales are preserved as-is.
struct Trs {
    Vec3 t{0.0f};
    Quat r{1.0f, 0.0f, 0.0f, 0.0f};
    Vec3 s{1.0f};
};
[[nodiscard]] Trs decompose_trs(const Mat4& m);

inline constexpr f32 kNeverGrounded = 1.0e6f;

struct CharSlot {
    JPH::Ref<JPH::CharacterVirtual> character;
    u32 generation = 1;
    bool alive = false;
    CharacterDesc desc;
    /// ECS binding (0 = driven manually through move_character).
    u64 entity = 0;
    ecs::CharacterController controller{};
    /// Input applied by the next step() (ECS characters), cleared afterwards.
    Vec3 pending_velocity{0.0f};
    f32 pending_jump = 0.0f;
    /// Seconds since the character last stood on walkable ground (coyote time). Starts large so
    /// a character spawned in the air cannot jump before it lands once.
    f32 air_time = kNeverGrounded;
    /// Remaining lifetime of a buffered jump request and its speed.
    f32 jump_buffer_left = -1.0f;
    f32 buffered_jump_speed = 0.0f;
    /// False until the first update after spawn/teleport has lifted feet buried inside the
    /// capsule height back onto the surface (a deeply buried capsule would otherwise fall through).
    bool spawn_resolved = false;
    /// A jump happened since the last grounded update (no double jump).
    bool jumped = false;
};

inline JPH::Vec3 to_jph(const Vec3& v) { return JPH::Vec3(v.x, v.y, v.z); }
inline JPH::Quat to_jph(const Quat& q) { return JPH::Quat(q.x, q.y, q.z, q.w).Normalized(); }
inline Vec3 to_glm(JPH::Vec3Arg v) { return Vec3(v.GetX(), v.GetY(), v.GetZ()); }
inline Quat to_glm(JPH::QuatArg q) { return Quat(q.GetW(), q.GetX(), q.GetY(), q.GetZ()); }

inline bool finite_v(const Vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
/// 유한하고 길이가 0이 아닌 쿼터니언만 허용 (Normalized() NaN 방지).
inline bool valid_quat(const Quat& q) {
    const f32 l2 = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    return std::isfinite(l2) && l2 > 1e-12f;
}

/// Item 194: one joint (physics_constraints.cpp). Anchors are kept body-local to measure Distance.
struct ConstraintSlot {
    JPH::Ref<JPH::TwoBodyConstraint> constraint;
    u32 generation = 1;
    bool alive = false;
    ConstraintKind kind = ConstraintKind::Fixed;
    BodyHandle body_a{};
    BodyHandle body_b{};
    Vec3 local_a{0.0f}; // relative to body_a's world transform (world space when body_a is invalid)
    Vec3 local_b{0.0f};
    Vec3 axis_a{0.0f, 1.0f, 0.0f}; // Hinge / Slider axis in body_a space (world space without body_a)
    bool motor = false;            // item 195: Hinge / Slider created with a position motor
};

/// Raw impact recorded inside the Jolt step (body ids resolved to handles afterwards).
struct RawImpact {
    JPH::BodyID a;
    JPH::BodyID b;
    Vec3 point{0.0f};
    Vec3 normal{0.0f};
    f32 impulse = 0.0f;
    f32 normal_speed = 0.0f;
};

/// Records new contacts with an estimated normal impulse (OnContactAdded may run on job threads).
class ImpactListener final : public JPH::ContactListener {
public:
    void OnContactAdded(const JPH::Body& b1, const JPH::Body& b2, const JPH::ContactManifold& manifold,
                        JPH::ContactSettings& settings) override;
    ImpactEventSettings settings{};
    std::mutex mutex;
    std::vector<RawImpact> raw; // capacity max_per_step, reused
    u64 dropped = 0;
};

/// Acquires/releases the process-wide Jolt registration (ref-counted, mutex protected).
void acquire_jolt_global();
void release_jolt_global();

/// Keeps the Jolt factory registered for as long as its shapes live.
struct CookedShapes {
    CookedShapes() { acquire_jolt_global(); }
    ~CookedShapes() {
        mesh.clear();
        convex.clear();
        heightfield = nullptr;
        release_jolt_global();
    }
    CookedShapes(const CookedShapes&) = delete;
    CookedShapes& operator=(const CookedShapes&) = delete;

    bool has_mesh = false;
    bool has_convex = false;
    std::vector<JPH::ShapeRefC> mesh;   ///< per MeshColliderSource::meshes entry
    std::vector<JPH::ShapeRefC> convex;
    JPH::ShapeRefC heightfield;
    std::vector<std::array<f32, 4>> cuts; ///< collider holes the heightfield was cooked with
};

struct PhysicsWorld::Impl {
    PhysicsWorldDesc desc;
    bool initialized = false;
    BpLayerInterface bp_interface;
    ObjectVsBpFilter object_vs_bp;
    ObjectPairFilter object_pair;
    std::unique_ptr<JPH::TempAllocatorImpl> temp;
    std::unique_ptr<JPH::JobSystem> jobs;
    std::unique_ptr<JPH::PhysicsSystem> system;
    std::vector<BodySlot> bodies;
    std::vector<u32> free_bodies;
    std::unordered_map<u32, u32> id_to_slot; // JPH body id -> slot index
    std::vector<CharSlot> characters;
    std::vector<u32> free_characters;
    std::unordered_map<u64, BodyHandle> ecs_bodies; // entity id -> body
    std::unordered_map<u64, CharacterHandle> ecs_characters; // entity id -> character
    MeshProvider mesh_provider; // survives shutdown(): owned by the host
    HeightfieldProvider heightfield_provider; // survives shutdown(): owned by the host
    /// Terrain entity -> its heightfield body (invalid after a failed build) and the inputs it was
    /// built from; a failed build is not retried until those inputs change.
    struct TerrainBody {
        BodyHandle body{};
        std::string signature;
    };
    std::unordered_map<u64, TerrainBody> ecs_terrains;
    std::unordered_map<std::string, CachedModelShape> shape_cache; // "mesh|key" / "convex|key"
    /// Guards shape_cache: prepare_mesh_shape (ECR-G09 streaming workers) fills it concurrently.
    std::mutex shape_mutex;
    /// ECS entities whose body creation failed, keyed to the inputs that failed: skipped (no
    /// retry, no repeated asset I/O, no repeated error) until those inputs change.
    std::unordered_map<u64, std::string> failed_bodies;
    std::unordered_set<u64> failed_characters; // invalid CharacterController: reported once
    // Item 194: joints and impact events (physics_constraints.cpp)
    std::vector<ConstraintSlot> constraints;
    std::vector<u32> free_constraints;
    ImpactListener impact_listener;
    std::vector<ContactImpact> impacts; // last step, resolved and sorted

    ~Impl() { shutdown(); }
    void shutdown();
    [[nodiscard]] BodySlot* find(BodyHandle h);
    [[nodiscard]] const BodySlot* find(BodyHandle h) const;
    [[nodiscard]] CharSlot* find(CharacterHandle h);
    [[nodiscard]] const CharSlot* find(CharacterHandle h) const;
    [[nodiscard]] ConstraintSlot* find(ConstraintHandle h);
    [[nodiscard]] const ConstraintSlot* find(ConstraintHandle h) const;
    /// Removes and frees every joint attached to `body` (before the body itself goes away).
    void remove_constraints_of(BodyHandle body);
    void remove_constraint(ConstraintHandle handle);
    /// Live dynamic body or an error (add_force / add_impulse / set_body_motion).
    [[nodiscard]] Result<const BodySlot*> dynamic_slot(BodyHandle handle) const;
    /// Converts the listener's raw impacts of the last step into `impacts` (sorted, deterministic).
    void resolve_impacts();
    /// One character movement update: ground velocity, slopes, coyote time, jump buffer.
    void update_character(CharSlot& slot, const Vec3& desired_velocity, f32 dt, f32 jump_speed);
    /// MoveKinematic for targeted bodies; stops kinematic bodies that got no new target.
    void apply_kinematic_targets(f32 dt);
    /// Slot bookkeeping for a body already added to the Jolt system.
    [[nodiscard]] BodyHandle add_body_slot(JPH::BodyID id, u64 user_data, const ShapeInfo& info, u32 layer);
    /// Removes the body from Jolt and frees its slot (ECS maps are left to the caller).
    void remove_body(BodyHandle handle);
    /// Creates/rebuilds/destroys Terrain heightfield bodies (physics_heightfield.cpp); returns
    /// the first error and counts created bodies into `created`.
    [[nodiscard]] std::optional<Error> sync_terrains(ecs::World& world, u32& created);
    /// Compound of the model's mesh/convex shapes with `scale` (entity scale) baked per part.
    [[nodiscard]] Result<JPH::ShapeRefC> build_model_shape(const std::string& mesh_key, bool convex,
                                                           const Vec3& scale);
};

/// ECS Transform position of a character (feet + eye height), shared by both sync directions
/// so teleport detection compares bit-identical values.
[[nodiscard]] inline std::array<f32, 3> character_transform_position(const Vec3& feet, f32 eye_height) {
    return {feet.x, feet.y + eye_height, feet.z};
}

} // namespace yr::physics

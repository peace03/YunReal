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
#include <unordered_map>
#include <vector>

namespace yr::physics {

namespace layers {
inline constexpr JPH::ObjectLayer kNonMoving = 0;
inline constexpr JPH::ObjectLayer kMoving = 1;
inline constexpr u32 kNumLayers = 2;
} // namespace layers

class BpLayerInterface final : public JPH::BroadPhaseLayerInterface {
public:
    JPH::uint GetNumBroadPhaseLayers() const override { return layers::kNumLayers; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override {
        return JPH::BroadPhaseLayer(static_cast<JPH::uint8>(layer));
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
        return layer == layers::kMoving || static_cast<JPH::BroadPhaseLayer::Type>(bp) == layers::kMoving;
    }
};

class ObjectPairFilter final : public JPH::ObjectLayerPairFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override {
        return a == layers::kMoving || b == layers::kMoving;
    }
};

struct ShapeInfo {
    enum class Kind { Box, Sphere, Capsule } kind = Kind::Box;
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
};

struct CharSlot {
    JPH::Ref<JPH::CharacterVirtual> character;
    f32 height = 1.8f;
    f32 radius = 0.3f;
    f32 step_height = 0.4f;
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

/// Acquires/releases the process-wide Jolt registration (ref-counted, mutex protected).
void acquire_jolt_global();
void release_jolt_global();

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
    std::unordered_map<u64, BodyHandle> ecs_bodies; // entity id -> body
    MeshProvider mesh_provider; // survives shutdown(): owned by the host

    ~Impl() { shutdown(); }
    void shutdown();
    [[nodiscard]] BodySlot* find(BodyHandle h);
    [[nodiscard]] const BodySlot* find(BodyHandle h) const;
};

} // namespace yr::physics

#pragma once

// Item 195 (Phase C2): ECS glue of machines and cables.
//   PressureDoor     Jolt slider motors per leaf + sequence (locked -> equalizing -> unlocking ->
//                    opening -> open, and closing back), steam emitters, blinking status lights
//                    and lamps, retracting bolts
//   HydraulicPiston  rigid cylinder aimed at a moving attachment, rod slid to reach it
//   Cable            XPBD particle chain between two entities, colliding with the physics world
// Scenes without these components never touch it (the runtime checks in_use()).

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/physics/physics_world.hpp"
#include "yunreal/physics_interact/xpbd_cable.hpp"

#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace yr::physics_interact {

/// Entity by scene id: a root name, a scoped path ("Parent::Child") or a child's leaf name / Name.
[[nodiscard]] flecs::entity find_scene_entity(const flecs::world& world, std::string_view id);

struct MachineEvent {
    u64 entity = 0;     ///< PressureDoor entity
    std::string state;  ///< state entered
    Vec3 position{0.0f};
};

struct MachineStats {
    u32 doors = 0;
    u32 pistons = 0;
    u32 cables = 0;
    u32 cable_particles = 0;
    u32 cable_contacts = 0;   ///< last step
    f32 cable_max_stretch = 0.0f; ///< last step, worst cable
    bool cable_non_finite = false;
    u32 cables_sleeping = 0;
    u32 cable_candidates = 0;     ///< bodies returned by the per-step broad phase (all cables)
    f32 cable_rms_speed = 0.0f;   ///< worst cable, m/s (micro-vibration)
    f64 machines_ms = 0.0;    ///< last post_step: doors + pistons
    f64 cables_ms = 0.0;      ///< last post_step: XPBD
};

/// Render data of one cable (world-space particles), read by the renderer.
struct CableRenderData {
    u64 entity = 0;
    std::span<const Vec3> points;
    f32 radius = 0.01f;
};

class MachineWorld {
public:
    /// Builds / rebuilds / drops door motors (after PhysicsWorld::sync_from_ecs). Returns joints built.
    [[nodiscard]] Result<u32> sync_from_ecs(ecs::World& world, physics::PhysicsWorld& physics);
    /// After each fixed step (bodies synced to the ECS): door sequences, pistons, cables.
    void post_step(ecs::World& world, physics::PhysicsWorld& physics, f32 dt);
    void clear(physics::PhysicsWorld& physics);
    void reset() noexcept;

    [[nodiscard]] static bool scene_uses(const ecs::World& world);
    [[nodiscard]] std::span<const MachineEvent> events() const noexcept { return events_; }
    void clear_events() noexcept { events_.clear(); }
    [[nodiscard]] const MachineStats& stats() const noexcept { return stats_; }
    /// Cables of the last step (valid until the next post_step / reset).
    [[nodiscard]] std::vector<CableRenderData> cables() const;
    /// Item 195 A/B: true (default) = one broad phase query per cable per step, substeps ray
    /// against that candidate set only; false = full scene raycast for every particle substep.
    void set_cable_broadphase_once(bool on) noexcept { cable_bp_once_ = on; }

private:
    struct DoorEntry {
        physics::BodyHandle body_a{}, body_b{};
        physics::ConstraintHandle joint_a{}, joint_b{};
        std::string signature;
        f32 target = 0.0f;
        std::vector<std::pair<u64, ecs::Transform>> bolts;    ///< entity, rest transform
        std::vector<std::pair<u64, f32>> lights;              ///< entity, authored intensity
        std::vector<u64> lamps;                               ///< [locked, busy, open] (0 = none)
        std::vector<u64> steam;
        u64 trigger = 0;
    };
    struct PistonEntry {
        Quat rest_world{1.0f, 0.0f, 0.0f, 0.0f};
        bool have_rest = false;
        std::string ids;  ///< target + rod ids the entities below were resolved from
        u64 target = 0;
        u64 rod = 0;
    };
    struct CableEntry {
        XpbdCable sim;
        std::string signature;
        f32 radius = 0.01f;
        std::string ids;
        u64 start = 0;
        u64 end = 0;
        bool fresh = false; ///< reset this step: drape onto geometry before the first step
    };
    void step_door(ecs::World& world, physics::PhysicsWorld& physics, flecs::entity e, DoorEntry& d, f32 dt);
    void step_pistons(ecs::World& world);
    void step_cables(ecs::World& world, physics::PhysicsWorld& physics, f32 dt);

    std::unordered_map<u64, DoorEntry> doors_;
    std::unordered_map<u64, PistonEntry> pistons_;
    std::unordered_map<u64, CableEntry> cables_;
    std::vector<MachineEvent> events_;
    MachineStats stats_{};
    f32 time_ = 0.0f;
    bool cable_bp_once_ = true;
    std::vector<physics::BodyHandle> candidates_;
};

} // namespace yr::physics_interact

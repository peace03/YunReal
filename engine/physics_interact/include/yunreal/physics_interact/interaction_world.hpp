#pragma once

// Item 194 (Phase C1): ECS glue of the tactile interaction layer. Builds a Mechanism for every
// enabled ecs::Interactable that has a physics body, and drives one GrabConstraint from the first
// enabled ecs::Interactor (camera / character entity) with per-frame mouse input:
//   press grab  -> ray from the Interactor along its view (reach_m) grabs the Interactable hit
//   doors, drawers, valves: mouse motion drags the hand anchor (right / push-pull or up) and the
//                 mouse is captured (the camera should not turn); walking moves the anchor too
//   props, cable plugs: the hand is carried at the grab distance in front of the view;
//                 throw releases along the view at throw_speed_mps
// Live Interactable.value / done are written back after every step.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/physics/physics_world.hpp"
#include "yunreal/physics_interact/grab.hpp"
#include "yunreal/physics_interact/mechanism.hpp"

#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace yr::physics_interact {

/// Input of one rendered frame; the frame's fixed steps share it (motion split evenly).
struct InteractionFrameInput {
    bool grab_held = false;
    bool grab_pressed = false;  ///< went down since the previous frame input (latched)
    bool throw_pressed = false; ///< props: release along the view
    f32 drag_dx = 0.0f;         ///< mouse pixels this frame (+x right)
    f32 drag_dy = 0.0f;         ///< mouse pixels this frame (+y down)
};

enum class InteractionEventKind : u8 {
    GrabBegin,
    GrabEnd,
    Thrown,
    GrabBroke,
    Opened,
    Closed,
    ValveDone,
    Plugged,
    Unplugged,
};

[[nodiscard]] const char* to_string(InteractionEventKind kind) noexcept;

struct InteractionEvent {
    InteractionEventKind kind = InteractionEventKind::GrabBegin;
    u64 entity = 0;
    f32 value = 0.0f;
};

struct InteractionStatus {
    u64 interactor = 0;
    u64 hovered = 0;   ///< Interactable under the view within reach (0 = none)
    u64 grabbed = 0;
    bool captures_mouse = false; ///< a door / drawer / valve is being dragged
    GrabStats grab{};
    Vec3 hand{0.0f};
};

class InteractionWorld {
public:
    /// Creates / rebuilds / removes mechanisms (call after PhysicsWorld::sync_from_ecs). Returns the
    /// number of mechanisms built this call; Interactables without a dynamic body are skipped.
    [[nodiscard]] Result<u32> sync_from_ecs(ecs::World& world, physics::PhysicsWorld& physics);
    /// Input for the next `steps` fixed steps (one rendered frame).
    void set_frame_input(const InteractionFrameInput& input, u32 steps) noexcept;
    /// Before each fixed physics step.
    [[nodiscard]] Result<void> pre_step(ecs::World& world, physics::PhysicsWorld& physics, f32 dt);
    /// After each fixed physics step: mechanism states, events, ECS write-back.
    void post_step(ecs::World& world, physics::PhysicsWorld& physics, f32 dt);
    /// Releases everything held in `physics` (joints, hand body).
    void clear(physics::PhysicsWorld& physics);
    /// Forgets everything without touching physics (the physics world was re-created).
    void reset() noexcept;

    [[nodiscard]] const InteractionStatus& status() const noexcept { return status_; }
    [[nodiscard]] std::span<const InteractionEvent> events() const noexcept { return events_; }
    void clear_events() noexcept { events_.clear(); }
    [[nodiscard]] const Mechanism* mechanism(u64 entity) const;
    [[nodiscard]] usize mechanism_count() const noexcept { return mechanisms_.size(); }
    /// True when the scene uses the interaction layer at all (otherwise the runtime skips it).
    [[nodiscard]] bool in_use() const noexcept { return !mechanisms_.empty() || status_.interactor != 0; }

private:
    struct Entry {
        Mechanism mechanism;
        physics::BodyHandle body{};
        std::string signature;
    };
    void emit(InteractionEventKind kind, u64 entity, f32 value);
    void end_grab(physics::PhysicsWorld& physics, InteractionEventKind kind, std::optional<Vec3> velocity = {});

    std::unordered_map<u64, Entry> mechanisms_;
    GrabConstraint grab_;
    InteractionStatus status_{};
    InteractionFrameInput input_{};
    u32 steps_in_frame_ = 1;
    u32 step_index_ = 0;
    // Grab session
    u64 grabbed_entity_ = 0;
    bool carry_ = false;        ///< prop / plug: hand carried in front of the view
    f32 carry_distance_ = 1.0f;
    Vec3 grab_origin_{0.0f};    ///< grab point at begin (mechanisms)
    Vec3 eye_origin_{0.0f};     ///< eye at begin (mechanisms follow the player's walk)
    Vec3 drag_offset_{0.0f};    ///< accumulated mouse drag (mechanisms)
    f32 throw_speed_ = 8.0f;
    f32 last_dt_ = 1.0f / 60.0f;
    std::vector<InteractionEvent> events_;
};

} // namespace yr::physics_interact

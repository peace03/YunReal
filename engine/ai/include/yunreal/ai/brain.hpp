#pragma once

// Item 196 (Phase C3): the two AI "brains", kept apart on purpose.
//   Director  sees everything (player position, every stalker) but never moves anyone: it paces
//             the encounter with a tension value and hands the stalkers a directive (stay dormant,
//             keep out of a radius around the player, retreat, investigate a hint point).
//   Stalker   only knows what it hears (noises through the acoustic BVH) and sees (range, cone,
//             clear line); it walks the NavMesh through the crowd. Deterministic for a given
//             seed: every random draw comes from the component's own splitmix64 state.
// Pure functions over the ECS component structs (no flecs access), so tests drive them directly.

#include "yunreal/audio/acoustics.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/navigation/crowd.hpp"
#include "yunreal/navigation/navmesh.hpp"

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace yr::ai {

/// A gameplay noise for the AI (not an audio voice).
struct Noise {
    Vec3 position{0.0f};
    f32 level_db = 60.0f; ///< at 1 m
    std::string kind;     ///< footstep | door | impact | inject | hint
};

struct AiEvent {
    std::string kind;   ///< phase | state | heard | seen | caught | hint | suppressed
    std::string detail; ///< new phase / state, noise kind
    u64 entity = 0;
    Vec3 position{0.0f};
    f32 value = 0.0f;
};

struct Directive {
    bool dormant = false;
    bool retreat = false;
    f32 deny_radius_m = 0.0f; ///< investigate targets this close to the player are ignored
    std::optional<Vec3> hint; ///< investigate this point (director hint)
    Vec3 player{0.0f};        ///< feet
};

struct StalkerView {
    Vec3 position{0.0f};
    bool chasing = false;
    bool idle = false; ///< patrol / return: free for a hint
};

struct DirectorResult {
    Directive directive;
    i32 hint_stalker = -1; ///< index into the views
};

/// One fixed step of the director. `wake` = the wake condition holds (door opening / open).
[[nodiscard]] DirectorResult step_director(ecs::AiDirector& d, const Vec3& player, bool wake,
                                           std::span<const StalkerView> stalkers, const nav::NavMesh& nav, f32 dt,
                                           std::vector<AiEvent>& events);

struct StalkerContext {
    const nav::NavMesh* nav = nullptr;
    nav::Crowd* crowd = nullptr;
    u32 agent = 0;
    const audio::AcousticGeometry* acoustic = nullptr;
    bool hearing_direct_only = false; ///< comparison: distance only, walls ignored
    std::span<const Vec3> patrol;     ///< waypoint feet positions
    u64 entity = 0;
};

struct StalkerPerception {
    Vec3 player_eye{0.0f};
    Vec3 player_feet{0.0f};
    bool player_valid = false;
    std::span<const Noise> noises;
};

struct StalkerStepStats {
    u32 hearing_queries = 0;
    u32 heard = 0;
    u32 suppressed = 0;
    bool sees_player = false;
    f64 hearing_ms = 0.0;
    f64 sight_ms = 0.0;
};

/// One fixed step of a stalker at `position` (feet) facing `forward`: perception, state machine,
/// crowd target. Movement itself happens in Crowd::step afterwards.
void step_stalker(ecs::AiStalker& s, const Vec3& position, const Vec3& forward, const StalkerContext& ctx,
                  const Directive& directive, const StalkerPerception& perception, f32 dt,
                  std::vector<AiEvent>& events, StalkerStepStats& stats);

/// Seeds a 0 generator state from a seed (both brains; 0 stays 0 only for seed 0 -> remapped).
[[nodiscard]] u64 seed_state(u32 seed, u64 salt) noexcept;

} // namespace yr::ai

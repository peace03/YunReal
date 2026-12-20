#pragma once

// Item 196 (Phase C3): ECS glue of the AI layer. Each fixed step (after physics and machines):
//   1. scene geometry: static box Colliders -> NavMesh (built once, rebuilt when they change) and
//      acoustic BVH; PressureDoor leaves / door Interactables -> NavMesh obstacles (touched tiles
//      rebuilt within a per-step budget) and acoustic blockers (BVH rebuilt when they moved)
//   2. noises: player footsteps (from its motion), PressureDoor sequence changes, pushed noises
//      (physics impacts, MCP / scripts)
//   3. director (pacing) -> directive, then every stalker's brain, then the crowd moves them
//   4. stalker Transforms (feet, yaw), gait bob of their `body` child, live component state
// Scenes without AiNavigation / AiDirector / AiStalker never reach any of it (scene_uses()).

#include "yunreal/ai/brain.hpp"
#include "yunreal/audio/acoustics.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/navigation/crowd.hpp"
#include "yunreal/navigation/navmesh.hpp"

#include <array>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace yr::ai {

struct AiStats {
    bool active = false;
    u32 stalkers = 0;
    u32 obstacles = 0;
    u32 nav_tiles = 0;
    u32 nav_polys = 0;
    u32 nav_disabled_polys = 0;
    f64 nav_build_ms = 0.0;
    u64 nav_rebuilt_tiles = 0;
    u32 acoustic_boxes = 0;
    u32 acoustic_rebuilds = 0;
    u32 noises = 0;          ///< last step
    u32 hearing_queries = 0; ///< last step
    u64 heard_total = 0;
    u64 suppressed_total = 0;
    Vec3 player_feet{0.0f};  ///< last step (on the NavMesh when found)
    // Main-thread cost of the last step (ms).
    f64 step_ms = 0.0;
    f64 scene_ms = 0.0;      ///< geometry gather, obstacles, acoustic BVH rebuild
    f64 nav_update_ms = 0.0; ///< tile rebuilds
    f64 director_ms = 0.0;
    f64 brain_ms = 0.0;      ///< stalker brains (includes hearing / sight)
    f64 hearing_ms = 0.0;
    f64 sight_ms = 0.0;
    f64 crowd_ms = 0.0;      ///< paths + avoidance + surface moves
};

/// Step-cost percentiles over the recent history (up to 4096 steps).
struct AiCostSummary {
    u32 samples = 0;
    f64 p50_ms = 0.0;
    f64 p95_ms = 0.0;
    f64 p99_ms = 0.0;
    f64 max_ms = 0.0;
    f64 nav_update_max_ms = 0.0;
};

class AiWorld {
public:
    [[nodiscard]] static bool scene_uses(const ecs::World& world);
    void reset();
    /// A gameplay noise for the next step (impacts, scripts, MCP).
    void push_noise(const Noise& noise);
    /// One fixed step. Builds the NavMesh on first use.
    [[nodiscard]] Result<void> step(ecs::World& world, f32 dt);

    [[nodiscard]] const AiStats& stats() const noexcept { return stats_; }
    [[nodiscard]] AiCostSummary cost_summary() const;
    [[nodiscard]] std::span<const AiEvent> events() const noexcept { return events_; }
    void clear_events() noexcept { events_.clear(); }
    [[nodiscard]] const nav::NavMesh& navmesh() const noexcept { return nav_; }
    [[nodiscard]] const audio::AcousticGeometry& acoustic() const noexcept { return acoustic_; }
    /// Comparison switch: hearing by distance only (walls and doors ignored).
    void set_hearing_direct_only(bool on) noexcept { hearing_direct_only_ = on; }
    /// Path / straight-line report between two points on the current mesh (tools).
    [[nodiscard]] nav::NavPath path(const Vec3& a, const Vec3& b) const { return nav_.find_path(a, b); }
    /// Stalker feet of the last step, keyed by the stable entity key (name hash, else id).
    [[nodiscard]] std::vector<std::pair<u64, Vec3>> stalker_positions() const;

private:
    struct StalkerEntry {
        u32 agent = 0;
        Vec3 forward{0.0f, 0.0f, -1.0f};
        std::vector<Vec3> patrol;
        std::string patrol_key;
        u64 body = 0;
        std::array<f32, 3> body_rest{0.0f, 0.0f, 0.0f};
        bool body_rest_set = false;
        Vec3 written{0.0f};  ///< feet written last step (an external move teleports the agent)
        bool written_set = false;
    };
    struct BoxSource {
        u64 entity = 0;
        nav::NavBox box;      ///< current pose (acoustics)
        nav::NavBox nav_box;  ///< pose the NavMesh uses (a moving door leaf counts as closed until open)
        f32 transmission_db = -30.0f;
        f32 absorption = 0.1f;
        bool obstacle = false;
    };

    [[nodiscard]] Result<void> sync_scene(ecs::World& world);
    void gather_boxes(ecs::World& world);
    void gather_noises(ecs::World& world, const Vec3& player_feet, bool player_valid, f32 dt);

    nav::NavMesh nav_;
    nav::Crowd crowd_;
    audio::AcousticGeometry acoustic_;
    std::string nav_signature_;
    u64 static_hash_ = 0;
    u64 acoustic_hash_ = 0;
    u32 acoustic_age_ = 0;
    u32 step_count_ = 0;
    bool built_ = false;
    bool hearing_direct_only_ = false;
    std::vector<BoxSource> boxes_;
    std::unordered_map<u64, StalkerEntry> stalkers_;
    std::unordered_map<u64, std::string> door_states_;
    std::unordered_map<u64, nav::NavBox> closed_leaves_; ///< leaf pose while its door was shut
    std::vector<u64> obstacle_keys_;                     ///< sorted obstacle keys of the last sync
    std::vector<Noise> noises_;
    std::vector<Noise> pending_;
    std::vector<AiEvent> events_;
    Vec3 last_player_{0.0f};
    bool have_last_player_ = false;
    f32 stride_m_ = 0.0f;
    AiStats stats_;
    std::array<f32, 4096> history_{};
    std::array<f32, 4096> nav_history_{};
    u32 history_count_ = 0;
    u32 history_head_ = 0;
};

} // namespace yr::ai

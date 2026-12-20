#pragma once

// Item 196 (Phase C3): agents walking NavMesh paths with local avoidance.
//   rvo2          RVO2 (Apache-2.0) ORCA velocities from each agent's path direction (default)
//   detour_crowd  Detour's dtCrowd (path corridor + sampled velocity avoidance), the comparison
//   none          path following only (agents pass through each other)
// The rvo2 / none modes follow straight paths from NavMesh::find_path and keep agents on the mesh
// with move_along_surface; agents replan when their target moves, when the mesh changed (tile
// rebuilds) or every `replan_s`.

#include "yunreal/core/types.hpp"
#include "yunreal/navigation/navmesh.hpp"

#include <memory>
#include <vector>

namespace yr::nav {

enum class AvoidanceMode : u8 { rvo2, detour_crowd, none };

struct CrowdConfig {
    AvoidanceMode mode = AvoidanceMode::rvo2;
    f32 neighbor_dist_m = 4.0f;
    u32 max_neighbors = 10;
    f32 time_horizon_s = 2.0f;
    f32 replan_s = 1.0f;
    f32 arrive_radius_m = 0.25f;
    u32 max_agents = 128;
};

struct CrowdAgentParams {
    f32 radius_m = 0.35f;
    f32 max_speed_mps = 1.5f;
    f32 max_accel_mps2 = 8.0f;
};

struct CrowdStats {
    u32 agents = 0;
    u32 replans = 0;       ///< last step
    f64 step_ms = 0.0;     ///< last step total
    f64 path_ms = 0.0;     ///< last step: path queries
    f64 avoid_ms = 0.0;    ///< last step: avoidance (RVO2 doStep / dtCrowd::update)
};

class Crowd {
public:
    Crowd();
    ~Crowd();
    Crowd(Crowd&&) noexcept;
    Crowd& operator=(Crowd&&) noexcept;

    /// `nav` must outlive the crowd (and be built for detour_crowd).
    void init(const NavMesh* nav, const CrowdConfig& config);
    [[nodiscard]] u32 add_agent(const Vec3& position, const CrowdAgentParams& params);
    void set_target(u32 agent, const Vec3& target, f32 speed_mps);
    void stop(u32 agent);
    void teleport(u32 agent, const Vec3& position);
    void step(f32 dt);

    [[nodiscard]] u32 size() const noexcept;
    [[nodiscard]] Vec3 position(u32 agent) const;
    [[nodiscard]] Vec3 velocity(u32 agent) const;
    /// Within arrive_radius of the target (or stopped / no path).
    [[nodiscard]] bool arrived(u32 agent) const;
    /// Still has a target but has not moved (> 8 cm/s) for `seconds`: blocked, or parked at the end of
    /// a partial path (target behind a closed door).
    [[nodiscard]] bool stalled(u32 agent, f32 seconds = 1.0f) const;
    /// False when the last plan found no path (target unreachable; partial paths count as found).
    [[nodiscard]] bool has_path(u32 agent) const;
    [[nodiscard]] bool path_complete(u32 agent) const;
    [[nodiscard]] const CrowdStats& stats() const noexcept;
    [[nodiscard]] AvoidanceMode mode() const noexcept;

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::nav

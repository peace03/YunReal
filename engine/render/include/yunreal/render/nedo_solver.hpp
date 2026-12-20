#pragma once

// Item 204 (Phase D1-b) experiment, bench only: Vulkan compute port of the NeDO learned optimizer
// (zhojyu/nedo, Apache-2.0 code) solving the same soft tissue tetrahedra as the XPBD solver. The
// public NeDO weights may be non-commercial (SMPL / VTO training data), so they are never in the
// repository: the caller loads the float blob written by docs/experiments/phase_d1b/tools/
// nedo_extract.py from a local path. Not used by the runtime (see phase_d1b/IMPOSSIBLE.md).

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/rhi/rhi_command_list.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace yr::render {

/// Floats of LearnedOptimizer(width 96, depth 1) in nedo_extract.py order.
inline constexpr u32 kNedoWeightCount = 113574;

struct NedoRegionDesc {
    std::vector<Vec3> rest;
    std::vector<std::array<u32, 4>> tets;
    std::vector<std::array<u32, 2>> edges;  ///< graph edges (unique tet edges)
    std::vector<u8> pinned;
    std::vector<f32> mass;                  ///< kg
};

/// Per-step inputs of one region (world space).
struct NedoRegionFrame {
    std::span<const Vec3> targets;           ///< per node (pinned nodes follow it exactly)
    std::span<const Vec3> target_velocity;   ///< per node (relative damping)
    std::span<const std::array<Vec3, 3>> dm_inv_columns; ///< per tet: Dm^-1 of the rest (skinned) shape
    std::span<const Vec2> volume;            ///< per tet: (rest volume, volume target ratio J*)
    Vec3 core_a{0.0f}, core_b{0.0f};
    f32 core_radius = 0.0f;
};

struct NedoParams {
    u32 iterations = 15;
    f32 dt = 1.0f / 60.0f;
    f32 damping = 9.0f;      ///< 1/s on the velocity relative to the target motion
    f32 goal_w2 = 0.0f;      ///< 1/s^2: goal spring to the target, k = node mass x goal_w2
    f32 core_k = 1e4f;       ///< N/m core capsule penalty
    f32 mu = 0.0f, lambda = 0.0f;
    f32 max_log_scale = -4.7677f; ///< upstream clamp log(0.5 x DAT gamma 0.85 x query radius 0.02 m)
};

class NedoSolver {
public:
    NedoSolver();
    ~NedoSolver();
    NedoSolver(const NedoSolver&) = delete;
    NedoSolver& operator=(const NedoSolver&) = delete;

    /// Compiles shaders/skin/nedo_solver.slang and uploads the weights (kNedoWeightCount floats).
    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device, std::span<const f32> weights, const std::string& shader_dir = {});
    /// Adds a region before finalize(); returns its id.
    [[nodiscard]] Result<u32> add_region(const NedoRegionDesc& desc);
    /// Builds the static buffers (incidence, graph) and the state, positions = rest.
    [[nodiscard]] Result<void> finalize();
    /// Uploads this step's inputs of a region; reset = positions / velocities to the targets.
    [[nodiscard]] Result<void> set_frame(u32 region, const NedoRegionFrame& frame, bool reset);
    /// Records one time step (all regions): 1 + 3 x iterations + 1 dispatches named nedo_*.
    [[nodiscard]] Result<void> record(rhi::IRhiCommandList& cmd, const NedoParams& params);
    [[nodiscard]] u32 dispatches_per_step(const NedoParams& params) const noexcept { return 2u + 3u * params.iterations; }
    /// Test / bench helper: submits a copy and reads a region's positions back.
    [[nodiscard]] Result<std::vector<Vec3>> read_positions(u32 region);
    void destroy();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// Weight offsets (floats) in nedo_extract.py order, 24 entries.
[[nodiscard]] std::array<u32, 24> nedo_weight_offsets() noexcept;

} // namespace yr::render

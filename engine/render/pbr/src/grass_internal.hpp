#pragma once

// Stage 2.5 GPU grass pass state (grass_pass.cpp): placement compute, interaction RT, blade draws.
// GPU structs mirror shaders/pbr/grass_common.slang.
#include "yunreal/render/grass.hpp"

#include <array>
#include <optional>
#include <vector>

namespace yr::render::pbr_detail {

class RingBufferArena;

struct alignas(16) GrassConstantsGpu {
    std::array<f32, 16> view_proj{};
    std::array<f32, 16> prev_view_proj{};
    std::array<std::array<f32, 4>, 6> planes{};
    std::array<f32, 4> jitter_inv_res{0.0f, 0.0f, 1.0f, 1.0f};
    std::array<f32, 4> camera_pos{};
    std::array<i32, 4> grid{};
    std::array<f32, 4> grid_params{};
    std::array<f32, 4> blade0{};
    std::array<f32, 4> blade1{};
    std::array<f32, 4> base_color{};
    std::array<f32, 4> tip_color{};
    std::array<f32, 4> clump{};
    std::array<f32, 4> rules{};
    std::array<std::array<f32, 4>, 2> layer_density{};
    std::array<u32, 4> info{};
    std::array<u32, 4> caps{};
    std::array<f32, 4> terrain_origin{};
    std::array<f32, 4> terrain_extent{};
    std::array<f32, 4> terrain_misc{};
    FoliageWindGpu wind{};
    FoliageWindGpu prev_wind{};
    std::array<f32, 4> interact{};
    std::array<i32, 4> rt_window{};
    std::array<std::array<f32, 4>, kMaxFoliageInteractors> interactors{};
    // Phase H-b biome look
    std::array<f32, 4> shape{};
    std::array<f32, 4> root_color{};
    std::array<f32, 4> macro_color{};
    std::array<f32, 4> backlight{};
    std::array<f32, 4> to_sun{};
};
static_assert(sizeof(GrassConstantsGpu) == 832);

struct alignas(16) GrassDrawGpu {
    std::array<u32, 4> info{}; // x: first blade, y: segments
};

/// GrassBlade of grass_common.slang.
inline constexpr u64 kGrassBladeBytes = 32;
inline constexpr u32 kGrassNearIndexCount = 3u * (2u * (kGrassNearSegments - 1u) + 1u);
inline constexpr u32 kGrassFarIndexCount = 3u * (2u * (kGrassFarSegments - 1u) + 1u);

/// Triangle indices of a blade of `segments` rings (2 vertices each) and a tip vertex.
[[nodiscard]] std::vector<u32> grass_blade_indices(u32 segments);

/// Near list capacity of `max_blades` (the far list gets the rest).
[[nodiscard]] constexpr u32 grass_near_capacity(u32 max_blades) noexcept {
    return max_blades / 4u;
}

/// Resources the grass pass borrows from PbrPipeline::Impl.
struct GrassContext {
    rhi::IRhiDevice& device;
    RingBufferArena& ubo;
    rhi::SamplerHandle clamp_sampler{};
    rhi::TextureHandle white{};
    rhi::TextureHandle fallback_layers{};
    bool reversed_z = false;
};

struct GrassPassState {
    bool initialized = false;
    std::optional<Error> init_error;
    std::vector<rhi::ShaderHandle> shaders;
    rhi::PipelineHandle gbuffer_pso{};
    rhi::PipelineHandle gbuffer_legacy_pso{};
    rhi::ComputePipelineHandle cs_reset{};
    rhi::ComputePipelineHandle cs_generate{};
    rhi::ComputePipelineHandle cs_finalize{};
    rhi::ComputePipelineHandle cs_interaction{};
    rhi::BufferHandle index_buffer{};
    rhi::BufferHandle blades{};
    rhi::BufferHandle counters{};
    rhi::BufferHandle args{};
    u32 blade_capacity = 0;

    // Interaction RT ping-pong: rt[rt_cur] holds the newest frame.
    std::array<rhi::TextureHandle, 2> rt{};
    u32 rt_cur = 0;
    bool rt_valid = false;
    std::array<i32, 2> rt_window{};

    std::optional<PbrGrassData> data;

    static constexpr u32 kStatsRing = 3;
    std::array<rhi::BufferHandle, kStatsRing> stats_staging{};
    std::array<u64, kStatsRing> stats_seq{};
    std::array<u64, kStatsRing> stats_recorded_at{};
    std::array<u32, kStatsRing> stats_cells{};
    u64 stats_next_seq = 1;
    GrassStats last_stats{};

    [[nodiscard]] Result<void> ensure_initialized(rhi::IRhiDevice& device, bool reversed_z_depth);
    void destroy(rhi::IRhiDevice& device);
    /// Interaction RT update, placement and the two blade draws (own render pass, loads the G-Buffer).
    [[nodiscard]] Result<void> render_gbuffer(GrassContext& ctx, rhi::IRhiCommandList& cmd, const PbrCameraData& camera,
                                              const PbrGbufferTargets& targets, const PbrTerrainData& terrain);
    [[nodiscard]] GrassStats read_stats(rhi::IRhiDevice& device);

private:
    [[nodiscard]] Result<void> init_pipelines(rhi::IRhiDevice& device, bool reversed_z_depth);
    [[nodiscard]] Result<void> ensure_resources(rhi::IRhiDevice& device, u32 max_blades);
};

} // namespace yr::render::pbr_detail

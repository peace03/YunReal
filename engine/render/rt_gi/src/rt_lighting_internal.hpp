#pragma once

#include "rt_gi_internal.hpp"
#include "yunreal/render/rt_lighting.hpp"

#include <array>
#include <optional>

namespace yr::render {

namespace rtl {

inline constexpr u32 kCascades = 3;
inline constexpr std::array<u32, 3> kGrid{16, 8, 16}; // probes per axis (x, y, z) per cascade
inline constexpr u32 kProbesPerCascade = kGrid[0] * kGrid[1] * kGrid[2];
inline constexpr u32 kProbeCount = kProbesPerCascade * kCascades;
inline constexpr u32 kIrrTile = 8;
inline constexpr u32 kDistTile = 16;
inline constexpr u32 kAtlasCols = kGrid[0] * kGrid[1];
inline constexpr u32 kAtlasRows = kGrid[2] * kCascades;
inline constexpr u32 kMaxRays = 128;
inline constexpr u32 kTileSize = 16;
inline constexpr u32 kMaxTileLights = 64;
inline constexpr u32 kMaxLights = 4096;
inline constexpr u32 kLowResScale = 2; // probe sampling and ReSTIR run at half resolution
inline constexpr u32 kHcCapacity = 1u << 18; // surface hash cache cells (power of two)

enum Pso : u32 {
    kDdgiTrace = 0,
    kDdgiUpdateIrr,
    kDdgiUpdateDist,
    kDdgiSample,
    kRestirCull,
    kRestirInitial,
    kRestirSpatial,
    kRestirShade,
    kRestirTemporal,
    kRestirAtrous,
    kUpsample,
    kHcTrace,
    kHcResolve,
    kHcSample,
    kPsoCount,
};

/// Mirror of cbuffer RtLightingConstants (shaders/rt/rtl_common.slang).
struct alignas(16) ConstantsGpu {
    std::array<f32, 16> inv_view_proj{};
    std::array<f32, 16> view_proj{};
    std::array<f32, 16> prev_view_proj{};
    std::array<f32, 4> camera_pos{};
    std::array<f32, 4> prev_camera_pos{};
    std::array<f32, 4> sun_dir{};
    std::array<f32, 4> sun_radiance{};
    std::array<f32, 4> sky{};
    std::array<u32, 4> size{};
    std::array<std::array<f32, 4>, kCascades> cascade_origin{};
    std::array<std::array<i32, 4>, kCascades> cascade_base{};
    std::array<u32, 4> probe_grid{};
    std::array<f32, 4> probe_params{};
    std::array<u32, 4> probe_sched{};
    std::array<f32, 4> terrain_origin{};
    std::array<f32, 4> terrain_size{};
    std::array<f32, 4> terrain_albedo{};
    std::array<u32, 4> light_params{};
    std::array<u32, 4> tiles{};
    std::array<f32, 4> misc{};
    std::array<u32, 4> lowres{};
    std::array<f32, 4> probe_tint{1.0f, 1.0f, 1.0f, 0.0f}; ///< ECR-G14 rgb: probe irradiance tint
};
static_assert(sizeof(ConstantsGpu) == 560);

struct LightGpu {
    std::array<f32, 4> position_range{};
    std::array<f32, 4> radiance{};
};
static_assert(sizeof(LightGpu) == 32);

/// Probe window of one cascade: world probe index of window slot (0, 0, 0).
[[nodiscard]] std::array<i32, 3> cascade_base(const std::array<f32, 3>& camera, f32 spacing) noexcept;

} // namespace rtl

struct RtLightingPipeline::Impl {
    bool initialized = false;
    bool reversed_z = true;
    bool software = false; ///< G4-c: compute BVH instead of the TLAS
    SoftRayBuffers soft{};
    rhi::ShaderHandle shaders[rtl::kPsoCount]{};
    rhi::ComputePipelineHandle psos[rtl::kPsoCount]{};
    RtUploadArena ubo_arena;
    RtUploadArena ssbo_arena;
    rhi::SamplerHandle point_sampler{};
    rhi::SamplerHandle linear_sampler{};
    // Fallbacks for unused bindings.
    rhi::TextureHandle fb_tex{};      // 1x1 RGBA16F (SRV)
    rhi::TextureHandle fb_r32{};      // 1x1 R32F (terrain heights)
    rhi::TextureHandle fb_array{};    // 1x1x2 RGBA8 array
    rhi::TextureHandle fb_cube{};     // 1x1 cube
    rhi::TextureHandle fb_uav{};      // 1x1 RGBA16F (UAV)
    rhi::BufferHandle fb_buffer{};    // 256 B storage

    std::optional<RtLightingTerrain> terrain;
    IblResources environment{};
    ProbeGiSettings probe_settings{};
    ProbeGiMethod probe_settings_method = ProbeGiMethod::Probes; // method the probe targets were made for
    ManyLightsSettings light_settings{};
    RtLightingStats stats{};
    u32 frame = 0;

    // Probe GI (resolution independent).
    rhi::TextureHandle irr_atlas{};
    rhi::TextureHandle dist_atlas{};
    rhi::TextureHandle rays{};
    rhi::BufferHandle probe_state{};
    rhi::TextureHandle probe_lo{};  // per low-res pixel
    rhi::TextureHandle probe_out{}; // per pixel (upsampled)
    rhi::BufferHandle hc_keys{};    // hash cache (ProbeGiMethod::HashCache)
    rhi::BufferHandle hc_data{};
    // ReSTIR DI.
    rhi::BufferHandle tile_lights{};
    u32 tile_capacity = 0;
    rhi::BufferHandle res_init{};
    rhi::BufferHandle res_final[2]{};
    rhi::TextureHandle geom[2]{};
    rhi::TextureHandle noisy{};
    rhi::TextureHandle hist[2]{};
    rhi::TextureHandle scratch[2]{};
    rhi::TextureHandle light_out{};
    bool light_history_valid = false;
    u32 cur = 0; // ping-pong index of this frame
    u32 width = 0;
    u32 height = 0;
    u32 lo_width = 0;
    u32 lo_height = 0;
    std::array<f32, 3> prev_camera{0.0f, 0.0f, 0.0f};
    bool has_prev_camera = false;

    void destroy_probe_targets(rhi::IRhiDevice& device);
    void destroy_light_targets(rhi::IRhiDevice& device);
};

/// Records every enabled pass of the frame (one RDG pass "rt_lighting").
[[nodiscard]] Result<void> rtl_record(RtLightingPipeline::Impl& s, rhi::IRhiDevice& device,
                                      rhi::IRhiCommandList& cmd, const PbrCameraData& camera,
                                      const PbrLightData& lights, const PbrRayScene& scene,
                                      const RdgExecutionContext& ctx);

} // namespace yr::render

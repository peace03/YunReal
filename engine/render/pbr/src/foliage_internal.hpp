#pragma once

// ECR-G03/G04 foliage pass state (foliage_pass.cpp: pipelines and draws, foliage_cull.cpp: GPU
// culling, Hi-Z and indirect arguments, foliage_impostor.cpp: impostor bake). GPU structs mirror
// shaders/pbr/foliage_common.slang and foliage_cull.slang.
#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/render/foliage.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <vector>

namespace yr::render::pbr_detail {

class RingBufferArena;

struct alignas(16) FoliageWindGpu {
    std::array<f32, 4> dir_strength{1.0f, 0.0f, 0.0f, 0.0f};
    std::array<f32, 4> offset_time{0.0f, 0.0f, 0.0f, 24.0f};
    std::array<f32, 4> params{1.0f, 0.0f, 0.0f, 0.0f};
};
static_assert(sizeof(FoliageWindGpu) == 48);

struct alignas(16) FoliageFrameConstantsGpu {
    std::array<f32, 16> view_proj{};
    std::array<f32, 16> prev_view_proj{};
    std::array<f32, 4> jitter_inv_res{0.0f, 0.0f, 1.0f, 1.0f};
    std::array<f32, 4> camera_pos{0.0f, 0.0f, 0.0f, 0.0f};
    std::array<f32, 4> frame_flags{0.0f, 0.0f, 0.0f, 0.0f};
    FoliageWindGpu wind{};
    FoliageWindGpu prev_wind{};
    std::array<std::array<f32, 4>, kMaxFoliageInteractors> interactors{};
    std::array<std::array<f32, 4>, kMaxFoliageInteractors> prev_interactors{};
    std::array<f32, 4> light_dir{}; ///< xyz: unit direction toward the sun (CSM casters only)
};
static_assert(sizeof(FoliageFrameConstantsGpu) == 544);

struct alignas(16) FoliageDrawConstantsGpu {
    std::array<f32, 4> base_color{1.0f, 1.0f, 1.0f, 1.0f};
    std::array<f32, 4> pbr_params{0.0f, 1.0f, 0.0f, 0.0f};
    std::array<f32, 4> lod_params{-1.0f, 0.0f, 1.0f, 0.0f};
    std::array<u32, 4> draw_info{0u, 0u, 0u, 0u};
    std::array<f32, 4> species0{1.0f, 1.0f, 1.0f, 1.0f};
    std::array<f32, 4> species1{0.0f, 0.0f, 0.0f, 1.0f};
    std::array<f32, 4> uv_matrix{1.0f, 0.0f, 0.0f, 1.0f}; // material UV transform (mesh draws)
    std::array<f32, 4> uv_offset{0.0f, 0.0f, 0.0f, 0.0f}; // xy: UV offset
    std::array<f32, 4> wind_lod{0.0f, 0.0f, 0.0f, 0.0f};  // xy: wind fade band (y <= x: none)
};
static_assert(sizeof(FoliageDrawConstantsGpu) == 144);

struct alignas(16) FoliageSpeciesGpu {
    std::array<f32, 4> lod_ends{};
    std::array<f32, 4> bounds{};
    std::array<u32, 4> info{};
    std::array<f32, 4> margin{}; // x: absolute radius margin, y: radius margin per unit scale
};
static_assert(sizeof(FoliageSpeciesGpu) == 64);

struct alignas(16) FoliageCullConstantsGpu {
    std::array<f32, 16> frustum_view_proj{};
    std::array<f32, 16> hiz_view_proj{};
    std::array<std::array<f32, 4>, 6> planes{};
    std::array<std::array<f32, 4>, 16> shadow_planes{};
    std::array<f32, 4> camera{};
    std::array<u32, 4> counts{};
    std::array<u32, 4> params{};
    std::array<u32, 4> params2{};
};
static_assert(sizeof(FoliageCullConstantsGpu) == 544);

// Counter and list layout (foliage_cull.slang).
inline constexpr u32 kFoliageLodCount = 3;
inline constexpr u32 kFoliageCounterRejected = 96;
inline constexpr u32 kFoliageCounterVisible = 97;
inline constexpr u32 kFoliageCounterShadow = 128;
inline constexpr u32 kFoliageCounterShadowImpostor = 192;
inline constexpr u32 kFoliageCounterCount = 256;
inline constexpr u32 kFoliageRegionRejected = 6;
inline constexpr u32 kFoliageRegionShadow = 7;
inline constexpr u32 kFoliageRegionShadowImpostor = 11;
inline constexpr u32 kFoliageRegionCount = 15;
inline constexpr u32 kFoliageCascades = 4;

[[nodiscard]] constexpr u32 foliage_camera_counter(u32 phase, u32 lod, u32 species) noexcept {
    return (phase * kFoliageLodCount + lod) * kMaxFoliageSpecies + species;
}
[[nodiscard]] constexpr u32 foliage_shadow_counter(u32 cascade, u32 species) noexcept {
    return kFoliageCounterShadow + cascade * kMaxFoliageSpecies + species;
}
[[nodiscard]] constexpr u32 foliage_shadow_impostor_counter(u32 cascade, u32 species) noexcept {
    return kFoliageCounterShadowImpostor + cascade * kMaxFoliageSpecies + species;
}

[[nodiscard]] inline bool foliage_has_impostor(const PbrFoliageSpecies& s) noexcept {
    return s.impostor.albedo_alpha.is_valid() && s.impostor.normal_thickness.is_valid() &&
           s.impostor_distance_m > 0.0f;
}

/// {LOD0 end, LOD1 end, cull distance, fade width}: shared by the cull and the draw dither.
[[nodiscard]] inline std::array<f32, 4> foliage_lod_ends(const PbrFoliageSpecies& s) noexcept {
    const f32 cull = std::max(s.cull_distance_m, 0.0f);
    const f32 e0 = std::clamp(s.lod1_distance_m, 0.0f, cull);
    const f32 e1 = foliage_has_impostor(s) ? std::clamp(s.impostor_distance_m, e0, cull) : cull;
    return {e0, e1, cull, std::max(s.fade_width_m, 0.0f)};
}

/// One fixed-count indirect draw: `arg` indexes the 20 B argument slots.
struct FoliageDrawRef {
    u32 arg = 0;
    u32 counter = 0;
    u32 list_offset = 0;
    u32 species = 0;
    u32 lod = 0;      ///< 0, 1 = mesh LODs, 2 = impostor
    u32 group = 0;    ///< phase (camera) or cascade (shadow)
    const PbrFoliageMesh* mesh = nullptr; ///< nullptr = impostor quad
    u32 part = 0;
    bool shadow = false; ///< CSM caster: the LOD1 mesh covers [0, impostor transition) without fade-in
    bool impostor_only = false; ///< CSM impostor caster of a cascade without mesh casters: no fade-in either
};

/// Resources the foliage passes borrow from PbrPipeline::Impl.
struct FoliageContext {
    rhi::IRhiDevice& device;
    RingBufferArena& ubo;
    RingBufferArena& storage;
    rhi::SamplerHandle sampler{};
    rhi::TextureHandle white{};
    rhi::TextureHandle flat_normal{};
    bool reversed_z = false;
};

struct FoliagePassState {
    bool initialized = false;
    std::optional<Error> init_error; ///< first pipeline failure; foliage stays off until destroy()
    bool reversed_z = false;
    // Shaders / pipelines (created on first use: scenes without foliage compile nothing).
    std::vector<rhi::ShaderHandle> shaders;
    rhi::PipelineHandle gbuffer_pso{};
    rhi::PipelineHandle gbuffer_legacy_pso{};
    rhi::PipelineHandle shadow_pso{};
    rhi::PipelineHandle impostor_pso{};
    rhi::PipelineHandle impostor_legacy_pso{};
    rhi::PipelineHandle impostor_shadow_pso{};
    u32 impostor_grid = kFoliageImpostorGrid;
    bool impostor_pdo = false;
    rhi::PipelineHandle bake_pso{};
    rhi::ComputePipelineHandle cs_reset{};
    rhi::ComputePipelineHandle cs_cull{};
    rhi::ComputePipelineHandle cs_cull_late{};
    rhi::ComputePipelineHandle cs_cull_shadow{};
    rhi::ComputePipelineHandle cs_build_args{};
    rhi::ComputePipelineHandle cs_hiz_copy{};
    rhi::ComputePipelineHandle cs_hiz_down{};
    rhi::ComputePipelineHandle cs_impostor_dilate{};
    rhi::ComputePipelineHandle cs_impostor_down{};
    rhi::BufferHandle quad_ib{};
    rhi::BufferHandle pivot_dummy{}; ///< binding 8 of draws without pivot data

    std::optional<PbrFoliageData> data;

    // Per-instance work buffers, sized for `capacity` instances / `arg_capacity` draws.
    rhi::BufferHandle lists{};
    rhi::BufferHandle counters{};
    rhi::BufferHandle args{};
    u32 capacity = 0;
    u32 arg_capacity = 0;
    std::vector<FoliageDrawRef> camera_draws;
    std::vector<FoliageDrawRef> shadow_draws;

    // Persistent Hi-Z (R32F mip chain of the last G-Buffer depth) and its projection.
    rhi::TextureHandle hiz{};
    u32 hiz_width = 0;
    u32 hiz_height = 0;
    u32 hiz_mips = 0;
    bool hiz_valid = false;
    std::array<f32, 16> hiz_view_proj{};

    // Counter readback ring (like the terrain SVT feedback).
    static constexpr u32 kStatsRing = 3;
    std::array<rhi::BufferHandle, kStatsRing> stats_staging{};
    std::array<u64, kStatsRing> stats_seq{};
    std::array<u64, kStatsRing> stats_recorded_at{};
    u64 stats_next_seq = 1;
    FoliageStats last_stats{};
    u32 frame = 0;
    // Indirect draws (camera, shadow) being recorded and those of the last finished render_gbuffer.
    std::array<u32, 2> frame_draws{};
    std::array<u32, 2> last_frame_draws{};

    [[nodiscard]] Result<void> ensure_initialized(rhi::IRhiDevice& device, bool reversed_z_depth);
    [[nodiscard]] Result<void> init_pipelines(rhi::IRhiDevice& device, bool reversed_z_depth);
    void destroy(rhi::IRhiDevice& device);
    [[nodiscard]] bool drawable() const noexcept;

    // foliage_pass.cpp
    [[nodiscard]] Result<void> render_gbuffer(FoliageContext& ctx, rhi::IRhiCommandList& cmd,
                                              const PbrCameraData& camera, const PbrGbufferTargets& targets);
    /// Both culling phases and their G-Buffer draws (render_gbuffer closes the frame's counts).
    [[nodiscard]] Result<void> record_gbuffer(FoliageContext& ctx, rhi::IRhiCommandList& cmd,
                                              const PbrCameraData& camera, const PbrGbufferTargets& targets);
    [[nodiscard]] Result<void> render_shadow(FoliageContext& ctx, rhi::IRhiCommandList& cmd,
                                             const PbrCameraData& camera, const std::array<f32, 16>& light_view_proj,
                                             const std::array<f32, 3>& sun_direction, rhi::TextureHandle shadow_array,
                                             u32 cascade);
    [[nodiscard]] FoliageStats read_stats(rhi::IRhiDevice& device);
    /// Drops the counters and pending readbacks (new instance data).
    void reset_stats() noexcept;

    // foliage_cull.cpp
    [[nodiscard]] Result<void> prepare_frame(rhi::IRhiDevice& device);
    [[nodiscard]] Result<void> cull_camera(FoliageContext& ctx, rhi::IRhiCommandList& cmd,
                                           const PbrCameraData& camera, u32 phase);
    [[nodiscard]] Result<void> build_hiz(FoliageContext& ctx, rhi::IRhiCommandList& cmd,
                                         const PbrCameraData& camera, rhi::TextureHandle depth);
    [[nodiscard]] Result<void> cull_shadows(FoliageContext& ctx, rhi::IRhiCommandList& cmd,
                                            const PbrCameraData& camera, const CsmCascadeData& csm);
    void record_stats_copy(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd);

    // foliage_impostor.cpp
    [[nodiscard]] Result<void> init_impostor(rhi::IRhiDevice& device, asset::IShaderCompiler& compiler,
                                             const std::filesystem::path& shader_dir);
    [[nodiscard]] Result<PbrFoliageImpostor> bake_impostor(FoliageContext& ctx, const PbrFoliageMesh& mesh,
                                                          const FoliageBounds& bounds);
};

// Pipeline layout helpers shared by foliage_pass.cpp and foliage_impostor.cpp.
[[nodiscard]] inline rhi::ResourceBindingDesc foliage_bind(u32 b, rhi::BindingKind kind) {
    const bool tex = kind == rhi::BindingKind::TextureSrv || kind == rhi::BindingKind::TextureUav;
    return {.set = 0, .binding = b, .is_texture = tex, .kind = kind};
}

/// Locations follow the order: shaders without normal mapping (shadow, bake) skip TANGENT.
[[nodiscard]] inline std::vector<rhi::VertexAttribute> foliage_vertex_attributes(bool tangent = true) {
    std::vector<rhi::VertexAttribute> a = {
        {.semantic_name = "POSITION", .format = rhi::Format::RGB32_FLOAT,
         .offset_bytes = static_cast<u32>(offsetof(FoliageVertex, position))},
        {.semantic_name = "NORMAL", .format = rhi::Format::RGB32_FLOAT,
         .offset_bytes = static_cast<u32>(offsetof(FoliageVertex, normal))},
        {.semantic_name = "TANGENT", .format = rhi::Format::RGBA32_FLOAT,
         .offset_bytes = static_cast<u32>(offsetof(FoliageVertex, tangent))},
        {.semantic_name = "TEXCOORD", .format = rhi::Format::RG32_FLOAT,
         .offset_bytes = static_cast<u32>(offsetof(FoliageVertex, uv0))},
        {.semantic_name = "COLOR", .format = rhi::Format::RGBA8_UNORM,
         .offset_bytes = static_cast<u32>(offsetof(FoliageVertex, color))},
    };
    if (!tangent) a.erase(a.begin() + 2);
    return a;
}

[[nodiscard]] inline std::vector<rhi::Format> foliage_gbuffer_formats(bool emissive) {
    std::vector<rhi::Format> f = {rhi::Format::RGBA8_UNORM, rhi::Format::RGBA16_FLOAT, rhi::Format::RGBA8_UNORM,
                                  rhi::Format::RG16_FLOAT};
    if (emissive) f.push_back(rhi::Format::RGBA16_FLOAT);
    return f;
}

/// Gribb-Hartmann planes (world space, inward, normalized) of a column-major RH_ZO view-projection
/// (foliage_cull.cpp; also the grass placement frustum).
[[nodiscard]] std::array<std::array<f32, 4>, 6> extract_planes(const std::array<f32, 16>& vp) noexcept;

/// Frame constants (wind, interactors, camera) for a view (camera or CSM cascade).
[[nodiscard]] FoliageFrameConstantsGpu make_foliage_frame(const PbrFoliageData& data, const PbrCameraData& camera,
                                                          const std::array<f32, 16>& view_proj,
                                                          const std::array<f32, 16>& prev_view_proj);

} // namespace yr::render::pbr_detail

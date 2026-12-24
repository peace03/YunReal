#pragma once

#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/render/postfx_passes.hpp"

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace yr::render {

namespace postfx_detail {

/// Screen-size dependent targets of the cinematic passes (DoF, motion blur). Copied as a whole
/// by PostFxPipeline::resize.
struct CinemaTargets {
    rhi::TextureHandle dof_half{};      ///< half-res colour + signed CoC radius (full-res px)
    rhi::TextureHandle dof_tile{};      ///< near-field CoC max per 8x8 half-res tile
    rhi::TextureHandle dof_far{};       ///< half-res far-field gather
    rhi::TextureHandle dof_near{};      ///< half-res near-field gather (alpha = coverage)
    rhi::TextureHandle dof_out{};
    rhi::TextureHandle mb_tile{};       ///< 16x16 tile max velocity (px)
    rhi::TextureHandle mb_neighbor{};   ///< 3x3 neighbourhood max of mb_tile
    rhi::TextureHandle mb_out{};
    u32 half_w = 1;
    u32 half_h = 1;
    u32 dof_tile_w = 1;
    u32 dof_tile_h = 1;
    u32 mb_tile_w = 1;
    u32 mb_tile_h = 1;
    bool dof_has_output = false;
    bool mb_has_output = false;
};

struct CinemaPipelines {
    rhi::ShaderHandle dof_prefilter_cs{};
    rhi::ComputePipelineHandle dof_prefilter_pipe{};
    rhi::ShaderHandle dof_tile_cs{};
    rhi::ComputePipelineHandle dof_tile_pipe{};
    rhi::ShaderHandle dof_gather_cs{};
    rhi::ComputePipelineHandle dof_gather_pipe{};
    rhi::ShaderHandle dof_composite_cs{};
    rhi::ComputePipelineHandle dof_composite_pipe{};
    rhi::ShaderHandle mb_tile_cs{};
    rhi::ComputePipelineHandle mb_tile_pipe{};
    rhi::ShaderHandle mb_neighbor_cs{};
    rhi::ComputePipelineHandle mb_neighbor_pipe{};
    rhi::ShaderHandle mb_gather_cs{};
    rhi::ComputePipelineHandle mb_gather_pipe{};
    // A failed lazy compile is remembered per effect: warn once, skip the effect, never retry.
    bool dof_compile_failed = false;
    bool mb_compile_failed = false;
    // Test-only fault injection (survives destroy): make the next lazy compile fail.
    bool inject_dof_failure = false;
    bool inject_mb_failure = false;
};

/// ECR-G07 cloud temporal targets (created on first cloud frame, dropped with the screen size).
struct CloudTargets {
    rhi::TextureHandle trace{};      ///< 1/4 (or full in reference mode) RGBA16F: rgb in-scatter, a transmittance
    rhi::TextureHandle trace_dist{}; ///< R16F representative cloud distance (m)
    std::array<rhi::TextureHandle, 2> history{}; ///< full-res ping-pong (a < 0 = geometry pixel)
    u32 trace_w = 0;
    u32 trace_h = 0;
    u32 full_w = 0;
    u32 full_h = 0;
    u32 divisor = 4;
    u32 write = 0;
    u32 frame = 0;
    bool has_history = false;
    u32 last_frame_index = 0; ///< camera.frame_index of the last cloud frame (continuity check)
    std::array<f32, 2> prev_offset{0.0f, 0.0f};
};

/// Phase H-b lens droplets (postfx_lens.cpp): everything is created on first use.
struct LensDroplets {
    rhi::ShaderHandle map_cs{};
    rhi::ComputePipelineHandle map_pipe{};
    rhi::ShaderHandle tonemap_cs{};
    rhi::ComputePipelineHandle tonemap_pipe{}; ///< tone mapping variant YR_LENS_DROPLETS
    rhi::TextureHandle map{};                  ///< half-res RGBA16F, dropped with the screen size
    bool compile_failed = false;
};

struct PostFxState {
    static constexpr u32 kFroxelWidth = 160;
    static constexpr u32 kFroxelHeight = 90;
    static constexpr u32 kFroxelDepth = 64;
    static constexpr u32 kBloomMipCount = 6;
    static constexpr u32 kUboSlotStride = 1024; // local fog block (postfx_local_fog.cpp) is 976 B
    static constexpr u32 kUboPageSlots = 128;

    struct UboPage {
        rhi::BufferHandle buffer{};
        u64 capacity = 0;
        u64 cursor = 0;
        u64 used_epoch = 0;
    };

    struct UboSlice {
        rhi::BufferHandle buffer{};
        u64 offset_bytes = 0;
    };

    bool initialized = false;
    bool reversed_z = false; // scene depth convention compiled into depth-reading shaders
    u32 width = 0;
    u32 height = 0;

    // Shaders & compute pipelines
    rhi::ShaderHandle sky_cs{};
    rhi::ComputePipelineHandle sky_pipe{};

    rhi::ShaderHandle fog_inject_cs{};
    rhi::ComputePipelineHandle fog_inject_pipe{};
    rhi::ShaderHandle fog_integrate_cs{};
    rhi::ComputePipelineHandle fog_integrate_pipe{};
    rhi::ShaderHandle fog_apply_cs{};
    rhi::ComputePipelineHandle fog_apply_pipe{};

    rhi::ShaderHandle taa_cs{};
    rhi::ComputePipelineHandle taa_pipe{};

    rhi::ShaderHandle bloom_prefilter_cs{};
    rhi::ComputePipelineHandle bloom_prefilter_pipe{};
    rhi::ShaderHandle bloom_downsample_cs{};
    rhi::ComputePipelineHandle bloom_downsample_pipe{};
    rhi::ShaderHandle bloom_upsample_cs{};
    rhi::ComputePipelineHandle bloom_upsample_pipe{};

    rhi::ShaderHandle tonemap_cs{};
    rhi::ComputePipelineHandle tonemap_pipe{};

    rhi::ShaderHandle ae_histogram_cs{};
    rhi::ComputePipelineHandle ae_histogram_pipe{};
    rhi::ShaderHandle ae_average_cs{};
    rhi::ComputePipelineHandle ae_average_pipe{};

    // Persistent resources
    rhi::SamplerHandle linear_clamp_sampler{};
    rhi::SamplerHandle nearest_clamp_sampler{};
    std::vector<UboPage> ubo_pages;

    rhi::TextureHandle fallback_depth{};
    rhi::TextureHandle fallback_velocity{};
    rhi::TextureHandle fallback_shadow_array{};
    rhi::TextureHandle fallback_black_hdr{};
    /// Zeroed Sky-SH stand-in (12 float4) bound to the fog inject while sky-lit fog is off.
    rhi::BufferHandle fallback_sky_sh{};

    rhi::TextureHandle froxel_scatter{};
    rhi::TextureHandle froxel_integrated{};

    // Auto exposure: 64-bin log-luminance histogram + 1x1 adapted exposure multiplier.
    rhi::BufferHandle ae_histogram{};
    rhi::TextureHandle ae_exposure{};
    bool ae_has_history = false;
    f32 ae_last_time = 0.0f;

    // Screen-size dependent resources
    rhi::TextureHandle hdr_work{};
    rhi::TextureHandle ldr_work{};
    std::array<rhi::TextureHandle, 2> taa_history{};
    u32 taa_write_index = 0;
    u32 taa_last_output_index = 0;
    bool taa_has_history = false;
    /// History of the size before a resize(keep_history), read by the next TAA pass. Kept until the
    /// next resize, which waits for the GPU.
    rhi::TextureHandle taa_carry{};
    u32 taa_carry_width = 0;
    u32 taa_carry_height = 0;
    bool taa_carry_pending = false;

    std::array<rhi::TextureHandle, kBloomMipCount> bloom_down_mips{};
    std::array<rhi::TextureHandle, kBloomMipCount - 1> bloom_up_mips{};
    std::array<u32, kBloomMipCount> bloom_mip_widths{};
    std::array<u32, kBloomMipCount> bloom_mip_heights{};
    bool bloom_has_output = false;

    CinemaPipelines cine_pipes;
    CinemaTargets cine;

    // ECR-G07 volumetric clouds (postfx_clouds.cpp), compiled on first use.
    rhi::ShaderHandle cloud_trace_cs{};
    rhi::ComputePipelineHandle cloud_trace_pipe{};
    rhi::ShaderHandle cloud_resolve_cs{};
    rhi::ComputePipelineHandle cloud_resolve_pipe{};
    rhi::SamplerHandle linear_repeat_sampler{};
    CloudTargets clouds;
    LensDroplets lens;
};

[[nodiscard]] constexpr u32 div_ceil(u32 n, u32 d) noexcept {
    return (n + d - 1u) / d;
}

[[nodiscard]] std::string find_shader_path(std::string_view rel_path);

[[nodiscard]] Result<void> compile_compute_pipeline(
    rhi::IRhiDevice& device,
    asset::IShaderCompiler& compiler,
    std::string_view rel_path,
    std::string_view entry_point,
    std::vector<rhi::ResourceBindingDesc> bindings,
    std::string_view debug_name,
    rhi::ShaderHandle& out_shader,
    rhi::ComputePipelineHandle& out_pipeline,
    bool reversed_z = false,
    std::vector<std::string> extra_defines = {});

/// The tone mapping pipeline; lens_droplets = the variant that reads the lens map (binding 8).
[[nodiscard]] Result<void> compile_tonemap_pipeline(rhi::IRhiDevice& device,
                                                    asset::IShaderCompiler& compiler,
                                                    const PostFxState& state,
                                                    bool lens_droplets,
                                                    rhi::ShaderHandle& out_shader,
                                                    rhi::ComputePipelineHandle& out_pipeline);

/// Draws the lens map of settings.lens; false = nothing on the lens (use the plain tone mapping).
[[nodiscard]] Result<bool> run_lens_droplets_pass(rhi::IRhiDevice& device,
                                                  rhi::IRhiCommandList& cmd_list,
                                                  PostFxState& state,
                                                  const PostFxSettings& settings);
void destroy_lens_target(rhi::IRhiDevice& device, PostFxState& state);
void destroy_lens_pipelines(rhi::IRhiDevice& device, PostFxState& state);

[[nodiscard]] Result<PostFxState::UboSlice> upload_ubo_slot(rhi::IRhiDevice& device,
                                                            PostFxState& state,
                                                            std::span<const u8> bytes);

template <typename T>
[[nodiscard]] Result<PostFxState::UboSlice> upload_ubo_struct(rhi::IRhiDevice& device,
                                                              PostFxState& state,
                                                              const T& value) {
    static_assert(sizeof(T) <= PostFxState::kUboSlotStride);
    return upload_ubo_slot(
        device,
        state,
        std::span<const u8>(reinterpret_cast<const u8*>(&value), sizeof(T)));
}

[[nodiscard]] Result<void> compile_all_pipelines(rhi::IRhiDevice& device, PostFxState& state);
[[nodiscard]] Result<void> create_persistent_resources(rhi::IRhiDevice& device, PostFxState& state);
[[nodiscard]] Result<void> create_size_dependent_resources(rhi::IRhiDevice& device,
                                                           PostFxState& state,
                                                           u32 width,
                                                           u32 height);
void destroy_size_dependent_resources(rhi::IRhiDevice& device, PostFxState& state);
void destroy_all_resources(rhi::IRhiDevice& device, PostFxState& state);

[[nodiscard]] Result<void> run_sky_pass(rhi::IRhiDevice& device,
                                        rhi::IRhiCommandList& cmd_list,
                                        PostFxState& state,
                                        const PostFxSettings& settings,
                                        const PostFxInputs& inputs);

/// Traces and temporally resolves the clouds of settings.atmosphere; returns the full-res
/// (rgb in-scatter, a transmittance) texture the sky pass composites over far pixels.
[[nodiscard]] Result<rhi::TextureHandle> run_cloud_pass(rhi::IRhiDevice& device,
                                                        rhi::IRhiCommandList& cmd_list,
                                                        PostFxState& state,
                                                        const PostFxSettings& settings,
                                                        const PostFxInputs& inputs);
void destroy_cloud_targets(rhi::IRhiDevice& device, CloudTargets& targets);
void destroy_cloud_pipelines(rhi::IRhiDevice& device, PostFxState& state);

/// One local fog volume as the froxel inject shader reads it (volumetric_fog_inject.slang).
struct alignas(16) LocalFogGpu {
    std::array<f32, 4> row0{};   ///< world -> unit box ([-1, 1]^3) row 0; w: density (1/m)
    std::array<f32, 4> row1{};   ///< row 1; w: height fall-off (1/m)
    std::array<f32, 4> row2{};   ///< row 2; w: edge softness (negative = ellipsoid)
    std::array<f32, 4> center{}; ///< xyz: box centre; w: lowest world y of the box
    std::array<f32, 4> albedo{}; ///< rgb: scattering colour; w: noise strength
    std::array<f32, 4> wind{};   ///< xyz: noise drift (m/s); w: 1 / noise scale (1/m)
};
static_assert(sizeof(LocalFogGpu) == 96);

struct alignas(16) LocalFogConstants {
    std::array<u32, 4> header{}; ///< x: volume count
    std::array<LocalFogGpu, kMaxLocalFogVolumes> volumes{};
};
static_assert(sizeof(LocalFogConstants) <= PostFxState::kUboSlotStride);

/// Sanitizes and packs the local fog volumes that can touch the froxel range (max_distance):
/// visible, density > 0, invertible box; the kMaxLocalFogVolumes nearest `camera_pos` win.
[[nodiscard]] LocalFogConstants pack_local_fog(std::span<const LocalFogInstance> volumes,
                                               const std::array<f32, 3>& camera_pos,
                                               f32 max_distance);

[[nodiscard]] Result<void> run_volumetric_fog_pass(rhi::IRhiDevice& device,
                                                   rhi::IRhiCommandList& cmd_list,
                                                   PostFxState& state,
                                                   const PostFxSettings& settings,
                                                   const PostFxInputs& inputs);

[[nodiscard]] Result<void> run_taa_pass(rhi::IRhiDevice& device,
                                        rhi::IRhiCommandList& cmd_list,
                                        PostFxState& state,
                                        const PostFxSettings& settings,
                                        const PostFxInputs& inputs);

/// HDR input of the stage after TAA: `upto` = 0 TAA/hdr_lit, 1 + DoF, 2 + motion blur.
/// Shared by DoF, motion blur, bloom and tonemap so the chain order lives in one place.
[[nodiscard]] rhi::TextureHandle hdr_chain_source(const PostFxState& state,
                                                  const PostFxSettings& settings,
                                                  const PostFxInputs& inputs,
                                                  u32 upto) noexcept;

[[nodiscard]] Result<void> compile_dof_pipelines(rhi::IRhiDevice& device, PostFxState& state);
[[nodiscard]] Result<void> compile_motion_blur_pipelines(rhi::IRhiDevice& device, PostFxState& state);
void destroy_dof_pipelines(rhi::IRhiDevice& device, PostFxState& state);
void destroy_motion_blur_pipelines(rhi::IRhiDevice& device, PostFxState& state);
void destroy_cinema_pipelines(rhi::IRhiDevice& device, PostFxState& state);
[[nodiscard]] Result<void> create_cinema_targets(rhi::IRhiDevice& device,
                                                 CinemaTargets& targets,
                                                 u32 width,
                                                 u32 height);
void destroy_cinema_targets(rhi::IRhiDevice& device, CinemaTargets& targets);

[[nodiscard]] Result<void> run_dof_pass(rhi::IRhiDevice& device,
                                        rhi::IRhiCommandList& cmd_list,
                                        PostFxState& state,
                                        const PostFxSettings& settings,
                                        const PostFxInputs& inputs);

[[nodiscard]] Result<void> run_motion_blur_pass(rhi::IRhiDevice& device,
                                                rhi::IRhiCommandList& cmd_list,
                                                PostFxState& state,
                                                const PostFxSettings& settings,
                                                const PostFxInputs& inputs);

[[nodiscard]] Result<void> run_bloom_pass(rhi::IRhiDevice& device,
                                          rhi::IRhiCommandList& cmd_list,
                                          PostFxState& state,
                                          const PostFxSettings& settings,
                                          const PostFxInputs& inputs);

[[nodiscard]] Result<void> run_auto_exposure_pass(rhi::IRhiDevice& device,
                                                  rhi::IRhiCommandList& cmd_list,
                                                  PostFxState& state,
                                                  const PostFxSettings& settings,
                                                  rhi::TextureHandle src_hdr);

[[nodiscard]] Result<void> run_tonemap_agx_pass(rhi::IRhiDevice& device,
                                                rhi::IRhiCommandList& cmd_list,
                                                PostFxState& state,
                                                const PostFxSettings& settings,
                                                const PostFxInputs& inputs);

} // namespace postfx_detail

struct PostFxPipeline::Impl : postfx_detail::PostFxState {};

} // namespace yr::render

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

struct PostFxState {
    static constexpr u32 kFroxelWidth = 160;
    static constexpr u32 kFroxelHeight = 90;
    static constexpr u32 kFroxelDepth = 64;
    static constexpr u32 kBloomMipCount = 6;
    static constexpr u32 kUboSlotStride = 512;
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

    std::array<rhi::TextureHandle, kBloomMipCount> bloom_down_mips{};
    std::array<rhi::TextureHandle, kBloomMipCount - 1> bloom_up_mips{};
    std::array<u32, kBloomMipCount> bloom_mip_widths{};
    std::array<u32, kBloomMipCount> bloom_mip_heights{};
    bool bloom_has_output = false;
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
    bool reversed_z = false);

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

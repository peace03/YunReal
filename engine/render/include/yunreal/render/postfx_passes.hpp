#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/render/pbr_passes.hpp"
#include "yunreal/render/render_graph.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
#include <memory>

namespace yr::render {

struct PostFxSettings {
    ecs::SkyAtmosphere sky;
    ecs::PostProcessVolume volume;
    std::array<f32, 3> sun_direction{0.4f, 0.8f, 0.3f};
    f32 time_seconds = 0.0f;
    u32 frame_index = 0;
    /// A custom HDRI env cubemap already painted the background in deferred lighting: the sky
    /// pass then leaves it alone instead of replacing it with procedural atmosphere.
    bool use_hdri_skybox = false;
};

struct PostFxInputs {
    PbrCameraData camera;
    rhi::TextureHandle hdr_lit{};
    rhi::TextureHandle depth{};
    rhi::TextureHandle velocity{};
    rhi::TextureHandle shadow_cascades{};
    rhi::TextureHandle out_ldr_lit{};
};

/// Sky atmosphere, 3D froxel volumetric fog, TAA, Dual-Kawase bloom, and AgX tonemap pipeline.
class PostFxPipeline {
public:
    PostFxPipeline();
    ~PostFxPipeline();

    PostFxPipeline(const PostFxPipeline&) = delete;
    PostFxPipeline& operator=(const PostFxPipeline&) = delete;
    PostFxPipeline(PostFxPipeline&&) noexcept;
    PostFxPipeline& operator=(PostFxPipeline&&) noexcept;

    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device, u32 width, u32 height);
    [[nodiscard]] Result<void> resize(rhi::IRhiDevice& device, u32 width, u32 height);

    [[nodiscard]] Result<void> execute_sky(rhi::IRhiDevice& device,
                                           rhi::IRhiCommandList& cmd_list,
                                           const PostFxSettings& settings,
                                           const PostFxInputs& inputs);
    [[nodiscard]] Result<void> execute_volumetric_fog(rhi::IRhiDevice& device,
                                                      rhi::IRhiCommandList& cmd_list,
                                                      const PostFxSettings& settings,
                                                      const PostFxInputs& inputs);
    [[nodiscard]] Result<void> execute_taa(rhi::IRhiDevice& device,
                                           rhi::IRhiCommandList& cmd_list,
                                           const PostFxSettings& settings,
                                           const PostFxInputs& inputs);
    [[nodiscard]] Result<void> execute_bloom(rhi::IRhiDevice& device,
                                             rhi::IRhiCommandList& cmd_list,
                                             const PostFxSettings& settings,
                                             const PostFxInputs& inputs);
    [[nodiscard]] Result<void> execute_tonemap_agx(rhi::IRhiDevice& device,
                                                   rhi::IRhiCommandList& cmd_list,
                                                   const PostFxSettings& settings,
                                                   const PostFxInputs& inputs);
    [[nodiscard]] Result<void> execute_all(rhi::IRhiDevice& device,
                                           rhi::IRhiCommandList& cmd_list,
                                           const PostFxSettings& settings,
                                           const PostFxInputs& inputs);
    [[nodiscard]] Result<void> register_with_rdg(RenderGraph& graph,
                                                 const PostFxSettings& settings,
                                                 const PbrCameraData& camera);

    [[nodiscard]] rhi::TextureHandle taa_output() const noexcept;
    [[nodiscard]] rhi::TextureHandle bloom_output() const noexcept;
    void destroy(rhi::IRhiDevice& device);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::render

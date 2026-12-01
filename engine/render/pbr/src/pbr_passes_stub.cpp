#include "yunreal/render/pbr_passes.hpp"

namespace yr::render {

struct PbrPipeline::Impl {};

PbrPipeline::PbrPipeline() : impl_(std::make_unique<Impl>()) {}
PbrPipeline::~PbrPipeline() = default;
PbrPipeline::PbrPipeline(PbrPipeline&&) noexcept = default;
PbrPipeline& PbrPipeline::operator=(PbrPipeline&&) noexcept = default;

Result<void> PbrPipeline::initialize(rhi::IRhiDevice&, const PbrPipelineDesc&) {
    return make_error(ErrorCode::NotImplemented, "PbrPipeline is scheduled for Phase 2.");
}

Result<IblResources> PbrPipeline::bake_ibl(rhi::IRhiDevice&,
                                           rhi::IRhiCommandList&,
                                           std::string_view) {
    return make_error(ErrorCode::NotImplemented, "PbrPipeline is scheduled for Phase 2.");
}

Result<void> PbrPipeline::render_shadow_cascades(rhi::IRhiDevice&,
                                                 rhi::IRhiCommandList&,
                                                 const PbrCameraData&,
                                                 const PbrLightData&,
                                                 std::span<const PbrDrawItem>,
                                                 CsmCascadeData&) {
    return make_error(ErrorCode::NotImplemented, "PbrPipeline is scheduled for Phase 2.");
}

Result<void> PbrPipeline::render_gbuffer(rhi::IRhiDevice&,
                                         rhi::IRhiCommandList&,
                                         const PbrCameraData&,
                                         std::span<const PbrDrawItem>,
                                         const PbrGbufferTargets&) {
    return make_error(ErrorCode::NotImplemented, "PbrPipeline is scheduled for Phase 2.");
}

Result<void> PbrPipeline::render_gtao(rhi::IRhiDevice&,
                                      rhi::IRhiCommandList&,
                                      const PbrCameraData&,
                                      rhi::TextureHandle,
                                      rhi::TextureHandle,
                                      rhi::TextureHandle) {
    return make_error(ErrorCode::NotImplemented, "PbrPipeline is scheduled for Phase 2.");
}

Result<void> PbrPipeline::render_deferred_lighting(rhi::IRhiDevice&,
                                                   rhi::IRhiCommandList&,
                                                   const PbrCameraData&,
                                                   const PbrLightData&,
                                                   const PbrGbufferTargets&,
                                                   const IblResources&,
                                                   const CsmCascadeData&,
                                                   rhi::TextureHandle) {
    return make_error(ErrorCode::NotImplemented, "PbrPipeline is scheduled for Phase 2.");
}

Result<void> PbrPipeline::register_with_rdg(RenderGraph&,
                                            const PbrCameraData&,
                                            const PbrLightData&,
                                            std::span<const PbrDrawItem>) {
    return make_error(ErrorCode::NotImplemented, "PbrPipeline is scheduled for Phase 2.");
}

void PbrPipeline::destroy(rhi::IRhiDevice&) {}

} // namespace yr::render

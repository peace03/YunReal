#include "yunreal/render/postfx_passes.hpp"

namespace yr::render {

struct PostFxPipeline::Impl {};

PostFxPipeline::PostFxPipeline() : impl_(std::make_unique<Impl>()) {}
PostFxPipeline::~PostFxPipeline() = default;
PostFxPipeline::PostFxPipeline(PostFxPipeline&&) noexcept = default;
PostFxPipeline& PostFxPipeline::operator=(PostFxPipeline&&) noexcept = default;

Result<void> PostFxPipeline::initialize(rhi::IRhiDevice&, u32, u32) {
    return make_error(ErrorCode::NotImplemented, "PostFxPipeline is scheduled for Phase 2.");
}

Result<void> PostFxPipeline::resize(rhi::IRhiDevice&, u32, u32) {
    return make_error(ErrorCode::NotImplemented, "PostFxPipeline is scheduled for Phase 2.");
}

Result<void> PostFxPipeline::execute_sky(rhi::IRhiDevice&,
                                         rhi::IRhiCommandList&,
                                         const PostFxSettings&,
                                         const PostFxInputs&) {
    return make_error(ErrorCode::NotImplemented, "PostFxPipeline is scheduled for Phase 2.");
}

Result<void> PostFxPipeline::execute_volumetric_fog(rhi::IRhiDevice&,
                                                    rhi::IRhiCommandList&,
                                                    const PostFxSettings&,
                                                    const PostFxInputs&) {
    return make_error(ErrorCode::NotImplemented, "PostFxPipeline is scheduled for Phase 2.");
}

Result<void> PostFxPipeline::execute_taa(rhi::IRhiDevice&,
                                         rhi::IRhiCommandList&,
                                         const PostFxSettings&,
                                         const PostFxInputs&) {
    return make_error(ErrorCode::NotImplemented, "PostFxPipeline is scheduled for Phase 2.");
}

Result<void> PostFxPipeline::execute_bloom(rhi::IRhiDevice&,
                                           rhi::IRhiCommandList&,
                                           const PostFxSettings&,
                                           const PostFxInputs&) {
    return make_error(ErrorCode::NotImplemented, "PostFxPipeline is scheduled for Phase 2.");
}

Result<void> PostFxPipeline::execute_tonemap_agx(rhi::IRhiDevice&,
                                                 rhi::IRhiCommandList&,
                                                 const PostFxSettings&,
                                                 const PostFxInputs&) {
    return make_error(ErrorCode::NotImplemented, "PostFxPipeline is scheduled for Phase 2.");
}

Result<void> PostFxPipeline::execute_all(rhi::IRhiDevice&,
                                         rhi::IRhiCommandList&,
                                         const PostFxSettings&,
                                         const PostFxInputs&) {
    return make_error(ErrorCode::NotImplemented, "PostFxPipeline is scheduled for Phase 2.");
}

rhi::TextureHandle PostFxPipeline::taa_output() const noexcept {
    return rhi::TextureHandle{};
}

rhi::TextureHandle PostFxPipeline::bloom_output() const noexcept {
    return rhi::TextureHandle{};
}

void PostFxPipeline::destroy(rhi::IRhiDevice&) {}

} // namespace yr::render

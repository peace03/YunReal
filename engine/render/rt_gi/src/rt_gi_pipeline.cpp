#include "yunreal/render/rt_gi_pipeline.hpp"

namespace yr::render {

// Wave 2 (p3-rt-gi) replaces these stubs; AccelStruct handles live in Impl.
struct RtGiPipeline::Impl {
    RtGiPipelineDesc desc;
    RtGiStats stats;
};

namespace {
std::unexpected<Error> stub_error() {
    return make_error(ErrorCode::NotImplemented, "RtGiPipeline is a Phase 3 Stage 1 stub.");
}
} // namespace

RtGiPipeline::RtGiPipeline() : impl_(std::make_unique<Impl>()) {}
RtGiPipeline::~RtGiPipeline() = default;
RtGiPipeline::RtGiPipeline(RtGiPipeline&&) noexcept = default;
RtGiPipeline& RtGiPipeline::operator=(RtGiPipeline&&) noexcept = default;

Result<void> RtGiPipeline::initialize(rhi::IRhiDevice& device, const RtGiPipelineDesc& desc) {
    impl_->desc = desc;
    impl_->stats.ray_query_supported = device.capabilities().ray_query_supported;
    return {};
}
Result<void> RtGiPipeline::build_acceleration_structures(rhi::IRhiDevice&,
                                                         rhi::IRhiCommandList&,
                                                         std::span<const PbrDrawItem>) {
    return stub_error();
}
Result<void> RtGiPipeline::register_with_rdg(RenderGraph&,
                                             const PbrCameraData&,
                                             const PbrLightData&,
                                             std::span<const PbrDrawItem>) {
    return stub_error();
}
RtGiStats RtGiPipeline::stats() const noexcept { return impl_->stats; }
void RtGiPipeline::destroy(rhi::IRhiDevice&) {}

} // namespace yr::render

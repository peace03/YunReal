#include "yunreal/render/meshlet_pipeline.hpp"

namespace yr::render {

// Wave 2 (p3-meshlet) replaces these stubs; AccelStruct/pipeline handles live in Impl.
struct MeshletPipeline::Impl {
    MeshletPipelineDesc desc;
    MeshletCullStats stats;
};

namespace {
std::unexpected<Error> stub_error() {
    return make_error(ErrorCode::NotImplemented, "MeshletPipeline is a Phase 3 Stage 1 stub.");
}
} // namespace

MeshletPipeline::MeshletPipeline() : impl_(std::make_unique<Impl>()) {}
MeshletPipeline::~MeshletPipeline() = default;
MeshletPipeline::MeshletPipeline(MeshletPipeline&&) noexcept = default;
MeshletPipeline& MeshletPipeline::operator=(MeshletPipeline&&) noexcept = default;

Result<void> MeshletPipeline::initialize(rhi::IRhiDevice&, const MeshletPipelineDesc& desc) {
    impl_->desc = desc;
    return {};
}
Result<MeshletBuildResult> MeshletPipeline::build_meshlets(rhi::IRhiDevice&, std::span<const PbrDrawItem>) {
    return stub_error();
}
Result<void> MeshletPipeline::register_with_rdg(RenderGraph&, const PbrCameraData&, std::span<const PbrDrawItem>) {
    return stub_error();
}
MeshletCullStats MeshletPipeline::last_cull_stats() const noexcept { return impl_->stats; }
void MeshletPipeline::destroy(rhi::IRhiDevice&) {}

} // namespace yr::render

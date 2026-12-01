#include "yunreal/render/render_graph.hpp"

namespace yr::render {

struct RenderGraph::Impl {
    RdgCompiledStats stats;
};

rhi::TextureHandle RdgExecutionContext::texture(std::string_view name) const noexcept {
    return graph ? graph->get_texture(name) : rhi::TextureHandle{};
}

RenderGraph::RenderGraph() : impl_(std::make_unique<Impl>()) {}
RenderGraph::~RenderGraph() = default;
RenderGraph::RenderGraph(RenderGraph&&) noexcept = default;
RenderGraph& RenderGraph::operator=(RenderGraph&&) noexcept = default;

void RenderGraph::clear() {
    if (impl_) {
        impl_->stats = RdgCompiledStats{};
    }
}

Result<void> RenderGraph::load_from_json(std::string_view) {
    return make_error(ErrorCode::NotImplemented, "RenderGraph is scheduled for Phase 2.");
}

Result<void> RenderGraph::load_from_file(const std::filesystem::path&) {
    return make_error(ErrorCode::NotImplemented, "RenderGraph is scheduled for Phase 2.");
}

Result<void> RenderGraph::add_resource(const RdgResourceDesc&) {
    return make_error(ErrorCode::NotImplemented, "RenderGraph is scheduled for Phase 2.");
}

Result<void> RenderGraph::add_pass(const RdgPassDesc&, RdgPassCallback) {
    return make_error(ErrorCode::NotImplemented, "RenderGraph is scheduled for Phase 2.");
}

Result<void> RenderGraph::set_pass_callback(std::string_view, RdgPassCallback) {
    return make_error(ErrorCode::NotImplemented, "RenderGraph is scheduled for Phase 2.");
}

Result<void> RenderGraph::import_external_texture(std::string_view, rhi::TextureHandle) {
    return make_error(ErrorCode::NotImplemented, "RenderGraph is scheduled for Phase 2.");
}

Result<void> RenderGraph::mark_output(std::string_view) {
    return make_error(ErrorCode::NotImplemented, "RenderGraph is scheduled for Phase 2.");
}

Result<void> RenderGraph::compile(rhi::IRhiDevice&, u32, u32) {
    return make_error(ErrorCode::NotImplemented, "RenderGraph is scheduled for Phase 2.");
}

Result<void> RenderGraph::execute(rhi::IRhiDevice&, rhi::IRhiCommandList&) const {
    return make_error(ErrorCode::NotImplemented, "RenderGraph is scheduled for Phase 2.");
}

rhi::TextureHandle RenderGraph::get_texture(std::string_view) const noexcept {
    return rhi::TextureHandle{};
}

const RdgCompiledStats& RenderGraph::last_stats() const noexcept {
    static const RdgCompiledStats kEmptyStats{};
    return impl_ ? impl_->stats : kEmptyStats;
}

void RenderGraph::release_gpu_resources(rhi::IRhiDevice&) {}

} // namespace yr::render

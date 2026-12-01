#include "meshlet_internal.hpp"

#include <memory>

namespace yr::render {

namespace {

[[nodiscard]] Result<void> register_or_update_pass(RenderGraph& graph, const RdgPassDesc& desc,
                                                   RdgPassCallback callback) {
    auto set_res = graph.set_pass_callback(desc.name, callback);
    if (set_res.has_value()) {
        return {};
    }
    if (set_res.error().code == ErrorCode::NotFound) {
        return graph.add_pass(desc, std::move(callback));
    }
    return set_res;
}

} // namespace

Result<void> MeshletPipeline::register_with_rdg(RenderGraph& graph, const PbrCameraData& camera,
                                                std::span<const PbrDrawItem> /*draws*/) {
    auto& im = *impl_;
    if (!im.initialized || im.meshlet_count == 0) {
        return make_error(ErrorCode::InvalidArgument,
                          "MeshletPipeline needs initialize() and build_meshlets() before register_with_rdg.");
    }
    if (camera.width == 0 || camera.height == 0 || camera.width > 16384 || camera.height > 16384) {
        return make_error(ErrorCode::InvalidArgument, "PbrCameraData width/height must be in [1, 16384].");
    }

    auto state = std::make_shared<MeshletFrameState>();
    state->camera = camera;
    state->width = camera.width;
    state->height = camera.height;
    state->hiz_mips = meshlet_mip_count(camera.width, camera.height);
    const bool two_pass = im.desc.two_pass_occlusion;
    const u32 w = camera.width;
    const u32 h = camera.height;

    const RdgResourceDesc resources[] = {
        {.name = "meshlet_prepass_depth", .format = "D32_FLOAT", .fixed_width = w, .fixed_height = h,
         .render_target = true},
        {.name = "hiz_pyramid", .format = "R32_FLOAT", .fixed_width = w, .fixed_height = h,
         .mip_levels = state->hiz_mips, .uav = true, .render_target = false},
        {.name = "meshlet_id", .format = "RGBA8_UNORM", .aov = "meshlet_id", .fixed_width = w,
         .fixed_height = h, .render_target = true},
        {.name = "overdraw", .format = "RGBA8_UNORM", .aov = "overdraw", .fixed_width = w,
         .fixed_height = h, .render_target = true},
        {.name = "meshlet_depth", .format = "D32_FLOAT", .aov = "meshlet_depth", .fixed_width = w,
         .fixed_height = h, .render_target = true},
    };
    for (const auto& res : resources) {
        auto added = graph.add_resource(res);
        if (!added && added.error().code != ErrorCode::AlreadyExists) {
            return std::unexpected(added.error());
        }
    }

    auto device_of = [](const RdgExecutionContext& ctx) -> Result<rhi::IRhiDevice*> {
        if (!ctx.device) {
            return make_error(ErrorCode::InvalidArgument, "RDG execution context has null device.");
        }
        return ctx.device;
    };

    if (auto r = register_or_update_pass(
            graph,
            {.name = "meshlet_depth_prepass", .type = RdgPassType::Graphics,
             .shader = "shaders/meshlet/meshlet_cull.slang", .enabled = two_pass,
             .reads = {}, .writes = {"meshlet_prepass_depth"}},
            [this, state, device_of](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
                if (auto d = device_of(ctx); !d) {
                    return std::unexpected(d.error());
                }
                return impl_->record_cull_prepass(cmd, *state, ctx.texture("meshlet_prepass_depth"));
            });
        !r) {
        return r;
    }
    if (auto r = register_or_update_pass(
            graph,
            {.name = "meshlet_hiz_build", .type = RdgPassType::Compute,
             .shader = "shaders/meshlet/hiz_build.slang", .enabled = two_pass,
             .reads = {"meshlet_prepass_depth"}, .writes = {"hiz_pyramid"}},
            [this, state, device_of](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
                if (auto d = device_of(ctx); !d) {
                    return std::unexpected(d.error());
                }
                return impl_->record_hiz(cmd, *state, ctx.texture("meshlet_prepass_depth"),
                                         ctx.texture("hiz_pyramid"));
            });
        !r) {
        return r;
    }
    RdgPassDesc vis{.name = "meshlet_visibility", .type = RdgPassType::Graphics,
                    .shader = "shaders/meshlet/meshlet_vis.slang",
                    .reads = {}, .writes = {"meshlet_id", "overdraw", "meshlet_depth"}};
    if (two_pass) {
        vis.reads.push_back("hiz_pyramid");
    }
    return register_or_update_pass(
        graph, vis,
        [this, state, device_of](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
            if (auto d = device_of(ctx); !d) {
                return std::unexpected(d.error());
            }
            return impl_->record_visibility(cmd, *state, ctx.texture("hiz_pyramid"), ctx.texture("meshlet_id"),
                                            ctx.texture("overdraw"), ctx.texture("meshlet_depth"));
        });
}

} // namespace yr::render

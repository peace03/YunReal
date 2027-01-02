// Coverage of the person and its composition over the picture of another renderer (YunReal, not part of the Nobody port).
#include "portrait_renderer_impl.hpp"

#include <algorithm>
#include <array>

namespace yr::render::portrait {

using rhi::Format;

namespace {

constexpr u32 kStride = 13; // of the extra mesh, as in portrait_extra.cpp

} // namespace

f32 PortraitRendererImpl::foot_height() const noexcept {
    f32 low = 0.0f;
    for (usize i = 1; i < extra_stream_.size(); i += kStride) low = std::min(low, extra_stream_[i]);
    return low;
}

void PortraitRendererImpl::matte(rhi::IRhiCommandList& cmd) {
    const u32 w = pool_->desc.width, h = pool_->desc.height;
    if (!matte_.is_valid()) matte_ = gpu_.texture({.width = w, .height = h, .format = Format::R8_UNORM, .render_target = true, .debug_name = "portrait_matte"});
    cmd.begin_render_pass({.color_targets = {matte_}, .clear_colors = {{.rgba = {0, 0, 0, 0}}}, .clear_depth = false, .width = w, .height = h,
                           .debug_name = "portrait_matte"});
    RasterState state{.colours = {Format::R8_UNORM}};
    if (gpu_.bind(cmd, {"yr_composite", "full_vs"}, "matte_fs", state, {{"person_depth", pool_->depth}})) cmd.draw({.vertex_count = 3});
    if (has_hair() && gpu_.bind(cmd, {"hair_blend", "vs"}, "matte_fs", state)) { // strands are partial: replaces the tiles they touch
        cmd.draw_indirect(pool_->hair_arguments, 32); // the tiles of hair_blend
    }
    if (extra_index_count_ != 0) { // the hair passes redraw the depth buffer without the body
        state.vertex_stride = kStride * sizeof(f32);
        state.attributes = {{"POSITION", Format::RGB32_FLOAT, 0}, {"NORMAL", Format::RGB32_FLOAT, 12}, {"PARAMS", Format::RGBA32_FLOAT, 24},
                            {"PREVIOUS", Format::RGB32_FLOAT, 40}};
        if (gpu_.bind(cmd, {"yr_extra", "extra_vs"}, "extra_matte_fs", state)) {
            cmd.set_vertex_buffer(0, extra_vertices_);
            cmd.set_index_buffer(extra_indices_);
            cmd.draw_indexed({.index_count = extra_index_count_});
        }
    }
    cmd.end_render_pass();
}

Result<void> PortraitRendererImpl::composite(rhi::IRhiCommandList& cmd, rhi::TextureHandle target, rhi::Format target_format,
                                             rhi::TextureHandle scene_depth, f32 depth_limit) {
    if (auto r = gpu_.status(); !r) return r;
    if (!matte_.is_valid()) return make_error(ErrorCode::InvalidArgument, "Portrait: composite() needs a record() with matte.");
    const std::array<f32, 4> limit{depth_limit, 0.0f, 0.0f, 0.0f};
    if (!composite_limit_.is_valid()) composite_limit_ = gpu_.uniform("composite_limit", limit);
    gpu_.upload(composite_limit_, limit);
    cmd.begin_render_pass({.color_targets = {target}, .clear_colors = {{.should_clear = false}}, .clear_depth = false,
                           .width = pool_->desc.width, .height = pool_->desc.height, .debug_name = "portrait_composite"});
    RasterState state{.colours = {target_format}, .blend = true, .equation = rhi::BlendEquation::Premultiplied};
    const ResourceTable in{{"person_colour", pool_->result}, {"person_matte", matte_}, {"scene_depth", scene_depth},
                           {"composite_limit", composite_limit_}};
    if (gpu_.bind(cmd, {"yr_composite", "full_vs"}, "composite_fs", state, in)) cmd.draw({.vertex_count = 3});
    cmd.end_render_pass();
    return gpu_.status();
}

} // namespace yr::render::portrait

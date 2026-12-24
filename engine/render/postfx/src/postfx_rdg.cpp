#include "postfx_internal.hpp"

#include <array>
#include <memory>

namespace yr::render {

namespace {

[[nodiscard]] Result<void> register_or_update_rdg_pass(RenderGraph& graph,
                                                       const RdgPassDesc& pass_desc,
                                                       RdgPassCallback callback) {
    auto set_res = graph.set_pass_callback(pass_desc.name, callback);
    if (set_res.has_value()) {
        return {};
    }
    if (set_res.error().code == ErrorCode::NotFound) {
        return graph.add_pass(pass_desc, std::move(callback));
    }
    return set_res;
}

[[nodiscard]] PostFxInputs build_rdg_postfx_inputs(const RdgExecutionContext& ctx,
                                                   const PbrCameraData& base_cam,
                                                   rhi::TextureHandle color_lut) noexcept {
    PbrCameraData cam = base_cam;
    if (ctx.width > 0u && ctx.height > 0u) {
        cam.width = ctx.width;
        cam.height = ctx.height;
    }
    return PostFxInputs{
        .camera = cam,
        .hdr_lit = ctx.texture("hdr_lit"),
        .depth = ctx.texture("depth"),
        .velocity = ctx.texture("gbuffer_velocity"),
        .shadow_cascades = ctx.texture("shadow_cascades"),
        .out_ldr_lit = ctx.texture("final_ldr"),
        .color_lut = color_lut,
    };
}

} // namespace

Result<void> PostFxPipeline::register_with_rdg(RenderGraph& graph,
                                               const PostFxSettings& settings,
                                               const PbrCameraData& camera,
                                               rhi::TextureHandle color_lut) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument, "PostFxPipeline is not initialized.");
    }

    struct RdgPostFxState {
        PostFxSettings settings;
        PbrCameraData camera;
        rhi::TextureHandle color_lut;
    };
    auto state = std::make_shared<RdgPostFxState>(RdgPostFxState{
        .settings = settings,
        .camera = camera,
        .color_lut = color_lut,
    });

    const RdgResourceDesc hdr_uav{.kind = RdgResourceKind::Texture2D, .format = "RGBA16_FLOAT", .uav = true};
    auto named = [](RdgResourceDesc d, const char* name) {
        d.name = name;
        return d;
    };
    RdgResourceDesc bloom_desc = named(hdr_uav, "bloom_result");
    bloom_desc.scale = 0.5f;
    const std::array<RdgResourceDesc, 9> resources = {
        RdgResourceDesc{.name = "shadow_cascades",
                        .kind = RdgResourceKind::Texture2DArray,
                        .format = "D32_FLOAT",
                        .array_size = CsmCascadeData::kMaxCascades,
                        .render_target = true},
        RdgResourceDesc{.name = "gbuffer_velocity",
                        .kind = RdgResourceKind::Texture2D,
                        .format = "RG16_FLOAT",
                        .render_target = true},
        RdgResourceDesc{.name = "depth",
                        .kind = RdgResourceKind::Texture2D,
                        .format = "D32_FLOAT",
                        .aov = "depth",
                        .render_target = true},
        RdgResourceDesc{.name = "hdr_lit",
                        .kind = RdgResourceKind::Texture2D,
                        .format = "RGBA16_FLOAT",
                        .aov = "hdr_lit",
                        .uav = true,
                        .render_target = true},
        named(hdr_uav, "taa_output"),
        named(hdr_uav, "dof_output"),
        named(hdr_uav, "motion_blur_output"),
        bloom_desc,
        RdgResourceDesc{.name = "final_ldr",
                        .kind = RdgResourceKind::Texture2D,
                        .format = "RGBA8_UNORM",
                        .transient = false,
                        .aov = "lit",
                        .uav = true,
                        .render_target = true},
    };
    for (const auto& res_desc : resources) {
        auto add_res = graph.add_resource(res_desc);
        if (!add_res && add_res.error().code != ErrorCode::AlreadyExists) {
            return std::unexpected(add_res.error());
        }
    }

    // Each pass runs `run`, then optionally copies this frame's result into its RDG resource so
    // it can be captured as an AOV. A disabled HDR stage copies the image it passes through
    // (never a previous frame's output); a disabled bloom copies nothing. Lambdas below share
    // this member's access.
    using RunFn = Result<void> (*)(PostFxPipeline&, rhi::IRhiDevice&, rhi::IRhiCommandList&,
                                   const PostFxSettings&, const PostFxInputs&);
    using OutputFn = rhi::TextureHandle (*)(const PostFxPipeline&, const PostFxSettings&,
                                            const PostFxInputs&);
    auto add = [&](RdgPassDesc desc, RunFn run, const char* copy_to = nullptr,
                   OutputFn output = nullptr) -> Result<void> {
        const bool resize_first = desc.name == "sky_atmosphere"; // first PostFX pass of a frame
        return register_or_update_rdg_pass(
            graph, desc,
            [this, state, run, copy_to, output, resize_first](
                rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
                if (!ctx.device) {
                    return make_error(ErrorCode::InvalidArgument, "RDG context has null device.");
                }
                if (resize_first && ctx.width > 0u && ctx.height > 0u &&
                    (ctx.width != impl_->width || ctx.height != impl_->height)) {
                    if (auto rr = resize(*ctx.device, ctx.width, ctx.height); !rr) {
                        return rr;
                    }
                }
                const PostFxInputs inputs = build_rdg_postfx_inputs(ctx, state->camera, state->color_lut);
                if (auto r = run(*this, *ctx.device, cmd, state->settings, inputs); !r) {
                    return r;
                }
                if (copy_to != nullptr) {
                    const rhi::TextureHandle dst = ctx.texture(copy_to);
                    const rhi::TextureHandle src = output(*this, state->settings, inputs);
                    if (dst.is_valid() && src.is_valid() && src != dst &&
                        ctx.device->texture_extent(dst) == ctx.device->texture_extent(src)) {
                        cmd.copy_texture(dst, src);
                    }
                }
                return {};
            });
    };

    const RunFn sky = [](PostFxPipeline& p, rhi::IRhiDevice& d, rhi::IRhiCommandList& c,
                         const PostFxSettings& s, const PostFxInputs& i) {
        return p.execute_sky(d, c, s, i);
    };
    const RunFn fog = [](PostFxPipeline& p, rhi::IRhiDevice& d, rhi::IRhiCommandList& c,
                         const PostFxSettings& s, const PostFxInputs& i) -> Result<void> {
        return s.volume.volumetric_fog_enabled ? p.execute_volumetric_fog(d, c, s, i) : Result<void>{};
    };
    const RunFn taa = [](PostFxPipeline& p, rhi::IRhiDevice& d, rhi::IRhiCommandList& c,
                         const PostFxSettings& s, const PostFxInputs& i) -> Result<void> {
        if (!s.volume.taa_enabled) {
            p.impl_->taa_has_history = p.impl_->taa_carry_pending = false; // re-enabling must not blend a long-stale history
            return {};
        }
        return p.execute_taa(d, c, s, i);
    };
    // Latest HDR image after TAA (0), DoF (1) and motion blur (2); hdr_lit when all are off.
    const OutputFn after_taa = [](const PostFxPipeline& p, const PostFxSettings& s, const PostFxInputs& i) {
        return postfx_detail::hdr_chain_source(*p.impl_, s, i, 0u);
    };
    const OutputFn after_dof = [](const PostFxPipeline& p, const PostFxSettings& s, const PostFxInputs& i) {
        return postfx_detail::hdr_chain_source(*p.impl_, s, i, 1u);
    };
    const OutputFn after_mb = [](const PostFxPipeline& p, const PostFxSettings& s, const PostFxInputs& i) {
        return postfx_detail::hdr_chain_source(*p.impl_, s, i, 2u);
    };
    const OutputFn bloom_out = [](const PostFxPipeline& p, const PostFxSettings&, const PostFxInputs&) {
        return p.impl_->bloom_has_output ? p.bloom_output() : rhi::TextureHandle{};
    };
    const RunFn dof = [](PostFxPipeline& p, rhi::IRhiDevice& d, rhi::IRhiCommandList& c,
                         const PostFxSettings& s, const PostFxInputs& i) {
        return p.execute_dof(d, c, s, i);
    };
    const RunFn motion_blur = [](PostFxPipeline& p, rhi::IRhiDevice& d, rhi::IRhiCommandList& c,
                                 const PostFxSettings& s, const PostFxInputs& i) {
        return p.execute_motion_blur(d, c, s, i);
    };
    const RunFn bloom = [](PostFxPipeline& p, rhi::IRhiDevice& d, rhi::IRhiCommandList& c,
                           const PostFxSettings& s, const PostFxInputs& i) -> Result<void> {
        if (!s.volume.bloom_enabled) {
            p.impl_->bloom_has_output = false;
            return {};
        }
        return p.execute_bloom(d, c, s, i);
    };
    const RunFn tonemap = [](PostFxPipeline& p, rhi::IRhiDevice& d, rhi::IRhiCommandList& c,
                             const PostFxSettings& s, const PostFxInputs& i) {
        return p.execute_tonemap_agx(d, c, s, i);
    };

    const std::array<Result<void>, 7> results = {
        add({.name = "sky_atmosphere", .type = RdgPassType::Compute,
             .shader = "shaders/postfx/sky_atmosphere.slang",
             .reads = {"depth", "hdr_lit"}, .writes = {"hdr_lit"}},
            sky),
        add({.name = "volumetric_fog", .type = RdgPassType::Compute,
             .shader = "shaders/postfx/volumetric_fog_inject.slang",
             .reads = {"depth", "shadow_cascades", "hdr_lit"}, .writes = {"hdr_lit"}},
            fog),
        add({.name = "taa", .type = RdgPassType::Compute, .shader = "shaders/postfx/taa.slang",
             .reads = {"hdr_lit", "gbuffer_velocity", "depth"}, .writes = {"taa_output"}},
            taa, "taa_output", after_taa),
        add({.name = "dof", .type = RdgPassType::Compute, .shader = "shaders/postfx/dof.slang",
             .reads = {"hdr_lit", "taa_output", "depth"}, .writes = {"dof_output"}},
            dof, "dof_output", after_dof),
        add({.name = "motion_blur", .type = RdgPassType::Compute,
             .shader = "shaders/postfx/motion_blur.slang",
             .reads = {"hdr_lit", "taa_output", "dof_output", "gbuffer_velocity", "depth"},
             .writes = {"motion_blur_output"}},
            motion_blur, "motion_blur_output", after_mb),
        add({.name = "bloom", .type = RdgPassType::Compute, .shader = "shaders/postfx/bloom.slang",
             .reads = {"hdr_lit", "taa_output", "dof_output", "motion_blur_output"},
             .writes = {"bloom_result"}},
            bloom, "bloom_result", bloom_out),
        add({.name = "tonemap_agx", .type = RdgPassType::Compute,
             .shader = "shaders/postfx/tonemap_agx.slang",
             .reads = {"hdr_lit", "taa_output", "dof_output", "motion_blur_output", "bloom_result",
                       "depth"},
             .writes = {"final_ldr"}},
            tonemap),
    };
    for (const auto& r : results) {
        if (!r) {
            return r;
        }
    }
    return {};
}

} // namespace yr::render

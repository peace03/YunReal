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
                                                   const PbrCameraData& base_cam) noexcept {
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
    };
}

} // namespace

PostFxPipeline::PostFxPipeline() : impl_(std::make_unique<Impl>()) {}
PostFxPipeline::~PostFxPipeline() = default;
PostFxPipeline::PostFxPipeline(PostFxPipeline&&) noexcept = default;
PostFxPipeline& PostFxPipeline::operator=(PostFxPipeline&&) noexcept = default;

Result<void> PostFxPipeline::initialize(rhi::IRhiDevice& device, u32 width, u32 height, bool reversed_z) {
    if (!impl_) {
        impl_ = std::make_unique<Impl>();
    }
    if (width == 0 || height == 0) {
        return make_error(ErrorCode::InvalidArgument, "PostFxPipeline width and height must be > 0.");
    }
    if (impl_->initialized) {
        destroy(device);
    }
    impl_->reversed_z = reversed_z;

    if (auto r = postfx_detail::compile_all_pipelines(device, *impl_); !r) {
        postfx_detail::destroy_all_resources(device, *impl_);
        return r;
    }
    if (auto r = postfx_detail::create_persistent_resources(device, *impl_); !r) {
        postfx_detail::destroy_all_resources(device, *impl_);
        return r;
    }
    if (auto r = postfx_detail::create_size_dependent_resources(device, *impl_, width, height); !r) {
        postfx_detail::destroy_all_resources(device, *impl_);
        return r;
    }

    impl_->initialized = true;
    return {};
}

Result<void> PostFxPipeline::resize(rhi::IRhiDevice& device, u32 width, u32 height) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument, "PostFxPipeline must be initialized before resize.");
    }
    if (width == 0 || height == 0) {
        return make_error(ErrorCode::InvalidArgument, "PostFxPipeline resize dimensions must be > 0.");
    }
    if (width == impl_->width && height == impl_->height) {
        return {};
    }

    postfx_detail::PostFxState candidate{};
    if (auto r = postfx_detail::create_size_dependent_resources(device, candidate, width, height); !r) {
        postfx_detail::destroy_size_dependent_resources(device, candidate);
        return r;
    }

    device.wait_idle();
    postfx_detail::destroy_size_dependent_resources(device, *impl_);
    impl_->hdr_work = candidate.hdr_work;
    impl_->ldr_work = candidate.ldr_work;
    impl_->taa_history = candidate.taa_history;
    impl_->bloom_down_mips = candidate.bloom_down_mips;
    impl_->bloom_up_mips = candidate.bloom_up_mips;
    impl_->bloom_mip_widths = candidate.bloom_mip_widths;
    impl_->bloom_mip_heights = candidate.bloom_mip_heights;
    impl_->width = candidate.width;
    impl_->height = candidate.height;
    impl_->taa_write_index = 0;
    impl_->taa_last_output_index = 0;
    impl_->taa_has_history = false;
    impl_->bloom_has_output = false;
    return {};
}

Result<void> PostFxPipeline::execute_sky(rhi::IRhiDevice& device,
                                         rhi::IRhiCommandList& cmd_list,
                                         const PostFxSettings& settings,
                                         const PostFxInputs& inputs) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument, "PostFxPipeline is not initialized.");
    }
    return postfx_detail::run_sky_pass(device, cmd_list, *impl_, settings, inputs);
}

Result<void> PostFxPipeline::execute_volumetric_fog(rhi::IRhiDevice& device,
                                                    rhi::IRhiCommandList& cmd_list,
                                                    const PostFxSettings& settings,
                                                    const PostFxInputs& inputs) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument, "PostFxPipeline is not initialized.");
    }
    return postfx_detail::run_volumetric_fog_pass(device, cmd_list, *impl_, settings, inputs);
}

Result<void> PostFxPipeline::execute_taa(rhi::IRhiDevice& device,
                                         rhi::IRhiCommandList& cmd_list,
                                         const PostFxSettings& settings,
                                         const PostFxInputs& inputs) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument, "PostFxPipeline is not initialized.");
    }
    return postfx_detail::run_taa_pass(device, cmd_list, *impl_, settings, inputs);
}

Result<void> PostFxPipeline::execute_bloom(rhi::IRhiDevice& device,
                                           rhi::IRhiCommandList& cmd_list,
                                           const PostFxSettings& settings,
                                           const PostFxInputs& inputs) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument, "PostFxPipeline is not initialized.");
    }
    return postfx_detail::run_bloom_pass(device, cmd_list, *impl_, settings, inputs);
}

Result<void> PostFxPipeline::execute_tonemap_agx(rhi::IRhiDevice& device,
                                                 rhi::IRhiCommandList& cmd_list,
                                                 const PostFxSettings& settings,
                                                 const PostFxInputs& inputs) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument, "PostFxPipeline is not initialized.");
    }
    return postfx_detail::run_tonemap_agx_pass(device, cmd_list, *impl_, settings, inputs);
}

Result<void> PostFxPipeline::execute_all(rhi::IRhiDevice& device,
                                         rhi::IRhiCommandList& cmd_list,
                                         const PostFxSettings& settings,
                                         const PostFxInputs& inputs) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument, "PostFxPipeline is not initialized.");
    }
    if (auto r = execute_sky(device, cmd_list, settings, inputs); !r) {
        return r;
    }
    if (settings.volume.volumetric_fog_enabled) {
        if (auto r = execute_volumetric_fog(device, cmd_list, settings, inputs); !r) {
            return r;
        }
    }
    if (settings.volume.taa_enabled) {
        if (auto r = execute_taa(device, cmd_list, settings, inputs); !r) {
            return r;
        }
    }
    if (settings.volume.bloom_enabled) {
        if (auto r = execute_bloom(device, cmd_list, settings, inputs); !r) {
            return r;
        }
    } else {
        impl_->bloom_has_output = false;
    }
    return execute_tonemap_agx(device, cmd_list, settings, inputs);
}

Result<void> PostFxPipeline::register_with_rdg(RenderGraph& graph,
                                               const PostFxSettings& settings,
                                               const PbrCameraData& camera) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument, "PostFxPipeline is not initialized.");
    }

    struct RdgPostFxState {
        PostFxSettings settings;
        PbrCameraData camera;
    };
    auto state = std::make_shared<RdgPostFxState>(RdgPostFxState{
        .settings = settings,
        .camera = camera,
    });

    const std::array<RdgResourceDesc, 7> resources = {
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
        RdgResourceDesc{.name = "taa_output",
                        .kind = RdgResourceKind::Texture2D,
                        .format = "RGBA16_FLOAT",
                        .uav = true},
        RdgResourceDesc{.name = "bloom_result",
                        .kind = RdgResourceKind::Texture2D,
                        .format = "RGBA16_FLOAT",
                        .scale = 0.5f,
                        .uav = true},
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

    if (auto r = register_or_update_rdg_pass(
            graph,
            RdgPassDesc{.name = "sky_atmosphere",
                        .type = RdgPassType::Compute,
                        .shader = "shaders/postfx/sky_atmosphere.slang",
                        .reads = {"depth", "hdr_lit"},
                        .writes = {"hdr_lit"}},
            [this, state](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
                if (!ctx.device) {
                    return make_error(ErrorCode::InvalidArgument, "RDG context has null device.");
                }
                if (ctx.width > 0u && ctx.height > 0u &&
                    (ctx.width != impl_->width || ctx.height != impl_->height)) {
                    if (auto rr = resize(*ctx.device, ctx.width, ctx.height); !rr) {
                        return rr;
                    }
                }
                return execute_sky(*ctx.device, cmd, state->settings,
                                   build_rdg_postfx_inputs(ctx, state->camera));
            });
        !r) {
        return std::unexpected(r.error());
    }

    if (auto r = register_or_update_rdg_pass(
            graph,
            RdgPassDesc{.name = "volumetric_fog",
                        .type = RdgPassType::Compute,
                        .shader = "shaders/postfx/volumetric_fog_inject.slang",
                        .reads = {"depth", "shadow_cascades", "hdr_lit"},
                        .writes = {"hdr_lit"}},
            [this, state](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
                if (!ctx.device) {
                    return make_error(ErrorCode::InvalidArgument, "RDG context has null device.");
                }
                if (!state->settings.volume.volumetric_fog_enabled) {
                    return {};
                }
                return execute_volumetric_fog(*ctx.device, cmd, state->settings,
                                              build_rdg_postfx_inputs(ctx, state->camera));
            });
        !r) {
        return std::unexpected(r.error());
    }

    if (auto r = register_or_update_rdg_pass(
            graph,
            RdgPassDesc{.name = "taa",
                        .type = RdgPassType::Compute,
                        .shader = "shaders/postfx/taa.slang",
                        .reads = {"hdr_lit", "gbuffer_velocity", "depth"},
                        .writes = {"taa_output"}},
            [this, state](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
                if (!ctx.device) {
                    return make_error(ErrorCode::InvalidArgument, "RDG context has null device.");
                }
                if (!state->settings.volume.taa_enabled) {
                    return {};
                }
                auto taa_res = execute_taa(*ctx.device, cmd, state->settings,
                                           build_rdg_postfx_inputs(ctx, state->camera));
                if (!taa_res) {
                    return taa_res;
                }
                const rhi::TextureHandle rdg_taa = ctx.texture("taa_output");
                if (rdg_taa.is_valid() && taa_output().is_valid()) {
                    cmd.copy_texture(rdg_taa, taa_output());
                }
                return {};
            });
        !r) {
        return std::unexpected(r.error());
    }

    if (auto r = register_or_update_rdg_pass(
            graph,
            RdgPassDesc{.name = "bloom",
                        .type = RdgPassType::Compute,
                        .shader = "shaders/postfx/bloom.slang",
                        .reads = {"hdr_lit", "taa_output"},
                        .writes = {"bloom_result"}},
            [this, state](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
                if (!ctx.device) {
                    return make_error(ErrorCode::InvalidArgument, "RDG context has null device.");
                }
                if (!state->settings.volume.bloom_enabled) {
                    impl_->bloom_has_output = false;
                    return {};
                }
                auto bloom_res = execute_bloom(*ctx.device, cmd, state->settings,
                                               build_rdg_postfx_inputs(ctx, state->camera));
                if (!bloom_res) {
                    return bloom_res;
                }
                const rhi::TextureHandle rdg_bloom = ctx.texture("bloom_result");
                if (rdg_bloom.is_valid() && bloom_output().is_valid() &&
                    ctx.width >= 2u && ctx.height >= 2u &&
                    (ctx.width & 1u) == 0u && (ctx.height & 1u) == 0u) {
                    cmd.copy_texture(rdg_bloom, bloom_output());
                }
                return {};
            });
        !r) {
        return std::unexpected(r.error());
    }

    if (auto r = register_or_update_rdg_pass(
            graph,
            RdgPassDesc{.name = "tonemap_agx",
                        .type = RdgPassType::Compute,
                        .shader = "shaders/postfx/tonemap_agx.slang",
                        .reads = {"hdr_lit", "taa_output", "bloom_result"},
                        .writes = {"final_ldr"}},
            [this, state](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
                if (!ctx.device) {
                    return make_error(ErrorCode::InvalidArgument, "RDG context has null device.");
                }
                return execute_tonemap_agx(*ctx.device, cmd, state->settings,
                                           build_rdg_postfx_inputs(ctx, state->camera));
            });
        !r) {
        return std::unexpected(r.error());
    }

    return {};
}

rhi::TextureHandle PostFxPipeline::taa_output() const noexcept {
    if (!impl_ || !impl_->initialized) {
        return rhi::TextureHandle{};
    }
    return impl_->taa_history[impl_->taa_last_output_index];
}

rhi::TextureHandle PostFxPipeline::bloom_output() const noexcept {
    if (!impl_ || !impl_->initialized) {
        return rhi::TextureHandle{};
    }
    return impl_->bloom_up_mips[0];
}

void PostFxPipeline::destroy(rhi::IRhiDevice& device) {
    if (!impl_) {
        return;
    }
    if (impl_->initialized) {
        device.wait_idle();
    }
    postfx_detail::destroy_all_resources(device, *impl_);
}

} // namespace yr::render

#include "postfx_internal.hpp"

namespace yr::render {

PostFxPipeline::PostFxPipeline() : impl_(std::make_unique<Impl>()) {}
PostFxPipeline::~PostFxPipeline() = default;
PostFxPipeline::PostFxPipeline(PostFxPipeline&&) noexcept = default;
PostFxPipeline& PostFxPipeline::operator=(PostFxPipeline&&) noexcept = default;

Result<void> PostFxPipeline::initialize(rhi::IRhiDevice& device, u32 width, u32 height) {
    if (!impl_) {
        impl_ = std::make_unique<Impl>();
    }
    if (width == 0 || height == 0) {
        return make_error(ErrorCode::InvalidArgument, "PostFxPipeline width and height must be > 0.");
    }
    if (impl_->initialized) {
        destroy(device);
    }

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

    device.wait_idle();
    postfx_detail::destroy_size_dependent_resources(device, *impl_);
    if (auto r = postfx_detail::create_size_dependent_resources(device, *impl_, width, height); !r) {
        postfx_detail::destroy_size_dependent_resources(device, *impl_);
        impl_->initialized = false;
        return r;
    }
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

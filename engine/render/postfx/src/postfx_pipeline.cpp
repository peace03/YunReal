#include "postfx_internal.hpp"

#include <memory>
#include <utility>

namespace yr::render {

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

Result<void> PostFxPipeline::resize(rhi::IRhiDevice& device, u32 width, u32 height, bool keep_history) {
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
    if (impl_->taa_carry.is_valid()) device.destroy_texture(impl_->taa_carry);
    impl_->taa_carry = {};
    impl_->taa_carry_pending = keep_history && impl_->taa_has_history;
    if (impl_->taa_carry_pending) {
        impl_->taa_carry = std::exchange(impl_->taa_history[impl_->taa_last_output_index], {});
        impl_->taa_carry_width = impl_->width;
        impl_->taa_carry_height = impl_->height;
    }
    postfx_detail::destroy_size_dependent_resources(device, *impl_);
    impl_->hdr_work = candidate.hdr_work;
    impl_->ldr_work = candidate.ldr_work;
    impl_->taa_history = candidate.taa_history;
    impl_->bloom_down_mips = candidate.bloom_down_mips;
    impl_->bloom_up_mips = candidate.bloom_up_mips;
    impl_->bloom_mip_widths = candidate.bloom_mip_widths;
    impl_->bloom_mip_heights = candidate.bloom_mip_heights;
    impl_->cine = candidate.cine;
    impl_->width = candidate.width;
    impl_->height = candidate.height;
    impl_->taa_write_index = 0;
    impl_->taa_last_output_index = 0;
    impl_->taa_has_history = false;
    impl_->bloom_has_output = false;
    return {};
}

void PostFxPipeline::reset_history() noexcept {
    if (impl_) {
        impl_->taa_has_history = false;
        impl_->taa_carry_pending = false;
        impl_->ae_has_history = false;
        impl_->clouds.has_history = false;
    }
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

Result<void> PostFxPipeline::execute_dof(rhi::IRhiDevice& device,
                                         rhi::IRhiCommandList& cmd_list,
                                         const PostFxSettings& settings,
                                         const PostFxInputs& inputs) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument, "PostFxPipeline is not initialized.");
    }
    return postfx_detail::run_dof_pass(device, cmd_list, *impl_, settings, inputs);
}

Result<void> PostFxPipeline::execute_motion_blur(rhi::IRhiDevice& device,
                                                 rhi::IRhiCommandList& cmd_list,
                                                 const PostFxSettings& settings,
                                                 const PostFxInputs& inputs) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument, "PostFxPipeline is not initialized.");
    }
    return postfx_detail::run_motion_blur_pass(device, cmd_list, *impl_, settings, inputs);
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
    } else {
        impl_->taa_has_history = false; // re-enabling must not blend a long-stale history
    }
    if (auto r = execute_dof(device, cmd_list, settings, inputs); !r) {
        return r;
    }
    if (auto r = execute_motion_blur(device, cmd_list, settings, inputs); !r) {
        return r;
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

void PostFxPipeline::set_cinema_compile_failure_for_testing(bool dof, bool motion_blur) noexcept {
    if (impl_) {
        impl_->cine_pipes.inject_dof_failure = dof;
        impl_->cine_pipes.inject_mb_failure = motion_blur;
    }
}

bool PostFxPipeline::dof_pipelines_ready() const noexcept {
    return impl_ && impl_->cine_pipes.dof_composite_pipe.is_valid();
}

bool PostFxPipeline::motion_blur_pipelines_ready() const noexcept {
    return impl_ && impl_->cine_pipes.mb_gather_pipe.is_valid();
}

rhi::TextureHandle PostFxPipeline::dof_output() const noexcept {
    return impl_ && impl_->cine.dof_has_output ? impl_->cine.dof_out : rhi::TextureHandle{};
}

rhi::TextureHandle PostFxPipeline::motion_blur_output() const noexcept {
    return impl_ && impl_->cine.mb_has_output ? impl_->cine.mb_out : rhi::TextureHandle{};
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

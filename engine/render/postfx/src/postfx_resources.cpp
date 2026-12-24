#include "postfx_internal.hpp"

#include <algorithm>
#include <array>

namespace yr::render::postfx_detail {

namespace {

void safe_destroy_tex(rhi::IRhiDevice& device, rhi::TextureHandle& h) {
    if (h.is_valid()) {
        device.destroy_texture(h);
        h = {};
    }
}

void safe_destroy_shader(rhi::IRhiDevice& device, rhi::ShaderHandle& h) {
    if (h.is_valid()) {
        device.destroy_shader(h);
        h = {};
    }
}

void safe_destroy_pipe(rhi::IRhiDevice& device, rhi::ComputePipelineHandle& h) {
    if (h.is_valid()) {
        device.destroy_compute_pipeline(h);
        h = {};
    }
}

} // namespace

Result<PostFxState::UboSlice> upload_ubo_slot(rhi::IRhiDevice& device,
                                              PostFxState& impl,
                                              std::span<const u8> bytes) {
    constexpr u64 stride = PostFxState::kUboSlotStride;
    constexpr u64 default_cap = stride * PostFxState::kUboPageSlots;
    const u64 epoch = device.completed_submission_count();

    PostFxState::UboPage* page = nullptr;
    for (auto& p : impl.ubo_pages) {
        if (p.used_epoch == epoch && p.cursor + stride <= p.capacity) {
            page = &p;
            break;
        }
    }
    if (!page) {
        for (auto& p : impl.ubo_pages) {
            if (p.used_epoch < epoch && stride <= p.capacity) {
                p.cursor = 0;
                p.used_epoch = epoch;
                page = &p;
                break;
            }
        }
    }
    if (!page) {
        auto ubo = device.create_buffer({
            .size_bytes = default_cap,
            .uniform_buffer = true,
            .debug_name = "PostFxUboPage_" + std::to_string(impl.ubo_pages.size()),
        });
        if (!ubo) {
            return std::unexpected(ubo.error());
        }
        impl.ubo_pages.push_back(PostFxState::UboPage{
            .buffer = *ubo,
            .capacity = default_cap,
            .cursor = 0,
            .used_epoch = epoch,
        });
        page = &impl.ubo_pages.back();
    }

    const u64 offset = page->cursor;
    if (auto r = device.upload_buffer(page->buffer, bytes, offset); !r) {
        return std::unexpected(r.error());
    }
    page->cursor += stride;
    return PostFxState::UboSlice{
        .buffer = page->buffer,
        .offset_bytes = offset,
    };
}

Result<void> create_persistent_resources(rhi::IRhiDevice& device, PostFxState& impl) {
    auto sampler = device.create_sampler({
        .min_filter = rhi::FilterMode::Linear,
        .mag_filter = rhi::FilterMode::Linear,
        .mip_filter = rhi::FilterMode::Linear,
        .address_u = rhi::AddressMode::ClampToEdge,
        .address_v = rhi::AddressMode::ClampToEdge,
        .address_w = rhi::AddressMode::ClampToEdge,
        .debug_name = "PostFxLinearClampSampler",
    });
    if (!sampler) {
        return std::unexpected(sampler.error());
    }
    impl.linear_clamp_sampler = *sampler;

    auto nearest_sampler = device.create_sampler({
        .min_filter = rhi::FilterMode::Nearest,
        .mag_filter = rhi::FilterMode::Nearest,
        .mip_filter = rhi::FilterMode::Nearest,
        .address_u = rhi::AddressMode::ClampToEdge,
        .address_v = rhi::AddressMode::ClampToEdge,
        .address_w = rhi::AddressMode::ClampToEdge,
        .debug_name = "PostFxNearestClampSampler",
    });
    if (!nearest_sampler) {
        return std::unexpected(nearest_sampler.error());
    }
    impl.nearest_clamp_sampler = *nearest_sampler;

    constexpr u64 page_cap =
        static_cast<u64>(PostFxState::kUboSlotStride) * PostFxState::kUboPageSlots;
    auto ubo = device.create_buffer({
        .size_bytes = page_cap,
        .uniform_buffer = true,
        .debug_name = "PostFxUboPage_0",
    });
    if (!ubo) {
        return std::unexpected(ubo.error());
    }
    impl.ubo_pages.push_back(PostFxState::UboPage{
        .buffer = *ubo,
        .capacity = page_cap,
        .cursor = 0,
        .used_epoch = device.completed_submission_count(),
    });

    auto depth_fb = device.create_texture({
        .width = 1, .height = 1, .format = rhi::Format::R32_FLOAT, .debug_name = "PostFxFallbackDepth",
    });
    if (!depth_fb) return std::unexpected(depth_fb.error());
    impl.fallback_depth = *depth_fb;

    auto vel_fb = device.create_texture({
        .width = 1, .height = 1, .format = rhi::Format::RG16_FLOAT, .debug_name = "PostFxFallbackVelocity",
    });
    if (!vel_fb) return std::unexpected(vel_fb.error());
    impl.fallback_velocity = *vel_fb;

    auto shadow_fb = device.create_texture({
        .width = 1, .height = 1, .format = rhi::Format::R32_FLOAT,
        .render_target = true, .debug_name = "PostFxFallbackShadowArray", .array_size = 4,
    });
    if (!shadow_fb) return std::unexpected(shadow_fb.error());
    impl.fallback_shadow_array = *shadow_fb;

    auto black_fb = device.create_texture({
        .width = 1, .height = 1, .format = rhi::Format::RGBA16_FLOAT, .debug_name = "PostFxFallbackBlackHdr",
    });
    if (!black_fb) return std::unexpected(black_fb.error());
    impl.fallback_black_hdr = *black_fb;

    const f32 far_depth = impl.reversed_z ? 0.0f : 1.0f;
    if (auto r = device.upload_texture(
            impl.fallback_depth,
            std::span<const u8>(reinterpret_cast<const u8*>(&far_depth), sizeof(far_depth))); !r) {
        return r;
    }
    const std::array<u16, 2> zero_vel{0, 0};
    if (auto r = device.upload_texture(
            impl.fallback_velocity,
            std::span<const u8>(reinterpret_cast<const u8*>(zero_vel.data()), sizeof(zero_vel))); !r) {
        return r;
    }
    const std::array<u16, 4> zero_hdr{0, 0, 0, 0};
    if (auto r = device.upload_texture(
            impl.fallback_black_hdr,
            std::span<const u8>(reinterpret_cast<const u8*>(zero_hdr.data()), sizeof(zero_hdr))); !r) {
        return r;
    }

    auto init_cmd_res = device.create_command_list();
    if (!init_cmd_res) {
        return std::unexpected(init_cmd_res.error());
    }
    auto& init_cmd = *init_cmd_res.value();
    init_cmd.begin();
    for (u32 slice = 0; slice < 4; ++slice) {
        init_cmd.begin_render_pass({
            .color_targets = {impl.fallback_shadow_array},
            .clear_colors = {rhi::ClearColor{.rgba = {1.0f, 1.0f, 1.0f, 1.0f}, .should_clear = true}},
            .width = 1, .height = 1, .debug_name = "PostFxInitShadowFallback", .color_array_slice = slice,
        });
        init_cmd.end_render_pass();
    }
    init_cmd.end();
    if (auto r = device.submit(init_cmd); !r) {
        return r;
    }
    device.wait_idle();

    auto froxel_scatter = device.create_texture({
        .width = PostFxState::kFroxelWidth,
        .height = PostFxState::kFroxelHeight,
        .depth = PostFxState::kFroxelDepth,
        .format = rhi::Format::RGBA16_FLOAT, .uav = true, .debug_name = "PostFxFroxelScatter3D",
    });
    if (!froxel_scatter) {
        return std::unexpected(froxel_scatter.error());
    }
    impl.froxel_scatter = *froxel_scatter;
    auto froxel_integrated = device.create_texture({
        .width = PostFxState::kFroxelWidth,
        .height = PostFxState::kFroxelHeight,
        .depth = PostFxState::kFroxelDepth,
        .format = rhi::Format::RGBA16_FLOAT, .uav = true, .debug_name = "PostFxFroxelIntegrated3D",
    });
    if (!froxel_integrated) {
        return std::unexpected(froxel_integrated.error());
    }
    impl.froxel_integrated = *froxel_integrated;

    auto sky_sh_fb = device.create_buffer({
        .size_bytes = 12u * 16u, .storage_buffer = true, .debug_name = "PostFxFallbackSkySh",
    });
    if (!sky_sh_fb) return std::unexpected(sky_sh_fb.error());
    impl.fallback_sky_sh = *sky_sh_fb;
    const std::array<f32, 48> zero_sh{};
    if (auto r = device.upload_buffer(
            impl.fallback_sky_sh,
            std::span<const u8>(reinterpret_cast<const u8*>(zero_sh.data()), sizeof(zero_sh))); !r) {
        return r;
    }

    auto ae_hist = device.create_buffer({
        .size_bytes = 64u * sizeof(u32), .storage_buffer = true, .debug_name = "PostFxAeHistogram",
    });
    if (!ae_hist) return std::unexpected(ae_hist.error());
    impl.ae_histogram = *ae_hist;
    const std::array<u32, 64> zero_bins{};
    if (auto r = device.upload_buffer(
            impl.ae_histogram,
            std::span<const u8>(reinterpret_cast<const u8*>(zero_bins.data()), sizeof(zero_bins))); !r) {
        return r;
    }

    auto ae_exposure = device.create_texture({
        .width = 1, .height = 1, .format = rhi::Format::R32_FLOAT, .uav = true, .debug_name = "PostFxAeExposure",
    });
    if (!ae_exposure) return std::unexpected(ae_exposure.error());
    impl.ae_exposure = *ae_exposure;
    const f32 unit_exposure = 1.0f;
    if (auto r = device.upload_texture(
            impl.ae_exposure,
            std::span<const u8>(reinterpret_cast<const u8*>(&unit_exposure), sizeof(unit_exposure))); !r) {
        return r;
    }
    impl.ae_has_history = false;
    return {};
}

Result<void> create_size_dependent_resources(rhi::IRhiDevice& device,
                                             PostFxState& impl,
                                             u32 width,
                                             u32 height) {
    if (width == 0 || height == 0) {
        return make_error(ErrorCode::InvalidArgument, "PostFx dimensions must be non-zero.");
    }

    auto hdr_work = device.create_texture({
        .width = width, .height = height, .format = rhi::Format::RGBA16_FLOAT, .uav = true, .debug_name = "PostFxHdrWork",
    });
    if (!hdr_work) { destroy_size_dependent_resources(device, impl); return std::unexpected(hdr_work.error()); }
    impl.hdr_work = *hdr_work;

    auto ldr_work = device.create_texture({
        .width = width, .height = height, .format = rhi::Format::RGBA8_UNORM, .uav = true, .debug_name = "PostFxLdrWork",
    });
    if (!ldr_work) { destroy_size_dependent_resources(device, impl); return std::unexpected(ldr_work.error()); }
    impl.ldr_work = *ldr_work;

    auto taa0 = device.create_texture({
        .width = width, .height = height, .format = rhi::Format::RGBA16_FLOAT, .uav = true, .debug_name = "PostFxTaaHistory0",
    });
    if (!taa0) { destroy_size_dependent_resources(device, impl); return std::unexpected(taa0.error()); }
    impl.taa_history[0] = *taa0;

    auto taa1 = device.create_texture({
        .width = width, .height = height, .format = rhi::Format::RGBA16_FLOAT, .uav = true, .debug_name = "PostFxTaaHistory1",
    });
    if (!taa1) { destroy_size_dependent_resources(device, impl); return std::unexpected(taa1.error()); }
    impl.taa_history[1] = *taa1;

    u32 mip_w = std::max(1u, width / 2u);
    u32 mip_h = std::max(1u, height / 2u);
    for (u32 i = 0; i < PostFxState::kBloomMipCount; ++i) {
        impl.bloom_mip_widths[i] = mip_w;
        impl.bloom_mip_heights[i] = mip_h;

        auto down_tex = device.create_texture({
            .width = mip_w, .height = mip_h, .format = rhi::Format::RGBA16_FLOAT,
            .uav = true, .debug_name = "PostFxBloomDown_" + std::to_string(i),
        });
        if (!down_tex) {
            return std::unexpected(down_tex.error());
        }
        impl.bloom_down_mips[i] = *down_tex;

        if (i + 1u < PostFxState::kBloomMipCount) {
            auto up_tex = device.create_texture({
                .width = mip_w, .height = mip_h, .format = rhi::Format::RGBA16_FLOAT,
                .uav = true, .debug_name = "PostFxBloomUp_" + std::to_string(i),
            });
            if (!up_tex) {
                return std::unexpected(up_tex.error());
            }
            impl.bloom_up_mips[i] = *up_tex;
        }

        mip_w = std::max(1u, mip_w / 2u);
        mip_h = std::max(1u, mip_h / 2u);
    }

    if (auto r = create_cinema_targets(device, impl.cine, width, height); !r) {
        return r;
    }

    impl.width = width;
    impl.height = height;
    impl.taa_write_index = 0;
    impl.taa_last_output_index = 0;
    impl.taa_has_history = false;
    impl.bloom_has_output = false;
    return {};
}

void destroy_size_dependent_resources(rhi::IRhiDevice& device, PostFxState& impl) {
    safe_destroy_tex(device, impl.hdr_work);
    safe_destroy_tex(device, impl.ldr_work);
    for (auto& h : impl.taa_history) {
        safe_destroy_tex(device, h);
    }
    for (auto& h : impl.bloom_down_mips) {
        safe_destroy_tex(device, h);
    }
    for (auto& h : impl.bloom_up_mips) {
        safe_destroy_tex(device, h);
    }
    destroy_cinema_targets(device, impl.cine);
    destroy_cloud_targets(device, impl.clouds);
    destroy_lens_target(device, impl);
    impl.taa_write_index = 0;
    impl.taa_last_output_index = 0;
    impl.taa_has_history = false;
    impl.bloom_has_output = false;
}

void destroy_all_resources(rhi::IRhiDevice& device, PostFxState& impl) {
    destroy_size_dependent_resources(device, impl);
    safe_destroy_tex(device, impl.taa_carry);
    impl.taa_carry_pending = false;

    safe_destroy_tex(device, impl.froxel_scatter);
    safe_destroy_tex(device, impl.froxel_integrated);
    safe_destroy_tex(device, impl.fallback_depth);
    safe_destroy_tex(device, impl.fallback_velocity);
    safe_destroy_tex(device, impl.fallback_shadow_array);
    safe_destroy_tex(device, impl.fallback_black_hdr);
    safe_destroy_tex(device, impl.ae_exposure);
    if (impl.ae_histogram.is_valid()) {
        device.destroy_buffer(impl.ae_histogram);
        impl.ae_histogram = {};
    }
    if (impl.fallback_sky_sh.is_valid()) {
        device.destroy_buffer(impl.fallback_sky_sh);
        impl.fallback_sky_sh = {};
    }
    impl.ae_has_history = false;

    for (auto& p : impl.ubo_pages) {
        if (p.buffer.is_valid()) {
            device.destroy_buffer(p.buffer);
            p.buffer = {};
        }
    }
    impl.ubo_pages.clear();
    if (impl.nearest_clamp_sampler.is_valid()) {
        device.destroy_sampler(impl.nearest_clamp_sampler);
        impl.nearest_clamp_sampler = {};
    }
    if (impl.linear_clamp_sampler.is_valid()) {
        device.destroy_sampler(impl.linear_clamp_sampler);
        impl.linear_clamp_sampler = {};
    }

    safe_destroy_pipe(device, impl.sky_pipe);
    safe_destroy_shader(device, impl.sky_cs);
    safe_destroy_pipe(device, impl.fog_inject_pipe);
    safe_destroy_shader(device, impl.fog_inject_cs);
    safe_destroy_pipe(device, impl.fog_integrate_pipe);
    safe_destroy_shader(device, impl.fog_integrate_cs);
    safe_destroy_pipe(device, impl.fog_apply_pipe);
    safe_destroy_shader(device, impl.fog_apply_cs);
    safe_destroy_pipe(device, impl.taa_pipe);
    safe_destroy_shader(device, impl.taa_cs);
    safe_destroy_pipe(device, impl.bloom_prefilter_pipe);
    safe_destroy_shader(device, impl.bloom_prefilter_cs);
    safe_destroy_pipe(device, impl.bloom_downsample_pipe);
    safe_destroy_shader(device, impl.bloom_downsample_cs);
    safe_destroy_pipe(device, impl.bloom_upsample_pipe);
    safe_destroy_shader(device, impl.bloom_upsample_cs);
    safe_destroy_pipe(device, impl.tonemap_pipe);
    safe_destroy_shader(device, impl.tonemap_cs);
    safe_destroy_pipe(device, impl.ae_histogram_pipe);
    safe_destroy_shader(device, impl.ae_histogram_cs);
    safe_destroy_pipe(device, impl.ae_average_pipe);
    safe_destroy_shader(device, impl.ae_average_cs);
    destroy_cinema_pipelines(device, impl);
    destroy_cloud_pipelines(device, impl);
    destroy_lens_pipelines(device, impl);
    impl.lens.compile_failed = false;

    impl.initialized = false;
    impl.width = 0;
    impl.height = 0;
}

} // namespace yr::render::postfx_detail

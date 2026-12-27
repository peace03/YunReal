#include "pbr_internal.hpp"
#include "pbr_shader_utils.hpp"

#include <array>
#include <span>
#include <string>
#include <string_view>

namespace yr::render {

namespace {

[[nodiscard]] Result<rhi::TextureHandle> create_1x1_rgba8_texture(rhi::IRhiDevice& device,
                                                                  std::array<u8, 4> rgba,
                                                                  std::string_view debug_name) {
    auto tex_res = device.create_texture({
        .width = 1,
        .height = 1,
        .format = rhi::Format::RGBA8_UNORM,
        .render_target = false,
        .debug_name = std::string(debug_name),
    });
    if (!tex_res) {
        return std::unexpected(tex_res.error());
    }
    if (auto up_res = device.upload_texture(*tex_res, std::span<const u8>(rgba.data(), rgba.size()));
        !up_res) {
        device.destroy_texture(*tex_res);
        return std::unexpected(up_res.error());
    }
    return *tex_res;
}

[[nodiscard]] Result<void> clear_fallback_render_targets(rhi::IRhiDevice& device,
                                                         rhi::TextureHandle cube_tex,
                                                         rhi::TextureHandle brdf_tex,
                                                         rhi::TextureHandle shadow_array_tex) {
    auto cmd_res = device.create_command_list();
    if (!cmd_res) {
        return std::unexpected(cmd_res.error());
    }
    auto& cmd = **cmd_res;
    cmd.begin();

    for (u32 face = 0; face < 6u; ++face) {
        cmd.begin_render_pass({
            .color_targets = {cube_tex},
            .clear_colors = {{.rgba = {0.0f, 0.0f, 0.0f, 1.0f}, .should_clear = true}},
            .width = 1,
            .height = 1,
            .debug_name = "pbr_init_fallback_cube",
            .color_mip_level = 0,
            .color_array_slice = face,
        });
        cmd.end_render_pass();
    }

    cmd.begin_render_pass({
        .color_targets = {brdf_tex},
        .clear_colors = {{.rgba = {1.0f, 0.0f, 0.0f, 1.0f}, .should_clear = true}},
        .width = 1,
        .height = 1,
        .debug_name = "pbr_init_fallback_brdf",
    });
    cmd.end_render_pass();

    for (u32 slice = 0; slice < CsmCascadeData::kMaxCascades; ++slice) {
        cmd.begin_render_pass({
            .depth_target = shadow_array_tex,
            .clear_depth = true,
            .depth_clear_value = 1.0f,
            .width = 1,
            .height = 1,
            .debug_name = "pbr_init_fallback_shadow",
            .depth_mip_level = 0,
            .depth_array_slice = slice,
        });
        cmd.end_render_pass();
    }

    cmd.end();
    if (auto sub_res = device.submit(cmd); !sub_res) {
        return std::unexpected(sub_res.error());
    }
    device.wait_idle();
    return {};
}

} // namespace

Result<void> PbrPipeline::Impl::init_samplers_and_fallbacks(rhi::IRhiDevice& device) {
    auto& impl = *this;
    // Keep max_anisotropy = 1.0 to avoid requiring optional samplerAnisotropy feature
    auto s_lin_rep = device.create_sampler({
        .min_filter = rhi::FilterMode::Linear,
        .mag_filter = rhi::FilterMode::Linear,
        .mip_filter = rhi::FilterMode::Linear,
        .address_u = rhi::AddressMode::Repeat,
        .address_v = rhi::AddressMode::Repeat,
        .address_w = rhi::AddressMode::Repeat,
        .max_anisotropy = 8.0f,
        .debug_name = "pbr_linear_repeat_sampler",
    });
    auto s_lin_clamp = device.create_sampler({
        .min_filter = rhi::FilterMode::Linear,
        .mag_filter = rhi::FilterMode::Linear,
        .mip_filter = rhi::FilterMode::Linear,
        .address_u = rhi::AddressMode::ClampToEdge,
        .address_v = rhi::AddressMode::ClampToEdge,
        .address_w = rhi::AddressMode::ClampToEdge,
        .max_anisotropy = 1.0f,
        .debug_name = "pbr_linear_clamp_sampler",
    });
    auto s_pt_clamp = device.create_sampler({
        .min_filter = rhi::FilterMode::Nearest,
        .mag_filter = rhi::FilterMode::Nearest,
        .mip_filter = rhi::FilterMode::Nearest,
        .address_u = rhi::AddressMode::ClampToEdge,
        .address_v = rhi::AddressMode::ClampToEdge,
        .address_w = rhi::AddressMode::ClampToEdge,
        .max_anisotropy = 1.0f,
        .debug_name = "pbr_point_clamp_sampler",
    });
    auto s_shadow_cmp = device.create_sampler({
        .min_filter = rhi::FilterMode::Linear,
        .mag_filter = rhi::FilterMode::Linear,
        .mip_filter = rhi::FilterMode::Nearest,
        .address_u = rhi::AddressMode::ClampToEdge,
        .address_v = rhi::AddressMode::ClampToEdge,
        .address_w = rhi::AddressMode::ClampToEdge,
        .max_anisotropy = 1.0f,
        .comparison_enable = true,
        .compare_op = rhi::CompareOp::LessOrEqual,
        .debug_name = "pbr_shadow_cmp_sampler",
    });
    if (!s_lin_rep) return std::unexpected(s_lin_rep.error());
    impl.linear_repeat_sampler = *s_lin_rep;
    if (!s_lin_clamp) return std::unexpected(s_lin_clamp.error());
    impl.linear_clamp_sampler = *s_lin_clamp;
    if (!s_pt_clamp) return std::unexpected(s_pt_clamp.error());
    impl.point_clamp_sampler = *s_pt_clamp;
    if (!s_shadow_cmp) return std::unexpected(s_shadow_cmp.error());
    impl.shadow_cmp_sampler = *s_shadow_cmp;

    auto white_tex = create_1x1_rgba8_texture(device, {255, 255, 255, 255}, "pbr_fallback_white");
    if (!white_tex) return std::unexpected(white_tex.error());
    impl.fallback_white_tex = *white_tex;
    auto normal_tex = create_1x1_rgba8_texture(device, {128, 128, 255, 255}, "pbr_fallback_normal");
    if (!normal_tex) return std::unexpected(normal_tex.error());
    impl.fallback_normal_tex = *normal_tex;
    auto black_tex = create_1x1_rgba8_texture(device, {0, 0, 0, 255}, "pbr_fallback_black");
    if (!black_tex) return std::unexpected(black_tex.error());
    impl.fallback_black_tex = *black_tex;
    auto cube_tex = device.create_texture({
        .width = 1,
        .height = 1,
        .mip_levels = 1,
        .format = rhi::Format::RGBA16_FLOAT,
        .render_target = true,
        .debug_name = "pbr_fallback_cube",
        .array_size = 6,
        .is_cubemap = true,
    });
    if (!cube_tex) return std::unexpected(cube_tex.error());
    impl.fallback_cube_tex = *cube_tex;
    auto brdf_tex = device.create_texture({
        .width = 1,
        .height = 1,
        .format = rhi::Format::RG16_FLOAT,
        .render_target = true,
        .debug_name = "pbr_fallback_brdf",
    });
    if (!brdf_tex) return std::unexpected(brdf_tex.error());
    impl.fallback_brdf_tex = *brdf_tex;
    auto shadow_tex = device.create_texture({
        .width = 1,
        .height = 1,
        .format = rhi::Format::D32_FLOAT,
        .render_target = true,
        .debug_name = "pbr_fallback_shadow_array",
        .array_size = CsmCascadeData::kMaxCascades,
    });
    if (!shadow_tex) return std::unexpected(shadow_tex.error());
    impl.fallback_shadow_array_tex = *shadow_tex;

    if (auto clear_res = clear_fallback_render_targets(
            device, impl.fallback_cube_tex, impl.fallback_brdf_tex, impl.fallback_shadow_array_tex);
        !clear_res) {
        return std::unexpected(clear_res.error());
    }

    if (auto r = impl.ubo_arena.initialize(
            device, pbr_detail::kUniformRingCapacity, true, false, "pbr_ubo_ring");
        !r) {
        return std::unexpected(r.error());
    }
    if (auto r = impl.point_light_arena.initialize(
            device, pbr_detail::kStorageRingCapacity, false, true, "pbr_point_light_ring");
        !r) {
        return std::unexpected(r.error());
    }
    if (auto r = impl.instance_arena.initialize(
            device, pbr_detail::kUniformRingCapacity, false, true, "pbr_instance_ring");
        !r) {
        return std::unexpected(r.error());
    }

    return {};
}

void PbrPipeline::destroy(rhi::IRhiDevice& device) {
    if (!impl_) {
        return;
    }

    auto destroy_pipe = [&](rhi::PipelineHandle& h) {
        if (h.is_valid()) { device.destroy_pipeline(h); h = {}; }
    };
    auto destroy_cpipe = [&](rhi::ComputePipelineHandle& h) {
        if (h.is_valid()) { device.destroy_compute_pipeline(h); h = {}; }
    };
    auto destroy_sh = [&](rhi::ShaderHandle& h) {
        if (h.is_valid()) { device.destroy_shader(h); h = {}; }
    };
    auto destroy_sam = [&](rhi::SamplerHandle& h) {
        if (h.is_valid()) { device.destroy_sampler(h); h = {}; }
    };
    auto destroy_tex = [&](rhi::TextureHandle& h) {
        if (h.is_valid()) { device.destroy_texture(h); h = {}; }
    };

    if (impl_->scene_color_copy.is_valid() || impl_->water.depth_copy.is_valid() ||
        !impl_->retired_scene_copies.empty()) {
        device.wait_idle(); // retired copies may still be read by in-flight frames
    }
    for (auto& retired : impl_->retired_scene_copies) {
        destroy_tex(retired.handle);
    }
    impl_->retired_scene_copies.clear();

    impl_->destroy_atmosphere(device);
    impl_->destroy_deform(device);
    impl_->destroy_face(device);
    impl_->destroy_fx(device);
    impl_->destroy_decals(device);
    impl_->destroy_light_shafts(device);
    impl_->destroy_water(device);
    impl_->destroy_waterfalls(device);
    impl_->destroy_terrain(device);
    impl_->foliage.destroy(device);
    impl_->grass.destroy(device);
    impl_->ubo_arena.destroy(device);
    impl_->point_light_arena.destroy(device);
    impl_->instance_arena.destroy(device);

    destroy_pipe(impl_->deferred_pso);
    destroy_cpipe(impl_->gtao_pso);
    destroy_pipe(impl_->gbuffer_pso);
    destroy_pipe(impl_->gbuffer_legacy_pso);
    for (rhi::PipelineHandle* p : {&impl_->gbuffer_ext_pso, &impl_->gbuffer_ext_legacy_pso, &impl_->gbuffer_pdo_pso,
                                   &impl_->gbuffer_pdo_legacy_pso}) {
        destroy_pipe(*p);
    }
    for (rhi::PipelineHandle& p : impl_->gbuffer_var_pso) destroy_pipe(p);
    destroy_pipe(impl_->transparent_pso);
    destroy_pipe(impl_->shadow_pso);
    destroy_pipe(impl_->shadow_mask_pso);
    destroy_cpipe(impl_->ibl_brdf_pso);
    destroy_pipe(impl_->ibl_prefilter_pso);
    destroy_pipe(impl_->ibl_irradiance_pso);
    destroy_pipe(impl_->ibl_env_pso);
    destroy_pipe(impl_->ibl_env_equirect_pso);

    destroy_sh(impl_->deferred_fs);
    destroy_sh(impl_->deferred_vs);
    destroy_sh(impl_->gtao_cs);
    destroy_sh(impl_->gbuffer_fs);
    destroy_sh(impl_->gbuffer_legacy_fs);
    for (rhi::ShaderHandle* s : {&impl_->gbuffer_ext_fs, &impl_->gbuffer_ext_legacy_fs, &impl_->gbuffer_pdo_fs,
                                 &impl_->gbuffer_pdo_legacy_fs}) {
        destroy_sh(*s);
    }
    for (rhi::ShaderHandle& h : impl_->gbuffer_var_fs) destroy_sh(h);
    destroy_sh(impl_->gbuffer_var_vs);
    destroy_sh(impl_->transparent_fs);
    destroy_sh(impl_->transparent_vs);
    destroy_sh(impl_->gbuffer_vs);
    destroy_sh(impl_->shadow_fs);
    destroy_sh(impl_->shadow_mask_fs);
    destroy_sh(impl_->shadow_mask_vs);
    destroy_sh(impl_->shadow_vs);
    destroy_sh(impl_->ibl_brdf_cs);
    destroy_sh(impl_->ibl_prefilter_fs);
    destroy_sh(impl_->ibl_prefilter_vs);
    destroy_sh(impl_->ibl_irradiance_fs);
    destroy_sh(impl_->ibl_irradiance_vs);
    destroy_sh(impl_->ibl_env_fs);
    destroy_sh(impl_->ibl_env_equirect_fs);
    destroy_sh(impl_->ibl_env_vs);

    destroy_sam(impl_->shadow_cmp_sampler);
    destroy_sam(impl_->point_clamp_sampler);
    destroy_sam(impl_->linear_clamp_sampler);
    destroy_sam(impl_->linear_repeat_sampler);

    destroy_tex(impl_->owned_shadow_array_tex);
    destroy_tex(impl_->scene_color_copy);
    destroy_tex(impl_->hdri_equirect_tex);
    destroy_tex(impl_->fallback_shadow_array_tex);
    destroy_tex(impl_->fallback_brdf_tex);
    destroy_tex(impl_->fallback_cube_tex);
    destroy_tex(impl_->fallback_black_tex);
    destroy_tex(impl_->fallback_normal_tex);
    destroy_tex(impl_->fallback_white_tex);

    impl_->last_ibl = {};
    impl_->ibl_source.clear();
    impl_->initialized = false;
}

} // namespace yr::render

#include "pbr_internal.hpp"
#include "pbr_shader_utils.hpp"

#include <algorithm>
#include <cmath>

namespace yr::render {

Result<IblResources> PbrPipeline::bake_ibl(rhi::IRhiDevice& device,
                                           rhi::IRhiCommandList& cmd_list,
                                           std::string_view hdri_or_preset) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument,
                          "PbrPipeline must be initialized before calling bake_ibl.");
    }

    const u32 env_size = std::clamp(impl_->desc.ibl_env_size, 32u, 1024u);
    const u32 irradiance_size = 32u;
    const u32 prefilter_size = std::clamp(env_size, 32u, 256u);
    const u32 prefilter_mips = std::clamp(pbr_detail::compute_mip_levels(prefilter_size), 1u, 6u);
    const u32 brdf_size = 128u;

    IblResources out{};
    auto cleanup_on_failure = [&]() {
        if (out.brdf_lut.is_valid()) device.destroy_texture(out.brdf_lut);
        if (out.prefilter_cubemap.is_valid()) device.destroy_texture(out.prefilter_cubemap);
        if (out.irradiance_cubemap.is_valid()) device.destroy_texture(out.irradiance_cubemap);
        if (out.env_cubemap.is_valid()) device.destroy_texture(out.env_cubemap);
    };

    auto env_res = device.create_texture({
        .width = env_size,
        .height = env_size,
        .mip_levels = 1,
        .format = rhi::Format::RGBA16_FLOAT,
        .render_target = true,
        .debug_name = "pbr_ibl_env_cubemap",
        .array_size = 6,
        .is_cubemap = true,
    });
    if (!env_res) {
        cleanup_on_failure();
        return std::unexpected(env_res.error());
    }
    out.env_cubemap = *env_res;

    auto irr_res = device.create_texture({
        .width = irradiance_size,
        .height = irradiance_size,
        .mip_levels = 1,
        .format = rhi::Format::RGBA16_FLOAT,
        .render_target = true,
        .debug_name = "pbr_ibl_irradiance_cubemap",
        .array_size = 6,
        .is_cubemap = true,
    });
    if (!irr_res) {
        cleanup_on_failure();
        return std::unexpected(irr_res.error());
    }
    out.irradiance_cubemap = *irr_res;

    auto pre_res = device.create_texture({
        .width = prefilter_size,
        .height = prefilter_size,
        .mip_levels = prefilter_mips,
        .format = rhi::Format::RGBA16_FLOAT,
        .render_target = true,
        .debug_name = "pbr_ibl_prefilter_cubemap",
        .array_size = 6,
        .is_cubemap = true,
    });
    if (!pre_res) {
        cleanup_on_failure();
        return std::unexpected(pre_res.error());
    }
    out.prefilter_cubemap = *pre_res;

    auto brdf_res = device.create_texture({
        .width = brdf_size,
        .height = brdf_size,
        .mip_levels = 1,
        .format = rhi::Format::RG16_FLOAT,
        .uav = true,
        .debug_name = "pbr_ibl_brdf_lut",
    });
    if (!brdf_res) {
        cleanup_on_failure();
        return std::unexpected(brdf_res.error());
    }
    out.brdf_lut = *brdf_res;

    const u32 preset_id = pbr_detail::parse_ibl_preset_id(hdri_or_preset);

    // 1. Render 6 faces of procedural HDR environment cubemap
    for (u32 face = 0; face < 6u; ++face) {
        pbr_detail::IblEnvConstantsGpu env_const{};
        env_const.face_index = face;
        env_const.preset_id = preset_id;
        env_const.sun_intensity = (preset_id == 1u) ? 4.0f : 3.0f;
        env_const.sun_dir = (preset_id == 1u) ? std::array<f32, 3>{0.6f, 0.25f, -0.75f}
                                              : std::array<f32, 3>{-0.4f, 0.8f, -0.3f};

        auto slice_res = impl_->ubo_arena.upload(device, pbr_detail::as_bytes(env_const));
        if (!slice_res) {
            cleanup_on_failure();
            return std::unexpected(slice_res.error());
        }

        cmd_list.begin_render_pass({
            .color_targets = {out.env_cubemap},
            .clear_colors = {{.rgba = {0.0f, 0.0f, 0.0f, 1.0f}, .should_clear = false}},
            .width = env_size,
            .height = env_size,
            .debug_name = "ibl_env_face",
            .color_mip_level = 0,
            .color_array_slice = face,
        });
        cmd_list.set_pipeline(impl_->ibl_env_pso);
        cmd_list.set_uniform_buffer(0, 0, slice_res->buffer, slice_res->offset_bytes, slice_res->size_bytes);
        cmd_list.draw({.vertex_count = 3});
        cmd_list.end_render_pass();
    }

    // 2. Convolve 6 faces of diffuse irradiance cubemap
    for (u32 face = 0; face < 6u; ++face) {
        pbr_detail::IblIrradianceConstantsGpu irr_const{};
        irr_const.face_index = face;
        irr_const.phi_steps = 48u;
        irr_const.theta_steps = 16u;

        auto slice_res = impl_->ubo_arena.upload(device, pbr_detail::as_bytes(irr_const));
        if (!slice_res) {
            cleanup_on_failure();
            return std::unexpected(slice_res.error());
        }

        cmd_list.begin_render_pass({
            .color_targets = {out.irradiance_cubemap},
            .clear_colors = {{.rgba = {0.0f, 0.0f, 0.0f, 1.0f}, .should_clear = false}},
            .width = irradiance_size,
            .height = irradiance_size,
            .debug_name = "ibl_irradiance_face",
            .color_mip_level = 0,
            .color_array_slice = face,
        });
        cmd_list.set_pipeline(impl_->ibl_irradiance_pso);
        cmd_list.set_uniform_buffer(0, 0, slice_res->buffer, slice_res->offset_bytes, slice_res->size_bytes);
        cmd_list.set_texture(0, 1, out.env_cubemap);
        cmd_list.set_sampler(0, 2, impl_->linear_clamp_sampler);
        cmd_list.draw({.vertex_count = 3});
        cmd_list.end_render_pass();
    }

    // 3. GGX importance-sampled specular prefiltered environment cubemap (all mips x 6 faces)
    for (u32 mip = 0; mip < prefilter_mips; ++mip) {
        const u32 mip_dim = (std::max)(prefilter_size >> mip, 1u);
        const f32 roughness = (prefilter_mips > 1u)
                                  ? (static_cast<f32>(mip) / static_cast<f32>(prefilter_mips - 1u))
                                  : 0.0f;

        for (u32 face = 0; face < 6u; ++face) {
            pbr_detail::IblPrefilterConstantsGpu pre_const{};
            pre_const.face_index = face;
            pre_const.roughness = roughness;
            pre_const.sample_count = (mip == 0u) ? 32u : 128u;
            pre_const.env_resolution = static_cast<f32>(env_size);

            auto slice_res = impl_->ubo_arena.upload(device, pbr_detail::as_bytes(pre_const));
            if (!slice_res) {
                cleanup_on_failure();
                return std::unexpected(slice_res.error());
            }

            cmd_list.begin_render_pass({
                .color_targets = {out.prefilter_cubemap},
                .clear_colors = {{.rgba = {0.0f, 0.0f, 0.0f, 1.0f}, .should_clear = false}},
                .width = mip_dim,
                .height = mip_dim,
                .debug_name = "ibl_prefilter_mip",
                .color_mip_level = mip,
                .color_array_slice = face,
            });
            cmd_list.set_pipeline(impl_->ibl_prefilter_pso);
            cmd_list.set_uniform_buffer(0, 0, slice_res->buffer, slice_res->offset_bytes, slice_res->size_bytes);
            cmd_list.set_texture(0, 1, out.env_cubemap);
            cmd_list.set_sampler(0, 2, impl_->linear_clamp_sampler);
            cmd_list.draw({.vertex_count = 3});
            cmd_list.end_render_pass();
        }
    }

    // 4. Compute 2D Split-Sum Environment BRDF Integration LUT
    {
        pbr_detail::IblBrdfConstantsGpu brdf_const{};
        brdf_const.width = brdf_size;
        brdf_const.height = brdf_size;
        brdf_const.sample_count = 128u;

        auto slice_res = impl_->ubo_arena.upload(device, pbr_detail::as_bytes(brdf_const));
        if (!slice_res) {
            cleanup_on_failure();
            return std::unexpected(slice_res.error());
        }

        cmd_list.set_compute_pipeline(impl_->ibl_brdf_pso);
        cmd_list.set_uniform_buffer(0, 0, slice_res->buffer, slice_res->offset_bytes, slice_res->size_bytes);
        cmd_list.set_storage_texture(0, 1, out.brdf_lut, 0, 0);
        cmd_list.dispatch((brdf_size + 7u) / 8u, (brdf_size + 7u) / 8u, 1u, "ibl_brdf_lut");
    }

    impl_->last_ibl = out;
    impl_->prefilter_mip_levels = prefilter_mips;
    return out;
}

} // namespace yr::render

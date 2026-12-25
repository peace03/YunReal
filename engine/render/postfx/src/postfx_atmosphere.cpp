#include "postfx_internal.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace yr::render::postfx_detail {

namespace {

struct alignas(16) SkyConstants {
    std::array<f32, 16> inv_view_proj{};
    std::array<f32, 3> camera_pos{};
    f32 sun_intensity = 20.0f;
    std::array<f32, 3> sun_direction{};
    f32 mie_scattering = 3.996e-6f;
    std::array<f32, 3> rayleigh_scattering{};
    f32 mie_anisotropy = 0.8f;
    f32 planet_radius_km = 6360.0f;
    f32 atmosphere_height_km = 60.0f;
    f32 ozone_density = 1.0f;
    u32 width = 1;
    u32 height = 1;
    f32 aerial_perspective_strength = 1.0f;
    u32 keep_background = 0;
    u32 dynamic_flags = 0; // bit0: LUT sky + aerial perspective, bit1: clouds
    atmosphere::AtmosphereGpu atmo{};
    std::array<f32, 4> sky_scale{1.0f, 1.0f, 1.0f, 0.0f}; // rgb: SkyAtmosphere sky_intensity * sky_tint
};
static_assert(sizeof(SkyConstants) == 256);

struct alignas(16) FogConstants {
    std::array<f32, 16> inv_view_proj{};
    std::array<f32, 3> camera_pos{};
    f32 near_plane = 0.1f;
    std::array<f32, 3> sun_direction{};
    f32 far_plane = 1000.0f;
    f32 fog_density = 0.015f;
    f32 fog_anisotropy = 0.6f;
    f32 fog_max_distance = 160.0f;
    f32 sun_intensity = 20.0f;
    u32 screen_width = 1;
    u32 screen_height = 1;
    u32 froxel_width = PostFxState::kFroxelWidth;
    u32 froxel_height = PostFxState::kFroxelHeight;
    u32 froxel_depth = PostFxState::kFroxelDepth;
    u32 has_shadow_cascades = 0;
    f32 time_seconds = 0.0f;
    u32 frame_index = 0;
    std::array<f32, 4> csm_split_depths{};
    std::array<Mat4, 4> csm_light_view_proj{};
    u32 has_csm_matrices = 0;
    f32 fog_height_falloff = 0.035f;
    f32 fog_base_height = 0.0f;
    f32 fog_sky_ambient = 0.0f; // > 0: ambient from the Sky-SH buffer (binding 6) times this
    std::array<f32, 4> sun_tint{1.0f, 1.0f, 1.0f, 0.0f}; // rgb: atmosphere transmittance, w: cloud base (m)
    std::array<f32, 4> cloud_shadow{};                   // AtmosphereFrame::cloud_shadow_params (w 0 = off)
    std::array<f32, 4> fog_params2{};                    // x: 1 = cubic B-spline froxel reconstruction
};
static_assert(sizeof(FogConstants) == 480);
static_assert(sizeof(Mat4) == 64);

/// Visible-sky radiance scale (the HDRI background is scaled in deferred lighting instead).
[[nodiscard]] std::array<f32, 4> sky_scale_of(const ecs::SkyAtmosphere& raw) noexcept {
    const ecs::SkyAtmosphere sky = atmosphere::sanitize(raw);
    return {sky.sky_tint[0] * sky.sky_intensity, sky.sky_tint[1] * sky.sky_intensity,
            sky.sky_tint[2] * sky.sky_intensity, 0.0f};
}

} // namespace

Result<void> run_sky_pass(rhi::IRhiDevice& device,
                          rhi::IRhiCommandList& cmd_list,
                          PostFxState& impl,
                          const PostFxSettings& settings,
                          const PostFxInputs& inputs) {
    if (!inputs.hdr_lit.is_valid()) {
        return make_error(ErrorCode::InvalidArgument, "execute_sky requires a valid hdr_lit texture.");
    }
    const f32 aerial = std::isfinite(settings.aerial_perspective_strength)
                           ? std::clamp(settings.aerial_perspective_strength, 0.0f, 100.0f)
                           : 0.0f;
    const AtmosphereFrame& atm = settings.atmosphere;
    const bool dynamic = atm.atmosphere && atm.dynamic_sky && atm.sky_view_lut.is_valid() &&
                         atm.transmittance_lut.is_valid() && atm.aerial_perspective.is_valid();
    const bool clouds = atm.atmosphere && atm.clouds;
    if (!clouds) {
        impl.clouds.has_history = false; // re-enabling must not blend a long-stale history
    }
    // An HDRI background is kept as-is; only geometry still receives aerial perspective.
    if (settings.use_hdri_skybox && aerial <= 0.0f && !dynamic && !clouds) {
        return {};
    }
    rhi::TextureHandle cloud_tex = impl.fallback_black_hdr;
    if (clouds) {
        auto c = run_cloud_pass(device, cmd_list, impl, settings, inputs);
        if (!c) {
            return std::unexpected(c.error());
        }
        cloud_tex = *c;
    }

    const SkyConstants constants{
        .inv_view_proj = inputs.camera.inv_view_proj,
        .camera_pos = inputs.camera.position,
        .sun_intensity = settings.sky.sun_intensity,
        .sun_direction = settings.sun_direction,
        .mie_scattering = settings.sky.mie_scattering,
        .rayleigh_scattering = settings.sky.rayleigh_scattering,
        .mie_anisotropy = settings.sky.mie_anisotropy,
        .planet_radius_km = settings.sky.planet_radius_km,
        .atmosphere_height_km = settings.sky.atmosphere_height_km,
        .ozone_density = settings.sky.ozone_density,
        .width = impl.width,
        .height = impl.height,
        .aerial_perspective_strength = aerial,
        .keep_background = settings.use_hdri_skybox ? 1u : 0u,
        .dynamic_flags = (dynamic ? 1u : 0u) | (clouds ? 2u : 0u),
        .atmo = atmosphere::make_atmosphere_gpu(atm.sky, atm.sun_direction, inputs.camera.position[1]),
        .sky_scale = sky_scale_of(settings.sky),
    };

    auto ubo = upload_ubo_struct(device, impl, constants);
    if (!ubo) {
        return std::unexpected(ubo.error());
    }

    const rhi::TextureHandle depth_tex =
        inputs.depth.is_valid() ? inputs.depth : impl.fallback_depth;

    cmd_list.set_compute_pipeline(impl.sky_pipe);
    cmd_list.set_uniform_buffer(0, 0, ubo->buffer, ubo->offset_bytes, PostFxState::kUboSlotStride);
    cmd_list.set_texture(0, 1, inputs.hdr_lit);
    cmd_list.set_texture(0, 2, depth_tex);
    cmd_list.set_storage_texture(0, 3, impl.hdr_work);
    cmd_list.set_texture(0, 4, dynamic ? atm.sky_view_lut : impl.fallback_black_hdr);
    cmd_list.set_texture(0, 5, dynamic ? atm.transmittance_lut : impl.fallback_black_hdr);
    cmd_list.set_texture(0, 6, dynamic ? atm.aerial_perspective : impl.froxel_integrated);
    cmd_list.set_sampler(0, 7, impl.linear_clamp_sampler);
    cmd_list.set_texture(0, 8, cloud_tex);
    cmd_list.dispatch(div_ceil(impl.width, 8u), div_ceil(impl.height, 8u), 1u, "PostFx_Sky");
    cmd_list.copy_texture(inputs.hdr_lit, impl.hdr_work);
    return {};
}

Result<void> run_volumetric_fog_pass(rhi::IRhiDevice& device,
                                     rhi::IRhiCommandList& cmd_list,
                                     PostFxState& impl,
                                     const PostFxSettings& settings,
                                     const PostFxInputs& inputs) {
    if (!inputs.hdr_lit.is_valid()) {
        return make_error(ErrorCode::InvalidArgument,
                          "execute_volumetric_fog requires a valid hdr_lit texture.");
    }

    const f32 near_z = std::max(inputs.camera.near_distance(), 0.05f);
    const f32 far_z = std::max(inputs.camera.far_plane, near_z + 1.0f);
    // Volume cap (default 200 m keeps the previous look); never beyond the camera far plane.
    const f32 requested_max = std::isfinite(settings.volume.fog_max_distance) ? settings.volume.fog_max_distance : 200.0f;
    const f32 fog_max_dist = std::clamp(requested_max, near_z + 1.0f, far_z);
    const f32 height_falloff = std::isfinite(settings.volume.fog_height_falloff)
                                   ? std::clamp(settings.volume.fog_height_falloff, 0.0f, 10.0f)
                                   : 0.035f;
    const f32 base_height = std::isfinite(settings.volume.fog_base_height) ? settings.volume.fog_base_height : 0.0f;
    // ECR-G07: the dynamic sky tints the fog's sun by the same transmittance as the direct light.
    const AtmosphereFrame& atm = settings.atmosphere;
    std::array<f32, 4> sun_tint{1.0f, 1.0f, 1.0f, atm.sky.cloud_base_m};
    if (atm.atmosphere && atm.dynamic_sky) {
        const auto light = atmosphere::direct_light(atm.sky, atm.sun_direction);
        sun_tint = {light.color_scale[0], light.color_scale[1], light.color_scale[2], atm.sky.cloud_base_m};
    }
    const bool cloud_shadow = atm.atmosphere && atm.clouds && atm.cloud_shadow.is_valid() &&
                              atm.cloud_shadow_params[3] > 0.0f;
    // Sky-lit fog: only with the dynamic sky's Sky-SH (otherwise the fixed ambient stays).
    const f32 requested_sky_ambient =
        std::isfinite(settings.volume.fog_sky_ambient) ? std::clamp(settings.volume.fog_sky_ambient, 0.0f, 16.0f) : 0.0f;
    const bool sky_lit = requested_sky_ambient > 0.0f && atm.atmosphere && atm.dynamic_sky && atm.sky_sh.is_valid();

    const FogConstants constants{
        .inv_view_proj = inputs.camera.inv_view_proj,
        .camera_pos = inputs.camera.position,
        .near_plane = inputs.camera.signed_near(near_z),
        .sun_direction = settings.sun_direction,
        .far_plane = far_z,
        .fog_density = std::max(settings.volume.fog_density, 0.0f),
        .fog_anisotropy = std::clamp(settings.volume.fog_anisotropy, -0.95f, 0.95f),
        .fog_max_distance = fog_max_dist,
        .sun_intensity = settings.sky.sun_intensity,
        .screen_width = impl.width,
        .screen_height = impl.height,
        .froxel_width = PostFxState::kFroxelWidth,
        .froxel_height = PostFxState::kFroxelHeight,
        .froxel_depth = PostFxState::kFroxelDepth,
        .has_shadow_cascades = inputs.shadow_cascades.is_valid() ? 1u : 0u,
        .time_seconds = settings.time_seconds,
        .frame_index = settings.frame_index,
        .csm_split_depths = {settings.csm_split_depths.x, settings.csm_split_depths.y,
                             settings.csm_split_depths.z, settings.csm_split_depths.w},
        .csm_light_view_proj = settings.csm_light_view_proj,
        .has_csm_matrices = settings.has_csm_matrices ? 1u : 0u,
        .fog_height_falloff = height_falloff,
        .fog_base_height = base_height,
        .fog_sky_ambient = sky_lit ? requested_sky_ambient : 0.0f,
        .sun_tint = sun_tint,
        .cloud_shadow = cloud_shadow ? atm.cloud_shadow_params : std::array<f32, 4>{},
        .fog_params2 = {settings.volume.fog_smooth_froxels ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f},
    };

    auto ubo = upload_ubo_struct(device, impl, constants);
    if (!ubo) {
        return std::unexpected(ubo.error());
    }
    auto local_fog_ubo = upload_ubo_struct(
        device, impl, pack_local_fog(settings.local_fog, inputs.camera.position, fog_max_dist));
    if (!local_fog_ubo) {
        return std::unexpected(local_fog_ubo.error());
    }

    const rhi::TextureHandle shadow_tex =
        inputs.shadow_cascades.is_valid() ? inputs.shadow_cascades : impl.fallback_shadow_array;
    const rhi::TextureHandle depth_tex =
        inputs.depth.is_valid() ? inputs.depth : impl.fallback_depth;

    // 1. Inject scattering & extinction into 3D froxel grid (Nearest sampler for D32_FLOAT safety).
    cmd_list.set_compute_pipeline(impl.fog_inject_pipe);
    cmd_list.set_uniform_buffer(0, 0, ubo->buffer, ubo->offset_bytes, PostFxState::kUboSlotStride);
    cmd_list.set_texture(0, 1, shadow_tex);
    cmd_list.set_sampler(0, 2, impl.nearest_clamp_sampler);
    cmd_list.set_storage_texture(0, 3, impl.froxel_scatter);
    cmd_list.set_texture(0, 4, cloud_shadow ? atm.cloud_shadow : impl.fallback_black_hdr);
    cmd_list.set_uniform_buffer(0, 5, local_fog_ubo->buffer, local_fog_ubo->offset_bytes,
                                PostFxState::kUboSlotStride);
    cmd_list.set_storage_buffer(0, 6, sky_lit ? atm.sky_sh : impl.fallback_sky_sh, 0, 12u * 16u);
    cmd_list.dispatch(div_ceil(PostFxState::kFroxelWidth, 8u),
                      div_ceil(PostFxState::kFroxelHeight, 8u),
                      PostFxState::kFroxelDepth,
                      "PostFx_VolumetricFogInject");

    // 2. Front-to-back Beer-Lambert integration along Z froxel slices.
    cmd_list.set_compute_pipeline(impl.fog_integrate_pipe);
    cmd_list.set_uniform_buffer(0, 0, ubo->buffer, ubo->offset_bytes, PostFxState::kUboSlotStride);
    cmd_list.set_texture(0, 1, impl.froxel_scatter);
    cmd_list.set_storage_texture(0, 2, impl.froxel_integrated);
    cmd_list.dispatch(div_ceil(PostFxState::kFroxelWidth, 8u),
                      div_ceil(PostFxState::kFroxelHeight, 8u),
                      1u,
                      "PostFx_VolumetricFogIntegrate");

    // 3. Trilinearly sample integrated froxel volume and composite onto HDR buffer.
    cmd_list.set_compute_pipeline(impl.fog_apply_pipe);
    cmd_list.set_uniform_buffer(0, 0, ubo->buffer, ubo->offset_bytes, PostFxState::kUboSlotStride);
    cmd_list.set_texture(0, 1, inputs.hdr_lit);
    cmd_list.set_texture(0, 2, depth_tex);
    cmd_list.set_texture(0, 3, impl.froxel_integrated);
    cmd_list.set_sampler(0, 4, impl.linear_clamp_sampler);
    cmd_list.set_storage_texture(0, 5, impl.hdr_work);
    cmd_list.dispatch(div_ceil(impl.width, 8u),
                      div_ceil(impl.height, 8u),
                      1u,
                      "PostFx_VolumetricFogApply");
    cmd_list.copy_texture(inputs.hdr_lit, impl.hdr_work);
    return {};
}

} // namespace yr::render::postfx_detail

#include "postfx_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>

#include <glm/glm.hpp>

namespace yr::render::postfx_detail {

namespace {

struct alignas(16) TaaConstants {
    u32 width = 1;
    u32 height = 1;
    f32 blend_factor = 0.9f;
    u32 has_history = 0;
    f32 jitter_x = 0.0f;
    f32 jitter_y = 0.0f;
    f32 history_width = 1.0f; ///< differs from width for one frame after a dynamic resolution change
    f32 history_height = 1.0f;
};
static_assert(sizeof(TaaConstants) == 32);

struct alignas(16) BloomConstants {
    u32 dst_width = 1;
    u32 dst_height = 1;
    f32 inv_src_width = 1.0f;
    f32 inv_src_height = 1.0f;
    f32 threshold = 1.0f;
    f32 knee = 0.5f;
    f32 filter_radius = 1.0f;
    f32 upsample_blend = 1.0f;
};
static_assert(sizeof(BloomConstants) == 32);

struct alignas(16) TonemapConstants {
    u32 width = 1;
    u32 height = 1;
    f32 exposure_scale = 1.0f;
    f32 bloom_intensity = 0.08f;
    f32 sharpness = 0.0f;
    f32 vignette_intensity = 0.0f;
    f32 chromatic_aberration = 0.0f;
    f32 contrast = 1.0f;
    f32 saturation = 1.0f;
    u32 auto_exposure_enabled = 0;
    u32 tonemap_look = 0; // 0 = Default, 1 = Punchy
    f32 lut_intensity = 1.0f;
    std::array<f32, 3> white_balance{1.0f, 1.0f, 1.0f};
    u32 lut_enabled = 0;
    std::array<f32, 2> sun_uv{0.5f, 0.5f};
    f32 flare_intensity = 0.0f;
    u32 flare_enabled = 0;
    f32 film_grain = 0.0f; ///< item 176: 0 = off
    u32 grain_frame = 0;   ///< animates the grain
    u32 debug_view = 0;    ///< item 195: 0 off, 1 value (L*), 2 saturation, 3 value zones
    f32 lens_blur_px = 0.0f; ///< Phase H-b: blur radius inside lens droplets (YR_LENS_DROPLETS only)
};
static_assert(sizeof(TonemapConstants) == 96);

constexpr u32 kLutWidth = 1024u;
constexpr u32 kLutHeight = 32u;

/// Sun position on screen for the lens flare; nullopt when behind the camera or off-screen.
[[nodiscard]] std::optional<std::array<f32, 2>> sun_screen_uv(const PostFxSettings& settings,
                                                              const PbrCameraData& camera) noexcept {
    Vec3 dir(settings.sun_direction[0], settings.sun_direction[1], settings.sun_direction[2]);
    if (!(glm::dot(dir, dir) > 1e-8f)) {
        return std::nullopt;
    }
    Mat4 vp(1.0f);
    std::memcpy(&vp, camera.view_proj.data(), sizeof(vp));
    const Vec4 clip = vp * Vec4(glm::normalize(dir), 0.0f); // point at infinity
    if (!(clip.w > 1e-6f)) {
        return std::nullopt;
    }
    const std::array<f32, 2> uv{clip.x / clip.w * 0.5f + 0.5f, 0.5f - clip.y / clip.w * 0.5f};
    if (!(uv[0] >= 0.0f && uv[0] <= 1.0f && uv[1] >= 0.0f && uv[1] <= 1.0f)) {
        return std::nullopt;
    }
    return uv;
}

// Energy-preserving upsample: each level lerps toward the coarser glow instead of summing,
// so 6 mips widen the halo without multiplying highlight energy.
constexpr f32 kBloomUpsampleBlend = 0.7f;

[[nodiscard]] f32 clamp_finite(f32 v, f32 lo, f32 hi, f32 fallback) noexcept {
    return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback;
}

} // namespace

Result<void> run_taa_pass(rhi::IRhiDevice& device,
                          rhi::IRhiCommandList& cmd_list,
                          PostFxState& impl,
                          const PostFxSettings& /*settings*/,
                          const PostFxInputs& inputs) {
    if (!inputs.hdr_lit.is_valid()) {
        return make_error(ErrorCode::InvalidArgument, "execute_taa requires a valid hdr_lit texture.");
    }

    const u32 write_idx = impl.taa_write_index;
    const u32 read_idx = 1u - write_idx;
    const bool carry = impl.taa_carry_pending && !impl.taa_has_history;

    const TaaConstants constants{
        .width = impl.width,
        .height = impl.height,
        .blend_factor = 0.9f,
        .has_history = impl.taa_has_history || carry ? 1u : 0u,
        .jitter_x = inputs.camera.jitter[0],
        .jitter_y = inputs.camera.jitter[1],
        .history_width = static_cast<f32>(carry ? impl.taa_carry_width : impl.width),
        .history_height = static_cast<f32>(carry ? impl.taa_carry_height : impl.height),
    };

    auto ubo = upload_ubo_struct(device, impl, constants);
    if (!ubo) {
        return std::unexpected(ubo.error());
    }

    const rhi::TextureHandle vel_tex =
        inputs.velocity.is_valid() ? inputs.velocity : impl.fallback_velocity;

    cmd_list.set_compute_pipeline(impl.taa_pipe);
    cmd_list.set_uniform_buffer(0, 0, ubo->buffer, ubo->offset_bytes, PostFxState::kUboSlotStride);
    cmd_list.set_texture(0, 1, inputs.hdr_lit);
    cmd_list.set_texture(0, 2, carry ? impl.taa_carry : impl.taa_history[read_idx]);
    cmd_list.set_texture(0, 3, vel_tex);
    cmd_list.set_sampler(0, 4, impl.linear_clamp_sampler);
    cmd_list.set_storage_texture(0, 5, impl.taa_history[write_idx]);
    cmd_list.set_texture(0, 6, inputs.depth.is_valid() ? inputs.depth : impl.fallback_depth);
    cmd_list.dispatch(div_ceil(impl.width, 8u), div_ceil(impl.height, 8u), 1u, "PostFx_TAA");

    impl.taa_last_output_index = write_idx;
    impl.taa_write_index = read_idx;
    impl.taa_has_history = true;
    impl.taa_carry_pending = false;
    return {};
}

Result<void> run_bloom_pass(rhi::IRhiDevice& device,
                            rhi::IRhiCommandList& cmd_list,
                            PostFxState& impl,
                            const PostFxSettings& settings,
                            const PostFxInputs& inputs) {
    if (!inputs.hdr_lit.is_valid()) {
        return make_error(ErrorCode::InvalidArgument,
                          "execute_bloom requires a valid hdr_lit texture.");
    }

    const rhi::TextureHandle src_hdr = hdr_chain_source(impl, settings, inputs, 2u);

    const f32 threshold = std::max(settings.volume.bloom_threshold, 0.0f);
    const f32 knee = std::max(threshold * 0.5f, 1e-4f);

    // 1. Luminance threshold prefilter into mip 0.
    {
        const u32 dst_w = impl.bloom_mip_widths[0];
        const u32 dst_h = impl.bloom_mip_heights[0];
        const BloomConstants constants{
            .dst_width = dst_w,
            .dst_height = dst_h,
            .inv_src_width = 1.0f / static_cast<f32>(impl.width),
            .inv_src_height = 1.0f / static_cast<f32>(impl.height),
            .threshold = threshold,
            .knee = knee,
            .filter_radius = 1.0f,
        };
        auto ubo = upload_ubo_struct(device, impl, constants);
        if (!ubo) {
            return std::unexpected(ubo.error());
        }

        cmd_list.set_compute_pipeline(impl.bloom_prefilter_pipe);
        cmd_list.set_uniform_buffer(0, 0, ubo->buffer, ubo->offset_bytes, PostFxState::kUboSlotStride);
        cmd_list.set_texture(0, 1, src_hdr);
        cmd_list.set_sampler(0, 2, impl.linear_clamp_sampler);
        cmd_list.set_storage_texture(0, 3, impl.bloom_down_mips[0]);
        cmd_list.dispatch(div_ceil(dst_w, 8u), div_ceil(dst_h, 8u), 1u, "PostFx_BloomPrefilter");
    }

    // 2. Dual-Kawase downsample chain across mip levels.
    for (u32 mip = 1u; mip < PostFxState::kBloomMipCount; ++mip) {
        const u32 dst_w = impl.bloom_mip_widths[mip];
        const u32 dst_h = impl.bloom_mip_heights[mip];
        const BloomConstants constants{
            .dst_width = dst_w,
            .dst_height = dst_h,
            .inv_src_width = 1.0f / static_cast<f32>(impl.bloom_mip_widths[mip - 1u]),
            .inv_src_height = 1.0f / static_cast<f32>(impl.bloom_mip_heights[mip - 1u]),
            .threshold = threshold,
            .knee = knee,
            .filter_radius = 1.0f,
        };
        auto ubo = upload_ubo_struct(device, impl, constants);
        if (!ubo) {
            return std::unexpected(ubo.error());
        }

        cmd_list.set_compute_pipeline(impl.bloom_downsample_pipe);
        cmd_list.set_uniform_buffer(0, 0, ubo->buffer, ubo->offset_bytes, PostFxState::kUboSlotStride);
        cmd_list.set_texture(0, 1, impl.bloom_down_mips[mip - 1u]);
        cmd_list.set_sampler(0, 2, impl.linear_clamp_sampler);
        cmd_list.set_storage_texture(0, 3, impl.bloom_down_mips[mip]);
        cmd_list.dispatch(div_ceil(dst_w, 8u), div_ceil(dst_h, 8u), 1u, "PostFx_BloomDown");
    }

    // 3. Dual-Kawase tent upsample & accumulate back to mip 0.
    for (u32 step = PostFxState::kBloomMipCount - 1u; step > 0u; --step) {
        const u32 dst_mip = step - 1u;
        const u32 dst_w = impl.bloom_mip_widths[dst_mip];
        const u32 dst_h = impl.bloom_mip_heights[dst_mip];
        const rhi::TextureHandle lower_src =
            (step == PostFxState::kBloomMipCount - 1u)
                ? impl.bloom_down_mips[step]
                : impl.bloom_up_mips[step];

        const BloomConstants constants{
            .dst_width = dst_w,
            .dst_height = dst_h,
            .inv_src_width = 1.0f / static_cast<f32>(impl.bloom_mip_widths[step]),
            .inv_src_height = 1.0f / static_cast<f32>(impl.bloom_mip_heights[step]),
            .threshold = threshold,
            .knee = knee,
            .filter_radius = 1.0f,
            .upsample_blend = kBloomUpsampleBlend,
        };
        auto ubo = upload_ubo_struct(device, impl, constants);
        if (!ubo) {
            return std::unexpected(ubo.error());
        }

        cmd_list.set_compute_pipeline(impl.bloom_upsample_pipe);
        cmd_list.set_uniform_buffer(0, 0, ubo->buffer, ubo->offset_bytes, PostFxState::kUboSlotStride);
        cmd_list.set_texture(0, 1, lower_src);
        cmd_list.set_sampler(0, 2, impl.linear_clamp_sampler);
        cmd_list.set_storage_texture(0, 3, impl.bloom_up_mips[dst_mip]);
        cmd_list.set_texture(0, 4, impl.bloom_down_mips[dst_mip]);
        cmd_list.dispatch(div_ceil(dst_w, 8u), div_ceil(dst_h, 8u), 1u, "PostFx_BloomUp");
    }

    impl.bloom_has_output = true;
    return {};
}

Result<void> run_tonemap_agx_pass(rhi::IRhiDevice& device,
                                  rhi::IRhiCommandList& cmd_list,
                                  PostFxState& impl,
                                  const PostFxSettings& settings,
                                  const PostFxInputs& inputs) {
    if (!inputs.hdr_lit.is_valid() || !inputs.out_ldr_lit.is_valid()) {
        return make_error(ErrorCode::InvalidArgument,
                          "execute_tonemap_agx requires valid hdr_lit and out_ldr_lit textures.");
    }

    const rhi::TextureHandle src_hdr = hdr_chain_source(impl, settings, inputs, 2u);

    const bool use_bloom = settings.volume.bloom_enabled && impl.bloom_has_output &&
                           impl.bloom_up_mips[0].is_valid();
    const rhi::TextureHandle bloom_tex =
        use_bloom ? impl.bloom_up_mips[0] : impl.fallback_black_hdr;

    if (settings.auto_exposure_enabled) {
        if (auto r = run_auto_exposure_pass(device, cmd_list, impl, settings, src_hdr); !r) {
            return r;
        }
    }

    auto lens = run_lens_droplets_pass(device, cmd_list, impl, settings);
    if (!lens) {
        return std::unexpected(lens.error());
    }

    const f32 safe_ev = clamp_finite(settings.volume.exposure_ev, -20.0f, 20.0f, 0.0f);
    const ecs::PostProcessVolume& vol = settings.volume;
    const bool use_lut = inputs.color_lut.is_valid() &&
                         device.texture_extent(inputs.color_lut) == UVec2(kLutWidth, kLutHeight);
    const f32 flare = clamp_finite(vol.lens_flare_intensity, 0.0f, 10.0f, 0.0f);
    const auto sun_uv = flare > 0.0f ? sun_screen_uv(settings, inputs.camera) : std::nullopt;
    const TonemapConstants constants{
        .width = impl.width,
        .height = impl.height,
        .exposure_scale = std::exp2(safe_ev),
        .bloom_intensity = use_bloom ? std::max(settings.volume.bloom_intensity, 0.0f) : 0.0f,
        .sharpness = clamp_finite(settings.sharpness, 0.0f, 1.0f, 0.0f),
        .vignette_intensity = clamp_finite(settings.vignette_intensity, 0.0f, 1.0f, 0.0f),
        .chromatic_aberration = clamp_finite(settings.chromatic_aberration, 0.0f, 0.05f, 0.0f),
        .contrast = clamp_finite(settings.contrast, 0.0f, 4.0f, 1.0f),
        .saturation = clamp_finite(settings.saturation, 0.0f, 4.0f, 1.0f),
        .auto_exposure_enabled = settings.auto_exposure_enabled ? 1u : 0u,
        .tonemap_look = settings.volume.tonemap_look == 1u ? 1u : 0u,
        .lut_intensity = clamp_finite(vol.lut_intensity, 0.0f, 1.0f, 1.0f),
        .white_balance = {clamp_finite(vol.white_balance[0], 0.0f, 4.0f, 1.0f),
                          clamp_finite(vol.white_balance[1], 0.0f, 4.0f, 1.0f),
                          clamp_finite(vol.white_balance[2], 0.0f, 4.0f, 1.0f)},
        .lut_enabled = use_lut ? 1u : 0u,
        .sun_uv = sun_uv.value_or(std::array<f32, 2>{0.5f, 0.5f}),
        .flare_intensity = flare,
        .flare_enabled = sun_uv.has_value() ? 1u : 0u,
        .film_grain = clamp_finite(vol.film_grain, 0.0f, 1.0f, 0.0f),
        .grain_frame = settings.frame_index,
        .debug_view = vol.debug_view <= 3u ? vol.debug_view : 0u,
        .lens_blur_px = *lens ? clamp_finite(settings.lens.blur, 0.0f, 4.0f, 1.0f) * static_cast<f32>(impl.height) / 360.0f : 0.0f,
    };

    auto ubo = upload_ubo_struct(device, impl, constants);
    if (!ubo) {
        return std::unexpected(ubo.error());
    }

    cmd_list.set_compute_pipeline(*lens ? impl.lens.tonemap_pipe : impl.tonemap_pipe);
    cmd_list.set_uniform_buffer(0, 0, ubo->buffer, ubo->offset_bytes, PostFxState::kUboSlotStride);
    cmd_list.set_texture(0, 1, src_hdr);
    cmd_list.set_texture(0, 2, bloom_tex);
    cmd_list.set_sampler(0, 3, impl.linear_clamp_sampler);
    cmd_list.set_storage_texture(0, 4, impl.ldr_work);
    cmd_list.set_texture(0, 5, impl.ae_exposure);
    cmd_list.set_texture(0, 6, inputs.depth.is_valid() ? inputs.depth : impl.fallback_depth);
    cmd_list.set_texture(0, 7, use_lut ? inputs.color_lut : impl.fallback_black_hdr);
    if (*lens) cmd_list.set_texture(0, 8, impl.lens.map);
    cmd_list.dispatch(div_ceil(impl.width, 8u), div_ceil(impl.height, 8u), 1u, "PostFx_TonemapAgX");
    cmd_list.copy_texture(inputs.out_ldr_lit, impl.ldr_work);
    return {};
}

} // namespace yr::render::postfx_detail

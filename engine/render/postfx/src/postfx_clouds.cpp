// ECR-G07 volumetric clouds: 1/4-resolution trace in 4x4 Bayer order + full-resolution temporal
// resolve (shaders/clouds/cloud_raymarch.slang). The 16-frame Bayer cycle matches the screenshot
// warm-up, so a capture after it holds one fresh trace per pixel. A resize, the first frame and a
// reference-mode switch drop the history.
#include "postfx_internal.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace yr::render::postfx_detail {

namespace {

/// 4x4 Bayer matrix: kBayer4[y * 4 + x] = frame slot of pixel (x, y).
constexpr std::array<u32, 16> kBayer4{0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
constexpr f32 kMaxMarchM = 40000.0f;

struct alignas(16) CloudTraceConstants {
    atmosphere::AtmosphereGpu atmo{};
    atmosphere::CloudGpu cloud{};
    std::array<f32, 16> inv_view_proj{};
    std::array<f32, 16> prev_view_proj{};
    std::array<f32, 4> camera_pos{};
    std::array<u32, 4> dims{};
    std::array<u32, 4> frame{};
    std::array<f32, 4> motion{};
};
static_assert(sizeof(CloudTraceConstants) == 352);

[[nodiscard]] Result<void> create_targets(rhi::IRhiDevice& device, CloudTargets& t, u32 width, u32 height, u32 divisor) {
    t.divisor = divisor;
    t.full_w = width;
    t.full_h = height;
    t.trace_w = div_ceil(width, divisor);
    t.trace_h = div_ceil(height, divisor);
    auto make = [&](rhi::TextureHandle& out, u32 w, u32 h, rhi::Format fmt, const char* name) -> Result<void> {
        auto r = device.create_texture({.width = w, .height = h, .format = fmt, .uav = true, .debug_name = name});
        if (!r) return std::unexpected(r.error());
        out = *r;
        return {};
    };
    if (auto r = make(t.trace, t.trace_w, t.trace_h, rhi::Format::RGBA16_FLOAT, "PostFxCloudTrace"); !r) return r;
    if (auto r = make(t.trace_dist, t.trace_w, t.trace_h, rhi::Format::R16_FLOAT, "PostFxCloudDist"); !r) return r;
    if (auto r = make(t.history[0], width, height, rhi::Format::RGBA16_FLOAT, "PostFxCloudHistory0"); !r) return r;
    return make(t.history[1], width, height, rhi::Format::RGBA16_FLOAT, "PostFxCloudHistory1");
}

[[nodiscard]] Result<void> compile_cloud_pipelines(rhi::IRhiDevice& device, PostFxState& s) {
    auto compiler = asset::create_slang_compiler();
    if (!compiler) return std::unexpected(compiler.error());
    using B = rhi::ResourceBindingDesc;
    using K = rhi::BindingKind;
    const auto tex = [](u32 b) { return B{.set = 0, .binding = b, .is_texture = true, .kind = K::TextureSrv}; };
    const auto uav = [](u32 b) { return B{.set = 0, .binding = b, .is_texture = true, .kind = K::TextureUav}; };
    const auto smp = [](u32 b) { return B{.set = 0, .binding = b, .kind = K::Sampler}; };
    const B cb{.set = 0, .binding = 0, .kind = K::ConstantBuffer};
    if (auto r = compile_compute_pipeline(device, **compiler, "shaders/clouds/cloud_raymarch.slang", "cs_cloud_trace",
                                          {cb, tex(1), tex(2), tex(3), tex(4), tex(5), tex(6), smp(7), smp(8), uav(9), uav(10)},
                                          "PostFxCloudTracePipe", s.cloud_trace_cs, s.cloud_trace_pipe, s.reversed_z);
        !r) {
        return r;
    }
    if (auto r = compile_compute_pipeline(device, **compiler, "shaders/clouds/cloud_raymarch.slang", "cs_cloud_resolve",
                                          {cb, tex(1), smp(8), tex(11), tex(12), tex(13), uav(14)},
                                          "PostFxCloudResolvePipe", s.cloud_resolve_cs, s.cloud_resolve_pipe, s.reversed_z);
        !r) {
        return r;
    }
    auto sampler = device.create_sampler({
        .address_u = rhi::AddressMode::Repeat,
        .address_v = rhi::AddressMode::Repeat,
        .address_w = rhi::AddressMode::Repeat,
        .debug_name = "PostFxLinearRepeatSampler",
    });
    if (!sampler) return std::unexpected(sampler.error());
    s.linear_repeat_sampler = *sampler;
    return {};
}

} // namespace

void destroy_cloud_targets(rhi::IRhiDevice& device, CloudTargets& t) {
    for (rhi::TextureHandle h : {t.trace, t.trace_dist, t.history[0], t.history[1]}) {
        if (h.is_valid()) device.destroy_texture(h);
    }
    t = {};
}

void destroy_cloud_pipelines(rhi::IRhiDevice& device, PostFxState& s) {
    for (rhi::ComputePipelineHandle p : {s.cloud_trace_pipe, s.cloud_resolve_pipe}) {
        if (p.is_valid()) device.destroy_compute_pipeline(p);
    }
    for (rhi::ShaderHandle h : {s.cloud_trace_cs, s.cloud_resolve_cs}) {
        if (h.is_valid()) device.destroy_shader(h);
    }
    if (s.linear_repeat_sampler.is_valid()) device.destroy_sampler(s.linear_repeat_sampler);
    s.cloud_trace_pipe = {};
    s.cloud_resolve_pipe = {};
    s.cloud_trace_cs = {};
    s.cloud_resolve_cs = {};
    s.linear_repeat_sampler = {};
}

Result<rhi::TextureHandle> run_cloud_pass(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list, PostFxState& s,
                                          const PostFxSettings& settings, const PostFxInputs& inputs) {
    const AtmosphereFrame& atm = settings.atmosphere;
    if (!atm.cloud_shape_noise.is_valid() || !atm.cloud_detail_noise.is_valid() || !atm.cloud_weather.is_valid() ||
        !atm.transmittance_lut.is_valid() || !atm.sky_view_lut.is_valid()) {
        return make_error(ErrorCode::InvalidArgument, "Cloud pass requires the PbrPipeline atmosphere frame textures.");
    }
    if (!s.cloud_trace_pipe.is_valid()) {
        if (auto r = compile_cloud_pipelines(device, s); !r) {
            destroy_cloud_pipelines(device, s);
            return std::unexpected(r.error());
        }
    }
    CloudTargets& t = s.clouds;
    const u32 divisor = settings.cloud_full_res_reference ? 1u : 4u;
    if (!t.history[0].is_valid() || t.full_w != s.width || t.full_h != s.height || t.divisor != divisor) {
        if (t.history[0].is_valid()) {
            device.wait_idle(); // reference-mode switch only (a resize already dropped the targets)
            destroy_cloud_targets(device, t);
        }
        if (auto r = create_targets(device, t, s.width, s.height, divisor); !r) {
            destroy_cloud_targets(device, t);
            return std::unexpected(r.error());
        }
    }

    // A frame without the cloud pass in between (frame_index jumped) leaves a stale history.
    const u32 frame_index = inputs.camera.frame_index;
    if (frame_index != 0u && frame_index != t.last_frame_index + 1u) {
        t.has_history = false;
    }
    t.last_frame_index = frame_index;

    const u32 slot = t.frame % 16u;
    u32 bayer_index = 0;
    for (u32 i = 0; i < 16u; ++i) {
        if (kBayer4[i] == slot) bayer_index = i;
    }
    const bool full = divisor == 1u;
    const f32 dx = atm.cloud_offset_m[0] - t.prev_offset[0];
    const f32 dz = atm.cloud_offset_m[1] - t.prev_offset[1];
    CloudTraceConstants c{
        .atmo = atmosphere::make_atmosphere_gpu(atm.sky, atm.sun_direction, inputs.camera.position[1]),
        .cloud = atmosphere::make_cloud_gpu(atm, inputs.camera.position[1]),
        .inv_view_proj = inputs.camera.inv_view_proj,
        .prev_view_proj = inputs.camera.prev_view_proj,
        .camera_pos = {inputs.camera.position[0], inputs.camera.position[1], inputs.camera.position[2], 0.0f},
        .dims = {t.trace_w, t.trace_h, t.full_w, t.full_h},
        .frame = {full ? 0u : bayer_index % 4u, full ? 0u : bayer_index / 4u, divisor, t.has_history ? 1u : 0u},
        .motion = {std::isfinite(dx) ? dx : 0.0f, std::isfinite(dz) ? dz : 0.0f, kMaxMarchM,
                   std::isfinite(settings.cloud_overcast) ? std::clamp(settings.cloud_overcast, 0.0f, 1.0f) : 0.0f},
    };
    auto ubo = upload_ubo_struct(device, s, c);
    if (!ubo) return std::unexpected(ubo.error());
    const rhi::TextureHandle depth = inputs.depth.is_valid() ? inputs.depth : s.fallback_depth;

    cmd_list.set_compute_pipeline(s.cloud_trace_pipe);
    cmd_list.set_uniform_buffer(0, 0, ubo->buffer, ubo->offset_bytes, PostFxState::kUboSlotStride);
    cmd_list.set_texture(0, 1, depth);
    cmd_list.set_texture(0, 2, atm.cloud_shape_noise);
    cmd_list.set_texture(0, 3, atm.cloud_detail_noise);
    cmd_list.set_texture(0, 4, atm.cloud_weather);
    cmd_list.set_texture(0, 5, atm.transmittance_lut);
    cmd_list.set_texture(0, 6, atm.sky_view_lut);
    cmd_list.set_sampler(0, 7, s.linear_repeat_sampler);
    cmd_list.set_sampler(0, 8, s.linear_clamp_sampler);
    cmd_list.set_storage_texture(0, 9, t.trace);
    cmd_list.set_storage_texture(0, 10, t.trace_dist);
    cmd_list.dispatch(div_ceil(t.trace_w, 8u), div_ceil(t.trace_h, 8u), 1u, "PostFx_CloudTrace");

    const rhi::TextureHandle out = t.history[t.write];
    cmd_list.set_compute_pipeline(s.cloud_resolve_pipe);
    cmd_list.set_uniform_buffer(0, 0, ubo->buffer, ubo->offset_bytes, PostFxState::kUboSlotStride);
    cmd_list.set_texture(0, 1, depth);
    cmd_list.set_sampler(0, 8, s.linear_clamp_sampler);
    cmd_list.set_texture(0, 11, t.trace);
    cmd_list.set_texture(0, 12, t.trace_dist);
    cmd_list.set_texture(0, 13, t.history[1u - t.write]);
    cmd_list.set_storage_texture(0, 14, out);
    cmd_list.dispatch(div_ceil(t.full_w, 8u), div_ceil(t.full_h, 8u), 1u, "PostFx_CloudResolve");

    t.write = 1u - t.write;
    t.frame += 1u;
    t.has_history = true;
    t.prev_offset = atm.cloud_offset_m;
    return out;
}

} // namespace yr::render::postfx_detail

#include "rt_gi_internal.hpp"

#include <algorithm>

namespace yr::render {

namespace {

constexpr u32 kPsoTemporal = 3;
constexpr u32 kPsoAtrous = 4;
constexpr u32 kPsoAtrousR16 = 5;
constexpr u32 kPsoComposite = 6;

// Shared by rt_denoise.slang (DenoiseConstants) and rt_composite.slang (CompositeConstants).
struct FilterConstantsGpu {
    std::array<f32, 16> inv_view_proj;
    std::array<f32, 4> camera_pos;
    u32 width;
    u32 height;
    u32 step_or_flags; // denoise: a-trous step; composite: flags
    u32 flags_or_pad;  // denoise: flags; composite: unused
    u32 gbuffer_width; // full-res G-Buffer extent (denoise; width/height = signal extent)
    u32 gbuffer_height;
    u32 pad0;
    u32 pad1;
};
static_assert(sizeof(FilterConstantsGpu) == 112);

Result<void> ensure_targets(RtGiPipeline::Impl& s, rhi::IRhiDevice& device, u32 w, u32 h) {
    if (s.scratch.is_valid() && s.denoise_width == w && s.denoise_height == h) {
        return {};
    }
    rt_destroy_denoise_targets(s, device);
    auto make = [&](const char* name) -> Result<rhi::TextureHandle> {
        return device.create_texture({.width = w,
                                      .height = h,
                                      .format = rhi::Format::RGBA16_FLOAT,
                                      .uav = true,
                                      .debug_name = name});
    };
    constexpr const char* kNames[3][2] = {{"rt_hist_shadows_a", "rt_hist_shadows_b"},
                                          {"rt_hist_refl_a", "rt_hist_refl_b"},
                                          {"rt_hist_gi_a", "rt_hist_gi_b"}};
    for (u32 i = 0; i < 3; ++i) {
        for (u32 j = 0; j < 2; ++j) {
            auto t = make(kNames[i][j]);
            if (!t) {
                return std::unexpected(t.error());
            }
            s.history[i].tex[j] = *t;
        }
    }
    auto scratch = make("rt_denoise_scratch");
    if (!scratch) {
        return std::unexpected(scratch.error());
    }
    s.scratch = *scratch;
    s.denoise_width = w;
    s.denoise_height = h;
    return {};
}

Result<void> dispatch_filter(RtGiPipeline::Impl& s, rhi::IRhiDevice& device,
                             rhi::IRhiCommandList& cmd, u32 pso, const FilterConstantsGpu& c,
                             const std::array<rhi::TextureHandle, 6>& srvs,
                             rhi::TextureHandle out, const char* name) {
    auto ubo = s.ubo_arena.upload(
        device, std::span<const u8>(reinterpret_cast<const u8*>(&c), sizeof(c)));
    if (!ubo) {
        return std::unexpected(ubo.error());
    }
    cmd.set_compute_pipeline(s.psos[pso]);
    cmd.set_uniform_buffer(0, 0, ubo->buffer, ubo->offset_bytes, ubo->size_bytes);
    for (u32 i = 0; i < 6; ++i) {
        cmd.set_texture(0, i + 1, srvs[i]);
    }
    cmd.set_storage_texture(0, 7, out, 0, 0);
    cmd.dispatch((c.width + 7u) / 8u, (c.height + 7u) / 8u, 1u, name);
    return {};
}

FilterConstantsGpu base_constants(const PbrCameraData& camera) {
    return FilterConstantsGpu{
        .inv_view_proj = camera.inv_view_proj,
        .camera_pos = {camera.position[0], camera.position[1], camera.position[2], 0.0f},
        .width = (std::max)(camera.width, 1u),
        .height = (std::max)(camera.height, 1u),
        .step_or_flags = 0,
        .flags_or_pad = 0,
        .gbuffer_width = (std::max)(camera.width, 1u),
        .gbuffer_height = (std::max)(camera.height, 1u),
        .pad0 = 0,
        .pad1 = 0,
    };
}

} // namespace

void rt_destroy_denoise_targets(RtGiPipeline::Impl& s, rhi::IRhiDevice& device) {
    const bool any = s.scratch.is_valid();
    if (any) {
        device.wait_idle(); // targets may still be referenced by frames in flight
    }
    for (auto& h : s.history) {
        for (auto& t : h.tex) {
            if (t.is_valid()) {
                device.destroy_texture(t);
            }
            t = {};
        }
        h.cur = 0;
        h.valid = false;
    }
    if (s.scratch.is_valid()) {
        device.destroy_texture(s.scratch);
    }
    s.scratch = {};
    s.denoise_width = 0;
    s.denoise_height = 0;
}

Result<void> rt_denoise_signal(RtGiPipeline::Impl& s, rhi::IRhiDevice& device,
                               rhi::IRhiCommandList& cmd, const PbrCameraData& camera,
                               u32 signal, const RtDenoiseInputs& in, rhi::TextureHandle target) {
    FilterConstantsGpu c = base_constants(camera);
    // History/scratch match the signal's extent (half-res when RtGiPipelineDesc::half_res_trace).
    const UVec2 ext = device.texture_extent(target);
    if (ext.x > 0u && ext.y > 0u) {
        c.width = (std::min)(ext.x, c.gbuffer_width);
        c.height = (std::min)(ext.y, c.gbuffer_height);
    }
    if (auto r = ensure_targets(s, device, c.width, c.height); !r) {
        return r;
    }
    auto& h = s.history[signal];
    const rhi::TextureHandle prev = h.tex[h.cur];
    const rhi::TextureHandle cur = h.tex[h.cur ^ 1u];
    const auto srvs = [&](rhi::TextureHandle input) {
        return std::array<rhi::TextureHandle, 6>{input,     prev,         in.depth,
                                                 in.normal, in.velocity, in.roughness_metallic};
    };

    // 1. Temporal accumulation; history weight 0 until this signal has a previous frame.
    c.flags_or_pad = h.valid ? 1u : 0u;
    if (auto r = dispatch_filter(s, device, cmd, kPsoTemporal, c, srvs(target), cur,
                                 "rt_denoise_temporal");
        !r) {
        return r;
    }
    h.cur ^= 1u;
    h.valid = true;

    // 2. Edge-aware a-trous iterations (step 1, 2, 4, 8), ping-ponging scratch/target so that
    //    the last one lands in the RDG target (history `cur` is never overwritten).
    u32 iters = (std::min)(s.desc.atrous_iterations, 4u);
    if (iters == 0u) {
        if (signal != 0u) { // rt_shadows target is R16 (format mismatch for copy_texture)
            cmd.copy_texture(target, cur);
            return {};
        }
        iters = 1u; // ponytail: shadows signal can't be copied (R16); runs one a-trous pass.
    }
    c.flags_or_pad = signal == 1u ? 2u : 0u;
    rhi::TextureHandle src = cur;
    for (u32 i = 0; i < iters; ++i) {
        const bool to_target = ((iters - 1u - i) & 1u) == 0u;
        const rhi::TextureHandle dst = to_target ? target : s.scratch;
        c.step_or_flags = 1u << i;
        const u32 pso = (to_target && signal == 0u) ? kPsoAtrousR16 : kPsoAtrous;
        if (auto r = dispatch_filter(s, device, cmd, pso, c, srvs(src), dst, "rt_denoise_atrous");
            !r) {
            return r;
        }
        src = dst;
    }
    return {};
}

Result<void> rt_composite(RtGiPipeline::Impl& s, rhi::IRhiDevice& device,
                          rhi::IRhiCommandList& cmd, const PbrCameraData& camera,
                          const RtCompositeInputs& in) {
    if (!in.depth.is_valid() || !in.normal.is_valid() || !in.roughness_metallic.is_valid() ||
        !in.albedo.is_valid() || !in.hdr_lit.is_valid()) {
        return make_error(ErrorCode::InvalidArgument,
                          "rt_composite needs depth/normal/roughness/albedo/hdr_lit.");
    }
    FilterConstantsGpu c = base_constants(camera);
    c.step_or_flags = (in.reflections.is_valid() ? 1u : 0u) | (in.gi.is_valid() ? 2u : 0u);
    // Disabled signals still need a bound SRV; the shader ignores them via flags.
    const std::array<rhi::TextureHandle, 6> srvs = {
        in.depth,
        in.normal,
        in.roughness_metallic,
        in.albedo,
        in.reflections.is_valid() ? in.reflections : in.albedo,
        in.gi.is_valid() ? in.gi : in.albedo,
    };
    if (rt_bind_environment(s, cmd)) {
        c.step_or_flags |= 4u;
    }
    return dispatch_filter(s, device, cmd, kPsoComposite, c, srvs, in.hdr_lit, "rt_composite");
}

} // namespace yr::render

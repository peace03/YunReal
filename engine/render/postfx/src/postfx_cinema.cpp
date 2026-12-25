// Cinematic PostFX stages between TAA and bloom: Bokeh depth of field (half-res near/far gather)
// and tile-max reconstruction motion blur. Both write their own targets; hdr_chain_source() picks
// the latest enabled stage for the passes that follow.
#include "postfx_internal.hpp"

#include <algorithm>
#include <cmath>
#include <span>
#include <string>

#include "yunreal/core/log.hpp"

namespace yr::render::postfx_detail {

namespace {

constexpr u32 kDofTileSize = 8u;  // half-res pixels (dof.slang kTileSize)
constexpr u32 kMbTileSize = 16u;  // full-res pixels (motion_blur.slang kTileSize)
/// Largest CoC radius and blur length as a fraction of the image height (resolution independent).
constexpr f32 kMaxCocRadiusFraction = 0.03f;
constexpr f32 kMaxBlurFraction = 0.04f;

struct alignas(16) DofConstants {
    u32 width = 1;
    u32 height = 1;
    u32 half_width = 1;
    u32 half_height = 1;
    u32 tile_width = 1;
    u32 tile_height = 1;
    f32 near_plane = 0.1f;
    f32 far_plane = 1000.0f;
    f32 focus_mm = 10000.0f;
    f32 focal_mm = 20.0f;
    f32 aperture_mm = 7.0f;
    f32 px_per_mm = 1.0f;
    f32 max_radius_px = 1.0f;
    f32 pad[3]{};
};
static_assert(sizeof(DofConstants) == 64);

struct alignas(16) MotionBlurConstants {
    std::array<f32, 16> inv_view_proj{};
    std::array<f32, 16> prev_view_proj{};
    u32 width = 1;
    u32 height = 1;
    u32 tile_width = 1;
    u32 tile_height = 1;
    f32 shutter_scale = 0.5f;
    f32 max_blur_px = 1.0f;
    u32 frame_index = 0;
    f32 near_plane = 0.1f;
    f32 far_plane = 1000.0f;
    f32 pad[3]{};
};
static_assert(sizeof(MotionBlurConstants) == 176);

[[nodiscard]] f32 finite_clamp(f32 v, f32 lo, f32 hi, f32 fallback) noexcept {
    return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback;
}

void destroy_tex(rhi::IRhiDevice& device, rhi::TextureHandle& h) {
    if (h.is_valid()) {
        device.destroy_texture(h);
        h = {};
    }
}

void destroy_pipe(rhi::IRhiDevice& device, rhi::ComputePipelineHandle& p, rhi::ShaderHandle& s) {
    if (p.is_valid()) {
        device.destroy_compute_pipeline(p);
        p = {};
    }
    if (s.is_valid()) {
        device.destroy_shader(s);
        s = {};
    }
}

} // namespace

rhi::TextureHandle hdr_chain_source(const PostFxState& state,
                                    const PostFxSettings& settings,
                                    const PostFxInputs& inputs,
                                    u32 upto) noexcept {
    if (upto >= 2u && settings.volume.motion_blur_enabled && state.cine.mb_has_output) {
        return state.cine.mb_out;
    }
    if (upto >= 1u && settings.volume.dof_enabled && state.cine.dof_has_output) {
        return state.cine.dof_out;
    }
    const bool use_taa = settings.volume.taa_enabled && state.taa_has_history &&
                         state.taa_history[state.taa_last_output_index].is_valid();
    return use_taa ? state.taa_history[state.taa_last_output_index] : inputs.hdr_lit;
}

namespace {

struct PipeJob {
    const char* path;
    const char* entry;
    std::vector<rhi::ResourceBindingDesc> bindings;
    const char* name;
    rhi::ShaderHandle& shader;
    rhi::ComputePipelineHandle& pipe;
};

Result<void> compile_jobs(rhi::IRhiDevice& device, PostFxState& state, std::span<PipeJob> jobs) {
    auto compiler = asset::create_slang_compiler();
    if (!compiler) {
        return std::unexpected(compiler.error());
    }
    for (PipeJob& j : jobs) {
        if (auto r = compile_compute_pipeline(device, **compiler, j.path, j.entry, std::move(j.bindings),
                                              j.name, j.shader, j.pipe, state.reversed_z);
            !r) {
            return r;
        }
    }
    return {};
}

} // namespace

// DoF/motion blur are off by default: their pipelines compile on first enabled frame, not at boot.
Result<void> compile_dof_pipelines(rhi::IRhiDevice& device, PostFxState& state) {
    using B = rhi::ResourceBindingDesc;
    using K = rhi::BindingKind;
    const B ubo{.set = 0, .binding = 0, .kind = K::ConstantBuffer};
    auto srv = [](u32 binding) { return B{.set = 0, .binding = binding, .is_texture = true, .kind = K::TextureSrv}; };
    auto uav = [](u32 binding) { return B{.set = 0, .binding = binding, .is_texture = true, .kind = K::TextureUav}; };
    const B sampler{.set = 0, .binding = 3, .kind = K::Sampler};
    CinemaPipelines& p = state.cine_pipes;
    const char* dof = "shaders/postfx/dof.slang";
    PipeJob jobs[] = {
        {dof, "cs_dof_prefilter", {ubo, srv(1), srv(2), uav(8)}, "PostFxDofPrefilterPipe",
         p.dof_prefilter_cs, p.dof_prefilter_pipe},
        {dof, "cs_dof_near_tile", {ubo, srv(4), uav(10)}, "PostFxDofNearTilePipe", p.dof_tile_cs,
         p.dof_tile_pipe},
        {dof, "cs_dof_gather", {ubo, srv(4), srv(5), uav(8), uav(9)}, "PostFxDofGatherPipe",
         p.dof_gather_cs, p.dof_gather_pipe},
        {dof, "cs_dof_composite", {ubo, srv(1), srv(2), sampler, srv(6), srv(7), uav(8)},
         "PostFxDofCompositePipe", p.dof_composite_cs, p.dof_composite_pipe},
    };
    return compile_jobs(device, state, jobs);
}

Result<void> compile_motion_blur_pipelines(rhi::IRhiDevice& device, PostFxState& state) {
    using B = rhi::ResourceBindingDesc;
    using K = rhi::BindingKind;
    const B ubo{.set = 0, .binding = 0, .kind = K::ConstantBuffer};
    auto srv = [](u32 binding) { return B{.set = 0, .binding = binding, .is_texture = true, .kind = K::TextureSrv}; };
    auto uav = [](u32 binding) { return B{.set = 0, .binding = binding, .is_texture = true, .kind = K::TextureUav}; };
    CinemaPipelines& p = state.cine_pipes;
    const char* mb = "shaders/postfx/motion_blur.slang";
    PipeJob jobs[] = {
        {mb, "cs_mb_tile_max", {ubo, srv(2), srv(3), uav(5)}, "PostFxMbTilePipe", p.mb_tile_cs,
         p.mb_tile_pipe},
        {mb, "cs_mb_neighbor_max", {ubo, srv(4), uav(5)}, "PostFxMbNeighborPipe", p.mb_neighbor_cs,
         p.mb_neighbor_pipe},
        {mb, "cs_mb_gather", {ubo, srv(1), srv(2), srv(3), srv(4), uav(6)}, "PostFxMbGatherPipe",
         p.mb_gather_cs, p.mb_gather_pipe},
    };
    return compile_jobs(device, state, jobs);
}

void destroy_dof_pipelines(rhi::IRhiDevice& device, PostFxState& state) {
    CinemaPipelines& p = state.cine_pipes;
    destroy_pipe(device, p.dof_prefilter_pipe, p.dof_prefilter_cs);
    destroy_pipe(device, p.dof_tile_pipe, p.dof_tile_cs);
    destroy_pipe(device, p.dof_gather_pipe, p.dof_gather_cs);
    destroy_pipe(device, p.dof_composite_pipe, p.dof_composite_cs);
}

void destroy_motion_blur_pipelines(rhi::IRhiDevice& device, PostFxState& state) {
    CinemaPipelines& p = state.cine_pipes;
    destroy_pipe(device, p.mb_tile_pipe, p.mb_tile_cs);
    destroy_pipe(device, p.mb_neighbor_pipe, p.mb_neighbor_cs);
    destroy_pipe(device, p.mb_gather_pipe, p.mb_gather_cs);
}

void destroy_cinema_pipelines(rhi::IRhiDevice& device, PostFxState& state) {
    destroy_dof_pipelines(device, state);
    destroy_motion_blur_pipelines(device, state);
    state.cine_pipes.dof_compile_failed = false;
    state.cine_pipes.mb_compile_failed = false;
}

Result<void> create_cinema_targets(rhi::IRhiDevice& device, CinemaTargets& t, u32 width, u32 height) {
    t.half_w = std::max(1u, (width + 1u) / 2u);
    t.half_h = std::max(1u, (height + 1u) / 2u);
    t.dof_tile_w = div_ceil(t.half_w, kDofTileSize);
    t.dof_tile_h = div_ceil(t.half_h, kDofTileSize);
    t.mb_tile_w = div_ceil(width, kMbTileSize);
    t.mb_tile_h = div_ceil(height, kMbTileSize);
    t.dof_has_output = false;
    t.mb_has_output = false;
    struct Target {
        rhi::TextureHandle& tex;
        u32 w;
        u32 h;
        rhi::Format format;
        const char* name;
    };
    const Target targets[] = {
        {t.dof_half, t.half_w, t.half_h, rhi::Format::RGBA16_FLOAT, "PostFxDofHalf"},
        {t.dof_tile, t.dof_tile_w, t.dof_tile_h, rhi::Format::R32_FLOAT, "PostFxDofNearTile"},
        {t.dof_far, t.half_w, t.half_h, rhi::Format::RGBA16_FLOAT, "PostFxDofFar"},
        {t.dof_near, t.half_w, t.half_h, rhi::Format::RGBA16_FLOAT, "PostFxDofNear"},
        {t.dof_out, width, height, rhi::Format::RGBA16_FLOAT, "PostFxDofOut"},
        {t.mb_tile, t.mb_tile_w, t.mb_tile_h, rhi::Format::RGBA16_FLOAT, "PostFxMbTileMax"},
        {t.mb_neighbor, t.mb_tile_w, t.mb_tile_h, rhi::Format::RGBA16_FLOAT, "PostFxMbNeighborMax"},
        {t.mb_out, width, height, rhi::Format::RGBA16_FLOAT, "PostFxMbOut"},
    };
    for (const Target& target : targets) {
        auto tex = device.create_texture({.width = target.w, .height = target.h, .format = target.format,
                                          .uav = true, .debug_name = target.name});
        if (!tex) {
            destroy_cinema_targets(device, t);
            return std::unexpected(tex.error());
        }
        target.tex = *tex;
    }
    return {};
}

void destroy_cinema_targets(rhi::IRhiDevice& device, CinemaTargets& t) {
    for (rhi::TextureHandle* h : {&t.dof_half, &t.dof_tile, &t.dof_far, &t.dof_near, &t.dof_out,
                                  &t.mb_tile, &t.mb_neighbor, &t.mb_out}) {
        destroy_tex(device, *h);
    }
    t.dof_has_output = false;
    t.mb_has_output = false;
}

Result<void> run_dof_pass(rhi::IRhiDevice& device,
                          rhi::IRhiCommandList& cmd,
                          PostFxState& state,
                          const PostFxSettings& settings,
                          const PostFxInputs& inputs) {
    CinemaTargets& t = state.cine;
    const ecs::PostProcessVolume& vol = settings.volume;
    t.dof_has_output = false;
    if (!vol.dof_enabled || !t.dof_out.is_valid()) {
        return {};
    }
    CinemaPipelines& cp = state.cine_pipes;
    if (cp.dof_compile_failed) {
        return {}; // compile failed once: DoF stays skipped, the frame renders without it
    }
    if (!cp.dof_composite_pipe.is_valid()) {
        auto r = cp.inject_dof_failure
                     ? Result<void>(make_error(ErrorCode::InvalidArgument, "injected DoF compile failure"))
                     : compile_dof_pipelines(device, state);
        if (!r) {
            destroy_dof_pipelines(device, state);
            cp.dof_compile_failed = true;
            log_warn("PostFx: DoF pipeline compile failed, DoF disabled: " + r.error().message);
            return {};
        }
    }
    const rhi::TextureHandle src = hdr_chain_source(state, settings, inputs, 0u);
    if (!src.is_valid()) {
        return make_error(ErrorCode::InvalidArgument, "execute_dof requires a valid hdr_lit texture.");
    }
    // Thin lens: focal length from the vertical FOV and sensor height (proj[1][1] = 1/tan(fov/2)).
    const f32 sensor_mm = finite_clamp(vol.sensor_height_mm, 1.0f, 100.0f, 24.0f);
    const f32 proj11 = std::abs(inputs.camera.proj[5]) > 1e-4f ? std::abs(inputs.camera.proj[5]) : 1.0f;
    const f32 focal_mm = 0.5f * sensor_mm * proj11;
    const f32 f_stop = finite_clamp(vol.aperture_f_stop, 0.5f, 64.0f, 2.8f);
    const DofConstants constants{
        .width = state.width,
        .height = state.height,
        .half_width = t.half_w,
        .half_height = t.half_h,
        .tile_width = t.dof_tile_w,
        .tile_height = t.dof_tile_h,
        .near_plane = inputs.camera.signed_near(std::max(inputs.camera.near_distance(), 1e-4f)),
        .far_plane = std::max(inputs.camera.far_plane, inputs.camera.near_distance() + 1e-3f),
        .focus_mm = std::max(finite_clamp(vol.focus_distance_m, 0.01f, 100000.0f, 10.0f) * 1000.0f,
                             focal_mm + 1.0f),
        .focal_mm = focal_mm,
        .aperture_mm = focal_mm / f_stop,
        .px_per_mm = static_cast<f32>(state.height) / sensor_mm,
        .max_radius_px = kMaxCocRadiusFraction * static_cast<f32>(state.height),
    };
    auto ubo = upload_ubo_struct(device, state, constants);
    if (!ubo) {
        return std::unexpected(ubo.error());
    }
    const rhi::TextureHandle depth = inputs.depth.is_valid() ? inputs.depth : state.fallback_depth;
    const CinemaPipelines& p = state.cine_pipes;
    auto bind_common = [&](rhi::ComputePipelineHandle pipe) {
        cmd.set_compute_pipeline(pipe);
        cmd.set_uniform_buffer(0, 0, ubo->buffer, ubo->offset_bytes, PostFxState::kUboSlotStride);
    };

    bind_common(p.dof_prefilter_pipe);
    cmd.set_texture(0, 1, src);
    cmd.set_texture(0, 2, depth);
    cmd.set_storage_texture(0, 8, t.dof_half);
    cmd.dispatch(div_ceil(t.half_w, 8u), div_ceil(t.half_h, 8u), 1u, "PostFx_DofPrefilter");

    bind_common(p.dof_tile_pipe);
    cmd.set_texture(0, 4, t.dof_half);
    cmd.set_storage_texture(0, 10, t.dof_tile);
    cmd.dispatch(div_ceil(t.dof_tile_w, 8u), div_ceil(t.dof_tile_h, 8u), 1u, "PostFx_DofNearTile");

    bind_common(p.dof_gather_pipe);
    cmd.set_texture(0, 4, t.dof_half);
    cmd.set_texture(0, 5, t.dof_tile);
    cmd.set_storage_texture(0, 8, t.dof_far);
    cmd.set_storage_texture(0, 9, t.dof_near);
    cmd.dispatch(div_ceil(t.half_w, 8u), div_ceil(t.half_h, 8u), 1u, "PostFx_DofGather");

    bind_common(p.dof_composite_pipe);
    cmd.set_texture(0, 1, src);
    cmd.set_texture(0, 2, depth);
    cmd.set_sampler(0, 3, state.linear_clamp_sampler);
    cmd.set_texture(0, 6, t.dof_far);
    cmd.set_texture(0, 7, t.dof_near);
    cmd.set_storage_texture(0, 8, t.dof_out);
    cmd.dispatch(div_ceil(state.width, 8u), div_ceil(state.height, 8u), 1u, "PostFx_DofComposite");

    t.dof_has_output = true;
    return {};
}

Result<void> run_motion_blur_pass(rhi::IRhiDevice& device,
                                  rhi::IRhiCommandList& cmd,
                                  PostFxState& state,
                                  const PostFxSettings& settings,
                                  const PostFxInputs& inputs) {
    CinemaTargets& t = state.cine;
    t.mb_has_output = false;
    const f32 shutter = finite_clamp(settings.volume.shutter_angle_deg, 0.0f, 360.0f, 0.0f);
    if (!settings.volume.motion_blur_enabled || shutter <= 0.0f || !t.mb_out.is_valid()) {
        return {}; // shutter 0 = no blur: the chain keeps its previous stage untouched
    }
    CinemaPipelines& cp = state.cine_pipes;
    if (cp.mb_compile_failed) {
        return {}; // compile failed once: motion blur stays skipped
    }
    if (!cp.mb_gather_pipe.is_valid()) {
        auto r = cp.inject_mb_failure
                     ? Result<void>(make_error(ErrorCode::InvalidArgument, "injected motion blur compile failure"))
                     : compile_motion_blur_pipelines(device, state);
        if (!r) {
            destroy_motion_blur_pipelines(device, state);
            cp.mb_compile_failed = true;
            log_warn("PostFx: motion blur pipeline compile failed, motion blur disabled: " + r.error().message);
            return {};
        }
    }
    const rhi::TextureHandle src = hdr_chain_source(state, settings, inputs, 1u);
    if (!src.is_valid()) {
        return make_error(ErrorCode::InvalidArgument,
                          "execute_motion_blur requires a valid hdr_lit texture.");
    }
    const MotionBlurConstants constants{
        .inv_view_proj = inputs.camera.inv_view_proj,
        .prev_view_proj = inputs.camera.prev_view_proj,
        .width = state.width,
        .height = state.height,
        .tile_width = t.mb_tile_w,
        .tile_height = t.mb_tile_h,
        .shutter_scale = shutter / 360.0f,
        .max_blur_px = kMaxBlurFraction * static_cast<f32>(state.height),
        .frame_index = settings.frame_index,
        .near_plane = inputs.camera.signed_near(std::max(inputs.camera.near_distance(), 1e-4f)),
        .far_plane = std::max(inputs.camera.far_plane, inputs.camera.near_distance() + 1e-3f),
    };
    auto ubo = upload_ubo_struct(device, state, constants);
    if (!ubo) {
        return std::unexpected(ubo.error());
    }
    const rhi::TextureHandle velocity = inputs.velocity.is_valid() ? inputs.velocity : state.fallback_velocity;
    const rhi::TextureHandle depth = inputs.depth.is_valid() ? inputs.depth : state.fallback_depth;
    const CinemaPipelines& p = state.cine_pipes;
    auto bind_common = [&](rhi::ComputePipelineHandle pipe) {
        cmd.set_compute_pipeline(pipe);
        cmd.set_uniform_buffer(0, 0, ubo->buffer, ubo->offset_bytes, PostFxState::kUboSlotStride);
    };

    bind_common(p.mb_tile_pipe);
    cmd.set_texture(0, 2, velocity);
    cmd.set_texture(0, 3, depth);
    cmd.set_storage_texture(0, 5, t.mb_tile);
    cmd.dispatch(div_ceil(t.mb_tile_w, 8u), div_ceil(t.mb_tile_h, 8u), 1u, "PostFx_MbTileMax");

    bind_common(p.mb_neighbor_pipe);
    cmd.set_texture(0, 4, t.mb_tile);
    cmd.set_storage_texture(0, 5, t.mb_neighbor);
    cmd.dispatch(div_ceil(t.mb_tile_w, 8u), div_ceil(t.mb_tile_h, 8u), 1u, "PostFx_MbNeighborMax");

    bind_common(p.mb_gather_pipe);
    cmd.set_texture(0, 1, src);
    cmd.set_texture(0, 2, velocity);
    cmd.set_texture(0, 3, depth);
    cmd.set_texture(0, 4, t.mb_neighbor);
    cmd.set_storage_texture(0, 6, t.mb_out);
    cmd.dispatch(div_ceil(state.width, 8u), div_ceil(state.height, 8u), 1u, "PostFx_MotionBlur");

    t.mb_has_output = true;
    return {};
}

} // namespace yr::render::postfx_detail

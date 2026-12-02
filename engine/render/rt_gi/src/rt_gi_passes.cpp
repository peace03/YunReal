#include "rt_gi_internal.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string_view>

namespace yr::render {

namespace {

struct RtConstantsGpu {
    std::array<f32, 16> inv_view_proj;
    std::array<f32, 4> camera_pos;
    std::array<f32, 4> sun_dir;
    std::array<f32, 4> sun_radiance;
    u32 width;
    u32 height;
    u32 gi_rays;
    u32 frame_seed;
    f32 max_dist;
    f32 sun_angular_radius;
    f32 max_radiance;
    u32 env_flags;
    u32 gbuffer_width;
    u32 gbuffer_height;
    u32 pad0;
    u32 pad1;
};
static_assert(sizeof(RtConstantsGpu) == 160);

// Same lux -> radiance scale as the deferred lighting pass, so traced bounce light and the
// composited result agree with direct lighting.
constexpr f32 kLuxToRadiance = 1.0f / 30000.0f;
constexpr f32 kNormalBias = 0.02f;

Result<void> register_or_update(RenderGraph& graph, const RdgPassDesc& desc, RdgPassCallback cb) {
    auto r = graph.set_pass_callback(desc.name, cb);
    if (r || r.error().code != ErrorCode::NotFound) {
        return r;
    }
    return graph.add_pass(desc, std::move(cb));
}

} // namespace

Result<void> RtGiPipeline::trace_passes(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd,
                                        const PbrCameraData& camera, const PbrLightData& lights,
                                        const RtGiInputs& in, const RtGiOutputs& out) {
    auto& s = *impl_;
    if (!s.stats.ray_query_supported) {
        return make_error(ErrorCode::UnsupportedFeature, "Ray query is not supported.");
    }
    if (!s.initialized || !s.tlas.is_valid() || !s.instance_slice.buffer.is_valid()) {
        return make_error(ErrorCode::InvalidArgument,
                          "trace_passes requires initialize and build_acceleration_structures.");
    }
    if (!in.depth.is_valid() || !in.normal.is_valid() || !in.roughness_metallic.is_valid()) {
        return make_error(ErrorCode::InvalidArgument, "RT passes need depth/normal/roughness inputs.");
    }

    const auto all_finite = [](const auto& v) {
        return std::all_of(v.begin(), v.end(), [](f32 x) { return std::isfinite(x); });
    };
    if (!all_finite(camera.inv_view_proj) || !all_finite(camera.position) ||
        !std::isfinite(lights.sun.intensity_lux) || !all_finite(lights.sun.color)) {
        return make_error(ErrorCode::InvalidArgument, "RT camera/light inputs must be finite.");
    }
    if (!std::isfinite(s.desc.max_ray_distance) || !(s.desc.max_ray_distance > 0.0f)) {
        return make_error(ErrorCode::InvalidArgument, "max_ray_distance must be finite and > 0.");
    }

    f32 dir[3] = {lights.sun_direction[0], lights.sun_direction[1], lights.sun_direction[2]};
    const f32 len = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
    if (!std::isfinite(len) || len < 1e-5f) {
        dir[0] = 0.4f;
        dir[1] = -0.8f;
        dir[2] = 0.3f;
    }
    const f32 sun_scale = lights.sun.intensity_lux * kLuxToRadiance;
    const u32 width = (std::max)(camera.width, 1u);
    const u32 height = (std::max)(camera.height, 1u);
    ++s.frame_counter;

    RtConstantsGpu constants{
        .inv_view_proj = camera.inv_view_proj,
        .camera_pos = {camera.position[0], camera.position[1], camera.position[2], 0.0f},
        .sun_dir = {dir[0], dir[1], dir[2], kNormalBias},
        .sun_radiance = {lights.sun.color[0] * sun_scale, lights.sun.color[1] * sun_scale,
                         lights.sun.color[2] * sun_scale, 0.0f},
        .width = width,
        .height = height,
        .gi_rays = (std::max)(s.desc.gi_rays_per_pixel, 1u),
        .frame_seed = s.frame_counter,
        .max_dist = s.desc.max_ray_distance,
        .sun_angular_radius = (std::clamp)(s.desc.sun_angular_radius, 0.0f, 0.5f),
        .max_radiance = (std::max)(s.desc.max_radiance, 1e-3f),
        .env_flags = (s.environment.env_cubemap.is_valid() &&
                      s.environment.irradiance_cubemap.is_valid())
                         ? 1u
                         : 0u,
        .gbuffer_width = width,
        .gbuffer_height = height,
        .pad0 = 0,
        .pad1 = 0,
    };

    struct PassJob {
        bool enabled;
        u32 pso;
        rhi::TextureHandle target;
        const char* name;
    };
    const PassJob jobs[3] = {
        {s.desc.enable_shadows, 0, out.shadows, "rt_shadows"},
        {s.desc.enable_reflections, 1, out.reflections, "rt_reflections"},
        {s.desc.enable_diffuse_gi, 2, out.gi_irradiance, "rt_diffuse_gi"},
    };
    for (const auto& job : jobs) {
        if (!job.enabled || !job.target.is_valid()) {
            continue;
        }
        // Trace at the output's extent (half-res RDG targets); 0 = unknown -> full res.
        const UVec2 ext = device.texture_extent(job.target);
        constants.width = ext.x > 0u ? (std::min)(ext.x, width) : width;
        constants.height = ext.y > 0u ? (std::min)(ext.y, height) : height;
        auto ubo = s.ubo_arena.upload(
            device, std::span<const u8>(reinterpret_cast<const u8*>(&constants), sizeof(constants)));
        if (!ubo) {
            return std::unexpected(ubo.error());
        }
        cmd.set_compute_pipeline(s.psos[job.pso]);
        cmd.set_uniform_buffer(0, 0, ubo->buffer, ubo->offset_bytes, ubo->size_bytes);
        cmd.set_texture(0, 1, in.depth);
        cmd.set_texture(0, 2, in.normal);
        cmd.set_texture(0, 3, in.roughness_metallic);
        cmd.set_sampler(0, 4, s.sampler);
        cmd.set_accel_struct(0, 5, s.tlas);
        cmd.set_storage_buffer(0, 6, s.instance_slice.buffer, s.instance_slice.offset_bytes,
                               s.instance_slice.size_bytes);
        cmd.set_storage_texture(0, 7, job.target, 0, 0);
        (void)rt_bind_environment(s, cmd); // same validity test as env_flags above
        cmd.dispatch((constants.width + 7u) / 8u, (constants.height + 7u) / 8u, 1u, job.name);
    }
    return {};
}

Result<void> RtGiPipeline::execute_all(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd,
                                       const PbrCameraData& camera, const PbrLightData& lights,
                                       std::span<const RtDrawItem> draws, const RtGiInputs& in,
                                       const RtGiOutputs& out) {
    if (auto r = build_acceleration_structures(device, cmd, draws); !r) {
        return r;
    }
    return trace_passes(device, cmd, camera, lights, in, out);
}

Result<void> RtGiPipeline::register_with_rdg(RenderGraph& graph, const PbrCameraData& camera,
                                             const PbrLightData& lights,
                                             std::span<const RtDrawItem> draws) {
    auto& s = *impl_;
    if (!s.stats.ray_query_supported) {
        return make_error(ErrorCode::UnsupportedFeature, "Ray query is not supported.");
    }
    if (!s.initialized) {
        return make_error(ErrorCode::InvalidArgument, "RtGiPipeline is not initialized.");
    }

    struct FrameState {
        PbrCameraData camera;
        PbrLightData lights;
        std::vector<RtDrawItem> draws;
    };
    auto state = std::make_shared<FrameState>();
    state->camera = camera;
    state->lights = lights;
    state->draws.assign(draws.begin(), draws.end());

    const f32 trace_scale = s.desc.half_res_trace ? 0.5f : 1.0f;
    const RdgResourceDesc resources[] = {
        {.name = "gbuffer_normal", .format = "RGBA16_FLOAT", .aov = "normal", .render_target = true},
        {.name = "gbuffer_roughness_metallic", .format = "RGBA8_UNORM", .aov = "roughness_metallic",
         .render_target = true},
        {.name = "depth", .format = "D32_FLOAT", .aov = "depth", .render_target = true},
        {.name = "rt_accel_token", .format = "R16_FLOAT", .fixed_width = 1u, .fixed_height = 1u,
         .uav = true},
        {.name = "rt_shadows", .format = "R16_FLOAT", .scale = trace_scale, .uav = true},
        {.name = "rt_reflections", .format = "RGBA16_FLOAT", .scale = trace_scale, .uav = true},
        {.name = "gi_irradiance", .format = "RGBA16_FLOAT", .scale = trace_scale, .uav = true},
        {.name = "gbuffer_velocity", .format = "RG16_FLOAT", .render_target = true},
        {.name = "gbuffer_albedo", .format = "RGBA8_UNORM", .aov = "albedo", .render_target = true},
        {.name = "hdr_lit", .format = "RGBA16_FLOAT", .aov = "hdr_lit", .render_target = true},
    };
    for (const auto& r : resources) {
        auto add = graph.add_resource(r);
        if (!add && add.error().code != ErrorCode::AlreadyExists) {
            return std::unexpected(add.error());
        }
    }

    auto make_cb = [this, state](const char* which) -> RdgPassCallback {
        return [this, state, which](rhi::IRhiCommandList& cmd,
                                    const RdgExecutionContext& ctx) -> Result<void> {
            if (!ctx.device) {
                return make_error(ErrorCode::InvalidArgument, "RDG execution context has null device.");
            }
            PbrCameraData cam = state->camera;
            if (ctx.width > 0u && ctx.height > 0u) {
                cam.width = ctx.width;
                cam.height = ctx.height;
            }
            const std::string_view w(which);
            if (w == "build") {
                return build_acceleration_structures(*ctx.device, cmd, state->draws);
            }
            if (w == "composite") {
                return rt_composite(
                    *impl_, *ctx.device, cmd, cam,
                    {.depth = ctx.texture("depth"),
                     .normal = ctx.texture("gbuffer_normal"),
                     .roughness_metallic = ctx.texture("gbuffer_roughness_metallic"),
                     .albedo = ctx.texture("gbuffer_albedo"),
                     .reflections = impl_->desc.enable_reflections ? ctx.texture("rt_reflections")
                                                                   : rhi::TextureHandle{},
                     .gi = impl_->desc.enable_diffuse_gi ? ctx.texture("gi_irradiance")
                                                         : rhi::TextureHandle{},
                     .hdr_lit = ctx.texture("hdr_lit")});
            }
            RtGiOutputs out;
            u32 signal = 0;
            rhi::TextureHandle target{};
            if (w == "shadows") {
                out.shadows = target = ctx.texture("rt_shadows");
            }
            if (w == "reflections") {
                out.reflections = target = ctx.texture("rt_reflections");
                signal = 1;
            }
            if (w == "gi") {
                out.gi_irradiance = target = ctx.texture("gi_irradiance");
                signal = 2;
            }
            const RtGiInputs in{.depth = ctx.texture("depth"),
                                .normal = ctx.texture("gbuffer_normal"),
                                .roughness_metallic = ctx.texture("gbuffer_roughness_metallic")};
            if (auto r = trace_passes(*ctx.device, cmd, cam, state->lights, in, out); !r) {
                return r;
            }
            const rhi::TextureHandle velocity = ctx.texture("gbuffer_velocity");
            if (!impl_->desc.enable_denoiser || !velocity.is_valid()) {
                return {};
            }
            return rt_denoise_signal(*impl_, *ctx.device, cmd, cam, signal,
                                     {.depth = in.depth,
                                      .normal = in.normal,
                                      .roughness_metallic = in.roughness_metallic,
                                      .velocity = velocity},
                                     target);
        };
    };

    if (auto r = register_or_update(
            graph,
            RdgPassDesc{.name = "rt_accel_build",
                        .type = RdgPassType::Compute,
                        .reads = {},
                        .writes = {"rt_accel_token"}},
            make_cb("build"));
        !r) {
        return r;
    }

    struct PassSpec {
        bool enabled;
        const char* name;
        const char* out;
        const char* which;
    };
    const PassSpec specs[] = {
        {s.desc.enable_shadows, "rt_shadows", "rt_shadows", "shadows"},
        {s.desc.enable_reflections, "rt_reflections", "rt_reflections", "reflections"},
        {s.desc.enable_diffuse_gi, "rt_diffuse_gi", "gi_irradiance", "gi"},
    };
    for (const auto& sp : specs) {
        if (!sp.enabled) {
            continue;
        }
        if (auto r = register_or_update(
                graph,
                RdgPassDesc{.name = sp.name,
                            .type = RdgPassType::Compute,
                            .shader = std::string("shaders/rt/") + sp.name + ".slang",
                            .reads = {"depth", "gbuffer_normal", "gbuffer_roughness_metallic",
                                      "gbuffer_velocity", "rt_accel_token"},
                            .writes = {sp.out}},
                make_cb(sp.which));
            !r) {
            return r;
        }
        if (auto r = graph.mark_output(sp.out); !r) {
            return r;
        }
    }

    if (!s.desc.enable_composite || (!s.desc.enable_reflections && !s.desc.enable_diffuse_gi)) {
        return {};
    }
    std::vector<std::string> composite_reads = {"depth", "gbuffer_normal",
                                                "gbuffer_roughness_metallic", "gbuffer_albedo",
                                                "hdr_lit"};
    if (s.desc.enable_reflections) {
        composite_reads.emplace_back("rt_reflections");
    }
    if (s.desc.enable_diffuse_gi) {
        composite_reads.emplace_back("gi_irradiance");
    }
    return register_or_update(graph,
                              RdgPassDesc{.name = "rt_composite",
                                          .type = RdgPassType::Compute,
                                          .shader = "shaders/rt/rt_composite.slang",
                                          .reads = std::move(composite_reads),
                                          .writes = {"hdr_lit"}},
                              make_cb("composite"));
}

Result<void> RtGiPipeline::register_with_rdg(RenderGraph&, const PbrCameraData&, const PbrLightData&,
                                             std::span<const PbrDrawItem>) {
    return make_error(ErrorCode::UnsupportedFeature,
                      "PbrDrawItem lacks vertex_count; use the RtDrawItem overload.");
}

} // namespace yr::render

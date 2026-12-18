#include "pbr_internal.hpp"

#include "yunreal/core/log.hpp"

#include <algorithm>
#include <array>
#include <memory>
#include <string>
#include <vector>

namespace yr::render {

namespace {

[[nodiscard]] Result<void> register_or_update_rdg_pass(RenderGraph& graph,
                                                       const RdgPassDesc& pass_desc,
                                                       RdgPassCallback callback) {
    auto set_res = graph.set_pass_callback(pass_desc.name, callback);
    if (set_res.has_value()) {
        return {};
    }
    if (set_res.error().code == ErrorCode::NotFound) {
        return graph.add_pass(pass_desc, std::move(callback));
    }
    return set_res;
}

} // namespace

Result<void> PbrPipeline::register_with_rdg(RenderGraph& graph,
                                            const PbrCameraData& camera,
                                            const PbrLightData& lights,
                                            std::span<const PbrDrawItem> draws) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument,
                          "PbrPipeline must be initialized before register_with_rdg.");
    }

    struct RdgFrameState {
        PbrCameraData camera;
        PbrLightData lights;
        std::vector<PbrDrawItem> draws;
        CsmCascadeData csm{};
        bool late_transparents = false;
    };
    auto state = std::make_shared<RdgFrameState>();
    state->camera = camera;
    state->lights = lights;
    state->draws.assign(draws.begin(), draws.end());
    state->late_transparents = impl_->late_transparents;

    const u32 shadow_res = impl_->desc.shadow_map_resolution;
    const std::array<RdgResourceDesc, 9> resources = {
        RdgResourceDesc{.name = "shadow_cascades",
                        .kind = RdgResourceKind::Texture2DArray,
                        .format = "D32_FLOAT",
                        .fixed_width = shadow_res,
                        .fixed_height = shadow_res,
                        .array_size = CsmCascadeData::kMaxCascades,
                        .render_target = true},
        RdgResourceDesc{.name = "gbuffer_albedo",
                        .kind = RdgResourceKind::Texture2D,
                        .format = "RGBA8_UNORM",
                        .aov = "albedo",
                        .render_target = true},
        RdgResourceDesc{.name = "gbuffer_normal",
                        .kind = RdgResourceKind::Texture2D,
                        .format = "RGBA16_FLOAT",
                        .aov = "normal",
                        .render_target = true},
        RdgResourceDesc{.name = "gbuffer_roughness_metallic",
                        .kind = RdgResourceKind::Texture2D,
                        .format = "RGBA8_UNORM",
                        .aov = "roughness_metallic",
                        .render_target = true},
        RdgResourceDesc{.name = "gbuffer_velocity",
                        .kind = RdgResourceKind::Texture2D,
                        .format = "RG16_FLOAT",
                        .render_target = true},
        RdgResourceDesc{.name = "gbuffer_emissive",
                        .kind = RdgResourceKind::Texture2D,
                        .format = "RGBA16_FLOAT",
                        .render_target = true},
        RdgResourceDesc{.name = "depth",
                        .kind = RdgResourceKind::Texture2D,
                        .format = "D32_FLOAT",
                        .aov = "depth",
                        .render_target = true},
        RdgResourceDesc{.name = "gtao",
                        .kind = RdgResourceKind::Texture2D,
                        .format = "R16_FLOAT",
                        .scale = 0.5f, // half-res AO, depth-aware upsample in deferred lighting
                        .uav = true},
        RdgResourceDesc{.name = "hdr_lit",
                        .kind = RdgResourceKind::Texture2D,
                        .format = "RGBA16_FLOAT",
                        .aov = "hdr_lit",
                        .render_target = true},
    };

    for (const auto& res_desc : resources) {
        auto add_res = graph.add_resource(res_desc);
        if (!add_res && add_res.error().code != ErrorCode::AlreadyExists) {
            return std::unexpected(add_res.error());
        }
    }
    // DirectionalLight.shadow_resolution (when set) wins over the graph's declared cascade size.
    if (lights.sun.shadow_resolution != 0u) {
        const u32 res = csm_resolution(lights, shadow_res);
        if (auto r = graph.set_resource_extent("shadow_cascades", res, res); !r) {
            return std::unexpected(r.error());
        }
    }

    if (auto r = register_or_update_rdg_pass(
            graph,
            RdgPassDesc{.name = "shadow_cascades",
                        .type = RdgPassType::Graphics,
                        .shader = "shaders/pbr/shadow_csm.slang",
                        .enabled = impl_->desc.enable_csm,
                        .reads = {},
                        .writes = {"shadow_cascades"}},
            [this, state](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
                if (!ctx.device) {
                    return make_error(ErrorCode::InvalidArgument, "RDG execution context has null device.");
                }
                state->csm.shadow_array_tex = ctx.texture("shadow_cascades");
                return render_shadow_cascades(*ctx.device, cmd, state->camera, state->lights, state->draws, state->csm);
            });
        !r) {
        return std::unexpected(r.error());
    }

    // Probed before registering: true when a loaded JSON graph already declares the G-Buffer pass.
    const bool gbuffer_from_json = graph.set_pass_callback("gbuffer", {}).has_value();
    if (auto r = register_or_update_rdg_pass(
            graph,
            RdgPassDesc{.name = "gbuffer",
                        .type = RdgPassType::Graphics,
                        .shader = "shaders/pbr/gbuffer.slang",
                        .reads = {},
                        .writes = {"gbuffer_albedo", "gbuffer_normal", "gbuffer_roughness_metallic", "gbuffer_velocity",
                                   "gbuffer_emissive", "depth"}},
            [this, state](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
                if (!ctx.device) {
                    return make_error(ErrorCode::InvalidArgument, "RDG execution context has null device.");
                }
                PbrCameraData cam = state->camera;
                if (ctx.width > 0u && ctx.height > 0u) {
                    cam.width = ctx.width;
                    cam.height = ctx.height;
                }
                const PbrGbufferTargets targets{
                    .albedo = ctx.texture("gbuffer_albedo"),
                    .normal = ctx.texture("gbuffer_normal"),
                    .roughness_metallic = ctx.texture("gbuffer_roughness_metallic"),
                    .velocity = ctx.texture("gbuffer_velocity"),
                    .depth = ctx.texture("depth"),
                    .emissive = ctx.texture("gbuffer_emissive"),
                };
                return render_gbuffer(*ctx.device, cmd, cam, state->draws, targets);
            });
        !r) {
        return std::unexpected(r.error());
    }

    // ECR-G09 decals between the G-Buffer and GTAO. A JSON graph (default_pbr declares it) keeps
    // its own order; a code-built graph gets it right here. A scene graph without "decals" would
    // append it after lighting, so it is skipped with a warning instead.
    {
        auto decal_cb = [this, state](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
            if (!ctx.device) {
                return make_error(ErrorCode::InvalidArgument, "RDG execution context has null device.");
            }
            PbrCameraData cam = state->camera;
            if (ctx.width > 0u && ctx.height > 0u) {
                cam.width = ctx.width;
                cam.height = ctx.height;
            }
            const PbrGbufferTargets targets{
                .albedo = ctx.texture("gbuffer_albedo"),
                .normal = ctx.texture("gbuffer_normal"),
                .roughness_metallic = ctx.texture("gbuffer_roughness_metallic"),
                .depth = ctx.texture("depth"),
            };
            return render_decals(*ctx.device, cmd, cam, targets);
        };
        auto set_res = graph.set_pass_callback("decals", decal_cb);
        if (!set_res && set_res.error().code != ErrorCode::NotFound) {
            return std::unexpected(set_res.error());
        }
        if (!set_res && !gbuffer_from_json) {
            if (auto r = graph.add_pass(RdgPassDesc{.name = "decals",
                                                    .type = RdgPassType::Graphics,
                                                    .shader = "shaders/pbr/decal.slang",
                                                    .reads = {"depth"},
                                                    .writes = {"gbuffer_albedo", "gbuffer_normal",
                                                               "gbuffer_roughness_metallic"}},
                                        std::move(decal_cb));
                !r) {
                return std::unexpected(r.error());
            }
        } else if (!set_res && !impl_->decals.list.empty() && !impl_->decals.warned_missing_pass) {
            log_warn("Render graph has no \"decals\" pass: deferred decals are not drawn.");
            impl_->decals.warned_missing_pass = true;
        }
    }

    if (auto r = register_or_update_rdg_pass(
            graph,
            RdgPassDesc{.name = "gtao",
                        .type = RdgPassType::Compute,
                        .shader = "shaders/pbr/gtao.slang",
                        .enabled = impl_->desc.enable_gtao,
                        .reads = {"depth", "gbuffer_normal"},
                        .writes = {"gtao"}},
            [this, state](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
                if (!ctx.device) {
                    return make_error(ErrorCode::InvalidArgument, "RDG execution context has null device.");
                }
                PbrCameraData cam = state->camera;
                if (ctx.width > 0u && ctx.height > 0u) {
                    cam.width = ctx.width;
                    cam.height = ctx.height;
                }
                return render_gtao(*ctx.device, cmd, cam, ctx.texture("depth"), ctx.texture("gbuffer_normal"), ctx.texture("gtao"));
            });
        !r) {
        return std::unexpected(r.error());
    }

    // G06 water "rt" reflection: the water pass (inside deferred_lighting) traces the frame's TLAS,
    // so it reads RtGiPipeline's rt_accel_token and rt_accel_build runs first.
    std::vector<std::string> lighting_reads = {"gbuffer_albedo", "gbuffer_normal", "gbuffer_roughness_metallic",
                                               "gbuffer_emissive", "depth", "gtao", "shadow_cascades"};
    const auto rt_body = [](const PbrWaterData& w) { return w.reflection_mode == WaterReflectionMode::Rt; };
    if (impl_->water.ray_scene && ((impl_->water.data.has_value() && rt_body(*impl_->water.data)) ||
                                   std::ranges::any_of(impl_->water.extra, rt_body))) {
        auto add_token = graph.add_resource({.name = "rt_accel_token", .format = "R16_FLOAT", .fixed_width = 1u,
                                             .fixed_height = 1u, .uav = true});
        if (!add_token && add_token.error().code != ErrorCode::AlreadyExists) {
            return std::unexpected(add_token.error());
        }
        lighting_reads.emplace_back("rt_accel_token");
    }

    // 2026 lighting: RtLightingPipeline's passes write the token before the deferred pass reads
    // their textures.
    if (!impl_->external_lighting.token.empty()) {
        lighting_reads.push_back(impl_->external_lighting.token);
    }

    if (auto r = register_or_update_rdg_pass(
            graph,
            RdgPassDesc{.name = "deferred_lighting",
                        .type = RdgPassType::Graphics,
                        .shader = "shaders/pbr/deferred_lighting.slang",
                        .reads = std::move(lighting_reads),
                        // The ocean (set_water) writes its surface depth so sky/fog/TAA keep it.
                        .writes = {"hdr_lit", "depth"}},
            [this, state](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
                if (!ctx.device) {
                    return make_error(ErrorCode::InvalidArgument, "RDG execution context has null device.");
                }
                PbrCameraData cam = state->camera;
                if (ctx.width > 0u && ctx.height > 0u) {
                    cam.width = ctx.width;
                    cam.height = ctx.height;
                }
                const PbrGbufferTargets gbuffer{
                    .albedo = ctx.texture("gbuffer_albedo"),
                    .normal = ctx.texture("gbuffer_normal"),
                    .roughness_metallic = ctx.texture("gbuffer_roughness_metallic"),
                    .velocity = ctx.texture("gbuffer_velocity"),
                    .depth = ctx.texture("depth"),
                    .gtao = ctx.texture("gtao"),
                    .emissive = ctx.texture("gbuffer_emissive"),
                };
                const rhi::TextureHandle hdr_lit = ctx.texture("hdr_lit");
                // ECR-G07: LUTs, cloud shadow and the dynamic IBL first (no-op without dynamic sky).
                if (auto atmo = render_atmosphere(*ctx.device, cmd, cam); !atmo) {
                    return atmo;
                }
                const IblResources ibl = current_ibl();
                if (auto lit = render_deferred_lighting(
                        *ctx.device, cmd, cam, state->lights, gbuffer, ibl, state->csm, hdr_lit);
                    !lit) {
                    return lit;
                }
                // Water + transparent forward run inside this pass (they read depth and rewrite
                // hdr_lit/depth, all declared), so they land right after the opaque lighting in
                // every graph. No water and no transparent draw = no copy, no draw.
                return render_transparent(*ctx.device, cmd, cam, state->lights, state->draws, ibl,
                                          gbuffer.depth, hdr_lit,
                                          // far 0 = no draw (all d >= 0): only the water stays here.
                                          {.far_sq = state->late_transparents ? 0.0f : std::numeric_limits<f32>::infinity()});
            });
        !r) {
        return std::unexpected(r.error());
    }

    return {};
}

} // namespace yr::render

#include "runtime_internal.hpp"
#include "runtime_lod.hpp"

#include "yunreal/core/heap_stats.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/core/profile.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/transform_math.hpp"

#include <array>
#include <limits>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <optional>
#include <string>
#include <system_error>
#include <unordered_map>
#include <vector>

namespace yr::runtime {

namespace {

[[nodiscard]] std::array<f32, 16> mat4_to_array(const Mat4& m) noexcept {
    std::array<f32, 16> out{};
    std::memcpy(out.data(), glm::value_ptr(m), sizeof(out));
    return out;
}

/// World AABB (min xyz, max xyz) of a local AABB placed by `model`.
[[nodiscard]] std::array<f32, 6> transform_bounds(const std::array<f32, 6>& local, const Mat4& model) noexcept {
    Vec3 lo(std::numeric_limits<f32>::max());
    Vec3 hi(std::numeric_limits<f32>::lowest());
    for (int c = 0; c < 8; ++c) {
        const Vec3 p(model * Vec4(local[(c & 1) ? 3 : 0], local[(c & 2) ? 4 : 1], local[(c & 4) ? 5 : 2], 1.0f));
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
    }
    return {lo.x, lo.y, lo.z, hi.x, hi.y, hi.z};
}

/// Box of every mesh instance of a model in entity space (sweep / radial masks of Phase I-4).
[[nodiscard]] std::array<f32, 6> model_bounds(const CachedGpuModel& model) noexcept {
    std::array<f32, 6> box{1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f};
    for (const CachedModelInstance& inst : model.instances) {
        Mat4 node(1.0f);
        std::memcpy(&node, inst.world.data(), sizeof(node));
        const auto b = transform_bounds(model.meshes[inst.mesh_index].local_bounds, node);
        for (usize a = 0; a < 3; ++a) {
            box[a] = (std::min)(box[a], b[a]);
            box[a + 3] = (std::max)(box[a + 3], b[a + 3]);
        }
    }
    return box;
}

/// Merges placements that share geometry range and material into one instanced PbrDrawItem, so
/// glTF nodes and entities reusing a mesh cost one draw call per (primitive, material).
/// `bounds` (World Partition streamed entities only, else nullopt) makes a draw cullable while
/// every instance merged into it has bounds; its world_bounds is their union.
class DrawBatcher {
public:
    explicit DrawBatcher(std::vector<render::PbrDrawItem>& draws) : draws_(draws) {}

    void add(rhi::BufferHandle vb, rhi::BufferHandle ib, u32 first_index, u32 index_count,
             const render::PbrMaterialData& material, const std::array<f32, 16>& model,
             const std::array<f32, 16>& prev_model, const std::optional<std::array<f32, 6>>& bounds,
             u64 instance_key) {
        const f32 seed = render::instance_variation_seed(instance_key);
        const u64 key = ((static_cast<u64>(vb.index) << 32u) | ib.index) ^
                        (((static_cast<u64>(first_index) << 32u) | index_count) *
                         0x9E3779B97F4A7C15ull);
        std::vector<usize>& bucket = lookup_[key];
        for (const usize i : bucket) {
            render::PbrDrawItem& d = draws_[i];
            if (d.vertex_buffer == vb && d.index_buffer == ib && d.first_index == first_index &&
                d.index_count == index_count && d.material == material) {
                d.instances.push_back({.model = model, .prev_model = prev_model, .variation_seed = seed});
                d.cullable = d.cullable && bounds.has_value();
                if (d.cullable) {
                    for (usize a = 0; a < 3; ++a) {
                        d.world_bounds[a] = (std::min)(d.world_bounds[a], (*bounds)[a]);
                        d.world_bounds[a + 3] = (std::max)(d.world_bounds[a + 3], (*bounds)[a + 3]);
                    }
                }
                return;
            }
        }
        bucket.push_back(draws_.size());
        draws_.push_back(render::PbrDrawItem{
            .vertex_buffer = vb,
            .index_buffer = ib,
            .index_count = index_count,
            .first_index = first_index,
            .material = material,
            .instances = {{.model = model, .prev_model = prev_model, .variation_seed = seed}},
            .world_bounds = bounds.value_or(std::array<f32, 6>{}),
            .cullable = bounds.has_value(),
        });
    }

private:
    std::vector<render::PbrDrawItem>& draws_;
    std::unordered_map<u64, std::vector<usize>> lookup_;
};

/// Records and submits one graph without waiting: the GPU runs it while the CPU moves on.
[[nodiscard]] Result<void> execute_graph_once(rhi::IRhiDevice& device, render::RenderGraph& graph,
                                              bool orthographic = false) {
    YR_PROFILE_SCOPE("record_submit_graph");
    auto cmd_res = device.create_command_list();
    if (!cmd_res) {
        return std::unexpected(cmd_res.error());
    }
    auto& cmd = *cmd_res.value();
    cmd.begin();
    cmd.set_orthographic(orthographic);
    if (auto r = graph.execute(device, cmd); !r) {
        return std::unexpected(r.error());
    }
    cmd.end();
    return device.submit_async(cmd);
}

} // namespace

#ifdef YR_RUNTIME_HAS_PHASE3
bool EngineRuntime::Impl::ensure_particles() {
    if (particles_initialized) {
        return true;
    }
    if (particles_failed || !config.enable_particles || !device) {
        return false;
    }
    if (auto r = gpu_particles.initialize(*device, {.max_particles = 4096,
                                                    .max_emitters = 32,
                                                    .output_resource = "hdr_lit",
                                                    .clear_output = false,
                                                    .depth_resource = "depth",
                                                    .reversed_z = true,
                                                    .insert_before = "taa"});
        !r) {
        particles_failed = true;
        log_warn("GPU particles unavailable, ParticleEmitter skipped: " + r.error().message);
        return false;
    }
    particles_initialized = true;
    return true;
}

bool EngineRuntime::Impl::ensure_vfx_effects() {
    if (vfx_effects.initialized()) {
        return true;
    }
    if (vfx_failed || !config.enable_particles || !device) {
        return false;
    }
    if (auto r = vfx_effects.initialize(*device); !r) {
        vfx_failed = true;
        log_warn("VFX effects unavailable, VfxEffect skipped: " + describe(r.error()));
        return false;
    }
    return true;
}

const render::VfxRecipe* EngineRuntime::Impl::vfx_recipe_for(const ecs::VfxEffect& fx, std::string& key) {
    // Keyed by the component's own strings (the cache is per scene), so frames never touch the
    // file system once a recipe was looked up.
    key = fx.recipe + "|" + fx.tier;
    auto it = vfx_recipes.find(key);
    if (it == vfx_recipes.end()) {
        const std::filesystem::path path = detail::resolve_scene_asset_path(active_scene_dir, fx.recipe);
        Result<render::VfxRecipe> recipe = path.empty()
            ? Result<render::VfxRecipe>(make_error(ErrorCode::NotFound, "VFX recipe not found.", fx.recipe))
            : render::load_vfx_recipe(path);
        if (recipe) {
            auto tier = render::parse_vfx_tier(fx.tier);
            recipe = tier ? render::apply_vfx_tier(*recipe, *tier) : Result<render::VfxRecipe>(std::unexpected(tier.error()));
        }
        if (!recipe) log_warn("VfxEffect '" + fx.recipe + "' skipped: " + describe(recipe.error()));
        it = vfx_recipes.emplace(key, recipe ? std::optional(std::move(*recipe)) : std::nullopt).first;
    }
    return it->second ? &*it->second : nullptr;
}
#endif

Result<RuntimeFrameStats> EngineRuntime::Impl::render_frame_internal(
    const std::vector<std::string>& extra_aov_outputs, bool exact_timings) {
    if (!device || !pbr_initialized || !postfx_initialized) {
        return make_error(ErrorCode::RhiError, "GPU rendering pipelines are not initialized.");
    }

    YR_PROFILE_SCOPE("render_frame");
    const auto cpu_start = std::chrono::steady_clock::now();
    // Phase B2 frame-pacing QA: heap allocations and pipeline creations of this frame.
    const core::HeapCounters heap_before = core::heap_counters();
    const rhi::PipelineCreateCounters pso_before = device->pipeline_create_counters();
    {
        YR_PROFILE_SCOPE("update_streaming");
        update_streaming(true); // ECR-G09: cells committed now are drawn this frame
    }
    const u64 uploads_before = model_upload_count;
    const u64 terrain_builds_before = terrain_build_count;
    const u64 foliage_builds_before = foliage_build_count;
    // Phase G4-c: below the output size on Low / Medium (upscaled after the graph).
    if (auto r = begin_frame_scaling(); !r) return std::unexpected(r.error());
    const u32 width = render_width;
    const u32 height = render_height;

    // 1. Collect camera, lights, atmosphere, and post-process volume from ECS.
    YR_PROFILE_ZONE(zone_collect_view, "collect_view_lights");
    // Item 181: this frame's weather (first enabled Weather; nullopt = none or settled clear, so every
    // consumer below keeps the authored values bit for bit).
    frame_weather = ecs::active_weather(world.raw());
    weather_frame_info = {};
    weather_frame_pending = false;
    // Item 208: narrative clues / hints, camera directors (write the camera Transform), telemetry.
    // No-op without narrative / camera / telemetry components.
    update_narrative();
    update_sequencer_frame(); // item 239: an active cutscene camera replaces the director's
    ecs::Transform cam_tr{.position = {0.0f, 1.5f, 5.0f}};
    ecs::Camera cam_cfg{};
    ecs::CameraOffset cam_offset{};
    bool found_camera = false;
    flecs::entity cam_entity;
    world.raw().each([&](flecs::entity e, const ecs::Transform& tr, const ecs::Camera& cam) {
        if (capture_camera != 0 ? e.id() == capture_camera : (!found_camera || cam.primary)) {
            cam_tr = tr;
            cam_cfg = cam;
            const ecs::CameraOffset* off = e.try_get<ecs::CameraOffset>();
            cam_offset = off != nullptr ? *off : ecs::CameraOffset{};
            found_camera = true;
            cam_entity = e;
        }
    });

    begin_style_frame();
    const bool ortho = ecs::is_orthographic(cam_cfg);
    if (ortho) cam_tr = resolve_ortho_camera(cam_cfg, cam_tr);

    render::PbrLightData lights{};
    Vec3 sun_to_sky = glm::normalize(Vec3(0.4f, 0.8f, 0.3f));
    world.raw().each([&](flecs::entity, const ecs::Transform& tr, const ecs::DirectionalLight& dl) {
        lights.sun = dl;
        const Mat4 rot = ecs::euler_yxz_deg_to_mat4(tr.rotation_euler_deg);
        const Vec3 fwd = glm::normalize(Vec3(rot * Vec4(0.0f, 0.0f, -1.0f, 0.0f)));
        lights.sun_direction = {fwd.x, fwd.y, fwd.z};
        sun_to_sky = -fwd;
    });
    if (frame_weather) {
        weather_frame_info.sun_scale = ecs::weather_sun_scale(*frame_weather);
        lights.sun.intensity_lux *= weather_frame_info.sun_scale; // overcast / fog
    }
    world.raw().each([&](flecs::entity e, const ecs::Transform& tr, const ecs::PointLight& pl) {
        ecs::PointLight lit = pl;
        if (pl.flicker > 0.0f && std::isfinite(pl.flicker)) {
            // Fire flicker: three incommensurate sines per light (phase from the entity id).
            const f32 ph = static_cast<f32>((e.id() * 2654435761ull) & 0xFFFFull) * (6.2831853f / 65536.0f);
            const f32 t = static_cast<f32>(sim_time_seconds);
            const f32 n = 0.5f + 0.5f * (0.5f * std::sin(t * 11.0f + ph) + 0.3f * std::sin(t * 23.7f + 2.1f * ph) +
                                         0.2f * std::sin(t * 41.3f + 3.7f * ph));
            lit.intensity_lumens *= 1.0f - std::clamp(pl.flicker, 0.0f, 1.0f) * n;
        }
        lights.point_lights.push_back(lit);
        lights.point_light_positions.push_back(tr.position);
    });

    render::PostFxSettings postfx_settings{};
    postfx_settings.sun_direction = {sun_to_sky.x, sun_to_sky.y, sun_to_sky.z};
    postfx_settings.time_seconds = sim_time_seconds;
    postfx_settings.adapt_time_seconds = adapt_time_seconds;
    postfx_settings.frame_index = static_cast<u32>(frame_index);
    postfx_settings.use_hdri_skybox = ibl.is_custom_hdri;
    world.raw().each([&](flecs::entity, const ecs::SkyAtmosphere& sky) { postfx_settings.sky = sky; });
    if (frame_weather) ecs::apply_weather(postfx_settings.sky, *frame_weather);
    postfx_settings.cloud_overcast = frame_weather ? ecs::weather_cloud_overcast(*frame_weather) : 0.0f;
    // Time of day: the sun position replaces the DirectionalLight rotation for every consumer.
    if (const auto to_sun = render::atmosphere::solar_direction(postfx_settings.sky)) {
        lights.sun_direction = {-(*to_sun)[0], -(*to_sun)[1], -(*to_sun)[2]};
        postfx_settings.sun_direction = *to_sun;
    }
    // ECR-G07 dynamic sky: the atmosphere tints the sun (or hands over to the moon at night) for
    // every consumer of lights.sun, and replaces the HDRI background.
    const ecs::SkyAtmosphere sky_sane = render::atmosphere::sanitize(postfx_settings.sky);
    const bool dynamic_sky = sky_sane.dynamic_sky;
    // Sky brightness apart from the exposure: visible sky (background, water mirror) and IBL light.
    struct {
        std::array<f32, 3> sky_radiance_scale;
        f32 ibl_intensity;
    } const sky_light{{sky_sane.sky_tint[0] * sky_sane.sky_intensity, sky_sane.sky_tint[1] * sky_sane.sky_intensity,
                       sky_sane.sky_tint[2] * sky_sane.sky_intensity},
                      sky_sane.ibl_intensity};
    if (dynamic_sky) {
        if (ibl.is_custom_hdri && !warned_dynamic_sky_hdri) {
            log_warn("SkyAtmosphere.dynamic_sky overrides environment_hdri (dynamic Sky-SH / IBL is used).");
            warned_dynamic_sky_hdri = true;
        }
        const auto light = render::atmosphere::direct_light(postfx_settings.sky, postfx_settings.sun_direction);
        for (usize i = 0; i < 3u; ++i) {
            lights.sun.color[i] *= light.color_scale[i];
        }
        lights.sun_direction = {-light.direction_to_light[0], -light.direction_to_light[1], -light.direction_to_light[2]};
        postfx_settings.use_hdri_skybox = false;
    }
    const std::array<f32, 3> real_sun_to_sky = postfx_settings.sun_direction;
    if (dynamic_sky) {
        postfx_settings.sun_direction = {-lights.sun_direction[0], -lights.sun_direction[1], -lights.sun_direction[2]};
    }
    world.raw().each([&](flecs::entity, const ecs::PostProcessVolume& vol) {
        postfx_settings.volume = vol;
        postfx_settings.aerial_perspective_strength = vol.aerial_perspective_strength;
        postfx_settings.contrast = vol.tonemap_contrast;
        postfx_settings.saturation = vol.tonemap_saturation;
        postfx_settings.auto_exposure_enabled = vol.auto_exposure_enabled;
        postfx_settings.min_ev = vol.min_ev;
        postfx_settings.max_ev = vol.max_ev;
        postfx_settings.adaptation_speed_up = vol.adaptation_speed_up;
        postfx_settings.adaptation_speed_down = vol.adaptation_speed_down;
        postfx_settings.vignette_intensity = vol.vignette_intensity;
        postfx_settings.chromatic_aberration = vol.chromatic_aberration;
    });
    // Phase K: shake, lens and comfort on this frame's copies (no-op without a rig, impulse or setting).
    update_camera_rig(cam_entity, cam_tr, cam_cfg, cam_offset, postfx_settings, static_cast<f32>(width) / static_cast<f32>(height));
    if (frame_weather) ecs::apply_weather(postfx_settings.volume, *frame_weather);
    weather_frame_info.fog_density = postfx_settings.volume.fog_density;
    if (!motion_blur_allowed) {
        postfx_settings.volume.motion_blur_enabled = false; // accessibility.motion_blur
    }
    apply_quality_preset(quality_preset, postfx_settings.volume, lights.sun);
    // Item 176 procedural surface finish (meshes) and rock detail (terrain cliffs); 0 = off.
    pbr_pipeline.set_surface_finish({.surface_detail = postfx_settings.volume.surface_detail,
                                     .rock_detail = postfx_settings.volume.rock_detail,
                                     .rock_detail_scale = postfx_settings.volume.rock_detail_scale,
                                     .rock_detail_fade_distance_m = postfx_settings.volume.rock_detail_fade_distance_m,
                                     .rock_detail_patchiness = postfx_settings.volume.rock_detail_patchiness});
    // Local fog volumes (the froxel inject pass keeps the nearest kMaxLocalFogVolumes).
    world.raw().each([&](flecs::entity e, const ecs::Transform& tr, const ecs::LocalFogVolume& fog) {
        if (fog.visible) {
            postfx_settings.local_fog.push_back({.volume = fog, .world = ecs::world_matrix(e, tr)});
        }
    });
    const rhi::TextureHandle color_lut = resolve_color_lut(postfx_settings.volume);

    // CameraOffset (head-bob / shake) is render-only, applied in camera space on top of Transform.
    const Mat4 cam_base_rot = ecs::euler_yxz_deg_to_mat4(cam_tr.rotation_euler_deg);
    const Vec3 cam_pos = Vec3(cam_tr.position[0], cam_tr.position[1], cam_tr.position[2]) +
                         Vec3(cam_base_rot * Vec4(cam_offset.position[0], cam_offset.position[1],
                                                  cam_offset.position[2], 0.0f));
    const Mat4 cam_rot = cam_base_rot * ecs::euler_yxz_deg_to_mat4(cam_offset.rotation_deg);
    const Vec3 cam_fwd = glm::normalize(Vec3(cam_rot * Vec4(0.0f, 0.0f, -1.0f, 0.0f)));
    const Vec3 cam_up = glm::normalize(Vec3(cam_rot * Vec4(0.0f, 1.0f, 0.0f, 0.0f)));
    const Mat4 view = glm::lookAtRH(cam_pos, cam_pos + cam_fwd, cam_up);
    update_lens_frame(postfx_settings, cam_pos, cam_fwd, view); // Phase H-b (no-op while off)
    // Reversed-Z (near 1, far 0): matches the reversed_z pipelines created in runtime_renderer.cpp.
    const Mat4 proj_unjittered = ecs::camera_projection(cam_cfg, static_cast<f32>(width) / static_cast<f32>(height));
    const f32 signed_near = ortho ? -cam_cfg.near_plane : cam_cfg.near_plane; // PbrCameraData::near_plane
    const f32 view_fov_deg = std::clamp(ecs::equivalent_fov_deg(cam_cfg), 1.0f, 170.0f);
    const Mat4 vp_unjittered = proj_unjittered * view;

    // 16-phase Halton(2,3) sub-pixel projection jitter for TAA (cancelled in gbuffer.slang velocity).
    auto halton = [](u32 idx, u32 base) -> f32 {
        f32 f = 1.0f;
        f32 r = 0.0f;
        while (idx > 0u) {
            f /= static_cast<f32>(base);
            r += f * static_cast<f32>(idx % base);
            idx /= base;
        }
        return r;
    };
    std::array<f32, 2> jitter{0.0f, 0.0f};
    Mat4 proj = proj_unjittered;
    if (postfx_settings.volume.taa_enabled) {
        const u32 phase = static_cast<u32>(frame_index % 16ull) + 1u;
        jitter[0] = halton(phase, 2u) - 0.5f;
        jitter[1] = halton(phase, 3u) - 0.5f;
        // perspective_reversed_z (GLM RH_ZO, near/far swapped) keeps proj[2][3] = -1, so ndc.x
        // shifts by -proj[2][0]; the jitter only touches x/y and is depth-convention agnostic.
        // Orthographic: clip.w = 1, so the same shift is a translation.
        const int column = ortho ? 3 : 2;
        const f32 sign = ortho ? -1.0f : 1.0f;
        proj[column][0] -= sign * (2.0f * jitter[0]) / static_cast<f32>(width);
        proj[column][1] += sign * (2.0f * jitter[1]) / static_cast<f32>(height);
    }
    const Mat4 vp = proj * view;

    const render::PbrCameraData camera{
        .view_proj = mat4_to_array(vp),
        .inv_view_proj = mat4_to_array(glm::inverse(vp)),
        .view = mat4_to_array(view),
        .proj = mat4_to_array(proj),
        .prev_view_proj = has_prev_view_proj ? prev_view_proj : mat4_to_array(vp_unjittered),
        .position = {cam_pos.x, cam_pos.y, cam_pos.z},
        .near_plane = signed_near,
        .far_plane = cam_cfg.far_plane,
        .width = width,
        .height = height,
        .jitter = jitter,
        .gtao_radius = postfx_settings.volume.gtao_radius,
        .gtao_intensity = postfx_settings.volume.gtao_intensity,
        .frame_index = static_cast<u32>(frame_index),
        .contact_shadows_enabled = postfx_settings.volume.contact_shadows_enabled,
        .contact_shadow_max_length_m = postfx_settings.volume.contact_shadow_max_length_m,
        .micro_shadow_intensity = postfx_settings.volume.micro_shadow_intensity,
        .ssr_sky_occlusion = postfx_settings.volume.ssr_sky_occlusion,
        .foliage_transmission = postfx_settings.volume.foliage_transmission,
        .gtao_min_radius_px = postfx_settings.volume.gtao_min_radius_px,
        .sky_radiance_scale = sky_light.sky_radiance_scale,
        .ibl_intensity = sky_light.ibl_intensity,
    };
    prev_view_proj = mat4_to_array(vp_unjittered);
    has_prev_view_proj = true;
    {
        f32 heading = glm::degrees(std::atan2(cam_fwd.x, -cam_fwd.z));
        heading = heading < 0.0f ? heading + 360.0f : heading;
        last_camera_view = CameraView{
            .view_proj = mat4_to_array(vp_unjittered),
            .position = {cam_pos.x, cam_pos.y, cam_pos.z},
            .heading_deg = heading >= 360.0f ? 0.0f : heading,
            .roll_deg = cam_tr.rotation_euler_deg[2] + cam_offset.rotation_deg[2],
            .valid = true,
        };
    }

    if (auto r = pbr_pipeline.set_atmosphere(*device, render::AtmosphereSettings{
                                                          .sky = postfx_settings.sky,
                                                          .sun_direction = real_sun_to_sky,
                                                          .camera_position = camera.position,
                                                          .time_seconds = sim_time_seconds,
                                                      });
        !r) {
        return std::unexpected(r.error());
    }
    postfx_settings.atmosphere = pbr_pipeline.atmosphere_frame();

    // Pass exact CSM cascade matrices to volumetric fog for aligned god rays.
    render::CsmCascadeData csm_for_fog{};
    render::PbrPipeline::compute_csm_cascades(camera, lights, render::PbrPipeline::csm_resolution(lights, 2048u), csm_for_fog);
    for (u32 c = 0; c < render::CsmCascadeData::kMaxCascades; ++c) {
        std::memcpy(&postfx_settings.csm_light_view_proj[c], csm_for_fog.light_view_proj[c].data(), sizeof(Mat4));
    }
    postfx_settings.csm_split_depths = Vec4(csm_for_fog.split_depths[0], csm_for_fog.split_depths[1],
                                            csm_for_fog.split_depths[2], csm_for_fog.split_depths[3]);
    postfx_settings.has_csm_matrices = lights.sun.cast_shadows;

#ifdef YR_RUNTIME_HAS_PHASE3
    update_rt_scene(postfx_settings.volume);
#endif
    zone_collect_view.end();
    // Item 195: diegetic screen textures exist before materials resolve "rtt://" paths.
    update_diegetic_screens();
    // 2. Collect draw items (PBR + optional RT-GI / Meshlets).
    YR_PROFILE_ZONE(zone_collect_draws, "collect_draws");
    std::vector<render::PbrDrawItem> draws;
    DrawBatcher batcher(draws);
#ifdef YR_RUNTIME_HAS_PHASE3
    std::vector<render::RtDrawItem> rt_draws;
    const bool software_rt = software_rt_active();
    std::vector<render::SoftRayInstance> soft_draws;
    std::vector<render::MeshletSourceMesh> meshlet_sources;
    u32 mesh_id_counter = 1;
#endif
    std::optional<Error> mesh_err;
    std::array<u32, asset::kMeshLodCount> mesh_lod_instances{};
    // Screen size shrinks with a wider FOV: automatic LOD distances scale with it (1 at 60 deg).
    const f32 lod_fov_scale = std::tan(glm::radians(30.0f)) /
                              std::tan(glm::radians(view_fov_deg) * 0.5f);
    detail::advance_material_cache_frame();
    // Every texture slot of every drawn part asks for its handle; the cache key below allocates, so
    // repeats within this frame are answered from the native path (no copy on a hit).
    std::array<std::unordered_map<std::filesystem::path::string_type, rhi::TextureHandle>, 4> frame_textures;
    const detail::MaterialTextureLoaderScope material_textures(
        [this, &frame_textures](const std::filesystem::path& path, bool srgb, bool cutout) {
            auto& memo = frame_textures[(srgb ? 2u : 0u) + (cutout ? 1u : 0u)];
            if (const auto it = memo.find(path.native()); it != memo.end()) {
                return it->second;
            }
            // Item 195 diegetic screen: test the native string in place (this runs for every texture
            // slot of every draw, so no per-call UTF-8 copy).
            using Ch = std::filesystem::path::value_type;
            static constexpr Ch kRtt[] = {'r', 't', 't', ':', '/', '/'};
            if (std::basic_string_view<Ch>(path.native()).starts_with(std::basic_string_view<Ch>(kRtt, 6))) {
                const std::string p = detail::path_to_utf8(path);
                return rtt_texture(std::string_view(p).substr(6));
            }
            const rhi::TextureHandle handle = get_or_upload_texture(path, srgb, nullptr, 0, cutout);
            memo.emplace(path.native(), handle);
            return handle;
        });
    // Phase I-4 screen effects of this frame, and whether fluid bakes must finish first.
    fx_wait = exact_timings;
    if (auto r = begin_fx_frame(vp_unjittered, proj_unjittered[1][1], signed_near, cam_cfg.far_plane, fx_wait); !r) {
        return std::unexpected(r.error());
    }
    // Item 205: forensic timeline keyframe / scrub pose for this render (no-op without forensic
    // components); scrub overrides are restored when the frame leaves this function.
    begin_forensics_frame();
    struct ForensicsFrameEnd {
        EngineRuntime::Impl* self;
        ~ForensicsFrameEnd() { self->end_forensics_frame(); }
    } forensics_frame_end{this};
    world.raw().each([&](flecs::entity e, const ecs::Transform& tr, const ecs::MeshRenderer& mr) {
        if (mesh_err.has_value() || !mr.visible) {
            return;
        }
        auto model_res = get_or_upload_model(mr.mesh);
        if (!model_res) {
            mesh_err = model_res.error();
            return;
        }
        const CachedGpuModel* model = *model_res;
        const Mat4 entity_world = ecs::world_matrix(e, tr);
        const u64 eid = static_cast<u64>(e.id());

        render::PbrMaterialData mat{};
        detail::apply_material_file(active_scene_dir, mr.material, mat);
        // Render-only rim highlight (ctx.setHighlight): distinct material, so DrawBatcher keeps
        // highlighted instances in their own batch while other instances of the mesh are untouched.
        std::array<f32, 4> highlight{0.0f, 0.0f, 0.0f, 0.0f};
        if (e.has<ecs::Highlight>()) {
            const ecs::Highlight& h = e.get<ecs::Highlight>();
            highlight = {h.color[0], h.color[1], h.color[2], h.intensity};
        }
        mat.highlight = highlight;
        // A1: only World Partition streamed entities (cells, HLOD proxies) are culled per pass, so
        // scenes without streaming record exactly the draws they did before.
        const bool streamed = config.cull_streamed_draws && e.has<ecs::StreamedCell>();
        SurfaceFxDraw fx; // Phase I-4: empty without an enabled SurfaceFx
        if (e.has<ecs::SurfaceFx>() || e.has<ecs::CameraFade>()) {
            fx = surface_fx_for(e, entity_world, model_bounds(*model), cam_pos, fx_wait);
            mat.fx = fx.surface;
        }
        // The object itself (unless fully dissolved) and its cloak / see-through draws.
        const auto add_draw = [&](const CachedGpuMesh& m, const asset::LodRange& range, const render::PbrMaterialData& material,
                                  const std::array<f32, 16>& model_m, const std::array<f32, 16>& prev_m,
                                  const std::optional<std::array<f32, 6>>& cull, u64 motion_key) {
            if (!fx.hidden) batcher.add(m.vb, m.ib, range.first_index, range.index_count, material, model_m, prev_m, cull, motion_key);
            for (const auto& extra : {fx.cloak, fx.see_through}) {
                if (!extra) continue;
                render::PbrMaterialData overlay = material;
                overlay.transparent = true;
                overlay.alpha_cutoff = 0.0f;
                overlay.fx = extra;
                batcher.add(m.vb, m.ib, range.first_index, range.index_count, overlay, model_m, prev_m, cull, motion_key);
            }
        };

        u32 part_keys_matched = 0; // ECR-G15: bit per part_materials entry that named a part
        for (usize inst_i = 0; inst_i < model->instances.size(); ++inst_i) {
            const CachedModelInstance& inst = model->instances[inst_i];
            const CachedGpuMesh* cached = &model->meshes[inst.mesh_index];
            if (!cached->vb.is_valid() || !cached->ib.is_valid()) {
                continue;
            }
            Mat4 node_world(1.0f);
            std::memcpy(&node_world, inst.world.data(), sizeof(node_world)); // column-major
            const Mat4 placement = entity_world * node_world;
            const auto model_arr = mat4_to_array(placement);
            const auto bounds = streamed ? std::optional(transform_bounds(cached->local_bounds, placement))
                                         : std::nullopt;
            // Previous-frame matrices are keyed per (entity, instance) for motion vectors.
            const u64 motion_key = eid ^ (static_cast<u64>(inst_i) * 0x9E3779B97F4A7C15ull);
            const auto prev_it = prev_model_matrices.find(motion_key);
            const auto prev_arr =
                (prev_it != prev_model_matrices.end()) ? prev_it->second : model_arr;
            prev_model_matrices[motion_key] = model_arr;

            // One level per instance: the CSM and G-Buffer passes share these draws, so shadows
            // always match the visible geometry.
            u32 lod = 0;
            if (mr.lod_enabled && !cached->lods.empty()) {
                const auto& b = cached->local_bounds;
                const Vec3 center(placement * Vec4((b[0] + b[3]) * 0.5f, (b[1] + b[4]) * 0.5f,
                                                   (b[2] + b[5]) * 0.5f, 1.0f));
                const f32 scale = (std::max)({glm::length(Vec3(placement[0])), glm::length(Vec3(placement[1])),
                                              glm::length(Vec3(placement[2]))});
                const f32 radius = 0.5f * glm::length(Vec3(b[3] - b[0], b[4] - b[1], b[5] - b[2])) * scale;
                const f32 auto_unit = radius * lod_fov_scale;
                const f32 lod1 = mr.lod1_distance > 0.0f ? mr.lod1_distance : auto_unit * detail::kAutoLod1Radii;
                const f32 lod2 = (std::max)(lod1, mr.lod2_distance > 0.0f ? mr.lod2_distance
                                                                          : auto_unit * detail::kAutoLod2Radii);
                // Another capture camera neither reads nor disturbs the live view's history.
                std::optional<u32> previous;
                if (const auto it = lod_levels.find(motion_key); capture_camera == 0 && it != lod_levels.end()) {
                    previous = it->second;
                }
                lod = detail::select_mesh_lod(glm::distance(cam_pos, center), lod1, lod2, previous);
                if (capture_camera == 0) {
                    lod_levels[motion_key] = static_cast<u8>(lod);
                }
            }
            ++mesh_lod_instances[lod];

            if (cached->parts.empty()) {
                const asset::LodRange range =
                    cached->lods.empty()
                        ? asset::LodRange{.index_count = static_cast<u32>(cached->cpu_mesh.indices.size())}
                        : cached->lods.front()[lod];
                add_draw(*cached, range, mat, model_arr, prev_arr, bounds, motion_key);
            }
            // glTF primitives: one batch each per material. A .yun.mat.json on the
            // MeshRenderer still overrides the factors it specifies.
            for (usize part_i = 0; part_i < cached->parts.size(); ++part_i) {
                const CachedMeshPart& part = cached->parts[part_i];
                const asset::LodRange range =
                    part_i < cached->lods.size()
                        ? cached->lods[part_i][lod]
                        : asset::LodRange{.first_index = part.first_index, .index_count = part.index_count};
                render::PbrMaterialData part_mat = part.material;
                if (!mr.material.empty()) {
                    detail::apply_material_file(active_scene_dir, mr.material, part_mat);
                }
                // ECR-G15: per-part .yun.mat.json after the whole-mesh one (none = unchanged).
                const usize n_overrides = (std::min)(mr.part_materials.size(), usize{16});
                for (usize oi = 0; oi < n_overrides; ++oi) {
                    const ecs::FoliagePartMaterial& o = mr.part_materials[oi];
                    if (!o.material.empty() &&
                        detail::part_material_matches(o, {.material = part.material_name, .mesh = cached->cpu_mesh.name},
                                                      part_i)) {
                        detail::apply_material_file(active_scene_dir, o.material, part_mat);
                        part_keys_matched |= 1u << oi;
                    }
                }
                part_mat.highlight = highlight;
                part_mat.fx = fx.surface;
                add_draw(*cached, range, part_mat, model_arr, prev_arr, bounds, motion_key);
            }
#ifdef YR_RUNTIME_HAS_PHASE3
            if (fx.hidden) continue; // gone for reflections and GI too
            if (rt_gi_initialized) {
                rt_draws.push_back(render::RtDrawItem{
                    .vertex_buffer = cached->vb,
                    .index_buffer = cached->ib,
                    .vertex_count = static_cast<u32>(cached->cpu_mesh.vertices.size()),
                    .vertex_stride_bytes = sizeof(asset::Vertex),
                    .index_count = static_cast<u32>(cached->cpu_mesh.indices.size()),
                    .model_matrix = model_arr,
                    .base_color = mat.base_color_factor,
                    .emissive = mat.emissive_factor,
                    .roughness = mat.roughness_factor,
                    .metallic = mat.metallic_factor,
                });
            }
            if (software_rt) {
                soft_draws.push_back(render::SoftRayInstance{
                    .mesh_key = (u64{cached->vb.index} << 32u) | cached->vb.generation,
                    .mesh = &cached->cpu_mesh,
                    .model_matrix = model_arr,
                    .base_color = {mat.base_color_factor[0], mat.base_color_factor[1], mat.base_color_factor[2]},
                    .emissive = mat.emissive_factor,
                    .roughness = mat.roughness_factor,
                    .metallic = mat.metallic_factor,
                });
            }
            if (meshlet_initialized) {
                meshlet_sources.push_back(render::MeshletSourceMesh{
                    .vertices = cached->cpu_mesh.vertices,
                    .indices = cached->cpu_mesh.indices,
                    .model_matrix = model_arr,
                    .mesh_id = mesh_id_counter++,
                });
            }
#endif
        }
        if (!mr.part_materials.empty() && !model->fallback) {
            const usize n = (std::min)(mr.part_materials.size(), usize{16});
            for (usize oi = 0; oi < n; ++oi) {
                if ((part_keys_matched & (1u << oi)) == 0u &&
                    warned_part_materials.insert(mr.mesh + '\n' + mr.part_materials[oi].part).second) {
                    log_warn("MeshRenderer " + mr.mesh + ": part_materials part '" + mr.part_materials[oi].part +
                             "' matches no glTF material, mesh or #index; ignored");
                }
            }
        }
    });
    if (mesh_err.has_value()) {
        return std::unexpected(*mesh_err);
    }
    {
        // Item 195 render-only draws (XPBD cable segments, first-person arm): none without them.
        std::vector<ExtraDraw> extra;
        collect_extra_draws(extra);
        for (const ExtraDraw& x : extra) {
            auto model_res = get_or_upload_model(x.mesh);
            if (!model_res || (*model_res)->meshes.empty()) continue;
            const CachedGpuMesh& cached = (*model_res)->meshes.front();
            if (!cached.vb.is_valid() || !cached.ib.is_valid()) continue;
            render::PbrMaterialData mat{};
            detail::apply_material_file(active_scene_dir, x.material, mat);
            if (x.tint[3] > 0.0f && x.material.empty()) {
                mat.base_color_factor = {x.tint[0], x.tint[1], x.tint[2], 1.0f};
                mat.roughness_factor = 0.7f;
                mat.metallic_factor = 0.0f;
            }
            const auto prev_it = prev_model_matrices.find(x.motion_key);
            const auto prev_arr = prev_it != prev_model_matrices.end() ? prev_it->second : x.model;
            prev_model_matrices[x.motion_key] = x.model;
            batcher.add(cached.vb, cached.ib, 0, static_cast<u32>(cached.cpu_mesh.indices.size()), mat, x.model,
                        prev_arr, std::nullopt, x.motion_key);
        }
    }
    {
        // Item 202 skinned characters / VAT crowds: own vertex buffers, appended after the batches.
        YR_PROFILE_SCOPE("update_characters");
        const CharacterFrameView cview{.camera = cam_pos,
                                       .fov_y_rad = glm::radians(view_fov_deg),
                                       .viewport_height = height};
#ifdef YR_RUNTIME_HAS_PHASE3
        auto* rt_out = rt_gi_initialized ? &rt_draws : nullptr;
#else
        std::vector<render::RtDrawItem>* rt_out = nullptr;
#endif
        if (auto r = update_characters(cview, draws, rt_out); !r) return std::unexpected(r.error());
    }
    if (forensics) {
        // Item 205 debris shards (raster only, no RT instances): appended after the characters.
        YR_PROFILE_SCOPE("update_forensic_debris");
        if (auto r = update_forensic_debris(draws); !r) return std::unexpected(r.error());
    }
    {
        // Item 213 voxel chunks (no-op without a VoxelVolume): appended after the debris.
        YR_PROFILE_SCOPE("update_voxels");
        if (auto r = update_voxels(cam_pos, draws); !r) return std::unexpected(r.error());
    }

    zone_collect_draws.end();
    // 3. Build, compile, and execute the primary PBR + PostFX (+ optional RT-GI) RenderGraph.
    YR_PROFILE_ZONE(zone_register, "register_passes");
    render_graph.clear();
    // A scene's settings.render_graph overrides the engine default graph and must resolve.
    std::filesystem::path graph_path = rdg_json_path;
    if (active_settings.render_graph && !active_settings.render_graph->empty()) {
        graph_path =
            detail::resolve_scene_asset_path(active_scene_dir, *active_settings.render_graph);
        if (graph_path.empty()) {
            return make_error(ErrorCode::NotFound,
                              "Scene render_graph not found: " + *active_settings.render_graph);
        }
    }
#ifdef YR_RUNTIME_HAS_PHASE3
    // hdr_lit writers run in declaration order and the default JSON declares the PostFX passes
    // right after deferred_lighting, which would put rt_composite after tone mapping. The code
    // registration below declares the same default graph in pbr -> rt -> postfx order.
    // ponytail: a scene render_graph override with RT-GI still composites late; declare
    // rt_composite in that JSON if needed.
    // The software probe GI needs it too: the JSON deferred_lighting never reads rt_lighting_token,
    // so the rt_lighting pass would be culled.
    if ((rt_gi_initialized || software_rt) && graph_path == rdg_json_path) {
        graph_path.clear();
    }
#endif
    if (!graph_path.empty()) {
        // The JSON is read once and again only when the file changes (checked like other assets).
        const std::string& stamp = detail::file_stamp(render_graph_files, {}, {detail::path_to_utf8(graph_path)},
                                                      config.background_file_checks);
        const std::string version = detail::path_to_utf8(graph_path) + stamp;
        if (version != render_graph_stamp) {
            std::ifstream file(graph_path, std::ios::in | std::ios::binary);
            render_graph_text.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
            render_graph_stamp = version;
        }
        if (!render_graph_text.empty()) {
            if (auto r = render_graph.load_from_json(render_graph_text); !r) {
                return std::unexpected(r.error());
            }
        }
    }
    {
        YR_PROFILE_SCOPE("update_terrain_render");
        update_terrain_render();
    }
    {
        YR_PROFILE_SCOPE("update_wind_frame");
        update_wind_frame();
    }
    {
        YR_PROFILE_SCOPE("update_foliage_render");
        update_foliage_render();
    }
    {
        YR_PROFILE_SCOPE("update_grass_render");
        grass_state.to_sun = {-lights.sun_direction[0], -lights.sun_direction[1], -lights.sun_direction[2]};
        update_grass_render();
    }
    {
        YR_PROFILE_SCOPE("update_wetness_render");
        update_wetness_render();
    }
    {
        YR_PROFILE_SCOPE("update_water_render");
        update_water_render(cam_pos);
    }
    {
        YR_PROFILE_SCOPE("update_waterfall_render");
        update_waterfall_render();
    }
    {
        YR_PROFILE_SCOPE("update_decal_render");
        update_decal_render();
    }
    update_light_shaft_render(lights);
#ifdef YR_RUNTIME_HAS_PHASE3
    // G06 water "rt" reflection traces the TLAS registered below (rt_accel_build runs first).
    if (rt_gi_initialized && !rt_draws.empty()) {
        pbr_pipeline.set_water_ray_scene([this] { return rt_gi_pipeline.ray_scene(); });
    } else {
        pbr_pipeline.set_water_ray_scene({});
    }
    // AI VFX P2: enabled VfxEffects. While any is on, every transparent mesh (not the water) leaves
    // deferred_lighting and composites with the effects (object-level order, see below); a
    // per-frame distance split would flip glass between the two paths as the camera moves. No
    // effect = the transparent and water paths exactly as without VFX.
    std::vector<render::VfxEffectInstance> vfx_instances;
    std::vector<render::PbrDrawItem> late_transparents;
    if (config.enable_particles && !vfx_failed) {
        world.raw().each([&](flecs::entity e, const ecs::Transform& tr, const ecs::VfxEffect& fx) {
            std::string key;
            if (!fx.enabled || render::is_effekseer_effect_path(fx.recipe)) return; // item 214: Effekseer below
            const render::VfxRecipe* recipe = vfx_recipe_for(fx, key);
            if (!recipe) return;
            const Mat4 m = ecs::world_matrix(e, tr);
            vfx_instances.push_back({.recipe = recipe, .position = {m[3][0], m[3][1], m[3][2]},
                                     .id = static_cast<u64>(e.id()), .key = std::move(key)});
        });
    }
    if (!vfx_instances.empty() && ensure_vfx_effects()) {
        for (const auto& d : draws) {
            if (d.material.is_transparent()) late_transparents.push_back(d);
        }
    }
    pbr_pipeline.set_late_transparents(!late_transparents.empty());
    if (software_rt) update_soft_scene(soft_draws, camera.position);
    // 2026 lighting (probe GI / ReSTIR DI): its textures feed deferred_lighting; {} = unchanged path.
    const render::PbrExternalLighting rt_light_inputs = prepare_rt_lighting(
        postfx_settings.volume, dynamic_sky ? pbr_pipeline.current_ibl() : ibl, rt_gi_initialized && !rt_draws.empty());
    pbr_pipeline.set_external_lighting(rt_light_inputs);
#endif
    YR_PROFILE_ZONE(zone_pbr_register, "pbr_register_with_rdg");
    if (auto r = pbr_pipeline.register_with_rdg(render_graph, camera, lights, draws); !r) {
        return std::unexpected(r.error());
    }
    if (auto r = register_character_pass(render_graph); !r) { // item 202 (no-op without characters)
        return std::unexpected(r.error());
    }
#ifdef YR_RUNTIME_HAS_PHASE3
    if (rt_gi_initialized && !rt_draws.empty()) {
        rt_gi_pipeline.set_environment(dynamic_sky ? pbr_pipeline.current_ibl() : ibl);
        if (auto r = rt_gi_pipeline.register_with_rdg(render_graph, camera, lights, rt_draws); !r) {
            return std::unexpected(r.error());
        }
    }
    if (!rt_light_inputs.token.empty()) {
        if (auto r = rt_lighting.register_with_rdg(render_graph, camera, lights,
                                                   [this] { return rt_gi_pipeline.ray_scene(); });
            !r) {
            return std::unexpected(r.error());
        }
    }
#endif
    zone_pbr_register.end();
    if (!screen_frames.empty()) { // item 195: only screens whose text changed
        if (auto r = screens.register_with_rdg(render_graph, screen_frames); !r) {
            return std::unexpected(r.error());
        }
    }
    YR_PROFILE_ZONE(zone_postfx_register, "postfx_register_with_rdg");
    if (auto r = postfx_pipeline.register_with_rdg(render_graph, postfx_settings, camera, color_lut); !r) {
        return std::unexpected(r.error());
    }
    zone_postfx_register.end();
    // Phase J-3 skin and eyes: replaces the lit colour of those pixels before anything is composited on it.
    if (auto r = register_skin_passes(render_graph, camera, lights); !r) return std::unexpected(r.error());
    // Phase J-1 strand hair: the first of the passes composited onto hdr_lit before TAA (it writes depth).
    if (auto r = register_hair_passes(render_graph, camera, lights); !r) return std::unexpected(r.error());
    if (pbr_pipeline.has_light_shafts()) {
        // Item 176 light shaft cards: additive on hdr_lit after fog, before TAA. None = no pass.
        const render::RdgPassDesc pass{.name = "light_shafts", .type = render::RdgPassType::Graphics,
                                       .reads = {"depth"}, .writes = {"hdr_lit"}};
        auto cb = [this, cam = camera](rhi::IRhiCommandList& cmd, const render::RdgExecutionContext& ctx) -> Result<void> {
            render::PbrCameraData c = cam;
            c.width = ctx.width;
            c.height = ctx.height;
            return pbr_pipeline.render_light_shafts(*ctx.device, cmd, c, ctx.texture("depth"), ctx.texture("hdr_lit"));
        };
        auto added = render_graph.add_pass_before("taa", pass, cb);
        if (!added && added.error().code == ErrorCode::NotFound) added = render_graph.add_pass(pass, cb);
        if (!added) return std::unexpected(added.error());
    }
    u32 alive_particles = 0;
#ifdef YR_RUNTIME_HAS_PHASE3
    // Enabled ParticleEmitters composite onto hdr_lit after sky/fog and before TAA (so bloom and
    // tone mapping apply), depth-tested against the opaque scene. No enabled emitter = no
    // particle pass or resource, so such frames render exactly as without particles.
    std::vector<render::GpuParticleEmitter> emitters;
    if (config.enable_particles && !particles_failed) {
        world.raw().each([&](flecs::entity e, const ecs::Transform& tr, const ecs::ParticleEmitter& pe) {
            if (pe.enabled) {
                const Mat4 m = ecs::world_matrix(e, tr); // parented emitters follow their parent
                emitters.push_back(render::GpuParticleEmitter{.emitter = pe,
                                                              .world_position = {m[3][0], m[3][1], m[3][2]},
                                                              .id = static_cast<u64>(e.id())});
            }
        });
    }
    if (emitters.empty()) {
        // The pool freezes while no emitter runs: clear it before the next one lights up, so
        // particles from the old state do not reappear where they stopped.
        particles_need_reset = true;
    } else if (ensure_particles()) {
        if (particles_need_reset) {
            if (auto r = gpu_particles.reset(*device); !r) {
                return std::unexpected(r.error());
            }
            particles_need_reset = false;
        }
        if (auto r = gpu_particles.register_with_rdg(render_graph, camera, emitters,
                                                     particles_frozen() ? 0.0f : config.fixed_dt);
            !r) {
            return std::unexpected(r.error());
        }
        alive_particles = gpu_particles.stats().alive_estimate;
    }
    // Item 181 weather particles (rain / fog motes / leaves around the camera), same composite point
    // as the particles. No active weather = no pass or resource (the frame renders as without).
    if (frame_weather && frame_weather->particles && config.enable_particles) {
        const ecs::WeatherMix& wm = *frame_weather;
        render::WeatherParticleFrame wf{.rain = wm.rain, .fog = wm.fog, .wind = wm.wind,
                                        .density = wm.particle_density};
        if (render::weather_particles_wanted(wf) && ensure_weather_particles()) {
            const auto& d = lights.sun_direction; // travel direction; the shader wants toward the sun
            const f32 len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            const f32 inv = len > 0.0f ? -1.0f / len : 0.0f;
            const f32 sun_scale = (std::max)(0.0f, lights.sun.intensity_lux) / 30000.0f; // as the VFX
            // WindSettings strength 1 ~ a 3 m/s breeze along its XZ direction.
            const f32 wind_mps = 3.0f * foliage_wind.wind.strength;
            wf.wind_velocity_mps = {foliage_wind.wind.direction[0] * wind_mps, 0.0f,
                                    foliage_wind.wind.direction[1] * wind_mps};
            wf.dt = particles_frozen() ? 0.0f : config.fixed_dt;
            wf.time_seconds = sim_time_seconds;
            wf.fog_density = postfx_settings.volume.volumetric_fog_enabled ? postfx_settings.volume.fog_density : 0.0f;
            wf.to_sun = {d[0] * inv, d[1] * inv, d[2] * inv};
            wf.sun_radiance = {lights.sun.color[0] * sun_scale, lights.sun.color[1] * sun_scale,
                               lights.sun.color[2] * sun_scale};
            wf.irradiance_cubemap = (dynamic_sky ? pbr_pipeline.current_ibl() : ibl).irradiance_cubemap;
            if (auto r = weather_particles.register_with_rdg(render_graph, camera, wf); !r) {
                return std::unexpected(r.error());
            }
        }
    }
    // AI VFX P2: enabled VfxEffects (gathered above), same composite point as the particles. None =
    // no pass. The transparent meshes left out of deferred_lighting composite here, interleaved with
    // the effects by squared camera distance.
    if (vfx_instances.empty()) {
        vfx_effects.release_effects(); // all off or none in the scene: free the buffers, restart later
    } else {
        const render::IblResources env = dynamic_sky ? pbr_pipeline.current_ibl() : ibl;
        const auto& d = lights.sun_direction; // travel direction; the shader wants toward the sun
        const f32 len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        const f32 inv = len > 0.0f ? -1.0f / len : 0.0f;
        const f32 sun_scale = (std::max)(0.0f, lights.sun.intensity_lux) / 30000.0f; // as pbr_transparent
        const render::VfxEffectsLighting vfx_light{
            .to_sun = {d[0] * inv, d[1] * inv, d[2] * inv},
            .sun_radiance = {lights.sun.color[0] * sun_scale, lights.sun.color[1] * sun_scale, lights.sun.color[2] * sun_scale},
            .irradiance_cubemap = env.irradiance_cubemap};
        render::VfxTransparentDraw late;
        if (!late_transparents.empty()) {
            late = [this, cam = camera, lights, dynamic_sky,
                    glass = std::move(late_transparents)](rhi::IRhiCommandList& cmd, const render::RdgExecutionContext& ctx,
                                                          f32 near_sq, f32 far_sq) -> Result<void> {
                render::PbrCameraData c = cam;
                c.width = ctx.width;
                c.height = ctx.height;
                // Read at execution, as deferred_lighting does: a dynamic_sky rebake this frame applies.
                const render::IblResources glass_env = dynamic_sky ? pbr_pipeline.current_ibl() : ibl;
                return pbr_pipeline.render_transparent(*ctx.device, cmd, c, lights, glass, glass_env, ctx.texture("depth"),
                                                       ctx.texture("hdr_lit"),
                                                       {.near_sq = near_sq, .far_sq = far_sq, .water = false});
            };
        }
        auto registered = vfx_effects.initialized()
            ? vfx_effects.register_with_rdg(render_graph, camera, vfx_instances,
                                            particles_frozen() ? 0.0f : config.fixed_dt, vfx_light, late)
            : Result<bool>(false);
        if (!registered) {
            return std::unexpected(registered.error());
        }
        if (!*registered && late) {
            // No effect drawn after all: the transparents held back from deferred_lighting still draw.
            const render::RdgPassDesc pass{.name = "late_transparent", .type = render::RdgPassType::Graphics,
                                           .reads = {"depth"}, .writes = {"hdr_lit"}};
            auto cb = [late](rhi::IRhiCommandList& cmd, const render::RdgExecutionContext& ctx) -> Result<void> {
                return late(cmd, ctx, 0.0f, std::numeric_limits<f32>::infinity());
            };
            auto added = render_graph.add_pass_before("taa", pass, cb);
            if (!added && added.error().code == ErrorCode::NotFound) added = render_graph.add_pass(pass, cb);
            if (!added) return std::unexpected(added.error());
        }
    }
    // Item 214: Effekseer VfxEffects (.efkefc / .efk) draw into hdr_lit after the engine's VFX. None = no pass.
    if (auto r = register_effekseer(render_graph, camera); !r) return std::unexpected(r.error());
#endif
    if (forensics) {
        // Item 205 scan / hologram / overlay passes on final_ldr after tone mapping (none = no pass).
        if (auto r = register_forensic_passes(render_graph, camera); !r) return std::unexpected(r.error());
    }
    {
        // The lines of the wireframe style need the un-jittered camera: it runs after TAA.
        render::PbrCameraData still = camera;
        still.view_proj = mat4_to_array(vp_unjittered);
        still.jitter = {0.0f, 0.0f};
        if (auto r = register_style_passes(render_graph, camera, still, draws); !r) return std::unexpected(r.error());
        if (auto r = register_view_passes(render_graph, camera, still, draws, extra_aov_outputs); !r) return std::unexpected(r.error());
    }
    if (auto r = register_fx_pass(render_graph); !r) return std::unexpected(r.error()); // Phase I-4 (off = no pass)
    if (auto r = render_graph.mark_output("final_ldr"); !r) {
        return std::unexpected(r.error());
    }
    for (const auto& extra : extra_aov_outputs) {
        const std::string res_name = detail::aov_to_rdg_resource(extra);
        if (res_name != "final_ldr" && res_name != "meshlet_id" && res_name != "overdraw") {
            (void)render_graph.mark_output(res_name);
        }
    }
    // The portrait composite reads the depth after the graph.
    if (world.raw().count<ecs::PortraitPerson>() != 0) (void)render_graph.mark_output("depth");
    zone_register.end();
    if (auto r = [&] {
            YR_PROFILE_SCOPE("compile_graph");
            return render_graph.compile(*device, width, height);
        }();
        !r) {
        return std::unexpected(r.error());
    }
    if (exact_timings) {
        // Submissions on one queue may overlap on the GPU, so a pass timed while the previous
        // frame is still executing absorbs that frame's work (seen as ~3x inflated timings at
        // 4K). Profiling/capture frames therefore start on an idle queue.
        device->wait_for_submission(device->last_submission_id());
    }
    if (auto r = execute_graph_once(*device, render_graph, ortho); !r) {
        return std::unexpected(r.error());
    }

    if (auto r = upscale_frame(); !r) {
        return std::unexpected(r.error());
    }
    if (auto r = composite_portraits(cam_pos, view, proj_unjittered); !r) {
        return std::unexpected(r.error());
    }

    u32 meshlets_visible = 0;
    u32 rt_instances = 0;

#ifdef YR_RUNTIME_HAS_PHASE3
    if (rt_gi_initialized) {
        rt_instances = rt_gi_pipeline.stats().tlas_instance_count;
    }
    if (meshlet_initialized && !meshlet_sources.empty()) {
        if (auto built = meshlet_pipeline.build_meshlets(*device, meshlet_sources); !built) {
            return std::unexpected(built.error());
        }
        meshlet_graph.clear();
        if (auto r = meshlet_pipeline.register_with_rdg(meshlet_graph, camera, {}); !r) {
            return std::unexpected(r.error());
        }
        if (auto r = meshlet_graph.compile(*device, width, height); !r) {
            return std::unexpected(r.error());
        }
        if (auto r = execute_graph_once(*device, meshlet_graph); !r) {
            return std::unexpected(r.error());
        }
        meshlets_visible = meshlet_pipeline.last_cull_stats().meshlets_visible;
    }
#endif

    const auto cpu_end = std::chrono::steady_clock::now();
    const f64 cpu_ms = std::chrono::duration<f64, std::milli>(cpu_end - cpu_start).count();

    // Frames in flight: this frame's GPU work runs while the caller does the next CPU work.
    // Pace to at most two frames: wait for the previous frame here and report its timings
    // (one frame of latency). Profiling/capture ask for the exact current frame instead.
    const u64 this_frame_last = device->last_submission_id();
    std::vector<rhi::GpuPassTiming> frame_timings;
    {
        YR_PROFILE_SCOPE("wait_previous_frame");
        frame_timings = device->take_pass_timings(prev_frame_last_submission);
        if (exact_timings) {
            frame_timings = device->take_pass_timings(this_frame_last);
        }
    }
    prev_frame_last_submission = this_frame_last;

    f64 gpu_ms = 0.0;
    u32 draw_calls = 0;
    last_pass_reports.clear();
    for (const auto& t : frame_timings) {
        gpu_ms += t.gpu_time_ms;
        draw_calls += static_cast<u32>(t.draw_calls);
        last_pass_reports.push_back(ai_bridge::PassTimingReport{
            .pass_name = t.pass_name,
            .gpu_time_ms = t.gpu_time_ms,
            .draw_calls = t.draw_calls,
            .triangles = t.triangles,
            .meshlets = meshlets_visible,
        });
    }

    frame_index += 1;
    last_stats = RuntimeFrameStats{
        .frame_index = frame_index,
        .width = config.width,
        .height = config.height,
        .cpu_ms = cpu_ms,
        .gpu_ms = gpu_ms,
        .active_passes = render_graph.last_stats().active_passes,
        .draw_calls = draw_calls,
        .scene_draws = static_cast<u32>(draws.size()),
        .validation_errors = device->validation_error_count(),
        .meshlets_visible = meshlets_visible,
        .rt_instances = rt_instances,
        .alive_particles = alive_particles,
        .model_uploads = static_cast<u32>(model_upload_count - uploads_before),
        .terrain_texture_bytes = terrain_gpu.data ? terrain_gpu.texture_bytes : 0u,
        .terrain_builds = static_cast<u32>(terrain_build_count - terrain_builds_before),
        .foliage_builds = static_cast<u32>(foliage_build_count - foliage_builds_before),
        .foliage = foliage_frame_report(),
        .grass = grass_frame_report(),
        .mesh_lod_instances = mesh_lod_instances,
        .material_texture_bytes = material_texture_bytes(),
        .render_width = width,
        .render_height = height,
    };
    if (exact_timings) { // Phase H-d batching QA: profiling and captures only
        std::vector<const render::PbrMaterialData*> seen;
        for (const render::PbrDrawItem& d : draws) {
            last_stats.scene_instances += static_cast<u32>((std::max)(d.instances.size(), usize{1}));
            if (std::ranges::none_of(seen, [&](const auto* m) { return *m == d.material; })) seen.push_back(&d.material);
        }
        last_stats.scene_materials = static_cast<u32>(seen.size());
    }
    {
        const core::HeapCounters heap_after = core::heap_counters();
        const rhi::PipelineCreateCounters pso_after = device->pipeline_create_counters();
        last_stats.heap_allocations = heap_after.allocations - heap_before.allocations;
        last_stats.heap_bytes = heap_after.bytes - heap_before.bytes;
        last_stats.pipelines_created = static_cast<u32>(pso_after.created - pso_before.created);
        last_stats.pipeline_create_ms = pso_after.total_ms - pso_before.total_ms;
    }
    profile::frame_mark();
    log_resource_stats_if_due();
#ifdef YR_RUNTIME_HAS_SCRIPT
    if (script_engine) {
        const auto& f = last_stats.foliage;
        script_engine->set_foliage_stats({.total_instances = f.total_instances,
                                          .visible_instances = f.visible_instances,
                                          .culled_instances = f.culled_instances,
                                          .lod_instances = {f.lod0_instances, f.lod1_instances, f.impostor_instances},
                                          .phase1_rejected = f.phase1_rejected,
                                          .phase2_recovered = f.phase2_recovered,
                                          .shadow_casters = f.shadow_casters,
                                          .draw_calls = f.draw_calls,
                                          .shadow_draw_calls = f.shadow_draw_calls,
                                          .valid = f.valid});
    }
#endif
    return last_stats;
}

CameraView EngineRuntime::camera_view() const noexcept {
    return impl_ ? impl_->last_camera_view : CameraView{};
}

// Phase B1 soak (owner: "the game shuts down after a while"): YR_RESOURCE_LOG_FRAMES=N logs the
// live RHI objects, cached binding sets and process VRAM every N frames, so a long run shows which
// count grows. Off (0) by default; reading the stats has no rendering effect.
void EngineRuntime::Impl::log_resource_stats_if_due() {
    static const u64 every = [] {
        u64 n = 0;
#ifdef _MSC_VER
        char* value = nullptr;
        usize len = 0;
        if (_dupenv_s(&value, &len, "YR_RESOURCE_LOG_FRAMES") == 0 && value != nullptr) {
            n = std::strtoull(value, nullptr, 10);
        }
        std::free(value);
#else
        if (const char* value = std::getenv("YR_RESOURCE_LOG_FRAMES")) {
            n = std::strtoull(value, nullptr, 10);
        }
#endif
        return n;
    }();
    if (every == 0 || device == nullptr || frame_index % every != 0) {
        return;
    }
    const rhi::RhiResourceStats rs = device->resource_stats();
    constexpr f64 kMiB = 1024.0 * 1024.0;
    log_info(std::format("[soak] frame={} vram_mb={:.1f} budget_mb={:.1f} textures={} buffers={} pipelines={} "
                         "accel={} binding_sets={} cpu_ms={:.2f} gpu_ms={:.2f}",
                         frame_index, static_cast<f64>(rs.vram_usage_bytes) / kMiB,
                         static_cast<f64>(rs.vram_budget_bytes) / kMiB, rs.textures, rs.buffers, rs.pipelines,
                         rs.accel_structs, rs.cached_binding_sets, last_stats.cpu_ms, last_stats.gpu_ms));
}

} // namespace yr::runtime

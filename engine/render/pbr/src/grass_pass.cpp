// Stage 2.5 GPU grass: pipelines (created on first use), the per-frame sequence (interaction RT
// update -> counter reset -> placement -> indirect args -> near/far blade draws into the G-Buffer)
// and the counter readback.
#include "pbr_internal.hpp"
#include "pbr_shader_utils.hpp"

#include "yunreal/core/log.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace yr::render {

namespace pbr_detail {

namespace {

using BK = rhi::BindingKind;

[[nodiscard]] rhi::ResourceBindingDesc bind(u32 b, BK kind) {
    const bool tex = kind == BK::TextureSrv || kind == BK::TextureUav;
    return {.set = 0, .binding = b, .is_texture = tex, .kind = kind};
}

[[nodiscard]] u32 groups_of(u32 count, u32 size) noexcept {
    return std::max((count + size - 1u) / size, 1u);
}

[[nodiscard]] FoliageWindGpu grass_wind(const FoliageWindState& w) noexcept {
    const f32 len = std::sqrt(w.direction[0] * w.direction[0] + w.direction[1] * w.direction[1]);
    const bool ok = std::isfinite(len) && len > 1e-4f;
    return FoliageWindGpu{
        .dir_strength = {ok ? w.direction[0] / len : 1.0f, ok ? w.direction[1] / len : 0.0f, std::max(w.strength, 0.0f),
                         std::max(w.gust_strength, 0.0f)},
        .offset_time = {w.scroll_offset[0], w.scroll_offset[1], w.time_s, std::max(w.turbulence_scale_m, 0.01f)},
        .params = {std::max(w.interaction_strength, 0.0f), 0.0f, 0.0f, 0.0f},
    };
}

[[nodiscard]] f32 finite_or(f32 v, f32 fallback) noexcept {
    return std::isfinite(v) ? v : fallback;
}

/// First cell of the interaction window centered on the camera.
[[nodiscard]] std::array<i32, 2> rt_window_of(const PbrCameraData& camera) noexcept {
    const i32 half = static_cast<i32>(kGrassInteractionRes / 2u);
    return {static_cast<i32>(std::floor(camera.position[0] / kGrassInteractionTexelM)) - half,
            static_cast<i32>(std::floor(camera.position[2] / kGrassInteractionTexelM)) - half};
}

} // namespace

std::vector<u32> grass_blade_indices(u32 segments) {
    std::vector<u32> idx;
    const u32 s = std::max(segments, 1u);
    for (u32 i = 0; i + 1u < s; ++i) {
        const u32 a = 2u * i;
        idx.insert(idx.end(), {a, a + 1u, a + 2u, a + 1u, a + 3u, a + 2u});
    }
    const u32 last = 2u * (s - 1u);
    idx.insert(idx.end(), {last, last + 1u, 2u * s});
    return idx;
}

Result<void> GrassPassState::ensure_initialized(rhi::IRhiDevice& device, bool reversed_z_depth) {
    if (initialized) return {};
    if (init_error) return std::unexpected(*init_error);
    auto keep = std::move(data);
    auto r = init_pipelines(device, reversed_z_depth);
    data = std::move(keep);
    if (!r) {
        init_error = r.error();
        log_warn("Grass disabled: pipeline initialization failed (" + describe(r.error()) + ")");
    }
    return r;
}

Result<void> GrassPassState::init_pipelines(rhi::IRhiDevice& device, bool reversed_z_depth) {
    auto dir = resolve_pbr_shader_dir();
    if (!dir) return std::unexpected(dir.error());
    auto compiler = asset::create_slang_compiler();
    if (!compiler) return std::unexpected(compiler.error());
    const auto fail = [&](const Error& e) -> Result<void> {
        destroy(device);
        return std::unexpected(e);
    };
    struct Entry {
        const char* file;
        const char* entry;
        rhi::ShaderStage stage;
    };
    static constexpr Entry kEntries[] = {
        {"grass_gbuffer.slang", "vs_main", rhi::ShaderStage::Vertex},             // 0
        {"grass_gbuffer.slang", "fs_main", rhi::ShaderStage::Fragment},           // 1
        {"grass_gbuffer.slang", "fs_main_legacy", rhi::ShaderStage::Fragment},    // 2
        {"grass_generate.slang", "cs_reset", rhi::ShaderStage::Compute},          // 3
        {"grass_generate.slang", "cs_generate", rhi::ShaderStage::Compute},       // 4
        {"grass_generate.slang", "cs_finalize", rhi::ShaderStage::Compute},       // 5
        {"grass_interaction.slang", "cs_interaction", rhi::ShaderStage::Compute}, // 6
    };
    for (const Entry& e : kEntries) {
        auto sh = compile_pbr_shader(device, **compiler, *dir, e.file, e.entry, e.stage,
                                     std::string("pbr_grass_") + e.entry, reversed_z_depth);
        if (!sh) return fail(sh.error());
        shaders.push_back(*sh);
    }
    const auto& sh = shaders;
    const std::vector<rhi::ResourceBindingDesc> raster = {bind(0, BK::ConstantBuffer), bind(1, BK::StorageBufferSrv),
                                                          bind(2, BK::TextureSrv), bind(3, BK::ConstantBuffer)};
    const auto depth_cmp = reversed_z_depth ? rhi::CompareOp::GreaterOrEqual : rhi::CompareOp::LessOrEqual;
    for (const bool emissive : {true, false}) {
        auto p = device.create_graphics_pipeline({.vertex_shader = sh[0], .fragment_shader = emissive ? sh[1] : sh[2],
                                                  .bindings = raster, .color_formats = foliage_gbuffer_formats(emissive),
                                                  .depth_format = rhi::Format::D32_FLOAT, .cull_back = false,
                                                  .debug_name = emissive ? "pbr_grass_gbuffer_pso" : "pbr_grass_gbuffer_legacy_pso",
                                                  .depth_compare = depth_cmp});
        if (!p) return fail(p.error());
        (emissive ? gbuffer_pso : gbuffer_legacy_pso) = *p;
    }
    const std::vector<rhi::ResourceBindingDesc> gen = {
        bind(0, BK::ConstantBuffer), bind(1, BK::TextureSrv),        bind(2, BK::TextureSrv),
        bind(3, BK::TextureSrv),     bind(4, BK::TextureSrv),        bind(5, BK::TextureSrv),
        bind(6, BK::Sampler),        bind(7, BK::StorageBufferUav), bind(8, BK::StorageBufferUav),
        bind(9, BK::StorageBufferUav)};
    const auto compute = [&](rhi::ComputePipelineHandle& dst, rhi::ShaderHandle cs, std::vector<rhi::ResourceBindingDesc> b,
                             const char* name) -> Result<void> {
        auto p = device.create_compute_pipeline({.compute_shader = cs, .bindings = std::move(b), .debug_name = name});
        if (!p) return std::unexpected(p.error());
        dst = *p;
        return {};
    };
    const Result<void> computes[] = {
        compute(cs_reset, sh[3], {bind(8, BK::StorageBufferUav)}, "pbr_grass_reset"),
        compute(cs_generate, sh[4], gen, "pbr_grass_generate"),
        compute(cs_finalize, sh[5], {bind(0, BK::ConstantBuffer), bind(8, BK::StorageBufferUav), bind(9, BK::StorageBufferUav)},
                "pbr_grass_finalize"),
        compute(cs_interaction, sh[6], {bind(0, BK::ConstantBuffer), bind(1, BK::TextureSrv), bind(2, BK::TextureUav)},
                "pbr_grass_interaction"),
    };
    for (const auto& res : computes) {
        if (!res) return fail(res.error());
    }
    std::vector<u32> idx = grass_blade_indices(kGrassNearSegments);
    const auto far = grass_blade_indices(kGrassFarSegments);
    idx.insert(idx.end(), far.begin(), far.end());
    auto ib = device.create_buffer({.size_bytes = idx.size() * sizeof(u32), .index_buffer = true, .debug_name = "pbr_grass_ib"});
    if (!ib) return fail(ib.error());
    index_buffer = *ib;
    if (auto r = device.upload_buffer(index_buffer, std::span<const u8>(reinterpret_cast<const u8*>(idx.data()),
                                                                        idx.size() * sizeof(u32)));
        !r) {
        return fail(r.error());
    }
    initialized = true;
    return {};
}

void GrassPassState::destroy(rhi::IRhiDevice& device) {
    for (rhi::PipelineHandle* p : {&gbuffer_pso, &gbuffer_legacy_pso}) {
        if (p->is_valid()) device.destroy_pipeline(*p);
    }
    for (rhi::ComputePipelineHandle* p : {&cs_reset, &cs_generate, &cs_finalize, &cs_interaction}) {
        if (p->is_valid()) device.destroy_compute_pipeline(*p);
    }
    for (auto s : shaders) device.destroy_shader(s);
    for (rhi::BufferHandle* b : {&index_buffer, &blades, &counters, &args, &stats_staging[0], &stats_staging[1],
                                 &stats_staging[2]}) {
        if (b->is_valid()) device.destroy_buffer(*b);
    }
    for (auto t : rt) {
        if (t.is_valid()) device.destroy_texture(t);
    }
    *this = GrassPassState{};
}

Result<void> GrassPassState::ensure_resources(rhi::IRhiDevice& device, u32 max_blades) {
    if (!blades.is_valid() || blade_capacity != max_blades) {
        if (blades.is_valid()) device.destroy_buffer(blades); // recorded lists retain the old one
        auto b = device.create_buffer({.size_bytes = static_cast<u64>(max_blades) * kGrassBladeBytes,
                                       .storage_buffer = true, .debug_name = "pbr_grass_blades"});
        if (!b) return std::unexpected(b.error());
        blades = *b;
        blade_capacity = max_blades;
    }
    if (!counters.is_valid()) {
        auto c = device.create_buffer({.size_bytes = 4u * sizeof(u32), .storage_buffer = true,
                                       .debug_name = "pbr_grass_counters"});
        if (!c) return std::unexpected(c.error());
        counters = *c;
        auto a = device.create_buffer({.size_bytes = 10u * sizeof(u32), .storage_buffer = true, .indirect_buffer = true,
                                       .debug_name = "pbr_grass_indirect_args"});
        if (!a) return std::unexpected(a.error());
        args = *a;
        for (auto& s : stats_staging) {
            auto r = device.create_buffer({.size_bytes = 4u * sizeof(u32), .cpu_readable = true,
                                           .debug_name = "pbr_grass_stats_readback"});
            if (!r) return std::unexpected(r.error());
            s = *r;
        }
    }
    for (u32 i = 0; i < 2u; ++i) {
        if (rt[i].is_valid()) continue;
        auto t = device.create_texture({.width = kGrassInteractionRes, .height = kGrassInteractionRes,
                                        .format = rhi::Format::RGBA16_FLOAT, .uav = true,
                                        .debug_name = i == 0u ? "pbr_grass_interaction_a" : "pbr_grass_interaction_b"});
        if (!t) return std::unexpected(t.error());
        rt[i] = *t;
        rt_valid = false;
    }
    return {};
}

Result<void> GrassPassState::render_gbuffer(GrassContext& ctx, rhi::IRhiCommandList& cmd, const PbrCameraData& camera,
                                            const PbrGbufferTargets& targets, const PbrTerrainData& terrain) {
    if (!data.has_value() || !terrain.heights.is_valid() || terrain.width < 2u || terrain.depth < 2u) return {};
    const ecs::GrassField& f = data->field;
    const u32 max_blades = std::min(f.max_blades, 4000000u);
    if (!f.visible || !(f.density_per_m2 > 0.0f) || !(f.radius_m > 0.0f) || max_blades < 8u) return {};
    if (!ensure_initialized(ctx.device, ctx.reversed_z)) return {}; // warned once; frame without grass
    if (auto r = ensure_resources(ctx.device, max_blades); !r) return r;

    const grass::Grid grid = grass::placement_grid(f, camera.position[0], camera.position[2]);
    const u32 near_cap = grass_near_capacity(max_blades);
    const std::array<i32, 2> window = rt_window_of(camera);
    const f32 spacing_m = std::max(terrain.sample_spacing_m, 1e-4f);
    const u32 w = std::max(camera.width, 1u);
    const u32 h = std::max(camera.height, 1u);
    GrassConstantsGpu c{
        .view_proj = camera.view_proj,
        .prev_view_proj = camera.prev_view_proj,
        .planes = extract_planes(camera.view_proj),
        .jitter_inv_res = {camera.jitter[0], camera.jitter[1], 1.0f / static_cast<f32>(w), 1.0f / static_cast<f32>(h)},
        .camera_pos = {camera.position[0], camera.position[1], camera.position[2], static_cast<f32>(camera.frame_index % 64u)},
        .grid = {grid.origin[0], grid.origin[1], static_cast<i32>(grid.dim), 0},
        .grid_params = {grid.spacing_m, std::clamp(f.radius_m, 0.1f, 200.0f), std::max(finite_or(f.fade_m, 0.0f), 0.0f),
                        std::max(finite_or(f.lod_distance_m, 0.0f), 0.0f)},
        .blade0 = {std::max(f.min_height_m, 0.0f), std::max(f.max_height_m, 0.0f), std::max(f.width_m, 0.0f),
                   std::clamp(f.bend, 0.0f, 1.0f)},
        .blade1 = {std::clamp(f.far_keep, 0.01f, 1.0f), std::clamp(f.ground_blend, 0.0f, 1.0f), std::clamp(f.root_ao, 0.0f, 1.0f),
                   std::clamp(f.roughness, 0.04f, 1.0f)},
        .base_color = {f.base_color[0], f.base_color[1], f.base_color[2], std::clamp(f.color_variation, 0.0f, 1.0f)},
        .tip_color = {f.tip_color[0], f.tip_color[1], f.tip_color[2], std::clamp(f.translucency, 0.0f, 1.0f)},
        .clump = {std::max(f.clump_size_m, 0.01f), std::clamp(f.clump_strength, 0.0f, 1.0f), std::max(f.patch_size_m, 0.01f),
                  std::clamp(f.patch_coverage, 0.0f, 1.0f)},
        .rules = {f.min_normal_y, f.min_altitude_m, f.max_altitude_m, std::max(f.wind_response, 0.0f)},
        .layer_density = {{{f.layer_density[0], f.layer_density[1], f.layer_density[2], f.layer_density[3]},
                           {f.layer_density[4], f.layer_density[5], f.layer_density[6], f.layer_density[7]}}},
        .info = {f.seed, std::min(terrain.layer_count, PbrTerrainData::kMaxLayers),
                 terrain.splatmaps[1].is_valid() ? 2u : (terrain.splatmaps[0].is_valid() ? 1u : 0u),
                 terrain.macro_albedo.is_valid() ? 1u : 0u},
        .caps = {near_cap, max_blades - near_cap, rt_valid ? 1u : 0u, 0u},
        .terrain_origin = {terrain.origin[0], terrain.origin[1], terrain.origin[2], spacing_m},
        .terrain_extent = {static_cast<f32>(terrain.width - 1u) * spacing_m, static_cast<f32>(terrain.depth - 1u) * spacing_m,
                           static_cast<f32>(terrain.width), static_cast<f32>(terrain.depth)},
        .terrain_misc = {terrain.macro_tint_strength, 0.0f, 0.0f, 0.0f},
        .wind = grass_wind(data->wind),
        .prev_wind = grass_wind(data->prev_wind),
        .interact = {std::max(finite_or(data->delta_time_s, 0.0f), 0.0f), std::max(f.recover_time_s, 1e-3f),
                     std::max(data->wind.interaction_strength, 0.0f),
                     static_cast<f32>(std::min<usize>(data->interactors.size(), kMaxFoliageInteractors))},
        .rt_window = {window[0], window[1], rt_window[0], rt_window[1]},
        .shape = {std::clamp(finite_or(f.tip_taper, 0.6f), 0.05f, 4.0f), std::clamp(finite_or(f.rest_lean, 0.0f), 0.0f, 1.0f),
                  std::clamp(finite_or(f.clump_tightness, 0.0f), 0.0f, 1.0f), std::max(finite_or(f.macro_scale_m, 12.0f), 0.1f)},
        .root_color = {f.root_color[0], f.root_color[1], f.root_color[2],
                       std::clamp(finite_or(f.root_ground_inherit, 1.0f), 0.0f, 1.0f)},
        .macro_color = {f.macro_color[0], f.macro_color[1], f.macro_color[2],
                        std::clamp(finite_or(f.macro_strength, 0.0f), 0.0f, 1.0f)},
        .backlight = {f.backlight_color[0], f.backlight_color[1], f.backlight_color[2],
                      std::clamp(finite_or(f.backlight, 0.0f), 0.0f, 2.0f)},
        .to_sun = {data->to_sun[0], data->to_sun[1], data->to_sun[2], 0.0f},
    };
    for (usize i = 0; i < std::min<usize>(data->interactors.size(), kMaxFoliageInteractors); ++i) {
        const auto& it = data->interactors[i];
        c.interactors[i] = {it.position[0], it.position[1], it.position[2], std::max(it.radius, 0.0f)};
    }
    auto cb = ctx.ubo.upload(ctx.device, as_bytes(c));
    if (!cb) return std::unexpected(cb.error());

    // Interaction RT: previous -> current, then the draws read the current one.
    const u32 next = 1u - rt_cur;
    cmd.set_compute_pipeline(cs_interaction);
    cmd.set_uniform_buffer(0, 0, cb->buffer, cb->offset_bytes, cb->size_bytes);
    cmd.set_texture(0, 1, rt[rt_cur]);
    cmd.set_storage_texture(0, 2, rt[next]);
    cmd.dispatch(groups_of(kGrassInteractionRes, 8u), groups_of(kGrassInteractionRes, 8u), 1u, "grass_interaction");
    rt_cur = next;
    rt_valid = true;
    rt_window = window;

    // Placement: reset -> generate -> finalize (indirect args).
    cmd.set_compute_pipeline(cs_reset);
    cmd.set_storage_buffer(0, 8, counters);
    cmd.dispatch(1u, 1u, 1u);
    cmd.set_compute_pipeline(cs_generate);
    cmd.set_uniform_buffer(0, 0, cb->buffer, cb->offset_bytes, cb->size_bytes);
    cmd.set_texture(0, 1, terrain.heights);
    cmd.set_texture(0, 2, terrain.splatmaps[0].is_valid() ? terrain.splatmaps[0] : ctx.white);
    cmd.set_texture(0, 3, terrain.splatmaps[1].is_valid() ? terrain.splatmaps[1] : ctx.white);
    cmd.set_texture(0, 4, terrain.macro_albedo.is_valid() ? terrain.macro_albedo : ctx.white);
    cmd.set_texture(0, 5, terrain.layer_count > 0u && terrain.layer_albedo_height.is_valid() ? terrain.layer_albedo_height
                                                                                             : ctx.fallback_layers);
    cmd.set_sampler(0, 6, ctx.clamp_sampler);
    cmd.set_storage_buffer(0, 7, blades);
    cmd.set_storage_buffer(0, 8, counters);
    cmd.set_storage_buffer(0, 9, args);
    cmd.dispatch(groups_of(grid.dim, 8u), groups_of(grid.dim, 8u), 1u, "grass_generate");
    cmd.set_compute_pipeline(cs_finalize);
    cmd.set_uniform_buffer(0, 0, cb->buffer, cb->offset_bytes, cb->size_bytes);
    cmd.set_storage_buffer(0, 8, counters);
    cmd.set_storage_buffer(0, 9, args);
    cmd.dispatch(1u, 1u, 1u);

    const bool emissive = targets.emissive.is_valid();
    std::vector<rhi::TextureHandle> colors = {targets.albedo, targets.normal, targets.roughness_metallic, targets.velocity};
    if (emissive) colors.push_back(targets.emissive);
    std::vector<rhi::ClearColor> loads(colors.size(), rhi::ClearColor{.should_clear = false});
    cmd.begin_render_pass({.color_targets = std::move(colors), .clear_colors = std::move(loads),
                           .depth_target = targets.depth, .clear_depth = false, .width = w, .height = h,
                           .debug_name = "grass_gbuffer"});
    cmd.set_pipeline(emissive ? gbuffer_pso : gbuffer_legacy_pso);
    cmd.set_uniform_buffer(0, 0, cb->buffer, cb->offset_bytes, cb->size_bytes);
    cmd.set_storage_buffer(0, 1, blades);
    cmd.set_texture(0, 2, rt[rt_cur]);
    cmd.set_index_buffer(index_buffer, 0, true);
    for (u32 lod = 0; lod < 2u; ++lod) {
        const GrassDrawGpu d{.info = {lod == 0u ? 0u : near_cap, lod == 0u ? kGrassNearSegments : kGrassFarSegments, 0u, 0u}};
        auto dc = ctx.ubo.upload(ctx.device, as_bytes(d));
        if (!dc) {
            cmd.end_render_pass();
            return std::unexpected(dc.error());
        }
        cmd.set_uniform_buffer(0, 3, dc->buffer, dc->offset_bytes, dc->size_bytes);
        cmd.draw_indexed_indirect(args, static_cast<u64>(lod) * 5u * sizeof(u32), 1u);
    }
    cmd.end_render_pass();

    const auto free_slot = std::find(stats_seq.begin(), stats_seq.end(), 0u);
    if (free_slot != stats_seq.end()) {
        const usize slot = static_cast<usize>(free_slot - stats_seq.begin());
        cmd.copy_buffer(counters, stats_staging[slot], 4u * sizeof(u32));
        *free_slot = stats_next_seq++;
        stats_recorded_at[slot] = ctx.device.last_submission_id();
        stats_cells[slot] = grid.dim * grid.dim;
    }
    return {};
}

GrassStats GrassPassState::read_stats(rhi::IRhiDevice& device) {
    if (!initialized) return {};
    for (;;) {
        u64 best = 0;
        usize slot = 0;
        for (usize i = 0; i < stats_seq.size(); ++i) {
            if (stats_seq[i] != 0u && (best == 0u || stats_seq[i] < best)) {
                best = stats_seq[i];
                slot = i;
            }
        }
        if (best == 0u || device.last_submission_id() <= stats_recorded_at[slot]) break;
        std::array<u32, 4> raw{};
        auto ready = device.read_buffer(stats_staging[slot], std::span<u8>(reinterpret_cast<u8*>(raw.data()), sizeof(raw)));
        if (!ready || !*ready) break;
        stats_seq[slot] = 0;
        const u32 near_cap = grass_near_capacity(blade_capacity);
        last_stats = {.near_blades = std::min(raw[0], near_cap),
                      .far_blades = std::min(raw[1], blade_capacity - near_cap),
                      .dropped = raw[2],
                      .grid_cells = stats_cells[slot],
                      .valid = true};
    }
    return last_stats;
}

} // namespace pbr_detail

void PbrPipeline::set_grass(std::optional<PbrGrassData> grass) {
    impl_->grass.data = std::move(grass);
}

GrassStats PbrPipeline::last_grass_stats(rhi::IRhiDevice& device) {
    return impl_ ? impl_->grass.read_stats(device) : GrassStats{};
}

} // namespace yr::render

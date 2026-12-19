// ECR-G03 foliage passes: pipelines (created on first use), the per-frame G-Buffer sequence
// (phase-1 cull -> draw -> Hi-Z -> phase-2 cull -> draw), CSM caster draws and stats readback.
#include "pbr_internal.hpp"
#include "pbr_shader_utils.hpp"

#include "yunreal/core/log.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <utility>

namespace yr::render {

namespace pbr_detail {

namespace {

using BK = rhi::BindingKind;

[[nodiscard]] FoliageWindGpu wind_gpu(const FoliageWindState& w, usize interactor_count) {
    const f32 len = std::sqrt(w.direction[0] * w.direction[0] + w.direction[1] * w.direction[1]);
    const bool ok = std::isfinite(len) && len > 1e-4f;
    return FoliageWindGpu{
        .dir_strength = {ok ? w.direction[0] / len : 1.0f, ok ? w.direction[1] / len : 0.0f, std::max(w.strength, 0.0f),
                         std::max(w.gust_strength, 0.0f)},
        .offset_time = {w.scroll_offset[0], w.scroll_offset[1], w.time_s, std::max(w.turbulence_scale_m, 0.01f)},
        .params = {std::max(w.interaction_strength, 0.0f),
                   static_cast<f32>(std::min<usize>(interactor_count, kMaxFoliageInteractors)),
                   static_cast<f32>((w.hierarchy_motion ? 1u : 0u) | (w.animated_normals ? 2u : 0u)),
                   static_cast<f32>(std::min(w.debug_view, 2u))},
    };
}

void copy_interactors(const std::vector<FoliageInteractor>& src, std::array<std::array<f32, 4>, kMaxFoliageInteractors>& dst) {
    for (usize i = 0; i < std::min<usize>(src.size(), kMaxFoliageInteractors); ++i) {
        dst[i] = {src[i].position[0], src[i].position[1], src[i].position[2], std::max(src[i].radius, 0.0f)};
    }
}

} // namespace

FoliageFrameConstantsGpu make_foliage_frame(const PbrFoliageData& data, const PbrCameraData& camera,
                                            const std::array<f32, 16>& view_proj,
                                            const std::array<f32, 16>& prev_view_proj) {
    const u32 w = std::max(camera.width, 1u);
    const u32 h = std::max(camera.height, 1u);
    const bool taa = camera.jitter[0] != 0.0f || camera.jitter[1] != 0.0f;
    FoliageFrameConstantsGpu c{
        .view_proj = view_proj,
        .prev_view_proj = prev_view_proj,
        .jitter_inv_res = {camera.jitter[0], camera.jitter[1], 1.0f / static_cast<f32>(w), 1.0f / static_cast<f32>(h)},
        .camera_pos = {camera.position[0], camera.position[1], camera.position[2],
                       static_cast<f32>(camera.frame_index % 64u)},
        .frame_flags = {taa ? 1.0f : 0.0f, static_cast<f32>(data.instance_count), 0.0f, 0.0f},
        .wind = wind_gpu(data.wind, data.interactors.size()),
        .prev_wind = wind_gpu(data.prev_wind, data.prev_interactors.size()),
    };
    copy_interactors(data.interactors, c.interactors);
    copy_interactors(data.prev_interactors, c.prev_interactors);
    return c;
}

Result<void> FoliagePassState::ensure_initialized(rhi::IRhiDevice& device, bool reversed_z_depth) {
    if (initialized) {
        return {};
    }
    if (init_error) {
        return std::unexpected(*init_error); // failed once: never recompile every frame
    }
    auto keep = std::move(data); // init_pipelines' failure path destroys the whole state
    auto r = init_pipelines(device, reversed_z_depth);
    data = std::move(keep);
    if (!r) {
        init_error = r.error();
        log_warn("Foliage disabled: pipeline initialization failed (" + describe(r.error()) + ")");
    }
    return r;
}

Result<void> FoliagePassState::init_pipelines(rhi::IRhiDevice& device, bool reversed_z_depth) {
    reversed_z = reversed_z_depth;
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
        {"foliage_gbuffer.slang", "vs_main", rhi::ShaderStage::Vertex},          // 0
        {"foliage_gbuffer.slang", "fs_main", rhi::ShaderStage::Fragment},        // 1
        {"foliage_gbuffer.slang", "fs_main_legacy", rhi::ShaderStage::Fragment}, // 2
        {"foliage_shadow.slang", "vs_main", rhi::ShaderStage::Vertex},           // 3
        {"foliage_shadow.slang", "fs_main", rhi::ShaderStage::Fragment},         // 4
        {"foliage_cull.slang", "cs_reset", rhi::ShaderStage::Compute},           // 5
        {"foliage_cull.slang", "cs_cull", rhi::ShaderStage::Compute},            // 6
        {"foliage_cull.slang", "cs_cull_late", rhi::ShaderStage::Compute},       // 7
        {"foliage_cull.slang", "cs_cull_shadow", rhi::ShaderStage::Compute},     // 8
        {"foliage_cull.slang", "cs_build_args", rhi::ShaderStage::Compute},      // 9
        {"../meshlet/hiz_build.slang", "cs_hiz_copy", rhi::ShaderStage::Compute}, // 10
        {"../meshlet/hiz_build.slang", "cs_hiz_down", rhi::ShaderStage::Compute}, // 11
    };
    for (const Entry& e : kEntries) {
        auto sh = compile_pbr_shader(device, **compiler, *dir, e.file, e.entry, e.stage,
                                     std::string("pbr_foliage_") + e.entry, reversed_z);
        if (!sh) return fail(sh.error());
        shaders.push_back(*sh);
    }
    const auto& sh = shaders;
    const std::vector<rhi::ResourceBindingDesc> raster = {
        foliage_bind(0, BK::ConstantBuffer), foliage_bind(1, BK::ConstantBuffer), foliage_bind(2, BK::StorageBufferSrv),
        foliage_bind(3, BK::StorageBufferSrv), foliage_bind(4, BK::TextureSrv), foliage_bind(5, BK::TextureSrv),
        foliage_bind(6, BK::TextureSrv), foliage_bind(7, BK::Sampler), foliage_bind(8, BK::StorageBufferSrv)};
    const auto depth_cmp = reversed_z ? rhi::CompareOp::GreaterOrEqual : rhi::CompareOp::LessOrEqual;
    const auto graphics = [&](rhi::PipelineHandle& dst, rhi::ShaderHandle vs, rhi::ShaderHandle fs,
                              std::vector<rhi::Format> formats, const char* name) -> Result<void> {
        auto p = device.create_graphics_pipeline({.vertex_shader = vs, .fragment_shader = fs,
                                                  .vertex_attributes = foliage_vertex_attributes(), .bindings = raster,
                                                  .vertex_stride_bytes = sizeof(FoliageVertex),
                                                  .color_formats = std::move(formats),
                                                  .depth_format = rhi::Format::D32_FLOAT, .cull_back = false,
                                                  .debug_name = name, .depth_compare = depth_cmp});
        if (!p) return std::unexpected(p.error());
        dst = *p;
        return {};
    };
    if (auto r = graphics(gbuffer_pso, sh[0], sh[1], foliage_gbuffer_formats(true), "pbr_foliage_gbuffer_pso"); !r) return fail(r.error());
    if (auto r = graphics(gbuffer_legacy_pso, sh[0], sh[2], foliage_gbuffer_formats(false), "pbr_foliage_gbuffer_legacy_pso"); !r) {
        return fail(r.error());
    }
    auto sp = device.create_graphics_pipeline({.vertex_shader = sh[3], .fragment_shader = sh[4],
                                               .vertex_attributes = foliage_vertex_attributes(false),
                                               .bindings = {foliage_bind(0, BK::ConstantBuffer), foliage_bind(1, BK::ConstantBuffer),
                                                            foliage_bind(2, BK::StorageBufferSrv), foliage_bind(3, BK::StorageBufferSrv),
                                                            foliage_bind(4, BK::TextureSrv), foliage_bind(7, BK::Sampler),
                                                            foliage_bind(8, BK::StorageBufferSrv)},
                                               .vertex_stride_bytes = sizeof(FoliageVertex), .color_formats = {},
                                               .depth_format = rhi::Format::D32_FLOAT, .cull_back = false,
                                               .debug_name = "pbr_foliage_shadow_pso",
                                               .depth_compare = rhi::CompareOp::LessOrEqual, // CSM stays standard Z
                                               .depth_bias = 100, .slope_scaled_depth_bias = 1.5f});
    if (!sp) return fail(sp.error());
    shadow_pso = *sp;
    const std::vector<rhi::ResourceBindingDesc> cull_all = {
        foliage_bind(0, BK::ConstantBuffer), foliage_bind(1, BK::StorageBufferSrv), foliage_bind(2, BK::StorageBufferSrv),
        foliage_bind(3, BK::StorageBufferUav), foliage_bind(4, BK::StorageBufferUav), foliage_bind(5, BK::TextureSrv)};
    const auto compute = [&](rhi::ComputePipelineHandle& dst, rhi::ShaderHandle cs, std::vector<rhi::ResourceBindingDesc> b,
                             const char* name) -> Result<void> {
        auto p = device.create_compute_pipeline({.compute_shader = cs, .bindings = std::move(b), .debug_name = name});
        if (!p) return std::unexpected(p.error());
        dst = *p;
        return {};
    };
    std::vector<rhi::ResourceBindingDesc> shadow_cull = cull_all;
    shadow_cull.pop_back(); // no Hi-Z
    const Result<void> computes[] = {
        compute(cs_reset, sh[5], {foliage_bind(0, BK::ConstantBuffer), foliage_bind(4, BK::StorageBufferUav)}, "pbr_foliage_reset"),
        compute(cs_cull, sh[6], cull_all, "pbr_foliage_cull"),
        compute(cs_cull_late, sh[7], cull_all, "pbr_foliage_cull_late"),
        compute(cs_cull_shadow, sh[8], shadow_cull, "pbr_foliage_cull_shadow"),
        compute(cs_build_args, sh[9], {foliage_bind(0, BK::ConstantBuffer), foliage_bind(4, BK::StorageBufferUav),
                                       foliage_bind(6, BK::StorageBufferUav), foliage_bind(7, BK::StorageBufferSrv)},
                "pbr_foliage_build_args"),
        compute(cs_hiz_copy, sh[10], {foliage_bind(0, BK::ConstantBuffer), foliage_bind(1, BK::TextureSrv), foliage_bind(3, BK::TextureUav)},
                "pbr_foliage_hiz_copy"),
        compute(cs_hiz_down, sh[11], {foliage_bind(0, BK::ConstantBuffer), foliage_bind(2, BK::TextureSrv), foliage_bind(3, BK::TextureUav)},
                "pbr_foliage_hiz_down"),
    };
    for (const auto& res : computes) {
        if (!res) return fail(res.error());
    }
    if (auto r = init_impostor(device, **compiler, *dir); !r) return fail(r.error());
    const std::array<u32, 6> quad = {0u, 1u, 2u, 0u, 2u, 3u};
    auto ib = device.create_buffer({.size_bytes = sizeof(quad), .index_buffer = true, .debug_name = "pbr_foliage_quad_ib"});
    if (!ib) return fail(ib.error());
    quad_ib = *ib;
    if (auto r = device.upload_buffer(quad_ib, std::span<const u8>(reinterpret_cast<const u8*>(quad.data()), sizeof(quad)));
        !r) {
        return fail(r.error());
    }
    const std::array<u32, 8> no_pivot = {kNoFoliagePivot, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
    auto pb = device.create_buffer({.size_bytes = sizeof(no_pivot), .storage_buffer = true, .debug_name = "pbr_foliage_pivot_dummy"});
    if (!pb) return fail(pb.error());
    pivot_dummy = *pb;
    if (auto r = device.upload_buffer(pivot_dummy, std::span<const u8>(reinterpret_cast<const u8*>(no_pivot.data()), sizeof(no_pivot)));
        !r) {
        return fail(r.error());
    }
    initialized = true;
    return {};
}

void FoliagePassState::destroy(rhi::IRhiDevice& device) {
    for (rhi::PipelineHandle* p : {&gbuffer_pso, &gbuffer_legacy_pso, &shadow_pso, &impostor_pso, &impostor_legacy_pso,
                                   &impostor_shadow_pso, &bake_pso}) {
        if (p->is_valid()) device.destroy_pipeline(*p);
        *p = {};
    }
    for (rhi::ComputePipelineHandle* p : {&cs_reset, &cs_cull, &cs_cull_late, &cs_cull_shadow, &cs_build_args,
                                          &cs_hiz_copy, &cs_hiz_down, &cs_impostor_dilate, &cs_impostor_down}) {
        if (p->is_valid()) device.destroy_compute_pipeline(*p);
        *p = {};
    }
    for (auto s : shaders) device.destroy_shader(s);
    shaders.clear();
    for (rhi::BufferHandle* b : {&quad_ib, &pivot_dummy, &lists, &counters, &args, &stats_staging[0], &stats_staging[1], &stats_staging[2]}) {
        if (b->is_valid()) device.destroy_buffer(*b);
        *b = {};
    }
    if (hiz.is_valid()) device.destroy_texture(hiz);
    *this = FoliagePassState{};
}

bool FoliagePassState::drawable() const noexcept {
    if (!data.has_value() || !data->instances.is_valid() || data->instance_count == 0u || data->species.empty() ||
        data->species.size() > kMaxFoliageSpecies) {
        return false;
    }
    // Species ranges must lie inside the instance buffer (the cull shader re-checks every write).
    return std::all_of(data->species.begin(), data->species.end(), [&](const PbrFoliageSpecies& s) {
        return static_cast<u64>(s.first_instance) + s.instance_count <= data->instance_count;
    });
}

namespace {

[[nodiscard]] FoliageDrawConstantsGpu draw_constants(const rhi::IRhiDevice& device, const PbrFoliageSpecies& s,
                                                     const FoliageDrawRef& d, const std::array<f32, 4>& ends) {
    FoliageDrawConstantsGpu c{};
    const PbrMaterialData* m = d.mesh != nullptr ? &d.mesh->parts[d.part].material
                                                 : (s.lod0.parts.empty() ? nullptr : &s.lod0.parts[0].material);
    // Mesh casters span [0, impostor transition): no fade-in, the fade-out meets the impostor casters.
    // Impostor-only cascades draw every caster as an impostor, from distance 0.
    const bool no_fade_in = d.lod == 0u || (d.shadow && (d.mesh != nullptr || d.impostor_only));
    c.lod_params = {no_fade_in ? -1.0f : ends[d.lod - 1u], ends[d.lod], ends[3], 0.0f};
    if (m != nullptr) {
        c.base_color = m->base_color_factor;
        // MASK keeps its cutoff and BLEND is tested for coverage (resolved by TAA) like the impostor
        // bake; the impostor atlas itself is always tested at 0.5.
        c.pbr_params = {m->metallic_factor, m->roughness_factor, m->normal_tex.is_valid() ? m->normal_scale : 0.0f,
                        d.mesh != nullptr ? m->coverage_cutoff() : 0.5f};
        c.uv_matrix = {m->uv_transform[0], m->uv_transform[1], m->uv_transform[2], m->uv_transform[3]};
        c.uv_offset = {m->uv_transform[4], m->uv_transform[5], 0.0f, 0.0f};
        c.lod_params[3] = m->translucency;
        const bool colors = d.mesh != nullptr && d.mesh->has_colors;
        c.draw_info[1] = (colors ? 1u : 0u) | (m->trust_winding ? 2u : 0u) | (m->double_sided ? 4u : 0u) |
                         (is_bc5(device, m->normal_tex) != 0u ? 8u : 0u);
    }
    if (d.mesh == nullptr) c.base_color = {1.0f, 1.0f, 1.0f, 1.0f}; // baked into the impostor atlas
    c.draw_info[0] = d.list_offset;
    c.draw_info[2] = d.lod;
    if (d.mesh != nullptr && s.pivot_wind && d.mesh->pivots.is_valid() && d.mesh->pivot_base > 0u &&
        (d.mesh->pivot_base & 3u) == 0u) {
        c.draw_info[1] |= 16u;
        c.draw_info[3] = d.mesh->pivot_base;
    }
    c.species0 = {std::max(s.bounds.height, 1e-3f), s.trunk_sway, s.branch_flutter, s.leaf_jitter};
    c.species1 = {s.bounds.center[0], s.bounds.center[1], s.bounds.center[2], s.bounds.radius};
    // Static from the LOD1 -> impostor cross-fade on: the impostor meets a mesh that no longer sways.
    const auto band = foliage::wind_lod_band(ends[0], ends[1], ends[3], foliage_has_impostor(s));
    c.wind_lod = {band[0], band[1], 0.0f, 0.0f};
    return c;
}

} // namespace

/// Records the draws of `group` (phase or cascade) from `draws` with the bound frame constants.
static Result<void> record_draws(FoliageContext& ctx, rhi::IRhiCommandList& cmd, FoliagePassState& st,
                                 const std::vector<FoliageDrawRef>& draws, u32 group, const BufferSlice& frame,
                                 rhi::PipelineHandle mesh_pso, rhi::PipelineHandle impostor_pso, u32& issued) {
    rhi::PipelineHandle bound{};
    for (const FoliageDrawRef& d : draws) {
        if (d.group != group) continue;
        const PbrFoliageSpecies& s = st.data->species[d.species];
        const rhi::PipelineHandle pso = d.mesh != nullptr ? mesh_pso : impostor_pso;
        if (!pso.is_valid()) continue;
        if (!(pso == bound)) {
            cmd.set_pipeline(pso);
            bound = pso;
        }
        auto cb = ctx.ubo.upload(ctx.device, as_bytes(draw_constants(ctx.device, s, d, foliage_lod_ends(s))));
        if (!cb) return std::unexpected(cb.error());
        cmd.set_uniform_buffer(0, 0, frame.buffer, frame.offset_bytes, frame.size_bytes);
        cmd.set_uniform_buffer(0, 1, cb->buffer, cb->offset_bytes, cb->size_bytes);
        cmd.set_storage_buffer(0, 2, st.data->instances, 0,
                               static_cast<u64>(st.data->instance_count) * sizeof(FoliageInstance));
        cmd.set_storage_buffer(0, 3, st.lists);
        if (d.mesh != nullptr) {
            const PbrMaterialData& m = d.mesh->parts[d.part].material;
            cmd.set_texture(0, 4, m.albedo_tex.is_valid() ? m.albedo_tex : ctx.white);
            cmd.set_texture(0, 5, m.normal_tex.is_valid() ? m.normal_tex : ctx.flat_normal);
            cmd.set_texture(0, 6, m.metallic_roughness_tex.is_valid() ? m.metallic_roughness_tex : ctx.white);
            cmd.set_vertex_buffer(0, d.mesh->vertex_buffer, 0);
            cmd.set_index_buffer(d.mesh->index_buffer, 0, true);
            cmd.set_storage_buffer(0, 8, d.mesh->pivots.is_valid() ? d.mesh->pivots : st.pivot_dummy);
        } else {
            cmd.set_texture(0, 4, s.impostor.albedo_alpha);
            cmd.set_texture(0, 5, s.impostor.normal_thickness);
            cmd.set_texture(0, 6, ctx.white);
            cmd.set_index_buffer(st.quad_ib, 0, true);
            if (!d.shadow) cmd.set_storage_buffer(0, 8, st.pivot_dummy); // camera impostor layout has binding 8
        }
        cmd.set_sampler(0, 7, ctx.sampler);
        cmd.draw_indexed_indirect(st.args, static_cast<u64>(d.arg) * 5u * sizeof(u32), 1u);
        ++issued;
    }
    return {};
}

Result<void> FoliagePassState::render_gbuffer(FoliageContext& ctx, rhi::IRhiCommandList& cmd,
                                              const PbrCameraData& camera, const PbrGbufferTargets& targets) {
    if (!drawable()) return {};
    if (!ensure_initialized(ctx.device, ctx.reversed_z)) return {}; // warned once; draw the frame without foliage
    auto r = record_gbuffer(ctx, cmd, camera, targets);
    // Closes one frame's draw counts, also on errors (a failed frame never adds to the next one).
    // The default graph records the shadow cascades before the G-Buffer; a graph that records them
    // after would report its shadow draws one frame late (same steady-state value).
    last_frame_draws = std::exchange(frame_draws, {});
    if (!r) return r;
    record_stats_copy(ctx.device, cmd);
    return {};
}

Result<void> FoliagePassState::record_gbuffer(FoliageContext& ctx, rhi::IRhiCommandList& cmd,
                                              const PbrCameraData& camera, const PbrGbufferTargets& targets) {
    if (auto r = prepare_frame(ctx.device); !r) return r;
    ++frame;
    const auto fc = make_foliage_frame(*data, camera, camera.view_proj, camera.prev_view_proj);
    auto frame_cb = ctx.ubo.upload(ctx.device, as_bytes(fc));
    if (!frame_cb) return std::unexpected(frame_cb.error());
    const bool emissive = targets.emissive.is_valid();
    for (u32 phase = 0; phase < 2u; ++phase) {
        if (phase == 1u) {
            // Hi-Z of everything drawn so far (meshes, terrain, phase-1 foliage): phase-2 re-test
            // input now, phase-1 input of the next frame.
            if (auto r = build_hiz(ctx, cmd, camera, targets.depth); !r) return r;
        }
        if (auto r = cull_camera(ctx, cmd, camera, phase); !r) return r;
        std::vector<rhi::TextureHandle> colors = {targets.albedo, targets.normal, targets.roughness_metallic,
                                                  targets.velocity};
        if (emissive) colors.push_back(targets.emissive);
        std::vector<rhi::ClearColor> loads(colors.size(), rhi::ClearColor{.should_clear = false});
        cmd.begin_render_pass({.color_targets = std::move(colors), .clear_colors = std::move(loads),
                               .depth_target = targets.depth, .clear_depth = false,
                               .width = std::max(camera.width, 1u), .height = std::max(camera.height, 1u),
                               .debug_name = phase == 0u ? "foliage_gbuffer" : "foliage_gbuffer_late"});
        auto r = record_draws(ctx, cmd, *this, camera_draws, phase, *frame_cb,
                              emissive ? gbuffer_pso : gbuffer_legacy_pso,
                              emissive ? impostor_pso : impostor_legacy_pso, frame_draws[0]);
        cmd.end_render_pass();
        if (!r) return r;
    }
    return {};
}

Result<void> FoliagePassState::render_shadow(FoliageContext& ctx, rhi::IRhiCommandList& cmd, const PbrCameraData& camera,
                                             const std::array<f32, 16>& light_view_proj,
                                             const std::array<f32, 3>& sun_direction, rhi::TextureHandle shadow_array,
                                             u32 cascade) {
    if (!drawable() || !initialized || shadow_draws.empty() || cascade >= kFoliageCascades) return {};
    auto fc = make_foliage_frame(*data, camera, light_view_proj, light_view_proj);
    // No temporal resolve in the cascades: fixed dither (frame 0) and no hashed-alpha TAA flag.
    fc.camera_pos[3] = 0.0f;
    fc.frame_flags[0] = 0.0f;
    const f32 len = std::sqrt(sun_direction[0] * sun_direction[0] + sun_direction[1] * sun_direction[1] +
                              sun_direction[2] * sun_direction[2]);
    fc.light_dir = std::isfinite(len) && len > 1e-6f
                       ? std::array<f32, 4>{-sun_direction[0] / len, -sun_direction[1] / len, -sun_direction[2] / len, 0.0f}
                       : std::array<f32, 4>{0.0f, 1.0f, 0.0f, 0.0f};
    auto frame_cb = ctx.ubo.upload(ctx.device, as_bytes(fc));
    if (!frame_cb) return std::unexpected(frame_cb.error());
    cmd.begin_render_pass({.depth_target = shadow_array, .clear_depth = false,
                           .debug_name = "foliage_shadow_" + std::to_string(cascade), .depth_array_slice = cascade});
    auto r = record_draws(ctx, cmd, *this, shadow_draws, cascade, *frame_cb, shadow_pso, impostor_shadow_pso,
                          frame_draws[1]);
    cmd.end_render_pass();
    return r;
}

void FoliagePassState::reset_stats() noexcept {
    last_stats = {};
    frame_draws = {};
    last_frame_draws = {};
    stats_seq.fill(0u); // in-flight copies of the old data are dropped, their slots reused later
}

FoliageStats FoliagePassState::read_stats(rhi::IRhiDevice& device) {
    if (!drawable()) return {}; // nothing rendered (no data, zero instances): never a stale valid
    std::array<u32, kFoliageCounterCount> raw{};
    // Oldest slot first; stop at the first one still in an open or in-flight command list.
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
        auto ready = device.read_buffer(stats_staging[slot], std::span<u8>(reinterpret_cast<u8*>(raw.data()), sizeof(raw)));
        if (!ready || !*ready) break;
        stats_seq[slot] = 0;
        FoliageStats s{.total_instances = data ? data->instance_count : 0u, .valid = true};
        for (u32 lod = 0; lod < kFoliageLodCount; ++lod) {
            for (u32 sp = 0; sp < kMaxFoliageSpecies; ++sp) {
                s.lod_instances[lod] += raw[foliage_camera_counter(0, lod, sp)] + raw[foliage_camera_counter(1, lod, sp)];
            }
        }
        s.visible_instances = raw[kFoliageCounterVisible] + raw[kFoliageCounterVisible + 1u];
        s.phase1_rejected = raw[kFoliageCounterRejected];
        s.phase2_recovered = raw[kFoliageCounterVisible + 1u];
        for (u32 i = kFoliageCounterShadow; i < kFoliageCounterCount; ++i) s.shadow_casters += raw[i];
        last_stats = s;
    }
    last_stats.camera_draw_calls = last_frame_draws[0];
    last_stats.shadow_draw_calls = last_frame_draws[1];
    return last_stats;
}

} // namespace pbr_detail

pbr_detail::FoliageContext PbrPipeline::Impl::foliage_context(rhi::IRhiDevice& device) noexcept {
    return {.device = device, .ubo = ubo_arena, .storage = instance_arena, .sampler = linear_repeat_sampler,
            .white = fallback_white_tex, .flat_normal = fallback_normal_tex, .reversed_z = desc.reversed_z};
}

void PbrPipeline::set_foliage(std::optional<PbrFoliageData> foliage) {
    auto& st = impl_->foliage;
    // Called every frame; new instance data (scene change, rebuild, hide) starts the counters over
    // so no readback of the old data is reported against it.
    const bool same_instances = foliage.has_value() && st.data.has_value() &&
                                foliage->instances == st.data->instances &&
                                foliage->instance_count == st.data->instance_count;
    if (!same_instances) st.reset_stats();
    st.data = std::move(foliage);
}

FoliageStats PbrPipeline::last_foliage_stats(rhi::IRhiDevice& device) {
    return impl_ ? impl_->foliage.read_stats(device) : FoliageStats{};
}

} // namespace yr::render

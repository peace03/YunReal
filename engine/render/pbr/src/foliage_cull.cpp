// ECR-G03 foliage GPU culling: per-frame draw tables, the species table, culling dispatches
// (camera phase 1/2, CSM casters), the persistent Hi-Z and the fixed-count indirect arguments.
#include "pbr_internal.hpp"
#include "pbr_shader_utils.hpp"

#include <algorithm>
#include <cmath>

namespace yr::render::pbr_detail {

namespace {

[[nodiscard]] u32 groups_of(u32 count, u32 size) noexcept {
    return std::max((count + size - 1u) / size, 1u);
}


[[nodiscard]] const PbrFoliageMesh& lod_mesh(const PbrFoliageSpecies& s, u32 lod) noexcept {
    return (lod == 1u && !s.lod1.parts.empty()) ? s.lod1 : s.lod0;
}

[[nodiscard]] FoliageSpeciesGpu species_gpu(const PbrFoliageData& data, const PbrFoliageSpecies& s) {
    const bool imp = foliage_has_impostor(s);
    // Pivot wind bounds only need to know there are elements (their angle limits), not which.
    static constexpr std::array<FoliagePivotElement, 1> kAnyPivot{};
    const bool pivots = s.pivot_wind && (s.lod0.pivots.is_valid() || s.lod1.pivots.is_valid());
    const foliage::WindSpecies ws{.height = std::max(s.bounds.height, 1e-3f), .trunk_sway = s.trunk_sway,
                                  .branch_flutter = s.branch_flutter, .leaf_jitter = s.leaf_jitter,
                                  .pivots = pivots ? std::span<const FoliagePivotElement>(kAnyPivot) : std::span<const FoliagePivotElement>{},
                                  .radius = std::max(s.bounds.radius, 0.0f),
                                  .branch_reach = std::max(s.lod0.pivot_branch_reach, s.lod1.pivot_branch_reach),
                                  .leaf_reach = std::max(s.lod0.pivot_leaf_reach, s.lod1.pivot_leaf_reach)};
    // Sway grows with the instance scale; the interactor push radius does not.
    const f32 per_scale = std::max(foliage::wind_max_displacement(data.wind, {}, ws, 1.0f),
                                   foliage::wind_max_displacement(data.prev_wind, {}, ws, 1.0f));
    f32 push_radius = 0.0f;
    for (const auto* list : {&data.interactors, &data.prev_interactors}) {
        for (const auto& it : *list) push_radius = std::max(push_radius, it.radius);
    }
    const f32 istr = std::max(data.wind.interaction_strength, data.prev_wind.interaction_strength);
    const bool pushes = push_radius > 0.0f && istr > 0.0f;
    return FoliageSpeciesGpu{
        .lod_ends = foliage_lod_ends(s),
        .bounds = {s.bounds.center[0], s.bounds.center[1], s.bounds.center[2], std::max(s.bounds.radius, 0.0f)},
        .info = {s.first_instance, s.instance_count, (imp ? 1u : 0u) | (s.cast_shadows ? 2u : 0u), 0u},
        .margin = {pushes ? istr * 0.5f * push_radius : 0.0f,
                   per_scale + (pushes ? istr * 0.25f * ws.height : 0.0f), 0.0f, 0.0f},
    };
}

[[nodiscard]] Result<BufferSlice> upload_species(FoliageContext& ctx, const PbrFoliageData& data) {
    std::vector<FoliageSpeciesGpu> table;
    for (const auto& s : data.species) table.push_back(species_gpu(data, s));
    if (table.empty()) table.emplace_back();
    return ctx.storage.upload(ctx.device, std::span<const u8>(reinterpret_cast<const u8*>(table.data()),
                                                              table.size() * sizeof(FoliageSpeciesGpu)));
}

/// One uint4 per argument slot: counter, index count, first index, instance cap.
[[nodiscard]] Result<BufferSlice> upload_draw_table(FoliageContext& ctx, const FoliagePassState& st) {
    std::vector<std::array<u32, 4>> table(std::max(st.arg_capacity, 1u));
    for (const auto* draws : {&st.camera_draws, &st.shadow_draws}) {
        for (const auto& d : *draws) {
            const PbrFoliageSpecies& s = st.data->species[d.species];
            u32 count = 6u;
            u32 first = 0u;
            if (d.mesh != nullptr) {
                count = d.mesh->parts[d.part].index_count;
                first = d.mesh->parts[d.part].first_index;
            }
            table[d.arg] = {d.counter, count, first, s.instance_count};
        }
    }
    return ctx.storage.upload(ctx.device, std::span<const u8>(reinterpret_cast<const u8*>(table.data()),
                                                              table.size() * sizeof(table[0])));
}

[[nodiscard]] FoliageCullConstantsGpu base_constants(const FoliagePassState& st, const PbrCameraData& camera) {
    FoliageCullConstantsGpu c{};
    c.frustum_view_proj = camera.view_proj;
    c.planes = extract_planes(camera.view_proj);
    c.camera = {camera.position[0], camera.position[1], camera.position[2], 0.0f};
    c.counts = {st.data->instance_count, st.hiz_width, st.hiz_height, st.hiz_mips};
    c.params2 = {0u, static_cast<u32>(std::min<usize>(st.data->species.size(), kMaxFoliageSpecies)), 0u, 0u};
    return c;
}

void bind_cull(FoliageContext& ctx, rhi::IRhiCommandList& cmd, const FoliagePassState& st, const BufferSlice& cb,
               const BufferSlice& species) {
    cmd.set_uniform_buffer(0, 0, cb.buffer, cb.offset_bytes, cb.size_bytes);
    cmd.set_storage_buffer(0, 1, st.data->instances, 0, static_cast<u64>(st.data->instance_count) * sizeof(FoliageInstance));
    cmd.set_storage_buffer(0, 2, species.buffer, species.offset_bytes, species.size_bytes);
    cmd.set_storage_buffer(0, 3, st.lists);
    cmd.set_storage_buffer(0, 4, st.counters);
    cmd.set_texture(0, 5, st.hiz.is_valid() ? st.hiz : ctx.white);
}

[[nodiscard]] Result<void> dispatch_small(FoliageContext& ctx, rhi::IRhiCommandList& cmd, FoliagePassState& st,
                                          rhi::ComputePipelineHandle pso, u32 start, u32 count,
                                          const BufferSlice* table) {
    FoliageCullConstantsGpu c{};
    c.params = {0u, 0u, 0u, start};
    c.params2 = {count, 0u, 0u, 0u};
    auto cb = ctx.ubo.upload(ctx.device, as_bytes(c));
    if (!cb) return std::unexpected(cb.error());
    cmd.set_compute_pipeline(pso);
    cmd.set_uniform_buffer(0, 0, cb->buffer, cb->offset_bytes, cb->size_bytes);
    cmd.set_storage_buffer(0, 4, st.counters);
    if (table != nullptr) {
        cmd.set_storage_buffer(0, 6, st.args);
        cmd.set_storage_buffer(0, 7, table->buffer, table->offset_bytes, table->size_bytes);
    }
    cmd.dispatch(groups_of(count, 64u), 1u, 1u);
    return {};
}

/// Builds the argument slots of `draws` whose group equals `group` (contiguous by construction).
[[nodiscard]] Result<void> build_args(FoliageContext& ctx, rhi::IRhiCommandList& cmd, FoliagePassState& st,
                                      const std::vector<FoliageDrawRef>& draws, u32 group, bool all_groups) {
    u32 first = ~0u;
    u32 last = 0u;
    for (const auto& d : draws) {
        if (all_groups || d.group == group) {
            first = std::min(first, d.arg);
            last = std::max(last, d.arg + 1u);
        }
    }
    if (first == ~0u) return {};
    auto table = upload_draw_table(ctx, st);
    if (!table) return std::unexpected(table.error());
    return dispatch_small(ctx, cmd, st, st.cs_build_args, first, last - first, &*table);
}

void push_mesh_draws(std::vector<FoliageDrawRef>& out, u32& arg, const PbrFoliageMesh& mesh, FoliageDrawRef ref) {
    for (u32 p = 0; p < mesh.parts.size(); ++p) {
        if (mesh.parts[p].index_count == 0u) continue;
        ref.arg = arg++;
        ref.mesh = &mesh;
        ref.part = p;
        out.push_back(ref);
    }
}

} // namespace

/// Gribb-Hartmann planes (world space, inward, normalized) of a column-major RH_ZO view-projection.
/// The z >= 0 / z <= w pair is convention agnostic (Reversed-Z just swaps near and far).
std::array<std::array<f32, 4>, 6> extract_planes(const std::array<f32, 16>& vp) noexcept {
    const auto row = [&](u32 i) { return std::array<f32, 4>{vp[i], vp[4 + i], vp[8 + i], vp[12 + i]}; };
    const auto r0 = row(0), r1 = row(1), r2 = row(2), r3 = row(3);
    std::array<std::array<f32, 4>, 6> planes{};
    for (u32 k = 0; k < 4; ++k) {
        planes[0][k] = r3[k] + r0[k];
        planes[1][k] = r3[k] - r0[k];
        planes[2][k] = r3[k] + r1[k];
        planes[3][k] = r3[k] - r1[k];
        planes[4][k] = r2[k];
        planes[5][k] = r3[k] - r2[k];
    }
    for (auto& p : planes) {
        const f32 len = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
        if (len > 1e-8f) {
            for (auto& v : p) v /= len;
        }
    }
    return planes;
}

Result<void> FoliagePassState::prepare_frame(rhi::IRhiDevice& device) {
    const PbrFoliageData& d = *data;
    const u32 total = d.instance_count;
    camera_draws.clear();
    shadow_draws.clear();
    u32 arg = 0;
    for (u32 phase = 0; phase < 2u; ++phase) {
        for (u32 lod = 0; lod < kFoliageLodCount; ++lod) {
            for (u32 s = 0; s < d.species.size(); ++s) {
                const PbrFoliageSpecies& sp = d.species[s];
                const FoliageDrawRef ref{.counter = foliage_camera_counter(phase, lod, s),
                                         .list_offset = (phase * kFoliageLodCount + lod) * total + sp.first_instance,
                                         .species = s, .lod = lod, .group = phase};
                if (lod < 2u) {
                    push_mesh_draws(camera_draws, arg, lod_mesh(sp, lod), ref);
                } else if (foliage_has_impostor(sp)) {
                    FoliageDrawRef imp = ref;
                    imp.arg = arg++;
                    camera_draws.push_back(imp);
                }
            }
        }
    }
    for (u32 c = 0; c < kFoliageCascades; ++c) {
        for (u32 s = 0; s < d.species.size(); ++s) {
            const PbrFoliageSpecies& sp = d.species[s];
            if (!sp.cast_shadows) continue;
            // Cascades from shadow_mesh_cascades on draw a species with an impostor as impostors only.
            const bool impostor_only = foliage_has_impostor(sp) && c >= d.shadow_mesh_cascades;
            if (!impostor_only) {
                push_mesh_draws(shadow_draws, arg, lod_mesh(sp, 1u),
                                {.counter = foliage_shadow_counter(c, s),
                                 .list_offset = (kFoliageRegionShadow + c) * total + sp.first_instance,
                                 .species = s, .lod = 1u, .group = c, .shadow = true});
            }
            if (foliage_has_impostor(sp)) {
                shadow_draws.push_back({.arg = arg++, .counter = foliage_shadow_impostor_counter(c, s),
                                        .list_offset = (kFoliageRegionShadowImpostor + c) * total + sp.first_instance,
                                        .species = s, .lod = 2u, .group = c, .shadow = true,
                                        .impostor_only = impostor_only});
            }
        }
    }

    if (total > capacity || !lists.is_valid()) {
        if (lists.is_valid()) device.destroy_buffer(lists); // recorded lists retain the old one
        auto b = device.create_buffer({.size_bytes = static_cast<u64>(kFoliageRegionCount) * std::max(total, 1u) * sizeof(u32),
                                       .storage_buffer = true, .debug_name = "pbr_foliage_lists"});
        if (!b) return std::unexpected(b.error());
        lists = *b;
        capacity = std::max(total, 1u);
    }
    if (!counters.is_valid()) {
        auto b = device.create_buffer({.size_bytes = kFoliageCounterCount * sizeof(u32), .storage_buffer = true,
                                       .debug_name = "pbr_foliage_counters"});
        if (!b) return std::unexpected(b.error());
        counters = *b;
        for (auto& s : stats_staging) {
            auto r = device.create_buffer({.size_bytes = kFoliageCounterCount * sizeof(u32), .cpu_readable = true,
                                           .debug_name = "pbr_foliage_stats_readback"});
            if (!r) return std::unexpected(r.error());
            s = *r;
        }
    }
    if (arg > arg_capacity || !args.is_valid()) {
        if (args.is_valid()) device.destroy_buffer(args);
        auto b = device.create_buffer({.size_bytes = static_cast<u64>(std::max(arg, 1u)) * 5u * sizeof(u32),
                                       .storage_buffer = true, .indirect_buffer = true,
                                       .debug_name = "pbr_foliage_indirect_args"});
        if (!b) return std::unexpected(b.error());
        args = *b;
    }
    arg_capacity = std::max(arg, std::max(arg_capacity, 1u));
    return {};
}

Result<void> FoliagePassState::cull_camera(FoliageContext& ctx, rhi::IRhiCommandList& cmd,
                                           const PbrCameraData& camera, u32 phase) {
    const bool occlusion = data->occlusion_culling && !camera.orthographic(); // the sphere test is perspective
    if (phase == 0u) {
        // Camera counters, rejected and visible counts; shadow counters belong to cull_shadows.
        if (auto r = dispatch_small(ctx, cmd, *this, cs_reset, 0u, kFoliageCounterShadow, nullptr); !r) return r;
    }
    auto species = upload_species(ctx, *data);
    if (!species) return std::unexpected(species.error());
    FoliageCullConstantsGpu c = base_constants(*this, camera);
    // Phase 1 projects with the view the stored Hi-Z was rendered with; phase 2 with this frame's.
    c.hiz_view_proj = phase == 0u ? hiz_view_proj : camera.view_proj;
    c.params = {phase, (occlusion && hiz.is_valid() && (phase == 1u || hiz_valid)) ? 1u : 0u, 0u, 0u};
    auto cb = ctx.ubo.upload(ctx.device, as_bytes(c));
    if (!cb) return std::unexpected(cb.error());
    cmd.set_compute_pipeline(phase == 0u ? cs_cull : cs_cull_late);
    bind_cull(ctx, cmd, *this, *cb, *species);
    cmd.dispatch(groups_of(data->instance_count, 64u), 1u, 1u, phase == 0u ? "foliage_cull" : "foliage_cull_late");
    return build_args(ctx, cmd, *this, camera_draws, phase, false);
}

Result<void> FoliagePassState::build_hiz(FoliageContext& ctx, rhi::IRhiCommandList& cmd, const PbrCameraData& camera,
                                         rhi::TextureHandle depth) {
    const u32 w = std::max(camera.width, 1u);
    const u32 h = std::max(camera.height, 1u);
    if (!hiz.is_valid() || hiz_width != w || hiz_height != h) {
        if (hiz.is_valid()) ctx.device.destroy_texture(hiz);
        hiz_mips = compute_mip_levels(std::max(w, h));
        auto t = ctx.device.create_texture({.width = w, .height = h, .mip_levels = hiz_mips,
                                            .format = rhi::Format::R32_FLOAT, .uav = true,
                                            .debug_name = "pbr_foliage_hiz"});
        if (!t) return std::unexpected(t.error());
        hiz = *t;
        hiz_width = w;
        hiz_height = h;
        hiz_valid = false;
    }
    struct alignas(16) HizConstants {
        std::array<u32, 4> src_dim{};
        std::array<u32, 4> dst_dim{};
    };
    for (u32 mip = 0; mip < hiz_mips; ++mip) {
        const u32 dw = std::max(w >> mip, 1u);
        const u32 dh = std::max(h >> mip, 1u);
        const u32 sw = mip == 0u ? dw : std::max(w >> (mip - 1u), 1u);
        const u32 sh = mip == 0u ? dh : std::max(h >> (mip - 1u), 1u);
        const HizConstants hc{.src_dim = {sw, sh, 0u, 0u}, .dst_dim = {dw, dh, 0u, 0u}};
        auto cb = ctx.ubo.upload(ctx.device, as_bytes(hc));
        if (!cb) return std::unexpected(cb.error());
        cmd.set_uniform_buffer(0, 0, cb->buffer, cb->offset_bytes, cb->size_bytes);
        if (mip == 0u) {
            cmd.set_texture(0, 1, depth);
            cmd.set_compute_pipeline(cs_hiz_copy);
        } else {
            cmd.set_texture_subresource(0, 2, hiz, {.base_mip = mip - 1u, .mip_levels = 1});
            cmd.set_compute_pipeline(cs_hiz_down);
        }
        cmd.set_storage_texture(0, 3, hiz, mip);
        cmd.dispatch(groups_of(dw, 8u), groups_of(dh, 8u), 1u, mip == 0u ? "foliage_hiz_build" : std::string_view{});
    }
    hiz_view_proj = camera.view_proj;
    hiz_valid = true;
    return {};
}

Result<void> FoliagePassState::cull_shadows(FoliageContext& ctx, rhi::IRhiCommandList& cmd, const PbrCameraData& camera,
                                            const CsmCascadeData& csm) {
    if (!drawable()) return {};
    if (!ensure_initialized(ctx.device, ctx.reversed_z)) return {}; // warned once in ensure_initialized
    if (auto r = prepare_frame(ctx.device); !r) return r;
    if (auto r = dispatch_small(ctx, cmd, *this, cs_reset, kFoliageCounterShadow,
                                kFoliageCounterCount - kFoliageCounterShadow, nullptr);
        !r) {
        return r;
    }
    auto species = upload_species(ctx, *data);
    if (!species) return std::unexpected(species.error());
    FoliageCullConstantsGpu c = base_constants(*this, camera);
    const u32 cascades = std::min(csm.cascade_count, kFoliageCascades);
    for (u32 k = 0; k < cascades; ++k) {
        const auto planes = extract_planes(csm.light_view_proj[k]);
        for (u32 p = 0; p < 4u; ++p) c.shadow_planes[k * 4u + p] = planes[p]; // sides only, no near/far
    }
    c.params = {std::min(data->shadow_mesh_cascades, cascades), 0u, cascades, 0u}; // x: mesh caster cascades
    auto cb = ctx.ubo.upload(ctx.device, as_bytes(c));
    if (!cb) return std::unexpected(cb.error());
    cmd.set_compute_pipeline(cs_cull_shadow);
    bind_cull(ctx, cmd, *this, *cb, *species);
    cmd.dispatch(groups_of(data->instance_count, 64u), 1u, 1u, "foliage_cull_shadow");
    return build_args(ctx, cmd, *this, shadow_draws, 0u, true);
}

void FoliagePassState::record_stats_copy(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd) {
    const auto free_slot = std::find(stats_seq.begin(), stats_seq.end(), 0u);
    if (free_slot == stats_seq.end()) {
        return; // GPU is kFoliageStatsRing frames behind: skip this frame's stats
    }
    const usize slot = static_cast<usize>(free_slot - stats_seq.begin());
    cmd.copy_buffer(counters, stats_staging[slot], kFoliageCounterCount * sizeof(u32));
    *free_slot = stats_next_seq++;
    stats_recorded_at[slot] = device.last_submission_id();
}

} // namespace yr::render::pbr_detail

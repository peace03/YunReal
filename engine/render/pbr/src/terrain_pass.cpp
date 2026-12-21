// ECR-G01 geometry clipmap terrain passes: one instanced draw of the culled, front-to-back sorted
// clipmap patches into the G-Buffer and into each CSM cascade.
#include "pbr_internal.hpp"
#include "pbr_shader_utils.hpp"
#include "yunreal/render/terrain_clipmap.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace yr::render {

namespace {

constexpr u32 kVerts = terrain::kPatchVertsPerSide;
// Must match cbuffer TerrainConstants in shaders/pbr/terrain_common.slang.
static_assert(sizeof(pbr_detail::TerrainConstantsGpu) == 608);
static_assert(sizeof(pbr_detail::TerrainPatchGpu) == 32);

[[nodiscard]] bool terrain_drawable(const std::optional<PbrTerrainData>& t) noexcept {
    return t.has_value() && t->heights.is_valid() && t->width >= 2 && t->depth >= 2 && t->sample_spacing_m > 0.0f &&
           t->clipmap_cell_m > 0.0f && t->clipmap_levels > 0;
}

[[nodiscard]] u32 terrain_hole_count(const PbrTerrainData& t) noexcept {
    return std::min(t.hole_count, PbrTerrainData::kMaxHoles);
}

[[nodiscard]] Vec2 terrain_extent(const PbrTerrainData& t) noexcept {
    return Vec2(static_cast<f32>(t.width - 1u), static_cast<f32>(t.depth - 1u)) * t.sample_spacing_m;
}

[[nodiscard]] Vec2 lod_camera_local(const PbrTerrainData& t, const PbrCameraData& camera) noexcept {
    return Vec2(camera.position[0] - t.origin[0], camera.position[2] - t.origin[2]);
}

[[nodiscard]] pbr_detail::TerrainConstantsGpu make_constants(const PbrTerrainData& t, const PbrCameraData& camera,
                                                             const std::array<f32, 16>& view_proj) noexcept {
    const Vec2 extent = terrain_extent(t);
    const Vec2 lod = lod_camera_local(t, camera);
    const u32 width = std::max(camera.width, 1u);
    const u32 height = std::max(camera.height, 1u);
    // Map 1 without map 0 would shift layer indices: count only the valid prefix.
    const u32 splat_count = !t.splatmaps[0].is_valid() ? 0u : (t.splatmaps[1].is_valid() ? 2u : 1u);
    // Layers need all three arrays (the white fallback is no valid normal/ORM data).
    const bool has_layers =
        t.layer_albedo_height.is_valid() && t.layer_normal.is_valid() && t.layer_orm.is_valid();
    const u32 layer_count = has_layers ? std::min(t.layer_count, PbrTerrainData::kMaxLayers) : 0u;
    const bool vt = pbr_detail::terrain_vt_enabled(t);
    pbr_detail::TerrainConstantsGpu c{
        .view_proj = view_proj,
        .prev_view_proj = camera.prev_view_proj,
        .jitter_inv_res = {camera.jitter[0], camera.jitter[1], 1.0f / static_cast<f32>(width),
                           1.0f / static_cast<f32>(height)},
        .camera_pos = {camera.position[0], camera.position[1], camera.position[2], 1.0f},
        .lod_camera = {lod.x, lod.y, terrain::kMorphStartCells, terrain::kMorphEndCells},
        .origin_spacing = {t.origin[0], t.origin[1], t.origin[2], t.sample_spacing_m},
        .extent_samples = {extent.x, extent.y, static_cast<f32>(t.width), static_cast<f32>(t.depth)},
        .material0 = {static_cast<f32>(layer_count),
                      static_cast<f32>(t.cliff_layer), t.cliff_slope_threshold, std::max(t.blend_depth, 1e-3f)},
        .material1 = {t.detail_fade_start_m, std::max(t.detail_fade_end_m, t.detail_fade_start_m + 1e-3f),
                      (vt || t.macro_albedo.is_valid()) ? 1.0f : 0.0f, static_cast<f32>(splat_count)},
        .vt_params = {vt ? 1.0f : 0.0f, static_cast<f32>(t.vt_pages), static_cast<f32>(t.vt_mip_count), 0.0f},
    };
    std::copy(t.layer_tiling_m.begin(), t.layer_tiling_m.end(), c.layer_tiling.begin());
    const u32 holes = terrain_hole_count(t);
    c.tint_holes = {std::clamp(t.macro_tint_strength, 0.0f, 1.0f), std::max(t.macro_tint_blur_m, 0.0f),
                    static_cast<f32>(holes), static_cast<f32>(pbr_detail::terrain_vt_tint_floor_mip(t))};
    std::copy_n(t.holes.begin(), holes, c.holes.begin());
    c.detail0[0] = t.anti_tiling ? 1.0f : 0.0f;
    // NaN-safe clamps: off (0) unless a valid positive value is given.
    const auto unit = [](f32 v) { return v > 0.0f ? std::min(v, 1.0f) : 0.0f; };
    c.detail0[1] = t.macro_normal.is_valid() ? unit(t.macro_normal_strength) : 0.0f;
    const bool steep = t.steep_detail_tiling_m > 0.0f && std::isfinite(t.steep_detail_tiling_m);
    c.detail0[2] = steep ? t.steep_detail_tiling_m : 0.0f;
    c.detail0[3] = steep ? unit(t.steep_detail_strength) : 0.0f;
    return c;
}

/// Culled, sorted patches of the active terrain for one view; empty = nothing to draw.
[[nodiscard]] std::vector<pbr_detail::TerrainPatchGpu> visible_patches(const PbrTerrainData& t,
                                                                       const PbrCameraData& camera,
                                                                       const std::array<f32, 16>& view_proj) {
    const Vec2 lod = lod_camera_local(t, camera);
    const auto all = terrain::build_clipmap_patches(lod, t.clipmap_cell_m, t.clipmap_levels);
    const terrain::ClipmapBounds bounds{
        .origin = Vec3(t.origin[0], t.origin[1], t.origin[2]),
        .extent = terrain_extent(t),
        .min_height = std::min(t.min_height, t.max_height),
        .max_height = std::max(t.min_height, t.max_height),
    };
    const auto kept = terrain::cull_and_sort_patches(all, pbr_detail::mat4_from_array(view_proj), bounds, lod);
    std::vector<pbr_detail::TerrainPatchGpu> out;
    out.reserve(kept.size());
    for (const auto& p : kept) {
        out.push_back({.origin_cell_level = {p.origin_x, p.origin_z, p.cell, static_cast<f32>(p.level)},
                       .quads = {p.quads_x, p.quads_z, 0u, 0u}});
    }
    return out;
}

} // namespace

Result<void> PbrPipeline::Impl::init_terrain(rhi::IRhiDevice& device, asset::IShaderCompiler& compiler,
                                             const std::filesystem::path& shader_dir) {
    auto& t = terrain;
    const auto compile = [&](rhi::ShaderHandle& dst, std::string_view file, std::string_view entry,
                             rhi::ShaderStage stage, std::string_view name) -> Result<void> {
        auto res = pbr_detail::compile_pbr_shader(device, compiler, shader_dir, file, entry, stage, name,
                                                  desc.reversed_z);
        if (!res) {
            return std::unexpected(res.error());
        }
        dst = *res;
        return {};
    };
    if (auto r = compile(t.vs, "terrain_gbuffer.slang", "vs_main", rhi::ShaderStage::Vertex, "pbr_terrain_vs"); !r) return r;
    if (auto r = compile(t.fs, "terrain_gbuffer.slang", "fs_main", rhi::ShaderStage::Fragment, "pbr_terrain_fs"); !r) return r;
    if (auto r = compile(t.legacy_fs, "terrain_gbuffer.slang", "fs_main_legacy", rhi::ShaderStage::Fragment, "pbr_terrain_legacy_fs"); !r) return r;
    if (auto r = compile(t.shadow_vs, "terrain_shadow.slang", "vs_main", rhi::ShaderStage::Vertex, "pbr_terrain_shadow_vs"); !r) return r;
    if (auto r = compile(t.shadow_fs, "terrain_shadow.slang", "fs_main", rhi::ShaderStage::Fragment, "pbr_terrain_shadow_fs"); !r) return r;
    if (auto r = compile(t.holes_fs, "terrain_gbuffer.slang", "fs_main_holes", rhi::ShaderStage::Fragment, "pbr_terrain_holes_fs"); !r) return r;
    if (auto r = compile(t.holes_legacy_fs, "terrain_gbuffer.slang", "fs_main_legacy_holes", rhi::ShaderStage::Fragment, "pbr_terrain_holes_legacy_fs"); !r) return r;
    if (auto r = compile(t.holes_shadow_vs, "terrain_shadow.slang", "vs_main_holes", rhi::ShaderStage::Vertex, "pbr_terrain_holes_shadow_vs"); !r) return r;
    if (auto r = compile(t.holes_shadow_fs, "terrain_shadow.slang", "fs_main_holes", rhi::ShaderStage::Fragment, "pbr_terrain_holes_shadow_fs"); !r) return r;

    const std::vector<rhi::VertexAttribute> grid_attr = {
        {.semantic_name = "TEXCOORD", .format = rhi::Format::RG32_FLOAT, .offset_bytes = 0, .buffer_slot = 0}};
    std::vector<rhi::ResourceBindingDesc> bindings = {
        {.set = 0, .binding = 0, .kind = rhi::BindingKind::ConstantBuffer},
        {.set = 0, .binding = 1, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
        {.set = 0, .binding = 2, .kind = rhi::BindingKind::StorageBufferSrv},
    };
    const std::vector<rhi::ResourceBindingDesc> shadow_bindings = bindings;
    for (u32 b = 3; b <= 8; ++b) {
        bindings.push_back({.set = 0, .binding = b, .is_texture = true, .kind = rhi::BindingKind::TextureSrv});
    }
    bindings.push_back({.set = 0, .binding = 9, .kind = rhi::BindingKind::Sampler});
    bindings.push_back({.set = 0, .binding = 10, .kind = rhi::BindingKind::Sampler});
    bindings.push_back({.set = 0, .binding = 11, .is_texture = true, .kind = rhi::BindingKind::TextureSrv});
    bindings.push_back({.set = 0, .binding = 12, .is_texture = true, .kind = rhi::BindingKind::TextureSrv});
    bindings.push_back({.set = 0, .binding = 13, .is_texture = true, .kind = rhi::BindingKind::TextureSrv});

    const auto make_gbuffer = [&](rhi::ShaderHandle fs, std::vector<rhi::Format> formats, const char* name) {
        return device.create_graphics_pipeline({
            .vertex_shader = t.vs,
            .fragment_shader = fs,
            .vertex_attributes = grid_attr,
            .bindings = bindings,
            .vertex_stride_bytes = sizeof(f32) * 2u,
            .color_formats = std::move(formats),
            .depth_format = rhi::Format::D32_FLOAT,
            .cull_back = false,
            .debug_name = name,
            .depth_compare = desc.reversed_z ? rhi::CompareOp::GreaterOrEqual : rhi::CompareOp::LessOrEqual,
        });
    };
    const std::vector<rhi::Format> legacy = {rhi::Format::RGBA8_UNORM, rhi::Format::RGBA16_FLOAT,
                                             rhi::Format::RGBA8_UNORM, rhi::Format::RG16_FLOAT};
    std::vector<rhi::Format> full = legacy;
    full.push_back(rhi::Format::RGBA16_FLOAT);
    const auto make_shadow = [&](rhi::ShaderHandle vs, rhi::ShaderHandle fs, const char* name) {
        return device.create_graphics_pipeline({
            .vertex_shader = vs,
            .fragment_shader = fs,
            .vertex_attributes = grid_attr,
            .bindings = shadow_bindings,
            .vertex_stride_bytes = sizeof(f32) * 2u,
            .color_formats = {},
            .depth_format = rhi::Format::D32_FLOAT,
            .cull_back = false,
            .debug_name = name,
            .depth_compare = rhi::CompareOp::LessOrEqual, // CSM stays standard Z
            .depth_bias = 100,
            .slope_scaled_depth_bias = 1.5f,
        });
    };
    const auto keep = [](rhi::PipelineHandle& dst, Result<rhi::PipelineHandle> pso) -> Result<void> {
        if (!pso) return std::unexpected(pso.error());
        dst = *pso;
        return {};
    };
    if (auto r = keep(t.gbuffer_pso, make_gbuffer(t.fs, full, "pbr_terrain_gbuffer_pso")); !r) return r;
    if (auto r = keep(t.gbuffer_legacy_pso, make_gbuffer(t.legacy_fs, legacy, "pbr_terrain_gbuffer_legacy_pso")); !r) return r;
    if (auto r = keep(t.shadow_pso, make_shadow(t.shadow_vs, t.shadow_fs, "pbr_terrain_shadow_pso")); !r) return r;
    if (auto r = keep(t.holes_gbuffer_pso, make_gbuffer(t.holes_fs, full, "pbr_terrain_holes_gbuffer_pso")); !r) return r;
    if (auto r = keep(t.holes_gbuffer_legacy_pso, make_gbuffer(t.holes_legacy_fs, legacy, "pbr_terrain_holes_gbuffer_legacy_pso")); !r) return r;
    if (auto r = keep(t.holes_shadow_pso, make_shadow(t.holes_shadow_vs, t.holes_shadow_fs, "pbr_terrain_holes_shadow_pso")); !r) return r;

    // Shared patch mesh: 34 x 34 grid vertices, cells split along (i, j) -> (i + 1, j + 1).
    std::vector<f32> grid;
    grid.reserve(kVerts * kVerts * 2u);
    for (u32 j = 0; j < kVerts; ++j) {
        for (u32 i = 0; i < kVerts; ++i) {
            grid.push_back(static_cast<f32>(i));
            grid.push_back(static_cast<f32>(j));
        }
    }
    std::vector<u32> indices;
    indices.reserve(terrain::kPatchMaxQuads * terrain::kPatchMaxQuads * 6u);
    for (u32 j = 0; j < terrain::kPatchMaxQuads; ++j) {
        for (u32 i = 0; i < terrain::kPatchMaxQuads; ++i) {
            const u32 v00 = j * kVerts + i;
            const u32 v10 = v00 + 1u;
            const u32 v01 = v00 + kVerts;
            const u32 v11 = v01 + 1u;
            indices.insert(indices.end(), {v00, v01, v11, v00, v11, v10});
        }
    }
    const auto upload = [&](rhi::BufferHandle& dst, std::span<const u8> bytes, bool vb, const char* name) -> Result<void> {
        auto b = device.create_buffer({.size_bytes = bytes.size(), .vertex_buffer = vb, .index_buffer = !vb,
                                       .debug_name = name});
        if (!b) return std::unexpected(b.error());
        dst = *b;
        return device.upload_buffer(dst, bytes);
    };
    if (auto r = upload(t.patch_vb, std::span<const u8>(reinterpret_cast<const u8*>(grid.data()),
                                                        grid.size() * sizeof(f32)),
                        true, "pbr_terrain_patch_vb");
        !r) return r;
    if (auto r = upload(t.patch_ib, std::span<const u8>(reinterpret_cast<const u8*>(indices.data()),
                                                        indices.size() * sizeof(u32)),
                        false, "pbr_terrain_patch_ib");
        !r) return r;
    t.patch_index_count = static_cast<u32>(indices.size());

    auto fallback = device.create_texture({.width = 1, .height = 1, .format = rhi::Format::RGBA8_UNORM,
                                           .debug_name = "pbr_terrain_fallback_layers", .array_size = 2});
    if (!fallback) return std::unexpected(fallback.error());
    t.fallback_layers = *fallback;
    const std::array<u8, 4> white{255, 255, 255, 255};
    for (u32 s = 0; s < 2; ++s) {
        if (auto r = device.upload_texture_slice(t.fallback_layers, white, 0, s); !r) return r;
    }
    return init_terrain_vt(device, compiler, shader_dir);
}

void PbrPipeline::Impl::destroy_terrain(rhi::IRhiDevice& device) {
    auto& t = terrain;
    for (rhi::PipelineHandle* p : {&t.gbuffer_pso, &t.gbuffer_legacy_pso, &t.shadow_pso, &t.holes_gbuffer_pso,
                                   &t.holes_gbuffer_legacy_pso, &t.holes_shadow_pso}) {
        if (p->is_valid()) device.destroy_pipeline(*p);
        *p = {};
    }
    for (rhi::ShaderHandle* s : {&t.vs, &t.fs, &t.legacy_fs, &t.shadow_vs, &t.shadow_fs, &t.holes_fs,
                                 &t.holes_legacy_fs, &t.holes_shadow_vs, &t.holes_shadow_fs}) {
        if (s->is_valid()) device.destroy_shader(*s);
        *s = {};
    }
    for (rhi::BufferHandle* b : {&t.patch_vb, &t.patch_ib}) {
        if (b->is_valid()) device.destroy_buffer(*b);
        *b = {};
    }
    destroy_terrain_vt(device);
    destroy_terrain_control(device);
    t.control_failed = false;
    if (t.fallback_layers.is_valid()) device.destroy_texture(t.fallback_layers);
    t.fallback_layers = {};
    t.data.reset();
    t.last_patch_count = 0;
}

Result<void> PbrPipeline::Impl::render_terrain_gbuffer(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                                       const PbrCameraData& camera,
                                                       const PbrGbufferTargets& targets) {
    terrain.last_patch_count = 0;
    if (!terrain_drawable(terrain.data)) {
        return {};
    }
    const PbrTerrainData& t = *terrain.data;
    const auto patches = visible_patches(t, camera, camera.view_proj);
    if (patches.empty()) {
        return {};
    }
    auto constants = make_constants(t, camera, camera.view_proj);
    // Shoreline wetness only shades the G-Buffer (shadow casters ignore it); all zero without water.
    const auto wet = pbr_detail::water_wet_constants(water.data);
    constants.wet0 = wet[0];
    constants.wet1 = wet[1];
    constants.layering = pbr_detail::layering_constants(t.layering);
    constants.wet = pbr_detail::surface_wetness_constants(wetness);
    if (surface_finish.rock_detail > 0.0f) {
        constants.detail1 = {std::min(surface_finish.rock_detail, 1.0f),
                             std::clamp(surface_finish.rock_detail_scale, 0.05f, 20.0f),
                             std::isfinite(surface_finish.rock_detail_fade_distance_m)
                                 ? std::clamp(surface_finish.rock_detail_fade_distance_m, 0.0f, 1.0e5f)
                                 : 0.0f,
                             std::isfinite(surface_finish.rock_detail_patchiness)
                                 ? std::clamp(surface_finish.rock_detail_patchiness, 0.0f, 1.0f)
                                 : 0.0f};
    }
    auto cb = ubo_arena.upload(device, pbr_detail::as_bytes(constants));
    if (!cb) return std::unexpected(cb.error());
    auto inst = instance_arena.upload(device, std::span<const u8>(reinterpret_cast<const u8*>(patches.data()),
                                                                  patches.size() * sizeof(patches[0])));
    if (!inst) return std::unexpected(inst.error());

    const bool has_emissive = targets.emissive.is_valid();
    std::vector<rhi::TextureHandle> colors = {targets.albedo, targets.normal, targets.roughness_metallic,
                                              targets.velocity};
    if (has_emissive) {
        colors.push_back(targets.emissive);
    }
    std::vector<rhi::ClearColor> loads(colors.size(), rhi::ClearColor{.should_clear = false});
    cmd_list.begin_render_pass({
        .color_targets = std::move(colors),
        .clear_colors = std::move(loads),
        .depth_target = targets.depth,
        .clear_depth = false, // meshes drew first: early-Z rejects hidden terrain
        .width = std::max(camera.width, 1u),
        .height = std::max(camera.height, 1u),
        .debug_name = "terrain_gbuffer",
    });
    const auto layer_or = [&](rhi::TextureHandle h) { return h.is_valid() ? h : terrain.fallback_layers; };
    const bool holes = terrain_hole_count(t) > 0u;
    // Item 213: a control map swaps in its pipeline (+ bindings 14-15); otherwise the splat path as before.
    auto control = bind_terrain_control(device, cmd_list, t, has_emissive, holes);
    if (!control) {
        cmd_list.end_render_pass();
        return std::unexpected(control.error());
    }
    if (!*control) {
        cmd_list.set_pipeline(has_emissive ? (holes ? terrain.holes_gbuffer_pso : terrain.gbuffer_pso)
                                           : (holes ? terrain.holes_gbuffer_legacy_pso : terrain.gbuffer_legacy_pso));
    }
    cmd_list.set_uniform_buffer(0, 0, cb->buffer, cb->offset_bytes, cb->size_bytes);
    cmd_list.set_texture(0, 1, t.heights);
    cmd_list.set_storage_buffer(0, 2, inst->buffer, inst->offset_bytes, inst->size_bytes);
    cmd_list.set_texture(0, 3, t.splatmaps[0].is_valid() ? t.splatmaps[0] : fallback_black_tex);
    cmd_list.set_texture(0, 4, t.splatmaps[1].is_valid() ? t.splatmaps[1] : fallback_black_tex);
    cmd_list.set_texture(0, 5, layer_or(t.layer_albedo_height));
    cmd_list.set_texture(0, 6, layer_or(t.layer_normal));
    cmd_list.set_texture(0, 7, layer_or(t.layer_orm));
    cmd_list.set_texture(0, 8, t.macro_albedo.is_valid() ? t.macro_albedo : fallback_white_tex);
    cmd_list.set_sampler(0, 9, linear_repeat_sampler);
    cmd_list.set_sampler(0, 10, linear_clamp_sampler);
    const bool vt = pbr_detail::terrain_vt_enabled(t);
    cmd_list.set_texture(0, 11, vt ? t.vt_indirection : fallback_black_tex);
    cmd_list.set_texture(0, 12, vt ? t.vt_physical : terrain.fallback_layers);
    cmd_list.set_texture(0, 13, t.macro_normal.is_valid() ? t.macro_normal : fallback_white_tex);
    cmd_list.set_vertex_buffer(0, terrain.patch_vb, 0);
    cmd_list.set_index_buffer(terrain.patch_ib, 0, true);
    cmd_list.draw_indexed({.index_count = terrain.patch_index_count, .instance_count = static_cast<u32>(patches.size())});
    cmd_list.end_render_pass();
    terrain.last_patch_count = static_cast<u32>(patches.size());
    return render_terrain_vt_feedback(device, cmd_list, camera, targets.depth);
}

Result<void> PbrPipeline::Impl::render_terrain_shadow(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                                      const PbrCameraData& camera,
                                                      const std::array<f32, 16>& light_view_proj,
                                                      rhi::TextureHandle shadow_array, u32 cascade) {
    if (!terrain_drawable(terrain.data) || !terrain.data->cast_shadows) {
        return {};
    }
    const PbrTerrainData& t = *terrain.data;
    const auto patches = visible_patches(t, camera, light_view_proj);
    if (patches.empty()) {
        return {};
    }
    const auto constants = make_constants(t, camera, light_view_proj);
    auto cb = ubo_arena.upload(device, pbr_detail::as_bytes(constants));
    if (!cb) return std::unexpected(cb.error());
    auto inst = instance_arena.upload(device, std::span<const u8>(reinterpret_cast<const u8*>(patches.data()),
                                                                  patches.size() * sizeof(patches[0])));
    if (!inst) return std::unexpected(inst.error());
    cmd_list.begin_render_pass({
        .depth_target = shadow_array,
        .clear_depth = false,
        .debug_name = "terrain_shadow_" + std::to_string(cascade),
        .depth_array_slice = cascade,
    });
    cmd_list.set_pipeline(terrain_hole_count(t) > 0u ? terrain.holes_shadow_pso : terrain.shadow_pso);
    cmd_list.set_uniform_buffer(0, 0, cb->buffer, cb->offset_bytes, cb->size_bytes);
    cmd_list.set_texture(0, 1, t.heights);
    cmd_list.set_storage_buffer(0, 2, inst->buffer, inst->offset_bytes, inst->size_bytes);
    cmd_list.set_vertex_buffer(0, terrain.patch_vb, 0);
    cmd_list.set_index_buffer(terrain.patch_ib, 0, true);
    cmd_list.draw_indexed({.index_count = terrain.patch_index_count, .instance_count = static_cast<u32>(patches.size())});
    cmd_list.end_render_pass();
    return {};
}

void PbrPipeline::set_terrain(std::optional<PbrTerrainData> terrain) {
    impl_->terrain.data = std::move(terrain);
}

void PbrPipeline::set_surface_wetness(const PbrSurfaceWetness& wetness) noexcept {
    if (impl_) impl_->wetness = wetness;
}

void PbrPipeline::set_surface_finish(const PbrSurfaceFinish& finish) noexcept {
    if (impl_) impl_->surface_finish = finish;
}

u32 PbrPipeline::last_terrain_patch_count() const noexcept {
    return impl_ ? impl_->terrain.last_patch_count : 0u;
}

} // namespace yr::render

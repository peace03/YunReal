#pragma once

#include "atmo_internal.hpp"
#include "water_internal.hpp"
#include "waterfall_internal.hpp"
#include "yunreal/render/pbr_passes.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace yr::asset {
class IShaderCompiler;
}

namespace yr::render::pbr_detail {

inline constexpr u64 kUboAlignment = 256ull;
inline constexpr u64 kUniformRingCapacity = 2ull * 1024ull * 1024ull;
inline constexpr u64 kStorageRingCapacity = 256ull * 1024ull;
inline constexpr u32 kMaxPointLightsPerDraw = 256u;

/// Shader flag of a bound normal map: 1 for two-channel BC5 (shaders/common/normal_map.slang rebuilds Z).
/// Taken from the texture itself, so it cannot disagree with what is sampled.
[[nodiscard]] inline u32 is_bc5(const rhi::IRhiDevice& device, rhi::TextureHandle texture) noexcept {
    return device.texture_format(texture) == rhi::Format::BC5_UNORM ? 1u : 0u;
}

struct alignas(16) IblEnvConstantsGpu {
    u32 face_index = 0;
    u32 preset_id = 0;
    f32 sun_intensity = 3.0f;
    f32 pad0 = 0.0f;
    std::array<f32, 3> sun_dir{0.4f, 0.8f, 0.3f};
    f32 pad1 = 0.0f;
    AtmosphereGpu atmo{};          // fs_sky (ECR-G07 dynamic env) only
    std::array<f32, 4> cloud{};    // x: overcast blend
};
static_assert(sizeof(IblEnvConstantsGpu) == 144);

struct alignas(16) IblIrradianceConstantsGpu {
    u32 face_index = 0;
    u32 phi_steps = 48;
    u32 theta_steps = 16;
    u32 pad0 = 0;
};
static_assert(sizeof(IblIrradianceConstantsGpu) == 16);

struct alignas(16) IblPrefilterConstantsGpu {
    u32 face_index = 0;
    f32 roughness = 0.0f;
    u32 sample_count = 128;
    f32 env_resolution = 128.0f;
};
static_assert(sizeof(IblPrefilterConstantsGpu) == 16);

struct alignas(16) IblBrdfConstantsGpu {
    u32 width = 128;
    u32 height = 128;
    u32 sample_count = 128;
    u32 pad0 = 0;
};
static_assert(sizeof(IblBrdfConstantsGpu) == 16);

struct alignas(16) ShadowDrawConstantsGpu {
    std::array<f32, 16> light_view_proj{};
    std::array<f32, 4> mask_params{0.0f, 1.0f, 0.0f, 0.0f}; // x: cutoff, y: base alpha, zw: UV offset
    std::array<u32, 4> instance_params{0u, 0u, 0u, 0u};     // x: first entry in instance buffer
    std::array<f32, 4> uv_matrix{1.0f, 0.0f, 0.0f, 1.0f};   // material UV transform (alpha-tested draws)
};
static_assert(sizeof(ShadowDrawConstantsGpu) == 112);

/// Finite, non-negative light scale (0 for NaN / negative input, capped at 1000).
[[nodiscard]] inline f32 light_scale(f32 v) noexcept {
    return std::isfinite(v) ? std::clamp(v, 0.0f, 1000.0f) : 0.0f;
}

/// DeferredConstants.sky_params: visible sky radiance scale (rgb) and IBL intensity (w).
[[nodiscard]] inline std::array<f32, 4> sky_params_of(const PbrCameraData& c) noexcept {
    return {light_scale(c.sky_radiance_scale[0]), light_scale(c.sky_radiance_scale[1]),
            light_scale(c.sky_radiance_scale[2]), light_scale(c.ibl_intensity)};
}

/// uv_matrix / uv_offset of shaders/common/uv_transform.slang from PbrMaterialData::uv_transform.
[[nodiscard]] inline std::array<f32, 4> uv_matrix_of(const PbrMaterialData& m) noexcept {
    return {m.uv_transform[0], m.uv_transform[1], m.uv_transform[2], m.uv_transform[3]};
}
[[nodiscard]] inline std::array<f32, 4> uv_offset_of(const PbrMaterialData& m) noexcept {
    return {m.uv_transform[4], m.uv_transform[5], 0.0f, 0.0f};
}

/// StructuredBuffer<InstanceData> element shared by the G-Buffer and CSM vertex shaders.
struct alignas(16) InstanceDataGpu {
    std::array<f32, 16> model{};
    std::array<f32, 16> prev_model{};
    std::array<f32, 16> normal_matrix{};
};
static_assert(sizeof(InstanceDataGpu) == 192);

struct alignas(16) GbufferFrameConstantsGpu {
    std::array<f32, 16> view_proj{};
    std::array<f32, 16> prev_view_proj{};
    std::array<f32, 2> jitter{0.0f, 0.0f};
    std::array<f32, 2> inv_resolution{1.0f, 1.0f};
    std::array<f32, 4> camera_pos{0.0f, 0.0f, 0.0f, 1.0f}; // xyz: rim highlight view origin
    std::array<f32, 4> wet0{}; // ECR-G06 mesh shore wetness (water_wet_constants); zero = no water
    std::array<f32, 4> wet1{};
    std::array<std::array<f32, 4>, 3> wet{}; // 2.5-B2 rain wetness (surface_wetness_constants)
    // Terrain under meshes (gbuffer_surface.slang terrain blend); tb_origin_spacing.w = 0: no terrain.
    std::array<f32, 4> tb_origin_spacing{};
    std::array<f32, 4> tb_extent{};
    std::array<f32, 4> tb_material{}; // x: layers, y: blend depth, z: has macro, w: splat maps
    std::array<f32, 8> tb_tiling_m{};
    std::array<f32, 4> tb_misc{};     // x: anti-tiling, y: macro tint, z: reversed-Z, w: surface finish
};
static_assert(sizeof(GbufferFrameConstantsGpu) == 336);

struct alignas(16) GbufferDrawConstantsGpu {
    std::array<f32, 4> base_color_factor{1.0f, 1.0f, 1.0f, 1.0f};
    std::array<f32, 4> pbr_factors{1.0f, 1.0f, 0.0f, 0.0f};
    std::array<f32, 4> emissive_factor{0.0f, 0.0f, 0.0f, 0.0f};
    std::array<u32, 4> instance_params{0u, 0u, 0u, 0u}; // x: first entry in instance buffer
    std::array<f32, 4> detail_params{8.0f, 8.0f, 0.0f, 0.0f};    // xy: tiling, z: strength, w: translucency
    std::array<f32, 4> triplanar_params{0.82f, 0.0f, 1.0f, 0.0f}; // x: slope threshold, y: strength, z: double sided
    std::array<f32, 4> highlight{0.0f, 0.0f, 0.0f, 0.0f}; // rgb: rim color, w: intensity (0 = off)
    std::array<std::array<f32, 4>, 4> layering{};          // ECR-G09 layer0..3 (layering_constants)
    std::array<f32, 4> uv_matrix{1.0f, 0.0f, 0.0f, 1.0f};  // material UV transform (uv_matrix_of)
    std::array<f32, 4> uv_offset{0.0f, 0.0f, 0.0f, 0.0f};  // xy: UV offset (uv_offset_of)
    std::array<f32, 4> surface0{}; // terrain blend: band (m), depth, normal share, up bias
    std::array<f32, 4> surface1{}; // parallax depth (m), steps, height-map puddles, w: surface finish share
    std::array<std::array<f32, 4>, 3> interior{}; // item 176 interior mapping (interior_constants); x = 0: off
};
static_assert(sizeof(GbufferDrawConstantsGpu) == 288);

/// interior0..2 of shaders/pbr/interior_mapping.slang (all zero = off).
[[nodiscard]] inline std::array<std::array<f32, 4>, 3> interior_constants(const PbrMaterialData& m) noexcept {
    if (!(m.interior_depth > 0.0f)) return {};
    const auto pos = [](f32 v, f32 fallback) { return v > 1e-3f ? v : fallback; };
    return {{{m.interior_depth, pos(m.interior_room_size[0], 1.0f), pos(m.interior_room_size[1], 1.0f),
              m.interior_seed > 0.0f ? m.interior_seed : 0.0f},
             {m.interior_room_offset[0], m.interior_room_offset[1], m.interior_light > 0.0f ? m.interior_light : 0.0f,
              m.interior_curtains > 0.0f ? (m.interior_curtains < 1.0f ? m.interior_curtains : 1.0f) : 0.0f},
             {m.interior_light_color[0], m.interior_light_color[1], m.interior_light_color[2],
              m.interior_brightness > 0.0f ? m.interior_brightness : 0.0f}}};
}

/// wet_a / wet_b / wet_c of shaders/pbr/surface_wetness.slang (all zero = off).
[[nodiscard]] inline std::array<std::array<f32, 4>, 3> surface_wetness_constants(const PbrSurfaceWetness& w) noexcept {
    if (!w.enabled) return {};
    const auto unit = [](f32 v) { return v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f; };
    const auto inv = [](f32 v) { return v > 1e-4f ? 1.0f / v : 0.0f; };
    // Ripple clock wrapped to keep float precision (the ring phase only needs frac(0.9 t + hash)).
    const f32 t = w.time_seconds - 1000.0f * static_cast<f32>(static_cast<i64>(w.time_seconds / 1000.0f));
    return {{{unit(w.wetness), unit(w.puddle_coverage), inv(w.puddle_scale_m), unit(w.rain_intensity)},
             {inv(w.ripple_size_m), unit(w.puddle_roughness), unit(w.puddle_min_normal_y), t},
             {w.hollow_radius_m > 0.0f ? w.hollow_radius_m : 0.0f, inv(w.hollow_depth_m), 1.0f,
              w.ripple_strength > 0.0f ? w.ripple_strength : 0.0f}}};
}

/// surface0 / surface1 of gbuffer.slang for one material.
[[nodiscard]] inline std::array<std::array<f32, 4>, 2> surface_ext_constants(const PbrMaterialData& m) noexcept {
    const bool height = m.height_tex.is_valid();
    const f32 band = m.terrain_blend_height_m > 0.0f ? m.terrain_blend_height_m : 0.0f;
    const f32 depth = height && m.parallax_depth_m > 0.0f ? m.parallax_depth_m : 0.0f;
    const f32 steps = m.parallax_steps < 4.0f ? 4.0f : (m.parallax_steps > 64.0f ? 64.0f : m.parallax_steps);
    const auto unit = [](f32 v) { return v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f; };
    return {{{band, m.terrain_blend_depth > 1e-3f ? m.terrain_blend_depth : 1e-3f, unit(m.terrain_blend_normal),
              unit(m.terrain_blend_up_bias)},
             {depth, steps, height && m.height_puddles ? 1.0f : 0.0f, 0.0f}}};
}

/// layer0..3 of shaders/pbr/material_layering.slang.
[[nodiscard]] inline std::array<std::array<f32, 4>, 4> layering_constants(const PbrMaterialLayering& l) noexcept {
    return {{{l.moss_amount, l.dust_amount, l.wetness, l.up_threshold},
             {l.moss_color[0], l.moss_color[1], l.moss_color[2], l.moss_roughness},
             {l.dust_color[0], l.dust_color[1], l.dust_color[2], l.dust_roughness},
             {l.curvature_strength, l.use_occlusion ? 1.0f : 0.0f, 0.0f, 0.0f}}};
}

struct alignas(16) GtaoConstantsGpu {
    std::array<f32, 16> inv_view_proj{};
    std::array<f32, 16> view{};
    std::array<f32, 16> proj{};
    std::array<f32, 2> inv_resolution{1.0f, 1.0f};
    u32 width = 1;
    u32 height = 1;
    f32 near_plane = 0.1f;
    f32 far_plane = 1000.0f;
    f32 radius = 1.0f;
    f32 intensity = 1.0f;
    u32 frame_index = 0;
    f32 min_radius_px = 0.0f; // distance fade: AO off below a third of this projected radius (0 = off)
    u32 pad1 = 0;
    u32 pad2 = 0;
};
static_assert(sizeof(GtaoConstantsGpu) == 240);

struct alignas(16) PointLightGpu {
    std::array<f32, 4> position_radius{0.0f, 0.0f, 0.0f, 1.0f};
    std::array<f32, 4> color_intensity{0.0f, 0.0f, 0.0f, 0.0f};
};
static_assert(sizeof(PointLightGpu) == 32);

struct alignas(16) DeferredConstantsGpu {
    std::array<f32, 16> inv_view_proj{};
    std::array<f32, 16> view{};
    std::array<f32, 16> view_proj{};
    std::array<f32, 4> camera_pos_near{0.0f, 0.0f, 0.0f, 0.1f};
    std::array<f32, 4> sun_dir_far{0.0f, 1.0f, 0.0f, 1000.0f};
    std::array<f32, 4> sun_radiance_shadows{1.0f, 1.0f, 1.0f, 1.0f};
    std::array<f32, 4> csm_split_depths{10.0f, 30.0f, 90.0f, 250.0f};
    std::array<std::array<f32, 16>, CsmCascadeData::kMaxCascades> light_view_proj{};
    u32 point_light_count = 0;
    u32 cascade_count = 4;
    u32 flags = 0;
    f32 prefilter_max_mip = 4.0f;
    f32 shadow_texel_size = 1.0f / 2048.0f;
    u32 frame_index = 0;
    f32 contact_shadow_max_length = 0.5f; // ECR-G09; 0 = contact shadows off
    f32 micro_shadow_intensity = 0.0f;    // ECR-G09; 0 = off
    std::array<f32, 4> sky_params{1.0f, 1.0f, 1.0f, 1.0f}; // rgb: visible sky scale, w: IBL intensity
    std::array<f32, 4> ssr_params{0.0f, 0.0f, 0.0f, 0.0f}; // x: ssr_sky_occlusion (0 = off), y: foliage_transmission
};
static_assert(sizeof(DeferredConstantsGpu) == 576);

struct alignas(16) TransparentFrameConstantsGpu {
    std::array<f32, 16> view_proj{};
    std::array<f32, 16> view{};
    std::array<f32, 4> camera_pos_near{0.0f, 0.0f, 0.0f, 0.1f};
    std::array<f32, 4> sun_dir_far{0.0f, 1.0f, 0.0f, 1000.0f};
    std::array<f32, 4> sun_radiance{0.0f, 0.0f, 0.0f, 0.0f}; // w: time in seconds (water scroll)
    std::array<f32, 2> inv_resolution{1.0f, 1.0f};
    f32 prefilter_max_mip = 4.0f;
    u32 flags = 0; // bit0: has_ibl
    std::array<f32, 4> ibl_params{1.0f, 0.0f, 0.0f, 0.0f}; // x: IBL intensity (SkyAtmosphere.ibl_intensity)
};
static_assert(sizeof(TransparentFrameConstantsGpu) == 208);

struct alignas(16) TransparentDrawConstantsGpu {
    std::array<f32, 4> base_color_factor{1.0f, 1.0f, 1.0f, 1.0f};
    std::array<f32, 4> pbr_factors{1.0f, 1.0f, 0.0f, 0.0f};  // metallic, roughness, normal scale, emissive map
    std::array<f32, 4> emissive_factor{0.0f, 0.0f, 0.0f, 0.0f};
    std::array<f32, 4> transmission{0.0f, 1.5f, 4.0f, 1.0f}; // factor, ior, absorption distance, max refraction path
    std::array<u32, 4> instance_params{0u, 0u, 0u, 0u};
    // x: foam depth (m), y: normal scroll speed, z: SSR share, w: environment specular scale
    std::array<f32, 4> water_params{0.0f, 0.0f, 0.0f, 1.0f};
    std::array<f32, 4> uv_matrix{1.0f, 0.0f, 0.0f, 1.0f};    // material UV transform (uv_matrix_of)
    std::array<f32, 4> uv_offset{0.0f, 0.0f, 0.0f, 0.0f};    // xy: UV offset
};
static_assert(sizeof(TransparentDrawConstantsGpu) == 128);

/// cbuffer TerrainConstants (shaders/pbr/terrain_common.slang).
struct alignas(16) TerrainConstantsGpu {
    std::array<f32, 16> view_proj{};
    std::array<f32, 16> prev_view_proj{};
    std::array<f32, 4> jitter_inv_res{0.0f, 0.0f, 1.0f, 1.0f};
    std::array<f32, 4> camera_pos{0.0f, 0.0f, 0.0f, 1.0f};
    std::array<f32, 4> lod_camera{0.0f, 0.0f, 48.0f, 61.0f};
    std::array<f32, 4> origin_spacing{0.0f, 0.0f, 0.0f, 1.0f};
    std::array<f32, 4> extent_samples{0.0f, 0.0f, 2.0f, 2.0f};
    std::array<f32, 4> material0{0.0f, 0.0f, 0.82f, 0.2f};
    std::array<f32, 4> material1{40.0f, 120.0f, 0.0f, 0.0f};
    std::array<f32, 8> layer_tiling{2.0f, 2.0f, 2.0f, 2.0f, 2.0f, 2.0f, 2.0f, 2.0f};
    std::array<f32, 4> vt_params{0.0f, 0.0f, 0.0f, 0.0f}; // x: SVT on, y: pages at mip 0, z: mips
    std::array<f32, 4> wet0{}; // ECR-G06 shore wetness (water_wet_constants); zero = no water
    std::array<f32, 4> wet1{};
    std::array<std::array<f32, 4>, 4> layering{}; // ECR-G09 layer0..3 (G-Buffer only)
    std::array<f32, 4> tint_holes{}; // x: macro tint, y: tint texel floor (m), z: hole count, w: SVT floor mip
    std::array<std::array<f32, 4>, PbrTerrainData::kMaxHoles> holes{}; // local XZ min / max
    std::array<f32, 4> detail0{}; // x: anti-tiling, y: macro normal strength, z: steep tiling (m), w: steep strength
    std::array<std::array<f32, 4>, 3> wet{}; // 2.5-B2 rain wetness (surface_wetness_constants; G-Buffer only)
    std::array<f32, 4> detail1{}; // item 176 rock detail: x strength (0 = off), y feature scale (G-Buffer only)
};
static_assert(sizeof(TerrainConstantsGpu) == 608);

/// cbuffer VtFeedbackConstants (shaders/pbr/terrain_vt_feedback.slang).
struct alignas(16) VtFeedbackConstantsGpu {
    std::array<f32, 16> inv_view_proj{};
    std::array<f32, 4> origin_inv_extent{0.0f, 0.0f, 1.0f, 1.0f};
    std::array<f32, 4> vt_params{0.0f, 0.0f, 0.0f, 0.0f}; // x: pages at mip 0, y: mips, z: reversed-Z, w: holes
    std::array<u32, 4> dims{};                            // depth size, feedback grid size
    std::array<u32, 4> sample_offset{};                   // xy: pixel inside each 8 x 8 block, z: tint floor mip, w: frame
    std::array<std::array<f32, 4>, PbrTerrainData::kMaxHoles> holes{}; // TerrainConstantsGpu::holes
};
static_assert(sizeof(VtFeedbackConstantsGpu) == 256);

/// StructuredBuffer<TerrainPatch> element.
struct alignas(16) TerrainPatchGpu {
    std::array<f32, 4> origin_cell_level{};
    std::array<u32, 4> quads{};
};
static_assert(sizeof(TerrainPatchGpu) == 32);

/// True when the terrain samples its macro albedo from the SVT page cache.
[[nodiscard]] inline bool terrain_vt_enabled(const PbrTerrainData& t) noexcept {
    return t.vt_indirection.is_valid() && t.vt_physical.is_valid() && t.vt_pages > 0u &&
           t.vt_pages <= terrain_vt::kMaxPagesPerSide && t.vt_mip_count > 0u && t.vt_mip_count <= terrain_vt::kMaxMips;
}

/// SVT mip of the macro tint's texel floor (TerrainConstants.tint_holes.w): the tint reads these
/// pages besides the pixel mip, so the feedback requests them too. 0 = no extra pages.
[[nodiscard]] inline u32 terrain_vt_tint_floor_mip(const PbrTerrainData& t) noexcept {
    if (!terrain_vt_enabled(t) || !(t.macro_tint_strength > 0.0f) || !(t.macro_tint_blur_m > 0.0f)) {
        return 0u;
    }
    const f32 extent_x = std::max(static_cast<f32>(std::max(t.width, 2u) - 1u) * t.sample_spacing_m, 1e-3f);
    const f32 texels = t.macro_tint_blur_m * static_cast<f32>(t.vt_pages * terrain_vt::kPageTexels) / extent_x;
    const f32 mip = std::ceil(std::log2(std::max(texels, 1.0f)));
    return mip >= 0.0f ? static_cast<u32>(std::min(mip, static_cast<f32>(t.vt_mip_count - 1u))) : 0u; // NaN -> 0
}

/// Terrain clipmap pipelines, shared patch mesh and the active terrain (terrain_pass.cpp).
struct TerrainPassState {
    rhi::ShaderHandle vs{};
    rhi::ShaderHandle fs{};
    rhi::ShaderHandle legacy_fs{};
    rhi::ShaderHandle shadow_vs{};
    rhi::ShaderHandle shadow_fs{};
    rhi::PipelineHandle gbuffer_pso{};
    rhi::PipelineHandle gbuffer_legacy_pso{};
    rhi::PipelineHandle shadow_pso{};
    // Hole variants (discard inside PbrTerrainData::holes), bound only while hole_count > 0.
    rhi::ShaderHandle holes_fs{};
    rhi::ShaderHandle holes_legacy_fs{};
    rhi::ShaderHandle holes_shadow_vs{};
    rhi::ShaderHandle holes_shadow_fs{};
    rhi::PipelineHandle holes_gbuffer_pso{};
    rhi::PipelineHandle holes_gbuffer_legacy_pso{};
    rhi::PipelineHandle holes_shadow_pso{};
    rhi::BufferHandle patch_vb{}; ///< float2 grid coordinates of the 34 x 34 patch vertices
    rhi::BufferHandle patch_ib{};
    u32 patch_index_count = 0;
    rhi::TextureHandle fallback_layers{}; ///< 2-slice RGBA8 array for terrains without layers
    // Item 213 control-map variants (terrain_control_pass.cpp), compiled on first use:
    // [0] full, [1] legacy, [2] holes full, [3] holes legacy.
    std::array<rhi::ShaderHandle, 4> control_fs{};
    std::array<rhi::PipelineHandle, 4> control_pso{};
    bool control_failed = false; ///< compile failed once: draw the splat path, warn once
    std::optional<PbrTerrainData> data;
    u32 last_patch_count = 0;

    // SVT feedback (terrain_vt.cpp): GPU page ids -> ring of cpu_readable staging slots.
    static constexpr u32 kVtRing = 3;
    rhi::ShaderHandle vt_feedback_cs{};
    rhi::ComputePipelineHandle vt_feedback_pso{};
    rhi::BufferHandle vt_feedback_buf{};
    std::array<rhi::BufferHandle, kVtRing> vt_staging{};
    /// Takes a slot may stay unreadable before it is dropped (its command list was never
    /// submitted, e.g. discarded after an error); the GPU runs at most ~3 frames behind.
    static constexpr u32 kVtMaxSlotAge = 16;
    std::array<u64, kVtRing> vt_slot_seq{}; ///< 0 = free, else order the slot was filled in
    std::array<u64, kVtRing> vt_slot_recorded_at{}; ///< device last_submission_id() when recorded
    std::array<u32, kVtRing> vt_slot_age{};         ///< takes since recorded
    u64 vt_next_seq = 1;
    u32 vt_feedback_count = 0;              ///< ids per slot (feedback grid size)
    u32 vt_frame = 0;
    std::vector<u32> vt_ids;                ///< readback scratch
    std::vector<u8> vt_seen;                ///< dedupe marks indexed by page id
};

/// ECR-G09 deferred decal pass (decal_pass.cpp).
struct DecalPassState {
    rhi::ShaderHandle vs{};
    rhi::ShaderHandle fs{};
    rhi::PipelineHandle pso{};
    rhi::BufferHandle cube_vb{};
    rhi::BufferHandle cube_ib{};
    std::vector<PbrDecalData> list; ///< sorted by sort_order (stable)
    u32 last_count = 0;
    bool warned_missing_pass = false;
};

/// Item 176 light shaft cards (light_shaft_pass.cpp).
struct LightShaftPassState {
    rhi::ShaderHandle vs{};
    rhi::ShaderHandle fs{};
    rhi::PipelineHandle pso{};
    std::vector<PbrLightShaftData> list;
    f32 time_seconds = 0.0f;
};

struct BufferSlice {
    rhi::BufferHandle buffer{};
    u64 offset_bytes = 0;
    u64 size_bytes = 0;
};

class RingBufferArena {
public:
    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device,
                                          u64 capacity_bytes,
                                          bool uniform_buffer,
                                          bool storage_buffer,
                                          std::string_view debug_name);

    /// `alignment` must be a multiple of kUboAlignment (the slice offset stays bindable).
    [[nodiscard]] Result<BufferSlice> upload(rhi::IRhiDevice& device,
                                             std::span<const u8> data,
                                             u64 alignment = kUboAlignment);

    void destroy(rhi::IRhiDevice& device);

    [[nodiscard]] rhi::BufferHandle handle() const noexcept {
        return pages_.empty() ? rhi::BufferHandle{} : pages_.front().buffer;
    }

private:
    struct Page {
        rhi::BufferHandle buffer{};
        u64 capacity = 0;
        u64 cursor = 0;
        u64 used_epoch = 0;
    };

    std::vector<Page> pages_;
    u64 default_page_capacity_ = kUniformRingCapacity;
    bool uniform_buffer_ = true;
    bool storage_buffer_ = false;
    std::string debug_name_;
};

/// Where each draw's instances start in the arena page (`first`, an element index into the whole
/// page), how many it has (`count`, 0 = skipped draw), and the page to bind whole (offset 0, size 0).
/// Binding the page instead of this frame's slice keeps the binding set key stable when the
/// instance count changes (streamed cells, HLOD switches).
struct InstanceUpload {
    BufferSlice slice{};
    std::vector<u32> first;
    std::vector<u32> count;
};

/// Packs every valid draw's instance transforms (normal matrices included) into one upload.
[[nodiscard]] Result<InstanceUpload> upload_draw_instances(rhi::IRhiDevice& device,
                                                          RingBufferArena& arena,
                                                          std::span<const PbrDrawItem> draws);

template <typename T>
[[nodiscard]] std::span<const u8> as_bytes(const T& value) noexcept {
    return std::span<const u8>(reinterpret_cast<const u8*>(&value), sizeof(T));
}

} // namespace yr::render::pbr_detail

#include "foliage_internal.hpp"
#include "grass_internal.hpp"

namespace yr::render {

struct PbrPipeline::Impl {
    bool late_transparents = false; ///< set_late_transparents
    PbrExternalLighting external_lighting{}; ///< set_external_lighting
    bool initialized = false;
    PbrPipelineDesc desc{};

    // Compiled shaders
    rhi::ShaderHandle ibl_env_vs{};
    rhi::ShaderHandle ibl_env_fs{};
    rhi::ShaderHandle ibl_env_equirect_fs{};
    rhi::ShaderHandle ibl_irradiance_vs{};
    rhi::ShaderHandle ibl_irradiance_fs{};
    rhi::ShaderHandle ibl_prefilter_vs{};
    rhi::ShaderHandle ibl_prefilter_fs{};
    rhi::ShaderHandle ibl_brdf_cs{};
    rhi::ShaderHandle shadow_vs{};
    rhi::ShaderHandle shadow_fs{};
    rhi::ShaderHandle shadow_mask_vs{};
    rhi::ShaderHandle shadow_mask_fs{};
    rhi::ShaderHandle gbuffer_vs{};
    rhi::ShaderHandle gbuffer_fs{};
    rhi::ShaderHandle gbuffer_legacy_fs{};
    // 2.5-B2 extended surface (terrain blend / parallax), with and without pixel depth offset.
    rhi::ShaderHandle gbuffer_ext_fs{};
    rhi::ShaderHandle gbuffer_ext_legacy_fs{};
    rhi::ShaderHandle gbuffer_pdo_fs{};
    rhi::ShaderHandle gbuffer_pdo_legacy_fs{};
    // per_instance_variation: base, legacy, extended, extended legacy.
    rhi::ShaderHandle gbuffer_var_vs{};
    std::array<rhi::ShaderHandle, 4> gbuffer_var_fs{};
    rhi::ShaderHandle transparent_vs{};
    rhi::ShaderHandle transparent_fs{};
    rhi::ShaderHandle gtao_cs{};
    rhi::ShaderHandle deferred_vs{};
    rhi::ShaderHandle deferred_fs{};

    // Pipelines
    rhi::PipelineHandle ibl_env_pso{};
    rhi::PipelineHandle ibl_env_equirect_pso{};
    rhi::PipelineHandle ibl_irradiance_pso{};
    rhi::PipelineHandle ibl_prefilter_pso{};
    rhi::ComputePipelineHandle ibl_brdf_pso{};
    rhi::PipelineHandle shadow_pso{};
    rhi::PipelineHandle shadow_mask_pso{};
    rhi::PipelineHandle gbuffer_pso{};        // 5 targets (full-color HDR emissive MRT)
    rhi::PipelineHandle gbuffer_legacy_pso{}; // 4 targets (no emissive MRT)
    rhi::PipelineHandle gbuffer_ext_pso{};
    rhi::PipelineHandle gbuffer_ext_legacy_pso{};
    rhi::PipelineHandle gbuffer_pdo_pso{};
    rhi::PipelineHandle gbuffer_pdo_legacy_pso{};
    std::array<rhi::PipelineHandle, 4> gbuffer_var_pso{}; // same order as gbuffer_var_fs
    /// 2.5-B2 rain wetness (set_surface_wetness).
    PbrSurfaceWetness wetness{};
    /// Item 176 procedural surface finish / terrain rock detail (set_surface_finish).
    PbrSurfaceFinish surface_finish{};
    rhi::PipelineHandle transparent_pso{};
    rhi::ComputePipelineHandle gtao_pso{};
    rhi::PipelineHandle deferred_pso{};

    // Samplers
    rhi::SamplerHandle linear_repeat_sampler{};
    rhi::SamplerHandle linear_clamp_sampler{};
    rhi::SamplerHandle point_clamp_sampler{};
    rhi::SamplerHandle shadow_cmp_sampler{};

    // Default fallback textures so every descriptor slot stays valid
    rhi::TextureHandle fallback_white_tex{};
    rhi::TextureHandle fallback_normal_tex{};
    rhi::TextureHandle fallback_black_tex{};
    rhi::TextureHandle fallback_cube_tex{};
    rhi::TextureHandle fallback_brdf_tex{};
    rhi::TextureHandle fallback_shadow_array_tex{};

    // Owned optional shadow array when caller leaves out_csm.shadow_array_tex invalid
    rhi::TextureHandle owned_shadow_array_tex{};
    // hdr_lit snapshot the water and transparent passes refract; (re)created at hdr_lit's extent
    rhi::TextureHandle scene_color_copy{};
    /// Copies replaced on resize while up to two frames may still read them on the GPU: freed
    /// once completed_submission_count() reaches ready_epoch (never wait_idle mid-recording).
    struct RetiredTexture {
        rhi::TextureHandle handle{};
        u64 ready_epoch = 0;
    };
    std::vector<RetiredTexture> retired_scene_copies;

    // Dynamic upload arenas
    pbr_detail::RingBufferArena ubo_arena{};
    pbr_detail::RingBufferArena point_light_arena{};
    pbr_detail::RingBufferArena instance_arena{};

    // Cached state for RDG callbacks
    IblResources last_ibl{};
    std::string ibl_source;
    /// Equirect source of the last custom-HDRI bake; kept until the next bake so the recorded
    /// command list can still read it after bake_ibl returns.
    rhi::TextureHandle hdri_equirect_tex{};
    u32 prefilter_mip_levels = 5;
    /// Highest prefilter mip of the IBL actually bound: the dynamic-sky set or the last bake.
    [[nodiscard]] f32 prefilter_max_mip_for(const IblResources& ibl) const noexcept {
        const bool dynamic = ibl.prefilter_cubemap.is_valid() && (ibl.prefilter_cubemap == atmo.ibl.prefilter[0] ||
                                                                 ibl.prefilter_cubemap == atmo.ibl.prefilter[1]);
        const u32 mips = dynamic ? pbr_detail::kSkyIblPrefilterMips : prefilter_mip_levels;
        return static_cast<f32>((mips > 1u ? mips : 1u) - 1u);
    }

    [[nodiscard]] Result<void> init_samplers_and_fallbacks(rhi::IRhiDevice& device);
    /// Copies src into dst, (re)creating dst at w x h (the old one is retired, not freed).
    [[nodiscard]] Result<void> snapshot_texture(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                                rhi::TextureHandle& dst, rhi::TextureHandle src, u32 width,
                                                u32 height, rhi::Format format, const char* name);
    pbr_detail::TerrainPassState terrain{};
    pbr_detail::FoliagePassState foliage{};
    [[nodiscard]] pbr_detail::FoliageContext foliage_context(rhi::IRhiDevice& device) noexcept;
    pbr_detail::GrassPassState grass{};
    /// Item 202 GPU-skinned / VAT draws (pbr_deform.cpp): pipelines created on first use, so a
    /// scene without deformed draws compiles and binds nothing new.
    struct DeformState {
        bool attempted = false;
        std::optional<Error> error;
        std::vector<rhi::ShaderHandle> shaders;
        rhi::PipelineHandle skinned_pso{}, skinned_legacy_pso{}, vat_pso{}, vat_legacy_pso{}, shadow_vat_pso{};
    } deform{};
    [[nodiscard]] Result<void> ensure_deform_pipelines(rhi::IRhiDevice& device);
    /// Deform G-Buffer pipeline of `draw` with its bindings 20/21 set (invalid handle: static draw).
    [[nodiscard]] Result<rhi::PipelineHandle> bind_deform_gbuffer(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd,
                                                                  const PbrDrawItem& draw, u32 instance_count,
                                                                  bool emissive_target);
    /// VAT shadow pipeline with its bindings set (invalid handle: not a VAT draw).
    [[nodiscard]] Result<rhi::PipelineHandle> bind_deform_shadow(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd,
                                                                 const PbrDrawItem& draw, u32 instance_count);
    void destroy_deform(rhi::IRhiDevice& device);
    /// Item 225 animated faces (pbr_face.cpp): pipelines created on the first draw with a face record.
    struct FaceState {
        bool attempted = false;
        std::optional<Error> error;
        std::vector<rhi::ShaderHandle> shaders;
        rhi::PipelineHandle gbuffer_pso{}, gbuffer_legacy_pso{}, shadow_pso{};
    } face_draw{};
    [[nodiscard]] Result<void> ensure_face_pipelines(rhi::IRhiDevice& device);
    [[nodiscard]] Result<rhi::PipelineHandle> bind_face_gbuffer(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd,
                                                                const PbrDrawItem& draw, bool emissive_target);
    [[nodiscard]] Result<rhi::PipelineHandle> bind_face_shadow(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd,
                                                               const PbrDrawItem& draw);
    void destroy_face(rhi::IRhiDevice& device);
    /// Phase I-4 object effects (pbr_surface_fx.cpp): each pipeline is compiled by its first draw.
    enum class FxVariant : u32 { Base, Extended, PixelDepth, Skinned, Face, Shadow, Transparent, Count };
    struct FxPipeline {
        rhi::PipelineHandle pso{};
        std::optional<Error> error;
    };
    struct FxState {
        bool attempted = false;
        std::optional<Error> error;
        std::shared_ptr<asset::IShaderCompiler> compiler;
        std::filesystem::path shader_dir;
        std::vector<rhi::ShaderHandle> shaders;
        std::array<FxPipeline, static_cast<usize>(FxVariant::Count)> pipelines{};
        rhi::TextureHandle no_fluid{}; ///< bound where a draw has no fluid layer
    } fx{};
    [[nodiscard]] Result<void> ensure_fx(rhi::IRhiDevice& device);
    [[nodiscard]] Result<rhi::PipelineHandle> fx_pipeline(rhi::IRhiDevice& device, FxVariant variant);
    [[nodiscard]] Result<void> bind_fx(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd, const PbrSurfaceFx& data);
    /// Pipeline of a draw with material.fx, its extra bindings set (invalid handle: the ordinary one).
    [[nodiscard]] Result<rhi::PipelineHandle> bind_fx_gbuffer(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd,
                                                              const PbrDrawItem& draw, bool pixel_depth);
    [[nodiscard]] Result<rhi::PipelineHandle> bind_fx_shadow(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd,
                                                             const PbrDrawItem& draw);
    [[nodiscard]] Result<rhi::PipelineHandle> bind_fx_transparent(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd,
                                                                  const PbrDrawItem& draw);
    void destroy_fx(rhi::IRhiDevice& device);
    [[nodiscard]] Result<void> init_terrain(rhi::IRhiDevice& device, asset::IShaderCompiler& compiler,
                                            const std::filesystem::path& shader_dir);
    void destroy_terrain(rhi::IRhiDevice& device);
    /// Item 213: control-map pipelines on first use; false = unavailable (splat path).
    [[nodiscard]] bool ensure_terrain_control(rhi::IRhiDevice& device);
    void destroy_terrain_control(rhi::IRhiDevice& device);
    /// Sets the control pipeline and bindings 14-15 when t has a usable control map; false = draw
    /// the splat pipeline instead.
    [[nodiscard]] Result<bool> bind_terrain_control(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                                    const PbrTerrainData& t, bool emissive, bool rect_holes);
    /// Clipmap terrain into the G-Buffer (own render pass, loads what the meshes wrote).
    [[nodiscard]] Result<void> render_terrain_gbuffer(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                                      const PbrCameraData& camera,
                                                      const PbrGbufferTargets& targets);
    [[nodiscard]] Result<void> init_terrain_vt(rhi::IRhiDevice& device, asset::IShaderCompiler& compiler,
                                               const std::filesystem::path& shader_dir);
    void destroy_terrain_vt(rhi::IRhiDevice& device);
    /// SVT page-id feedback from the depth buffer (after the terrain G-Buffer pass, outside it).
    [[nodiscard]] Result<void> render_terrain_vt_feedback(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                                          const PbrCameraData& camera, rhi::TextureHandle depth);
    /// Clipmap terrain as a caster into one CSM cascade slice (own render pass, depth loaded).
    [[nodiscard]] Result<void> render_terrain_shadow(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                                     const PbrCameraData& camera,
                                                     const std::array<f32, 16>& light_view_proj,
                                                     rhi::TextureHandle shadow_array, u32 cascade);

    // ECR-G07 dynamic sky (atmo_luts.cpp, cloud_noise.cpp, pbr_sky_ibl.cpp); compiled on first use.
    pbr_detail::AtmospherePassState atmo{};
    [[nodiscard]] Result<void> init_atmosphere(rhi::IRhiDevice& device);
    void destroy_atmosphere(rhi::IRhiDevice& device);
    [[nodiscard]] Result<void> init_clouds(rhi::IRhiDevice& device, asset::IShaderCompiler& compiler,
                                           const std::filesystem::path& shader_dir);
    [[nodiscard]] Result<void> record_clouds(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                             const PbrCameraData& camera);
    [[nodiscard]] Result<void> init_sky_ibl(rhi::IRhiDevice& device, asset::IShaderCompiler& compiler,
                                            const std::filesystem::path& shader_dir);
    [[nodiscard]] Result<void> record_sky_ibl(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                              const pbr_detail::AtmosphereGpu& gpu);
    /// The dynamic IBL set, or nullopt until dynamic_sky produced a complete one.
    [[nodiscard]] std::optional<IblResources> sky_ibl() const noexcept;

    pbr_detail::DecalPassState decals{};
    [[nodiscard]] Result<void> init_decals(rhi::IRhiDevice& device, asset::IShaderCompiler& compiler,
                                           const std::filesystem::path& shader_dir);
    void destroy_decals(rhi::IRhiDevice& device);
    pbr_detail::LightShaftPassState shafts{};
    [[nodiscard]] Result<void> init_light_shafts(rhi::IRhiDevice& device, asset::IShaderCompiler& compiler,
                                                 const std::filesystem::path& shader_dir);
    void destroy_light_shafts(rhi::IRhiDevice& device);

    pbr_detail::WaterPassState water{};
    pbr_detail::WaterfallPassState waterfall{};
    /// Cascades of the last render_deferred_lighting (cascade_count 0 = no shadow map bound).
    CsmCascadeData last_csm{.cascade_count = 0};
    f32 last_csm_texel = 1.0f / 1024.0f;
    void destroy_waterfalls(rhi::IRhiDevice& device);
    /// 2.5-B3: every waterfall over hdr_lit (after the water bodies); compiles the PSO on first use.
    [[nodiscard]] Result<void> render_waterfalls(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                                 const PbrCameraData& camera, const PbrLightData& lights,
                                                 const IblResources& ibl, rhi::TextureHandle depth,
                                                 rhi::TextureHandle hdr_lit, u32 width, u32 height);
    [[nodiscard]] Result<void> init_water(rhi::IRhiDevice& device, asset::IShaderCompiler& compiler,
                                          const std::filesystem::path& shader_dir);
    void destroy_water(rhi::IRhiDevice& device);
    [[nodiscard]] Result<void> init_water_fft(rhi::IRhiDevice& device, asset::IShaderCompiler& compiler,
                                              const std::filesystem::path& shader_dir);
    void destroy_water_fft(rhi::IRhiDevice& device);
    void destroy_water_fft_textures(rhi::IRhiDevice& device, pbr_detail::WaterFftState& f);
    /// Records spectrum -> row/column FFT -> resolve for body `w` into the textures of `f` (created on
    /// first use, h0 rebuilt when the spectrum parameters change); afterwards f.disp/slope hold its waves.
    [[nodiscard]] Result<void> update_water_fft(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                                const PbrWaterData& w, pbr_detail::WaterFftState& f);
    /// Interactive ripples (water_ripple.cpp): pipelines, then one update per set_water_ripples frame.
    [[nodiscard]] Result<void> init_water_ripple(rhi::IRhiDevice& device, asset::IShaderCompiler& compiler,
                                                 const std::filesystem::path& shader_dir);
    void destroy_water_ripple(rhi::IRhiDevice& device);
    [[nodiscard]] Result<void> update_water_ripple(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                                   const PbrCameraData& camera, const PbrLightData& lights);
    /// Splashes (water_splash.cpp): steps the CPU simulation with the ripple frame's contacts, then draws
    /// it over the water. Pipelines compile once a body asks for splashes.
    [[nodiscard]] Result<void> compile_water_splash(rhi::IRhiDevice& device);
    void destroy_water_splash(rhi::IRhiDevice& device);
    void update_water_splash(rhi::IRhiDevice& device, const PbrWaterData* body, f32 dt);
    [[nodiscard]] Result<void> render_water_splash(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                                   const PbrCameraData& camera, const PbrLightData& lights,
                                                   const IblResources& ibl, rhi::TextureHandle depth,
                                                   rhi::TextureHandle hdr_lit, u32 width, u32 height);
    /// The body the ripple frame names (null = none).
    [[nodiscard]] const PbrWaterData* ripple_body() const noexcept;
    /// Any body drawable.
    [[nodiscard]] bool water_drawable() const noexcept;
    [[nodiscard]] bool water_body_drawable(const PbrWaterData& w) const noexcept;
    /// G06 Planar/Rt: the reflection variant drawn for body `w` (kWaterVariantNone = SSR); compiles it
    /// on first use. `scene` receives the RT scene for kWaterVariantRt.
    [[nodiscard]] u32 select_water_variant(rhi::IRhiDevice& device, const PbrCameraData& camera,
                                           const PbrWaterData& w, PbrRayScene& scene);
    [[nodiscard]] Result<void> compile_water_variant(rhi::IRhiDevice& device, u32 variant);
    void destroy_water_variant(rhi::IRhiDevice& device, u32 variant);
    /// Water pipeline with the contact line for a reflection variant; invalid when it does not compile.
    [[nodiscard]] rhi::PipelineHandle water_meniscus_pipeline(rhi::IRhiDevice& device, u32 variant);
    /// Wet band drawn on solids before the water; invalid when it does not compile.
    [[nodiscard]] rhi::PipelineHandle water_wet_pipeline(rhi::IRhiDevice& device);
    /// Every water body over hdr_lit, in order: each snapshots depth/hdr_lit, then writes its surface
    /// into both targets.
    [[nodiscard]] Result<void> render_water(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                            const PbrCameraData& camera, const PbrLightData& lights,
                                            const IblResources& ibl, rhi::TextureHandle depth,
                                            rhi::TextureHandle hdr_lit, u32 width, u32 height);
    [[nodiscard]] Result<void> render_water_body(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                                 const PbrCameraData& camera, const PbrLightData& lights,
                                                 const IblResources& ibl, rhi::TextureHandle depth,
                                                 rhi::TextureHandle hdr_lit, u32 width, u32 height,
                                                 const PbrWaterData& w, pbr_detail::WaterFftState& fft_tex);
};

} // namespace yr::render

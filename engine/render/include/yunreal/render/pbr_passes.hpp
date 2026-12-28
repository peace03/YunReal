#pragma once

#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/render/render_graph.hpp"
#include "yunreal/render/surface_fx.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
#include <optional>
#include <limits>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace yr::render {

// GPU-driven foliage (ECR-G03/G04), defined in yunreal/render/foliage.hpp.
struct PbrFoliageData;
struct PbrFoliageMesh;
struct PbrFoliageImpostor;
struct FoliageBounds;
struct FoliageStats;
// GPU-generated grass (stage 2.5), defined in yunreal/render/grass.hpp.
struct PbrGrassData;
struct GrassStats;

struct PbrCameraData {
    std::array<f32, 16> view_proj{
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    std::array<f32, 16> inv_view_proj{
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    std::array<f32, 16> view{
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    std::array<f32, 16> proj{
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    std::array<f32, 16> prev_view_proj{
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    std::array<f32, 3> position{0.0f, 0.0f, 0.0f};
    /// Negative = orthographic camera with near distance -near_plane: the sign reaches the shaders,
    /// whose linearize_scene_depth (common/depth.slang) then treats depth as linear.
    f32 near_plane = 0.1f;
    f32 far_plane = 1000.0f;
    u32 width = 1280;
    u32 height = 720;
    std::array<f32, 2> jitter{0.0f, 0.0f};
    /// GTAO world-space horizon search radius (meters) and AO exponent (0 disables AO darkening).
    f32 gtao_radius = 1.2f;
    f32 gtao_intensity = 1.0f;
    /// Monotonic frame counter: rotates GTAO/PCSS/contact-shadow noise per frame so TAA converges it.
    u32 frame_index = 0;
    /// ECR-G09 (PostProcessVolume): sun contact shadows (march length capped at the max, meters)
    /// and micro-shadowing of the sun term by AO (0 = off). Defaults = the previous image.
    bool contact_shadows_enabled = false;
    f32 contact_shadow_max_length_m = 0.5f;
    f32 micro_shadow_intensity = 0.0f;
    /// PostProcessVolume.ssr_sky_occlusion: screen-space occlusion of the environment specular on
    /// opaque surfaces (0 = off, the previous image).
    f32 ssr_sky_occlusion = 0.0f;
    /// PostProcessVolume.foliage_transmission: pigment-tinted leaf transmission and sky light
    /// through the back face of thin translucent surfaces (0 = the previous image).
    f32 foliage_transmission = 0.0f;
    /// PostProcessVolume.gtao_min_radius_px: AO fades out where the radius projects below this many
    /// pixels (0 = off, the previous image).
    f32 gtao_min_radius_px = 0.0f;
    /// SkyAtmosphere sky_intensity * sky_tint: radiance scale of the visible sky (HDRI or default
    /// environment background), independent of the exposure. (1, 1, 1) = the previous image.
    std::array<f32, 3> sky_radiance_scale{1.0f, 1.0f, 1.0f};
    /// SkyAtmosphere.ibl_intensity: scale of the image-based (environment) diffuse and specular light.
    f32 ibl_intensity = 1.0f;

    [[nodiscard]] bool orthographic() const noexcept { return near_plane < 0.0f; }
    [[nodiscard]] f32 near_distance() const noexcept { return near_plane < 0.0f ? -near_plane : near_plane; }
    /// `distance` with the sign convention of near_plane (constants that shaders linearize depth with).
    [[nodiscard]] f32 signed_near(f32 distance) const noexcept { return orthographic() ? -distance : distance; }
    /// Eye for view vectors in shading. Orthographic rays are parallel: a point far behind the camera,
    /// so normalize(eye - P) is the same for the whole image. Perspective: `position`, bit for bit.
    [[nodiscard]] std::array<f32, 3> shading_eye() const noexcept {
        if (!orthographic()) return position;
        constexpr f32 kFar = 1.0e5f; // row 2 of `view` points at the viewer
        return {position[0] + view[2] * kFar, position[1] + view[6] * kFar, position[2] + view[10] * kFar};
    }
};

struct PbrLightData {
    ecs::DirectionalLight sun;
    std::array<f32, 3> sun_direction{0.4f, -0.8f, 0.3f};
    std::vector<ecs::PointLight> point_lights;
    std::vector<std::array<f32, 3>> point_light_positions;
};

/// ECR-G09 material layering (moss / dust / wetness over the base material), evaluated in the
/// G-Buffer from the world normal, a curvature estimate and optionally ORM occlusion. All amounts
/// 0 = the base material, pixel for pixel.
struct PbrMaterialLayering {
    f32 moss_amount = 0.0f;
    f32 dust_amount = 0.0f;
    f32 wetness = 0.0f;
    std::array<f32, 3> moss_color{0.16f, 0.24f, 0.07f};
    f32 moss_roughness = 0.85f;
    std::array<f32, 3> dust_color{0.55f, 0.5f, 0.42f};
    f32 dust_roughness = 0.95f;
    /// World normal.y where moss and dust begin (full coverage toward 1).
    f32 up_threshold = 0.5f;
    /// Concavity response of moss / flatness response of dust (0 = ignore curvature).
    f32 curvature_strength = 1.0f;
    /// true = moss also grows where the ORM texture's red (occlusion) channel is dark.
    bool use_occlusion = false;

    [[nodiscard]] bool active() const noexcept {
        return moss_amount > 0.0f || dust_amount > 0.0f || wetness > 0.0f;
    }
    [[nodiscard]] bool operator==(const PbrMaterialLayering&) const noexcept = default;
};

/// 2.5-B2 rain wetness (ecs::SurfaceWetness) over the terrain and the opaque meshes
/// (shaders/pbr/surface_wetness.slang): porous darkening and a water film everywhere rain reaches,
/// puddles in terrain hollows and material height maps, rain ripples on the puddles.
/// enabled = false leaves every pixel as it was.
struct PbrSurfaceWetness {
    bool enabled = false;
    f32 wetness = 0.5f;             ///< 0-1: darkening / film on exposed surfaces
    f32 puddle_coverage = 0.3f;     ///< 0-1: water level over the fill signal (0 = no puddles)
    f32 puddle_scale_m = 6.0f;      ///< patch noise size
    f32 hollow_radius_m = 2.0f;     ///< terrain hollow test radius (centre vs ring average)
    f32 hollow_depth_m = 0.06f;     ///< hollow depth that counts as fully low
    f32 puddle_roughness = 0.05f;
    f32 puddle_min_normal_y = 0.92f; ///< puddles only on flatter ground
    f32 rain_intensity = 0.0f;      ///< 0-1: share of ripple cells with a falling drop (0 = no rain)
    f32 ripple_size_m = 0.35f;      ///< ripple cell size (one drop at a time per cell and layer)
    f32 ripple_strength = 0.25f;    ///< ripple normal slope scale
    f32 time_seconds = 0.0f;        ///< ripple clock

    [[nodiscard]] bool operator==(const PbrSurfaceWetness&) const noexcept = default;
};

/// Item 176 procedural surface finish (shaders/pbr/surface_detail.slang). All zero = off: the
/// G-Buffer shaders skip both layers and the image is unchanged.
struct PbrSurfaceFinish {
    /// Mesh finish strength 0-1: macro albedo / roughness variation, micro detail normal, smudges,
    /// scratches and dust (scaled per material by PbrMaterialData::surface_detail).
    f32 surface_detail = 0.0f;
    /// Terrain cliff strength 0-1: world-aligned strata, fractures and weathering streaks.
    f32 rock_detail = 0.0f;
    /// Feature size multiplier of the rock detail (1 = ~1.5 m strata, ~2.5 m fracture cells).
    f32 rock_detail_scale = 1.0f;
    /// ECR-G16: camera distance (m) where the rock detail starts fading (gone at 2x); 0 = never.
    f32 rock_detail_fade_distance_m = 0.0f;
    /// ECR-G16 0-1: ~40 m patches where the rock detail fades out (breaks wall-wide banding).
    f32 rock_detail_patchiness = 0.0f;

    [[nodiscard]] bool operator==(const PbrSurfaceFinish&) const noexcept = default;
};

/// ECR-G09 deferred decal: a box (model maps the unit cube [-0.5, 0.5]^3 to world) projected
/// along its local -Y onto the G-Buffer. Albedo/normal/roughness blend by color.a times the
/// per-channel strengths; emissive, metallic and translucency stay untouched.
struct PbrDecalData {
    std::array<f32, 16> model{
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    rhi::TextureHandle albedo_tex{}; ///< invalid = color only
    rhi::TextureHandle normal_tex{}; ///< invalid = normals untouched
    std::array<f32, 4> color{1.0f, 1.0f, 1.0f, 1.0f};
    f32 albedo_strength = 1.0f;
    f32 normal_strength = 1.0f;
    f32 roughness = 0.5f;
    f32 roughness_strength = 0.0f;
    f32 angle_fade_deg = 70.0f;
    f32 fade_distance_m = 64.0f; ///< 0 = no distance fade
    i32 sort_order = 0;          ///< ascending draw order (higher on top)
    /// Item 176 procedural pattern (no texture needed): 0 texture / flat colour, 1 crack,
    /// 2 water stain, 3 moss, 4 grime. Textures, when given, multiply the pattern.
    u32 kind = 0;
    f32 pattern_scale_m = 1.0f; ///< pattern feature size on the decal plane (m)
    u32 seed = 0;
    /// Trim sheet: sub-rectangle (u0, v0, u1, v1) of the textures mapped onto the box.
    std::array<f32, 4> uv_rect{0.0f, 0.0f, 1.0f, 1.0f};
    /// ECR-G18: procedural pattern albedo lerped toward stain_color by stain_mix (0 = unchanged).
    std::array<f32, 3> stain_color{0.6f, 0.58f, 0.52f};
    f32 stain_mix = 0.0f;
};

/// Item 176 light shaft card: a unit box (model maps [-0.5, 0.5]^3 to world) holding a soft beam
/// of light that travels along its local -Y; additive in-scattering into hdr_lit before TAA.
struct PbrLightShaftData {
    std::array<f32, 16> model{
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    /// In-scattered radiance per meter of beam (linear, already sun-scaled by the runtime).
    std::array<f32, 3> radiance{0.0f, 0.0f, 0.0f};
    f32 phase_g = 0.6f;     ///< Henyey-Greenstein forward scattering (brighter toward the light)
    f32 softness = 0.5f;    ///< 0-1 share of the cross-section that fades to the edge
    f32 noise = 0.5f;       ///< 0-1 dust streak modulation
    f32 near_fade_m = 2.0f; ///< fades as the camera comes within this distance of the beam
    u32 seed = 0;
};

struct PbrMaterialData {
    std::array<f32, 4> base_color_factor{1.0f, 1.0f, 1.0f, 1.0f};
    f32 metallic_factor = 1.0f;
    f32 roughness_factor = 1.0f;
    /// Linear HDR emissive radiance (may exceed 1: neon, lava, energy orbs).
    std::array<f32, 3> emissive_factor{0.0f, 0.0f, 0.0f};
    rhi::TextureHandle albedo_tex{};
    rhi::TextureHandle normal_tex{};
    rhi::TextureHandle metallic_roughness_tex{};
    rhi::TextureHandle emissive_tex{};
    /// Red = ambient occlusion of indirect light (opaque G-buffer pass); invalid = unoccluded.
    rhi::TextureHandle occlusion_tex{};
    /// > 0: alpha-tested (glTF MASK); fragments with albedo alpha below it are discarded.
    f32 alpha_cutoff = 0.0f;
    /// UV transform of every material texture slot but the detail layer, applied in the shaders to
    /// TEXCOORD_0 (which already holds any baked glTF KHR_texture_transform):
    /// u' = [0] * u + [1] * v + [4], v' = [2] * u + [3] * v + [5]. Identity by default.
    std::array<f32, 6> uv_transform{1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
    /// glTF normalTexture.scale: multiplies the tangent-space normal's XY.
    f32 normal_scale = 1.0f;
    /// glTF alphaMode BLEND: alpha-blended in the transparent forward pass.
    bool transparent = false;
    /// KHR_materials_transmission: share of light refracted through the surface (glass, water).
    f32 transmission = 0.0f;
    f32 ior = 1.5f;
    /// Path length (meters) after which transmitted light is tinted to base_color (Beer-Lambert).
    f32 absorption_distance = 4.0f;
    /// false = back faces culled (glTF doubleSided / .yun.mat double_sided).
    bool double_sided = true;
    /// false = winding is unreliable (asset::SubMesh::normals_match_winding): draw both faces with
    /// the authored vertex normals, ignoring double_sided.
    bool trust_winding = true;
    /// Thin-surface back-lighting share (foliage, cloth); 0 = off.
    f32 translucency = 0.0f;
    /// Detail layer: tiled albedo/normal blended over the base maps by detail_strength.
    rhi::TextureHandle detail_albedo_tex{};
    rhi::TextureHandle detail_normal_tex{};
    std::array<f32, 2> detail_tiling = {8.0f, 8.0f};
    f32 detail_strength = 0.0f;
    /// Triplanar blend on steep slopes (normal.y below the threshold); 0 strength = off.
    f32 triplanar_slope_threshold = 0.82f;
    f32 triplanar_strength = 0.0f;
    /// Clamp (meters) for the refracted view path used by transmission absorption.
    f32 max_refraction_path = 1.0f;
    /// Water: shoreline foam depth (meters, 0 = off) and normal-map scroll speed.
    f32 water_foam_depth = 0.0f;
    f32 water_normal_scroll_speed = 0.0f;
    /// Transparent surfaces (glass): share of the specular taken from a screen-space reflection
    /// of the opaque scene (0 = environment only); misses and off-screen rays keep the environment.
    f32 ssr_reflection = 0.0f;
    /// Transparent surfaces: scale of the environment (IBL / sky) specular, < 1 where canopy or
    /// eaves hide the sky that a window would mirror (reflection occlusion). SSR hits are unscaled.
    f32 env_reflection = 1.0f;
    /// Rim highlight (ctx.setHighlight): rgb color, a intensity (0 = off). Added to the
    /// G-Buffer emissive before TAA, so highlighted instances batch separately.
    std::array<f32, 4> highlight{0.0f, 0.0f, 0.0f, 0.0f};
    /// ECR-G09 moss / dust / wetness layers.
    PbrMaterialLayering layering{};
    /// 2.5-B2 height map (R, 1 = top): parallax occlusion relief and rain puddles; invalid = none.
    rhi::TextureHandle height_tex{};
    /// Relief depth (meters) of height_tex for parallax occlusion mapping; 0 = off.
    f32 parallax_depth_m = 0.0f;
    /// Most ray-march steps (grazing views; 4 at normal incidence).
    f32 parallax_steps = 16.0f;
    /// Parallax hit written to the depth buffer (pixel depth offset).
    bool pixel_depth_offset = false;
    /// Rain puddles (PbrSurfaceWetness) fill the low points of height_tex.
    bool height_puddles = false;
    /// Terrain blend band (meters above the terrain under the mesh; 0 = off): the terrain's layers
    /// creep up the mesh by a height-lerp against its occlusion (crevices first); ground and mesh
    /// meet at mid band on vertical faces.
    f32 terrain_blend_height_m = 0.0f;
    /// Height-lerp transition depth (smaller = sharper edge between ground and mesh).
    f32 terrain_blend_depth = 0.15f;
    /// Share of the terrain normal taken where the ground covers the mesh.
    f32 terrain_blend_normal = 0.7f;
    /// 0-1: ground share added on up-facing parts (x normal.y / 2) and taken from overhangs.
    f32 terrain_blend_up_bias = 0.5f;

    /// Drawn with the extended G-Buffer shaders (terrain blend / parallax / height-map puddles).
    /// Item 176: share of the scene's surface finish (PbrSurfaceFinish::surface_detail) this
    /// material takes; 0 opts out (hero scans, decals baked into the texture).
    f32 surface_detail = 1.0f;
    /// Scalar "per_instance_variation" (0-1, 0 = off): each placement of a GPU-instanced draw gets
    /// its own small albedo hue / value and roughness offset (PbrInstanceTransform::variation_seed).
    f32 per_instance_variation = 0.0f;
    /// Item 176 interior mapping (window glass): room depth in UV units (0 = off). Rooms tile the
    /// UV grid (room_size, origin room_offset); the glass shows a furnished room as albedo plus a
    /// lamp (interior_light radiance x interior_light_color) and curtains (0-1).
    f32 interior_depth = 0.0f;
    std::array<f32, 2> interior_room_size{1.0f, 1.0f};
    std::array<f32, 2> interior_room_offset{0.0f, 0.0f};
    f32 interior_seed = 0.0f;
    f32 interior_light = 0.0f;
    std::array<f32, 3> interior_light_color{1.0f, 0.72f, 0.45f};
    f32 interior_curtains = 0.0f;
    f32 interior_brightness = 0.6f;
    /// Phase I-4 dissolve / fluid / cloak / see-through (surface_fx.hpp); null = the ordinary
    /// pipelines. Shared by every part of one entity, so batching compares the pointer.
    std::shared_ptr<const PbrSurfaceFx> fx;

    [[nodiscard]] bool needs_surface_ext() const noexcept {
        return terrain_blend_height_m > 0.0f ||
               (height_tex.is_valid() && (parallax_depth_m > 0.0f || height_puddles));
    }

    /// Skipped by CSM and the G-Buffer; drawn back-to-front by render_transparent. An alpha-tested
    /// (MASK) material stays in the G-Buffer whatever its base color alpha: glTF multiplies that
    /// alpha into the cutoff test instead of blending.
    [[nodiscard]] bool is_transparent() const noexcept {
        return transparent || transmission > 0.0f || (alpha_cutoff <= 0.0f && base_color_factor[3] < 0.999f);
    }

    /// Alpha-test cutoff of the passes that cannot blend (foliage G-Buffer and casters, impostor
    /// bake): MASK keeps its cutoff, BLEND without transmission is tested at 0.5 (coverage, resolved
    /// by TAA), anything else is opaque (0).
    [[nodiscard]] f32 coverage_cutoff() const noexcept {
        if (alpha_cutoff > 0.0f) return alpha_cutoff;
        return transparent && transmission <= 0.0f ? 0.5f : 0.0f;
    }

    [[nodiscard]] bool operator==(const PbrMaterialData&) const noexcept = default;
};

/// One placement of a GPU-instanced draw (column-major matrices, like PbrDrawItem::model_matrix).
struct PbrInstanceTransform {
    std::array<f32, 16> model{
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    std::array<f32, 16> prev_model{
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    /// Persistent id of this placement in [0, 1), 0 = none (instance_variation_seed). Not the draw
    /// index: that changes when an instance switches LOD or streams, which would pop its color.
    f32 variation_seed = 0.0f;
};

/// PbrInstanceTransform::variation_seed of a stable instance key: never 0, 23 bits.
[[nodiscard]] constexpr f32 instance_variation_seed(u64 key) noexcept {
    return static_cast<f32>(((key + 1u) * 0x9E3779B97F4A7C15ull >> 41u) | 1u) / 8388608.0f;
}

/// One indexed draw. With `instances` empty it draws once with model_matrix/prev_model_matrix;
/// otherwise it is a single instanced draw_indexed over every entry and the two matrices are unused.
/// Item 202 deformed geometry. Both handles invalid = the ordinary static path (bit-identical).
struct PbrDeformData {
    /// GPU-skinned draw: vertex_buffer holds this frame's skinned vertices and this buffer last
    /// frame's object-space positions (float4 per vertex) for the deformation motion vector.
    rhi::BufferHandle prev_positions{};
    /// Item 225: facial shading record of a GPU-skinned draw (two float4 per vertex, gbuffer_face.slang:
    /// occlusion, roughness, eyelid crease, shadow caster offset). With it, prev_positions may be
    /// stale: face_history false = motion from the instance matrices only.
    rhi::BufferHandle face_shade{};
    bool face_history = false;
    /// VAT draw: frames x vertices float4 (xyz position, w octahedral normal bits, vat_bake.hpp);
    /// vertex_buffer supplies the rest mesh (uv, tangent) and the vertex ids.
    rhi::BufferHandle vat_frames{};
    u32 vat_vertex_count = 0;
    u32 vat_frame_count = 0;
    /// VAT time per instance (or one entry for the draw): x frame (fractional, wraps), y last
    /// frame's value. Missing entries play frame 0.
    std::vector<std::array<f32, 2>> vat_time;
    /// Index range {first_index, index_count} the CSM cascades draw instead of the draw's own
    /// (a coarser mesh LOD in the same index buffer); index_count 0 = the draw's range.
    std::array<u32, 2> shadow_range{};
};

struct PbrDrawItem {
    std::array<f32, 16> model_matrix{
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    std::array<f32, 16> prev_model_matrix{
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    rhi::BufferHandle vertex_buffer{};
    rhi::BufferHandle index_buffer{};
    u32 index_count = 0;
    u32 first_index = 0; // sub-range of a shared index buffer (one glTF primitive)
    PbrMaterialData material;
    std::vector<PbrInstanceTransform> instances;
    /// World AABB of every instance (min xyz, max xyz); read only when `cullable`.
    std::array<f32, 6> world_bounds{};
    /// true: the CSM and G-Buffer passes skip this draw where world_bounds lies outside the pass's
    /// clip volume (its per-draw constants are still uploaded, so ring offsets do not depend on the
    /// view). The runtime sets it for World Partition streamed entities only.
    bool cullable = false;
    PbrDeformData deform;
};

struct PbrGbufferTargets {
    rhi::TextureHandle albedo{};
    rhi::TextureHandle normal{};
    rhi::TextureHandle roughness_metallic{};
    rhi::TextureHandle velocity{};
    rhi::TextureHandle depth{};
    rhi::TextureHandle gtao{};
    /// Optional RGBA16_FLOAT full-color HDR emissive MRT. Without it the G-Buffer writes 4 targets
    /// and deferred lighting falls back to albedo x scalar emissive strength.
    rhi::TextureHandle emissive{};
};

struct IblResources {
    rhi::TextureHandle env_cubemap{};
    rhi::TextureHandle irradiance_cubemap{};
    rhi::TextureHandle prefilter_cubemap{};
    rhi::TextureHandle brdf_lut{};
    /// Baked from an equirectangular `.hdr` file: the env cubemap doubles as the skybox.
    bool is_custom_hdri = false;
};

struct CsmCascadeData {
    static constexpr u32 kMaxCascades = 4;
    u32 cascade_count = kMaxCascades;
    std::array<std::array<f32, 16>, kMaxCascades> light_view_proj{};
    std::array<f32, kMaxCascades> split_depths{10.0f, 30.0f, 90.0f, 250.0f};
    rhi::TextureHandle shadow_array_tex{};
};

/// Software sparse virtual texture of the terrain macro albedo (ECR-G02): 128 px pages with a
/// 4 px border (136 px payload, one Texture2DArray slice each) addressed per mip through an RGBA8
/// indirection texture. A 1/8-resolution compute pass after the terrain G-Buffer turns depth into
/// the page ids pixels need (take_terrain_vt_feedback reads them back a few frames later).
namespace terrain_vt {
inline constexpr u32 kPageTexels = 128;
inline constexpr u32 kPageBorder = 4;
inline constexpr u32 kPagePayload = kPageTexels + 2u * kPageBorder; // 136
inline constexpr u32 kMaxPagesPerSide = 256;                       // 32768 px virtual
inline constexpr u32 kMaxMips = 9;                                 // 256 -> 1 pages per side
inline constexpr u32 kFeedbackDownscale = 8;
inline constexpr u32 kNoPage = 0xFFFFFFFFu;

[[nodiscard]] constexpr u32 pack_page_id(u32 mip, u32 x, u32 y) noexcept {
    return (mip << 16u) | (y << 8u) | x;
}
[[nodiscard]] constexpr u32 page_mip(u32 id) noexcept { return id >> 16u; }
[[nodiscard]] constexpr u32 page_y(u32 id) noexcept { return (id >> 8u) & 0xFFu; }
[[nodiscard]] constexpr u32 page_x(u32 id) noexcept { return id & 0xFFu; }
/// Indirection texel of a page: physical slice (r low byte, g high byte), resident mip (b), a = 255.
[[nodiscard]] constexpr std::array<u8, 4> indirection_texel(u32 slice, u32 resident_mip) noexcept {
    return {static_cast<u8>(slice & 0xFFu), static_cast<u8>((slice >> 8u) & 0xFFu),
            static_cast<u8>(resident_mip), 255u};
}
} // namespace terrain_vt

/// GPU data of one heightfield terrain (ECR-G01), drawn as a geometry clipmap inside the
/// G-Buffer pass (pass "terrain_gbuffer", after the meshes, depth/colors loaded) and every CSM
/// cascade (passes "terrain_shadow_<c>"). Built by the runtime from an ecs::Terrain.
struct PbrTerrainData {
    static constexpr u32 kMaxLayers = 8;
    static constexpr u32 kMaxControlLayers = 32;
    static constexpr u32 kMaxHoles = 8;
    rhi::TextureHandle heights{};            ///< R32_FLOAT, width x depth samples, meters (local Y)
    /// Item 213: optional Terrain3D-style control map, R32_UINT width x depth (one texel per height
    /// sample): base layer bits 27-31, overlay layer 22-26, overlay blend 14-21, hole bit 2. When valid
    /// it replaces the splat maps and allows up to kMaxControlLayers layers (control_tiling_m); its
    /// holes only cut the G-Buffer (CSM casters keep the ground).
    rhi::TextureHandle control_map{};
    bool control_holes = false; ///< some control texel has the hole bit (selects the discard variant)
    std::array<f32, kMaxControlLayers> control_tiling_m{};
    std::array<rhi::TextureHandle, 2> splatmaps{}; ///< RGBA8 weights of layers 0-3 / 4-7 (UV = local XZ / extent)
    /// Layer arrays need array_size >= 2 (a single slice gets a plain 2D view).
    rhi::TextureHandle layer_albedo_height{}; ///< Texture2DArray RGBA8_SRGB: rgb albedo, a height
    rhi::TextureHandle layer_normal{};       ///< Texture2DArray RGBA8_UNORM tangent-space normals
    rhi::TextureHandle layer_orm{};          ///< Texture2DArray RGBA8_UNORM occlusion/roughness/metallic
    rhi::TextureHandle macro_albedo{};       ///< Optional far-distance color over the whole terrain
    /// Optional RGBA8_UNORM detail normal over the whole terrain (UV = local XZ / extent, also with the
    /// SVT): tangent normal over the heightmap surface, top-down projected; r = +X, g = +Z, b = up.
    rhi::TextureHandle macro_normal{};
    /// Optional SVT macro albedo (used instead of macro_albedo when both handles are valid):
    /// RGBA8_UNORM indirection of vt_pages^2 texels with vt_mip_count mips (terrain_vt texels) and
    /// the 136 x 136 page cache Texture2DArray (array_size >= 2). UV = local XZ / extent.
    rhi::TextureHandle vt_indirection{};
    rhi::TextureHandle vt_physical{};
    u32 vt_pages = 0;     ///< pages per side at mip 0 (power of two <= 256)
    u32 vt_mip_count = 0; ///< log2(vt_pages) + 1
    std::array<f32, 3> origin{0.0f, 0.0f, 0.0f}; ///< world position of sample (0, 0)
    u32 width = 0;
    u32 depth = 0;
    f32 sample_spacing_m = 1.0f;
    f32 min_height = 0.0f; ///< local height range (culling bounds)
    f32 max_height = 0.0f;
    u32 layer_count = 0;
    std::array<f32, kMaxLayers> layer_tiling_m{2.0f, 2.0f, 2.0f, 2.0f, 2.0f, 2.0f, 2.0f, 2.0f};
    u32 cliff_layer = 0;
    f32 cliff_slope_threshold = 0.82f;
    f32 blend_depth = 0.2f;
    f32 detail_fade_start_m = 40.0f;
    f32 detail_fade_end_m = 120.0f;
    /// Near-field macro tint 0-1 (0 = off): layer albedo * low-frequency macro / layer tile average.
    f32 macro_tint_strength = 0.0f;
    f32 macro_tint_blur_m = 0.0f; ///< tint macro texel floor (m); 0 = the regular macro sample
    bool anti_tiling = false;     ///< noise-picked layer UV offsets against tile repetition
    f32 macro_normal_strength = 1.0f; ///< 0-1 scale of the macro detail tangent xy (used only with macro_normal)
    /// Cliff-layer normal map triplanar at this tile size (m) on cliff slopes at every distance; 0 = off.
    f32 steep_detail_tiling_m = 0.0f;
    f32 steep_detail_strength = 1.0f; ///< 0-1
    /// Terrain-local XZ rectangles (min x, min z, max x, max z) that no terrain pass draws
    /// (G-Buffer, CSM casters, SVT feedback); the first hole_count are used.
    std::array<std::array<f32, 4>, kMaxHoles> holes{};
    u32 hole_count = 0;
    f32 clipmap_cell_m = 0.5f;
    u32 clipmap_levels = 7;
    bool cast_shadows = true;
    /// ECR-G09 moss / dust / wetness over the splatted layers (all 0 = unchanged terrain).
    PbrMaterialLayering layering{};
};

enum class WaterWaveMode : u32 { Gerstner = 0, Fft = 1 };
/// Sea state source: Manual (wave_length_m, wave_height_m), Jonswap (fetch-limited, from
/// wind_speed_mps and fetch_km), Phillips (Tessendorf, fully developed from wind_speed_mps).
enum class WaterSpectrum : u32 { Manual = 0, Jonswap = 1, Phillips = 2 };
/// Ssr: screen-space ray march, misses fall back to the IBL. Planar: the opaque pixels above the
/// sea plane are projected to their mirror pixel (pixel-projected planar reflection for calm water),
/// misses fall back to the IBL. Rt: Ssr whose misses trace the RT scene (set_water_ray_scene), RT
/// misses fall back to the IBL. Planar/Rt pipelines compile on first use; Rt without ray query or
/// RT scene, a failed compile, or a camera below the sea (Planar) renders as Ssr (one warning).
enum class WaterReflectionMode : u32 { Ibl = 0, Ssr = 1, Planar = 2, Rt = 3 };

/// Ray-traced scene the water "rt" reflection traces: a TLAS whose instance_id indexes
/// `instances` (RtGiPipeline layout: per instance float4 albedo, float4 emissive, float4
/// (roughness, metallic, 0, 0)). Returned by RtGiPipeline::ray_scene() once its TLAS is built.
struct PbrRayScene {
    rhi::AccelStructHandle tlas{};
    rhi::BufferHandle instances{};
    u64 instances_offset_bytes = 0;
    u64 instances_size_bytes = 0;
    f32 max_distance = 100.0f; ///< ray length (m)
    f32 max_radiance = 64.0f;  ///< luminance clamp on traced radiance
};

/// Most water bodies set_waters draws per frame (the rest are ignored).
inline constexpr u32 kMaxWaterBodies = 8;

/// One water body (ECR-G05/G06), POD mirror of ecs::WaterSurface. Drawn by render_transparent
/// (and the RDG deferred_lighting pass) before the transparent meshes: it snapshots depth and
/// hdr_lit, then writes the displaced surface into hdr_lit and the real depth buffer.
struct PbrWaterData {
    f32 sea_level_y = 0.0f;
    /// Wave clock (seconds); wrapped into [0, water::kRepeatSeconds) by the pipeline.
    f32 time_seconds = 0.0f;
    WaterWaveMode wave_mode = WaterWaveMode::Gerstner;
    f32 wave_height_m = 0.6f;
    f32 wave_length_m = 40.0f;
    f32 wind_speed_mps = 8.0f;
    f32 wind_dir_deg = 0.0f;
    f32 wind_spread = 0.7f;
    f32 choppiness = 0.6f;
    f32 wave_speed_scale = 1.0f;
    u32 wave_seed = 1u;
    std::array<f32, 3> absorption_rgb{0.45f, 0.07f, 0.02f};
    std::array<f32, 3> scatter_color{0.0f, 0.20f, 0.26f};
    f32 scatter_strength = 1.0f;
    f32 max_depth_m = 60.0f;
    f32 edge_fade_m = 0.15f;
    f32 shore_foam_depth_m = 1.2f;
    f32 shore_foam_intensity = 1.0f;
    f32 crest_foam_threshold = 0.0f;
    f32 crest_foam_intensity = 1.0f;
    rhi::TextureHandle foam_tex{};          ///< optional RGBA8 foam pattern (R), tiles every 4 m
    rhi::TextureHandle shore_foam_mask_tex{}; ///< optional RGBA8 mask (R scales shore foam) over shore_foam_mask_rect
    std::array<f32, 4> shore_foam_mask_rect{}; ///< world XZ of mask uv (0, 0) and the XZ extent of uv (1, 1)
    rhi::TextureHandle detail_normal_tex{}; ///< optional tangent-space ripple normals, tiles every 8 m
    u32 clipmap_levels = 6;
    f32 clipmap_cell_m = 0.5f;
    WaterReflectionMode reflection_mode = WaterReflectionMode::Ssr;
    f32 reflection_strength = 1.0f;
    f32 caustics_intensity = 1.0f;
    f32 caustics_scale_m = 6.0f;
    f32 caustics_max_depth_m = 12.0f;
    f32 wet_band_m = 0.6f;
    f32 wet_runup_m = 0.8f;
    f32 wet_darken = 0.5f;
    f32 wet_roughness_drop = 0.7f;
    /// World XZ rectangle (min x, min z, max x, max z) the surface is clamped to (lakes, pools);
    /// max <= min on either axis (the default all zero) = unbounded ocean.
    std::array<f32, 4> bounds_xz{};
    /// World XZ disc (center x, center z, radius; radius <= 0 = none), intersected with bounds_xz.
    std::array<f32, 3> disc_xz_radius{};
    /// Rim of a bounded body fades into the scene over this many meters (also scales its caustics).
    f32 edge_softness_m = 1.0f;
    WaterSpectrum wave_spectrum = WaterSpectrum::Manual;
    f32 fetch_km = 100.0f;
    /// 0-1 FFT tile-repetition breakup (0 = off, bit-identical).
    f32 detiling = 0.0f;
    /// Waves fade toward the shore over this water depth (m); 0 = off (bit-identical).
    f32 shallow_depth_m = 0.0f;
    /// SSR reach (m) of the reflected ray; 0 = a quarter of the camera far plane (bit-identical).
    f32 ssr_max_distance_m = 0.0f;
    /// 2.5-B3 FFT crest foam persistence: foam left by a breaking crest fades over this many seconds
    /// (per-cascade Jacobian minimum relaxed toward 1, accumulated in the FFT tiles). 0 = off.
    f32 foam_decay_s = 0.0f;
    /// 2.5-B3 whitecap coverage follows wind_speed_mps (Monahan & O'Muircheartaigh 1980,
    /// W ~ U^3.41, crest_foam_threshold kept at 8 m/s). false = threshold as given (bit-identical).
    bool whitecaps_from_wind = false;
    /// Item 181 weather: wave amplitude multiplier on top of the spectrum (FFT: scales h(k, t) on
    /// the GPU, no h0 rebuild; Gerstner: scales Hs). 1 = off (bit-identical).
    f32 amplitude_scale = 1.0f;
    /// Item 181 weather: effective wind (m/s) the whitecap coverage follows (Monahan, relative to
    /// wind_speed_mps); 0 = off (bit-identical).
    f32 weather_wind_mps = 0.0f;
    /// Interactive ripples from set_water_ripples contacts, added on top of the waves; 0 = off
    /// (bit-identical, nothing dispatched). One body has them at a time.
    f32 ripple_strength = 0.0f;
    f32 ripple_area_m = 16.0f;    ///< side of the square grid around the camera
    u32 ripple_resolution = 512u; ///< cells per side (64-1024, multiple of 8)
    f32 ripple_decay_s = 2.5f;    ///< a free ripple shrinks to 1/e in this time
    f32 ripple_caustics = 1.0f;   ///< strength of the sunlight the ripples focus on the bed (0 = off)
    f32 ripple_caustics_depth_m = 1.0f; ///< depth the bed light is sharpest at
    /// Splashes (film and droplets) from set_water_ripples contacts, with or without ripples; 0 = off.
    f32 splash_strength = 0.0f;
    f32 splash_droplets = 1.0f; ///< droplet count multiplier
    /// Curved contact line against anything standing in the water; 0 = off (bit-identical).
    f32 meniscus_strength = 0.0f;
    f32 meniscus_width_m = 0.008f;
};

/// A body crossing the surface this frame: world centre at its start and end, waterline radius (m) and,
/// on the frame it falls in from above, its downward speed.
struct WaterRippleContact {
    std::array<f32, 3> from{};
    std::array<f32, 3> to{};
    f32 radius = 0.1f;
    f32 impact_mps = 0.0f;
    u64 body = 0; ///< circles of one body share it (one splash)
};

struct PbrWaterRippleFrame {
    f32 dt = 0.0f; ///< simulated seconds since the last frame (0 = paused, the ripples hold still)
    u32 body = 0;  ///< index into set_waters
    std::vector<WaterRippleContact> contacts{};
};

struct PbrWaterSplashInfo {
    u32 films = 0;
    u32 droplets = 0;
};

struct PbrWaterRippleInfo {
    bool active = false;    ///< false: calm, nothing computed or sampled
    u32 last_steps = 0;     ///< fixed solver steps recorded by the last frame
    u64 total_steps = 0;
    rhi::TextureHandle field{}; ///< RGBA16F: height (m), dh/dx, dh/dz
    rhi::TextureHandle light{}; ///< RGBA16F: x = bed light, 1 = flat water
    std::array<f32, 2> origin_xz{}; ///< world corner of texel (0, 0)
    f32 cell_m = 0.0f;
    u32 resolution = 0;
};

/// 2.5-B3 waterfall sheet (ecs::Waterfall in world space): a ribbon along `path` (top first) drawn
/// after the water bodies, lit and alpha-blended over hdr_lit (no depth write). Its streak pattern
/// flows with a two-phase flowmap (Vlachos 2010) in travel-time space, so the streaks stretch as
/// gravity accelerates the water; foam grows with the drop and where the sheet meets the scene depth
/// (rocks, the pool surface). An optional pool foam disc at the foot spreads with the same flowmap.
struct PbrWaterfallData {
    std::vector<std::array<f32, 3>> path;     ///< world-space centre line, top first (2-16 points)
    std::array<f32, 3> side{1.0f, 0.0f, 0.0f}; ///< world across-sheet axis (made normal to the path)
    f32 width_m = 3.0f;          ///< sheet width at the lip
    f32 spread = 1.5f;           ///< width multiplier at the foot
    f32 bulge_m = 0.15f;         ///< convex bow of the sheet's cross-section (toward its normal)
    f32 lip_speed_mps = 1.5f;    ///< flow speed at the lip; v = sqrt(v0^2 + 2 g drop) below
    f32 stretch = 1.0f;          ///< 0-1 gravity stretch of the streaks (1 = physical travel time)
    f32 streak_scale_m = 0.5f;   ///< streak width at the lip
    f32 flow_cycle_s = 1.0f;     ///< flowmap phase period (each phase resets once per cycle)
    f32 opacity = 0.9f;          ///< 0-1 coverage of the aerated sheet
    f32 foam = 0.85f;            ///< 0-1 white aeration once fallen ~2 m
    f32 foam_depth_m = 0.6f;     ///< depth-fade foam band where the sheet meets geometry / water
    std::array<f32, 3> water_color{0.45f, 0.56f, 0.52f}; ///< tint of thin, unaerated water
    f32 pool_foam_radius_m = 0.0f; ///< foam disc radius on the pool at the foot (0 = none)
    f32 time_seconds = 0.0f;
};

/// Most waterfalls set_waterfalls draws per frame (the rest are ignored).
inline constexpr u32 kMaxWaterfalls = 8;

namespace waterfall {
/// One resampled cross-section of the sheet (equal arc-length steps along the Catmull-Rom path).
struct Row {
    Vec3 position{0.0f};
    Vec3 tangent{0.0f, -1.0f, 0.0f}; ///< unit flow direction
    Vec3 side{1.0f, 0.0f, 0.0f};     ///< unit across axis (normal to tangent)
    Vec3 normal{0.0f, 0.0f, 1.0f};   ///< tangent x side: the bulge side
    f32 arc_m = 0.0f;                ///< distance from the lip along the path
    f32 drop_m = 0.0f;               ///< height below the lip (>= 0)
    f32 speed_mps = 0.0f;            ///< effective flow speed: v0 (v / v0)^stretch, v = sqrt(v0^2 + 2 g drop)
    f32 flow_y = 0.0f;               ///< pattern coordinate v0 * integral(ds / speed): v0 x travel time
    f32 half_width_m = 0.0f;
};
inline constexpr u32 kRows = 48;
/// `rows` (>= 2) cross-sections of `w`; empty when the path has fewer than 2 distinct points or is
/// not finite.
[[nodiscard]] std::vector<Row> build_rows(const PbrWaterfallData& w, u32 rows = kRows);
} // namespace waterfall

/// CPU mirror of shaders/common/water_common.slang (tests, gameplay buoyancy).
namespace water {
inline constexpr u32 kMaxWaves = 8;
/// Every wave frequency is a multiple of 2 pi / kRepeatSeconds, so the wave clock wraps seamlessly.
inline constexpr f32 kRepeatSeconds = 240.0f;
inline constexpr f32 kGravity = 9.81f;

struct GerstnerWave {
    Vec2 dir{1.0f, 0.0f}; ///< unit XZ propagation direction
    f32 k = 0.0f;         ///< wavenumber 2 pi / wavelength
    f32 amplitude = 0.0f;
    f32 omega = 0.0f;     ///< angular frequency (rad/s)
    f32 phase = 0.0f;
    f32 steepness = 0.0f; ///< Q: sum(Q k A) over all waves never exceeds 1 (no loops)
};

struct WaveSample {
    Vec3 displacement{0.0f}; ///< added to (x, sea_level, z)
    Vec3 normal{0.0f, 1.0f, 0.0f};
    f32 jacobian = 1.0f;     ///< < 0: the surface folds over (crest foam)
};

/// Effective sea state of `w`: dominant (peak) wavelength and significant wave height Hs.
struct SeaState {
    f32 wavelength_m = 40.0f;
    f32 hs_m = 0.6f;
};
/// Manual: (wave_length_m, wave_height_m). Jonswap: Hasselmann et al. 1973 fetch-limited growth,
/// omega_p = 22 (g^2 / (U F))^(1/3), Hs = 0.0016 sqrt(g F / U^2) U^2 / g, both capped at the fully
/// developed Pierson-Moskowitz sea (omega_p >= 0.855 g / U, Hs <= 0.21 U^2 / g). Phillips: fully
/// developed, peak at k = 1 / (sqrt(2) L), L = U^2 / g, Hs = 0.21 U^2 / g.
[[nodiscard]] SeaState sea_state(const PbrWaterData& w) noexcept;
/// Deterministic 8-wave set of `w` (dominant wave first, along the wind).
[[nodiscard]] std::array<GerstnerWave, kMaxWaves> build_gerstner_waves(const PbrWaterData& w) noexcept;
/// Analytic displacement, normal and Jacobian; `fade_cell_m` fades waves shorter than 4 cells.
[[nodiscard]] WaveSample sample_gerstner(std::span<const GerstnerWave> waves, Vec2 xz, f32 t,
                                         f32 fade_cell_m = 0.0f) noexcept;
/// Shore swell (dominant wave along the wind): wavenumber vector and period.
[[nodiscard]] Vec2 shore_wave_vector(const PbrWaterData& w) noexcept;
[[nodiscard]] f32 shore_period(const PbrWaterData& w) noexcept;
/// Phase in [0, 1) of the shore swell at `xz`, time `t`: shared by shore foam and wet sand.
[[nodiscard]] f32 shore_phase(const PbrWaterData& w, Vec2 xz, f32 t) noexcept;
/// Run-up profile: fast rise over the first 30% of the period, slow retreat.
[[nodiscard]] f32 shore_runup(f32 phase) noexcept;
/// Wetness 0-1 of terrain at height `y` (sea level fully wet, 0 above the run-up line).
[[nodiscard]] f32 shore_wetness(const PbrWaterData& w, Vec2 xz, f32 y, f32 t) noexcept;
/// World XZ of the ocean clipmap's local (0, 0): snapped to the coarsest level's 2-cell grid and
/// 128 coarse cells behind the camera, so every level snaps identically in world space.
[[nodiscard]] Vec2 clipmap_frame_origin(Vec2 camera_xz, f32 base_cell, u32 levels) noexcept;
/// 2.5-B3 crest threshold shift of whitecaps_from_wind: log2 of the Monahan whitecap coverage
/// W(U) = 3.84e-6 U^3.41 relative to W(8 m/s), scaled and clamped (0 when the option is off).
[[nodiscard]] f32 whitecap_threshold_shift(const PbrWaterData& w) noexcept;
/// Item 181: wave amplitude scale of a weather wind `wind_mps` over the authored wind: the ratio of the
/// spectrum's Hs at the two winds (JONSWAP / Phillips), U ratio for "manual"; clamped to [1, 3].
[[nodiscard]] f32 weather_amplitude_scale(const PbrWaterData& w, f32 wind_mps) noexcept;

/// FFT backend (wave_mode = Fft): kFftCascades periodic 256^2 tiles of decreasing length.
inline constexpr u32 kFftSize = 256;
inline constexpr u32 kFftCascades = 3;
/// Tile length (m) of each cascade, longest first (4 dominant wavelengths, then / 7.3 each).
[[nodiscard]] std::array<f32, kFftCascades> fft_cascade_lengths(const PbrWaterData& w) noexcept;
/// Longest wave each cascade carries (cascade 0: the dominant wave, as Gerstner wave 0; c > 0: its
/// band start L_c / 6). The shader fades a cascade out exactly like a Gerstner wave of that length.
[[nodiscard]] std::array<f32, kFftCascades> fft_cascade_wavelengths(const PbrWaterData& w) noexcept;
/// Initial spectrum, RGBA32F per texel ((c * N + y) * N + x): xy = h0(k), zw = conj(h0(-k)), with
/// k = 2 pi (x - N/2, y - N/2) / L_c. Directional JONSWAP shape (Phillips for WaterSpectrum::
/// Phillips) peaking at sea_state().wavelength_m, each cascade owning its own wavenumber band,
/// normalized so the time-averaged Hs is sea_state().hs_m.
[[nodiscard]] std::vector<f32> build_fft_h0(const PbrWaterData& w);
} // namespace water

/// ECR-G07 dynamic sky inputs, refreshed every frame (PbrPipeline::set_atmosphere).
struct AtmosphereSettings {
    ecs::SkyAtmosphere sky;
    std::array<f32, 3> sun_direction{0.4f, 0.8f, 0.3f}; ///< toward the sun (normalized internally)
    std::array<f32, 3> camera_position{0.0f, 0.0f, 0.0f};
    /// Sim time (s): cloud wind drift, frozen while the game is paused or capturing.
    f32 time_seconds = 0.0f;
    /// Test hook: w > 0 projects this constant radiance into the Sky-SH instead of the Sky-View LUT.
    std::array<f32, 4> sh_constant_radiance{0.0f, 0.0f, 0.0f, 0.0f};
};

/// GPU products of the dynamic sky, owned by PbrPipeline (valid until the next set_atmosphere
/// that disables them). Sky-View / Aerial Perspective / IBL / cloud shadow are recorded by
/// render_atmosphere (inside the deferred_lighting RDG pass, before the PostFX sky pass).
struct AtmosphereFrame {
    bool atmosphere = false; ///< LUT handles valid (dynamic_sky or cloud_enabled)
    bool dynamic_sky = false;
    bool clouds = false;     ///< noise, weather and cloud shadow handles valid
    ecs::SkyAtmosphere sky;  ///< sanitized copy (finite, clamped)
    std::array<f32, 3> sun_direction{0.4f, 0.8f, 0.3f}; ///< unit, toward the sun
    f32 time_seconds = 0.0f;
    std::array<f32, 2> cloud_offset_m{0.0f, 0.0f}; ///< wind drift = cloud_wind * time
    rhi::TextureHandle transmittance_lut{};  ///< 256 x 64 RGBA16F
    rhi::TextureHandle multi_scatter_lut{};  ///< 32 x 32 RGBA16F
    rhi::TextureHandle sky_view_lut{};       ///< 192 x 108 RGBA16F, radiance in sun_intensity units
    rhi::TextureHandle aerial_perspective{}; ///< 32^3 RGBA16F froxels: rgb in-scatter, a mean transmittance
    rhi::TextureHandle cloud_shape_noise{};  ///< 128^3 RGBA8 Perlin-Worley + Worley fbm
    rhi::TextureHandle cloud_detail_noise{}; ///< 32^3 RGBA8 Worley fbm
    rhi::TextureHandle cloud_weather{};      ///< 512^2 RGBA8: r coverage, g type
    rhi::TextureHandle cloud_shadow{};       ///< 512^2 R16F sun transmittance through the layer
    /// Sky-SH storage buffer (float4 x 12, [0..8] L2 radiance coefficients, sky_sh.slang); valid with
    /// dynamic_sky. Written by render_atmosphere every frame, read by the sky-lit fog.
    rhi::BufferHandle sky_sh{};
    /// xy: world XZ of the shadow map's center, z: 1 / extent (m), w: strength (0 = off).
    std::array<f32, 4> cloud_shadow_params{0.0f, 0.0f, 0.0f, 0.0f};
};

/// CPU side of the dynamic sky (ECR-G07): the same density profiles as the LUT shaders.
namespace atmosphere {
/// Aerial perspective froxel range (m) and slice count of AtmosphereFrame::aerial_perspective.
inline constexpr f32 kAerialMaxDistanceM = 32000.0f;
inline constexpr u32 kAerialSlices = 32;
/// Cloud shadow map extent (m, camera centred) and resolution.
inline constexpr f32 kCloudShadowExtentM = 8000.0f;
inline constexpr u32 kCloudShadowSize = 512;
/// Specular IBL jobs (one env face or one prefilter mip face) recorded per frame.
inline constexpr u32 kSkyIblJobsPerFrame = 2;
/// Finite, clamped copy (cloud_thickness_m > 0, coverage in [0, 1], ...).
[[nodiscard]] ecs::SkyAtmosphere sanitize(const ecs::SkyAtmosphere& sky) noexcept;
/// Sun transmittance (per channel, [0, 1]) through the atmosphere at `elevation_rad` above the
/// horizon, seen from `altitude_m`; fades to 0 as the sun disc sinks below the horizon.
[[nodiscard]] Vec3 sun_transmittance(const ecs::SkyAtmosphere& sky, f32 elevation_rad, f32 altitude_m = 0.0f) noexcept;
/// Unit direction toward the sun from SkyAtmosphere.time_of_day_h / latitude_deg / day_of_year /
/// north_heading_deg; nullopt when time_of_day_h < 0 (the DirectionalLight rotation stays the sun).
[[nodiscard]] std::optional<std::array<f32, 3>> solar_direction(const ecs::SkyAtmosphere& sky) noexcept;
/// Moonlight weight in [0, 1]: 0 above -4 deg sun elevation, 1 below -10 deg (smooth).
[[nodiscard]] f32 moon_weight(f32 sun_elevation_rad) noexcept;
struct DirectLight {
    std::array<f32, 3> direction_to_light{0.0f, 1.0f, 0.0f};
    std::array<f32, 3> color_scale{1.0f, 1.0f, 1.0f}; ///< multiplies the DirectionalLight color
    bool moon = false;
};
/// Sun (atmosphere transmittance applied) or, once it is dark, the moon opposite the sun.
/// ponytail: the moon is the antipode of the sun, not a real orbit; add moon_direction if needed.
[[nodiscard]] DirectLight direct_light(const ecs::SkyAtmosphere& sky, const std::array<f32, 3>& sun_to_sky) noexcept;
/// Shader mirror of struct AtmosphereGpu (shaders/atmosphere/atmosphere_common.slang).
struct alignas(16) AtmosphereGpu {
    std::array<f32, 4> radii{6360.0f, 6420.0f, 6360.05f, 0.8f}; ///< bottom, top, view height (km), Mie g
    std::array<f32, 4> rayleigh{};                                ///< xyz Rayleigh (1/km), w Mie scattering
    std::array<f32, 4> ozone{};                                   ///< xyz ozone absorption, w Mie extinction
    std::array<f32, 4> sun{0.0f, 1.0f, 0.0f, 20.0f};              ///< xyz toward the sun, w sun_intensity
    std::array<f32, 4> misc{0.3f, kAerialMaxDistanceM, static_cast<f32>(kAerialSlices), 0.0f}; ///< albedo, AP range, slices
    std::array<f32, 4> night{};                                   ///< rgb night sky floor
};
static_assert(sizeof(AtmosphereGpu) == 96);
/// Shader mirror of struct CloudGpu (shaders/clouds/cloud_common.slang).
struct alignas(16) CloudGpu {
    std::array<f32, 4> layer{1500.0f, 2500.0f, 0.5f, 0.5f}; ///< base (m), thickness (m), coverage, type
    std::array<f32, 4> shape{0.03f, 1.0f / 6000.0f, 1.0f / 900.0f, 1.0f / 24000.0f}; ///< extinction, 1/tiles (m)
    std::array<f32, 4> wind{};                              ///< xy drift (m), z planet radius (m), w camera altitude (m)
    std::array<f32, 4> sun{0.0f, 1.0f, 0.0f, 1.0f};         ///< xyz toward the sun, w shadow strength
};
static_assert(sizeof(CloudGpu) == 64);
[[nodiscard]] AtmosphereGpu make_atmosphere_gpu(const ecs::SkyAtmosphere& sky, const std::array<f32, 3>& sun,
                                                f32 camera_altitude_m) noexcept;
[[nodiscard]] CloudGpu make_cloud_gpu(const AtmosphereFrame& frame, f32 camera_altitude_m) noexcept;
} // namespace atmosphere

struct PbrPipelineDesc {
    u32 shadow_map_resolution = 2048;
    u32 ibl_env_size = 512;
    bool enable_gtao = true;
    bool enable_csm = true;
    /// Depth convention: true = Reversed-Z (near 1, far 0, GreaterEqual depth test).
    bool reversed_z = false;
};

/// 2026 lighting (RtLightingPipeline): textures written before deferred_lighting. Invalid handles
/// (the default) leave the deferred pass exactly as before.
struct PbrExternalLighting {
    /// RGBA16_FLOAT, render size: rgb = probe irradiance as cosine-weighted mean incoming radiance
    /// (E / pi, IBL intensity included), a = coverage (0 keeps the IBL irradiance).
    rhi::TextureHandle diffuse_irradiance{};
    /// RGBA16_FLOAT, render size: rgb = denoised point-light radiance toward the camera. While
    /// valid it replaces the deferred point-light loop.
    rhi::TextureHandle direct_radiance{};
    /// RDG resource the producer passes write; deferred_lighting reads it (empty = none).
    std::string token;
};

/// Distance window of PbrPipeline::render_transparent (squared camera distances; NaN counts as +inf).
struct PbrTransparentRange {
    f32 near_sq = 0.0f;
    f32 far_sq = std::numeric_limits<f32>::infinity();
    bool water = true;
};

/// Deferred PBR rendering pipeline (CSM shadows, G-Buffer, IBL bake, GTAO, Cook-Torrance lighting).
class PbrPipeline {
public:
    PbrPipeline();
    ~PbrPipeline();

    PbrPipeline(const PbrPipeline&) = delete;
    PbrPipeline& operator=(const PbrPipeline&) = delete;
    PbrPipeline(PbrPipeline&&) noexcept;
    PbrPipeline& operator=(PbrPipeline&&) noexcept;

    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device,
                                          const PbrPipelineDesc& desc = {});
    /// `hdri_or_preset`: a procedural preset name (`""`, `"procedural_day"`, `"procedural_sunset"`,
    /// `"procedural_studio"`, ...) or a UTF-8 path to an equirectangular Radiance `.hdr` file.
    /// A `.hdr` that cannot be loaded returns an error and leaves the previous bake untouched.
    [[nodiscard]] Result<IblResources> bake_ibl(rhi::IRhiDevice& device,
                                                rhi::IRhiCommandList& cmd_list,
                                                std::string_view hdri_or_preset = {});
    /// `hdri_or_preset` of the last successful bake_ibl (empty before the first one).
    [[nodiscard]] const std::string& ibl_source() const noexcept;
    /// CSM texels per side for `lights`: DirectionalLight.shadow_resolution clamped to 256-4096,
    /// or `fallback` (the graph / pipeline size) when it is 0.
    [[nodiscard]] static u32 csm_resolution(const PbrLightData& lights, u32 fallback) noexcept;
    static void compute_csm_cascades(const PbrCameraData& camera,
                                     const PbrLightData& lights,
                                     u32 shadow_map_resolution,
                                     CsmCascadeData& out_csm);
    [[nodiscard]] Result<void> render_shadow_cascades(rhi::IRhiDevice& device,
                                                      rhi::IRhiCommandList& cmd_list,
                                                      const PbrCameraData& camera,
                                                      const PbrLightData& lights,
                                                      std::span<const PbrDrawItem> draws,
                                                      CsmCascadeData& out_csm);
    [[nodiscard]] Result<void> render_gbuffer(rhi::IRhiDevice& device,
                                              rhi::IRhiCommandList& cmd_list,
                                              const PbrCameraData& camera,
                                              std::span<const PbrDrawItem> draws,
                                              const PbrGbufferTargets& targets);
    [[nodiscard]] Result<void> render_gtao(rhi::IRhiDevice& device,
                                           rhi::IRhiCommandList& cmd_list,
                                           const PbrCameraData& camera,
                                           rhi::TextureHandle depth_tex,
                                           rhi::TextureHandle normal_tex,
                                           rhi::TextureHandle out_ao_tex);
    [[nodiscard]] Result<void> render_deferred_lighting(rhi::IRhiDevice& device,
                                                        rhi::IRhiCommandList& cmd_list,
                                                        const PbrCameraData& camera,
                                                        const PbrLightData& lights,
                                                        const PbrGbufferTargets& gbuffer,
                                                        const IblResources& ibl,
                                                        const CsmCascadeData& csm,
                                                        rhi::TextureHandle out_hdr_lit);
    /// Transparent forward pass over `draws` (opaque ones are ignored): copies `hdr_lit` to an
    /// internal scene color, then draws back-to-front with screen-space refraction, Beer-Lambert
    /// absorption, Fresnel IBL/sun reflection and emissive, tested against the opaque `depth_tex`.
    /// The ocean (set_water) is drawn first and writes its surface into `hdr_lit` and `depth_tex`.
    /// No water and no transparent draw = no copy, no draw. `range` limits the pass to the
    /// transparent draws whose squared camera distance lies in [near_sq, far_sq) and to the water
    /// when `range.water` (default: everything, as before).
    [[nodiscard]] Result<void> render_transparent(rhi::IRhiDevice& device,
                                                  rhi::IRhiCommandList& cmd_list,
                                                  const PbrCameraData& camera,
                                                  const PbrLightData& lights,
                                                  std::span<const PbrDrawItem> draws,
                                                  const IblResources& ibl,
                                                  rhi::TextureHandle depth_tex,
                                                  rhi::TextureHandle hdr_lit,
                                                  const PbrTransparentRange& range = {});
    /// AI VFX P2: `true` leaves every transparent draw (not the water) out of the RDG
    /// deferred_lighting pass from the next register_with_rdg on; the caller draws them later,
    /// interleaved with the VFX effects (render_transparent with range {.., .., water = false}).
    /// false (default) = every transparent draw in deferred_lighting.
    void set_late_transparents(bool late) noexcept;
    /// 2026 lighting inputs of deferred_lighting from the next register_with_rdg on ({} = off).
    void set_external_lighting(PbrExternalLighting lighting);
    /// Terrain drawn by render_gbuffer/render_shadow_cascades (and their RDG passes) until
    /// replaced; std::nullopt removes it. The textures stay owned by the caller.
    void set_terrain(std::optional<PbrTerrainData> terrain);
    /// Clipmap patches drawn by the last terrain G-Buffer pass (after frustum culling).
    [[nodiscard]] u32 last_terrain_patch_count() const noexcept;
    /// Deduplicated SVT page ids (terrain_vt::pack_page_id) of every feedback readback that has
    /// completed since the last call. Never waits: empty while the GPU still owns the slots.
    [[nodiscard]] std::vector<u32> take_terrain_vt_feedback(rhi::IRhiDevice& device);
    /// Foliage culled and drawn by render_gbuffer (2-phase Hi-Z, passes "foliage_gbuffer" /
    /// "foliage_gbuffer_late") and render_shadow_cascades ("foliage_shadow_<c>") until replaced;
    /// std::nullopt removes it. Buffers and textures stay owned by the caller.
    void set_foliage(std::optional<PbrFoliageData> foliage);
    /// Counters of the newest foliage frame whose readback completed (never waits; valid = false
    /// until one did).
    [[nodiscard]] FoliageStats last_foliage_stats(rhi::IRhiDevice& device);
    /// Grass generated and drawn by render_gbuffer over the terrain (passes "grass_interaction",
    /// "grass_generate", "grass_gbuffer", after the foliage) until replaced; std::nullopt removes it.
    void set_grass(std::optional<PbrGrassData> grass);
    /// Counters of the newest grass frame whose readback completed (never waits).
    [[nodiscard]] GrassStats last_grass_stats(rhi::IRhiDevice& device);
    /// Bakes the 8 x 8 hemi-octahedral impostor atlases of `mesh` in one 64-instance draw, dilates
    /// the background and builds coverage-preserving mips (submits and waits; load time only).
    [[nodiscard]] Result<PbrFoliageImpostor> bake_foliage_impostor(rhi::IRhiDevice& device,
                                                                  const PbrFoliageMesh& mesh,
                                                                  const FoliageBounds& bounds);
    /// Ocean drawn by render_transparent until replaced; std::nullopt removes it (and the
    /// terrain shoreline wetness). Textures stay owned by the caller.
    void set_water(std::optional<PbrWaterData> water);
    /// Several water bodies, each with its own level, bounds and parameters (first kMaxWaterBodies,
    /// drawn in order, each re-snapshotting depth/hdr_lit). bodies[0] also drives terrain/mesh shore
    /// wetness and underwater caustics. Empty = no water; one body = set_water(bodies[0]).
    void set_waters(std::vector<PbrWaterData> bodies);
    /// Interactive ripples: the contacts and time of the next frame, consumed by the first
    /// render_deferred_lighting / render_transparent after it (see PbrWaterData::ripple_strength).
    void set_water_ripples(PbrWaterRippleFrame frame);
    [[nodiscard]] PbrWaterRippleInfo water_ripple_info() const noexcept;
    /// What is in the air (PbrWaterData::splash_strength).
    [[nodiscard]] PbrWaterSplashInfo water_splash_info() const noexcept;
    /// Clipmap patches drawn by the last water pass, summed over bodies (after culling; 0 without water).
    [[nodiscard]] u32 last_water_patch_count() const noexcept;
    /// Graphics PSO of the water surface (identical for every wave mode).
    [[nodiscard]] rhi::PipelineHandle water_pipeline() const noexcept;
    /// RT scene source of the water "rt" reflection, called while the water pass records (after
    /// the TLAS build of the frame). Empty (default) = no RT scene: "rt" renders as "ssr". While set
    /// and the water is in "rt" mode, the RDG deferred_lighting pass also reads `rt_accel_token`, so
    /// RtGiPipeline's rt_accel_build runs before it.
    void set_water_ray_scene(std::function<PbrRayScene()> provider);
    /// True once the Planar/Rt water reflection pipelines are compiled (they compile on first use).
    [[nodiscard]] bool water_reflection_pipeline_ready(WaterReflectionMode mode) const noexcept;
    /// Test hook: the next Planar/Rt pipeline compile fails (the mode then renders as "ssr").
    void set_water_reflection_compile_failure_for_testing(bool fail) noexcept;
    /// 2.5-B3 waterfalls drawn by render_transparent right after the water bodies (first
    /// kMaxWaterfalls). Empty (default) = no pass and no pipeline (compiled on first use).
    void set_waterfalls(std::vector<PbrWaterfallData> falls);
    /// Waterfall sheets plus pool discs drawn by the last frame.
    [[nodiscard]] u32 last_waterfall_draw_count() const noexcept;
    /// ECR-G07 dynamic sky / clouds (both opt-in). Creates the LUT, noise and shadow textures on
    /// first use; everything off releases nothing and records nothing.
    [[nodiscard]] Result<void> set_atmosphere(rhi::IRhiDevice& device, const AtmosphereSettings& settings);
    [[nodiscard]] AtmosphereFrame atmosphere_frame() const noexcept;
    /// Records this frame's Sky-View / Aerial Perspective LUTs, cloud shadow, Sky-SH irradiance
    /// and round-robin specular IBL jobs (no-op when off). The deferred_lighting RDG pass runs it
    /// first; direct callers record it before render_deferred_lighting.
    [[nodiscard]] Result<void> render_atmosphere(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                                 const PbrCameraData& camera);
    /// 2.5-B2 rain wetness of the terrain and opaque mesh G-Buffer passes until replaced
    /// (default: off). Puddles fill terrain hollows and material height maps (height_puddles).
    void set_surface_wetness(const PbrSurfaceWetness& wetness) noexcept;
    /// Item 176 procedural surface finish of meshes and terrain cliffs (defaults = off).
    void set_surface_finish(const PbrSurfaceFinish& finish) noexcept;
    /// ECR-G09 deferred decals drawn by render_decals (RDG pass "decals": after "gbuffer", before
    /// "gtao" / "deferred_lighting") until replaced; empty removes them. Textures stay owned by
    /// the caller. Draw order is sort_order ascending (stable).
    void set_decals(std::vector<PbrDecalData> decals);
    /// Blends the decals into albedo (rgb), normal (xyz) and roughness_metallic (g only) of
    /// `targets`, reading `targets.depth`. Boxes draw their far faces without depth test, so a
    /// camera inside a box still gets the decal. No decals = no render pass.
    [[nodiscard]] Result<void> render_decals(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                             const PbrCameraData& camera, const PbrGbufferTargets& targets);
    /// Decals drawn by the last render_decals.
    [[nodiscard]] u32 last_decal_count() const noexcept;
    /// Item 176 light shaft cards for render_light_shafts (empty = no pass).
    void set_light_shafts(std::vector<PbrLightShaftData> shafts, f32 time_seconds);
    [[nodiscard]] bool has_light_shafts() const noexcept;
    /// Adds the shafts to `hdr` (RGBA16F) clipped by `depth`; far faces only, so a camera inside a
    /// box still sees its beam. Runs after deferred lighting and fog, before TAA.
    [[nodiscard]] Result<void> render_light_shafts(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                                   const PbrCameraData& camera, rhi::TextureHandle depth,
                                                   rhi::TextureHandle hdr);
    /// IBL deferred lighting uses: the dynamic Sky-SH/round-robin set while dynamic_sky is on,
    /// otherwise the last bake_ibl result.
    [[nodiscard]] IblResources current_ibl() const noexcept;
    /// Phase J-1: sun cascades of the last render_deferred_lighting (cascade_count 0 = unshadowed) for the
    /// forward passes outside this class, their texel size, and the mip range of current_ibl's prefilter cube.
    struct SunShadowView {
        CsmCascadeData csm;
        f32 texel = 1.0f / 1024.0f;
        f32 prefilter_max_mip = 0.0f;
    };
    [[nodiscard]] SunShadowView last_sun_shadow() const noexcept;
    /// Specular IBL jobs the last render_atmosphere recorded (all of them on a full refresh).
    [[nodiscard]] u32 last_sky_ibl_jobs() const noexcept;
    [[nodiscard]] Result<void> register_with_rdg(RenderGraph& graph,
                                                 const PbrCameraData& camera,
                                                 const PbrLightData& lights,
                                                 std::span<const PbrDrawItem> draws);
    void destroy(rhi::IRhiDevice& device);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::render

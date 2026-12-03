#pragma once

#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/render/render_graph.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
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
};

struct PbrLightData {
    ecs::DirectionalLight sun;
    std::array<f32, 3> sun_direction{0.4f, -0.8f, 0.3f};
    std::vector<ecs::PointLight> point_lights;
    std::vector<std::array<f32, 3>> point_light_positions;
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
    /// > 0: alpha-tested (glTF MASK); fragments with albedo alpha below it are discarded.
    f32 alpha_cutoff = 0.0f;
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
    /// Rim highlight (ctx.setHighlight): rgb color, a intensity (0 = off). Added to the
    /// G-Buffer emissive before TAA, so highlighted instances batch separately.
    std::array<f32, 4> highlight{0.0f, 0.0f, 0.0f, 0.0f};

    /// Skipped by CSM and the G-Buffer; drawn back-to-front by render_transparent.
    [[nodiscard]] bool is_transparent() const noexcept {
        return transparent || transmission > 0.0f || base_color_factor[3] < 0.999f;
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
};

/// One indexed draw. With `instances` empty it draws once with model_matrix/prev_model_matrix;
/// otherwise it is a single instanced draw_indexed over every entry and the two matrices are unused.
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
    rhi::TextureHandle heights{};            ///< R32_FLOAT, width x depth samples, meters (local Y)
    std::array<rhi::TextureHandle, 2> splatmaps{}; ///< RGBA8 weights of layers 0-3 / 4-7 (UV = local XZ / extent)
    /// Layer arrays need array_size >= 2 (a single slice gets a plain 2D view).
    rhi::TextureHandle layer_albedo_height{}; ///< Texture2DArray RGBA8_SRGB: rgb albedo, a height
    rhi::TextureHandle layer_normal{};       ///< Texture2DArray RGBA8_UNORM tangent-space normals
    rhi::TextureHandle layer_orm{};          ///< Texture2DArray RGBA8_UNORM occlusion/roughness/metallic
    rhi::TextureHandle macro_albedo{};       ///< Optional far-distance color over the whole terrain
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
    f32 clipmap_cell_m = 0.5f;
    u32 clipmap_levels = 7;
    bool cast_shadows = true;
};

struct PbrPipelineDesc {
    u32 shadow_map_resolution = 2048;
    u32 ibl_env_size = 512;
    bool enable_gtao = true;
    bool enable_csm = true;
    /// Depth convention: true = Reversed-Z (near 1, far 0, GreaterEqual depth test).
    bool reversed_z = false;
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
    /// No transparent draw = no copy, no draw.
    [[nodiscard]] Result<void> render_transparent(rhi::IRhiDevice& device,
                                                  rhi::IRhiCommandList& cmd_list,
                                                  const PbrCameraData& camera,
                                                  const PbrLightData& lights,
                                                  std::span<const PbrDrawItem> draws,
                                                  const IblResources& ibl,
                                                  rhi::TextureHandle depth_tex,
                                                  rhi::TextureHandle hdr_lit);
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
    /// Bakes the 8 x 8 hemi-octahedral impostor atlases of `mesh` in one 64-instance draw, dilates
    /// the background and builds coverage-preserving mips (submits and waits; load time only).
    [[nodiscard]] Result<PbrFoliageImpostor> bake_foliage_impostor(rhi::IRhiDevice& device,
                                                                  const PbrFoliageMesh& mesh,
                                                                  const FoliageBounds& bounds);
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

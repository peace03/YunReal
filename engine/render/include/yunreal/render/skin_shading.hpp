#pragma once

// Phase J-3 skin and eyes: a forward pass over the G-Buffer pixels of the characters that ask for it. It
// lights skin (two specular lobes, light through thin parts) and eyeballs, blurs the skin's diffuse light
// with a separable subsurface profile, and replaces those pixels of hdr_lit. The G-Buffer, shadows, motion
// vectors and AO stay the ordinary draws'. Nothing is created, compiled or recorded until the first surface
// is added and drawn. Shaders: shaders/skin/skin_*.slang, eye_surface.slang.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/render/hair_strands.hpp" // HairSunShadow: the frame's sun shadow and IBL
#include "yunreal/render/pbr_passes.hpp"
#include "yunreal/render/render_graph.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
#include <functional>
#include <memory>
#include <span>

namespace yr::render {

/// Phase J-4: the portrait look (animation::SkinPortraitRecipe, BrowStrandRecipe).
struct SkinPortrait {
    bool enabled = false;
    f32 flush = 0.0f;
    std::array<f32, 3> flush_color{0.62f, 0.23f, 0.17f};
    f32 lid_tint = 0.0f, crease_m = 0.0f, crease_shade = 0.0f, limbus = 0.6f;
    f32 lip_gradient = 0.0f, lip_lines = 0.0f, lip_gloss = 0.0f;
    f32 catchlight = 0.0f, tear = 0.0f, scalp_shade = 0.0f;
    // Brows: ends and middle line from the eye centre (m).
    std::array<f32, 3> brow_color{0.09f, 0.055f, 0.036f};
    f32 brow_tint = 0.0f, brow_opacity = 0.0f, brow_width_m = 0.00009f;
    f32 brow_height = 0.0f, brow_arch = 0.0f, brow_drop = 0.0f, brow_tilt = 0.0f, brow_half = 0.0f;
    std::array<f32, 2> brow_inner{}, brow_outer{};
};

/// One eye, bind space. Lid margins: y = c[0] + c[1] dx + c[2] dx^2, dx = x - centre.x.
struct SkinEye {
    Vec3 centre{0.0f};
    f32 half_width = 0.0f; ///< 0 = no eye
    std::array<f32, 3> upper{}, lower{};
    Vec3 ball{0.0f};
    f32 radius = 0.0f;
    std::array<std::array<f32, 16>, 2> curve{}; ///< Phase J-4: upper, lower margin sampled from corner to corner
};

struct SkinMaterial {
    rhi::TextureHandle color_tex, gray_tex, normal_tex; ///< tileable; invalid = flat
    f32 tile_m = 0.09f;
    std::array<f32, 3> color{0.52f, 0.29f, 0.2f};
    f32 map_strength = 0.8f;
    f32 blotches = 0.5f;
    f32 redness = 0.55f;
    std::array<f32, 3> lips{0.42f, 0.13f, 0.11f};
    f32 lips_strength = 0.75f;
    f32 roughness = 0.46f;
    f32 roughness_map = 0.7f;
    f32 bump = 1.0f;
    f32 oil = 0.35f;
    f32 specular = 1.0f;
    f32 scatter = 1.0f;
    f32 scatter_width = 1.0f;
    f32 transmission = 1.0f;
    std::array<f32, 3> brow_color{0.035f, 0.02f, 0.013f};
    f32 brow_strength = 0.85f;
    f32 lash_line = 0.7f;
    // Face, bind space (head_height 0 = no face: plain skin everywhere).
    Vec3 head{0.0f};
    f32 head_height = 0.0f;
    Vec3 mouth{0.0f};
    f32 mouth_half_width = 0.0f;
    Vec3 nose{0.0f}, chin{0.0f};
    std::array<SkinEye, 2> eyes{}; ///< 0 = +x
    std::array<f32, 3> iris{0.16f, 0.085f, 0.035f}, iris_inner{0.3f, 0.17f, 0.06f}, sclera{0.68f, 0.62f, 0.57f};
    f32 iris_radius_m = 0.006f;
    f32 pupil = 0.36f;
    f32 veins = 0.35f;
    f32 eye_roughness = 0.07f;
    f32 lid_shadow = 1.0f;
    std::array<f32, 2> gaze_rad{};
    f32 seed = 1.0f;
    // Phase J-3b.
    bool half_res_scatter = false; ///< blur at half size (any skin of the frame asking for it switches the pass)
    std::array<f32, 3> lash_color{0.018f, 0.011f, 0.008f};
    f32 lash_width_m = 0.00012f;
    f32 lash_ao = 0.0f;            ///< shade of the lashes on the eyeball
    SkinPortrait portrait;         ///< Phase J-4
};

/// Phase J-3b: what one character's expression changes this frame.
struct SkinFaceFrame {
    // Folds: forehead, glabella, eye corner, nasolabial 0 .. 1 on the +x and -x half. Strength 0 = no folds drawn.
    std::array<f32, 4> fold_left{}, fold_right{};
    f32 fold_strength = 0.0f;
    f32 fold_tension = 0.0f;
    rhi::BufferHandle tension;     ///< u32 per vertex: unorm16 compression, stretch (1 = 50 %); invalid = none
    bool lids = false;             ///< the margins below replace those of SkinMaterial::eyes
    std::array<std::array<f32, 3>, 2> upper{}, lower{};
    std::array<std::array<std::array<f32, 16>, 2>, 2> curve{}; ///< SkinEye::curve of this frame, per eye
};

/// Phase J-3b: one eyelash, rooted between two vertices of the drawn mesh (animation::LashStrand).
struct SkinLash {
    u32 a = 0, b = 0;              ///< vertex ids; a: bit 31 = second eye, bit 30 = lower lid, bit 29 = brow hair (animation::make_brows)
    f32 t = 0.0f, length_m = 0.0f, fan = 0.0f, start = 0.0f, curl = 0.0f, along = 0.0f;
};
struct SkinLashes {
    std::span<const SkinLash> strands;
    std::span<const SkinLash> cards; ///< `columns` per lid, lid after lid
    u32 columns = 0;
    u32 per_lid = 45;              ///< strands of an upper lid
};

/// One draw. Vertices are asset::Vertex; `surface` holds the bind-space data of the same vertex ids.
struct SkinDraw {
    u32 surface = 0;
    bool eye = false;
    rhi::BufferHandle vertex_buffer, index_buffer;
    u32 first_index = 0;
    u32 index_count = 0;
    std::array<f32, 16> model{};
    std::shared_ptr<const SkinMaterial> material;
    // Phase J-3b.
    std::shared_ptr<const SkinFaceFrame> face; ///< null = rest expression
    u32 lashes = 0;                ///< add_lashes id, 0 = the painted lash line
    std::array<f32, 3> scalp{};    ///< Phase J-4b: joint to crown (0 = wears no hair), z of the skull axis, hairline shift
    std::array<f32, 16> head{};    ///< bind space of the head -> space of the drawn vertices (lashes only)
};

struct SkinShadingStats {
    u32 draws = 0;
    u32 triangles = 0;
    u32 lash_strands = 0; ///< drawn as ribbons
    u32 lash_cards = 0;   ///< card strips (lids x layers)
    u64 gpu_bytes = 0; ///< surface buffers (without the transient targets)
};

class SkinShading {
public:
    SkinShading();
    ~SkinShading();
    SkinShading(const SkinShading&) = delete;
    SkinShading& operator=(const SkinShading&) = delete;

    /// Uploads bind positions, normals, skin thickness (m; empty = opaque) and wrinkle regions (rgba8; empty = none).
    /// Compiles on the first call.
    [[nodiscard]] Result<u32> add_surface(rhi::IRhiDevice& device, std::span<const Vec3> positions, std::span<const Vec3> normals,
                                          std::span<const f32> thickness_m, std::span<const u32> folds = {});
    void remove_surface(rhi::IRhiDevice& device, u32 surface);
    [[nodiscard]] Result<u32> add_lashes(rhi::IRhiDevice& device, const SkinLashes& lashes);
    void remove_lashes(rhi::IRhiDevice& device, u32 lashes);
    /// Compiles what draws with folds / a half-size blur need; without it they are drawn plain.
    [[nodiscard]] Result<void> prepare(rhi::IRhiDevice& device, bool folds, bool half_res_scatter, bool portrait = false);
    /// Level of detail of the lashes by the width of an eye on screen: x strands, y cards, z painted line (0 .. 1).
    [[nodiscard]] static std::array<f32, 3> lash_lod(f32 eye_px) noexcept;
    /// Adds "skin_shading" + "skin_scatter" (+ "skin_lashes") right after the opaque lighting (none = nothing).
    [[nodiscard]] Result<bool> register_with_rdg(RenderGraph& graph, const PbrCameraData& camera, const PbrLightData& lights,
                                                 std::span<const SkinDraw> draws, std::function<HairSunShadow()> shadow);
    [[nodiscard]] SkinShadingStats stats() const noexcept;
    void destroy(rhi::IRhiDevice& device);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// Kernel of the separable blur: xyz = weight per channel (each sums to 1), w = offset in millimetres.
/// Sum of Gaussians of d'Eon and Luebke 2007 (GPU Gems 3, ch. 14), sampled as in Jimenez et al. 2015.
inline constexpr u32 kSkinKernelTaps = 21;
[[nodiscard]] std::array<std::array<f32, 4>, kSkinKernelTaps> skin_scatter_kernel() noexcept;

} // namespace yr::render

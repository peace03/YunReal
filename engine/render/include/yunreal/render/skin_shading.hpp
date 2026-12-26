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

/// One eye, bind space. Lid margins: y = c[0] + c[1] dx + c[2] dx^2, dx = x - centre.x.
struct SkinEye {
    Vec3 centre{0.0f};
    f32 half_width = 0.0f; ///< 0 = no eye
    std::array<f32, 3> upper{}, lower{};
    Vec3 ball{0.0f};
    f32 radius = 0.0f;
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
};

struct SkinShadingStats {
    u32 draws = 0;
    u32 triangles = 0;
    u64 gpu_bytes = 0; ///< surface buffers (without the transient targets)
};

class SkinShading {
public:
    SkinShading();
    ~SkinShading();
    SkinShading(const SkinShading&) = delete;
    SkinShading& operator=(const SkinShading&) = delete;

    /// Uploads bind positions, normals and skin thickness (m; empty = opaque). Compiles on the first call.
    [[nodiscard]] Result<u32> add_surface(rhi::IRhiDevice& device, std::span<const Vec3> positions, std::span<const Vec3> normals,
                                          std::span<const f32> thickness_m);
    void remove_surface(rhi::IRhiDevice& device, u32 surface);
    /// Adds "skin_shading" + "skin_scatter" right after the opaque lighting (none = nothing).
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

#pragma once

#include "yunreal/core/types.hpp"
#include "yunreal/render/portrait/portrait_renderer.hpp"

#include <array>
#include <vector>

namespace yr::render::portrait {

using D3 = glm::dvec3;

/// Two-layer Kubelka-Munk skin reflectance (31 wavelengths, D65, CIE 1931) in linear sRGB.
/// `melanin` and `blood` are volume fractions, `oxygen` the haemoglobin saturation.
[[nodiscard]] D3 skin_reflectance(f64 melanin, f64 blood, f64 oxygen);

/// Lookup table of skin_reflectance for the shaders: melanin (log 0.5-15 %) x blood (log 0.1-15 %) x
/// oxygen (0.3-0.95), RGBA half floats, x fastest.
inline constexpr u32 kSkinTableSize = 64;
inline constexpr u32 kSkinTableDepth = 4;
[[nodiscard]] std::vector<u16> build_skin_colour_table();

/// Colour of a black body seen by a camera balanced for 5300 K, luminance 1.
[[nodiscard]] D3 black_body_colour(f64 kelvin);

struct AreaLight {
    D3 centre{};
    D3 half_u{};
    D3 half_v{};
    D3 radiance{};
    u32 tiles_x = 0;
    u32 tiles_y = 0;
    f64 gobo = 0.0; ///< > 0: light passes only this far (m) in front of the head centre plane
};
/// Key, fill and rim soft boxes; they follow the camera around the head the way a studio turntable does.
[[nodiscard]] std::array<AreaLight, 3> studio_lights(const PortraitView& view);

/// Scene constants shared by every frame shader (struct SceneData of the .slang files).
struct SceneConstants {
    struct Light {
        Vec3 centre; f32 area;
        Vec3 half_u; f32 first_tile;
        Vec3 half_v; f32 tile_count;
        Vec3 radiance; f32 tile_step;
    };
    struct ShadowTile {
        Vec3 origin; f32 near_plane;
        Vec3 right; f32 extent;
        Vec3 up; f32 weight;
        Vec3 forward; f32 gobo;
        Vec4 atlas_rect;
    };
    Mat4 view_projection;
    Mat4 previous_view_projection;
    Vec3 eye; f32 frame;
    Vec3 right; f32 tan_half_fov;
    Vec3 up; f32 aspect;
    Vec3 forward; f32 portrait;
    Vec2 screen; f32 exposure; f32 backdrop;
    f32 debug_view; f32 debug_scale; f32 debug_frame; f32 sharpen;
    f32 history_weight; f32 accumulate; f32 fuzz; f32 scatter_weight;
    std::array<Light, 3> lights;
    std::array<ShadowTile, 32> tiles;
    Vec2 jitter; f32 pay; f32 counter;
    f32 focus_distance; f32 aperture; Vec2 previous_jitter;
    f32 oil; f32 relief; f32 checkerboard; f32 still_frames;
};
static_assert(sizeof(SceneConstants) == 3040);

struct AtlasTile {
    u32 x = 0, y = 0, size = 0;
};
inline constexpr u32 kShadowTile = 1024;
/// 0-15: key light 4x4, 16-31: fill and rim at half size below.
[[nodiscard]] AtlasTile shadow_atlas_tile(u32 index) noexcept;

/// Temporal counters the scene constants depend on.
struct FrameClock {
    u32 frame = 0;        ///< frames drawn since the reset
    u32 uv_age = 0;       ///< updates of the UV light maps
    u32 light_age = 0;    ///< frames since the lights moved
    u32 camera_age = 0;   ///< frames since the camera moved
};
/// Fills everything except the previous-frame values, which are taken from `scene` before the update.
void update_scene_constants(SceneConstants& scene, const PortraitView& view, const FrameClock& clock, u32 width, u32 height);

[[nodiscard]] Mat4 unjittered_view_projection(const PortraitView& view, u32 width, u32 height);

/// Blend of the fine eyelid patch: 0 far away, 1 close up; 0 when no eye is in the frame.
[[nodiscard]] f32 eyelid_patch_weight(const PortraitView& view, const std::array<Vec3, 2>& eyes, u32 width, u32 height);

} // namespace yr::render::portrait

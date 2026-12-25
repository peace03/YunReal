#pragma once
// Art style of the whole 3D image and the orthographic camera helpers (docs/experiments/style_presets).

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/transform_math.hpp"
#include "yunreal/ecs/world.hpp"

#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>

namespace yr::ecs {

/// Preset names in the order of render::StylePreset.
inline constexpr std::array<std::string_view, 8> kStylePresets{
    "photoreal", "cel_shading", "retro_3d", "pixel_art", "sketch", "watercolor", "1bit", "wireframe"};

/// Scene-wide post-process style (first entity with it wins). photoreal = no pass, no pipeline.
/// Zero / empty tuning values take the preset's own default.
struct RenderStyle {
    std::string preset = "photoreal"; ///< one of kStylePresets
    f32 strength = 1.0f;              ///< 0-1 blend over the photoreal image
    f32 outline = 1.0f;               ///< 0-2 line strength (cel, pixel_art, sketch, watercolor rim, 1bit, wireframe)
    f32 pattern_scale = 1.0f;         ///< 0.25-4 stroke spacing (sketch), paper and wash size (watercolor)
    u32 pixel_height = 0;             ///< retro_3d, pixel_art, 1bit: image lines; 0 = preset default
    u32 levels = 0;                   ///< light bands (cel), lightness steps (pixel_art), steps per channel (retro_3d)
    std::optional<std::array<f32, 3>> ink;   ///< dark / line colour, linear RGB 0-1
    std::optional<std::array<f32, 3>> paper; ///< light / background colour, linear RGB 0-1
};

/// Range and name check; the message names the field.
[[nodiscard]] Result<void> validate_render_style(const RenderStyle& style);
/// Index into kStylePresets, or nullopt.
[[nodiscard]] std::optional<usize> style_preset_index(std::string_view name) noexcept;

/// Range check of the projection fields of a Camera.
[[nodiscard]] Result<void> validate_camera_projection(const Camera& camera);

[[nodiscard]] inline bool is_orthographic(const Camera& c) noexcept {
    return c.projection == "orthographic" || c.projection == "isometric";
}

/// Camera distance of the isometric rig: iso_distance_m, or far enough that the visible ground and
/// objects about as tall as the view stay in front of the near plane.
[[nodiscard]] inline f32 isometric_distance(const Camera& c) noexcept {
    if (c.iso_distance_m > 0.0f) return c.iso_distance_m;
    const f32 pitch = glm::radians(glm::clamp(c.iso_pitch_deg, 5.0f, 89.0f));
    return 0.5f * c.ortho_height_m / std::tan(pitch) + 1.2f * c.ortho_height_m + 5.0f;
}

/// World position of iso_target (scene id "parent__leaf", leaf name or Name); the origin when it is
/// empty or gone.
[[nodiscard]] std::array<f32, 3> isometric_target_position(const World& world, const Camera& camera);

/// Transform the image is rendered from. isometric: the rig looks at `focus` + iso_focus from
/// iso_yaw_deg / iso_pitch_deg and the entity's own Transform is left alone, so switching the
/// projection back returns the original view. Any other projection: `authored`.
[[nodiscard]] inline Transform camera_pose(const Camera& c, const Transform& authored,
                                           const std::array<f32, 3>& focus = {0.0f, 0.0f, 0.0f}) {
    if (c.projection != "isometric") return authored;
    Transform t = authored;
    t.rotation_euler_deg = {-c.iso_pitch_deg, c.iso_yaw_deg, 0.0f};
    const Vec3 back(euler_yxz_deg_to_mat4(t.rotation_euler_deg) * Vec4(0.0f, 0.0f, 1.0f, 0.0f));
    const f32 distance = isometric_distance(c);
    for (int i = 0; i < 3; ++i) {
        const auto k = static_cast<usize>(i);
        t.position[k] = focus[k] + c.iso_focus[k] + back[i] * distance;
    }
    return t;
}

/// Reversed-Z projection of a Camera (near maps to 1, far to 0).
[[nodiscard]] inline Mat4 camera_projection(const Camera& c, f32 aspect) {
    if (!is_orthographic(c)) {
        return perspective_reversed_z(glm::radians(c.fov_deg), aspect, c.near_plane, c.far_plane);
    }
    const f32 half_h = 0.5f * c.ortho_height_m;
    const f32 half_w = half_h * aspect;
    return glm::orthoRH_ZO(-half_w, half_w, -half_h, half_h, c.far_plane, c.near_plane);
}

/// Vertical FOV a perspective camera needs to show the same height at the subject: LOD distances and
/// screen-size estimates use it. Equals fov_deg for a perspective camera.
[[nodiscard]] inline f32 equivalent_fov_deg(const Camera& c) noexcept {
    if (!is_orthographic(c)) return c.fov_deg;
    const f32 distance = c.projection == "isometric" ? isometric_distance(c) : c.ortho_height_m;
    return glm::degrees(2.0f * std::atan(0.5f * c.ortho_height_m / distance));
}

} // namespace yr::ecs

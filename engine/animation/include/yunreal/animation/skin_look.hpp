#pragma once

// Phase J-3: skin and eye look of a SkinnedCharacter (`*.skin.json`), and the CPU data render::SkinShading
// needs that a character mesh does not carry: skin thickness per vertex (light through ears and nostrils),
// where the lips / eyelids / brows are, and an eyeball fitted to each eyelid opening. Bind space, metres,
// Y up, +Z front. Nothing here changes the character's mesh or rig.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace yr::animation {

struct SkinMapsRecipe {
    std::string color, gray, normal; ///< tileable maps, relative to the recipe file ("" = without)
    f32 tile_m = 0.09f;              ///< size of one tile on the body
};
struct SkinToneRecipe {
    std::array<f32, 3> color{0.52f, 0.29f, 0.2f}; ///< linear diffuse reflectance, the maps vary around it
    f32 map_strength = 0.8f;
    f32 blotches = 0.5f;                          ///< low-frequency variation 0..1
    f32 redness = 0.55f;                          ///< cheeks, nose, ears 0..1
    std::array<f32, 3> lips{0.42f, 0.13f, 0.11f};
    f32 lips_strength = 0.75f;
};
struct SkinSurfaceRecipe {
    f32 roughness = 0.46f;
    f32 roughness_map = 0.7f; ///< contrast of the gray map
    f32 bump = 1.0f;
    f32 oil = 0.35f;          ///< lower roughness on forehead, nose and chin
    f32 specular = 1.0f;      ///< of a 2.8 % reflectance
};
struct SkinScatterRecipe {
    f32 strength = 1.0f;     ///< 0 = plain diffuse
    f32 width = 1.0f;        ///< scale of the skin diffusion profile
    f32 transmission = 1.0f; ///< light through thin parts
};
struct SkinBrowRecipe {
    f32 strength = 0.85f; ///< painted brow hairs, 0 = none
    std::array<f32, 3> color{0.035f, 0.02f, 0.013f};
    f32 lash_line = 0.7f; ///< dark lid margins
};
struct EyeRecipe {
    bool enabled = true;
    std::array<f32, 3> iris{0.16f, 0.085f, 0.035f};       ///< linear
    std::array<f32, 3> iris_inner{0.3f, 0.17f, 0.06f};
    std::array<f32, 3> sclera{0.68f, 0.62f, 0.57f};
    f32 iris_radius_mm = 6.0f;
    f32 pupil = 0.36f;        ///< share of the iris radius
    f32 veins = 0.35f;
    f32 roughness = 0.07f;    ///< tear film
    f32 lid_shadow = 1.0f;    ///< eyelid shadow and occlusion, 0 = none
    std::array<f32, 2> gaze_deg{0.0f, 0.0f}; ///< yaw (character's left), pitch (up)
    u32 seed = 1;
};
struct SkinRecipe {
    u32 version = 1;
    std::string name;
    SkinMapsRecipe maps;
    SkinToneRecipe tone;
    SkinSurfaceRecipe surface;
    SkinScatterRecipe scatter;
    SkinBrowRecipe brows;
    EyeRecipe eyes;
};

[[nodiscard]] Result<SkinRecipe> parse_skin_recipe(std::string_view json);
[[nodiscard]] Result<void> validate_skin_recipe(const SkinRecipe& recipe);

/// Lid margin as y(x) = c[0] + c[1] dx + c[2] dx^2 with dx = x - eye centre x.
struct EyeOpening {
    Vec3 centre{0.0f};        ///< of the opening
    f32 half_width = 0.0f;
    std::array<f32, 3> upper{}, lower{};
    Vec3 ball{0.0f};          ///< eyeball centre
    f32 radius = 0.0f;
};

/// Landmarks of the face in bind space (facial::FaceLandmarks + rims).
struct SkinFaceInput {
    Vec3 head_joint{0.0f};
    f32 head_height = 0.0f;
    Vec3 mouth_centre{0.0f}, mouth_left{0.0f}, mouth_right{0.0f};
    std::array<Vec3, 2> eye{};  ///< 0 = character's left (+x)
    f32 eye_half_width = 0.0f;
    Vec3 nose_tip{0.0f}, chin{0.0f};
    std::span<const u32> rims;  ///< vertices of the lid margins (others are ignored)
};

/// Fits the lid margins and an eyeball that touches them from behind. NotFound: no opening there.
[[nodiscard]] Result<EyeOpening> fit_eye(std::span<const Vec3> positions, const SkinFaceInput& face, u32 side);

/// Front cap of both eyeballs in bind space (positions, outward normals, triangles).
struct EyeMesh {
    std::vector<Vec3> positions, normals;
    std::vector<u32> indices;
};
[[nodiscard]] EyeMesh make_eye_mesh(std::span<const EyeOpening> eyes);

/// Distance through the body to the opposite side per vertex, at most `max_m` (larger = opaque).
[[nodiscard]] std::vector<f32> skin_thickness(std::span<const Vec3> positions, std::span<const Vec3> normals,
                                              std::span<const u32> indices, f32 max_m = 0.025f);

} // namespace yr::animation

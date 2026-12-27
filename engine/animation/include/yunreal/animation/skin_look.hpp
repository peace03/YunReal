#pragma once

// Phase J-3: skin and eye look of a SkinnedCharacter (`*.skin.json`), and the CPU data render::SkinShading
// needs that a character mesh does not carry: skin thickness per vertex (light through ears and nostrils),
// where the lips / eyelids / brows are, and an eyeball fitted to each eyelid opening. Bind space, metres,
// Y up, +Z front. Nothing here changes the character's mesh or rig.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <functional>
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
    bool half_res = false;   ///< Phase J-3b: blur a half-size copy, keep the fine detail from the full-size light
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
/// Phase J-3b: folds of the expression over the skin, no extra geometry.
struct WrinkleRecipe {
    f32 strength = 0.0f;  ///< 0 = none .. 2; fold depth and shading at full expression
    f32 tension = 1.0f;   ///< 0 .. 1 how much local compression / stretch of the face steers them
};
/// Phase J-3b: eyelashes on the lid margins: strands near the camera, layered cards further away, the painted lash
/// line beyond that.
struct LashRecipe {
    bool enabled = false;
    u32 count = 45;           ///< strands of one upper lid, 30 .. 60 (the lower lid has half)
    f32 length_mm = 8.5f;     ///< upper lid, middle
    f32 lower_length_mm = 4.5f;
    f32 curl_deg = 65.0f;     ///< turn from root to tip
    f32 width_mm = 0.12f;
    std::array<f32, 3> color{0.018f, 0.011f, 0.008f};
    f32 contact_ao = 0.8f;    ///< shade of the lashes on the eyeball
    u32 seed = 1;
};
/// Phase J-4: colour zones of a lived-in face, lips with a gradient and wet eyes, from the fitted lid margins.
struct SkinPortraitRecipe {
    bool enabled = false;
    f32 flush = 0.6f;                                     ///< cheeks, under the eyes, bridge and tip of the nose, ears
    std::array<f32, 3> flush_color{0.62f, 0.23f, 0.17f};  ///< linear reflectance the zones tend to
    f32 lid_tint = 0.4f;       ///< warm shade of the upper lid up to its crease
    f32 crease_mm = 0.0f;      ///< height of the eyelid crease over the margin (the face preset's lids.crease_mm), 0 = none
    f32 crease_shade = 0.6f;
    f32 lip_gradient = 0.6f;   ///< full colour at the mouth line, fading towards the skin
    f32 lip_lines = 0.5f;      ///< fine vertical relief
    f32 lip_gloss = 0.5f;
    f32 catchlight = 0.6f;     ///< softbox image of the strongest lights on the cornea
    f32 tear = 0.6f;           ///< wet line on the lower lid and at the inner corner
    f32 limbus = 0.6f;         ///< dark ring around the iris
    bool teeth = false;        ///< Phase J-4b: a procedural denture behind the lips (needs eyes.enabled)
    f32 scalp_shade = 0.0f;    ///< Phase J-4b: hair roots darken the scalp of a character that wears a groom
};
/// Phase J-4: brow hairs as strands (drawn like the lashes); far away a soft tint stands in.
struct BrowStrandRecipe {
    bool enabled = false;
    u32 count = 260;           ///< of one brow, 60 .. 600
    f32 height_mm = 19.0f;     ///< middle line over the eye centre
    f32 arch_mm = 1.5f;        ///< rise at two thirds of the way; 0 = straight
    f32 tail_drop_mm = 2.0f;
    f32 tilt_mm = 0.0f;        ///< outer end over the inner one
    f32 inner = -1.0f, outer = 1.4f; ///< ends, in half eye widths from the eye centre towards the temple
    f32 thickness_mm = 5.0f;
    f32 length_mm = 6.5f;
    f32 width_mm = 0.09f;
    f32 opacity = 0.85f;
    f32 tint = 0.25f;          ///< soft shade of the skin under the hairs
    std::array<f32, 3> color{0.09f, 0.055f, 0.036f};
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
    WrinkleRecipe wrinkles;
    LashRecipe lashes;
    SkinPortraitRecipe portrait;
    BrowStrandRecipe brow_strands;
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
    std::vector<u32> upper_rim, lower_rim; ///< margin vertices, one per place, by increasing x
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

/// Phase J-3b: `upper` and `lower` of the opening after an expression moved its rim vertices by `delta(vertex)`.
[[nodiscard]] bool morph_lids(const EyeOpening& rest, std::span<const Vec3> positions, const std::function<Vec3(u32)>& delta,
                              std::array<f32, 3>& upper, std::array<f32, 3>& lower);

/// Phase J-4: heights of both margins at even steps from centre.x - half_width to centre.x + half_width.
inline constexpr usize kLidSamples = 16;
using LidCurve = std::array<f32, kLidSamples>;
/// `delta(vertex)` moves the margin vertices (an expression); the rest margins with a zero delta.
[[nodiscard]] LidCurve lid_curve(const EyeOpening& rest, std::span<const Vec3> positions, const std::function<Vec3(u32)>& delta, bool upper);

/// One eyelash. The root lies between two margin vertices and moves with them.
struct LashStrand {
    u32 a = 0, b = 0;       ///< margin vertices (a at smaller x)
    f32 t = 0.0f;           ///< 0 at a .. 1 at b
    f32 length_m = 0.0f;
    f32 fan = 0.0f;         ///< lean along the lid towards +x, tangent of the angle
    f32 start = 0.0f;       ///< angle to the outward direction at the root (rad, towards the lid's own skin)
    f32 curl = 0.0f;        ///< turn from root to tip (rad)
    f32 along = 0.0f;       ///< place on the margin 0 .. 1
};
struct LashSet {
    std::vector<LashStrand> strands; ///< every eye and lid
    std::vector<LashStrand> cards;   ///< columns of the card strips
    /// Per eye and lid: range in `strands` and in `cards`.
    struct Lid {
        u32 eye = 0;
        bool upper = true;
        u32 first = 0, count = 0, first_card = 0, card_columns = 0;
    };
    std::vector<Lid> lids;
};
[[nodiscard]] LashSet make_lashes(std::span<const Vec3> positions, std::span<const EyeOpening> eyes, const LashRecipe& recipe);

/// Phase J-4: brow hairs rooted on mesh edges over the eyes. As a LashStrand, but `fan` is the angle in the skin's plane
/// from the edge a -> b (rad), `start` the angle off the skin and `curl` how far the hair turns back to it.
[[nodiscard]] std::vector<LashStrand> make_brows(std::span<const Vec3> positions, std::span<const Vec3> normals, std::span<const u32> indices,
                                                 std::span<const EyeOpening> eyes, f32 head_height, const BrowStrandRecipe& recipe);

/// Phase J-3b: where the face folds, RGBA8 per vertex: forehead, glabella, eye corners, nasolabial.
[[nodiscard]] std::vector<u32> wrinkle_mask(std::span<const Vec3> positions, std::span<const Vec3> normals, const SkinFaceInput& face);

/// Front cap of both eyeballs in bind space (positions, outward normals, triangles).
struct EyeMesh {
    std::vector<Vec3> positions, normals;
    std::vector<u32> indices;
};
/// `tuck` (Phase J-4b): the ball draws back under the lids, this share of its radius a few millimetres past the opening.
[[nodiscard]] EyeMesh make_eye_mesh(std::span<const EyeOpening> eyes, f32 tuck = 0.0f);

/// Phase J-4b: both rows of teeth with their gums in bind space; the lower one moves with the jaw.
struct TeethMesh {
    EyeMesh upper, lower;
};
[[nodiscard]] TeethMesh make_teeth(const Vec3& mouth_centre, f32 head_height);

/// Distance through the body to the opposite side per vertex, at most `max_m` (larger = opaque).
[[nodiscard]] std::vector<f32> skin_thickness(std::span<const Vec3> positions, std::span<const Vec3> normals,
                                              std::span<const u32> indices, f32 max_m = 0.025f);

} // namespace yr::animation

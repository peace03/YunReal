#pragma once

// Phase J-1 strand hair: a small recipe (.hair.json) grows every strand of a groom on a character's own
// scalp. Steps: scalp region from the head joint and a hairline curve -> low-discrepancy follicles ->
// each strand grown through a combing field over a signed distance field of the body -> locks (clumps)
// -> curls -> frizz -> density / ambient visibility volume for the renderer. Deterministic: same
// character + recipe = same strands on any thread count.
//
// The curl (hair_curl.*) is adapted from GroomLab v0.55.0 (Apache-2.0, Copyright 2026 Nick Rutlinh) and the
// combing field (hair_growth.cpp) from AnyHair v1.3.0 (Apache-2.0, Copyright 2026 baitouwuya); see
// THIRD_PARTY_LICENSES.md for the notices and the list of changes.

#include "yunreal/animation/character_rig.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace yr::animation {

/// Follicles: where hair grows.
struct HairScalpRecipe {
    u32 strands = 90000;            ///< 200 .. 200000 (a human head has about 100000)
    f32 hairline_shift = 0.0f;      ///< -0.3 .. 0.3 of the head height; positive = receding
    f32 hairline_soft_m = 0.009f;   ///< density fades in over this band (0 = hard edge)
};

/// Combing field. Lengths are along the hair (a curl shortens the reach, not the hair).
struct HairStyleRecipe {
    std::string parting = "whorl";  ///< whorl | center | left | right (the character's side)
    f32 parting_offset_m = 0.03f;   ///< left / right: distance from the middle
    std::array<f32, 2> whorl{0.008f, -0.045f}; ///< crown whorl centre from the head middle (x, z)
    f32 whorl_swirl = 0.24f;        ///< turn of the fan round the whorl
    f32 sweep_back = 0.35f;         ///< comb backwards (negative: towards the face)
    f32 length_top_m = 0.07f;
    f32 length_side_m = 0.025f;
    f32 length_back_m = 0.03f;
    f32 length_random = 0.18f;      ///< 0 .. 0.9 share a strand may be shorter
    f32 cut_height_m = 0.0f;        ///< 0 = none; else hair stops this far below the head joint (one-length cut)
    f32 cut_random_m = 0.02f;
    f32 lift = 0.6f;                ///< 0 = along the skin at the root, 1 = straight out
    f32 lift_length_m = 0.02f;      ///< the root holds its direction over this length
    f32 gravity = 0.5f;             ///< 0 .. 1 how much the hanging part follows gravity
    f32 bend_length_m = 0.03f;      ///< distance over which a strand turns to the field (stiffness)
    f32 thickness_m = 0.012f;       ///< depth of the hair layer over the skin
    f32 clearance_m = 0.0015f;
    // Phase J-4 (all off = the J-1 field).
    bool over_ears = false;         ///< long hair glides over the ears instead of parting around their folds
    f32 layer_m = 0.0f;             ///< cut_height_m of the hair of the crown is this much higher: a layered cut
    f32 tuck = 0.0f;                ///< 0 .. 1 how far the ends turn in towards the neck
    f32 tuck_length_m = 0.05f;      ///< over this height above the cut
    f32 bangs_length_m = 0.0f;      ///< 0 = no fringe
    f32 bangs_width_m = 0.045f;     ///< half width at the hairline
    f32 bangs_depth_m = 0.03f;      ///< how far back it is taken from
    f32 bangs_density = 0.35f;      ///< share of the hair there that falls forward (see-through fringe)
    f32 bangs_side = 0.5f;          ///< outer hairs grow longer and lean to the temples
    // Phase J-4b (all off = the J-4 field).
    u32 bangs_wisps = 0;            ///< > 0: every hair of the fringe zone falls forward, gathered in this many wisps
    f32 bangs_curve_m = 0.0f;       ///< the ends of the wisps swing this far to the side
    f32 parting_jitter_m = 0.0f;    ///< hairs this near the parting fall to either side: no bare line
    f32 crown_flat = 0.0f;          ///< 0 .. 1 thinner layer over the crown
};

/// Locks: strands of a cell of the scalp converge on their centre strand.
struct HairClumpRecipe {
    f32 size_m = 0.012f;            ///< cell size on the scalp (0 = no clumps)
    f32 strength = 0.6f;            ///< 0 .. 1 at the tip
    f32 start = 0.15f;              ///< share of the length where strands begin to gather
    f32 random = 0.35f;             ///< per strand variation of the strength
};

/// Curls (GroomLab's Curl: rotation-minimizing frames, closed-form phase, keep-length).
struct HairCurlRecipe {
    std::string shape = "none";     ///< none | helix | wave
    f32 radius_m = 0.006f;
    f32 turns_per_m = 25.0f;        ///< counted along the hair
    f32 randomness = 0.3f;          ///< 0 .. 1 per strand / lock variation of radius and frequency
    f32 spacing_random = 0.3f;      ///< 0 .. 1 uneven turns along one strand
    f32 flatness = 0.0f;            ///< 0 = round helix .. 1 = flat wave
    f32 left_handed = 0.5f;         ///< share winding the other way
    f32 start = 0.1f;               ///< radius eases in over this share of the length
    f32 tip = 1.0f;                 ///< radius multiplier at the tip
    bool by_clump = true;           ///< locks curl as one (ringlets)
    f32 lock_at = 0.35f;            ///< by_clump: a strand joins its lock's curl by this share (0 = at the root)
    f32 lock_blend = 0.25f;
    f32 switchbacks = 0.0f;         ///< share of curls that change hand along the hair
    f32 weight = 0.0f;              ///< 1 = turns stretch under the hair below them, as real hair
};

struct HairFrizzRecipe {
    f32 amplitude_m = 0.0012f;
    f32 waves_per_m = 35.0f;
    f32 flyaways = 0.03f;           ///< share of strands that leave their lock
    f32 flyaway_lift_m = 0.012f;
};

struct HairLookRecipe {
    f32 diameter_mm = 0.075f;       ///< root diameter (human hair 0.05 .. 0.1)
    f32 tip_taper = 0.35f;          ///< tip diameter / root diameter
    f32 melanin = 0.72f;            ///< 0 = white .. 1 = black
    f32 redness = 0.25f;            ///< share of pheomelanin
    f32 melanin_random = 0.06f;     ///< per strand
    f32 lock_random = 0.05f;        ///< per lock
    f32 tip_lighten = 0.06f;        ///< melanin removed at the tips (sun, wear)
    f32 roughness = 0.32f;          ///< longitudinal highlight width
    f32 specular = 1.0f;
};

/// Phase J-3b: cheaper drawing of the same groom. All off = the J-1 passes.
struct HairPerformanceRecipe {
    f32 min_width_px = 0.0f;        ///< 0 .. 2: fibres thinner than this on screen are drawn fewer (at least half) and wider (0 = all)
    bool dual_scattering = false;   ///< tabulated transmittance per colour and angle instead of one curve
    bool opacity_map = false;       ///< four-layer opacity shadow map per light instead of a march per voxel
};

struct HairRecipe {
    u32 version = 1;
    std::string name = "hair";
    u32 seed = 1;
    u32 points = 0;                 ///< points per strand; 0 = from the length and the curl (16 .. 128)
    HairScalpRecipe scalp;
    HairStyleRecipe style;
    HairClumpRecipe clump;
    HairCurlRecipe curl;
    HairFrizzRecipe frizz;
    HairLookRecipe look;
    HairPerformanceRecipe performance;
};

/// Voxels around the groom (bind space): what the renderer's light and ambient terms march through.
struct HairVolume {
    Vec3 origin{0.0f};
    f32 cell_m = 0.005f;
    UVec3 size{0};
    std::vector<f32> density;       ///< fibre cross section per volume (1/m); body voxels: kHairSolid
    std::vector<Vec4> visibility;   ///< xyz mean unoccluded direction, w ambient visibility 0 .. 1
};
inline constexpr f32 kHairSolid = 1.0e5f;

struct HairStrandInfo {
    std::array<f32, 3> color{0.0f, 0.0f, 0.0f}; ///< reflectance of a thick layer of this fibre at the root
    f32 width_scale = 1.0f;
    u32 clump = 0;
    f32 length_m = 0.0f;            ///< hair length (along the curl)
    Vec3 root_normal{0.0f, 1.0f, 0.0f};
};

struct HairQa {
    u32 strands = 0;
    u32 points = 0;
    u32 clumps = 0;
    f32 scalp_area_m2 = 0.0f;
    f32 follicles_per_cm2 = 0.0f;
    f32 length_mean_m = 0.0f;
    f32 length_max_m = 0.0f;
    f32 length_error_p99 = 0.0f;    ///< |polyline length / recipe length - 1|
    f32 root_offset_max_m = 0.0f;   ///< distance of a root from the skin
    f32 inside_body_pct = 0.0f;     ///< points deeper than 1 mm inside the body
    f32 inside_body_max_m = 0.0f;
    f32 curl_turns_mean = 0.0f;
    f32 build_ms = 0.0f;
    bool passed = false;
};

/// A finished groom, rigid to `joint` (bind space positions). Strand order is random: any prefix is an even
/// thinning (LOD).
struct HairGroom {
    std::string name;
    std::string joint = "head";
    u32 points = 0;                 ///< per strand
    std::vector<Vec3> positions;    ///< strands * points, root first
    std::vector<HairStrandInfo> strands;
    HairLookRecipe look;
    HairPerformanceRecipe performance;
    HairVolume volume;
    Vec3 bounds_min{0.0f}, bounds_max{0.0f};
    HairQa qa;
    f32 scalp_height = 0.0f, scalp_middle_z = 0.0f; ///< Phase J-4b: head joint to crown, axis of the skull (bind space)
    f32 hairline_shift = 0.0f;
};

[[nodiscard]] Result<HairRecipe> parse_hair_recipe(std::string_view json);
[[nodiscard]] Result<std::string> write_hair_recipe(const HairRecipe& recipe);
/// Finite numbers inside the documented ranges.
[[nodiscard]] Result<void> validate_hair_recipe(const HairRecipe& recipe);

/// Grows the groom on a skinned mesh in its bind pose. `joint` names the head joint among `joints`.
[[nodiscard]] Result<HairGroom> build_hair_groom(std::span<const JointDesc> joints, std::span<const Mat4> inverse_bind,
                                                 const SkinnedMeshData& mesh, const HairRecipe& recipe,
                                                 std::string_view joint = "head");

/// Ribbon mesh of a strand subset, wide enough to cover for all of them: the sun shadow caster.
struct HairShadowProxy {
    std::vector<Vec3> positions;
    std::vector<u32> indices;
};
[[nodiscard]] HairShadowProxy make_hair_shadow_proxy(const HairGroom& groom, u32 max_strands = 2500);

[[nodiscard]] std::string to_json(const HairQa& qa);

} // namespace yr::animation

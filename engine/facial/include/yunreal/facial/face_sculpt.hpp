#pragma once

// Phase J-4: parametric face presets (`*.face.json`). A preset measures the face it is given (face_landmarks.cpp),
// refines the mesh where detail is needed (eyelids, nose, lips) and moves the skin to the preset's proportions:
// facial thirds, jaw taper, eye size / spacing / almond margins, double eyelid fold, pretarsal fullness, nose, lips.
// All values are anthropometric targets or offsets; no scan, photo or model data is involved. The original vertices
// keep their ids and skin weights and every new vertex lies between two older ones, so rigs, pose correctives and the
// procedural ARKit shapes work on the result as on the source mesh.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/facial/face_shapes.hpp"

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace yr::facial {

/// Lengths ending in _mm are for a 0.25 m head (chin to crown) and scale with the head.
struct FaceProportionRecipe {
    f32 length_mm = 0.0f;                         ///< hairline to chin, 0 = keep every height
    std::array<f32, 3> thirds{1.0f, 0.95f, 0.85f}; ///< hairline-brow : brow-nose base : nose base-chin
    f32 mouth_at = 0.34f;                         ///< lip line between nose base (0) and chin (1)
    f32 chin_raise_mm = 0.0f;
    f32 brow_height_mm = 20.0f;                   ///< brow line above the eye centre
    f32 cheek_width = 1.0f;                       ///< width factors at cheekbone, mouth and chin height
    f32 jaw_width = 1.0f;
    f32 chin_width = 1.0f;
    f32 chin_forward_mm = 0.0f;
    f32 cheek_mm = 0.0f;                          ///< fullness of the front cheek
    f32 brow_ridge_mm = 0.0f;                     ///< bone over the eyes; negative = flatter
    f32 forehead_mm = 0.0f;                       ///< rounding of the middle of the forehead
    f32 neck_width = 1.0f;
    f32 ear_out = 1.0f;                           ///< how far the ears stand off the head, 0.2 = close
};
struct FaceEyeRecipe {
    f32 width_mm = 0.0f;       ///< corner to corner, 0 = keep the eyes as they are
    f32 spacing = 1.05f;       ///< between the inner corners, in eye widths
    f32 upper_mm = 6.6f;       ///< margin heights over / under the corner line
    f32 lower_mm = 4.4f;
    f32 tilt_deg = 4.0f;       ///< outer corner above the inner one
    f32 almond = 2.1f;         ///< 1.5 pointed .. 3 round
    f32 upper_peak = -0.04f;   ///< highest / lowest point: -0.4 nose side .. 0.4 temple side
    f32 lower_peak = 0.16f;
    f32 ball_mm = 16.5f;       ///< eyeball radius the lids are laid on
    f32 depth_mm = 0.0f;       ///< whole eye forward
    f32 inner_mm = 0.0f;       ///< fills the hollow between the inner corner and the nose
};
struct FaceLidRecipe {
    f32 crease_mm = 0.0f;      ///< fold above the lash line in the middle, 0 = none
    f32 crease_inner = 0.35f;  ///< its height at the inner / outer corner, share of the middle
    f32 crease_outer = 1.1f;
    f32 crease_depth_mm = 0.6f;
    f32 fold_mm = 0.5f;        ///< skin rolling over the crease
    f32 pretarsal_mm = 0.0f;   ///< soft roll under the lower lashes
    f32 pretarsal_width_mm = 5.0f;
};
struct FaceNoseRecipe {
    f32 bridge_mm = 0.0f;      ///< height added to the bridge
    f32 bridge_width = 1.0f;
    f32 dorsum_mm = 0.0f;      ///< rounds the back of the nose: half width where it is 3 mm lower, 0 = as it is
    f32 wing_width = 1.0f;
    f32 tip_width = 1.0f;
    f32 tip_mm = 0.0f;         ///< tip forward / up
    f32 tip_up_mm = 0.0f;
};
struct FaceMouthRecipe {
    f32 width = 1.0f;
    f32 upper_mm = 0.0f;       ///< fullness of the lips
    f32 lower_mm = 0.0f;
    f32 upper_height = 1.0f;   ///< height of the red of each lip
    f32 lower_height = 1.0f;
    f32 corner_up_mm = 0.0f;
    f32 philtrum_mm = 0.0f;    ///< depth of the groove under the nose
};
struct FaceMeshRecipe {
    f32 eye_edge_mm = 0.0f;    ///< longest edge around the eyes, 0 = no refinement anywhere
    f32 feature_edge_mm = 1.4f; ///< nose, lips, brows
    f32 face_edge_mm = 2.8f;
    f32 head_edge_mm = 6.0f;
    f32 body_edge_mm = 0.0f;   ///< neck and shoulders down to 0.25 m under the chin, 0 = as they are
    f32 fairing = 0.0f;        ///< Phase J-4b: 1 = smooth skin between the features (no facets, ridges or pits), 0 = off
    u32 smooth_passes = 0;     ///< evens out the facets of a coarse source mesh (lid and lip margins stay)
};
struct FaceSculptRecipe {
    u32 version = 1;
    std::string name;
    FaceProportionRecipe proportions;
    FaceEyeRecipe eyes;
    FaceLidRecipe lids;
    FaceNoseRecipe nose;
    FaceMouthRecipe mouth;
    FaceMeshRecipe mesh;
};

[[nodiscard]] Result<FaceSculptRecipe> parse_face_recipe(std::string_view json);
[[nodiscard]] Result<void> validate_face_recipe(const FaceSculptRecipe& recipe);

/// What a face measures, millimetres of the actual head (angles in degrees).
struct FaceMeasures {
    f32 middle_third = 0.0f, lower_third = 0.0f;   ///< brow line - nose base - chin
    f32 brow_y = 0.0f, nose_base_y = 0.0f, chin_y = 0.0f; ///< bind space, metres
    f32 hairline_y = 0.0f;                         ///< where the upper third ends (metres; 0 without a length)
    f32 eye_width = 0.0f, eye_height = 0.0f, eye_gap = 0.0f, eye_tilt_deg = 0.0f;
    f32 mouth_width = 0.0f;
    f32 cheek_width = 0.0f, jaw_width = 0.0f;      ///< at the eye line / at the mouth line, in front of the ears
};

struct SculptedFace {
    std::vector<Vec3> positions, normals;          ///< source vertices first, then the added ones
    std::vector<u32> indices;
    std::vector<std::array<u32, 2>> parents;       ///< per added vertex: the two vertices it lies between
    FaceMeasures before, after;
    f32 max_move_m = 0.0f;
    f32 lid_ball_m = 0.0f;                         ///< FaceBuildParams::lid_ball_m for the shapes of this face
    f64 build_ms = 0.0;
};

/// `params.head_joint` etc. as for build_arkit_face_shapes; `head_weight` per source vertex.
[[nodiscard]] Result<SculptedFace> sculpt_face(std::span<const Vec3> positions, std::span<const Vec3> normals, std::span<const u32> indices,
                                               std::span<const f32> head_weight, const FaceBuildParams& params, const FaceSculptRecipe& recipe);

} // namespace yr::facial

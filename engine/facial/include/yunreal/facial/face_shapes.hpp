#pragma once

// Item 221 (Phase F2-a): procedural ARKit-52 blendshapes for a humanoid head mesh that has none
// (e.g. the MPFB2 CC0 base mesh of the D1-a character). Landmarks come from the mesh itself:
// the openings of the closed head surface (mouth bag, eye sockets) are found as clusters of
// back-facing vertices in front of the head joint; their rims give the lip lines, mouth corners and
// eyelid margins. Each shape is a smooth displacement field (rotation about a jaw hinge for the jaw,
// Gaussian-weighted translations for lips / lids / brows / cheeks) scaled by the head size. No
// external blendshape data or scans are used.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/facial/blendshapes.hpp"

#include <array>
#include <span>
#include <string>
#include <vector>

namespace yr::facial {

struct FaceBuildParams {
    Vec3 up{0.0f, 1.0f, 0.0f};
    Vec3 forward{0.0f, 0.0f, 1.0f};   ///< face direction
    Vec3 head_joint{0.0f};           ///< bind position of the head joint
    f32 head_weight_min = 0.5f;      ///< vertices with this much head influence form the head
    f32 jaw_open_deg = 18.0f;        ///< jawOpen = 1 rotation
    f32 strength = 1.0f;             ///< global displacement scale
    f32 min_delta_m = 1e-5f;         ///< smaller deltas are dropped from the sparse targets
    /// Phase J-4, a refined mesh (face_sculpt.hpp): the openings are found on the mesh it was made from. Its vertices
    /// come first; every later vertex i lies between refined_parents[i - rest_normals.size()].
    std::span<const Vec3> rest_normals;
    std::span<const u32> rest_indices;
    std::span<const std::array<u32, 2>> refined_parents;
    f32 lid_ball_m = 0.0f;           ///< eyeBlink slides over a ball of this radius; 0 = straight down
};

struct FaceLandmarks {
    Vec3 mouth_center{0.0f};
    Vec3 mouth_corner_left{0.0f};
    Vec3 mouth_corner_right{0.0f};
    Vec3 eye_left{0.0f};
    Vec3 eye_right{0.0f};
    f32 eye_half_width = 0.0f;
    f32 eye_half_height = 0.0f;       ///< upper rim to lower rim / 2
    Vec3 nose_tip{0.0f};
    Vec3 chin{0.0f};
    Vec3 jaw_pivot{0.0f};
    f32 head_height = 0.0f;
    u32 mouth_rim_upper = 0;
    u32 mouth_rim_lower = 0;
    u32 eye_rim_left = 0;
    u32 eye_rim_right = 0;
};

struct FaceBuildReport {
    FaceLandmarks landmarks;
    u32 head_vertices = 0;
    u32 union_vertices = 0;
    u32 nonempty_targets = 0;
    std::vector<u32> target_vertices;  ///< per ARKit channel
    std::vector<f32> target_max_m;     ///< largest delta per ARKit channel
    f32 max_delta_m = 0.0f;
    f32 symmetry_error_m = 0.0f;       ///< max |delta(L) - mirror(delta(R))| over paired targets
    f64 build_ms = 0.0;
};

/// Item 225: per mesh vertex regions of the analysed face.
struct FaceRegions {
    /// Eyelids: x = along the eye (-1..1), y = height from the lid margin in units of the eye opening
    /// (0 = margin; upper lid positive, lower lid negative), z / w = lid weight of the left / right eye.
    std::vector<Vec4> lid;
    /// Soft tissue mask: 0 = pinned to the morphed skin (eyelids, lips and their borders, nose, brow,
    /// cavities), 1 = free (cheeks, jaw line).
    std::vector<f32> elastic;
    std::vector<u32> pinned_rims;  ///< eyelid margins and lip edges (elastic is exactly 0 there)
};

/// positions / normals / indices: bind-space mesh; head_weight: per-vertex influence of the head
/// joint (0..1). Left = +right-hand side of the character = cross(up, forward) direction.
[[nodiscard]] Result<BlendshapeSet> build_arkit_face_shapes(std::span<const Vec3> positions, std::span<const Vec3> normals,
                                                            std::span<const u32> indices, std::span<const f32> head_weight,
                                                            const FaceBuildParams& params, FaceBuildReport* report = nullptr,
                                                            FaceRegions* regions = nullptr);

/// Lip gap of a deformed mesh: mean vertical distance between the upper and lower mouth rim
/// (vertices of the landmark rims), metres. Used by the lipsync accuracy comparison.
struct LipRims {
    std::vector<u32> upper;
    std::vector<u32> lower;
};
[[nodiscard]] LipRims face_lip_rims(std::span<const Vec3> positions, std::span<const Vec3> normals, std::span<const u32> indices,
                                    std::span<const f32> head_weight, const FaceBuildParams& params);

} // namespace yr::facial

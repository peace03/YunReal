// Phase J-4: reading and checking `*.face.json` (face_sculpt.hpp).
#include "yunreal/facial/face_sculpt.hpp"

#include <glaze/glaze.hpp>

#include <cmath>

namespace yr::facial {

Result<FaceSculptRecipe> parse_face_recipe(std::string_view json) {
    FaceSculptRecipe r{};
    const std::string text(json);
    if (auto ec = glz::read<glz::opts{.error_on_unknown_keys = true}>(r, text); ec) {
        return make_error(ErrorCode::ParseError, "Invalid .face.json.", glz::format_error(ec, text));
    }
    if (auto ok = validate_face_recipe(r); !ok) return std::unexpected(ok.error());
    return r;
}

Result<void> validate_face_recipe(const FaceSculptRecipe& r) {
    std::string bad;
    const auto in = [&](const char* what, f32 v, f32 lo, f32 hi) {
        if (bad.empty() && !(std::isfinite(v) && v >= lo && v <= hi)) bad = what;
    };
    const auto zero_or = [&](const char* what, f32 v, f32 lo, f32 hi) {
        if (v != 0.0f) in(what, v, lo, hi);
    };
    const FaceProportionRecipe& p = r.proportions;
    if (r.version != 1) bad = "version";
    zero_or("proportions.length_mm", p.length_mm, 150.0f, 240.0f);
    for (const f32 t : p.thirds) in("proportions.thirds", t, 0.6f, 1.5f);
    in("proportions.mouth_at", p.mouth_at, 0.2f, 0.5f);
    in("proportions.chin_raise_mm", p.chin_raise_mm, -10.0f, 15.0f);
    in("proportions.brow_height_mm", p.brow_height_mm, 12.0f, 32.0f);
    in("proportions.cheek_width", p.cheek_width, 0.8f, 1.2f);
    in("proportions.jaw_width", p.jaw_width, 0.7f, 1.2f);
    in("proportions.chin_width", p.chin_width, 0.6f, 1.3f);
    in("proportions.chin_forward_mm", p.chin_forward_mm, -8.0f, 8.0f);
    in("proportions.cheek_mm", p.cheek_mm, -5.0f, 6.0f);
    in("proportions.brow_ridge_mm", p.brow_ridge_mm, -5.0f, 5.0f);
    in("proportions.forehead_mm", p.forehead_mm, -5.0f, 8.0f);
    in("proportions.neck_width", p.neck_width, 0.75f, 1.2f);
    in("proportions.ear_out", p.ear_out, 0.2f, 1.4f);
    const FaceEyeRecipe& e = r.eyes;
    zero_or("eyes.width_mm", e.width_mm, 22.0f, 36.0f);
    in("eyes.spacing", e.spacing, 0.8f, 1.6f);
    in("eyes.upper_mm", e.upper_mm, 2.0f, 10.0f);
    in("eyes.lower_mm", e.lower_mm, 1.0f, 8.0f);
    in("eyes.tilt_deg", e.tilt_deg, -10.0f, 14.0f);
    in("eyes.almond", e.almond, 1.3f, 4.0f);
    in("eyes.upper_peak", e.upper_peak, -0.4f, 0.4f);
    in("eyes.lower_peak", e.lower_peak, -0.4f, 0.4f);
    in("eyes.ball_mm", e.ball_mm, 11.0f, 20.0f);
    in("eyes.depth_mm", e.depth_mm, -5.0f, 5.0f);
    in("eyes.inner_mm", e.inner_mm, -4.0f, 8.0f);
    zero_or("lids.crease_mm", r.lids.crease_mm, 1.0f, 8.0f);
    in("lids.crease_inner", r.lids.crease_inner, 0.0f, 1.5f);
    in("lids.crease_outer", r.lids.crease_outer, 0.0f, 2.0f);
    in("lids.crease_depth_mm", r.lids.crease_depth_mm, 0.0f, 2.0f);
    in("lids.fold_mm", r.lids.fold_mm, 0.0f, 2.0f);
    in("lids.pretarsal_mm", r.lids.pretarsal_mm, 0.0f, 3.0f);
    in("lids.pretarsal_width_mm", r.lids.pretarsal_width_mm, 2.0f, 9.0f);
    in("nose.bridge_mm", r.nose.bridge_mm, -4.0f, 6.0f);
    in("nose.bridge_width", r.nose.bridge_width, 0.6f, 1.3f);
    zero_or("nose.dorsum_mm", r.nose.dorsum_mm, 3.0f, 12.0f);
    in("nose.wing_width", r.nose.wing_width, 0.6f, 1.3f);
    in("nose.tip_width", r.nose.tip_width, 0.5f, 1.3f);
    in("nose.tip_mm", r.nose.tip_mm, -6.0f, 6.0f);
    in("nose.tip_up_mm", r.nose.tip_up_mm, -5.0f, 5.0f);
    in("mouth.width", r.mouth.width, 0.7f, 1.3f);
    in("mouth.upper_mm", r.mouth.upper_mm, -3.0f, 4.0f);
    in("mouth.lower_mm", r.mouth.lower_mm, -3.0f, 4.0f);
    in("mouth.upper_height", r.mouth.upper_height, 0.6f, 1.6f);
    in("mouth.lower_height", r.mouth.lower_height, 0.6f, 1.6f);
    in("mesh.fairing", r.mesh.fairing, 0.0f, 3.0f);
    in("mouth.corner_up_mm", r.mouth.corner_up_mm, -4.0f, 4.0f);
    in("mouth.philtrum_mm", r.mouth.philtrum_mm, 0.0f, 2.0f);
    zero_or("mesh.eye_edge_mm", r.mesh.eye_edge_mm, 0.4f, 6.0f);
    in("mesh.feature_edge_mm", r.mesh.feature_edge_mm, 0.5f, 20.0f);
    in("mesh.face_edge_mm", r.mesh.face_edge_mm, 0.8f, 40.0f);
    in("mesh.head_edge_mm", r.mesh.head_edge_mm, 1.5f, 80.0f);
    zero_or("mesh.body_edge_mm", r.mesh.body_edge_mm, 5.0f, 80.0f);
    in("mesh.smooth_passes", static_cast<f32>(r.mesh.smooth_passes), 0.0f, 60.0f);
    if (!bad.empty()) return make_error(ErrorCode::InvalidArgument, "Face recipe value out of range.", bad);
    return {};
}

} // namespace yr::facial

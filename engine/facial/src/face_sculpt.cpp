// Phase J-4: moves an analysed and refined face to the proportions of a preset (face_sculpt.hpp). Head-local
// coordinates (x character's left, y up, z forward). The steps run one after the other over every vertex and the
// tracked landmarks, so each step sees the face the previous one left.

#include "face_sculptor.hpp"

#include <chrono>

namespace yr::facial {

using detail::FaceModel;
using detail::Opening;
using detail::ramp;
using detail::Sculptor;

namespace {

[[nodiscard]] detail::RefinedMesh refine_face(std::span<const Vec3> positions, std::span<const Vec3> normals, std::span<const u32> indices,
                                              const FaceModel& m, const FaceMeshRecipe& r) {
    const f32 mm = 0.001f * m.scale;
    const f32 low = m.chin.y - 45.0f * mm, back = 0.35f * m.nose_tip.z;
    const Vec3 brow_mid = 0.5f * (m.eye[0].center + m.eye[1].center) + Vec3(0.0f, 22.0f * mm, 0.0f);
    return detail::refine_mesh(positions, normals, indices, [&, mm, low, back](const Vec3& world) {
        if (r.eye_edge_mm <= 0.0f) return 0.0f;
        const Vec3 q = m.frame.to_local(world);
        if (r.body_edge_mm > 0.0f && q.y < low && q.y > m.chin.y - 250.0f * mm) return r.body_edge_mm * mm;
        if (q.y < low || std::abs(q.x) > 0.12f * m.scale) return 0.0f;
        f32 edge = q.y < m.chin.y - 12.0f * mm ? r.head_edge_mm * 1.6f : r.head_edge_mm;
        if (q.z < back) return edge * mm;
        edge = (std::min)(edge, r.face_edge_mm);
        for (const Opening& e : m.eye) {
            const Vec3 d = (q - e.center) / e.half_width;
            const f32 rho = std::sqrt(d.x * d.x / 3.2f + d.y * d.y / 1.7f);
            if (d.z < -1.1f) continue; // depth of the socket
            edge = (std::min)(edge, glm::mix(r.eye_edge_mm, r.face_edge_mm, ramp(1.0f, 1.7f, rho)));
        }
        const f32 feature = (std::min)({glm::length((q - m.nose_tip - Vec3(0.0f, 8.0f, -6.0f) * mm) / (Vec3(20.0f, 24.0f, 24.0f) * mm)),
                                        glm::length((q - m.mouth.center) / Vec3(1.35f * m.mouth.half_width, 17.0f * mm, 22.0f * mm)),
                                        glm::length((q - brow_mid) / (Vec3(52.0f, 9.0f, 40.0f) * mm))});
        edge = (std::min)(edge, glm::mix(r.feature_edge_mm, r.face_edge_mm, ramp(1.0f, 1.5f, feature)));
        return edge * mm;
    }, 5u);
}

} // namespace

Result<SculptedFace> sculpt_face(std::span<const Vec3> positions, std::span<const Vec3> normals, std::span<const u32> indices,
                                 std::span<const f32> head_weight, const FaceBuildParams& params, const FaceSculptRecipe& recipe) {
    const auto t0 = std::chrono::steady_clock::now();
    if (auto ok = validate_face_recipe(recipe); !ok) return std::unexpected(ok.error());
    auto coarse = detail::analyse_face(positions, normals, indices, head_weight, params);
    if (!coarse) return std::unexpected(coarse.error());
    detail::RefinedMesh fine = refine_face(positions, normals, indices, *coarse, recipe.mesh);
    std::vector<f32> weight(head_weight.begin(), head_weight.end());
    for (const auto& k : fine.parents) weight.push_back(0.5f * (weight[k[0]] + weight[k[1]]));
    FaceBuildParams at = params;
    at.rest_normals = normals;
    at.rest_indices = indices;
    at.refined_parents = fine.parents;
    auto model = detail::analyse_face(fine.positions, fine.normals, fine.indices, weight, at);
    if (!model) return std::unexpected(model.error());

    SculptedFace out;
    Sculptor sculptor(*model, recipe, fine.indices);
    out.before = sculptor.measure();
    sculptor.run();
    out.after = sculptor.measure();
    if (recipe.eyes.width_mm > 0.0f) out.lid_ball_m = recipe.eyes.ball_mm * 0.001f * model->scale;
    out.positions.resize(fine.positions.size());
    for (usize i = 0; i < out.positions.size(); ++i) {
        const Vec3 p = params.head_joint + model->frame.dir_to_world(model->local[i]);
        const f32 moved = glm::length(p - fine.positions[i]);
        out.positions[i] = moved > 1e-7f ? p : fine.positions[i];
        out.max_move_m = (std::max)(out.max_move_m, moved);
        if (!(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z))) return make_error(ErrorCode::InvalidArgument, "Face sculpting produced a non-finite vertex.");
    }
    out.normals = smooth_mesh_normals(out.positions, fine.indices, fine.normals);
    // The body keeps the normals it came with.
    const f32 neck = model->chin.y - 0.075f * model->scale;
    for (usize i = 0; i < normals.size(); ++i) {
        const f32 w = ramp(neck, neck + 0.025f * model->scale, model->local[i].y);
        if (w < 1.0f) out.normals[i] = glm::normalize(glm::mix(normals[i], out.normals[i], w));
    }
    out.indices = std::move(fine.indices);
    out.parents = std::move(fine.parents);
    out.build_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return out;
}

} // namespace yr::facial

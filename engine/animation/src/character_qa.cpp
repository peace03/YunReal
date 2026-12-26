// Item 202: extreme-pose QA of a conditioned character (limb volume loss with and without the twist
// layer and with DQS, inverted triangles, edge stretch).

#include "character_clips_internal.hpp"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace yr::animation {

namespace {

constexpr f64 kLossLimit = 0.35;          ///< same as RigQaOptions::twist_volume_loss_limit
constexpr f64 kInvertedShareLimit = 0.01; ///< inverted triangles / all
constexpr f64 kStretchLimit = 2.5;

[[nodiscard]] Quat rotation_of(const Mat4& m) {
    Mat3 r(m);
    for (int c = 0; c < 3; ++c) {
        const f32 l = glm::length(r[c]);
        if (l > 1e-12f) r[c] /= l;
    }
    return glm::normalize(glm::quat_cast(r));
}

[[nodiscard]] u32 dominant(const SkinnedMeshData& m, usize v) {
    u32 best = 0;
    for (int k = 1; k < 4; ++k) {
        if (m.weights[v][k] > m.weights[v][static_cast<int>(best)]) best = static_cast<u32>(k);
    }
    return m.joints[v][best];
}

} // namespace

Result<ExtremePoseResult> measure_extreme_pose(const CharacterRig& rig, const SkinnedMeshData& mesh, const ClipDesc& clip,
                                               const PoseCorrectives* correctives, std::span<const JointLimit> limits) {
    const u32 nj = rig.joint_count();
    const usize nv = mesh.positions.size();
    std::vector<JointPose> local(nj);
    std::vector<Mat4> model_rigid(nj), model_twist(nj), pal(nj);
    rig.sample(clip, 0.0f, local);
    apply_joint_limits(rig, limits, local);
    rig.local_to_model(local, model_rigid);
    model_twist = model_rigid;
    rig.apply_rigid_twist(model_rigid);
    rig.apply_twist(model_twist);
    std::vector<Vec3> p_lbs, p_twist, p_dqs;
    SkinnedMeshData corrected;
    const SkinnedMeshData* skin = &mesh;
    if (correctives) {
        if (correctives->vertex_count != nv) return make_error(ErrorCode::InvalidArgument, "Pose correctives do not match the mesh.");
        std::vector<Vec3> offsets(nv);
        CorrectiveScratch scratch;
        rig.palette(model_twist, pal);
        evaluate_pose_correctives(*correctives, pal, offsets, scratch);
        corrected = mesh;
        for (usize v = 0; v < nv; ++v) corrected.positions[v] += offsets[v];
        skin = &corrected;
    }
    rig.palette(model_rigid, pal);
    if (auto r = skin_vertices_lbs(pal, *skin, p_lbs); !r) return std::unexpected(r.error());
    if (auto r = skin_vertices_dqs(pal, *skin, p_dqs); !r) return std::unexpected(r.error());
    rig.palette(model_twist, pal);
    if (auto r = skin_vertices_lbs(pal, *skin, p_twist); !r) return std::unexpected(r.error());

    std::vector<f32> area(nv, 0.0f);
    for (usize t = 0; t + 2 < mesh.indices.size(); t += 3) {
        const Vec3& a = mesh.positions[mesh.indices[t]];
        const f32 ar = 0.5f * glm::length(glm::cross(mesh.positions[mesh.indices[t + 1]] - a, mesh.positions[mesh.indices[t + 2]] - a));
        for (int k = 0; k < 3; ++k) area[mesh.indices[t + static_cast<usize>(k)]] += ar / 3.0f;
    }
    ExtremePoseResult res{.pose = clip.name};
    const auto rest_head = [&](u32 j) { return Vec3(rig.rest_model()[j][3]); };
    // Limbs: (bone, child) pairs; vertices dominated by the bone or its twist joint.
    const auto limb_loss = [&](const char* bone_name, const char* child_name, const std::vector<Vec3>& posed,
                               const std::vector<Mat4>& model) -> f64 {
        const i32 bone = rig.find(bone_name);
        const i32 child = rig.find(child_name);
        if (bone < 0 || child < 0) return 0.0;
        std::vector<u8> in(nv, 0);
        for (usize v = 0; v < nv; ++v) {
            const u32 d = dominant(mesh, v);
            bool hit = d == static_cast<u32>(bone);
            for (const auto& t : rig.twists()) hit = hit || (d == t.joint && t.bone == static_cast<u32>(bone));
            in[v] = hit ? 1 : 0;
        }
        return character_detail::limb_volume_loss(mesh.positions, posed, area, in, rest_head(static_cast<u32>(bone)),
                                                  rest_head(static_cast<u32>(child)), Vec3(model[static_cast<usize>(bone)][3]),
                                                  Vec3(model[static_cast<usize>(child)][3]));
    };
    for (const char* s : {"_l", "_r"}) {
        const std::string sx = s;
        const std::string lo = "lowerarm" + sx, ha = "hand" + sx, up = "upperarm" + sx, th = "thigh" + sx, ca = "calf" + sx;
        res.forearm_loss_lbs = (std::max)(res.forearm_loss_lbs, limb_loss(lo.c_str(), ha.c_str(), p_lbs, model_rigid));
        res.forearm_loss_twist = (std::max)(res.forearm_loss_twist, limb_loss(lo.c_str(), ha.c_str(), p_twist, model_twist));
        res.forearm_loss_dqs = (std::max)(res.forearm_loss_dqs, limb_loss(lo.c_str(), ha.c_str(), p_dqs, model_rigid));
        res.upperarm_loss_dqs = (std::max)(res.upperarm_loss_dqs, limb_loss(up.c_str(), lo.c_str(), p_dqs, model_rigid));
        res.thigh_loss_dqs = (std::max)(res.thigh_loss_dqs, limb_loss(th.c_str(), ca.c_str(), p_dqs, model_rigid));
        res.upperarm_loss_twist = (std::max)(res.upperarm_loss_twist, limb_loss(up.c_str(), lo.c_str(), p_twist, model_twist));
        res.thigh_loss_twist = (std::max)(res.thigh_loss_twist, limb_loss(th.c_str(), ca.c_str(), p_twist, model_twist));
    }
    // Inverted triangles (posed normal against the dominant joint's rotation of the rest normal)
    // and edge stretch, both on the deform-layer result.
    const usize nt = mesh.indices.size() / 3;
    for (usize t = 0; t < nt; ++t) {
        const u32 i0 = mesh.indices[3 * t], i1 = mesh.indices[3 * t + 1], i2 = mesh.indices[3 * t + 2];
        const Vec3 n0 = glm::cross(mesh.positions[i1] - mesh.positions[i0], mesh.positions[i2] - mesh.positions[i0]);
        const Vec3 n1 = glm::cross(p_twist[i1] - p_twist[i0], p_twist[i2] - p_twist[i0]);
        if (glm::length(n0) < 1e-12f) continue;
        const Quat r = rotation_of(model_twist[dominant(mesh, i0)]);
        if (glm::dot(r * n0, n1) < 0.0f) ++res.inverted_triangles;
        for (auto [a, b] : {std::pair{i0, i1}, std::pair{i1, i2}, std::pair{i2, i0}}) {
            const f32 l0 = glm::length(mesh.positions[a] - mesh.positions[b]);
            if (l0 > 1e-6f) res.max_edge_stretch = (std::max)(res.max_edge_stretch, static_cast<f64>(glm::length(p_twist[a] - p_twist[b]) / l0));
        }
    }
    res.passed = res.forearm_loss_twist <= kLossLimit && res.upperarm_loss_twist <= kLossLimit &&
                 res.thigh_loss_twist <= kLossLimit &&
                 static_cast<f64>(res.inverted_triangles) <= kInvertedShareLimit * static_cast<f64>(nt) &&
                 res.max_edge_stretch <= kStretchLimit;
    return res;
}

} // namespace yr::animation

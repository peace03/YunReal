// Item 211 (Phase E1): skinned LODs (pose displacements as meshoptimizer attributes) and their
// extreme-pose cross-section comparison against the position-only LODs the runtime builds.
#include "yunreal/animation/character_lod.hpp"

#include "yunreal/animation/character_conditioner.hpp"
#include "yunreal/asset/mesh_lod.hpp"
#include "yunreal/asset/mesh_optimize.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace yr::animation {

namespace {

constexpr usize kMaxPoses = 9; // 9 x 3 displacement + 3 normal attributes <= meshopt's 32

[[nodiscard]] Result<std::vector<Vec3>> posed_positions(const CharacterRig& rig, const SkinnedMeshData& mesh,
                                                        const ClipDesc& clip) {
    const u32 nj = rig.joint_count();
    std::vector<JointPose> local(nj);
    std::vector<Mat4> model(nj), pal(nj);
    rig.sample(clip, 0.0f, local);
    rig.local_to_model(local, model);
    rig.apply_twist(model);
    rig.palette(model, pal);
    std::vector<Vec3> out;
    if (auto r = skin_vertices_lbs(pal, mesh, out); !r) return std::unexpected(r.error());
    return out;
}

[[nodiscard]] f64 worst_loss(const ExtremePoseResult& r) {
    return (std::max)({r.forearm_loss_twist, r.upperarm_loss_twist, r.thigh_loss_twist});
}

} // namespace

Result<SkinnedLods> generate_skinned_lods(const CharacterRig& rig, const SkinnedMeshData& mesh,
                                          std::span<const ClipDesc> poses, const SkinnedLodDesc& d) {
    const usize nv = mesh.positions.size();
    if (nv == 0 || mesh.indices.size() < 3 || mesh.indices.size() % 3 != 0) {
        return make_error(ErrorCode::InvalidArgument, "Skinned LODs need a triangle mesh.");
    }
    Vec3 lo(1e30f), hi(-1e30f);
    for (const Vec3& p : mesh.positions) {
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
    }
    const f32 extent = (std::max)({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z, 1e-6f});
    const usize np = (std::min)(poses.size(), kMaxPoses);
    const bool normals = mesh.normals.size() == nv;
    const usize ac = np * 3 + (normals ? 3 : 0);
    std::vector<f32> attr(nv * ac, 0.0f);
    std::vector<f32> weights;
    for (usize p = 0; p < np; ++p) {
        auto posed = posed_positions(rig, mesh, poses[p]);
        if (!posed) return std::unexpected(posed.error());
        for (usize v = 0; v < nv; ++v) {
            const Vec3 dv = ((*posed)[v] - mesh.positions[v]) / extent;
            for (int k = 0; k < 3; ++k) attr[v * ac + p * 3 + static_cast<usize>(k)] = dv[k];
        }
        weights.insert(weights.end(), 3, d.pose_weight);
    }
    if (normals) {
        for (usize v = 0; v < nv; ++v) {
            for (int k = 0; k < 3; ++k) attr[v * ac + np * 3 + static_cast<usize>(k)] = mesh.normals[v][k];
        }
        weights.insert(weights.end(), 3, d.normal_weight);
    }
    std::vector<std::array<f32, 3>> pos(nv);
    for (usize v = 0; v < nv; ++v) pos[v] = {mesh.positions[v].x, mesh.positions[v].y, mesh.positions[v].z};
    SkinnedLods out;
    out.poses = static_cast<u32>(np);
    for (usize l = 0; l < 2; ++l) {
        auto r = asset::simplify_with_attributes({.positions = pos, .indices = mesh.indices, .attributes = attr,
                                                  .attribute_weights = weights, .target_ratio = d.ratios[l]});
        out.indices[l] = std::move(r.indices);
        out.meshopt_error[l] = r.meshopt_error;
    }
    return out;
}

Result<SkinnedLodReport> measure_skinned_lods(const CharacterRig& rig, const SkinnedMeshData& mesh,
                                              std::span<const ClipDesc> poses, const SkinnedLodDesc& d) {
    const auto t0 = std::chrono::steady_clock::now();
    SkinnedLodReport rep;
    // Position-only LODs exactly as the runtime builds them (runtime_character.cpp).
    asset::MeshAsset src;
    src.vertices.resize(mesh.positions.size());
    for (usize i = 0; i < mesh.positions.size(); ++i) {
        src.vertices[i].position = {mesh.positions[i].x, mesh.positions[i].y, mesh.positions[i].z};
    }
    src.indices = mesh.indices;
    const asset::MeshLods legacy = asset::generate_mesh_lods(
        src, {.min_triangles = 2000, .target_ratio = d.ratios, .target_error = {0.02f, 0.08f}});
    std::array<std::vector<u32>, 2> pos_only;
    for (usize l = 0; l < 2; ++l) {
        if (legacy.parts.empty()) {
            pos_only[l] = mesh.indices;
            continue;
        }
        const asset::LodRange r = legacy.parts[0][l + 1];
        const u32 base = static_cast<u32>(mesh.indices.size());
        const u32* first = r.first_index >= base ? legacy.indices.data() + (r.first_index - base) : mesh.indices.data() + r.first_index;
        pos_only[l].assign(first, first + r.index_count);
    }
    auto skinned = generate_skinned_lods(rig, mesh, poses, d);
    if (!skinned) return std::unexpected(skinned.error());
    rep.triangles_position_only[0] = rep.triangles_skinned[0] = static_cast<u32>(mesh.indices.size() / 3);
    for (usize l = 0; l < 2; ++l) {
        rep.triangles_position_only[l + 1] = static_cast<u32>(pos_only[l].size() / 3);
        rep.triangles_skinned[l + 1] = static_cast<u32>(skinned->indices[l].size() / 3);
    }
    SkinnedMeshData lod = mesh;
    for (const ClipDesc& c : poses) {
        SkinnedLodPose p{.pose = c.name};
        lod.indices = mesh.indices;
        auto base = measure_extreme_pose(rig, lod, c);
        if (!base) return std::unexpected(base.error());
        p.loss_lod0 = worst_loss(*base);
        for (usize l = 0; l < 2; ++l) {
            lod.indices = pos_only[l];
            auto a = measure_extreme_pose(rig, lod, c);
            if (!a) return std::unexpected(a.error());
            lod.indices = skinned->indices[l];
            auto b = measure_extreme_pose(rig, lod, c);
            if (!b) return std::unexpected(b.error());
            p.loss_position_only[l] = worst_loss(*a);
            p.loss_skinned[l] = worst_loss(*b);
            p.delta_position_only[l] = p.loss_position_only[l] - p.loss_lod0;
            p.delta_skinned[l] = p.loss_skinned[l] - p.loss_lod0;
            rep.max_delta_position_only = (std::max)(rep.max_delta_position_only, p.delta_position_only[l]);
            rep.max_delta_skinned = (std::max)(rep.max_delta_skinned, p.delta_skinned[l]);
        }
        rep.poses.push_back(std::move(p));
    }
    rep.passed = rep.max_delta_skinned <= 0.05;
    rep.ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return rep;
}

} // namespace yr::animation

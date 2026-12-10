// Skin weight edits (smooth / isolate / falloff): the rig QA patch operations.

#include "rig_common.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace yr::animation {

namespace {

using namespace rig_detail;

[[nodiscard]] Result<u32> non_root_bone(std::span<const JointDesc> joints, const RigTopology& topo, const SkinWeightEditOp& op) {
    const i32 j = find_joint(joints, op.bone);
    if (j < 0) return make_error(ErrorCode::NotFound, op.op + ": bone not in the skin: " + op.bone);
    if (topo.parent[static_cast<usize>(j)] < 0) {
        return make_error(ErrorCode::InvalidArgument, op.op + " needs a non-root bone (the root has no parent branch): " + op.bone);
    }
    return static_cast<u32>(j);
}

[[nodiscard]] Result<void> smooth(SkinnedMeshData& mesh, const SkinWeightEditOp& op) {
    const usize n = mesh.positions.size();
    if (op.passes < 1 || op.passes > kMaxWeightEditPasses) {
        return make_error(ErrorCode::InvalidArgument, "smooth passes must be 1..16.");
    }
    std::vector<u32> selected;
    if (!op.vertices.empty()) {
        if (op.center) return make_error(ErrorCode::InvalidArgument, "smooth takes vertices or center + radius, not both.");
        if (op.vertices.size() > kMaxWeightEditVertices) {
            return make_error(ErrorCode::InvalidArgument, "smooth vertices holds at most 65536 indices.");
        }
        for (const u32 v : op.vertices) {
            if (v >= n) return make_error(ErrorCode::InvalidArgument, "smooth vertex index past the mesh: " + std::to_string(v));
        }
        selected = op.vertices;
    } else {
        if (!op.center || !std::isfinite(op.radius) || op.radius <= 0.0f) {
            return make_error(ErrorCode::InvalidArgument, "smooth needs vertices, or center and a positive radius.");
        }
        const Vec3 c((*op.center)[0], (*op.center)[1], (*op.center)[2]);
        if (!std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.z)) {
            return make_error(ErrorCode::InvalidArgument, "smooth center must be finite.");
        }
        for (usize v = 0; v < n; ++v) {
            if (glm::length(mesh.positions[v] - c) <= op.radius) selected.push_back(static_cast<u32>(v));
        }
    }
    std::ranges::sort(selected);
    selected.erase(std::unique(selected.begin(), selected.end()), selected.end());
    const MeshAdjacency adj = build_adjacency(mesh.positions, mesh.indices);
    std::vector<WeightList> next(selected.size());
    for (u32 pass = 0; pass < op.passes; ++pass) {
        for (usize i = 0; i < selected.size(); ++i) {
            const u32 v = selected[i];
            next[i].clear();
            const u32 b0 = adj.offsets[v];
            const u32 b1 = adj.offsets[v + 1];
            if (b0 == b1) {
                next[i] = weights_of(mesh, v);
                continue;
            }
            for (u32 k = b0; k < b1; ++k) {
                for (const auto& e : weights_of(mesh, adj.neighbors[k])) next[i].push_back(e);
            }
        }
        for (usize i = 0; i < selected.size(); ++i) store_weights(mesh, selected[i], std::move(next[i]));
    }
    return {};
}

[[nodiscard]] Result<void> isolate(std::span<const JointDesc> joints, const RigTopology& topo, SkinnedMeshData& mesh,
                                   const SkinWeightEditOp& op) {
    auto j = non_root_bone(joints, topo, op);
    if (!j) return std::unexpected(j.error());
    if (!std::isfinite(op.near_radius) || op.near_radius < 0.0f) {
        return make_error(ErrorCode::InvalidArgument, "isolate near_radius must be finite and >= 0.");
    }
    f32 near = op.near_radius;
    if (near == 0.0f) {
        const auto radii = bone_radii(topo, mesh);
        near = auto_near_radius(topo, radii, *j, RigQaOptions{}.near_scale);
    }
    const auto mask = subtree_mask(topo, *j);
    for (usize v = 0; v < mesh.positions.size(); ++v) {
        if (masked_weight(mesh, v, mask) <= 0.0f) continue;
        if (!is_foreign(topo, mesh, v, mask, *j, near)) continue;
        WeightList list = weights_of(mesh, v);
        std::erase_if(list, [&](const auto& e) { return e.first < mask.size() && mask[e.first]; });
        store_weights(mesh, v, std::move(list));
    }
    return {};
}

[[nodiscard]] Result<void> falloff(std::span<const JointDesc> joints, const RigTopology& topo, SkinnedMeshData& mesh,
                                   const SkinWeightEditOp& op) {
    auto j = non_root_bone(joints, topo, op);
    if (!j) return std::unexpected(j.error());
    if (!std::isfinite(op.width) || op.width < 0.0f) return make_error(ErrorCode::InvalidArgument, "falloff width must be finite and >= 0.");
    const auto radii = bone_radii(topo, mesh);
    const u32 parent = static_cast<u32>(topo.parent[*j]);
    const f32 width = op.width > 0.0f ? op.width : 2.5f * (radii[*j] > 0.0f ? radii[*j] : 0.02f * topo.model_height);
    const auto mask = subtree_mask(topo, *j);
    const Vec3 pj = topo.bind_pos[*j];
    const Vec3 u = topo.axis[*j];
    const f32 lo = -topo.length[parent];
    const f32 hi = topo.length[*j];
    const f32 rmax = 3.0f * (std::max)({radii[*j], radii[parent], 0.01f * topo.model_height});
    for (usize v = 0; v < mesh.positions.size(); ++v) {
        const f32 s = masked_weight(mesh, v, mask);
        if (!(s > 0.0f) || !(s < 1.0f)) continue;
        WeightList list = weights_of(mesh, v);
        if (!std::ranges::all_of(list, [&](const auto& e) { return mask[e.first] || e.first == parent; })) continue;
        const Vec3 rel = mesh.positions[v] - pj;
        const f32 t = glm::dot(rel, u);
        if (t < lo || t > hi || glm::dot(rel, rel) - t * t > rmax * rmax) continue;
        const f32 x = std::clamp((t + 0.5f * width) / width, 0.0f, 1.0f);
        const f32 target = x * x * (3.0f - 2.0f * x);
        WeightList out;
        for (const auto& [b, w] : list) {
            if (mask[b]) out.emplace_back(b, w * target / s);
        }
        out.emplace_back(parent, 1.0f - target);
        store_weights(mesh, v, std::move(out));
    }
    return {};
}

} // namespace

Result<SkinnedMeshData> apply_skin_weight_edits(std::span<const JointDesc> joints, std::span<const Mat4> inverse_bind,
                                                SkinnedMeshData mesh, std::span<const SkinWeightEditOp> ops) {
    if (ops.size() > kMaxWeightEditOps) return make_error(ErrorCode::InvalidArgument, "At most 64 weight edits per call.");
    auto topo = build_topology(joints, inverse_bind, mesh);
    if (!topo) return std::unexpected(topo.error());
    for (usize i = 0; i < ops.size(); ++i) {
        const SkinWeightEditOp& op = ops[i];
        Result<void> r;
        if (op.op == "smooth") {
            r = smooth(mesh, op);
        } else if (op.op == "isolate") {
            r = isolate(joints, *topo, mesh, op);
        } else if (op.op == "falloff") {
            r = falloff(joints, *topo, mesh, op);
        } else {
            r = make_error(ErrorCode::InvalidArgument, "Unknown weight edit op: " + op.op, "Fix: use smooth, isolate or falloff.");
        }
        if (!r) {
            Error e = r.error();
            e.message = "weight edit #" + std::to_string(i) + ": " + e.message;
            return std::unexpected(std::move(e));
        }
    }
    return mesh;
}

} // namespace yr::animation

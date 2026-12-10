#include "rig_common.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <unordered_map>

namespace yr::animation::rig_detail {

namespace {

constexpr f32 kMinWeightSum = 1e-6f;

[[nodiscard]] bool finite(const Vec3& v) noexcept { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

[[nodiscard]] bool finite(const Mat4& m) noexcept {
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            if (!std::isfinite(m[c][r])) return false;
        }
    }
    return true;
}

[[nodiscard]] f32 segment_distance(const Vec3& p, const Vec3& a, const Vec3& axis, f32 len) noexcept {
    const f32 t = std::clamp(glm::dot(p - a, axis), 0.0f, (std::max)(len, 0.0f));
    return glm::length(p - (a + axis * t));
}

[[nodiscard]] Result<void> validate_mesh(const SkinnedMeshData& mesh, usize joint_count) {
    const usize n = mesh.positions.size();
    if (n == 0 || n > kMaxRigVertices) {
        return make_error(ErrorCode::InvalidArgument, "Skinned mesh must have 1.." + std::to_string(kMaxRigVertices) + " vertices.");
    }
    if (mesh.joints.size() != n || mesh.weights.size() != n || (!mesh.normals.empty() && mesh.normals.size() != n)) {
        return make_error(ErrorCode::InvalidArgument, "Skinned mesh attribute counts differ.");
    }
    if (mesh.indices.size() % 3 != 0 || mesh.indices.size() / 3 > kMaxRigTriangles) {
        return make_error(ErrorCode::InvalidArgument,
                          "Skinned mesh indices must form at most " + std::to_string(kMaxRigTriangles) + " triangles.");
    }
    for (const u32 i : mesh.indices) {
        if (i >= n) return make_error(ErrorCode::InvalidArgument, "Skinned mesh index out of range.");
    }
    for (usize v = 0; v < n; ++v) {
        if (!finite(mesh.positions[v])) {
            return make_error(ErrorCode::InvalidArgument, "Skinned mesh vertex " + std::to_string(v) + " is not finite.");
        }
        const Vec4& w = mesh.weights[v];
        f32 sum = 0.0f;
        for (int k = 0; k < 4; ++k) {
            if (!std::isfinite(w[k]) || w[k] < 0.0f) {
                return make_error(ErrorCode::InvalidArgument, "Skinned mesh vertex " + std::to_string(v) + " has a NaN or negative weight.");
            }
            if (w[k] > 0.0f && mesh.joints[v][static_cast<usize>(k)] >= joint_count) {
                return make_error(ErrorCode::InvalidArgument, "Skinned mesh vertex " + std::to_string(v) + " references a joint past the skin.");
            }
            sum += w[k];
        }
        if (!std::isfinite(sum) || !(sum > kMinWeightSum)) {
            return make_error(ErrorCode::InvalidArgument, "Skinned mesh vertex " + std::to_string(v) + " has all-zero weights.");
        }
    }
    return {};
}

} // namespace

Result<RigTopology> build_topology(std::span<const JointDesc> joints, std::span<const Mat4> inverse_bind,
                                   const SkinnedMeshData& mesh) {
    const usize n = joints.size();
    if (n == 0 || n > kMaxRigJoints) {
        return make_error(ErrorCode::InvalidArgument, "A skin must have 1..1024 joints.");
    }
    if (!inverse_bind.empty() && inverse_bind.size() != n) {
        return make_error(ErrorCode::InvalidArgument, "inverse_bind count differs from the joint count.");
    }
    if (auto v = validate_mesh(mesh, n); !v) return std::unexpected(v.error());
    RigTopology topo{.joint_count = n};
    topo.parent.resize(n);
    topo.children.resize(n);
    for (usize j = 0; j < n; ++j) {
        const i32 p = joints[j].parent;
        if (p < -1 || p >= static_cast<i32>(n) || p == static_cast<i32>(j)) {
            return make_error(ErrorCode::InvalidArgument, "Joint " + joints[j].name + " has an invalid parent.");
        }
        topo.parent[j] = p;
        if (p >= 0) topo.children[static_cast<usize>(p)].push_back(static_cast<u32>(j));
    }
    // Acyclic: every parent chain reaches a root within n steps.
    for (usize j = 0; j < n; ++j) {
        i32 p = topo.parent[j];
        usize steps = 0;
        while (p >= 0 && steps <= n) {
            p = topo.parent[static_cast<usize>(p)];
            ++steps;
        }
        if (steps > n) return make_error(ErrorCode::InvalidArgument, "Joint hierarchy has a cycle.");
    }
    topo.bind_pos.resize(n);
    if (!inverse_bind.empty()) {
        for (usize j = 0; j < n; ++j) {
            const Mat4& ibm = inverse_bind[j];
            const f32 det = glm::determinant(ibm);
            if (!finite(ibm) || !std::isfinite(det) || std::abs(det) < 1e-12f) {
                return make_error(ErrorCode::InvalidArgument, "Inverse bind matrix of " + joints[j].name + " is not finite or not invertible.");
            }
            topo.bind_pos[j] = Vec3(glm::inverse(ibm)[3]);
            if (!finite(topo.bind_pos[j])) return make_error(ErrorCode::InvalidArgument, "Inverse bind matrix is degenerate.");
        }
    } else {
        // Rest pose: resolve parents first (any order).
        std::vector<Mat4> model(n);
        std::vector<u8> done(n, 0);
        for (usize pass = 0; pass < n; ++pass) {
            bool progress = false;
            for (usize j = 0; j < n; ++j) {
                if (done[j]) continue;
                const i32 p = topo.parent[j];
                if (p >= 0 && !done[static_cast<usize>(p)]) continue;
                const JointDesc& d = joints[j];
                const Mat4 local = glm::translate(Mat4(1.0f), d.translation) * glm::mat4_cast(d.rotation) * glm::scale(Mat4(1.0f), d.scale);
                model[j] = p >= 0 ? model[static_cast<usize>(p)] * local : local;
                done[j] = 1;
                progress = true;
            }
            if (!progress) break;
        }
        for (usize j = 0; j < n; ++j) {
            topo.bind_pos[j] = Vec3(model[j][3]);
            if (!finite(topo.bind_pos[j])) return make_error(ErrorCode::InvalidArgument, "Joint rest pose is not finite.");
        }
    }
    Vec3 lo(std::numeric_limits<f32>::max());
    Vec3 hi(-std::numeric_limits<f32>::max());
    for (const Vec3& p : mesh.positions) {
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
    }
    const Vec3 ext = hi - lo;
    topo.model_height = (std::max)({ext.x, ext.y, ext.z, 1e-6f});

    std::vector<usize> subtree_size(n, 1);
    for (usize j = 0; j < n; ++j) {
        for (i32 p = topo.parent[j]; p >= 0; p = topo.parent[static_cast<usize>(p)]) ++subtree_size[static_cast<usize>(p)];
    }
    topo.axis.assign(n, Vec3(0.0f, 1.0f, 0.0f));
    topo.length.assign(n, 0.0f);
    for (usize j = 0; j < n; ++j) {
        const Vec3 pj = topo.bind_pos[j];
        const i32 p = topo.parent[j];
        Vec3 incoming(0.0f);
        f32 incoming_len = 0.0f;
        if (p >= 0) {
            incoming = pj - topo.bind_pos[static_cast<usize>(p)];
            incoming_len = glm::length(incoming);
            incoming = incoming_len > 1e-6f ? incoming / incoming_len : Vec3(0.0f);
        }
        const auto& kids = topo.children[j];
        i32 best = -1;
        f32 best_score = -std::numeric_limits<f32>::max();
        for (const u32 c : kids) {
            const Vec3 d = topo.bind_pos[c] - pj;
            const f32 l = glm::length(d);
            if (l <= 1e-6f) continue;
            // Root: the child with the largest subtree; others: the child most aligned with the
            // incoming bone (pelvis -> spine, chest -> neck), the subtree size breaking ties.
            const f32 score = p < 0 || incoming_len <= 1e-6f ? static_cast<f32>(subtree_size[c])
                                                              : glm::dot(d / l, incoming) + 1e-6f * static_cast<f32>(subtree_size[c]);
            if (score > best_score) {
                best_score = score;
                best = static_cast<i32>(c);
            }
        }
        if (best >= 0) {
            const Vec3 d = topo.bind_pos[static_cast<usize>(best)] - pj;
            topo.length[j] = glm::length(d);
            topo.axis[j] = d / topo.length[j];
        } else if (incoming_len > 1e-6f) {
            topo.axis[j] = incoming;
            topo.length[j] = 0.5f * incoming_len;
        } else {
            topo.length[j] = 0.05f * topo.model_height;
        }
    }
    return topo;
}

std::vector<u8> subtree_mask(const RigTopology& topo, u32 j) {
    std::vector<u8> mask(topo.joint_count, 0);
    std::vector<u32> stack{j};
    while (!stack.empty()) {
        const u32 b = stack.back();
        stack.pop_back();
        if (mask[b]) continue;
        mask[b] = 1;
        for (const u32 c : topo.children[b]) stack.push_back(c);
    }
    return mask;
}

u32 dominant_bone(const SkinnedMeshData& mesh, usize v) noexcept {
    u32 best = mesh.joints[v][0];
    f32 w = mesh.weights[v][0];
    for (int k = 1; k < 4; ++k) {
        if (mesh.weights[v][k] > w) {
            w = mesh.weights[v][k];
            best = mesh.joints[v][static_cast<usize>(k)];
        }
    }
    return best;
}

f32 masked_weight(const SkinnedMeshData& mesh, usize v, std::span<const u8> mask) noexcept {
    f32 s = 0.0f;
    for (int k = 0; k < 4; ++k) {
        const u32 b = mesh.joints[v][static_cast<usize>(k)];
        if (mesh.weights[v][k] > 0.0f && b < mask.size() && mask[b]) s += mesh.weights[v][k];
    }
    return s;
}

std::vector<f32> bone_radii(const RigTopology& topo, const SkinnedMeshData& mesh) {
    std::vector<std::vector<f32>> d(topo.joint_count);
    for (usize v = 0; v < mesh.positions.size(); ++v) {
        const u32 b = dominant_bone(mesh, v);
        if (b < topo.joint_count) d[b].push_back(segment_distance(mesh.positions[v], topo.bind_pos[b], topo.axis[b], topo.length[b]));
    }
    std::vector<f32> out(topo.joint_count, 0.0f);
    for (usize b = 0; b < topo.joint_count; ++b) {
        if (d[b].empty()) continue;
        auto mid = d[b].begin() + static_cast<std::ptrdiff_t>(d[b].size() / 2);
        std::nth_element(d[b].begin(), mid, d[b].end());
        out[b] = *mid;
    }
    return out;
}

f32 auto_near_radius(const RigTopology& topo, std::span<const f32> radii, u32 j, f32 scale) noexcept {
    const i32 p = topo.parent[j];
    const f32 rp = p >= 0 ? radii[static_cast<usize>(p)] : 0.0f;
    return scale * (radii[j] + rp);
}

u32 rest_dominant(const SkinnedMeshData& mesh, usize v, std::span<const u8> mask) noexcept {
    u32 best = static_cast<u32>(mask.size());
    f32 w = 0.0f;
    for (int k = 0; k < 4; ++k) {
        const u32 b = mesh.joints[v][static_cast<usize>(k)];
        if (b < mask.size() && !mask[b] && mesh.weights[v][k] > w) {
            w = mesh.weights[v][k];
            best = b;
        }
    }
    return best;
}

bool is_foreign(const RigTopology& topo, const SkinnedMeshData& mesh, usize v, std::span<const u8> subtree, u32 j,
                f32 near_radius) noexcept {
    if (masked_weight(mesh, v, subtree) >= 0.5f) return false;
    const u32 owner = rest_dominant(mesh, v, subtree);
    if (static_cast<i32>(owner) == topo.parent[j]) return glm::length(mesh.positions[v] - topo.bind_pos[j]) > near_radius;
    return true;
}

std::pair<Vec3, Vec3> perpendicular_axes(const Vec3& axis) noexcept {
    const Vec3 ref = std::abs(axis.z) < 0.9f ? Vec3(0.0f, 0.0f, 1.0f) : Vec3(1.0f, 0.0f, 0.0f);
    const Vec3 a = glm::normalize(glm::cross(axis, ref));
    return {a, glm::cross(axis, a)};
}

MeshAdjacency build_adjacency(std::span<const Vec3> positions, std::span<const u32> indices) {
    const usize n = positions.size();
    // Weld by exact position: rep[v] = first vertex at that position.
    std::vector<u32> rep(n);
    {
        struct Key {
            u32 x, y, z;
            bool operator==(const Key&) const = default;
        };
        struct KeyHash {
            usize operator()(const Key& k) const noexcept { return (usize{k.x} * 73856093u) ^ (usize{k.y} * 19349663u) ^ (usize{k.z} * 83492791u); }
        };
        std::unordered_map<Key, u32, KeyHash> seen;
        seen.reserve(n);
        for (usize v = 0; v < n; ++v) {
            Key k{};
            std::memcpy(&k.x, &positions[v].x, 4);
            std::memcpy(&k.y, &positions[v].y, 4);
            std::memcpy(&k.z, &positions[v].z, 4);
            rep[v] = seen.try_emplace(k, static_cast<u32>(v)).first->second;
        }
    }
    std::vector<std::vector<u32>> nb(n);
    MeshAdjacency adj;
    adj.area.assign(n, 0.0f);
    for (usize t = 0; t + 2 < indices.size(); t += 3) {
        const u32 tri[3] = {indices[t], indices[t + 1], indices[t + 2]};
        const f32 a = 0.5f * glm::length(glm::cross(positions[tri[1]] - positions[tri[0]], positions[tri[2]] - positions[tri[0]]));
        for (int k = 0; k < 3; ++k) {
            adj.area[tri[k]] += a / 3.0f;
            const u32 a0 = rep[tri[k]];
            const u32 b0 = rep[tri[(k + 1) % 3]];
            if (a0 == b0) continue;
            nb[a0].push_back(b0);
            nb[b0].push_back(a0);
        }
    }
    for (auto& list : nb) {
        std::ranges::sort(list);
        list.erase(std::unique(list.begin(), list.end()), list.end());
    }
    adj.offsets.resize(n + 1, 0);
    adj.mean_edge.assign(n, 0.0f);
    for (usize v = 0; v < n; ++v) {
        const auto& list = nb[rep[v]];
        adj.offsets[v + 1] = adj.offsets[v] + static_cast<u32>(list.size());
        f32 sum = 0.0f;
        for (const u32 u : list) sum += glm::length(positions[u] - positions[v]);
        adj.mean_edge[v] = list.empty() ? 0.0f : sum / static_cast<f32>(list.size());
    }
    adj.neighbors.reserve(adj.offsets[n]);
    for (usize v = 0; v < n; ++v) {
        const auto& list = nb[rep[v]];
        adj.neighbors.insert(adj.neighbors.end(), list.begin(), list.end());
    }
    return adj;
}

WeightList weights_of(const SkinnedMeshData& mesh, usize v) {
    WeightList out;
    for (int k = 0; k < 4; ++k) {
        if (mesh.weights[v][k] > 0.0f) out.emplace_back(mesh.joints[v][static_cast<usize>(k)], mesh.weights[v][k]);
    }
    return out;
}

void store_weights(SkinnedMeshData& mesh, usize v, WeightList list) {
    std::ranges::sort(list, [](const auto& a, const auto& b) { return a.first < b.first; });
    WeightList merged;
    for (const auto& [b, w] : list) {
        if (!(w > 0.0f) || !std::isfinite(w)) continue;
        if (!merged.empty() && merged.back().first == b) {
            merged.back().second += w;
        } else {
            merged.emplace_back(b, w);
        }
    }
    std::ranges::sort(merged, [](const auto& a, const auto& b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
    if (merged.size() > 4) merged.resize(4);
    f32 sum = 0.0f;
    for (const auto& e : merged) sum += e.second;
    if (!std::isfinite(sum) || !(sum > kMinWeightSum)) return;
    mesh.joints[v] = {0, 0, 0, 0};
    mesh.weights[v] = Vec4(0.0f);
    for (usize k = 0; k < merged.size(); ++k) {
        mesh.joints[v][k] = merged[k].first;
        mesh.weights[v][static_cast<int>(k)] = merged[k].second / sum;
    }
}

} // namespace yr::animation::rig_detail

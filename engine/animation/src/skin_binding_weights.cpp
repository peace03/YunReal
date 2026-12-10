#include "skin_binding_internal.hpp"

#include "rig_common.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace yr::animation::rig_detail {

namespace {

constexpr u32 kInfluences = 4;
constexpr f32 kJointReach = 1.0f;      ///< blend reaches (thickness_a + thickness_b) x this from the joint
constexpr f32 kJointRamp = 0.35f;      ///< ... fading out over this share
constexpr u32 kSmoothPasses = 6;
constexpr u32 kBridgeRings = 4;
constexpr f32 kMinShare = 0.001f;
constexpr f32 kBandOfLength = 0.25f;   ///< blend band <= this x the shorter bone of the pair
constexpr f32 kBandOfThickness = 0.5f; ///< blend band <= this x the pair's thickness sum
constexpr f32 kReachOfLength = 0.5f;   ///< joint reach <= this x the shorter bone of the pair

/// Bones that meet without being parent and child (spine next to upperarm at the armpit, two
/// thighs at the crotch) cannot blend without dragging each other's vertices; their contact rows
/// are handed to the next bone on the tree path between them (chest, pelvis), kBridgeRings rings
/// deep, so every region boundary joins a parent and a child.
void bridge_regions(std::span<const BindBone> bones, const MeshAdjacency& adj, std::vector<u32>& dominant) {
    const auto ancestor_step = [&](u32 a, u32 c) -> i64 { // child of a on the way down to c, -1 if a is not above c
        u32 x = c;
        for (usize guard = 0; guard < bones.size() && bones[x].parent >= 0; ++guard) {
            if (bones[x].parent == static_cast<i32>(a)) return x;
            x = static_cast<u32>(bones[x].parent);
        }
        return -1;
    };
    std::vector<u32> next;
    for (u32 round = 0; round < kBridgeRings; ++round) {
        next = dominant;
        bool changed = false;
        for (usize v = 0; v < dominant.size(); ++v) {
            const u32 a = dominant[v];
            for (u32 e = adj.offsets[v]; e < adj.offsets[v + 1]; ++e) {
                const u32 c = dominant[adj.neighbors[e]];
                if (c == a || bones[c].parent == static_cast<i32>(a) || bones[a].parent == static_cast<i32>(c)) continue;
                const i64 down = ancestor_step(a, c);
                if (down >= 0) {
                    next[v] = static_cast<u32>(down);
                } else if (bones[a].parent >= 0 && ancestor_step(c, a) < 0) {
                    next[v] = static_cast<u32>(bones[a].parent); // unrelated branches: towards their common ancestor
                } else {
                    continue; // c is above a: c's side moves down instead
                }
                changed = true;
                break;
            }
        }
        dominant.swap(next);
        if (!changed) break;
    }
}

} // namespace

/// Weights from the nearest-bone distances: falloff (1 - (d - d_min) / R)^2 with R narrowed to
/// half the pair's thickness and a quarter of the shorter bone. With a hierarchy, only the
/// dominant bone's parent and children share a vertex, gated by the distance to their joint; then
/// kSmoothPasses Jacobi passes smooth every allowed bone over the welded mesh with the not-allowed
/// bones held at 0, so weights fade out where the allowed set changes; finally each vertex keeps
/// its largest bone and that bone's strongest parent or child. Divided by their sum.
void assign_weights(std::span<const Vec3> positions, std::span<const u32> indices, std::span<const BindBone> bones,
                    std::span<const f32> thickness, std::span<const Nearest> nearest, f32 radius, f32 h, SkinnedMeshData& out) {
    const usize n = positions.size();
    const bool hierarchy = std::ranges::any_of(bones, [](const BindBone& b) { return b.parent >= 0; });
    std::vector<std::vector<u32>> children(bones.size());
    for (u32 b = 0; b < bones.size(); ++b) {
        if (bones[b].parent >= 0) children[static_cast<usize>(bones[b].parent)].push_back(b);
    }
    std::vector<f32> length(bones.size());
    for (u32 b = 0; b < bones.size(); ++b) length[b] = std::max(glm::length(bones[b].tail - bones[b].head), h);
    const auto child_gate = [&](u32 parent, u32 child, const Vec3& p) {
        const f32 reach = std::min(kJointReach * (thickness[parent] + thickness[child] + h), kReachOfLength * std::min(length[parent], length[child]));
        const f32 t = glm::length(p - bones[child].head) / std::max(reach, 1e-6f);
        return std::clamp((1.0f - t) / kJointRamp, 0.0f, 1.0f);
    };
    std::vector<WeightList> lists(n);
    std::vector<u32> dominant(n);
    for (usize v = 0; v < n; ++v) dominant[v] = nearest[v].bone[0];
    MeshAdjacency adj;
    if (hierarchy) {
        adj = build_adjacency(positions, indices);
        bridge_regions(bones, adj, dominant);
    }
    for (usize v = 0; v < n; ++v) {
        const Nearest& nv = nearest[v];
        const u32 a = dominant[v];
        f32 da = nv.dist[0];
        for (u32 k = 0; k < kBindCandidates; ++k) {
            if (nv.bone[k] == a) da = nv.dist[k];
        }
        lists[v].push_back({a, 1.0f});
        for (u32 k = 0; k < kBindCandidates; ++k) {
            if (!std::isfinite(nv.dist[k]) || nv.bone[k] == a) continue;
            const u32 b = nv.bone[k];
            const f32 short_bone = std::min(length[a], length[b]);
            const f32 band = std::min({radius, kBandOfThickness * (thickness[a] + thickness[b] + h), kBandOfLength * short_bone});
            if (!hierarchy) {
                const f32 x = std::min(1.0f, 1.0f - (nv.dist[k] - da) / band);
                if (x > 0.0f) lists[v].push_back({b, x * x});
                continue;
            }
            // Parent and child blend linearly along the child bone across their joint: child share
            // s = 1/2 + t / (2 band), t = axial offset past the joint (a linear ramp keeps the twist
            // volume loss of the blend at most 1/3).
            const bool child = bones[b].parent == static_cast<i32>(a);
            if (!child && bones[a].parent != static_cast<i32>(b)) continue;
            const u32 c = child ? b : a;
            const Vec3 axis = bones[c].tail - bones[c].head;
            const f32 al = glm::length(axis);
            if (al <= 0.0f) continue;
            const f32 t = glm::dot(positions[v] - bones[c].head, axis / al);
            const f32 share = std::clamp(0.5f + t / (2.0f * band), kMinShare, 1.0f - kMinShare);
            f32 w = child ? share / (1.0f - share) : (1.0f - share) / share;
            if (child) w *= child_gate(a, b, positions[v]); // a child only reaches into its parent's region near their joint
            if (w > kMinShare) lists[v].push_back({b, w});
        }
    }
    if (hierarchy) {
        const auto weight_of = [](const WeightList& l, u32 b) {
            for (const auto& [j, w] : l) {
                if (j == b) return w;
            }
            return 0.0f;
        };
        std::vector<WeightList> next(n);
        std::vector<u32> allowed;
        for (u32 pass = 0; pass < kSmoothPasses; ++pass) {
            for (usize v = 0; v < n; ++v) {
                const u32 a = dominant[v];
                allowed.assign(children[a].begin(), children[a].end());
                allowed.push_back(a);
                if (bones[a].parent >= 0) allowed.push_back(static_cast<u32>(bones[a].parent));
                next[v].clear();
                const u32 begin = adj.offsets[v], end = adj.offsets[v + 1];
                for (const u32 b : allowed) {
                    f32 mean = 0.0f;
                    for (u32 e = begin; e < end; ++e) mean += weight_of(lists[adj.neighbors[e]], b);
                    if (end > begin) mean /= static_cast<f32>(end - begin);
                    const f32 w = 0.5f * weight_of(lists[v], b) + 0.5f * mean;
                    if (w > 1e-6f) next[v].push_back({b, w});
                }
                if (next[v].empty()) next[v].push_back({a, 1.0f});
            }
            lists.swap(next);
        }
    }
    out.joints.assign(n, {0u, 0u, 0u, 0u});
    out.weights.assign(n, Vec4(0.0f));
    for (usize v = 0; v < n; ++v) {
        auto& l = lists[v];
        std::sort(l.begin(), l.end(), [](const auto& x, const auto& y) { return x.second > y.second; });
        if (hierarchy && l.size() > 2) {
            // Largest bone + its strongest parent or child: two bones on one chain, so a bend of
            // either never drags a vertex owned by a sibling branch.
            const u32 top = l[0].first;
            for (usize k = 1; k < l.size(); ++k) {
                const u32 b = l[k].first;
                if (bones[b].parent == static_cast<i32>(top) || bones[top].parent == static_cast<i32>(b)) {
                    l = {l[0], l[k]};
                    break;
                }
            }
            if (l.size() > 2) l.resize(1);
        }
        std::erase_if(l, [](const auto& e) { return !(e.second > 0.0f); });
        if (l.size() > kInfluences) l.resize(kInfluences);
        f32 sum = 0.0f;
        for (const auto& e : l) sum += e.second;
        // The dominant bone always keeps a positive weight, so sum > 0.
        for (usize k = 0; k < l.size(); ++k) {
            out.joints[v][k] = l[k].first;
            out.weights[v][static_cast<int>(k)] = l[k].second / sum;
        }
    }
}

} // namespace yr::animation::rig_detail

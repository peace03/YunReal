// Item 225 (Phase F2.5): normal deltas paired with the position targets, and the morph displacement
// basis of a soft tissue lattice (blendshapes.hpp).

#include "yunreal/facial/blendshapes.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <tuple>

namespace yr::facial {

namespace {

/// Group id per vertex: vertices with bit-equal positions share one.
[[nodiscard]] std::vector<u32> weld(std::span<const Vec3> p, u32& groups) {
    std::vector<u32> order(p.size()), id(p.size());
    std::iota(order.begin(), order.end(), 0u);
    const auto key = [&](u32 i) { return std::tuple(p[i].x, p[i].y, p[i].z); };
    std::ranges::sort(order, [&](u32 a, u32 b) { return key(a) < key(b); });
    groups = 0;
    for (usize k = 0; k < order.size(); ++k) {
        if (k > 0 && key(order[k]) != key(order[k - 1])) ++groups;
        id[order[k]] = groups;
    }
    if (!order.empty()) ++groups;
    return id;
}

[[nodiscard]] Vec3 unit_or(const Vec3& v, const Vec3& fallback) {
    const f32 l = glm::length(v);
    return l > 1e-20f ? v / l : fallback;
}

} // namespace

std::vector<Vec3> smooth_mesh_normals(std::span<const Vec3> positions, std::span<const u32> indices, std::span<const Vec3> fallback) {
    u32 groups = 0;
    const std::vector<u32> id = weld(positions, groups);
    std::vector<Vec3> acc(groups, Vec3(0.0f));
    for (usize t = 0; t + 2 < indices.size(); t += 3) {
        const u32 a = indices[t], b = indices[t + 1], c = indices[t + 2];
        const Vec3 n = glm::cross(positions[b] - positions[a], positions[c] - positions[a]);
        for (const u32 v : {a, b, c}) acc[id[v]] += n;
    }
    std::vector<Vec3> out(positions.size());
    for (usize v = 0; v < out.size(); ++v) out[v] = unit_or(acc[id[v]], v < fallback.size() ? fallback[v] : Vec3(0.0f, 1.0f, 0.0f));
    return out;
}

Result<void> build_blendshape_normals(BlendshapeSet& set, std::span<const Vec3> positions, std::span<const Vec3> normals,
                                      std::span<const u32> indices, f32 min_delta) {
    const usize n = positions.size();
    if (set.vertex_count != n || normals.size() != n || indices.size() % 3 != 0 ||
        std::ranges::any_of(indices, [n](u32 i) { return i >= n; })) {
        return make_error(ErrorCode::InvalidArgument, "Blendshape normals need the mesh of the targets.");
    }
    u32 groups = 0;
    const std::vector<u32> id = weld(positions, groups);
    std::vector<std::vector<u32>> members(groups), tris(groups);
    for (u32 v = 0; v < n; ++v) members[id[v]].push_back(v);
    for (u32 t = 0; t < indices.size() / 3; ++t) {
        for (u32 k = 0; k < 3; ++k) tris[id[indices[t * 3 + k]]].push_back(t);
    }
    std::vector<Vec3> pos(positions.begin(), positions.end());
    const auto group_normal = [&](std::span<const Vec3> p, u32 g) {
        Vec3 acc(0.0f);
        for (const u32 t : tris[g]) {
            const Vec3 &a = p[indices[t * 3]], &b = p[indices[t * 3 + 1]], &c = p[indices[t * 3 + 2]];
            acc += glm::cross(b - a, c - a);
        }
        return acc;
    };
    std::vector<u8> touched(groups);
    std::vector<u32> extra = set.union_vertices;
    for (BlendshapeTarget& target : set.targets) {
        target.normal_vertices.clear();
        target.normal_deltas.clear();
        std::ranges::fill(touched, u8{0});
        for (usize k = 0; k < target.vertices.size(); ++k) pos[target.vertices[k]] += target.deltas[k];
        std::vector<u32> ring;
        for (const u32 v : target.vertices) {
            for (const u32 t : tris[id[v]]) {
                for (u32 k = 0; k < 3; ++k) {
                    const u32 g = id[indices[t * 3 + k]];
                    if (!touched[g]) touched[g] = 1, ring.push_back(g);
                }
            }
        }
        std::vector<std::pair<u32, Vec3>> found;
        for (const u32 g : ring) {
            const Vec3 base = group_normal(positions, g), moved = group_normal(pos, g);
            if (glm::length(base) < 1e-20f || glm::length(moved) < 1e-20f) continue;
            const Vec3 d = glm::normalize(moved) - glm::normalize(base);
            if (glm::length(d) < min_delta) continue;
            for (const u32 v : members[g]) found.emplace_back(v, d);
        }
        std::ranges::sort(found, {}, &std::pair<u32, Vec3>::first);
        for (const auto& [v, d] : found) {
            target.normal_vertices.push_back(v);
            target.normal_deltas.push_back(d);
        }
        extra.insert(extra.end(), target.normal_vertices.begin(), target.normal_vertices.end());
        for (const u32 v : target.vertices) pos[v] = positions[v];
    }
    std::ranges::sort(extra);
    extra.erase(std::ranges::unique(extra).begin(), extra.end());
    set.union_vertices = std::move(extra);
    const auto locate = [&](const std::vector<u32>& v, std::vector<u32>& local) {
        local.resize(v.size());
        for (usize k = 0; k < v.size(); ++k) {
            local[k] = static_cast<u32>(std::ranges::lower_bound(set.union_vertices, v[k]) - set.union_vertices.begin());
        }
    };
    for (BlendshapeTarget& t : set.targets) {
        locate(t.vertices, t.local);
        locate(t.normal_vertices, t.normal_local);
    }
    return {};
}

f32 accumulate_blendshape_normals(const BlendshapeSet& set, std::span<const f32> weights, std::span<const Vec3> normals,
                                  std::span<Vec3> out, f32 epsilon) {
    const usize n = std::min(out.size(), set.union_vertices.size());
    std::ranges::fill(out, Vec3(0.0f));
    for (usize i = 0; i < std::min(weights.size(), set.targets.size()); ++i) {
        const BlendshapeTarget& t = set.targets[i];
        if (std::abs(weights[i]) < epsilon || t.normal_local.size() != t.normal_deltas.size()) continue;
        for (usize k = 0; k < t.normal_local.size(); ++k) out[t.normal_local[k]] += weights[i] * t.normal_deltas[k];
    }
    f32 min_cos = 1.0f;
    for (usize k = 0; k < n; ++k) {
        const Vec3 rest = normals[set.union_vertices[k]];
        if (out[k].x == 0.0f && out[k].y == 0.0f && out[k].z == 0.0f) {
            out[k] = rest;
            continue;
        }
        out[k] = unit_or(rest + out[k], rest);
        min_cos = std::min(min_cos, glm::dot(out[k], rest));
    }
    return std::acos(std::clamp(min_cos, -1.0f, 1.0f));
}

NodeBasis build_node_basis(const BlendshapeSet& set, u32 nodes, std::span<const u32> embed_vertex,
                           std::span<const std::array<u32, 16>> embed_nodes, std::span<const std::array<f32, 16>> embed_weights) {
    NodeBasis out{.nodes = nodes, .b = std::vector<Vec3>(set.targets.size() * nodes, Vec3(0.0f))};
    const usize m = std::min({embed_vertex.size(), embed_nodes.size(), embed_weights.size()});
    std::vector<f32> total(nodes, 0.0f);
    std::map<u32, usize> entry; // mesh vertex -> embedding entry
    for (usize k = 0; k < m; ++k) {
        entry.emplace(embed_vertex[k], k);
        for (u32 q = 0; q < 16; ++q) {
            if (embed_nodes[k][q] < nodes) total[embed_nodes[k][q]] += embed_weights[k][q];
        }
    }
    for (usize t = 0; t < set.targets.size(); ++t) {
        const BlendshapeTarget& target = set.targets[t];
        Vec3* b = out.b.data() + t * nodes;
        for (usize i = 0; i < target.vertices.size(); ++i) {
            const auto it = entry.find(target.vertices[i]);
            if (it == entry.end()) continue;
            for (u32 q = 0; q < 16; ++q) {
                const u32 nd = embed_nodes[it->second][q];
                if (nd < nodes) b[nd] += embed_weights[it->second][q] * target.deltas[i];
            }
        }
        // The small constant fades out nodes that hardly touch the surface.
        for (u32 nd = 0; nd < nodes; ++nd) b[nd] /= total[nd] + 1e-3f;
    }
    return out;
}

void accumulate_node_basis(const NodeBasis& basis, std::span<const f32> weights, std::span<Vec3> out, f32 epsilon) {
    std::ranges::fill(out, Vec3(0.0f));
    const usize n = std::min<usize>(out.size(), basis.nodes);
    for (usize t = 0; t < weights.size() && (t + 1) * basis.nodes <= basis.b.size(); ++t) {
        if (std::abs(weights[t]) < epsilon) continue;
        const Vec3* b = basis.b.data() + t * basis.nodes;
        for (usize i = 0; i < n; ++i) out[i] += weights[t] * b[i];
    }
}

} // namespace yr::facial

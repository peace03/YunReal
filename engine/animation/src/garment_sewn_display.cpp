// Phase I-1b: render mesh of a sewn layer. One Catmull-Clark step of the solver quads as sparse
// weights over the nodes, evaluated on the welded surface so seams stay closed, while the render
// vertices keep the pattern's UV splits.

#include "garment_internal.hpp"

#include <map>

namespace yr::animation {

namespace {

using Stencil = std::map<u32, f32>;

void add(Stencil& s, const Stencil& o, f32 w) {
    for (const auto& [n, v] : o) s[n] += v * w;
}

} // namespace

SewnDisplay garment_detail::refine_sewn_layer(const SewnPattern& p, std::span<const u32> node_of, const GarmentLayerDesc& layer) {
    const u32 nodes = static_cast<u32>(layer.bind.size()), faces = static_cast<u32>(p.quads.size());
    // Refined points: nodes, then one per welded edge, then one per quad.
    std::map<std::pair<u32, u32>, std::pair<u32, std::vector<u32>>> edges; // -> (index, faces)
    std::vector<Stencil> face(faces);
    std::vector<std::vector<u32>> around(nodes); // faces at a node
    for (u32 f = 0; f < faces; ++f) {
        for (u32 e = 0; e < 4; ++e) {
            const u32 a = node_of[p.quads[f][e]], b = node_of[p.quads[f][(e + 1) % 4]];
            face[f][a] += 0.25f;
            around[a].push_back(f);
            if (a != b) edges.try_emplace(std::minmax(a, b), std::pair{static_cast<u32>(edges.size()), std::vector<u32>{}}).first->second.second.push_back(f);
        }
    }
    const u32 edge_count = static_cast<u32>(edges.size());
    std::vector<Stencil> point(usize{nodes} + edge_count + faces);
    std::vector<Stencil> rim(nodes);   // boundary neighbours
    std::vector<u32> rim_count(nodes, 0), valence(nodes, 0);
    std::vector<Stencil> mids(nodes);  // sum of edge midpoints
    for (const auto& [k, e] : edges) {
        const auto [a, b] = k;
        const Stencil mid{{a, 0.5f}, {b, 0.5f}};
        Stencil& s = point[nodes + e.first];
        if (e.second.size() == 2) {
            add(s, mid, 0.5f);
            add(s, face[e.second[0]], 0.25f);
            add(s, face[e.second[1]], 0.25f);
        } else {
            s = mid;
            for (const auto& [n, other] : {std::pair{a, b}, std::pair{b, a}}) {
                rim[n][other] += 1.0f;
                ++rim_count[n];
            }
        }
        for (const u32 n : {a, b}) {
            add(mids[n], mid, 1.0f);
            ++valence[n];
        }
    }
    for (u32 n = 0; n < nodes; ++n) {
        Stencil& s = point[n];
        const f32 k = static_cast<f32>(valence[n]);
        if (rim_count[n] == 2) {
            s[n] = 0.75f;
            add(s, rim[n], 0.125f);
        } else if (rim_count[n] > 0 || valence[n] < 3 || around[n].size() != valence[n]) {
            s[n] = 1.0f;
        } else {
            for (const u32 f : around[n]) add(s, face[f], 1.0f / (k * k));
            add(s, mids[n], 2.0f / (k * k));
            s[n] += (k - 3.0f) / k;
        }
    }
    for (u32 f = 0; f < faces; ++f) point[nodes + edge_count + f] = face[f];

    SewnDisplay out;
    out.point_first.push_back(0);
    for (const Stencil& s : point) {
        for (const auto& [n, w] : s) {
            out.point_node.push_back(n);
            out.point_weight.push_back(w);
        }
        out.point_first.push_back(static_cast<u32>(out.point_node.size()));
    }
    // Render vertices: pattern vertices, then per-panel edge midpoints, then quad centres.
    const auto uv = [&](u32 v) {
        const auto& t = p.uvs.empty() ? p.pattern_uv[v] : p.uvs[v];
        return Vec2(t[0], t[1]);
    };
    for (u32 v = 0; v < p.positions.size(); ++v) {
        out.point_of.push_back(node_of[v]);
        out.uvs.push_back(uv(v));
    }
    std::map<std::pair<u32, u32>, u32> mid_vertex;
    for (u32 f = 0; f < faces; ++f) {
        const auto& q = p.quads[f];
        std::array<u32, 4> m{};
        for (u32 e = 0; e < 4; ++e) {
            const u32 a = q[e], b = q[(e + 1) % 4], na = node_of[a], nb = node_of[b];
            const auto [it, fresh] = mid_vertex.try_emplace(std::minmax(a, b), static_cast<u32>(out.point_of.size()));
            if (fresh) {
                out.point_of.push_back(na == nb ? na : nodes + edges.at(std::minmax(na, nb)).first);
                out.uvs.push_back((uv(a) + uv(b)) * 0.5f);
            }
            m[e] = it->second;
        }
        const u32 c = static_cast<u32>(out.point_of.size());
        out.point_of.push_back(nodes + edge_count + f);
        out.uvs.push_back((uv(q[0]) + uv(q[1]) + uv(q[2]) + uv(q[3])) * 0.25f);
        for (u32 e = 0; e < 4; ++e) out.indices.insert(out.indices.end(), {q[e], m[e], c, q[e], c, m[(e + 3) % 4]});
    }
    for (usize t = 0; t < out.indices.size(); t += 3) {
        const u32 a = out.point_of[out.indices[t]], b = out.point_of[out.indices[t + 1]], c = out.point_of[out.indices[t + 2]];
        if (a != b && b != c && a != c) out.point_triangles.insert(out.point_triangles.end(), {a, b, c});
    }
    return out;
}

void update_sewn_display(const SewnDisplay& mesh, const GarmentSolver& solver, u32 layer, SewnDisplayFrame& out) {
    const std::span<const Vec3> x = solver.nodes(layer);
    const usize points = mesh.point_first.size() - 1, n = mesh.point_of.size();
    out.points.resize(points);
    std::vector<u32> hint(points);
    for (usize i = 0; i < points; ++i) {
        Vec3 p(0.0f);
        f32 best = -1.0f;
        for (u32 k = mesh.point_first[i]; k < mesh.point_first[i + 1]; ++k) {
            p += x[mesh.point_node[k]] * mesh.point_weight[k];
            if (mesh.point_weight[k] > best) best = mesh.point_weight[k], hint[i] = mesh.point_node[k];
        }
        out.points[i] = p;
    }
    solver.push_out(layer, hint, out.points);
    out.point_normals.assign(points, Vec3(0.0f));
    const auto& pt = mesh.point_triangles;
    for (usize t = 0; t + 2 < pt.size(); t += 3) {
        const Vec3 fn = glm::cross(out.points[pt[t + 1]] - out.points[pt[t]], out.points[pt[t + 2]] - out.points[pt[t]]);
        for (usize k = 0; k < 3; ++k) out.point_normals[pt[t + k]] += fn;
    }
    out.positions.resize(n);
    out.normals.resize(n);
    std::vector<Vec3> tangent(n, Vec3(0.0f)), bitangent(n, Vec3(0.0f));
    for (usize t = 0; t + 2 < mesh.indices.size(); t += 3) {
        const u32 a = mesh.indices[t], b = mesh.indices[t + 1], c = mesh.indices[t + 2];
        const Vec3 e1 = out.points[mesh.point_of[b]] - out.points[mesh.point_of[a]], e2 = out.points[mesh.point_of[c]] - out.points[mesh.point_of[a]];
        const Vec2 d1 = mesh.uvs[b] - mesh.uvs[a], d2 = mesh.uvs[c] - mesh.uvs[a];
        const f32 det = d1.x * d2.y - d2.x * d1.y;
        if (std::abs(det) < 1e-14f) continue;
        for (const u32 v : {a, b, c}) {
            tangent[v] += (e1 * d2.y - e2 * d1.y) / det;
            bitangent[v] += (e2 * d1.x - e1 * d2.x) / det;
        }
    }
    out.tangents.resize(n);
    for (usize i = 0; i < n; ++i) {
        out.positions[i] = out.points[mesh.point_of[i]];
        const Vec3 pn = out.point_normals[mesh.point_of[i]];
        const f32 l = glm::length(pn);
        const Vec3 nn = l > 1e-14f ? pn / l : Vec3(0.0f, 1.0f, 0.0f);
        Vec3 tt = tangent[i] - nn * glm::dot(nn, tangent[i]);
        const f32 tl = glm::length(tt);
        tt = tl > 1e-10f ? tt / tl : glm::normalize(glm::cross(nn, std::abs(nn.y) < 0.9f ? Vec3(0.0f, 1.0f, 0.0f) : Vec3(1.0f, 0.0f, 0.0f)));
        out.normals[i] = nn;
        out.tangents[i] = Vec4(tt, glm::dot(glm::cross(nn, tt), bitangent[i]) > 0.0f ? -1.0f : 1.0f); // glTF: B = -dP/dv
    }
}

} // namespace yr::animation

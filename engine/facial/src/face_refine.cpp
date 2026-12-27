// Phase J-4: local mesh refinement of a face (face_internal.hpp). Edges are split by length alone, so both triangles
// of an edge agree and no crack or T-junction appears between fine and coarse parts.

#include "face_internal.hpp"

#include "yunreal/facial/blendshapes.hpp"

#include <algorithm>
#include <unordered_map>

namespace yr::facial::detail {

namespace {

/// Middle of a cubic edge whose ends lie in the tangent planes of the vertices (as a PN triangle's edge).
[[nodiscard]] Vec3 curved_middle(const Vec3& a, const Vec3& b, const Vec3& na, const Vec3& nb) {
    const Vec3 mid = 0.5f * (a + b), e = b - a;
    if (glm::dot(na, nb) < 0.2f) return mid; // over a sharp rim the straight edge is the better guess
    Vec3 off = (glm::dot(e, nb) * nb - glm::dot(e, na) * na) * 0.125f;
    const f32 most = 0.12f * glm::length(e), len = glm::length(off);
    if (len > most) off *= most / len;
    return mid + off;
}

} // namespace

RefinedMesh refine_mesh(std::span<const Vec3> positions, std::span<const Vec3> normals, std::span<const u32> indices,
                        const std::function<f32(const Vec3&)>& limit, u32 passes) {
    RefinedMesh m;
    m.positions.assign(positions.begin(), positions.end());
    m.normals.assign(normals.begin(), normals.end());
    m.indices.assign(indices.begin(), indices.end());
    for (u32 pass = 0; pass < passes; ++pass) {
        std::unordered_map<u64, u32> middle; // edge -> new vertex
        const auto split = [&](u32 a, u32 b) -> u32 { // 0 = keep the edge
            const Vec3 &pa = m.positions[a], &pb = m.positions[b];
            const f32 len = glm::length(pb - pa), most = limit(0.5f * (pa + pb));
            if (!(most > 0.0f) || len <= most) return 0u;
            const u64 key = (static_cast<u64>((std::min)(a, b)) << 32u) | (std::max)(a, b);
            const auto [it, made] = middle.try_emplace(key, static_cast<u32>(m.positions.size()));
            if (made) {
                const Vec3 p = curved_middle(pa, pb, m.normals[a], m.normals[b]), n = m.normals[a] + m.normals[b];
                const f32 l = glm::length(n);
                const Vec3 unit = l > 1e-6f ? n / l : m.normals[a];
                m.positions.push_back(p); // may move pa / pb: they are not used past this point
                m.normals.push_back(unit);
                m.parents.push_back({a, b});
            }
            return it->second;
        };
        std::vector<u32> next;
        next.reserve(m.indices.size() * 2);
        const auto tri = [&](u32 a, u32 b, u32 c) { next.insert(next.end(), {a, b, c}); };
        for (usize t = 0; t + 2 < m.indices.size(); t += 3) {
            std::array<u32, 3> v{m.indices[t], m.indices[t + 1], m.indices[t + 2]};
            std::array<u32, 3> e{split(v[0], v[1]), split(v[1], v[2]), split(v[2], v[0])};
            const int n = (e[0] != 0u) + (e[1] != 0u) + (e[2] != 0u);
            if (n == 0) {
                tri(v[0], v[1], v[2]);
                continue;
            }
            // Turn the triangle: one split edge comes first, one kept edge comes last.
            while (n == 1 ? e[0] == 0u : n == 2 && e[2] != 0u) {
                std::ranges::rotate(v, v.begin() + 1);
                std::ranges::rotate(e, e.begin() + 1);
            }
            if (n == 1) {
                tri(v[0], e[0], v[2]);
                tri(e[0], v[1], v[2]);
            } else if (n == 2) {
                tri(e[0], v[1], e[1]);
                const f32 d0 = glm::length(m.positions[v[0]] - m.positions[e[1]]), d1 = glm::length(m.positions[e[0]] - m.positions[v[2]]);
                if (d0 < d1) {
                    tri(v[0], e[0], e[1]);
                    tri(v[0], e[1], v[2]);
                } else {
                    tri(v[0], e[0], v[2]);
                    tri(e[0], e[1], v[2]);
                }
            } else {
                tri(v[0], e[0], e[2]);
                tri(e[0], v[1], e[1]);
                tri(e[2], e[1], v[2]);
                tri(e[0], e[1], e[2]);
            }
        }
        if (middle.empty()) break;
        m.indices = std::move(next);
        m.normals = smooth_mesh_normals(m.positions, m.indices, m.normals);
    }
    return m;
}

} // namespace yr::facial::detail

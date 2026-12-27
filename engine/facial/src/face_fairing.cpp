// Phase J-4b: fairs a sculpted face. Minimises  sum A |p - p0|^2 + sum A l^4 |laplace p|^2  over the mesh: features
// shorter than about l disappear, longer ones stay, and because the energy is of second order the surface keeps its
// curvature instead of flattening (a thin plate pulled towards the sculpted shape). l varies over the face; where it is
// 0 the vertex does not move. Cotangent weights and vertex areas make the result independent of the mesh density.

#include "face_internal.hpp"

#include <algorithm>
#include <cmath>

namespace yr::facial::detail {

namespace {
using DVec3 = glm::dvec3;
struct Edge {
    u32 a, b;
    f64 w;
};
} // namespace

FairingReport fair_mesh(std::span<Vec3> p, std::span<const u32> indices, std::span<const f32> length, std::span<const u32> same, u32 max_iterations) {
    FairingReport rep;
    const usize n = p.size();
    std::vector<u32> id(n, 0xffffffffu), vertex; // unknowns: the vertices a moving one reaches in two rings
    std::vector<u8> near(n, 0);
    for (usize i = 0; i < n; ++i) near[i] = same[i] == i && length[i] > 0.0f ? 1 : 0;
    for (u8 ring = 1; ring <= 2; ++ring) {
        for (usize t = 0; t + 2 < indices.size(); t += 3) {
            const std::array<u32, 3> v{same[indices[t]], same[indices[t + 1]], same[indices[t + 2]]};
            const bool hit = std::ranges::any_of(v, [&](u32 k) { return near[k] != 0 && near[k] <= ring; });
            for (const u32 k : v) {
                if (hit && near[k] == 0) near[k] = static_cast<u8>(ring + 1u);
            }
        }
    }
    for (u32 i = 0; i < n; ++i) {
        if (near[i] == 0) continue;
        id[i] = static_cast<u32>(vertex.size());
        vertex.push_back(i);
    }
    const usize m = vertex.size();
    if (m == 0) return rep;

    std::vector<f64> area(m, 0.0);
    std::vector<Edge> half; // one entry per triangle side
    half.reserve(indices.size());
    for (usize t = 0; t + 2 < indices.size(); t += 3) {
        const std::array<u32, 3> v{same[indices[t]], same[indices[t + 1]], same[indices[t + 2]]};
        const std::array<u32, 3> k{id[v[0]], id[v[1]], id[v[2]]};
        if (std::ranges::any_of(k, [](u32 x) { return x == 0xffffffffu; }) || v[0] == v[1] || v[1] == v[2] || v[2] == v[0]) continue;
        const std::array<DVec3, 3> q{DVec3(p[v[0]]), DVec3(p[v[1]]), DVec3(p[v[2]])};
        const f64 twice = (std::max)(glm::length(glm::cross(q[1] - q[0], q[2] - q[0])), 1e-14);
        for (usize c = 0; c < 3; ++c) {
            const usize a = (c + 1) % 3, b = (c + 2) % 3;
            area[k[c]] += twice / 6.0;
            half.push_back({(std::min)(k[a], k[b]), (std::max)(k[a], k[b]), 0.5 * std::clamp(glm::dot(q[a] - q[c], q[b] - q[c]) / twice, -2.0, 8.0)});
        }
    }
    std::vector<Edge> edges;
    edges.reserve(half.size() / 2u + 1u);
    std::ranges::stable_sort(half, {}, [](const Edge& e) { return (static_cast<u64>(e.a) << 32u) | e.b; });
    for (const Edge& e : half) {
        if (!edges.empty() && edges.back().a == e.a && edges.back().b == e.b) edges.back().w += e.w;
        else edges.push_back(e);
    }
    for (Edge& e : edges) e.w = (std::max)(e.w, 0.02);
    std::vector<f64> stiff(m), diag(m), sum(m, 0.0);
    std::vector<u8> fixed(m);
    for (usize i = 0; i < m; ++i) {
        const f64 l = static_cast<f64>(length[vertex[i]]);
        area[i] = (std::max)(area[i], 1e-14);
        stiff[i] = l * l * l * l / area[i];
        fixed[i] = l <= 0.0 ? 1 : 0;
    }
    for (const Edge& e : edges) sum[e.a] += e.w, sum[e.b] += e.w;
    for (usize i = 0; i < m; ++i) diag[i] = area[i] + sum[i] * sum[i] * stiff[i];
    for (const Edge& e : edges) diag[e.a] += e.w * e.w * stiff[e.b], diag[e.b] += e.w * e.w * stiff[e.a];

    std::vector<DVec3> lap(m);
    const auto apply = [&](const std::vector<DVec3>& x, std::vector<DVec3>& out) {
        std::ranges::fill(lap, DVec3(0.0));
        for (const Edge& e : edges) {
            const DVec3 d = e.w * (x[e.b] - x[e.a]);
            lap[e.a] += d;
            lap[e.b] -= d;
        }
        for (usize i = 0; i < m; ++i) lap[i] *= stiff[i], out[i] = area[i] * x[i];
        for (const Edge& e : edges) {
            const DVec3 d = e.w * (lap[e.b] - lap[e.a]);
            out[e.a] += d;
            out[e.b] -= d;
        }
    };
    // Conjugate gradients on the displacement (x = 0 at the start, the fixed vertices stay there).
    std::vector<DVec3> p0(m), x(m, DVec3(0.0)), r(m), z(m), d(m), q(m);
    for (usize i = 0; i < m; ++i) p0[i] = DVec3(p[vertex[i]]);
    apply(p0, q);
    const auto dot = [&](const std::vector<DVec3>& a, const std::vector<DVec3>& b) {
        DVec3 s(0.0);
        for (usize i = 0; i < m; ++i) s += a[i] * b[i];
        return s;
    };
    for (usize i = 0; i < m; ++i) {
        r[i] = fixed[i] != 0 ? DVec3(0.0) : area[i] * p0[i] - q[i];
        z[i] = r[i] / diag[i];
    }
    d = z;
    DVec3 rz = dot(r, z);
    const DVec3 stop = rz * 1e-7;
    for (; rep.iterations < max_iterations; ++rep.iterations) {
        apply(d, q);
        for (usize i = 0; i < m; ++i) {
            if (fixed[i] != 0) q[i] = DVec3(0.0);
        }
        const DVec3 dq = dot(d, q);
        DVec3 a(0.0);
        for (glm::length_t c = 0; c < 3; ++c) a[c] = dq[c] > 0.0 && rz[c] > stop[c] ? rz[c] / dq[c] : 0.0;
        if (a == DVec3(0.0)) break;
        for (usize i = 0; i < m; ++i) {
            x[i] += a * d[i];
            r[i] -= a * q[i];
            z[i] = r[i] / diag[i];
        }
        const DVec3 next = dot(r, z);
        DVec3 beta(0.0);
        for (glm::length_t c = 0; c < 3; ++c) beta[c] = rz[c] > 0.0 ? next[c] / rz[c] : 0.0;
        for (usize i = 0; i < m; ++i) d[i] = z[i] + beta * d[i];
        rz = next;
    }
    for (usize i = 0; i < m; ++i) {
        p[vertex[i]] = Vec3(p0[i] + x[i]);
        rep.max_move = (std::max)(rep.max_move, static_cast<f32>(glm::length(x[i])));
    }
    for (usize i = 0; i < n; ++i) p[i] = p[same[i]];
    rep.vertices = static_cast<u32>(m);
    return rep;
}

} // namespace yr::facial::detail

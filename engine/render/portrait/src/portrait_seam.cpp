// UV seam table of the "Nobody" renderer (EddizEge/nobody, MIT): blurs in UV space cross island borders through it.
#include "portrait_mesh.hpp"
#include <algorithm>
#include <cmath>
#include <span>

namespace yr::render::portrait {
namespace {

using D2 = glm::dvec2;

struct BorderEdge {
    u32 a = 0, b = 0, opposite = 0;
};

D2 inward_normal(D2 p, D2 q, D2 inside) {
    D2 n(-(q.y - p.y), q.x - p.x);
    f64 l = std::hypot(n.x, n.y);
    if (l == 0.0) l = 1.0;
    return n * ((glm::dot(n, inside - p) < 0.0 ? -1.0 : 1.0) / l);
}

} // namespace

std::vector<f32> build_seam_map(const PortraitMesh& mesh, u32 size, f64 reach) {
    const f64 scale = size;
    const auto at = [&](u32 v) { return D2(mesh.uvs[usize{v} * 2], mesh.uvs[usize{v} * 2 + 1]) * scale; };
    const std::span<const u32> tris(mesh.triangles.data(), usize{mesh.skin_triangles} * 3);
    std::vector<f32> out(usize{size} * size * 2, -2.0f);
    std::vector<f32> nearest(usize{size} * size, static_cast<f32>(reach));
    const auto clamp_low = [](f64 v) { return static_cast<i64>(std::max(0.0, v)); };

    for (usize t = 0; t < tris.size(); t += 3) {
        const D2 a = at(tris[t]) - 0.5, b = at(tris[t + 1]) - 0.5, c = at(tris[t + 2]) - 0.5;
        const f64 det = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        if (std::abs(det) < 1e-9) continue;
        const f64 x1 = std::min(scale - 1.0, std::max({a.x, b.x, c.x}));
        const f64 y1 = std::min(scale - 1.0, std::max({a.y, b.y, c.y}));
        for (i64 y = clamp_low(std::ceil(std::min({a.y, b.y, c.y}))); static_cast<f64>(y) <= y1; ++y) {
            for (i64 x = clamp_low(std::ceil(std::min({a.x, b.x, c.x}))); static_cast<f64>(x) <= x1; ++x) {
                const f64 px = static_cast<f64>(x), py = static_cast<f64>(y);
                const f64 u = ((b.x - px) * (c.y - py) - (b.y - py) * (c.x - px)) / det;
                const f64 v = ((c.x - px) * (a.y - py) - (c.y - py) * (a.x - px)) / det;
                if (u >= -1e-5 && v >= -1e-5 && u + v <= 1.0 + 1e-5) out[2 * (static_cast<usize>(y) * size + static_cast<usize>(x))] = -1.0f;
            }
        }
    }

    // A border edge belongs to one triangle; its partner joins the same welded vertices.
    std::unordered_map<u64, u32> uses;
    uses.reserve(tris.size());
    const auto next = [](usize i, usize k) { return i - i % 3 + (i + k) % 3; };
    for (usize i = 0; i < tris.size(); ++i) ++uses[edge_key(tris[i], tris[next(i, 1)])];
    std::vector<BorderEdge> border;
    std::unordered_map<u64, std::vector<u32>> partners;
    const auto weld_key = [&](const BorderEdge& e) { return edge_key(mesh.welded[e.a], mesh.welded[e.b]); };
    for (usize i = 0; i < tris.size(); ++i) {
        const BorderEdge e{tris[i], tris[next(i, 1)], tris[next(i, 2)]};
        if (uses[edge_key(e.a, e.b)] != 1 || mesh.welded[e.a] == mesh.welded[e.b]) continue;
        partners[weld_key(e)].push_back(static_cast<u32>(border.size()));
        border.push_back(e);
    }

    for (u32 i = 0; i < border.size(); ++i) {
        const BorderEdge& e = border[i];
        u32 j = i;
        for (const u32 candidate : partners.at(weld_key(e))) {
            if (candidate != i) {
                j = candidate;
                break;
            }
        }
        const BorderEdge& o = border[j];
        const bool flipped = mesh.welded[o.a] != mesh.welded[e.a];
        const D2 p = at(e.a), r = at(e.b), P = at(flipped ? o.b : o.a), R = at(flipped ? o.a : o.b);
        const D2 n = inward_normal(p, r, at(e.opposite)), N = inward_normal(P, R, at(o.opposite));
        const f64 length = std::hypot(r.x - p.x, r.y - p.y);
        const f64 stretch = std::hypot(R.x - P.x, R.y - P.y) / (length > 0.0 ? length : 1.0);
        const f64 x1 = std::min(scale, std::max(p.x, r.x) + reach), y1 = std::min(scale, std::max(p.y, r.y) + reach);
        for (i64 y = clamp_low(std::floor(std::min(p.y, r.y) - reach)); static_cast<f64>(y) < y1; ++y) {
            for (i64 x = clamp_low(std::floor(std::min(p.x, r.x) - reach)); static_cast<f64>(x) < x1; ++x) {
                const usize texel = static_cast<usize>(y) * size + static_cast<usize>(x);
                if (out[2 * texel] == -1.0f) continue;
                const D2 q = D2(static_cast<f64>(x), static_cast<f64>(y)) + 0.5 - p;
                const f64 t = std::clamp(glm::dot(q, r - p) / (length > 0.0 ? length * length : 1.0), 0.0, 1.0);
                const D2 offset = q - t * (r - p);
                const f64 distance = std::hypot(offset.x, offset.y);
                if (distance >= nearest[texel] || glm::dot(offset, n) > 0.2) continue;
                nearest[texel] = static_cast<f32>(distance);
                const f64 depth = j == i ? 0.75 : std::max(0.75, distance * std::min(2.0, stretch));
                const D2 target = (P + t * (R - P) + depth * N) / scale;
                out[2 * texel] = static_cast<f32>(target.x);
                out[2 * texel + 1] = static_cast<f32>(target.y);
            }
        }
    }
    return out;
}

} // namespace yr::render::portrait

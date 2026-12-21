// Item 211 (Phase E1): independent LOD error. Sampled reference vertices are matched against the
// LOD triangles through a uniform grid (rings searched outward until the ring distance exceeds the
// best hit), so a 27k-triangle character measures in milliseconds instead of a brute-force pass.
#include "yunreal/asset/mesh_optimize.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace yr::asset {

namespace {

using P = std::array<f32, 3>;

[[nodiscard]] P sub(const P& a, const P& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
[[nodiscard]] f32 dot(const P& a, const P& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

/// Squared distance from p to triangle abc (Ericson, Real-Time Collision Detection 5.1.5).
[[nodiscard]] f32 point_triangle_sq(const P& p, const P& a, const P& b, const P& c) {
    const P ab = sub(b, a), ac = sub(c, a), ap = sub(p, a);
    const f32 d1 = dot(ab, ap), d2 = dot(ac, ap);
    const auto len2 = [](const P& v) { return dot(v, v); };
    if (d1 <= 0.0f && d2 <= 0.0f) return len2(ap);
    const P bp = sub(p, b);
    const f32 d3 = dot(ab, bp), d4 = dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) return len2(bp);
    const f32 vc = d1 * d4 - d3 * d2;
    const auto at = [&](f32 s, f32 t) {
        const P q{a[0] + ab[0] * s + ac[0] * t, a[1] + ab[1] * s + ac[1] * t, a[2] + ab[2] * s + ac[2] * t};
        return len2(sub(p, q));
    };
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) return at(d1 / (d1 - d3), 0.0f);
    const P cp = sub(p, c);
    const f32 d5 = dot(ab, cp), d6 = dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) return len2(cp);
    const f32 vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) return at(0.0f, d2 / (d2 - d6));
    const f32 va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
        const f32 w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        const P q{b[0] + (c[0] - b[0]) * w, b[1] + (c[1] - b[1]) * w, b[2] + (c[2] - b[2]) * w};
        return len2(sub(p, q));
    }
    const f32 denom = 1.0f / (va + vb + vc);
    return at(vb * denom, vc * denom);
}

} // namespace

std::array<f32, 2> measure_surface_distance(std::span<const P> pos, std::span<const u32> ref, std::span<const u32> lod,
                                            f32 radius, u32 max_samples) {
    if (pos.empty() || ref.size() < 3 || lod.size() < 3 || !(radius > 0.0f)) return {0.0f, 0.0f};
    // Reference vertices (unique, in first-use order), sampled with a fixed stride.
    std::vector<u8> seen(pos.size(), 0);
    std::vector<u32> verts;
    for (const u32 i : ref) {
        if (i < pos.size() && !seen[i]) {
            seen[i] = 1;
            verts.push_back(i);
        }
    }
    const usize stride = (std::max<usize>)(1, (verts.size() + max_samples - 1) / (std::max<u32>)(1u, max_samples));

    P lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    for (const u32 i : lod) {
        for (int k = 0; k < 3; ++k) {
            lo[k] = (std::min)(lo[k], pos[i][k]);
            hi[k] = (std::max)(hi[k], pos[i][k]);
        }
    }
    constexpr i32 kRes = 32;
    f32 cell = 0.0f;
    for (int k = 0; k < 3; ++k) cell = (std::max)(cell, (hi[k] - lo[k]) / kRes);
    cell = (std::max)(cell, 1e-6f);
    std::array<i32, 3> dims{};
    for (int k = 0; k < 3; ++k) dims[k] = (std::max)(1, static_cast<i32>(std::ceil((hi[k] - lo[k]) / cell)) + 1);
    const auto cell_of = [&](f32 v, int k) { return std::clamp(static_cast<i32>((v - lo[k]) / cell), 0, dims[k] - 1); };
    const auto flat = [&](i32 x, i32 y, i32 z) { return (static_cast<usize>(z) * dims[1] + y) * dims[0] + x; };
    std::vector<std::vector<u32>> grid(static_cast<usize>(dims[0]) * dims[1] * dims[2]);
    const usize tris = lod.size() / 3;
    for (usize t = 0; t < tris; ++t) {
        std::array<i32, 3> a{}, b{};
        for (int k = 0; k < 3; ++k) {
            const f32 v0 = pos[lod[t * 3]][k], v1 = pos[lod[t * 3 + 1]][k], v2 = pos[lod[t * 3 + 2]][k];
            a[k] = cell_of((std::min)({v0, v1, v2}), k);
            b[k] = cell_of((std::max)({v0, v1, v2}), k);
        }
        for (i32 z = a[2]; z <= b[2]; ++z)
            for (i32 y = a[1]; y <= b[1]; ++y)
                for (i32 x = a[0]; x <= b[0]; ++x) grid[flat(x, y, z)].push_back(static_cast<u32>(t));
    }

    f64 sum = 0.0, worst = 0.0;
    usize n = 0;
    std::vector<u32> stamp(tris, 0);
    u32 query = 0;
    const i32 max_ring = (std::max)({dims[0], dims[1], dims[2]});
    for (usize s = 0; s < verts.size(); s += stride) {
        const P& p = pos[verts[s]];
        ++query;
        const std::array<i32, 3> c{cell_of(p[0], 0), cell_of(p[1], 1), cell_of(p[2], 2)};
        f32 best = 1e30f;
        for (i32 r = 0; r <= max_ring; ++r) {
            // Points outside ring r are at least (r - 1) cells away (p may sit anywhere in its cell,
            // or outside the grid, which only makes them farther).
            const f32 bound = static_cast<f32>((std::max)(0, r - 1)) * cell;
            if (best <= bound * bound) break;
            for (i32 z = c[2] - r; z <= c[2] + r; ++z) {
                if (z < 0 || z >= dims[2]) continue;
                for (i32 y = c[1] - r; y <= c[1] + r; ++y) {
                    if (y < 0 || y >= dims[1]) continue;
                    for (i32 x = c[0] - r; x <= c[0] + r; ++x) {
                        if (x < 0 || x >= dims[0]) continue;
                        if ((std::max)({std::abs(x - c[0]), std::abs(y - c[1]), std::abs(z - c[2])}) != r) continue;
                        for (const u32 t : grid[flat(x, y, z)]) {
                            if (stamp[t] == query) continue;
                            stamp[t] = query;
                            best = (std::min)(best, point_triangle_sq(p, pos[lod[t * 3]], pos[lod[t * 3 + 1]], pos[lod[t * 3 + 2]]));
                        }
                    }
                }
            }
        }
        const f64 d = std::sqrt(static_cast<f64>(best));
        sum += d;
        worst = (std::max)(worst, d);
        ++n;
    }
    return {static_cast<f32>(worst / radius), static_cast<f32>(n ? sum / static_cast<f64>(n) / radius : 0.0)};
}

} // namespace yr::asset

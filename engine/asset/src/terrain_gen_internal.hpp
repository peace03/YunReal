#pragma once

// Shared helpers of the terrain recipe generator (terrain_gen*.cpp): hashed gradient noise, fBm,
// soft windows and a row-parallel loop.

#include "yunreal/asset/terrain_gen.hpp"

#include <algorithm>
#include <cmath>
#include <execution>
#include <numeric>
#include <vector>

namespace yr::asset::terrain_gen_detail {

[[nodiscard]] inline u32 hash2(i32 x, i32 y, u32 seed) noexcept {
    u32 h = static_cast<u32>(x) * 0x8da6b343u ^ static_cast<u32>(y) * 0xd8163841u ^ (seed + 0x9e3779b9u) * 0xcb1ab31fu;
    h ^= h >> 13u;
    h *= 0x5bd1e995u;
    h ^= h >> 15u;
    h *= 0x27d4eb2du;
    h ^= h >> 16u;
    return h;
}

/// 2D gradient noise in about [-1, 1] (16 gradient directions, quintic fade).
[[nodiscard]] inline f32 gradient_noise(f32 x, f32 y, u32 seed) noexcept {
    static constexpr std::array<std::array<f32, 2>, 16> kGrad = [] {
        std::array<std::array<f32, 2>, 16> g{};
        for (u32 i = 0; i < 16u; ++i) {
            const f64 a = (static_cast<f64>(i) + 0.5) * 6.283185307179586 / 16.0;
            // constexpr-friendly cos / sin of 16 fixed angles via a tiny Taylor series
            f64 c = 1.0, s = 0.0, term_c = 1.0, term_s = a;
            for (int k = 1; k < 14; ++k) {
                term_c *= -a * a / static_cast<f64>((2 * k - 1) * (2 * k));
                c += term_c;
                s += term_s;
                term_s *= -a * a / static_cast<f64>((2 * k) * (2 * k + 1));
            }
            g[i] = {static_cast<f32>(c), static_cast<f32>(s)};
        }
        return g;
    }();
    const f32 fx0 = std::floor(x);
    const f32 fy0 = std::floor(y);
    const i32 x0 = static_cast<i32>(fx0);
    const i32 y0 = static_cast<i32>(fy0);
    const f32 dx = x - fx0;
    const f32 dy = y - fy0;
    auto dot_grad = [&](i32 ix, i32 iy, f32 ox, f32 oy) {
        const auto& g = kGrad[hash2(ix, iy, seed) & 15u];
        return g[0] * ox + g[1] * oy;
    };
    const f32 n00 = dot_grad(x0, y0, dx, dy);
    const f32 n10 = dot_grad(x0 + 1, y0, dx - 1.0f, dy);
    const f32 n01 = dot_grad(x0, y0 + 1, dx, dy - 1.0f);
    const f32 n11 = dot_grad(x0 + 1, y0 + 1, dx - 1.0f, dy - 1.0f);
    const f32 u = dx * dx * dx * (dx * (dx * 6.0f - 15.0f) + 10.0f);
    const f32 v = dy * dy * dy * (dy * (dy * 6.0f - 15.0f) + 10.0f);
    const f32 nx0 = n00 + (n10 - n00) * u;
    const f32 nx1 = n01 + (n11 - n01) * u;
    return std::clamp((nx0 + (nx1 - nx0) * v) * 1.4142f, -1.0f, 1.0f);
}

/// fBm normalized to about [-1, 1]; `ridged` 0..1 blends each octave toward 1 - 2|n| crests.
[[nodiscard]] inline f32 fbm(f32 x, f32 y, u32 octaves, f32 persistence, f32 lacunarity, f32 ridged,
                             u32 seed) noexcept {
    f32 sum = 0.0f;
    f32 norm = 0.0f;
    f32 amp = 1.0f;
    f32 freq = 1.0f;
    f32 prev = 1.0f; // ridged multifractal: crests sharpen where the previous octave was high
    for (u32 o = 0; o < octaves; ++o) {
        const f32 n = gradient_noise(x * freq, y * freq, seed + o * 1013u);
        f32 r = 1.0f - std::abs(n);
        r = r * r;
        const f32 ridge = r * prev * 2.0f - 1.0f;
        prev = std::clamp(r * 1.5f, 0.0f, 1.0f);
        sum += amp * (n + (ridge - n) * ridged);
        norm += amp;
        amp *= persistence;
        freq *= lacunarity;
    }
    return norm > 0.0f ? sum / norm : 0.0f;
}

[[nodiscard]] inline f32 saturate(f32 v) noexcept {
    return std::clamp(v, 0.0f, 1.0f);
}

[[nodiscard]] inline f32 smooth01(f32 t) noexcept {
    t = saturate(t);
    return t * t * (3.0f - 2.0f * t);
}

/// 1 inside [lo, hi], soft over `blend` centred on each edge; infinite edges are open.
[[nodiscard]] inline f32 window(f32 v, f32 lo, f32 hi, f32 blend) noexcept {
    const f32 b = std::max(blend, 1e-6f);
    f32 w = 1.0f;
    if (std::isfinite(lo)) w *= smooth01((v - lo) / b + 0.5f);
    if (std::isfinite(hi)) w *= 1.0f - smooth01((v - hi) / b + 0.5f);
    return w;
}

/// Distance ramp of TerrainGenOp (inner_m / outer_m around center); 1 when both are equal.
[[nodiscard]] inline f32 distance_ramp(const TerrainGenOp& op, f32 x, f32 z) noexcept {
    if (op.outer_m == op.inner_m) return 1.0f;
    const f32 d = std::hypot(x - op.center[0], z - op.center[1]);
    return smooth01((d - op.inner_m) / (op.outer_m - op.inner_m));
}

/// Distance to the segment a-b.
[[nodiscard]] inline f32 segment_distance(const std::array<f32, 2>& a, const std::array<f32, 2>& b, f32 x, f32 z) noexcept {
    const f32 bx = b[0] - a[0], bz = b[1] - a[1];
    const f32 len2 = bx * bx + bz * bz;
    const f32 t = len2 > 0.0f ? saturate(((x - a[0]) * bx + (z - a[1]) * bz) / len2) : 0.0f;
    return std::hypot(x - (a[0] + bx * t), z - (a[1] + bz * t));
}

/// Signed distance to a closed polygon (>= 3 points): negative inside (even-odd rule).
[[nodiscard]] inline f32 polygon_signed_distance(const std::vector<std::array<f32, 2>>& pts, f32 x, f32 z) noexcept {
    f32 d = std::numeric_limits<f32>::max();
    bool inside = false;
    for (usize i = 0, j = pts.size() - 1; i < pts.size(); j = i++) {
        const auto& a = pts[i];
        const auto& b = pts[j];
        d = std::min(d, segment_distance(a, b, x, z));
        if ((a[1] > z) != (b[1] > z) && x < (b[0] - a[0]) * (z - a[1]) / (b[1] - a[1]) + a[0]) inside = !inside;
    }
    return inside ? -d : d;
}

/// Runs fn(row) for rows [0, rows) in parallel.
template <class Fn>
void parallel_rows(u32 rows, Fn&& fn) {
    std::vector<u32> idx(rows);
    std::iota(idx.begin(), idx.end(), 0u);
    std::for_each(std::execution::par, idx.begin(), idx.end(), [&](u32 r) { fn(r); });
}

/// Bilinear sample of a width x height grid at fractional sample coordinates (clamped).
[[nodiscard]] inline f32 bilinear(const std::vector<f32>& g, u32 width, u32 height, f32 sx, f32 sz) noexcept {
    sx = std::clamp(sx, 0.0f, static_cast<f32>(width - 1u));
    sz = std::clamp(sz, 0.0f, static_cast<f32>(height - 1u));
    const u32 x0 = std::min(static_cast<u32>(sx), width - 2u);
    const u32 z0 = std::min(static_cast<u32>(sz), height - 2u);
    const f32 u = sx - static_cast<f32>(x0);
    const f32 v = sz - static_cast<f32>(z0);
    const usize i = static_cast<usize>(z0) * width + x0;
    const f32 a = g[i] + (g[i + 1] - g[i]) * u;
    const f32 b = g[i + width] + (g[i + width + 1] - g[i + width]) * u;
    return a + (b - a) * v;
}

/// Hydraulic droplet erosion (terrain_gen_erode.cpp); adds the visits to `flow`.
void erode(TerrainHeightField& field, const TerrainGenOp& op, u32 seed);

} // namespace yr::asset::terrain_gen_detail

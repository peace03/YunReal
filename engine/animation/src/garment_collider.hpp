#pragma once

// Phase I-1b: collision against a deforming triangle mesh (the skinned body, or an inner garment) for
// the sewn garment solver. A vertex grid finds the nearest surface once per frame; between queries
// a contact walks over neighbouring triangles, so one substep costs a handful of point-triangle tests.

#include "yunreal/animation/garment.hpp"

#include <algorithm>
#include <cmath>
#include <execution>
#include <map>
#include <span>
#include <vector>

namespace yr::animation::garment_detail {

inline constexpr u32 kNoContact = ~0u;

/// fn(i) for i in [0, n) on the standard library's thread pool, in blocks. Only for work that writes
/// nothing but slot i: the result does not depend on the thread count.
template <typename Fn>
void parallel_nodes(usize n, Fn&& fn) {
    constexpr usize kBlock = 128;
    std::array<u16, 512> blocks{}; // 65536 nodes, the .garment.json limit; more run in larger blocks
    const usize size = (std::max)(kBlock, (n + blocks.size() - 1) / blocks.size()), count = (n + size - 1) / size;
    for (usize b = 0; b < count; ++b) blocks[b] = static_cast<u16>(b);
    std::for_each(std::execution::par, blocks.begin(), blocks.begin() + static_cast<std::ptrdiff_t>(count), [&](u16 b) {
        for (usize i = b * size; i < (std::min)(n, (b + 1u) * size); ++i) fn(i);
    });
}

struct SurfacePoint {
    Vec3 q{0.0f};      ///< nearest point on the triangle
    Vec3 n{0.0f};      ///< smooth outward normal there
    Vec3 motion{0.0f}; ///< surface motion over the whole frame at q
    bool border = false; ///< on an open edge (hem): no side
};

class SurfaceCollider {
public:
    /// `rest` welds vertices split by UVs / normals; `part` (optional, 0..7) lets a query skip vertices by mask.
    void build(std::span<const Vec3> rest, std::span<const u32> triangles, std::span<const u8> part = {}) {
        std::map<std::array<i32, 3>, u32> ids;
        weld_.resize(rest.size());
        source_.clear();
        part_.clear();
        for (usize i = 0; i < rest.size(); ++i) {
            const Vec3 p = rest[i] * 1e5f;
            const std::array<i32, 3> k{static_cast<i32>(std::lround(p.x)), static_cast<i32>(std::lround(p.y)), static_cast<i32>(std::lround(p.z))};
            const auto [it, fresh] = ids.emplace(k, static_cast<u32>(source_.size()));
            if (fresh) {
                source_.push_back(static_cast<u32>(i));
                part_.push_back(part.empty() ? u8{1} : static_cast<u8>(1u << part[i]));
            }
            weld_[i] = it->second;
        }
        tris_.clear();
        for (usize t = 0; t + 2 < triangles.size(); t += 3) {
            const std::array<u32, 3> f{weld_[triangles[t]], weld_[triangles[t + 1]], weld_[triangles[t + 2]]};
            if (f[0] != f[1] && f[1] != f[2] && f[0] != f[2]) tris_.push_back(f);
        }
        const usize n = source_.size();
        first_.assign(n + 1, 0);
        for (const auto& f : tris_) {
            for (const u32 v : f) ++first_[v + 1];
        }
        for (usize i = 0; i < n; ++i) first_[i + 1] += first_[i];
        incident_.resize(first_[n]);
        std::vector<u32> cursor(first_.begin(), first_.end() - 1);
        for (u32 t = 0; t < tris_.size(); ++t) {
            for (const u32 v : tris_[t]) incident_[cursor[v]++] = t;
        }
        std::map<std::pair<u32, u32>, u32> uses;
        for (const auto& f : tris_) {
            for (u32 e = 0; e < 3; ++e) ++uses[std::minmax(f[e], f[(e + 1) % 3])];
        }
        open_.assign(tris_.size(), 0);
        for (u32 t = 0; t < tris_.size(); ++t) {
            for (u32 e = 0; e < 3; ++e) {
                if (uses[std::minmax(tris_[t][e], tris_[t][(e + 1) % 3])] == 1) open_[t] |= static_cast<u8>(1u << e);
            }
        }
        x0_.clear();
    }

    [[nodiscard]] usize source_count() const noexcept { return source_.size(); }
    [[nodiscard]] u32 source(usize i) const noexcept { return source_[i]; }
    [[nodiscard]] bool empty() const noexcept { return tris_.empty(); }

    /// New end-of-frame pose, one position per welded vertex; the previous one becomes the start.
    void pose(std::span<const Vec3> x, f32 cell) {
        const bool first = x0_.empty();
        if (!first) {
            x0_.swap(x1_);
            n0_.swap(n1_);
        }
        x1_.assign(x.begin(), x.end());
        n1_.assign(x.size(), Vec3(0.0f));
        for (const auto& f : tris_) {
            const Vec3 n = glm::cross(x1_[f[1]] - x1_[f[0]], x1_[f[2]] - x1_[f[0]]);
            for (const u32 v : f) n1_[v] += n;
        }
        for (Vec3& n : n1_) {
            const f32 l = glm::length(n);
            n = l > 1e-14f ? n / l : Vec3(0.0f, 1.0f, 0.0f);
        }
        if (first) {
            x0_ = x1_;
            n0_ = n1_;
        }
        grid(cell);
    }

    /// Nearest triangle to p at the end-of-frame pose within about one grid cell (kNoContact: none).
    [[nodiscard]] u32 find(const Vec3& p, u8 parts) const {
        const Vec3 g = (p - lo_) / cell_;
        if (g.x < 0.0f || g.y < 0.0f || g.z < 0.0f) return kNoContact;
        const u32 cx = static_cast<u32>(g.x), cy = static_cast<u32>(g.y), cz = static_cast<u32>(g.z);
        if (cx >= dim_[0] || cy >= dim_[1] || cz >= dim_[2]) return kNoContact;
        f32 best = cell_ * cell_;
        u32 vertex = kNoContact;
        for (u32 k = cz > 0 ? cz - 1 : 0; k <= (std::min)(cz + 1, dim_[2] - 1); ++k) {
            for (u32 j = cy > 0 ? cy - 1 : 0; j <= (std::min)(cy + 1, dim_[1] - 1); ++j) {
                const u32 row = (k * dim_[1] + j) * dim_[0];
                const u32 from = start_[row + (cx > 0 ? cx - 1 : 0)], to = start_[row + (std::min)(cx + 1, dim_[0] - 1) + 1];
                for (u32 s = from; s < to; ++s) {
                    const u32 v = items_[s];
                    if ((part_[v] & parts) == 0) continue;
                    const Vec3 d = x1_[v] - p;
                    if (const f32 d2 = glm::dot(d, d); d2 < best) best = d2, vertex = v;
                }
            }
        }
        if (vertex == kNoContact || first_[vertex] == first_[vertex + 1]) return kNoContact;
        u32 tri = incident_[first_[vertex]];
        for (int hop = 0; hop < 3; ++hop) {
            const u32 next = walk(p, tri, 1.0f);
            if (next == tri) break;
            tri = next;
        }
        return tri;
    }

    /// Best of `tri` and the triangles around its vertices at frame fraction s.
    [[nodiscard]] u32 walk(const Vec3& p, u32 tri, f32 s) const {
        f32 best = 1e30f;
        u32 out = tri;
        for (const u32 v : tris_[tri]) {
            for (u32 k = first_[v]; k < first_[v + 1]; ++k) {
                const u32 t = incident_[k];
                Vec3 b;
                const Vec3 d = closest(p, t, s, b) - p;
                if (const f32 d2 = glm::dot(d, d); d2 < best) best = d2, out = t;
            }
        }
        return out;
    }

    [[nodiscard]] SurfacePoint at(const Vec3& p, u32 tri, f32 s) const {
        SurfacePoint out;
        Vec3 b;
        out.q = closest(p, tri, s, b);
        const auto& f = tris_[tri];
        Vec3 n(0.0f);
        for (int k = 0; k < 3; ++k) {
            const u32 v = f[static_cast<usize>(k)];
            n += glm::mix(n0_[v], n1_[v], s) * b[k];
            out.motion += (x1_[v] - x0_[v]) * b[k];
        }
        const f32 l = glm::length(n);
        out.n = l > 1e-6f ? n / l : n1_[f[0]];
        if (open_[tri] != 0) { // edge e is opposite barycentric (e + 2) % 3
            for (u32 e = 0; e < 3; ++e) out.border |= ((open_[tri] >> e) & 1u) != 0 && b[static_cast<int>((e + 2) % 3)] <= 1e-5f;
        }
        return out;
    }

private:
    [[nodiscard]] Vec3 vertex(u32 v, f32 s) const { return s >= 1.0f ? x1_[v] : glm::mix(x0_[v], x1_[v], s); }

    /// Ericson, Real-Time Collision Detection 5.1.5: closest point and its barycentrics.
    [[nodiscard]] Vec3 closest(const Vec3& p, u32 tri, f32 s, Vec3& bary) const {
        const auto& f = tris_[tri];
        const Vec3 a = vertex(f[0], s), b = vertex(f[1], s), c = vertex(f[2], s);
        const Vec3 ab = b - a, ac = c - a, ap = p - a;
        const f32 d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
        if (d1 <= 0.0f && d2 <= 0.0f) return bary = Vec3(1.0f, 0.0f, 0.0f), a;
        const Vec3 bp = p - b;
        const f32 d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
        if (d3 >= 0.0f && d4 <= d3) return bary = Vec3(0.0f, 1.0f, 0.0f), b;
        const f32 vc = d1 * d4 - d3 * d2;
        if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
            const f32 v = d1 / (std::max)(d1 - d3, 1e-20f);
            return bary = Vec3(1.0f - v, v, 0.0f), a + ab * v;
        }
        const Vec3 cp = p - c;
        const f32 d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
        if (d6 >= 0.0f && d5 <= d6) return bary = Vec3(0.0f, 0.0f, 1.0f), c;
        const f32 vb = d5 * d2 - d1 * d6;
        if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
            const f32 w = d2 / (std::max)(d2 - d6, 1e-20f);
            return bary = Vec3(1.0f - w, 0.0f, w), a + ac * w;
        }
        const f32 va = d3 * d6 - d5 * d4;
        if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
            const f32 w = (d4 - d3) / (std::max)((d4 - d3) + (d5 - d6), 1e-20f);
            return bary = Vec3(0.0f, 1.0f - w, w), b + (c - b) * w;
        }
        const f32 den = 1.0f / (std::max)(va + vb + vc, 1e-30f);
        bary = Vec3(0.0f, vb * den, vc * den);
        bary.x = 1.0f - bary.y - bary.z;
        return a + ab * bary.y + ac * bary.z;
    }

    void grid(f32 cell) {
        Vec3 hi(-1e30f);
        lo_ = Vec3(1e30f);
        for (const Vec3& p : x1_) {
            lo_ = glm::min(lo_, p);
            hi = glm::max(hi, p);
        }
        lo_ -= Vec3(cell);
        hi += Vec3(cell);
        // A stray pose must not ask for an unbounded grid: coarser cells cover it.
        const Vec3 span = hi - lo_;
        cell_ = (std::max)(cell, (std::max)({span.x, span.y, span.z}) / 128.0f);
        for (int k = 0; k < 3; ++k) dim_[static_cast<usize>(k)] = static_cast<u32>(span[k] / cell_) + 1u;
        start_.assign(static_cast<usize>(dim_[0]) * dim_[1] * dim_[2] + 1u, 0u);
        slot_.resize(x1_.size());
        for (usize i = 0; i < x1_.size(); ++i) {
            const Vec3 g = (x1_[i] - lo_) / cell_;
            slot_[i] = (static_cast<u32>(g.z) * dim_[1] + static_cast<u32>(g.y)) * dim_[0] + static_cast<u32>(g.x);
            ++start_[slot_[i] + 1u];
        }
        for (usize c = 1; c < start_.size(); ++c) start_[c] += start_[c - 1];
        items_.resize(x1_.size());
        fill_.assign(start_.begin(), start_.end() - 1);
        for (u32 i = 0; i < x1_.size(); ++i) items_[fill_[slot_[i]]++] = i;
    }

    std::vector<u32> weld_, source_, first_, incident_, start_, slot_, items_, fill_;
    std::vector<u8> part_, open_;
    std::vector<std::array<u32, 3>> tris_;
    std::vector<Vec3> x0_, x1_, n0_, n1_;
    Vec3 lo_{0.0f};
    f32 cell_ = 0.03f;
    std::array<u32, 3> dim_{1, 1, 1};
};

} // namespace yr::animation::garment_detail

// Stage 2.5 bundle 4: automatic Pivot Painter bake of a foliage mesh (foliage::bake_pivots). Scanned
// and generated trees carry no pivot data, but their parts are separate welded pieces: the trunk,
// each branch tube, each needle or leaf card, each fern frond. Each piece becomes an element that
// rotates around its attachment point (the vertex nearest to the trunk axis) and hangs from the
// nearest larger piece there, so a card follows its branch (shaders/pbr/foliage_wind.slang).
#include "yunreal/render/foliage.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <unordered_map>
#include <utility>

namespace yr::render::foliage {

namespace {

struct UnionFind {
    std::vector<u32> parent;
    explicit UnionFind(usize n) : parent(n) { std::iota(parent.begin(), parent.end(), 0u); }
    u32 find(u32 x) {
        u32 r = x;
        while (parent[r] != r) r = parent[r];
        while (parent[x] != r) x = std::exchange(parent[x], r);
        return r;
    }
    void unite(u32 a, u32 b) {
        a = find(a);
        b = find(b);
        if (a != b) parent[std::max(a, b)] = std::min(a, b); // smallest id is the root: deterministic
    }
};

[[nodiscard]] u64 cell_key(i64 x, i64 y, i64 z) noexcept {
    constexpr i64 kBias = 1 << 20;
    return (static_cast<u64>(x + kBias) & 0x1FFFFFu) | ((static_cast<u64>(y + kBias) & 0x1FFFFFu) << 21u) |
           ((static_cast<u64>(z + kBias) & 0x1FFFFFu) << 42u);
}

struct Island {
    u32 count = 0;
    u32 attach = 0; ///< vertex nearest to the trunk axis (lowest on ties)
    f32 radial = std::numeric_limits<f32>::max();
    f32 ymin = std::numeric_limits<f32>::max();
    f32 ymax = std::numeric_limits<f32>::lowest();
    Vec3 sum{0.0f};
    bool trunk = false;
    u32 element = kNoFoliagePivot;
};

} // namespace

FoliagePivots bake_pivots(std::span<const Vec3> positions, std::span<const u32> indices) {
    FoliagePivots out;
    const usize n = positions.size();
    out.vertex_element.assign(n, kNoFoliagePivot);
    out.trunk_vertices = static_cast<u32>(n);
    if (n == 0u || indices.size() < 3u) return out;
    Vec3 lo(std::numeric_limits<f32>::max());
    Vec3 hi(std::numeric_limits<f32>::lowest());
    for (const Vec3& p : positions) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return out;
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
    }
    const f32 size = std::max({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z, 1e-3f});
    const f32 height = std::max(hi.y, 1e-3f);

    // Weld split vertices (UV / normal seams) by position, then join the welded triangles.
    const f32 weld = size * 1e-5f;
    std::unordered_map<u64, u32> welded;
    welded.reserve(n);
    std::vector<u32> wid(n);
    for (usize i = 0; i < n; ++i) {
        const Vec3 q = (positions[i] - lo) / weld;
        const u64 key = cell_key(std::llround(q.x), std::llround(q.y), std::llround(q.z));
        wid[i] = welded.try_emplace(key, static_cast<u32>(welded.size())).first->second;
    }
    UnionFind uf(welded.size());
    for (usize t = 0; t + 2u < indices.size(); t += 3u) {
        if (indices[t] >= n || indices[t + 1u] >= n || indices[t + 2u] >= n) continue;
        uf.unite(wid[indices[t]], wid[indices[t + 1u]]);
        uf.unite(wid[indices[t]], wid[indices[t + 2u]]);
    }
    // Islands in order of their first vertex.
    std::vector<u32> island_of(n);
    std::unordered_map<u32, u32> island_id;
    std::vector<Island> islands;
    for (usize i = 0; i < n; ++i) {
        const u32 root = uf.find(wid[i]);
        const auto [it, added] = island_id.try_emplace(root, static_cast<u32>(islands.size()));
        if (added) islands.emplace_back();
        island_of[i] = it->second;
        Island& is = islands[it->second];
        const Vec3& p = positions[i];
        const f32 r = std::sqrt(p.x * p.x + p.z * p.z);
        if (r < is.radial || (r == is.radial && p.y < positions[is.attach].y)) {
            is.radial = r;
            is.attach = static_cast<u32>(i);
        }
        is.ymin = std::min(is.ymin, p.y);
        is.ymax = std::max(is.ymax, p.y);
        is.sum += p;
        ++is.count;
    }
    if (islands.size() < 2u) return out; // one piece: nothing to pivot (trunk bend only)

    // Trunk: pieces on the axis that reach the ground or run a long way up it.
    const f32 axis_r = 0.03f * height + 0.05f;
    for (Island& is : islands) {
        is.trunk = is.radial <= axis_r && (is.ymin <= lo.y + 0.05f * height || is.ymax - is.ymin >= 0.3f * height);
    }
    // Elements: every other piece, pivoting at its attachment vertex.
    for (u32 i = 0; i < islands.size(); ++i) {
        Island& is = islands[i];
        if (is.trunk) continue;
        is.element = static_cast<u32>(out.elements.size());
        const Vec3 pivot = positions[is.attach];
        const Vec3 centroid = is.sum / static_cast<f32>(is.count);
        Vec3 axis = centroid - pivot;
        axis = glm::length(axis) > 1e-6f ? glm::normalize(axis) : Vec3(0.0f, 1.0f, 0.0f);
        out.elements.push_back({.pivot = {pivot.x, pivot.y, pivot.z}, .axis = {axis.x, axis.y, axis.z}});
    }
    if (out.elements.empty() || out.elements.size() > kFoliagePivotParentMask) {
        out.elements.clear();
        return out;
    }
    for (usize i = 0; i < n; ++i) {
        const Island& is = islands[island_of[i]];
        if (is.trunk) continue;
        FoliagePivotElement& e = out.elements[is.element];
        const Vec3 d = positions[i] - Vec3(e.pivot[0], e.pivot[1], e.pivot[2]);
        e.extent = std::max(e.extent, glm::length(d));
    }

    // Parents: the nearest point of a larger piece (>= 1.5x extent) or of the trunk around the pivot.
    // Points are the vertices plus samples along the edges of the trunk and of long pieces (a card
    // hangs anywhere along a sparse branch tube, far from its ring vertices).
    const f32 cell = std::max(0.02f * height, size / 512.0f);
    std::vector<Vec3> points(positions.begin(), positions.end());
    std::vector<u32> point_island(island_of);
    const auto long_piece = [&](const Island& is) {
        return is.trunk || out.elements[is.element].extent >= 2.0f * cell;
    };
    for (usize t = 0; t + 2u < indices.size(); t += 3u) {
        if (indices[t] >= n || indices[t + 1u] >= n || indices[t + 2u] >= n) continue;
        const u32 island = island_of[indices[t]];
        if (!long_piece(islands[island])) continue;
        for (u32 e = 0; e < 3u; ++e) {
            const Vec3 a = positions[indices[t + e]];
            const Vec3 b = positions[indices[t + (e + 1u) % 3u]];
            const u32 steps = static_cast<u32>(std::min(std::ceil(glm::length(b - a) / (0.5f * cell)), 256.0f));
            for (u32 k = 1; k < steps; ++k) {
                points.push_back(glm::mix(a, b, static_cast<f32>(k) / static_cast<f32>(steps)));
                point_island.push_back(island);
            }
        }
    }
    std::unordered_map<u64, std::vector<u32>> grid;
    for (usize i = 0; i < points.size(); ++i) {
        const Vec3 q = glm::floor(points[i] / cell);
        grid[cell_key(static_cast<i64>(q.x), static_cast<i64>(q.y), static_cast<i64>(q.z))].push_back(static_cast<u32>(i));
    }
    for (u32 self = 0; self < islands.size(); ++self) {
        const Island& is = islands[self];
        if (is.trunk) continue;
        FoliagePivotElement& e = out.elements[is.element];
        const Vec3 pivot(e.pivot[0], e.pivot[1], e.pivot[2]);
        const Vec3 c = glm::floor(pivot / cell);
        f32 best = 1.5f * cell * (1.5f * cell);
        u32 best_point = kNoFoliagePivot;
        for (i64 dz = -1; dz <= 1; ++dz) {
            for (i64 dy = -1; dy <= 1; ++dy) {
                for (i64 dx = -1; dx <= 1; ++dx) {
                    const auto it = grid.find(cell_key(static_cast<i64>(c.x) + dx, static_cast<i64>(c.y) + dy,
                                                       static_cast<i64>(c.z) + dz));
                    if (it == grid.end()) continue;
                    for (const u32 v : it->second) {
                        const u32 oi = point_island[v];
                        if (oi == self) continue;
                        const Island& other = islands[oi];
                        if (!other.trunk && out.elements[other.element].extent < 1.5f * e.extent) continue;
                        const Vec3 d = points[v] - pivot;
                        const f32 d2 = glm::dot(d, d);
                        if (d2 < best || (d2 == best && v < best_point)) {
                            best = d2;
                            best_point = v;
                        }
                    }
                }
            }
        }
        if (best_point == kNoFoliagePivot) continue;
        const Island& parent = islands[point_island[best_point]];
        if (!parent.trunk) e.parent_flags = (e.parent_flags & ~kFoliagePivotParentMask) | parent.element;
    }
    // Depth (extent grows strictly toward the root: no cycles) and leaf flags.
    for (FoliagePivotElement& e : out.elements) {
        u32 depth = 0;
        for (u32 p = foliage_pivot_parent(e.parent_flags); p != kNoFoliagePivot && depth < 255u;
             p = foliage_pivot_parent(out.elements[p].parent_flags)) {
            ++depth;
        }
        e.parent_flags = (e.parent_flags & kFoliagePivotParentMask) | (depth << 24u);
    }
    // The shaders follow kMaxFoliagePivotDepth elements per vertex: deeper twigs ride rigidly with
    // their ancestor at the last followed depth (a cut chain would leave them behind, detached).
    std::vector<u32> element_of(out.elements.size());
    std::vector<bool> has_child(out.elements.size(), false);
    for (usize i = 0; i < out.elements.size(); ++i) {
        u32 e = static_cast<u32>(i);
        while (foliage_pivot_depth(out.elements[e].parent_flags) >= kMaxFoliagePivotDepth) {
            e = foliage_pivot_parent(out.elements[e].parent_flags);
        }
        element_of[i] = e;
        const u32 p = foliage_pivot_parent(out.elements[i].parent_flags);
        if (e == i && p != kNoFoliagePivot) has_child[p] = true;
    }
    for (usize i = 0; i < out.elements.size(); ++i) {
        if (!has_child[i] && element_of[i] == i) out.elements[i].parent_flags |= kFoliagePivotLeafBit;
    }
    u32 trunk = 0;
    for (usize i = 0; i < n; ++i) {
        const u32 el = islands[island_of[i]].element;
        out.vertex_element[i] = el == kNoFoliagePivot ? el : element_of[el];
        trunk += out.vertex_element[i] == kNoFoliagePivot ? 1u : 0u;
    }
    out.trunk_vertices = trunk;
    return out;
}

} // namespace yr::render::foliage

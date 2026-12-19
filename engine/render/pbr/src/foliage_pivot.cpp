// Stage 2.5 bundle 4: automatic Pivot Painter bake of a foliage mesh (foliage::bake_pivots). Scanned
// and generated trees carry no pivot data, but their parts are separate welded pieces: the trunk,
// each branch tube, each needle or leaf card, each fern frond. Each piece becomes an element that
// rotates around its attachment point and hangs from the larger piece it touches there, so a card
// follows its branch (shaders/pbr/foliage_wind.slang). Item 191: the attachment point is the vertex
// of the piece closest to a larger piece (the leaf's petiole end on its twig), not the vertex closest
// to the trunk axis: a leaf pointing back toward the trunk used to pivot at its tip, so its petiole
// swung free of the twig and the leaf looked detached.
#include "yunreal/render/foliage.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <span>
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
    Vec3 lo{std::numeric_limits<f32>::max()};
    Vec3 hi{std::numeric_limits<f32>::lowest()};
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
        is.lo = glm::min(is.lo, p);
        is.hi = glm::max(is.hi, p);
        is.sum += p;
        ++is.count;
    }
    if (islands.size() < 2u) return out; // one piece: nothing to pivot (trunk bend only)

    // Trunk: pieces on the axis that reach the ground or run a long way up it.
    const f32 axis_r = 0.03f * height + 0.05f;
    for (Island& is : islands) {
        is.trunk = is.radial <= axis_r && (is.ymin <= lo.y + 0.05f * height || is.ymax - is.ymin >= 0.3f * height);
    }
    // Piece size (bounding box diagonal): a piece hangs only from a piece >= 1.5x its size (or the
    // trunk), so parents are strictly larger and the hierarchy has no cycles.
    const auto size_of = [](const Island& is) { return glm::length(is.hi - is.lo); };
    // Elements: every other piece, pivoting at its attachment vertex (below).
    for (Island& is : islands) {
        if (is.trunk) continue;
        is.element = static_cast<u32>(out.elements.size());
        out.elements.emplace_back();
    }
    if (out.elements.empty() || out.elements.size() > kFoliagePivotParentMask) {
        out.elements.clear();
        return out;
    }

    // Contact points: the vertices plus samples along the edges of the trunk and of long pieces (a
    // card hangs anywhere along a sparse branch tube, far from its ring vertices).
    const f32 cell = std::max(0.02f * height, size / 512.0f);
    std::vector<Vec3> points(positions.begin(), positions.end());
    std::vector<u32> point_island(island_of);
    for (usize t = 0; t + 2u < indices.size(); t += 3u) {
        if (indices[t] >= n || indices[t + 1u] >= n || indices[t + 2u] >= n) continue;
        const u32 island = island_of[indices[t]];
        if (!islands[island].trunk && size_of(islands[island]) < 2.0f * cell) continue;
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
    // Size classes (octaves of the piece size, the trunk last): a piece only looks at the classes
    // that can hold a piece >= 1.5x its size, so the thousands of needle and leaf cards around a
    // twig never scan each other (the bake stays well under a second for 40k-card conifers).
    std::vector<f32> piece_size(islands.size());
    f32 smin = std::numeric_limits<f32>::max();
    for (u32 i = 0; i < islands.size(); ++i) {
        piece_size[i] = size_of(islands[i]);
        if (!islands[i].trunk) smin = std::min(smin, std::max(piece_size[i], 1e-6f));
    }
    constexpr u32 kTrunkClass = 31u;
    const auto size_class = [&](u32 island) {
        if (islands[island].trunk) return kTrunkClass;
        const f32 octave = std::floor(std::log2(std::max(piece_size[island], smin) / smin));
        return static_cast<u32>(std::clamp(octave, 0.0f, 30.0f));
    };
    std::vector<std::unordered_map<u64, std::vector<u32>>> grids(kTrunkClass + 1u);
    for (usize i = 0; i < points.size(); ++i) {
        const Vec3 q = glm::floor(points[i] / cell);
        grids[size_class(point_island[i])][cell_key(static_cast<i64>(q.x), static_cast<i64>(q.y), static_cast<i64>(q.z))]
            .push_back(static_cast<u32>(i));
    }
    // Classes whose pieces can be parents of `self` (class c holds sizes [smin 2^c, smin 2^(c+1))).
    const auto parent_classes = [&](u32 self, std::array<u32, kTrunkClass + 1u>& out) {
        u32 count = 0;
        const f32 need = 1.5f * piece_size[self];
        for (u32 c = 0; c < kTrunkClass; ++c) {
            if (!grids[c].empty() && smin * std::exp2(static_cast<f32>(c + 1u)) > need) out[count++] = c;
        }
        if (!grids[kTrunkClass].empty()) out[count++] = kTrunkClass;
        return count;
    };
    // Attachment: the piece's vertex closest to a larger piece (lowest, then first on ties), which
    // becomes the parent; a piece touching nothing larger keeps the vertex nearest to the trunk axis
    // and hangs from the trunk. Per piece, the parent-capable points within 1.5 cells of its bounds
    // are gathered once, then each of its vertices is measured against them.
    struct Attach {
        f32 d2 = std::numeric_limits<f32>::max();
        u32 vertex = kNoFoliagePivot;
        u32 point = kNoFoliagePivot;
    };
    std::vector<Attach> attach(islands.size());
    std::vector<u32> vertex_start(islands.size() + 1u, 0u);
    for (usize i = 0; i < n; ++i) ++vertex_start[island_of[i] + 1u];
    for (usize i = 0; i < islands.size(); ++i) vertex_start[i + 1u] += vertex_start[i];
    std::vector<u32> island_vertices(n);
    {
        std::vector<u32> fill(vertex_start.begin(), vertex_start.end() - 1);
        for (usize i = 0; i < n; ++i) island_vertices[fill[island_of[i]]++] = static_cast<u32>(i);
    }
    // A piece touches its parent within half its own size (at most 1.5 cells); only when nothing
    // larger is that close does the search widen to 1.5 cells around the trunk-axis vertex (the
    // pre-item-191 pivot), so a dense twig cluster never measures every card against every card.
    std::vector<u32> candidates;
    std::array<u32, kTrunkClass + 1u> classes{};
    const auto gather = [&](u32 self, Vec3 lo, Vec3 hi, f32 reach) {
        const u32 class_count = parent_classes(self, classes);
        const Vec3 c0 = glm::floor((lo - reach) / cell);
        const Vec3 c1 = glm::floor((hi + reach) / cell);
        candidates.clear();
        for (u32 k = 0; k < class_count; ++k) {
            const auto& grid = grids[classes[k]];
            for (auto z = static_cast<i64>(c0.z); z <= static_cast<i64>(c1.z); ++z) {
                for (auto y = static_cast<i64>(c0.y); y <= static_cast<i64>(c1.y); ++y) {
                    for (auto x = static_cast<i64>(c0.x); x <= static_cast<i64>(c1.x); ++x) {
                        const auto it = grid.find(cell_key(x, y, z));
                        if (it == grid.end()) continue;
                        for (const u32 v : it->second) {
                            const u32 oi = point_island[v];
                            if (oi == self || (!islands[oi].trunk && piece_size[oi] < 1.5f * piece_size[self])) continue;
                            const Vec3 out_of_box = glm::max(glm::max(lo - points[v], points[v] - hi), Vec3(0.0f));
                            if (glm::dot(out_of_box, out_of_box) <= reach * reach) candidates.push_back(v);
                        }
                    }
                }
            }
        }
    };
    const auto measure = [&](Attach& at, u32 i, f32 reach) {
        const Vec3 p = positions[i];
        f32 best = reach * reach;
        u32 best_point = kNoFoliagePivot;
        for (const u32 v : candidates) {
            const Vec3 d = points[v] - p;
            const f32 d2 = glm::dot(d, d);
            if (d2 < best || (d2 == best && v < best_point)) {
                best = d2;
                best_point = v;
            }
        }
        if (best_point == kNoFoliagePivot) return;
        const bool lower = at.vertex != kNoFoliagePivot && p.y < positions[at.vertex].y;
        if (best < at.d2 || (best == at.d2 && lower)) at = {best, i, best_point};
    };
    for (u32 self = 0; self < islands.size(); ++self) {
        const Island& is = islands[self];
        if (is.trunk) continue;
        Attach& at = attach[self];
        const f32 reach = std::min(1.5f * cell, std::max(0.5f * piece_size[self], 1e-4f));
        gather(self, is.lo, is.hi, reach);
        for (u32 k = vertex_start[self]; k < vertex_start[self + 1u] && !candidates.empty(); ++k) {
            measure(at, island_vertices[k], reach);
        }
        if (at.vertex != kNoFoliagePivot || reach >= 1.5f * cell) continue;
        const Vec3 axis_vertex = positions[is.attach];
        gather(self, axis_vertex, axis_vertex, 1.5f * cell);
        measure(at, is.attach, 1.5f * cell);
    }
    for (u32 self = 0; self < islands.size(); ++self) {
        const Island& is = islands[self];
        if (is.trunk) continue;
        FoliagePivotElement& e = out.elements[is.element];
        const Attach& at = attach[self];
        const Vec3 pivot = positions[at.vertex != kNoFoliagePivot ? at.vertex : is.attach];
        const Vec3 centroid = is.sum / static_cast<f32>(is.count);
        Vec3 axis = centroid - pivot;
        axis = glm::length(axis) > 1e-6f ? glm::normalize(axis) : Vec3(0.0f, 1.0f, 0.0f);
        e.pivot = {pivot.x, pivot.y, pivot.z};
        e.axis = {axis.x, axis.y, axis.z};
        if (at.point == kNoFoliagePivot) continue;
        ++out.contact_pivots;
        out.moved_pivots += glm::length(positions[at.vertex] - positions[is.attach]) > 0.25f * piece_size[self] ? 1u : 0u;
        const Island& parent = islands[point_island[at.point]];
        if (!parent.trunk) e.parent_flags = (e.parent_flags & ~kFoliagePivotParentMask) | parent.element;
    }
    for (usize i = 0; i < n; ++i) {
        const Island& is = islands[island_of[i]];
        if (is.trunk) continue;
        FoliagePivotElement& e = out.elements[is.element];
        const Vec3 d = positions[i] - Vec3(e.pivot[0], e.pivot[1], e.pivot[2]);
        e.extent = std::max(e.extent, glm::length(d));
    }
    // Depth (size grows strictly toward the root: no cycles) and leaf flags.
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
    // Wind bound inputs over the chain the shaders follow (wind_max_displacement).
    for (usize i = 0; i < n; ++i) {
        u32 e = out.vertex_element[i];
        f32 branch = 0.0f;
        for (u32 k = 0; k < kMaxFoliagePivotDepth && e != kNoFoliagePivot; ++k) {
            const FoliagePivotElement& el = out.elements[e];
            const f32 d = glm::length(positions[i] - Vec3(el.pivot[0], el.pivot[1], el.pivot[2]));
            if (foliage_pivot_leaf(el.parent_flags)) {
                out.leaf_reach = std::max(out.leaf_reach, d);
            } else {
                branch += d;
            }
            e = foliage_pivot_parent(el.parent_flags);
        }
        out.branch_reach = std::max(out.branch_reach, branch);
    }
    return out;
}

} // namespace yr::render::foliage

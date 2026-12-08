// Geometry measurements of the mesh lint: edge pairing, ray-probed thickness, overlap depth and
// distance bounds.

#include "mesh_lint_internal.hpp"

#include <algorithm>
#include <cmath>
#include <map>

namespace yr::asset::lint_detail {

u32 bad_edge_count(const PartMesh& part) {
    // (lo, hi) -> {lo->hi uses, hi->lo uses}; a closed 2-manifold uses each direction once.
    std::map<std::pair<u32, u32>, std::pair<u32, u32>> edges;
    for (std::size_t t = 0; t + 2 < part.indices.size(); t += 3) {
        for (int k = 0; k < 3; ++k) {
            const u32 a = part.indices[t + k];
            const u32 b = part.indices[t + (k + 1) % 3];
            auto& uses = edges[{std::min(a, b), std::max(a, b)}];
            (a < b ? uses.first : uses.second) += 1;
        }
    }
    return static_cast<u32>(std::ranges::count_if(edges, [](const auto& e) {
        return e.second.first != 1 || e.second.second != 1;
    }));
}


/// Local thickness under triangle centroids: distance to the opposite surface along the inward
/// normal, weighted by the triangle's area.
std::vector<Probe> thickness_probes(const Manifold& solid, const PartMesh& mesh) {
    const auto& pos = mesh.positions;
    const auto& idx = mesh.indices;
    const std::size_t tris = idx.size() / 3;
    const std::size_t stride = std::max<std::size_t>(1, tris / kMaxThicknessProbes);
    const Aabb box = csg_detail::bounds_of(pos);
    const f64 reach = std::hypot(box.extent(0), box.extent(1), box.extent(2)) + 1.0;
    std::vector<Probe> probes;
    for (std::size_t t = 0; t < tris; t += stride) {
        const auto p = [&](int k) {
            const auto& v = pos[idx[t * 3 + k]];
            return manifold::vec3(v[0], v[1], v[2]);
        };
        const manifold::vec3 a = p(0), b = p(1), c = p(2);
        const manifold::vec3 cr = manifold::la::cross(b - a, c - a);
        const f64 len = manifold::la::length(cr);
        if (len < 1e-14) {
            continue;
        }
        const manifold::vec3 n = cr / len;
        const manifold::vec3 centroid = (a + b + c) / 3.0;
        const manifold::vec3 origin = centroid - n * 1e-6;
        f64 nearest = HUGE_VAL;
        for (const manifold::RayHit& hit : solid.RayCast(origin, origin - n * reach)) {
            const f64 d = hit.distance * reach;
            if (d > 1e-7) {
                nearest = std::min(nearest, d + 1e-6);
            }
        }
        if (std::isfinite(nearest)) {
            probes.push_back({.thickness = nearest, .area = 0.5 * len});
        }
    }
    return probes;
}

/// Smallest probed thickness and the area fraction of probes thinner than `limit`.
std::pair<f64, f64> thinnest(const std::vector<Probe>& probes, f64 limit) {
    f64 minimum = HUGE_VAL, thin = 0.0, total = 0.0;
    for (const Probe& p : probes) {
        minimum = std::min(minimum, p.thickness);
        total += p.area;
        thin += p.thickness < limit ? p.area : 0.0;
    }
    return {minimum, total > 0.0 ? thin / total : 0.0};
}

/// Depth of an overlap solid: the area-weighted 90th percentile of its local thickness. A slab
/// overlap reads its slab thickness (its two large faces dominate the area); a crescent-shaped
/// seat reads its thickest middle instead of the width of its bounding box.
f64 overlap_depth(const Manifold& overlap) {
    const manifold::Box ib = overlap.BoundingBox();
    const manifold::vec3 size = ib.max - ib.min;
    const f64 box_min = std::min({size.x, size.y, size.z});
    const PartMesh mesh = csg_detail::to_part(overlap, {}, {});
    std::vector<Probe> probes = thickness_probes(overlap, mesh);
    if (probes.empty()) {
        return box_min;
    }
    std::ranges::sort(probes, {}, &Probe::thickness);
    f64 total = 0.0;
    for (const Probe& p : probes) total += p.area;
    f64 acc = 0.0;
    for (const Probe& p : probes) {
        acc += p.area;
        if (acc >= 0.9 * total) {
            return std::min(p.thickness, box_min);
        }
    }
    return std::min(probes.back().thickness, box_min);
}

f64 box_distance(const Aabb& a, const Aabb& b) {
    f64 sum = 0.0;
    for (int k = 0; k < 3; ++k) {
        const f64 d = std::max({0.0, a.min[k] - b.max[k], b.min[k] - a.max[k]});
        sum += d * d;
    }
    return std::sqrt(sum);
}

/// Distance between two actual vertices (an upper bound of the surface gap), picked near each
/// other: p's vertex closest to s's box center, then s's vertex closest to that one.
f64 vertex_distance_bound(const PartMesh& p, const PartMesh& s, const Aabb& s_box) {
    const auto nearest = [](const std::vector<std::array<f32, 3>>& pts, const std::array<f64, 3>& q) {
        f64 best = HUGE_VAL;
        std::array<f64, 3> at{};
        for (const auto& v : pts) {
            const f64 d = std::hypot(v[0] - q[0], v[1] - q[1], v[2] - q[2]);
            if (d < best) {
                best = d;
                at = {v[0], v[1], v[2]};
            }
        }
        return std::pair{best, at};
    };
    const std::array<f64, 3> center{(s_box.min[0] + s_box.max[0]) * 0.5, (s_box.min[1] + s_box.max[1]) * 0.5,
                                    (s_box.min[2] + s_box.max[2]) * 0.5};
    const std::array<f64, 3> from = nearest(p.positions, center).second;
    return nearest(s.positions, from).first + 1e-6;
}

} // namespace yr::asset::lint_detail

#pragma once

// Geometry measurements of the mesh lint (mesh_lint_geometry.cpp).

#include "mesh_csg_internal.hpp"

#include <utility>
#include <vector>

namespace yr::asset::lint_detail {

using csg_detail::Aabb;
using manifold::Manifold;

inline constexpr std::size_t kMaxThicknessProbes = 2048;

struct Probe {
    f64 thickness = 0.0;
    f64 area = 0.0;
};

/// Edges not used exactly once in each direction (open or non-manifold edges).
[[nodiscard]] u32 bad_edge_count(const PartMesh& part);

/// Local thickness under triangle centroids: distance to the opposite surface along the inward
/// normal, weighted by the triangle's area (at most kMaxThicknessProbes probes).
[[nodiscard]] std::vector<Probe> thickness_probes(const Manifold& solid, const PartMesh& mesh);

/// Smallest probed thickness and the area fraction of probes thinner than `limit`.
[[nodiscard]] std::pair<f64, f64> thinnest(const std::vector<Probe>& probes, f64 limit);

/// Depth of an overlap solid: the area-weighted 90th percentile of its local thickness, capped by
/// its bounding box's smallest extent.
[[nodiscard]] f64 overlap_depth(const Manifold& overlap);

[[nodiscard]] f64 box_distance(const Aabb& a, const Aabb& b);

/// Distance between two actual vertices near each other: an upper bound of the surface gap.
[[nodiscard]] f64 vertex_distance_bound(const PartMesh& p, const PartMesh& s, const Aabb& s_box);

} // namespace yr::asset::lint_detail

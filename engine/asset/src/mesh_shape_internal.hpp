#pragma once

// Orthographic projection and silhouette rasterization shared by mesh_shape_raster.cpp and
// mesh_shape_diff.cpp.

#include "yunreal/asset/mesh_shape_diff.hpp"

#include <array>
#include <vector>

namespace yr::asset::shape_detail {

/// Mesh triangles in the view plane: u to the right, v up (meters).
struct Projected {
    std::vector<std::array<f64, 2>> points;
    std::vector<u32> indices;
    f64 u_min = 0.0, u_max = 0.0, v_min = 0.0, v_max = 0.0;
    [[nodiscard]] f64 width() const { return u_max - u_min; }
    [[nodiscard]] f64 height() const { return v_max - v_min; }
};

/// Fails when nothing is projected or the bounds collapse to a line.
[[nodiscard]] Result<Projected> project(std::span<const PartMesh> parts, ShapeView view);

/// Clears `mask` and fills the pixels whose centers are covered: pixel x = ox + (u - u_min) * s,
/// pixel y = oy + (v_max - v) * s.
void rasterize(const Projected& p, f64 s, f64 ox, f64 oy, SilhouetteMask& mask);

[[nodiscard]] u64 count(const SilhouetteMask& m);

} // namespace yr::asset::shape_detail

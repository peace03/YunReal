#pragma once

// Solid voxel grid of a closed triangle mesh, its interior distance transform and 26-neighbour
// shortest paths over the solid cells. Shared by humanoid auto rigging (auto_rig*.cpp) and
// geodesic skin binding (skin_binding.cpp).

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <span>
#include <vector>

namespace yr::animation::rig_detail {

struct VoxelGrid {
    std::array<i32, 3> dims{0, 0, 0};
    Vec3 origin{0.0f}; ///< corner of cell (0,0,0); cell centre = origin + (i + 0.5) * h
    f32 h = 0.0f;
    std::vector<u8> solid;      ///< per cell
    std::vector<i32> solid_id;  ///< per cell: index into `cells`, -1 when empty
    std::vector<u32> cells;     ///< solid cell indices
    Vec3 bounds_min{0.0f};
    Vec3 bounds_max{0.0f};

    [[nodiscard]] usize cell_count() const noexcept { return solid.size(); }
    [[nodiscard]] usize index(i32 x, i32 y, i32 z) const noexcept {
        return (static_cast<usize>(z) * static_cast<usize>(dims[1]) + static_cast<usize>(y)) * static_cast<usize>(dims[0]) +
               static_cast<usize>(x);
    }
    [[nodiscard]] std::array<i32, 3> coords(usize cell) const noexcept;
    [[nodiscard]] Vec3 center(usize cell) const noexcept;
    [[nodiscard]] bool inside(i32 x, i32 y, i32 z) const noexcept {
        return x >= 0 && y >= 0 && z >= 0 && x < dims[0] && y < dims[1] && z < dims[2];
    }
    /// Cell containing p (clamped into the grid).
    [[nodiscard]] std::array<i32, 3> cell_of(const Vec3& p) const noexcept;
    /// Solid id of the cell containing p, -1 when outside or empty.
    [[nodiscard]] i32 solid_at(const Vec3& p) const noexcept;
};

/// Validates the mesh (finite positions, index range, sizes) and voxelizes it: interior by ray
/// parity along the three axes (majority vote), plus every cell the surface passes through, then
/// keeps the largest 26-connected solid component. `resolution` cells span the largest extent.
[[nodiscard]] Result<VoxelGrid> voxelize(std::span<const Vec3> positions, std::span<const u32> indices, u32 resolution);

/// Distance (world units) from each solid cell centre to the nearest empty cell centre; 0 for
/// empty cells. Exact Euclidean distance transform (separable lower-envelope passes).
[[nodiscard]] std::vector<f32> interior_distance(const VoxelGrid& grid);

/// 26-neighbour Dijkstra over the solid cells (indexed by solid id). `seeds` carry their start
/// distance; `node_cost` (per solid id, optional) scales each edge by the mean cost of its ends.
/// `pred` (optional) receives the predecessor solid id (-1 for seeds / unreached).
struct DijkstraSeed {
    i32 id = -1;
    f32 distance = 0.0f;
};
void shortest_paths(const VoxelGrid& grid, std::span<const DijkstraSeed> seeds, std::span<const f32> node_cost,
                    std::vector<f32>& dist, std::vector<i32>* pred = nullptr);

} // namespace yr::animation::rig_detail

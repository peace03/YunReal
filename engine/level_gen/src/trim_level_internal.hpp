#pragma once

// Phase H-d: wall sides of a modular layout, shared by the trim mesh and the decal placement.

#include "yunreal/level_gen/types.hpp"

#include <vector>

namespace yr::level_gen::trim_detail {

/// One face of one cell-wide wall, seen from the cell it borders.
struct WallSide {
    std::array<f32, 3> corner{};  ///< floor level, left end (at the grid line), on the wall surface
    std::array<f32, 3> right{};   ///< along the wall; cross(right, +Y) = normal
    std::array<f32, 3> normal{};  ///< toward the viewer
    f32 left_ext_m = 0.0f;        ///< surface past the left / right grid line (outer corners)
    f32 right_ext_m = 0.0f;
    bool interior = false;        ///< a room lies on this side
    bool has_door = false;
    f32 door_half_width_m = 0.0f; ///< visible opening (between the jamb boxes)
    f32 door_height_m = 0.0f;
};

[[nodiscard]] std::vector<WallSide> collect_wall_sides(const LevelLayout& layout);

} // namespace yr::level_gen::trim_detail

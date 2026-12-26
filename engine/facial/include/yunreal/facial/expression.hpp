#pragma once

// Phase J-3b: what the skin shading needs from an expression: how much each wrinkle region folds, and where the
// morphed face is compressed or stretched.

#include "yunreal/core/types.hpp"

#include <array>
#include <span>
#include <vector>

namespace yr::facial {

/// Fold weights 0 .. 1 per half of the face: forehead, glabella, eye corner, nasolabial.
struct WrinkleWeights {
    std::array<f32, 4> left{}, right{};
};
/// From the 52 ARKit weights.
[[nodiscard]] WrinkleWeights wrinkle_weights(std::span<const f32> arkit);

/// Edges between the vertices a face morph moves, for the strain of the surface.
struct FaceStrain {
    struct Edge {
        u32 a = 0, b = 0; ///< into the union vertices
        Vec3 rest{0.0f};
        f32 length = 0.0f;
    };
    std::vector<Edge> edges;
    std::vector<f32> weight; ///< per union vertex: 1 / its edges
};
[[nodiscard]] FaceStrain build_face_strain(std::span<const Vec3> positions, std::span<const u32> indices, std::span<const u32> union_vertices);

/// Per union vertex: x = mean shortening, y = mean lengthening of its edges (0.1 = 10 %).
void face_tension(const FaceStrain& strain, std::span<const Vec3> deltas, std::span<Vec2> out);

} // namespace yr::facial

#pragma once

// Item 195: Asset Conditioner geometry helpers (flattening, V-HACD hulls, capsule fit).

#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <vector>

namespace yr::asset::conditioner_detail {

using V3 = std::array<f32, 3>;

/// The model flattened to raw (source unit) positions: every instance's world transform applied.
struct Flat {
    std::vector<f32> xyz;
    std::vector<u32> tris;
    V3 lo{1e30f, 1e30f, 1e30f};
    V3 hi{-1e30f, -1e30f, -1e30f};
};

struct Hull {
    std::vector<std::array<f32, 3>> points;
    std::vector<u32> indices;
    f64 volume = 0.0;
};

/// Capsule along the longest AABB axis that encloses every point (raw units).
struct CapsuleFit {
    u32 axis = 1;
    f32 radius = 0.0f;
    f32 half_cyl = 0.0f;
};

[[nodiscard]] Flat flatten(const SceneAsset& scene);
/// V-HACD 4.1 (synchronous, deterministic); hulls with fewer than 4 points are dropped.
[[nodiscard]] std::vector<Hull> decompose(const Flat& f, u32 max_hulls, u32 max_vertices, u32 resolution);
[[nodiscard]] CapsuleFit fit_capsule(const Flat& f, const V3& c);

} // namespace yr::asset::conditioner_detail

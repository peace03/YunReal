#pragma once

// Conversions between yr::asset::PartMesh and manifold::Manifold, shared by the recipe evaluator
// and the lint. Only yr_asset sources include manifold.

#include "yunreal/asset/mesh_lint.hpp"

#include <manifold/manifold.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <span>
#include <string>
#include <vector>

namespace yr::asset::csg_detail {

[[nodiscard]] inline manifold::Manifold to_manifold(const PartMesh& part) {
    manifold::MeshGL mesh;
    mesh.numProp = 3;
    mesh.vertProperties.reserve(part.positions.size() * 3);
    for (const auto& p : part.positions) {
        mesh.vertProperties.insert(mesh.vertProperties.end(), p.begin(), p.end());
    }
    mesh.triVerts.assign(part.indices.begin(), part.indices.end());
    return manifold::Manifold(mesh);
}

[[nodiscard]] inline PartMesh to_part(const manifold::Manifold& solid, std::string name,
                                      std::string material) {
    const manifold::MeshGL mesh = solid.GetMeshGL();
    PartMesh part{.name = std::move(name), .material = std::move(material)};
    const std::size_t stride = mesh.numProp;
    const std::size_t count = stride == 0 ? 0 : mesh.vertProperties.size() / stride;
    part.positions.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        part.positions.push_back({mesh.vertProperties[i * stride], mesh.vertProperties[i * stride + 1],
                                  mesh.vertProperties[i * stride + 2]});
    }
    part.indices.assign(mesh.triVerts.begin(), mesh.triVerts.end());
    return part;
}

[[nodiscard]] inline const char* status_name(manifold::Manifold::Error error) {
    using E = manifold::Manifold::Error;
    switch (error) {
    case E::NoError: return "no error";
    case E::NonFiniteVertex: return "non-finite vertex";
    case E::NotManifold: return "not manifold";
    case E::VertexOutOfBounds: return "vertex index out of bounds";
    case E::ResultTooLarge: return "result too large";
    case E::InvalidConstruction: return "invalid construction";
    default: return "invalid mesh";
    }
}

[[nodiscard]] inline f64 elapsed_ms(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - start).count();
}

struct Aabb {
    std::array<f64, 3> min{HUGE_VAL, HUGE_VAL, HUGE_VAL};
    std::array<f64, 3> max{-HUGE_VAL, -HUGE_VAL, -HUGE_VAL};

    [[nodiscard]] bool valid() const { return min[0] <= max[0]; }
    [[nodiscard]] f64 extent(int axis) const { return max[axis] - min[axis]; }
    [[nodiscard]] bool overlaps(const Aabb& o, f64 pad) const {
        for (int a = 0; a < 3; ++a) {
            if (min[a] > o.max[a] + pad || o.min[a] > max[a] + pad) {
                return false;
            }
        }
        return true;
    }
    /// Footprint overlap on the ground plane (X and Z), strictly positive area.
    [[nodiscard]] bool overlaps_xz(const Aabb& o) const {
        return min[0] < o.max[0] && o.min[0] < max[0] && min[2] < o.max[2] && o.min[2] < max[2];
    }
};

[[nodiscard]] inline Aabb bounds_of(std::span<const std::array<f32, 3>> positions) {
    Aabb box;
    for (const auto& p : positions) {
        for (int a = 0; a < 3; ++a) {
            box.min[a] = std::min(box.min[a], static_cast<f64>(p[a]));
            box.max[a] = std::max(box.max[a], static_cast<f64>(p[a]));
        }
    }
    return box;
}

} // namespace yr::asset::csg_detail

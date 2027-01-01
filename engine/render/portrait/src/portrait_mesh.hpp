#pragma once

#include "portrait_package.hpp"

#include <array>
#include <unordered_map>

namespace yr::render::portrait {

using Quad = std::array<u32, 4>;
/// (low vertex << 32 | high vertex) -> semi-sharp crease weight.
using CreaseMap = std::unordered_map<u64, f64>;

[[nodiscard]] constexpr u64 edge_key(u32 a, u32 b) noexcept {
    return a < b ? (u64{a} << 32) | b : (u64{b} << 32) | a;
}

/// One Catmull-Clark step with semi-sharp creases. The new vertex order is fixed: old vertices, one
/// per edge (order of first use), one per face. Every table of the package is indexed by that order.
class SubdivisionLevel {
public:
    SubdivisionLevel(u32 vertices, std::vector<Quad> quads, const CreaseMap& creases);

    /// Carries a per-vertex attribute (`dims` values per vertex) to the finer mesh.
    [[nodiscard]] std::vector<f64> carry(const std::vector<f64>& values, u32 dims) const;
    [[nodiscard]] const std::vector<Quad>& fine_quads() const noexcept { return fine_quads_; }
    [[nodiscard]] const CreaseMap& fine_creases() const noexcept { return fine_creases_; }
    [[nodiscard]] u32 fine_vertices() const noexcept { return fine_vertices_; }

private:
    struct Edge {
        u32 a = 0, b = 0, face0 = 0;
        i32 face1 = -1;
        f64 sharpness = 0.0;
    };
    u32 vertices_ = 0;
    u32 fine_vertices_ = 0;
    std::vector<Quad> quads_;
    std::vector<Edge> edges_;
    std::vector<Quad> fine_quads_;
    CreaseMap fine_creases_;
};

/// CPU data of the head: skin surface, two eye balls and the finer eyelid patch.
struct PortraitMesh {
    u32 skin_vertices = 0;  ///< vertices with their own UV
    u32 vertices = 0;       ///< skin + eye balls
    u32 patch_vertices = 0; ///< eyelid patch, stored after `vertices`
    u32 patch_coarse = 0;
    u32 skin_triangles = 0;
    u32 eye_triangles = 0;
    u32 patch_triangles = 0;
    std::vector<f32> positions;     ///< xyz per vertex (rest pose, metres)
    std::vector<f32> uvs;           ///< uv per vertex; -1 on the eye balls
    std::vector<u32> welded;        ///< first vertex at the same place (UV seams have copies)
    std::vector<u32> triangles;     ///< skin, eye balls
    std::vector<u32> patch_corner_ids; ///< triangles of the patch
    std::vector<u32> proxy;         ///< coarser triangle list for shadows and rays (skin, eye balls)
    std::vector<u16> zones;         ///< 8 steps of `zone_range` per vertex: melanin, blood, oxygen, translucency, 4 oil values
    std::array<f32, 16> zone_range{}; ///< lowest, then highest value of the eight
    std::vector<u32> rest_normals;  ///< octahedral snorm16 pair, welded id
    std::vector<u32> adjacency;     ///< per welded vertex: offset table, then triangle numbers
    std::vector<f32> neck_fade;     ///< 0 at the open neck edge, 1 at 48 mm
    std::vector<u32> patch_corners; ///< uvec4 per patch vertex: coarse triangle, barycentrics, ...
    std::vector<u32> patch_coarse_corners;
    std::vector<u32> patch_nodes;
    std::vector<u32> patch_cover_bits;
    std::array<Vec3, 2> eye_centres{};
    std::vector<f32> mouth_shift; ///< xyz per skin vertex at mouth_open = 1; empty without "mouth_open_shift"
};

[[nodiscard]] Result<PortraitMesh> build_portrait_mesh(const PortraitPackage& package);

/// UV seam table (rg32f, size x size): (-1, .) inside an island, (-2, .) empty, otherwise the UV of the
/// matching texel on the other side of the nearest seam.
[[nodiscard]] std::vector<f32> build_seam_map(const PortraitMesh& mesh, u32 size, f64 reach = 16.0);

/// Ray tree over the proxy triangles: 64-byte nodes that hold both child boxes, breadth-first, so the
/// GPU refits it level by level (bvh_refit.slang).
struct PortraitBvh {
    std::vector<f32> nodes;     ///< 16 floats per node: 2 x (min.xyz, child or first; max.xyz, leaf count)
    std::vector<u32> corners; ///< 3 vertex numbers per triangle, in the order of the leaves
    std::vector<u32> levels;    ///< first node of every level, then the node count
};
[[nodiscard]] PortraitBvh build_portrait_bvh(const std::vector<f32>& positions, const std::vector<u32>& triangles);

} // namespace yr::render::portrait

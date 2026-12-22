#pragma once

// Item 221 (Phase F2-a): sparse morph targets of one mesh (bind space) and the per-frame
// accumulation sum_i w_i * delta_i over the union of touched vertices. The accumulated deltas are
// bind-space; to drive a GPU-skinned mesh they are rotated by each vertex's blended LBS linear part
// (skin_morph_offsets), which equals morphing before skinning exactly.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/facial/arkit.hpp"

#include <array>
#include <span>
#include <string>
#include <vector>

namespace yr::facial {

struct BlendshapeTarget {
    std::string name;
    std::vector<u32> vertices;   ///< mesh vertex indices (sorted, unique)
    std::vector<Vec3> deltas;    ///< bind-space position deltas at weight 1
    std::vector<u32> local;      ///< index of each vertex in BlendshapeSet::union_vertices (finalize)
    // Item 225: paired normal deltas (build_blendshape_normals). They reach one triangle ring past
    // `vertices`, so they have their own sparse index list.
    std::vector<u32> normal_vertices;
    std::vector<Vec3> normal_deltas;  ///< normal(morphed at weight 1) - normal(base), unit normals
    std::vector<u32> normal_local;
};

/// ARKit-ordered target set (kArkitCount entries; a target may be empty, e.g. tongueOut on a mesh
/// without a tongue).
struct BlendshapeSet {
    u32 vertex_count = 0;                 ///< vertices of the mesh the targets belong to
    std::vector<BlendshapeTarget> targets;
    std::vector<u32> union_vertices;      ///< every vertex touched by any target (sorted)
};

/// Checks sizes / indices / finiteness and builds union_vertices + local indices.
[[nodiscard]] Result<void> finalize_blendshapes(BlendshapeSet& set);

/// out[k] = sum_i weights[i] * delta_i(union_vertices[k]); weights below `epsilon` are skipped.
/// out.size() must be union_vertices.size(). Returns the number of targets applied.
u32 accumulate_blendshapes(const BlendshapeSet& set, std::span<const f32> weights, std::span<Vec3> out, f32 epsilon = 1e-4f);

/// Bind-space deltas of union vertices -> skinned (palette space) offsets: out[k] =
/// (sum_j w_j * palette[j_j]) * delta[k] with w = 0 for the rest. Same space as the skinned vertex.
void skin_morph_offsets(std::span<const u32> union_vertices, std::span<const Vec3> deltas,
                        std::span<const std::array<u32, 4>> joints, std::span<const Vec4> weights,
                        std::span<const Mat4> palette, std::span<Vec4> out);

/// Item 225: vertex normals of the triangle mesh (area weighted), shared by the vertices
/// at one position (split vertices get the same normal). Vertices without area keep `fallback`.
[[nodiscard]] std::vector<Vec3> smooth_mesh_normals(std::span<const Vec3> positions, std::span<const u32> indices,
                                                    std::span<const Vec3> fallback);

/// Item 225: fills normal_vertices / normal_deltas of every target from the mesh morphed by that
/// target alone, and extends union_vertices to cover them (deltas under `min_delta` are dropped).
[[nodiscard]] Result<void> build_blendshape_normals(BlendshapeSet& set, std::span<const Vec3> positions,
                                                    std::span<const Vec3> normals, std::span<const u32> indices,
                                                    f32 min_delta = 1e-3f);

/// out[k] = normalize(normals[v_k] + sum_i weights[i] * normal_delta_i(v_k)) (bind space, exact at
/// weight 1 of a single target). Returns the largest turn against the rest normal in radians.
f32 accumulate_blendshape_normals(const BlendshapeSet& set, std::span<const f32> weights, std::span<const Vec3> normals,
                                  std::span<Vec3> out, f32 epsilon = 1e-4f);

/// Item 225: displacement basis Bx of a node lattice that carries the surface (soft tissue): a node
/// moves by the embedding-weighted mean of the morph deltas of the surface vertices it influences,
/// so the lattice rest shape X = X0 + Bx * w follows the expression.
struct NodeBasis {
    u32 nodes = 0;
    std::vector<Vec3> b;  ///< [target * nodes + node]
};
[[nodiscard]] NodeBasis build_node_basis(const BlendshapeSet& set, u32 nodes, std::span<const u32> embed_vertex,
                                         std::span<const std::array<u32, 16>> embed_nodes,
                                         std::span<const std::array<f32, 16>> embed_weights);
void accumulate_node_basis(const NodeBasis& basis, std::span<const f32> weights, std::span<Vec3> out, f32 epsilon = 1e-4f);

/// Dense reference (tests): positions + sum_i w_i delta_i for every vertex.
[[nodiscard]] std::vector<Vec3> apply_blendshapes_dense(const BlendshapeSet& set, std::span<const Vec3> base, std::span<const f32> weights);

} // namespace yr::facial

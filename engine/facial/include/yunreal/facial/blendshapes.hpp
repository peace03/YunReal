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

/// Dense reference (tests): positions + sum_i w_i delta_i for every vertex.
[[nodiscard]] std::vector<Vec3> apply_blendshapes_dense(const BlendshapeSet& set, std::span<const Vec3> base, std::span<const f32> weights);

} // namespace yr::facial

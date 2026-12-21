#include "yunreal/voxel/voxel_collider.hpp"

#include <meshoptimizer.h>

namespace yr::voxel {

ColliderMesh collider_mesh(const VoxelMesh& mesh, f32 max_error_m) {
    ColliderMesh out;
    const usize nv = mesh.vertices.size();
    if (nv == 0u || mesh.indices.size() < 3u) return out;
    std::vector<u32> indices = mesh.indices;
    if (max_error_m > 0.0f) {
        const f32* pos = mesh.vertices.front().position.data();
        constexpr usize kStride = sizeof(VoxelVertex);
        const f32 scale = meshopt_simplifyScale(pos, nv, kStride);
        std::vector<u32> simplified(indices.size());
        f32 error = 0.0f;
        const usize n = meshopt_simplify(simplified.data(), indices.data(), indices.size(), pos, nv, kStride, 0u,
                                         scale > 0.0f ? max_error_m / scale : 0.0f, meshopt_SimplifyLockBorder, &error);
        simplified.resize(n);
        if (n >= 3u) indices = std::move(simplified);
    }
    // Compact to the referenced vertices.
    std::vector<u32> remap(nv, ~0u);
    out.indices.reserve(indices.size());
    for (const u32 i : indices) {
        if (remap[i] == ~0u) {
            remap[i] = static_cast<u32>(out.positions.size());
            out.positions.push_back(mesh.vertices[i].position);
        }
        out.indices.push_back(remap[i]);
    }
    return out;
}

} // namespace yr::voxel

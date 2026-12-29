#include "yunreal/asset/mesh_lod.hpp"

#include <algorithm>
#include <meshoptimizer.h>

namespace yr::asset {

MeshLods generate_mesh_lods(const MeshAsset& mesh, const MeshLodDesc& desc) {
    if (!mesh.lods.parts.empty()) {
        return mesh.lods;
    }
    MeshLods out;
    if (mesh.vertices.empty() || mesh.indices.size() / 3 < desc.min_triangles) {
        return out;
    }
    if (std::ranges::any_of(mesh.indices, [&](u32 i) { return i >= mesh.vertices.size(); })) {
        return out;
    }
    std::vector<LodRange> ranges;
    for (const SubMesh& sub : mesh.submeshes) {
        ranges.push_back({.first_index = sub.first_index, .index_count = sub.index_count});
    }
    if (ranges.empty()) {
        ranges.push_back({.first_index = 0, .index_count = static_cast<u32>(mesh.indices.size())});
    }
    // Separately simplified primitives share edges: lock borders so no cracks open between them.
    const unsigned int options = ranges.size() > 1 ? meshopt_SimplifyLockBorder : 0u;
    const u32 base = static_cast<u32>(mesh.indices.size());
    std::vector<u32> simplified;
    bool reduced = false;

    for (const LodRange& source : ranges) {
        LodRanges levels{source, source, source};
        const bool valid = source.index_count % 3 == 0 && source.first_index <= base &&
                           source.index_count <= base - source.first_index;
        for (u32 level = 1; valid && level < kMeshLodCount; ++level) {
            levels[level] = levels[level - 1];
            const usize target =
                static_cast<usize>(static_cast<f32>(source.index_count / 3) * desc.target_ratio[level - 1]) * 3u;
            if (target < 3u) {
                continue;
            }
            simplified.resize(source.index_count);
            const usize count = meshopt_simplify(
                simplified.data(), mesh.indices.data() + source.first_index, source.index_count,
                mesh.vertices.front().position.data(), mesh.vertices.size(), sizeof(Vertex), target,
                desc.target_error[level - 1], options, nullptr);
            if (count == 0 || count * 10u > static_cast<usize>(levels[level - 1].index_count) * 9u) {
                continue;
            }
            simplified.resize(count);
            meshopt_optimizeVertexCache(simplified.data(), simplified.data(), count, mesh.vertices.size());
            levels[level] = {.first_index = base + static_cast<u32>(out.indices.size()),
                             .index_count = static_cast<u32>(count)};
            out.indices.insert(out.indices.end(), simplified.begin(), simplified.end());
            reduced = true;
        }
        out.parts.push_back(levels);
    }
    if (!reduced) {
        out = {};
    }
    return out;
}

std::vector<u32> simplify_indices(const MeshAsset& mesh, u32 max_triangles) {
    const usize target = usize{max_triangles} * 3u;
    const usize count = mesh.indices.size() / 3u * 3u;
    if (count <= target || mesh.vertices.empty() ||
        std::ranges::any_of(mesh.indices, [&](u32 i) { return i >= mesh.vertices.size(); })) {
        return mesh.indices;
    }
    const f32* positions = mesh.vertices.front().position.data();
    std::vector<u32> out(count);
    out.resize(meshopt_simplify(out.data(), mesh.indices.data(), count, positions, mesh.vertices.size(), sizeof(Vertex),
                                target, 0.05f, 0u, nullptr));
    if (out.size() > target + target / 4u) {
        std::vector<u32> sloppy(count);
        sloppy.resize(meshopt_simplifySloppy(sloppy.data(), mesh.indices.data(), count, positions, mesh.vertices.size(),
                                             sizeof(Vertex), target, 1.0f, nullptr));
        if (!sloppy.empty()) out = std::move(sloppy);
    }
    return out;
}

} // namespace yr::asset

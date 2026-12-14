// UV tangent generation shared by the glTF loader (primitives without TANGENT), the asset importer
// and the generated-asset bridge.

#include "yunreal/asset/mesh_loader.hpp"

#include <meshoptimizer.h>

#include <algorithm>
#include <vector>

namespace yr::asset {

void generate_uv_tangents(MeshAsset& mesh, std::span<const u32> submeshes) {
    const usize index_count = mesh.indices.size();
    if (mesh.vertices.empty() || index_count < 3) {
        return;
    }
    // Index ranges to fill: every index, or the listed submeshes.
    std::vector<std::pair<usize, usize>> ranges;
    if (submeshes.empty()) {
        ranges.emplace_back(0u, index_count - index_count % 3u);
    } else {
        for (const u32 s : submeshes) {
            if (s < mesh.submeshes.size()) {
                const SubMesh& sub = mesh.submeshes[s];
                const usize first = std::min<usize>(sub.first_index, index_count);
                const usize count = std::min<usize>(sub.index_count, index_count - first);
                ranges.emplace_back(first, count - count % 3u);
            }
        }
    }
    // glTF texture V runs down the image while normal-map +Y points up it: handing meshoptimizer
    // flipped V gives B = cross(N, T) * w along -dP/dV, the convention of mesh_surface.cpp.
    std::vector<std::array<f32, 2>> uvs;
    uvs.reserve(mesh.vertices.size());
    for (const Vertex& v : mesh.vertices) {
        uvs.push_back({v.uv0[0], 1.0f - v.uv0[1]});
    }
    std::vector<std::array<f32, 4>> corners(index_count);
    std::vector<u8> filled(index_count, 0u);
    for (const auto& [first, count] : ranges) {
        if (count == 0) {
            continue;
        }
        meshopt_generateTangents(corners[first].data(), mesh.indices.data() + first, count,
                                 mesh.vertices.front().position.data(), mesh.vertices.size(), sizeof(Vertex),
                                 mesh.vertices.front().normal.data(), sizeof(Vertex), uvs.front().data(),
                                 sizeof(uvs.front()), 0);
        std::fill_n(filled.begin() + static_cast<std::ptrdiff_t>(first), count, u8{1});
    }
    // Deindex with the new tangents, then reindex: equal corners merge back, mirrored seams split.
    const bool has_colors = mesh.colors.size() == mesh.vertices.size();
    std::vector<Vertex> split(index_count);
    std::vector<u32> split_colors(has_colors ? index_count : 0u);
    for (usize i = 0; i < index_count; ++i) {
        split[i] = mesh.vertices[mesh.indices[i]];
        if (filled[i] != 0u) {
            split[i].tangent = corners[i];
        }
        if (has_colors) {
            split_colors[i] = mesh.colors[mesh.indices[i]];
        }
    }
    std::vector<meshopt_Stream> streams = {{split.data(), sizeof(Vertex), sizeof(Vertex)}};
    if (has_colors) {
        streams.push_back({split_colors.data(), sizeof(u32), sizeof(u32)});
    }
    std::vector<unsigned int> remap(index_count);
    const usize count = meshopt_generateVertexRemapMulti(remap.data(), nullptr, index_count, index_count,
                                                         streams.data(), streams.size());
    mesh.vertices.resize(count);
    meshopt_remapVertexBuffer(mesh.vertices.data(), split.data(), index_count, sizeof(Vertex), remap.data());
    if (has_colors) {
        mesh.colors.resize(count);
        meshopt_remapVertexBuffer(mesh.colors.data(), split_colors.data(), index_count, sizeof(u32), remap.data());
    }
    mesh.indices.assign(remap.begin(), remap.end());
}

} // namespace yr::asset

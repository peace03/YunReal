// Geometry stage of the generated-asset bridge: merge, normals / tangents, meshoptimizer
// decimation and manifold statistics.

#include "generated_asset_internal.hpp"

#include "yunreal/asset/mesh_lint.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <meshoptimizer.h>

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace yr::asset::generated_detail {

namespace {

[[nodiscard]] glm::vec3 vec(const std::array<f32, 3>& a) noexcept { return {a[0], a[1], a[2]}; }

[[nodiscard]] glm::vec3 unit_or(const glm::vec3& v, const glm::vec3& fallback) noexcept {
    const f32 length = glm::length(v);
    return length > 1e-20f && std::isfinite(length) ? v / length : fallback;
}

} // namespace

Result<MeshAsset> merge_instances(const SceneAsset& scene, i32& material_index, bool& has_colors) {
    MeshAsset out;
    bool first = true;
    material_index = -1;
    has_colors = false;
    for (const MeshInstance& instance : scene.instances) {
        if (instance.mesh_index >= scene.meshes.size()) {
            continue;
        }
        const MeshAsset& mesh = scene.meshes[instance.mesh_index];
        for (const SubMesh& sub : mesh.submeshes) {
            if (!first && sub.material_index != material_index) {
                return make_error(ErrorCode::UnsupportedFeature,
                                  "The .glb uses several materials; a .yun.mat.json override binds one. "
                                  "Bake the model to a single material first.");
            }
            material_index = sub.material_index;
            first = false;
        }
        has_colors = has_colors || !mesh.colors.empty();
        const glm::mat4 world = glm::make_mat4(instance.world.data());
        const glm::mat3 linear(world);
        const f32 det = glm::determinant(linear);
        if (!std::isfinite(det) || std::abs(det) < 1e-20f) {
            return make_error(ErrorCode::InvalidArgument, "A node transform is singular.");
        }
        const glm::mat3 normal_matrix = glm::transpose(glm::inverse(linear));
        if (out.indices.size() + mesh.indices.size() > kMaxGeneratedTriangles * 3ull) {
            return make_error(ErrorCode::InvalidArgument, "The merged mesh is too large.");
        }
        const u32 base = static_cast<u32>(out.vertices.size());
        for (Vertex v : mesh.vertices) {
            const glm::vec3 p = glm::vec3(world * glm::vec4(vec(v.position), 1.0f));
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
                return make_error(ErrorCode::InvalidArgument, "The mesh has non-finite positions.");
            }
            const glm::vec3 n = unit_or(normal_matrix * vec(v.normal), {0.0f, 1.0f, 0.0f});
            const glm::vec3 t = unit_or(linear * glm::vec3(v.tangent[0], v.tangent[1], v.tangent[2]),
                                        {1.0f, 0.0f, 0.0f});
            v.position = {p.x, p.y, p.z};
            v.normal = {n.x, n.y, n.z};
            const f32 sign = v.tangent[3] < 0.0f ? -1.0f : 1.0f;
            v.tangent = {t.x, t.y, t.z, det < 0.0f ? -sign : sign};
            out.vertices.push_back(v);
        }
        for (usize i = 0; i + 2 < mesh.indices.size(); i += 3) {
            u32 b = base + mesh.indices[i + 1];
            u32 c = base + mesh.indices[i + 2];
            if (det < 0.0f) {
                std::swap(b, c);
            }
            out.indices.insert(out.indices.end(), {base + mesh.indices[i], b, c});
        }
    }
    if (out.indices.empty()) {
        return make_error(ErrorCode::InvalidArgument, "The .glb has no triangles.");
    }
    return out;
}

bool normals_valid(const MeshAsset& mesh) noexcept {
    return std::ranges::all_of(mesh.vertices, [](const Vertex& v) {
        const f32 length = glm::length(vec(v.normal));
        return std::isfinite(length) && std::abs(length - 1.0f) < 0.01f;
    });
}

void generate_normals(MeshAsset& mesh) {
    std::vector<unsigned int> remap(mesh.vertices.size());
    meshopt_generatePositionRemap(remap.data(), mesh.vertices.front().position.data(), mesh.vertices.size(),
                                  sizeof(Vertex));
    std::vector<glm::vec3> sums(mesh.vertices.size(), glm::vec3(0.0f));
    for (usize i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const glm::vec3 a = vec(mesh.vertices[mesh.indices[i]].position);
        const glm::vec3 face = glm::cross(vec(mesh.vertices[mesh.indices[i + 1]].position) - a,
                                          vec(mesh.vertices[mesh.indices[i + 2]].position) - a);
        for (usize k = 0; k < 3; ++k) {
            sums[remap[mesh.indices[i + k]]] += face;
        }
    }
    for (usize v = 0; v < mesh.vertices.size(); ++v) {
        const glm::vec3 n = unit_or(sums[remap[v]], {0.0f, 1.0f, 0.0f});
        mesh.vertices[v].normal = {n.x, n.y, n.z};
    }
}

void generate_tangents(MeshAsset& mesh) {
    // glTF texture V runs down the image while normal-map +Y points up it: handing meshoptimizer
    // flipped V gives B = cross(N, T) * w along -dP/dV, the convention of mesh_surface.cpp.
    std::vector<std::array<f32, 2>> uvs;
    uvs.reserve(mesh.vertices.size());
    for (const Vertex& v : mesh.vertices) {
        uvs.push_back({v.uv0[0], 1.0f - v.uv0[1]});
    }
    std::vector<std::array<f32, 4>> corners(mesh.indices.size());
    meshopt_generateTangents(corners.front().data(), mesh.indices.data(), mesh.indices.size(),
                             mesh.vertices.front().position.data(), mesh.vertices.size(), sizeof(Vertex),
                             mesh.vertices.front().normal.data(), sizeof(Vertex), uvs.front().data(),
                             sizeof(uvs.front()), 0);
    std::vector<Vertex> split(mesh.indices.size());
    for (usize i = 0; i < mesh.indices.size(); ++i) {
        split[i] = mesh.vertices[mesh.indices[i]];
        split[i].tangent = corners[i];
    }
    std::vector<unsigned int> remap(split.size());
    const usize count = meshopt_generateVertexRemap(remap.data(), nullptr, split.size(), split.data(),
                                                    split.size(), sizeof(Vertex));
    mesh.vertices.resize(count);
    meshopt_remapVertexBuffer(mesh.vertices.data(), split.data(), split.size(), sizeof(Vertex), remap.data());
    mesh.indices.assign(remap.begin(), remap.end());
}

f32 simplify_to_budget(MeshAsset& mesh, u32 max_triangles, bool& crossed_seams) {
    crossed_seams = false;
    const usize target = static_cast<usize>(max_triangles) * 3u;
    if (mesh.indices.size() <= target) {
        return 0.0f;
    }
    // Normals and UVs take part in the error so shading and texture mapping survive.
    std::vector<f32> attributes;
    attributes.reserve(mesh.vertices.size() * 5u);
    for (const Vertex& v : mesh.vertices) {
        attributes.insert(attributes.end(), {v.normal[0], v.normal[1], v.normal[2], v.uv0[0], v.uv0[1]});
    }
    constexpr std::array<f32, 5> kWeights{0.5f, 0.5f, 0.5f, 1.0f, 1.0f};
    std::vector<u32> out(mesh.indices.size());
    f32 error = 0.0f;
    const auto run = [&](unsigned int options) {
        return meshopt_simplifyWithAttributes(
            out.data(), mesh.indices.data(), mesh.indices.size(), mesh.vertices.front().position.data(),
            mesh.vertices.size(), sizeof(Vertex), attributes.data(), 5u * sizeof(f32), kWeights.data(),
            kWeights.size(), nullptr, target, 1.0f, options, &error);
    };
    usize count = run(0);
    if (count > target) {
        // Densely charted UV atlases block seam-preserving collapses: allow crossing seams.
        count = run(meshopt_SimplifyPermissive);
        crossed_seams = true;
    }
    if (count == 0 || count >= mesh.indices.size()) {
        return 0.0f; // the caller reports the missed budget
    }
    out.resize(count);
    mesh.indices = std::move(out); // unused vertices go away in optimize_and_build_meshlets
    return error;
}

GeneratedMeshStats mesh_stats(const MeshAsset& mesh) {
    GeneratedMeshStats stats{.triangles = mesh.indices.size() / 3, .vertices = mesh.vertices.size()};
    std::vector<std::array<f32, 3>> positions;
    positions.reserve(mesh.vertices.size());
    for (const Vertex& v : mesh.vertices) {
        positions.push_back(v.position);
    }
    const PartMesh welded = weld_part({}, positions, mesh.indices);
    std::unordered_map<u64, u32> edges;
    edges.reserve(welded.indices.size());
    for (usize i = 0; i + 2 < welded.indices.size(); i += 3) {
        const std::array<u32, 3> t{welded.indices[i], welded.indices[i + 1], welded.indices[i + 2]};
        if (t[0] == t[1] || t[1] == t[2] || t[0] == t[2]) {
            ++stats.degenerate_triangles;
            continue;
        }
        for (usize k = 0; k < 3; ++k) {
            const auto [lo, hi] = std::minmax(t[k], t[(k + 1) % 3]);
            ++edges[(static_cast<u64>(lo) << 32u) | hi];
        }
    }
    for (const auto& [edge, uses] : edges) {
        stats.boundary_edges += uses == 1 ? 1u : 0u;
        stats.non_manifold_edges += uses > 2 ? 1u : 0u;
    }
    stats.watertight = !edges.empty() && stats.boundary_edges == 0 && stats.non_manifold_edges == 0;
    return stats;
}

} // namespace yr::asset::generated_detail

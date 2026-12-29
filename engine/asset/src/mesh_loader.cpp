#include "yunreal/asset/mesh_loader.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <system_error>
#include <utility>
#include <vector>

#include <fastgltf/core.hpp>
#include <fastgltf/glm_element_traits.hpp>
#include <fastgltf/tools.hpp>
#include <fastgltf/types.hpp>
#include <glaze/glaze.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <meshoptimizer.h>

namespace yr::asset {

namespace {

/// COLOR_0 fill for primitives without vertex colors when other primitives have them:
/// flutter/jitter/phase 0 (procedural wind weights stay off), thickness 1.
constexpr u32 kNeutralVertexColor = 0xFF000000u;

std::filesystem::path path_from_utf8(std::string_view utf8) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

glm::vec3 compute_orthogonal_tangent(const glm::vec3& normal) {
    const glm::vec3 up = (std::abs(normal.y) < 0.999f) ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
    glm::vec3 tangent = glm::cross(normal, up);
    const float len = glm::length(tangent);
    if (len > 1e-6f) {
        return tangent / len;
    }
    return glm::vec3(1.0f, 0.0f, 0.0f);
}

/// Bytes held in memory by a buffer/image source (GLB BIN chunk, decoded data URI), else empty.
std::span<const std::byte> inline_source_bytes(const fastgltf::DataSource& src) {
    if (const auto* a = std::get_if<fastgltf::sources::Array>(&src)) {
        return {a->bytes.data(), a->bytes.size()};
    }
    if (const auto* v = std::get_if<fastgltf::sources::Vector>(&src)) {
        return {v->bytes.data(), v->bytes.size()};
    }
    if (const auto* b = std::get_if<fastgltf::sources::ByteView>(&src)) {
        return b->bytes;
    }
    return {};
}

std::span<const std::byte> embedded_image_bytes(const fastgltf::Asset& asset,
                                                const fastgltf::DataSource& src) {
    const auto* bv = std::get_if<fastgltf::sources::BufferView>(&src);
    if (bv == nullptr) {
        return inline_source_bytes(src);
    }
    if (bv->bufferViewIndex >= asset.bufferViews.size()) {
        return {};
    }
    const auto& view = asset.bufferViews[bv->bufferViewIndex];
    if (view.bufferIndex >= asset.buffers.size()) {
        return {};
    }
    const auto all = inline_source_bytes(asset.buffers[view.bufferIndex].data);
    if (view.byteOffset > all.size() || view.byteLength > all.size() - view.byteOffset) {
        return {};
    }
    return all.subspan(view.byteOffset, view.byteLength);
}

/// ponytail: more than 5% of triangles with normals over ~75 degrees off the face (or opposed) marks
/// the whole primitive; split primitives per surface if one ever needs mixed treatment.
bool normals_match_winding(const MeshAsset& mesh, size_t first_index) {
    const auto vec = [](const std::array<f32, 3>& a) { return glm::vec3(a[0], a[1], a[2]); };
    size_t total = 0;
    size_t contradicting = 0;
    for (size_t i = first_index; i + 2 < mesh.indices.size(); i += 3) {
        const Vertex& a = mesh.vertices[mesh.indices[i]];
        const Vertex& b = mesh.vertices[mesh.indices[i + 1]];
        const Vertex& c = mesh.vertices[mesh.indices[i + 2]];
        const glm::vec3 e1 = vec(b.position) - vec(a.position);
        const glm::vec3 e2 = vec(c.position) - vec(a.position);
        const glm::vec3 face = glm::cross(e1, e2);
        const glm::vec3 shading = vec(a.normal) + vec(b.normal) + vec(c.normal);
        const f32 area = glm::length(face);
        const f32 weight = glm::length(shading);
        // Degenerate (relative to its edges, so mesh units do not matter) or normal-less: no facing.
        if (area > 1e-6f * glm::length(e1) * glm::length(e2) && weight > 1e-6f) {
            ++total;
            contradicting += glm::dot(face, shading) < 0.25f * area * weight ? 1u : 0u;
        }
    }
    return contradicting * 20u <= total;
}

/// File URI as written in the glTF, or a `glb://<source>#image/<i>` key for embedded images
/// (bytes copied once into `scene.embedded_images`). Empty when the image has no usable data.
std::string extract_texture_path(const fastgltf::Asset& asset,
                                 const std::optional<fastgltf::TextureInfo>& tex_info,
                                 SceneAsset& scene) {
    if (!tex_info.has_value() || tex_info->textureIndex >= asset.textures.size()) {
        return {};
    }
    const auto& tex = asset.textures[tex_info->textureIndex];
    if (!tex.imageIndex.has_value() || *tex.imageIndex >= asset.images.size()) {
        return {};
    }
    const auto& img = asset.images[*tex.imageIndex];
    if (std::holds_alternative<fastgltf::sources::URI>(img.data)) {
        return std::string(std::get<fastgltf::sources::URI>(img.data).uri->string());
    }
    std::string key = "glb://" + scene.source_path + "#image/" + std::to_string(*tex.imageIndex);
    if (std::ranges::any_of(scene.embedded_images,
                            [&](const EmbeddedImage& e) { return e.name == key; })) {
        return key;
    }
    const auto bytes = embedded_image_bytes(asset, img.data);
    if (bytes.empty()) {
        return {};
    }
    const auto* first = reinterpret_cast<const u8*>(bytes.data());
    scene.embedded_images.push_back(
        EmbeddedImage{.name = key, .bytes = std::vector<u8>(first, first + bytes.size())});
    return key;
}

/// KHR_texture_transform as an affine UV map: u' = a*u + b*v + ou, v' = c*u + d*v + ov.
struct UvTransform {
    f32 a = 1.0f, b = 0.0f, c = 0.0f, d = 1.0f, ou = 0.0f, ov = 0.0f;
    bool operator==(const UvTransform&) const = default;
};

/// Identity when the texture has no transform (the spec's T * R * S otherwise).
UvTransform uv_transform_of(const fastgltf::TextureInfo& info) {
    if (!info.transform) {
        return {};
    }
    const auto& t = *info.transform;
    const f32 cs = std::cos(static_cast<f32>(t.rotation));
    const f32 sn = std::sin(static_cast<f32>(t.rotation));
    const f32 sx = static_cast<f32>(t.uvScale[0]);
    const f32 sy = static_cast<f32>(t.uvScale[1]);
    return {.a = cs * sx, .b = sn * sy, .c = -sn * sx, .d = cs * sy,
            .ou = static_cast<f32>(t.uvOffset[0]), .ov = static_cast<f32>(t.uvOffset[1])};
}

/// The transform baked into TEXCOORD_0 for primitives of `mat`: the base color texture's, else the
/// first textured slot's. Slots that disagree with it (or read another texCoord) are reported.
std::optional<UvTransform> material_uv_transform(const fastgltf::Material& mat, std::vector<std::string>& warnings) {
    std::vector<const fastgltf::TextureInfo*> infos;
    if (mat.pbrData.baseColorTexture) infos.push_back(&*mat.pbrData.baseColorTexture);
    if (mat.pbrData.metallicRoughnessTexture) infos.push_back(&*mat.pbrData.metallicRoughnessTexture);
    if (mat.normalTexture) infos.push_back(&*mat.normalTexture);
    if (mat.emissiveTexture) infos.push_back(&*mat.emissiveTexture);
    if (mat.occlusionTexture) infos.push_back(&*mat.occlusionTexture);
    const std::string name = mat.name.empty() ? std::string("(unnamed)") : std::string(mat.name);
    for (const auto* info : infos) {
        const std::size_t tc = info->transform && info->transform->texCoordIndex ? *info->transform->texCoordIndex
                                                                                 : info->texCoordIndex;
        if (tc != 0u) {
            warnings.push_back(std::format("material {}: a texture reads TEXCOORD_{}; only TEXCOORD_0 is used", name, tc));
            break;
        }
    }
    const auto chosen = std::ranges::find_if(infos, [](const auto* i) { return static_cast<bool>(i->transform); });
    if (chosen == infos.end()) {
        return std::nullopt;
    }
    const UvTransform t = uv_transform_of(**chosen);
    if (std::ranges::any_of(infos, [&](const auto* i) { return !(uv_transform_of(*i) == t); })) {
        warnings.push_back(std::format(
            "material {}: textures use different KHR_texture_transform; the {} transform was baked into TEXCOORD_0",
            name, chosen == infos.begin() && mat.pbrData.baseColorTexture ? "base color" : "first texture"));
    }
    return t;
}

/// The JSON of a .gltf, or the first chunk of a .glb. Empty when the file cannot be read.
std::string read_gltf_json(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(in), {}};
    if (text.starts_with("glTF") && text.size() >= 20u) {
        u32 length = 0;
        std::memcpy(&length, text.data() + 12, sizeof(length));
        text = text.substr(20u, length);
    }
    return text;
}

/// `ids` of nodes[i].extensions.MSFT_lod (LOD1 first), empty without the extension.
std::vector<std::size_t> msft_lod_ids(const glz::generic& node) {
    std::vector<std::size_t> ids;
    if (!node.is_object() || !node.contains("extensions")) return ids;
    const glz::generic& ext = node["extensions"];
    if (!ext.is_object() || !ext.contains("MSFT_lod")) return ids;
    const glz::generic& lod = ext["MSFT_lod"];
    if (!lod.is_object() || !lod.contains("ids") || !lod["ids"].is_array()) return ids;
    for (const glz::generic& id : lod["ids"].get_array()) {
        if (!id.is_number() || id.get_number() < 0.0) return {};
        ids.push_back(static_cast<std::size_t>(id.get_number()));
    }
    return ids;
}

/// MSFT_lod: appends the vertices and indices of each LOD node's mesh to the mesh it stands in for
/// (MeshAsset::lods) and drops the meshes only LOD nodes use. A LOD mesh must have the same primitives
/// (count and materials) as LOD0; otherwise the mesh keeps its load-time LODs and a warning says so.
/// LOD nodes are read in the space of the base node: their own transforms are not applied.
void attach_authored_lods(const std::filesystem::path& path, const fastgltf::Asset& gltf, SceneAsset& scene) {
    glz::generic root;
    if (glz::read_json(root, read_gltf_json(path)) || !root.is_object() || !root.contains("nodes") ||
        !root["nodes"].is_array()) {
        return;
    }
    const auto& nodes = root["nodes"].get_array();
    std::vector<bool> lod_only(scene.meshes.size(), false);
    for (std::size_t n = 0; n < nodes.size() && n < gltf.nodes.size(); ++n) {
        const std::vector<std::size_t> ids = msft_lod_ids(nodes[n]);
        const auto base_index = gltf.nodes[n].meshIndex;
        if (ids.empty() || !base_index || *base_index >= scene.meshes.size()) continue;
        MeshAsset& base = scene.meshes[*base_index];
        if (!base.lods.parts.empty()) continue; // another node of the same mesh
        const std::size_t levels = (std::min)(ids.size(), std::size_t{kMeshLodCount - 1u});
        std::vector<const MeshAsset*> sources;
        for (std::size_t l = 0; l < levels; ++l) {
            const auto mesh = ids[l] < gltf.nodes.size() ? gltf.nodes[ids[l]].meshIndex : decltype(base_index){};
            if (!mesh || *mesh >= scene.meshes.size() || *mesh == *base_index) break;
            const MeshAsset& lod = scene.meshes[*mesh];
            if (!std::ranges::equal(lod.submeshes, base.submeshes, {}, &SubMesh::material_index, &SubMesh::material_index)) break;
            sources.push_back(&lod);
        }
        for (const std::size_t id : ids) { // coarser levels than the engine draws are dropped too
            if (id < gltf.nodes.size() && gltf.nodes[id].meshIndex && *gltf.nodes[id].meshIndex < lod_only.size()) {
                lod_only[*gltf.nodes[id].meshIndex] = true;
            }
        }
        if (sources.size() != levels) {
            scene.warnings.push_back(std::format("mesh {}: MSFT_lod levels do not match its primitives; ignored", base.name));
            continue;
        }
        const u32 index_base = static_cast<u32>(base.indices.size());
        for (const SubMesh& sub : base.submeshes) {
            const LodRange source{.first_index = sub.first_index, .index_count = sub.index_count};
            base.lods.parts.push_back({source, source, source});
        }
        for (std::size_t l = 0; l < kMeshLodCount - 1u; ++l) {
            if (l >= sources.size()) { // fewer levels than the engine draws: repeat the last one
                for (LodRanges& part : base.lods.parts) part[l + 1u] = part[l];
                continue;
            }
            const MeshAsset& lod = *sources[l];
            const u32 vertex_base = static_cast<u32>(base.vertices.size() + base.lods.vertices.size());
            const u32 first = index_base + static_cast<u32>(base.lods.indices.size());
            base.lods.vertices.insert(base.lods.vertices.end(), lod.vertices.begin(), lod.vertices.end());
            for (const u32 i : lod.indices) base.lods.indices.push_back(vertex_base + i);
            for (std::size_t p = 0; p < base.lods.parts.size(); ++p) {
                base.lods.parts[p][l + 1u] = {.first_index = first + lod.submeshes[p].first_index,
                                              .index_count = lod.submeshes[p].index_count};
            }
        }
    }
    for (const MeshInstance& inst : scene.instances) lod_only[inst.mesh_index] = false;
    std::vector<u32> moved(scene.meshes.size(), 0u);
    std::vector<MeshAsset> kept;
    for (std::size_t m = 0; m < scene.meshes.size(); ++m) {
        moved[m] = static_cast<u32>(kept.size());
        if (!lod_only[m]) kept.push_back(std::move(scene.meshes[m]));
    }
    scene.meshes = std::move(kept);
    for (MeshInstance& inst : scene.instances) inst.mesh_index = moved[inst.mesh_index];
}

} // namespace

Result<void> optimize_and_build_meshlets(MeshAsset& mesh) {
    if (mesh.vertices.empty() || mesh.indices.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "Cannot optimize mesh: vertices or indices are empty");
    }
    if ((mesh.indices.size() % 3) != 0) {
        return make_error(ErrorCode::InvalidArgument,
                          "Cannot optimize mesh: index count must be a multiple of 3.");
    }

    const size_t vertex_count = mesh.vertices.size();
    for (u32 idx : mesh.indices) {
        if (static_cast<size_t>(idx) >= vertex_count) {
            return make_error(ErrorCode::InvalidArgument,
                              "Cannot optimize mesh: index out of vertex bounds.");
        }
    }

    const size_t index_count = mesh.indices.size();

    const bool has_colors = mesh.colors.size() == vertex_count;
    if (!has_colors) {
        mesh.colors.clear();
    }

    // 1. Generate vertex remap table (vertex colors take part in the dedup key)
    std::vector<unsigned int> remap(vertex_count);
    // The color stream joins only when present: never hand meshopt an empty (null) stream.
    std::vector<meshopt_Stream> streams = {{mesh.vertices.data(), sizeof(Vertex), sizeof(Vertex)}};
    if (has_colors) {
        streams.push_back({mesh.colors.data(), sizeof(u32), sizeof(u32)});
    }
    const size_t total_vertices = meshopt_generateVertexRemapMulti(
        remap.data(), mesh.indices.data(), index_count, vertex_count, streams.data(), streams.size());

    // 2. Remap vertex and index buffers
    std::vector<Vertex> remapped_vertices(total_vertices);
    std::vector<u32> remapped_indices(index_count);

    meshopt_remapVertexBuffer(
        remapped_vertices.data(),
        mesh.vertices.data(),
        vertex_count,
        sizeof(Vertex),
        remap.data());

    meshopt_remapIndexBuffer(
        remapped_indices.data(),
        mesh.indices.data(),
        index_count,
        remap.data());
    std::vector<u32> remapped_colors(has_colors ? total_vertices : 0u);
    if (has_colors) {
        meshopt_remapVertexBuffer(remapped_colors.data(), mesh.colors.data(), vertex_count, sizeof(u32), remap.data());
    }

    // 3-4. Optimize vertex cache and overdraw. Triangles are only reordered inside each
    //      submesh so per-primitive index ranges (materials) stay valid.
    std::vector<SubMesh> ranges = mesh.submeshes;
    if (ranges.empty()) {
        ranges.push_back(SubMesh{.first_index = 0, .index_count = static_cast<u32>(index_count)});
    }
    for (const auto& range : ranges) {
        u32* range_indices = remapped_indices.data() + range.first_index;
        meshopt_optimizeVertexCache(range_indices, range_indices, range.index_count, total_vertices);
        meshopt_optimizeOverdraw(range_indices,
                                 range_indices,
                                 range.index_count,
                                 &remapped_vertices[0].position[0],
                                 total_vertices,
                                 sizeof(Vertex),
                                 1.05f);
    }

    // 5. Optimize vertex fetch (one fetch remap reorders vertices and colors alike)
    std::vector<unsigned int> fetch_remap(total_vertices);
    const size_t unique_vertices = meshopt_optimizeVertexFetchRemap(
        fetch_remap.data(), remapped_indices.data(), index_count, total_vertices);
    meshopt_remapIndexBuffer(remapped_indices.data(), remapped_indices.data(), index_count, fetch_remap.data());
    std::vector<Vertex> fetched_vertices(unique_vertices);
    meshopt_remapVertexBuffer(fetched_vertices.data(), remapped_vertices.data(), total_vertices, sizeof(Vertex),
                              fetch_remap.data());
    if (has_colors) {
        std::vector<u32> fetched_colors(unique_vertices);
        meshopt_remapVertexBuffer(fetched_colors.data(), remapped_colors.data(), total_vertices, sizeof(u32),
                                  fetch_remap.data());
        mesh.colors = std::move(fetched_colors);
    }

    mesh.vertices = std::move(fetched_vertices);
    mesh.indices = std::move(remapped_indices);

    // 6. Build meshlets
    constexpr size_t max_vertices = 64;
    constexpr size_t max_triangles = 124;
    constexpr float cone_weight = 0.0f;

    const size_t max_meshlets = meshopt_buildMeshletsBound(index_count, max_vertices, max_triangles);
    std::vector<meshopt_Meshlet> local_meshlets(max_meshlets);
    std::vector<unsigned int> meshlet_vertices(max_meshlets * max_vertices);
    std::vector<unsigned char> meshlet_triangles(max_meshlets * max_triangles * 3);

    const size_t meshlet_count = meshopt_buildMeshlets(
        local_meshlets.data(),
        meshlet_vertices.data(),
        meshlet_triangles.data(),
        mesh.indices.data(),
        index_count,
        &mesh.vertices[0].position[0],
        mesh.vertices.size(),
        sizeof(Vertex),
        max_vertices,
        max_triangles,
        cone_weight);

    local_meshlets.resize(meshlet_count);
    mesh.meshlets.clear();
    mesh.meshlets.reserve(meshlet_count);

    for (size_t i = 0; i < meshlet_count; ++i) {
        const auto& m = local_meshlets[i];
        const meshopt_Bounds bounds = meshopt_computeMeshletBounds(
            &meshlet_vertices[m.vertex_offset],
            &meshlet_triangles[m.triangle_offset],
            m.triangle_count,
            &mesh.vertices[0].position[0],
            mesh.vertices.size(),
            sizeof(Vertex));

        MeshletDesc desc{};
        desc.vertex_offset = m.vertex_offset;
        desc.triangle_offset = m.triangle_offset;
        desc.vertex_count = m.vertex_count;
        desc.triangle_count = m.triangle_count;
        desc.bounding_sphere = {bounds.center[0], bounds.center[1], bounds.center[2], bounds.radius};
        mesh.meshlets.push_back(desc);
    }

    return {};
}

MeshAsset create_procedural_cube(f32 size) {
    MeshAsset mesh;
    mesh.name = "procedural_cube";

    const f32 h = size * 0.5f;

    struct FaceDef {
        std::array<f32, 3> normal;
        std::array<f32, 4> tangent;
        std::array<std::array<f32, 3>, 4> corners;
    };

    const std::array<FaceDef, 6> faces = {{
        // Front (+Z)
        { {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f},
          {{{ -h, -h,  h }, {  h, -h,  h }, {  h,  h,  h }, { -h,  h,  h }}} },
        // Back (-Z)
        { {0.0f, 0.0f, -1.0f}, {-1.0f, 0.0f, 0.0f, 1.0f},
          {{{  h, -h, -h }, { -h, -h, -h }, { -h,  h, -h }, {  h,  h, -h }}} },
        // Top (+Y)
        { {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 1.0f},
          {{{ -h,  h,  h }, {  h,  h,  h }, {  h,  h, -h }, { -h,  h, -h }}} },
        // Bottom (-Y)
        { {0.0f, -1.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 1.0f},
          {{{ -h, -h, -h }, {  h, -h, -h }, {  h, -h,  h }, { -h, -h,  h }}} },
        // Right (+X)
        { {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f, 1.0f},
          {{{  h, -h,  h }, {  h, -h, -h }, {  h,  h, -h }, {  h,  h,  h }}} },
        // Left (-X)
        { {-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 1.0f},
          {{{ -h, -h, -h }, { -h, -h,  h }, { -h,  h,  h }, { -h,  h, -h }}} },
    }};

    const std::array<std::array<f32, 2>, 4> uvs = {{
        {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}
    }};

    mesh.vertices.reserve(24);
    mesh.indices.reserve(36);

    for (const auto& face : faces) {
        const u32 base = static_cast<u32>(mesh.vertices.size());
        for (size_t i = 0; i < 4; ++i) {
            mesh.vertices.push_back(Vertex{
                .position = face.corners[i],
                .normal = face.normal,
                .tangent = face.tangent,
                .uv0 = uvs[i],
            });
        }
        mesh.indices.push_back(base + 0);
        mesh.indices.push_back(base + 1);
        mesh.indices.push_back(base + 2);

        mesh.indices.push_back(base + 0);
        mesh.indices.push_back(base + 2);
        mesh.indices.push_back(base + 3);
    }

    (void)optimize_and_build_meshlets(mesh);
    return mesh;
}

MeshAsset create_procedural_uv_sphere(f32 radius, u32 rings, u32 sectors) {
    MeshAsset mesh;
    mesh.name = "procedural_uv_sphere";

    if (rings < 3) rings = 3;
    if (sectors < 3) sectors = 3;

    mesh.vertices.reserve((rings + 1) * (sectors + 1));
    mesh.indices.reserve(rings * sectors * 6);

    const f32 pi = std::numbers::pi_v<f32>;

    for (u32 r = 0; r <= rings; ++r) {
        const f32 v = static_cast<f32>(r) / static_cast<f32>(rings);
        const f32 phi = v * pi;
        const f32 y = radius * std::cos(phi);
        const f32 r_xz = radius * std::sin(phi);

        for (u32 s = 0; s <= sectors; ++s) {
            const f32 u = static_cast<f32>(s) / static_cast<f32>(sectors);
            const f32 theta = u * 2.0f * pi;
            const f32 x = r_xz * std::cos(theta);
            const f32 z = r_xz * std::sin(theta);

            glm::vec3 norm(0.0f, 1.0f, 0.0f);
            if (radius > 1e-6f) {
                norm = glm::normalize(glm::vec3(x, y, z));
            }

            const glm::vec3 tan = compute_orthogonal_tangent(norm);

            mesh.vertices.push_back(Vertex{
                .position = {x, y, z},
                .normal = {norm.x, norm.y, norm.z},
                .tangent = {tan.x, tan.y, tan.z, 1.0f},
                .uv0 = {u, v},
            });
        }
    }

    for (u32 r = 0; r < rings; ++r) {
        for (u32 s = 0; s < sectors; ++s) {
            const u32 cur = r * (sectors + 1) + s;
            const u32 next = (r + 1) * (sectors + 1) + s;

            // Counter-clockwise seen from outside (glTF front-face convention).
            mesh.indices.push_back(cur);
            mesh.indices.push_back(next + 1);
            mesh.indices.push_back(next);

            mesh.indices.push_back(cur);
            mesh.indices.push_back(cur + 1);
            mesh.indices.push_back(next + 1);
        }
    }

    (void)optimize_and_build_meshlets(mesh);
    return mesh;
}

MeshAsset create_procedural_cylinder(f32 radius, f32 height, u32 sectors) {
    MeshAsset mesh;
    mesh.name = "procedural_cylinder";
    sectors = (std::max)(sectors, 3u);
    const f32 pi = std::numbers::pi_v<f32>;
    const f32 hy = height * 0.5f;
    // Side: two rings of sectors + 1 vertices (seam duplicated for the UV wrap).
    for (u32 ring = 0; ring < 2; ++ring) {
        const f32 y = ring == 0 ? -hy : hy;
        for (u32 s = 0; s <= sectors; ++s) {
            const f32 u = static_cast<f32>(s) / static_cast<f32>(sectors);
            const f32 th = u * 2.0f * pi;
            const f32 cx = std::cos(th), sz = std::sin(th);
            mesh.vertices.push_back(Vertex{.position = {radius * cx, y, radius * sz},
                                           .normal = {cx, 0.0f, sz},
                                           .tangent = {-sz, 0.0f, cx, 1.0f},
                                           .uv0 = {u, ring == 0 ? 1.0f : 0.0f}});
        }
    }
    const u32 row = sectors + 1;
    for (u32 s = 0; s < sectors; ++s) {
        const u32 a = s, b = s + 1, c = row + s, d = row + s + 1;
        // Counter-clockwise seen from outside.
        mesh.indices.insert(mesh.indices.end(), {a, c, b, b, c, d});
    }
    for (u32 cap = 0; cap < 2; ++cap) {
        const f32 ny = cap == 0 ? -1.0f : 1.0f;
        const u32 center = static_cast<u32>(mesh.vertices.size());
        mesh.vertices.push_back(Vertex{.position = {0.0f, ny * hy, 0.0f}, .normal = {0.0f, ny, 0.0f},
                                       .tangent = {1.0f, 0.0f, 0.0f, 1.0f}, .uv0 = {0.5f, 0.5f}});
        for (u32 s = 0; s <= sectors; ++s) {
            const f32 th = static_cast<f32>(s) / static_cast<f32>(sectors) * 2.0f * pi;
            const f32 cx = std::cos(th), sz = std::sin(th);
            mesh.vertices.push_back(Vertex{.position = {radius * cx, ny * hy, radius * sz}, .normal = {0.0f, ny, 0.0f},
                                           .tangent = {1.0f, 0.0f, 0.0f, 1.0f},
                                           .uv0 = {0.5f + 0.5f * cx, 0.5f + 0.5f * sz}});
        }
        for (u32 s = 0; s < sectors; ++s) {
            const u32 p0 = center + 1 + s, p1 = center + 2 + s;
            if (cap == 0) {
                mesh.indices.insert(mesh.indices.end(), {center, p0, p1});
            } else {
                mesh.indices.insert(mesh.indices.end(), {center, p1, p0});
            }
        }
    }
    (void)optimize_and_build_meshlets(mesh);
    return mesh;
}

Result<SceneAsset> load_gltf_scene(const std::string& path) {
    return load_gltf_scene(path, GltfLoadOptions{});
}

Result<SceneAsset> load_gltf_scene(const std::string& path, const GltfLoadOptions& load_options) {
    const std::filesystem::path fs_path = path_from_utf8(path);
    std::error_code fs_ec;
    if (!std::filesystem::is_regular_file(fs_path, fs_ec) || fs_ec) {
        return make_error(ErrorCode::NotFound, "glTF file not found: " + path);
    }

    auto data_buffer = fastgltf::GltfDataBuffer::FromPath(fs_path);
    if (data_buffer.error() != fastgltf::Error::None) {
        return make_error(ErrorCode::IoError,
                          "Failed to load glTF data buffer: " + path,
                          std::string(fastgltf::getErrorMessage(data_buffer.error())));
    }

    fastgltf::Parser parser(fastgltf::Extensions::KHR_materials_emissive_strength |
                            fastgltf::Extensions::KHR_materials_transmission |
                            fastgltf::Extensions::KHR_materials_ior |
                            fastgltf::Extensions::KHR_materials_volume |
                            fastgltf::Extensions::KHR_texture_transform);
    const auto options = fastgltf::Options::LoadExternalBuffers | fastgltf::Options::GenerateMeshIndices;
    // fastgltf rejects an empty base directory, which is what a bare file name yields.
    auto expected_asset = parser.loadGltf(data_buffer.get(),
                                          fs_path.has_parent_path() ? fs_path.parent_path()
                                                                    : std::filesystem::path("."),
                                          options);
    if (expected_asset.error() != fastgltf::Error::None) {
        return make_error(ErrorCode::ParseError,
                          "Failed to parse glTF scene: " + path,
                          std::string(fastgltf::getErrorMessage(expected_asset.error())));
    }

    const fastgltf::Asset& gltf_asset = expected_asset.get();
    if (const auto val_err = fastgltf::validate(gltf_asset); val_err != fastgltf::Error::None) {
        return make_error(ErrorCode::SchemaValidationError,
                          "Invalid glTF asset: " + path,
                          std::string(fastgltf::getErrorMessage(val_err)));
    }

    SceneAsset scene;
    scene.source_path = path;

    // 1. Parse materials
    scene.materials.reserve(gltf_asset.materials.size());
    std::vector<std::optional<UvTransform>> material_uv;
    material_uv.reserve(gltf_asset.materials.size());
    for (const auto& mat : gltf_asset.materials) {
        material_uv.push_back(material_uv_transform(mat, scene.warnings));
        MaterialAsset material;
        material.name = mat.name;
        material.base_color_factor = {
            mat.pbrData.baseColorFactor[0],
            mat.pbrData.baseColorFactor[1],
            mat.pbrData.baseColorFactor[2],
            mat.pbrData.baseColorFactor[3],
        };
        material.metallic_factor = mat.pbrData.metallicFactor;
        material.double_sided = mat.doubleSided;
        material.roughness_factor = mat.pbrData.roughnessFactor;

        material.base_color_texture = extract_texture_path(gltf_asset, mat.pbrData.baseColorTexture, scene);
        material.metallic_roughness_texture = extract_texture_path(gltf_asset, mat.pbrData.metallicRoughnessTexture, scene);
        if (mat.normalTexture.has_value()) {
            material.normal_texture = extract_texture_path(gltf_asset, *mat.normalTexture, scene);
        }
        material.emissive_texture = extract_texture_path(gltf_asset, mat.emissiveTexture, scene);
        if (mat.occlusionTexture.has_value()) {
            material.occlusion_texture = extract_texture_path(gltf_asset, *mat.occlusionTexture, scene);
        }
        const f32 emissive_strength = (std::max)(static_cast<f32>(mat.emissiveStrength), 0.0f);
        material.emissive_factor = {mat.emissiveFactor[0] * emissive_strength,
                                    mat.emissiveFactor[1] * emissive_strength,
                                    mat.emissiveFactor[2] * emissive_strength};
        if (mat.alphaMode == fastgltf::AlphaMode::Mask) {
            material.alpha_cutoff = mat.alphaCutoff > 0.0f ? mat.alphaCutoff : 0.5f;
        } else if (mat.alphaMode == fastgltf::AlphaMode::Blend) {
            material.transparent = true;
        } else {
            material.base_color_factor[3] = 1.0f; // glTF OPAQUE ignores alpha
        }
        if (mat.transmission) {
            material.transmission = std::clamp(static_cast<f32>(mat.transmission->transmissionFactor), 0.0f, 1.0f);
            material.transparent = material.transparent || material.transmission > 0.0f;
        }
        material.ior = (std::max)(static_cast<f32>(mat.ior), 1.0f);
        if (mat.volume && std::isfinite(mat.volume->attenuationDistance) &&
            mat.volume->attenuationDistance > 0.0f) {
            material.absorption_distance = mat.volume->attenuationDistance;
        }

        scene.materials.push_back(std::move(material));
    }

    // Node placements of the default scene (world = parent chain x local). Meshes keep their
    // own local-space vertices so one vertex buffer serves every instance of a mesh.
    if (!gltf_asset.scenes.empty()) {
        const std::size_t scene_index =
            gltf_asset.defaultScene.has_value() ? *gltf_asset.defaultScene : 0u;
        if (scene_index < gltf_asset.scenes.size()) {
            fastgltf::iterateSceneNodes(
                gltf_asset, scene_index, fastgltf::math::nmat4x4(),
                [&](const fastgltf::Node& node, const fastgltf::math::nmat4x4& world) {
                    if (!node.meshIndex.has_value() ||
                        *node.meshIndex >= gltf_asset.meshes.size()) {
                        return;
                    }
                    MeshInstance inst;
                    inst.mesh_index = static_cast<u32>(*node.meshIndex);
                    inst.node_name = std::string(node.name);
                    std::memcpy(inst.world.data(), world.data(), sizeof(inst.world)); // column-major
                    scene.instances.push_back(inst);
                });
        }
    }

    // 2. Parse meshes
    scene.meshes.reserve(gltf_asset.meshes.size());
    for (const auto& gltf_mesh : gltf_asset.meshes) {
        MeshAsset mesh;
        mesh.name = gltf_mesh.name;
        std::vector<u32> uv_tangent_submeshes; // primitives without TANGENT but with TEXCOORD_0

        for (const auto& primitive : gltf_mesh.primitives) {
            const u32 prim_first_index = static_cast<u32>(mesh.indices.size());
            if (primitive.type != fastgltf::PrimitiveType::Triangles) {
                return make_error(ErrorCode::InvalidArgument,
                                  "Unsupported non-triangle glTF primitive topology in: " + path);
            }

            const auto pos_it = primitive.findAttribute("POSITION");
            if (pos_it == primitive.attributes.end()) {
                continue;
            }
            if (pos_it->accessorIndex >= gltf_asset.accessors.size()) {
                return make_error(ErrorCode::ParseError,
                                  "glTF POSITION accessor index out of bounds in: " + path);
            }

            const auto& pos_acc = gltf_asset.accessors[pos_it->accessorIndex];
            if (pos_acc.type != fastgltf::AccessorType::Vec3 || pos_acc.count == 0) {
                return make_error(ErrorCode::ParseError,
                                  "Invalid glTF POSITION accessor in: " + path);
            }
            const size_t vert_start = mesh.vertices.size();
            mesh.vertices.resize(vert_start + pos_acc.count);

            fastgltf::iterateAccessorWithIndex<glm::vec3>(
                gltf_asset,
                pos_acc,
                [&](const glm::vec3& p, size_t idx) {
                    mesh.vertices[vert_start + idx].position = {p.x, p.y, p.z};
                });

            // Normals
            const auto norm_it = primitive.findAttribute("NORMAL");
            if (norm_it != primitive.attributes.end()) {
                if (norm_it->accessorIndex >= gltf_asset.accessors.size()) {
                    return make_error(ErrorCode::ParseError,
                                      "glTF NORMAL accessor index out of bounds in: " + path);
                }
                const auto& norm_acc = gltf_asset.accessors[norm_it->accessorIndex];
                if (norm_acc.type != fastgltf::AccessorType::Vec3 ||
                    norm_acc.count != pos_acc.count) {
                    return make_error(ErrorCode::ParseError,
                                      "glTF NORMAL accessor mismatch in: " + path);
                }
                fastgltf::iterateAccessorWithIndex<glm::vec3>(
                    gltf_asset,
                    norm_acc,
                    [&](const glm::vec3& n, size_t idx) {
                        mesh.vertices[vert_start + idx].normal = {n.x, n.y, n.z};
                    });
            } else {
                for (size_t i = 0; i < pos_acc.count; ++i) {
                    mesh.vertices[vert_start + i].normal = {0.0f, 1.0f, 0.0f};
                }
            }

            // Tangents
            const auto tan_it = primitive.findAttribute("TANGENT");
            if (tan_it != primitive.attributes.end()) {
                if (tan_it->accessorIndex >= gltf_asset.accessors.size()) {
                    return make_error(ErrorCode::ParseError,
                                      "glTF TANGENT accessor index out of bounds in: " + path);
                }
                const auto& tan_acc = gltf_asset.accessors[tan_it->accessorIndex];
                if (tan_acc.type != fastgltf::AccessorType::Vec4 ||
                    tan_acc.count != pos_acc.count) {
                    return make_error(ErrorCode::ParseError,
                                      "glTF TANGENT accessor mismatch in: " + path);
                }
                fastgltf::iterateAccessorWithIndex<glm::vec4>(
                    gltf_asset,
                    tan_acc,
                    [&](const glm::vec4& t, size_t idx) {
                        mesh.vertices[vert_start + idx].tangent = {t.x, t.y, t.z, t.w};
                    });
            } else {
                // Orthogonal placeholder; replaced by UV tangents below when TEXCOORD_0 exists.
                for (size_t i = 0; i < pos_acc.count; ++i) {
                    const auto& norm_arr = mesh.vertices[vert_start + i].normal;
                    const glm::vec3 normal(norm_arr[0], norm_arr[1], norm_arr[2]);
                    const glm::vec3 tan = compute_orthogonal_tangent(normal);
                    mesh.vertices[vert_start + i].tangent = {tan.x, tan.y, tan.z, 1.0f};
                }
            }

            // UV0
            const auto uv_it = primitive.findAttribute("TEXCOORD_0");
            if (uv_it != primitive.attributes.end()) {
                if (uv_it->accessorIndex >= gltf_asset.accessors.size()) {
                    return make_error(ErrorCode::ParseError,
                                      "glTF TEXCOORD_0 accessor index out of bounds in: " + path);
                }
                const auto& uv_acc = gltf_asset.accessors[uv_it->accessorIndex];
                if (uv_acc.type != fastgltf::AccessorType::Vec2 ||
                    uv_acc.count != pos_acc.count) {
                    return make_error(ErrorCode::ParseError,
                                      "glTF TEXCOORD_0 accessor mismatch in: " + path);
                }
                fastgltf::iterateAccessorWithIndex<glm::vec2>(
                    gltf_asset,
                    uv_acc,
                    [&](const glm::vec2& uv, size_t idx) {
                        mesh.vertices[vert_start + idx].uv0 = {uv.x, uv.y};
                    });
                // KHR_texture_transform: the engine samples TEXCOORD_0 as is, so bake the material's.
                if (primitive.materialIndex && *primitive.materialIndex < material_uv.size() &&
                    material_uv[*primitive.materialIndex]) {
                    const UvTransform& t = *material_uv[*primitive.materialIndex];
                    for (size_t i = vert_start; i < mesh.vertices.size(); ++i) {
                        auto& uv = mesh.vertices[i].uv0;
                        uv = {t.a * uv[0] + t.b * uv[1] + t.ou, t.c * uv[0] + t.d * uv[1] + t.ov};
                    }
                    ++scene.texture_transform_primitives;
                }
            }

            // COLOR_0 (vec3/vec4, float or normalized integers) packed to RGBA8
            const auto col_it = primitive.findAttribute("COLOR_0");
            if (col_it != primitive.attributes.end()) {
                if (col_it->accessorIndex >= gltf_asset.accessors.size()) {
                    return make_error(ErrorCode::ParseError,
                                      "glTF COLOR_0 accessor index out of bounds in: " + path);
                }
                const auto& col_acc = gltf_asset.accessors[col_it->accessorIndex];
                const bool rgba = col_acc.type == fastgltf::AccessorType::Vec4;
                if ((!rgba && col_acc.type != fastgltf::AccessorType::Vec3) || col_acc.count != pos_acc.count) {
                    return make_error(ErrorCode::ParseError, "glTF COLOR_0 accessor mismatch in: " + path);
                }
                mesh.colors.resize(vert_start, kNeutralVertexColor); // earlier primitives without colors
                mesh.colors.resize(mesh.vertices.size(), kNeutralVertexColor);
                const auto pack = [](glm::vec4 c) {
                    u32 out = 0;
                    for (int k = 0; k < 4; ++k) {
                        out |= static_cast<u32>(std::lround(std::clamp(c[k], 0.0f, 1.0f) * 255.0f)) << (8 * k);
                    }
                    return out;
                };
                if (rgba) {
                    fastgltf::iterateAccessorWithIndex<glm::vec4>(gltf_asset, col_acc, [&](const glm::vec4& c, size_t idx) {
                        mesh.colors[vert_start + idx] = pack(c);
                    });
                } else {
                    fastgltf::iterateAccessorWithIndex<glm::vec3>(gltf_asset, col_acc, [&](const glm::vec3& c, size_t idx) {
                        mesh.colors[vert_start + idx] = pack(glm::vec4(c, 1.0f));
                    });
                }
            } else if (!mesh.colors.empty()) {
                mesh.colors.resize(mesh.vertices.size(), kNeutralVertexColor);
            }

            // Indices
            if (primitive.indicesAccessor.has_value()) {
                if (*primitive.indicesAccessor >= gltf_asset.accessors.size()) {
                    return make_error(ErrorCode::ParseError,
                                      "glTF index accessor out of bounds in: " + path);
                }
                const auto& ind_acc = gltf_asset.accessors[*primitive.indicesAccessor];
                if (ind_acc.type != fastgltf::AccessorType::Scalar ||
                    (ind_acc.count % 3) != 0) {
                    return make_error(ErrorCode::ParseError,
                                      "Invalid glTF index accessor in: " + path);
                }
                const size_t ind_start = mesh.indices.size();
                mesh.indices.resize(ind_start + ind_acc.count);
                bool oob_index = false;
                fastgltf::iterateAccessorWithIndex<u32>(
                    gltf_asset,
                    ind_acc,
                    [&](u32 ind, size_t idx) {
                        if (ind >= pos_acc.count) {
                            oob_index = true;
                            return;
                        }
                        mesh.indices[ind_start + idx] = static_cast<u32>(vert_start + ind);
                    });
                if (oob_index) {
                    return make_error(ErrorCode::ParseError,
                                      "glTF primitive contains out-of-range vertex index in: " + path);
                }
            }

            const u32 prim_index_count = static_cast<u32>(mesh.indices.size()) - prim_first_index;
            if (prim_index_count > 0) {
                if (tan_it == primitive.attributes.end() && uv_it != primitive.attributes.end()) {
                    uv_tangent_submeshes.push_back(static_cast<u32>(mesh.submeshes.size()));
                }
                mesh.submeshes.push_back(SubMesh{
                    .first_index = prim_first_index,
                    .index_count = prim_index_count,
                    .material_index = primitive.materialIndex.has_value() &&
                                              *primitive.materialIndex < scene.materials.size()
                                          ? static_cast<i32>(*primitive.materialIndex)
                                          : -1,
                    .normals_match_winding = norm_it == primitive.attributes.end() ||
                                             normals_match_winding(mesh, prim_first_index),
                });
            }
        }

        if (!uv_tangent_submeshes.empty()) {
            generate_uv_tangents(mesh, uv_tangent_submeshes);
            scene.uv_tangent_primitives += static_cast<u32>(uv_tangent_submeshes.size());
        }
        if (load_options.optimize && !mesh.vertices.empty() && !mesh.indices.empty()) {
            if (auto opt_res = optimize_and_build_meshlets(mesh); !opt_res) {
                return std::unexpected(opt_res.error());
            }
        }
        scene.meshes.push_back(std::move(mesh));
    }
    if (std::ranges::any_of(gltf_asset.extensionsUsed, [](const auto& e) { return e == "MSFT_lod"; })) {
        attach_authored_lods(fs_path, gltf_asset, scene);
    }

    if (scene.instances.empty()) {
        // No scene graph (or no mesh nodes): place every mesh once at the origin.
        for (std::size_t m = 0; m < scene.meshes.size(); ++m) {
            scene.instances.push_back(MeshInstance{.mesh_index = static_cast<u32>(m)});
        }
    }

    return scene;
}

} // namespace yr::asset

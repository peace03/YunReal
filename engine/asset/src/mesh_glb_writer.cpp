// Binary glTF 2.0 writer: one node / mesh / primitive per input mesh (recipes, generated assets).

#include "mesh_glb_internal.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <map>
#include <optional>

namespace yr::asset {

// glTF JSON subset (glaze reflection needs external linkage: no anonymous namespace).
namespace glb_detail {

// glTF JSON subset (field names are the glTF ones).
struct GAccessor {
    u32 bufferView = 0;
    u32 componentType = 5126;
    u64 count = 0;
    std::string type;
    std::optional<std::array<f32, 3>> min;
    std::optional<std::array<f32, 3>> max;
};
struct GBufferView {
    u32 buffer = 0;
    u64 byteOffset = 0;
    u64 byteLength = 0;
    u32 target = 34962;
};
struct GAttributes {
    u32 POSITION = 0;
    u32 NORMAL = 0;
    u32 TANGENT = 0;
    u32 TEXCOORD_0 = 0;
};
struct GPrimitive {
    GAttributes attributes;
    u32 indices = 0;
    u32 material = 0;
    u32 mode = 4;
};
struct GMesh {
    std::string name;
    std::vector<GPrimitive> primitives;
};
struct GNode {
    std::string name;
    u32 mesh = 0;
};
struct GPbr {
    std::array<f32, 4> baseColorFactor{1, 1, 1, 1};
    f32 metallicFactor = 0.0f;
    f32 roughnessFactor = 1.0f;
};
struct GMaterial {
    std::string name;
    GPbr pbrMetallicRoughness;
    std::array<f32, 3> emissiveFactor{0, 0, 0};
    bool doubleSided = false;
    std::optional<std::string> alphaMode;
    std::optional<f32> alphaCutoff;
};
struct GScene {
    std::vector<u32> nodes;
};
struct GBuffer {
    u64 byteLength = 0;
};
struct GAsset {
    std::string version = "2.0";
    std::string generator = "YunReal mesh_recipe";
};
struct GDocument {
    GAsset asset;
    u32 scene = 0;
    std::vector<GScene> scenes;
    std::vector<GNode> nodes;
    std::vector<GMesh> meshes;
    std::vector<GMaterial> materials;
    std::vector<GAccessor> accessors;
    std::vector<GBufferView> bufferViews;
    std::vector<GBuffer> buffers;
};

void append_u32(std::vector<u8>& out, u32 v) {
    for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<u8>((v >> (8 * i)) & 0xFFu));
    }
}

void pad_to_4(std::vector<u8>& out, u8 fill) {
    while (out.size() % 4 != 0) {
        out.push_back(fill);
    }
}

} // namespace glb_detail

Result<GlbExport> write_mesh_glb(std::span<const GlbMesh> meshes, std::span<const GlbMaterial> materials,
                                 u64 max_output_bytes) {
    using namespace glb_detail;
    GDocument doc;
    GlbExport result;
    std::vector<u8> bin;
    for (const GlbMaterial& m : materials) {
        GMaterial out{.name = m.name,
                      .pbrMetallicRoughness = {.baseColorFactor = m.base_color,
                                               .metallicFactor = m.metallic,
                                               .roughnessFactor = m.roughness},
                      .emissiveFactor = m.emissive,
                      .doubleSided = m.double_sided,
                      .alphaMode = std::nullopt,
                      .alphaCutoff = std::nullopt};
        if (m.blend) {
            out.alphaMode = "BLEND";
        } else if (m.alpha_cutoff > 0.0f) {
            out.alphaMode = "MASK";
            out.alphaCutoff = m.alpha_cutoff;
        }
        doc.materials.push_back(std::move(out));
    }
    const auto add_view = [&](const void* data, u64 bytes, u32 target) {
        pad_to_4(bin, 0);
        const u64 offset = bin.size();
        const auto* p = static_cast<const u8*>(data);
        bin.insert(bin.end(), p, p + bytes);
        doc.bufferViews.push_back({.byteOffset = offset, .byteLength = bytes, .target = target});
        return static_cast<u32>(doc.bufferViews.size() - 1);
    };
    const auto add_accessor = [&](GAccessor a) {
        doc.accessors.push_back(std::move(a));
        return static_cast<u32>(doc.accessors.size() - 1);
    };

    doc.scenes.emplace_back();
    for (const GlbMesh& input : meshes) {
        const MeshAsset& mesh = *input.mesh;
        const u64 vcount = mesh.vertices.size();
        std::vector<f32> positions, normals, tangents, uvs;
        positions.reserve(vcount * 3);
        normals.reserve(vcount * 3);
        tangents.reserve(vcount * 4);
        uvs.reserve(vcount * 2);
        std::array<f32, 3> lo{HUGE_VALF, HUGE_VALF, HUGE_VALF};
        std::array<f32, 3> hi{-HUGE_VALF, -HUGE_VALF, -HUGE_VALF};
        for (const Vertex& v : mesh.vertices) {
            positions.insert(positions.end(), v.position.begin(), v.position.end());
            normals.insert(normals.end(), v.normal.begin(), v.normal.end());
            tangents.insert(tangents.end(), v.tangent.begin(), v.tangent.end());
            uvs.insert(uvs.end(), v.uv0.begin(), v.uv0.end());
            for (int a = 0; a < 3; ++a) {
                lo[a] = std::min(lo[a], v.position[a]);
                hi[a] = std::max(hi[a], v.position[a]);
            }
        }
        if (bin.size() + vcount * 48u + mesh.indices.size() * 4u > max_output_bytes) {
            return make_error(ErrorCode::InvalidArgument,
                              std::format("GLB output would exceed {} bytes.", max_output_bytes));
        }
        GPrimitive prim;
        prim.attributes.POSITION = add_accessor(
            {.bufferView = add_view(positions.data(), positions.size() * 4u, 34962), .count = vcount,
             .type = "VEC3", .min = lo, .max = hi});
        prim.attributes.NORMAL = add_accessor(
            {.bufferView = add_view(normals.data(), normals.size() * 4u, 34962), .count = vcount, .type = "VEC3"});
        prim.attributes.TANGENT = add_accessor(
            {.bufferView = add_view(tangents.data(), tangents.size() * 4u, 34962), .count = vcount, .type = "VEC4"});
        prim.attributes.TEXCOORD_0 = add_accessor(
            {.bufferView = add_view(uvs.data(), uvs.size() * 4u, 34962), .count = vcount, .type = "VEC2"});
        prim.indices = add_accessor({.bufferView = add_view(mesh.indices.data(), mesh.indices.size() * 4u, 34963),
                                     .componentType = 5125, .count = mesh.indices.size(), .type = "SCALAR"});
        prim.material = input.material;
        doc.scenes[0].nodes.push_back(static_cast<u32>(doc.nodes.size()));
        doc.nodes.push_back({.name = input.name, .mesh = static_cast<u32>(doc.meshes.size())});
        doc.meshes.push_back({.name = input.name, .primitives = {prim}});
        result.triangle_count += mesh.indices.size() / 3;
        result.vertex_count += vcount;
    }
    if (doc.meshes.empty()) {
        return make_error(ErrorCode::InvalidArgument, "There is no geometry to export.");
    }
    if (doc.materials.empty()) {
        doc.materials.push_back({.name = "default"});
    }
    pad_to_4(bin, 0);
    doc.buffers.push_back({.byteLength = bin.size()});

    std::string json;
    if (glz::write<glz::opts{.skip_null_members = true}>(doc, json)) {
        return make_error(ErrorCode::ParseError, "Failed to serialize glTF JSON.");
    }
    while (json.size() % 4 != 0) {
        json.push_back(' ');
    }
    const u64 total = 12u + 8u + json.size() + 8u + bin.size();
    if (total > max_output_bytes || total > 0xFFFFFFFFull) {
        return make_error(ErrorCode::InvalidArgument,
                          std::format("GLB output would exceed {} bytes.", max_output_bytes));
    }
    std::vector<u8>& out = result.bytes;
    out.reserve(total);
    append_u32(out, 0x46546C67u); // "glTF"
    append_u32(out, 2u);
    append_u32(out, static_cast<u32>(total));
    append_u32(out, static_cast<u32>(json.size()));
    append_u32(out, 0x4E4F534Au); // "JSON"
    out.insert(out.end(), json.begin(), json.end());
    append_u32(out, static_cast<u32>(bin.size()));
    append_u32(out, 0x004E4942u); // "BIN\0"
    out.insert(out.end(), bin.begin(), bin.end());
    result.mesh_count = static_cast<u32>(doc.meshes.size());
    return result;
}

Result<GlbExport> write_recipe_glb(const MeshRecipeModel& model, u64 max_output_bytes) {
    std::vector<GlbMaterial> materials;
    std::map<std::string, u32> material_index;
    for (const RecipeMaterial& m : model.materials) {
        material_index[m.name] = static_cast<u32>(materials.size());
        materials.push_back({.name = m.name, .base_color = m.base_color, .metallic = m.metallic,
                             .roughness = m.roughness, .emissive = m.emissive});
    }
    std::vector<MeshAsset> surfaces;
    surfaces.reserve(model.parts.size()); // GlbMesh points into it
    std::vector<GlbMesh> meshes;
    std::vector<std::string> skipped;
    for (const PartMesh& part : model.parts) {
        if (part.indices.empty()) {
            skipped.push_back(part.name);
            continue;
        }
        const auto mat = material_index.find(part.material);
        if (mat == material_index.end()) {
            return make_error(ErrorCode::InvalidArgument, "Unknown material for part: " + part.name);
        }
        surfaces.push_back(build_surface_mesh(part, model.hard_angle_deg, model.uv_scale));
        meshes.push_back({.name = part.name, .mesh = &surfaces.back(), .material = mat->second});
    }
    auto result = write_mesh_glb(meshes, materials, max_output_bytes);
    if (result) {
        result->skipped_parts = std::move(skipped);
    }
    return result;
}

} // namespace yr::asset

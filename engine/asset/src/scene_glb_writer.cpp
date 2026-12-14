// Binary glTF 2.0 writer for a loaded SceneAsset (asset importer processing output).

#include "scene_glb_internal.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <optional>

namespace yr::asset {

// glTF JSON subset (field names are the glTF ones; glaze reflection needs external linkage).
namespace scene_glb_detail {

struct SAccessor {
    u32 bufferView = 0;
    u32 componentType = 5126;
    std::optional<bool> normalized;
    u64 count = 0;
    std::string type;
    std::optional<std::array<f32, 3>> min;
    std::optional<std::array<f32, 3>> max;
};
struct SBufferView {
    u32 buffer = 0;
    u64 byteOffset = 0;
    u64 byteLength = 0;
    u32 target = 34962;
};
struct SAttributes {
    u32 POSITION = 0;
    u32 NORMAL = 0;
    u32 TANGENT = 0;
    u32 TEXCOORD_0 = 0;
    std::optional<u32> COLOR_0;
};
struct SPrimitive {
    SAttributes attributes;
    u32 indices = 0;
    std::optional<u32> material;
    u32 mode = 4;
};
struct SMesh {
    std::string name;
    std::vector<SPrimitive> primitives;
};
struct SNode {
    std::string name;
    u32 mesh = 0;
    std::optional<std::array<f32, 16>> matrix;
};
struct STexRef {
    u32 index = 0;
};
struct SPbr {
    std::array<f32, 4> baseColorFactor{1, 1, 1, 1};
    f32 metallicFactor = 1.0f;
    f32 roughnessFactor = 1.0f;
    std::optional<STexRef> baseColorTexture;
    std::optional<STexRef> metallicRoughnessTexture;
};
struct SEmissiveStrength {
    f32 emissiveStrength = 1.0f;
};
struct STransmission {
    f32 transmissionFactor = 0.0f;
};
struct SIor {
    f32 ior = 1.5f;
};
struct SVolume {
    f32 attenuationDistance = 1.0f;
};
struct SMaterialExtensions {
    std::optional<SEmissiveStrength> KHR_materials_emissive_strength;
    std::optional<STransmission> KHR_materials_transmission;
    std::optional<SIor> KHR_materials_ior;
    std::optional<SVolume> KHR_materials_volume;
};
struct SMaterial {
    std::string name;
    SPbr pbrMetallicRoughness;
    std::optional<STexRef> normalTexture;
    std::optional<STexRef> occlusionTexture;
    std::optional<STexRef> emissiveTexture;
    std::array<f32, 3> emissiveFactor{0, 0, 0};
    bool doubleSided = false;
    std::optional<std::string> alphaMode;
    std::optional<f32> alphaCutoff;
    std::optional<SMaterialExtensions> extensions;
};
struct SImage {
    std::string uri;
};
struct STexture {
    u32 sampler = 0;
    u32 source = 0;
};
struct SSampler {
    u32 magFilter = 9729;  // LINEAR
    u32 minFilter = 9987;  // LINEAR_MIPMAP_LINEAR
    u32 wrapS = 10497;     // REPEAT
    u32 wrapT = 10497;
};
struct SScene {
    std::vector<u32> nodes;
};
struct SBuffer {
    u64 byteLength = 0;
};
struct SAsset {
    std::string version = "2.0";
    std::string generator = "YunReal asset importer";
};
/// glTF arrays must not be empty when present: optional ones are omitted instead.
template <class T>
using OptList = std::optional<std::vector<T>>;

struct SDocument {
    SAsset asset;
    OptList<std::string> extensionsUsed;
    u32 scene = 0;
    std::vector<SScene> scenes;
    std::vector<SNode> nodes;
    std::vector<SMesh> meshes;
    OptList<SMaterial> materials;
    OptList<STexture> textures;
    OptList<SImage> images;
    OptList<SSampler> samplers;
    std::vector<SAccessor> accessors;
    std::vector<SBufferView> bufferViews;
    std::vector<SBuffer> buffers;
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

} // namespace scene_glb_detail

Result<std::vector<u8>> write_scene_glb(const SceneAsset& scene, u64 max_output_bytes) {
    using namespace scene_glb_detail;
    SDocument doc;
    std::vector<std::string> extensions_used;
    std::vector<SMaterial> materials;
    std::vector<STexture> textures;
    std::vector<SImage> images;
    std::vector<u8> bin;
    std::map<std::string, u32> image_index;
    const auto texture = [&](const std::string& uri) -> std::optional<STexRef> {
        if (uri.empty()) {
            return std::nullopt;
        }
        auto [it, inserted] = image_index.emplace(uri, static_cast<u32>(images.size()));
        if (inserted) {
            images.push_back({.uri = uri});
            textures.push_back({.sampler = 0, .source = it->second});
        }
        return STexRef{.index = it->second};
    };
    const auto use_extension = [&](const char* name) {
        if (std::ranges::find(extensions_used, name) == extensions_used.end()) {
            extensions_used.emplace_back(name);
        }
    };

    for (const MaterialAsset& m : scene.materials) {
        SMaterial out{.name = m.name,
                      .pbrMetallicRoughness = {.baseColorFactor = m.base_color_factor,
                                               .metallicFactor = m.metallic_factor,
                                               .roughnessFactor = m.roughness_factor,
                                               .baseColorTexture = texture(m.base_color_texture),
                                               .metallicRoughnessTexture = texture(m.metallic_roughness_texture)},
                      .normalTexture = texture(m.normal_texture),
                      .occlusionTexture = texture(m.occlusion_texture),
                      .emissiveTexture = texture(m.emissive_texture),
                      .emissiveFactor = m.emissive_factor,
                      .doubleSided = m.double_sided};
        SMaterialExtensions ext;
        // glTF caps emissiveFactor at 1: the rest goes to KHR_materials_emissive_strength.
        const f32 peak = std::max({m.emissive_factor[0], m.emissive_factor[1], m.emissive_factor[2]});
        if (peak > 1.0f) {
            for (f32& c : out.emissiveFactor) {
                c /= peak;
            }
            ext.KHR_materials_emissive_strength = SEmissiveStrength{.emissiveStrength = peak};
            use_extension("KHR_materials_emissive_strength");
        }
        if (m.transmission > 0.0f) {
            ext.KHR_materials_transmission = STransmission{.transmissionFactor = m.transmission};
            ext.KHR_materials_volume = SVolume{.attenuationDistance = m.absorption_distance};
            use_extension("KHR_materials_transmission");
            use_extension("KHR_materials_volume");
        }
        if (m.ior != 1.5f) {
            ext.KHR_materials_ior = SIor{.ior = m.ior};
            use_extension("KHR_materials_ior");
        }
        if (ext.KHR_materials_emissive_strength || ext.KHR_materials_transmission || ext.KHR_materials_ior) {
            out.extensions = ext;
        }
        if (m.alpha_cutoff > 0.0f) {
            out.alphaMode = "MASK";
            out.alphaCutoff = m.alpha_cutoff;
        } else if (m.transparent && m.transmission <= 0.0f) {
            out.alphaMode = "BLEND";
        }
        materials.push_back(std::move(out));
    }
    const usize material_count = materials.size();
    const auto non_empty = []<class T>(std::vector<T>& v) { return v.empty() ? OptList<T>{} : OptList<T>{std::move(v)}; };
    if (!images.empty()) {
        doc.samplers = std::vector<SSampler>(1);
    }
    doc.extensionsUsed = non_empty(extensions_used);
    doc.materials = non_empty(materials);
    doc.textures = non_empty(textures);
    doc.images = non_empty(images);

    const auto add_view = [&](const void* data, u64 bytes, u32 target) {
        pad_to_4(bin, 0);
        const u64 offset = bin.size();
        const auto* p = static_cast<const u8*>(data);
        bin.insert(bin.end(), p, p + bytes);
        doc.bufferViews.push_back({.byteOffset = offset, .byteLength = bytes, .target = target});
        return static_cast<u32>(doc.bufferViews.size() - 1);
    };
    const auto add_accessor = [&](SAccessor a) {
        doc.accessors.push_back(std::move(a));
        return static_cast<u32>(doc.accessors.size() - 1);
    };

    std::vector<std::optional<u32>> mesh_slot(scene.meshes.size());
    for (usize mi = 0; mi < scene.meshes.size(); ++mi) {
        const MeshAsset& mesh = scene.meshes[mi];
        const u64 vcount = mesh.vertices.size();
        if (vcount == 0 || mesh.indices.empty()) {
            continue;
        }
        const bool colors = mesh.colors.size() == vcount;
        if (bin.size() + vcount * (48u + (colors ? 4u : 0u)) + mesh.indices.size() * 4u > max_output_bytes) {
            return make_error(ErrorCode::InvalidArgument,
                              std::format("GLB output would exceed {} bytes.", max_output_bytes));
        }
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
        SAttributes at;
        at.POSITION = add_accessor({.bufferView = add_view(positions.data(), positions.size() * 4u, 34962),
                                    .count = vcount, .type = "VEC3", .min = lo, .max = hi});
        at.NORMAL = add_accessor(
            {.bufferView = add_view(normals.data(), normals.size() * 4u, 34962), .count = vcount, .type = "VEC3"});
        at.TANGENT = add_accessor(
            {.bufferView = add_view(tangents.data(), tangents.size() * 4u, 34962), .count = vcount, .type = "VEC4"});
        at.TEXCOORD_0 = add_accessor(
            {.bufferView = add_view(uvs.data(), uvs.size() * 4u, 34962), .count = vcount, .type = "VEC2"});
        if (colors) {
            at.COLOR_0 = add_accessor({.bufferView = add_view(mesh.colors.data(), vcount * 4u, 34962),
                                       .componentType = 5121, .normalized = true, .count = vcount, .type = "VEC4"});
        }
        std::vector<SubMesh> ranges = mesh.submeshes;
        if (ranges.empty()) {
            ranges.push_back({.first_index = 0, .index_count = static_cast<u32>(mesh.indices.size())});
        }
        SMesh out{.name = mesh.name};
        for (const SubMesh& r : ranges) {
            if (r.index_count == 0 || static_cast<usize>(r.first_index) + r.index_count > mesh.indices.size()) {
                continue;
            }
            SPrimitive prim{.attributes = at};
            prim.indices = add_accessor({.bufferView = add_view(mesh.indices.data() + r.first_index,
                                                                u64{r.index_count} * 4u, 34963),
                                         .componentType = 5125, .count = r.index_count, .type = "SCALAR"});
            if (r.material_index >= 0 && static_cast<usize>(r.material_index) < material_count) {
                prim.material = static_cast<u32>(r.material_index);
            }
            out.primitives.push_back(std::move(prim));
        }
        if (out.primitives.empty()) {
            continue;
        }
        mesh_slot[mi] = static_cast<u32>(doc.meshes.size());
        doc.meshes.push_back(std::move(out));
    }
    doc.scenes.emplace_back();
    constexpr std::array<f32, 16> kIdentity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    for (const MeshInstance& inst : scene.instances) {
        if (inst.mesh_index >= mesh_slot.size() || !mesh_slot[inst.mesh_index]) {
            continue;
        }
        doc.scenes[0].nodes.push_back(static_cast<u32>(doc.nodes.size()));
        doc.nodes.push_back({.name = inst.node_name.empty() ? scene.meshes[inst.mesh_index].name : inst.node_name,
                             .mesh = *mesh_slot[inst.mesh_index],
                             .matrix = inst.world == kIdentity ? std::nullopt : std::optional(inst.world)});
    }
    if (doc.meshes.empty() || doc.nodes.empty()) {
        return make_error(ErrorCode::InvalidArgument, "There is no geometry to export.");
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
    std::vector<u8> out;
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
    return out;
}

} // namespace yr::asset

#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <span>
#include <string>
#include <vector>

namespace yr::asset {

struct Vertex {
    std::array<f32, 3> position{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> normal{0.0f, 1.0f, 0.0f};
    std::array<f32, 4> tangent{1.0f, 0.0f, 0.0f, 1.0f};
    std::array<f32, 2> uv0{0.0f, 0.0f};
};

struct MeshletDesc {
    u32 vertex_offset = 0;
    u32 triangle_offset = 0;
    u32 vertex_count = 0;
    u32 triangle_count = 0;
    std::array<f32, 4> bounding_sphere{0.0f, 0.0f, 0.0f, 0.0f};
};

/// One glTF primitive inside a merged MeshAsset: a contiguous index range drawn with one material.
struct SubMesh {
    u32 first_index = 0;
    u32 index_count = 0;
    i32 material_index = -1; // into SceneAsset::materials, -1 = default material
    /// false = authored vertex normals contradict the triangle winding (inverted lathes, spherical
    /// foliage normals): the winding must not drive back-face culling or normal flipping.
    bool normals_match_winding = true;
};

inline constexpr u32 kMeshLodCount = 3; ///< LOD0 (source), LOD1 (middle), LOD2 (far)

struct LodRange {
    u32 first_index = 0;
    u32 index_count = 0;
};

using LodRanges = std::array<LodRange, kMeshLodCount>;

/// Simplified index ranges of a MeshAsset. The GPU index buffer is `mesh.indices` followed by `indices`,
/// and every range addresses that concatenation; likewise the vertex buffer is `mesh.vertices` followed
/// by `vertices`. Keeping them apart leaves MeshAsset::vertices LOD0 only (colliders, bounds, ray tracing).
struct MeshLods {
    std::vector<Vertex> vertices; ///< authored LODs only; generated LODs reuse the LOD0 vertices
    std::vector<u32> indices;     ///< LOD1 / LOD2 indices only
    std::vector<LodRanges> parts; ///< one per submesh (one for a mesh without submeshes); empty = no LODs
};

struct MeshAsset {
    std::string name;
    std::vector<Vertex> vertices;
    std::vector<u32> indices;
    std::vector<MeshletDesc> meshlets;
    /// Per-primitive ranges (glTF). Empty for procedural meshes = one range, default material.
    std::vector<SubMesh> submeshes;
    /// glTF COLOR_0 as packed RGBA8 (R lowest byte), parallel to `vertices`; empty when no
    /// primitive has vertex colors (primitives without COLOR_0 then read 0xFF000000:
    /// zero flutter/jitter/phase, thickness 1).
    std::vector<u32> colors;
    /// Authored LODs (glTF MSFT_lod on the mesh's node; vertex colors are not kept); empty = generated at load.
    MeshLods lods;
};

struct MaterialAsset {
    std::string name;
    std::string shader = "pbr_standard";
    std::array<f32, 4> base_color_factor{1.0f, 1.0f, 1.0f, 1.0f};
    f32 metallic_factor = 1.0f;
    f32 roughness_factor = 1.0f;
    std::string base_color_texture;
    std::string normal_texture;
    std::string metallic_roughness_texture;
    std::string emissive_texture;
    std::string occlusion_texture;
    /// Linear HDR radiance: glTF emissiveFactor x KHR_materials_emissive_strength (may exceed 1).
    std::array<f32, 3> emissive_factor{0.0f, 0.0f, 0.0f};
    /// glTF alphaMode MASK cutoff; 0 = opaque (alpha ignored).
    f32 alpha_cutoff = 0.0f;
    /// glTF alphaMode BLEND (or transmission > 0): drawn by the transparent forward pass.
    bool transparent = false;
    /// KHR_materials_transmission factor (0 = opaque surface, 1 = clear glass).
    f32 transmission = 0.0f;
    /// KHR_materials_ior index of refraction.
    f32 ior = 1.5f;
    /// KHR_materials_volume attenuationDistance (meters): base color is reached after this path.
    f32 absorption_distance = 4.0f;
    /// glTF doubleSided (renderer default: no back-face culling).
    bool double_sided = true;
};

/// Encoded image bytes embedded in a glTF/GLB (bufferView or data URI); `name` is the key
/// that material texture fields refer to.
struct EmbeddedImage {
    std::string name;
    std::vector<u8> bytes;
};

/// One placement of a glTF mesh: the default scene's node world transform (column-major 4x4).
/// A mesh used by several nodes yields several instances that share its vertex data.
struct MeshInstance {
    u32 mesh_index = 0;
    std::string node_name; ///< glTF node name (empty without a scene graph)
    std::array<f32, 16> world{1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
                              0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
};

struct SceneAsset {
    std::string source_path;
    std::vector<MeshAsset> meshes;
    std::vector<MaterialAsset> materials;
    /// Default-scene node placements. Without scene nodes: one identity instance per mesh.
    std::vector<MeshInstance> instances;
    std::vector<EmbeddedImage> embedded_images;
    /// Primitives without TANGENT whose tangents were generated from TEXCOORD_0 (glTF convention,
    /// split at mirrored UV seams) instead of an arbitrary vector orthogonal to the normal.
    u32 uv_tangent_primitives = 0;
    /// Primitives whose TEXCOORD_0 had a material's KHR_texture_transform baked in.
    u32 texture_transform_primitives = 0;
    /// Load notes that do not stop the load (e.g. per-texture transforms that could not all be baked).
    std::vector<std::string> warnings;
};

/// Loads glTF 2.0 assets via fastgltf + meshoptimizer in Phase 1.
[[nodiscard]] Result<SceneAsset> load_gltf_scene(const std::string& path);

struct GltfLoadOptions {
    /// false = keep the file's vertex / index order and skip optimize_and_build_meshlets (no
    /// meshlets): the "before" of the item 211 vertex cache / overdraw measurements.
    bool optimize = true;
};
[[nodiscard]] Result<SceneAsset> load_gltf_scene(const std::string& path, const GltfLoadOptions& options);

/// Generates a unit procedural cube with normals, tangents, and UVs.
[[nodiscard]] MeshAsset create_procedural_cube(f32 size = 1.0f);

/// Generates a UV sphere mesh with normals, tangents, and UVs.
[[nodiscard]] MeshAsset create_procedural_uv_sphere(f32 radius = 0.5f,
                                                    u32 rings = 24,
                                                    u32 sectors = 32);

/// Item 195: capped cylinder along +Y (radius, y in [-height/2, height/2]) with smooth sides,
/// flat caps, normals, tangents and UVs ("procedural://cylinder": radius 0.5, height 1).
[[nodiscard]] MeshAsset create_procedural_cylinder(f32 radius = 0.5f, f32 height = 1.0f, u32 sectors = 16);

/// Per-vertex glTF-convention tangents from TEXCOORD_0 (meshoptimizer, MikkTSpace-like per-corner
/// tangents): B = cross(N, T) * w points up the image (normal-map green +Y). Vertices whose corners
/// disagree (mirrored UV seams) are split; `colors` stay parallel. `submeshes` lists the ranges
/// to fill (empty = every index); other corners keep their tangents. Index positions do not move,
/// so submesh ranges stay valid; vertex order changes.
void generate_uv_tangents(MeshAsset& mesh, std::span<const u32> submeshes = {});

/// Optimizes vertex/index cache order and builds meshlet descriptors via meshoptimizer.
[[nodiscard]] Result<void> optimize_and_build_meshlets(MeshAsset& mesh);

} // namespace yr::asset

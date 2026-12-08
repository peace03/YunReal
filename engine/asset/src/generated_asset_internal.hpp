#pragma once

// Input checks (generated_asset_input.cpp) and geometry processing (generated_asset_mesh.cpp) of
// the generated-asset bridge.

#include "yunreal/asset/generated_asset.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/asset/mesh_loader.hpp"

#include <filesystem>
#include <string_view>
#include <vector>

namespace yr::asset::generated_detail {

[[nodiscard]] std::filesystem::path from_utf8(std::string_view utf8);
[[nodiscard]] std::string to_utf8(const std::filesystem::path& path);

/// What the glTF JSON declares, gathered before the real loader touches the file.
struct GlbInfo {
    bool all_normals = true;  ///< every primitive has NORMAL
    bool all_tangents = true; ///< every primitive has TANGENT
    bool all_uvs = true;      ///< every primitive has TEXCOORD_0
    std::vector<std::string> warnings;
};

/// Rejects anything but a self-contained .glb of at most kMaxGeneratedInputBytes: external
/// buffers, WebP, image URIs outside the file's folder (after links are resolved) and meshes
/// larger than kMaxGeneratedTriangles.
[[nodiscard]] Result<GlbInfo> inspect_glb(const std::filesystem::path& path);

[[nodiscard]] Result<std::vector<u8>> read_texture_file(const std::filesystem::path& path);
/// PNG / JPEG bytes (magic and extent checked before decoding) to RGBA8.
[[nodiscard]] Result<ImageRgba8> decode_texture_bytes(const std::vector<u8>& bytes, const std::string& what);

/// All placed meshes merged into one, node transforms baked in (mirrored nodes flip the winding).
/// `material_index` receives the single material used (-1 = none); several are an error.
/// `has_colors` reports vertex colors, which are not carried over.
[[nodiscard]] Result<MeshAsset> merge_instances(const SceneAsset& scene, i32& material_index, bool& has_colors);

/// True when every normal is finite and roughly unit length.
[[nodiscard]] bool normals_valid(const MeshAsset& mesh) noexcept;
/// Smooth area-weighted normals, shared across UV seams.
void generate_normals(MeshAsset& mesh);
/// glTF-convention tangents (meshoptimizer), splitting vertices at mirrored UV seams.
void generate_tangents(MeshAsset& mesh);
/// Brings the mesh to at most `max_triangles` when the topology allows it; returns the error.
/// `crossed_seams` reports that UV seams had to be collapsed to get closer to the budget.
[[nodiscard]] f32 simplify_to_budget(MeshAsset& mesh, u32 max_triangles, bool& crossed_seams);
[[nodiscard]] GeneratedMeshStats mesh_stats(const MeshAsset& mesh);

} // namespace yr::asset::generated_detail

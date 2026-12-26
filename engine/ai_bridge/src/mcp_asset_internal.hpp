#pragma once

// Types and helpers shared by the asset.import / material.write / asset.apply implementation files.

#include "mcp_tool_paths.hpp"

#include <glaze/glaze.hpp>

#include <array>
#include <initializer_list>
#include <map>
#include <optional>

namespace yr::ai_bridge::asset_tools_detail {

namespace fs = std::filesystem;
using tool_paths::from_utf8;
using tool_paths::has_suffix;
using tool_paths::to_utf8;

/// Largest single file asset.* reads, writes or decodes from base64.
inline constexpr std::uintmax_t kMaxAssetBytes = 256u * 1024u * 1024u;
/// Largest sum of the files of one import (a model with its buffers and images).
inline constexpr std::uintmax_t kMaxImportBytes = 2u * kMaxAssetBytes;

/// Formats of the runtime texture loader: stb_image LDR images and BC5 / BC7 DDS. .hdr is an
/// environment map, not a texture.
inline constexpr std::initializer_list<std::string_view> kTextureSuffixes = {
    ".png", ".jpg", ".jpeg", ".tga", ".bmp", ".dds"};

/// Length of the padded base64 text of `bytes` bytes.
[[nodiscard]] constexpr std::uintmax_t base64_length(std::uintmax_t bytes) {
    return (bytes + 2u) / 3u * 4u;
}

/// material.write `uv_transform` / asset.import `process.material_uv_transforms` (glTF KHR_texture_transform fields; rotation in radians).
struct MaterialUvTransformParams {
    std::array<f64, 2> offset{0.0, 0.0};
    std::array<f64, 2> scale{1.0, 1.0};
    f64 rotation = 0.0;
};

/// asset.import `process` (models only): yr::asset::AssetProcessOptions field for field.
struct ImportProcessParams {
    std::vector<std::string> include_nodes;
    f32 card_keep_ratio = 1.0f;
    u32 card_target_count = 0;
    f32 card_grow = 0.0f;
    u32 card_seed = 1;
    std::vector<std::string> card_materials;
    f32 simplify_ratio = 1.0f;
    std::vector<std::string> exclude_materials;
    std::string vertex_colors = "keep";
    bool alpha_to_mask = false;
    f32 alpha_cutoff = 0.5f;
    std::map<std::string, std::string> alpha_maps; ///< material -> image relative to the source glTF folder
    bool auto_alpha_maps = false;
    std::map<std::string, std::string> material_alpha_modes;                ///< material -> OPAQUE | MASK | BLEND
    std::map<std::string, MaterialUvTransformParams> material_uv_transforms; ///< material -> baked UV transform
};

struct ImportParams {
    std::string source_path;
    std::string data_base64;
    std::string file_name;
    std::string dest_dir;
    bool generate_prefab = true;
    f32 target_height_meters = 0.0f;
    std::optional<ImportProcessParams> process;
};

struct ImportResponse {
    bool ok = true;
    std::string kind; ///< "texture" | "model" | "environment"
    std::string path; ///< scene-relative: use it in material.write / asset.apply
    std::vector<std::string> written; ///< files created by this call (empty = already imported)
    std::optional<std::string> prefab_path;
    u32 mesh_count = 0;
    u64 triangle_count = 0;
    /// Loader work on the source: primitives given UV tangents / with KHR_texture_transform baked.
    u32 uv_tangent_primitives = 0;
    u32 texture_transform_primitives = 0;
    /// With `process`: the processed mesh the prefab references, and what processing did.
    std::optional<std::string> processed_mesh_path;
    u64 processed_triangle_count = 0;
    u64 cards_before = 0;
    u64 cards_after = 0;
    u32 alpha_maps_merged = 0;
    u32 materials_made_mask = 0;
    std::vector<std::string> warnings;
};

struct MaterialParams {
    std::string material_path;
    /// "OPAQUE" | "MASK" | "BLEND"; "" removes the override (the mesh's own glTF alphaMode).
    std::optional<std::string> alpha_mode;
    /// MASK cutoff in (0, 1]; a negative value removes it.
    std::optional<f64> alpha_cutoff;
    /// UV transform of every slot but the detail layer; reset = true removes it.
    std::optional<MaterialUvTransformParams> uv_transform;
    bool reset_uv_transform = false;
    std::optional<std::map<std::string, std::optional<std::string>>> textures;
    std::optional<std::vector<f64>> base_color_factor;
    std::optional<f64> metallic_factor;
    std::optional<f64> roughness_factor;
    std::optional<std::vector<f64>> emissive_factor;
    /// Per-placement albedo / roughness offsets of GPU-instanced draws, [0, 1]; 0 = off.
    std::optional<f64> per_instance_variation;
    std::optional<bool> double_sided;
    std::optional<std::map<std::string, f64>> scalars;
    std::optional<std::map<std::string, std::vector<f64>>> vectors;
    bool merge = true;
};

struct MaterialResponse {
    bool ok = true;
    std::string material_path; ///< scene-relative
    bool created = false;
    std::vector<std::string> entities; ///< live entities already rendering with it
    std::vector<AssetWarning> warnings;
};

struct ApplyParams {
    std::string entity_id;
    std::optional<std::string> mesh;
    std::optional<std::string> material;
};

struct ApplyResponse {
    bool ok = true;
    std::string entity_id;
    std::optional<std::string> mesh;
    std::optional<std::string> material;
    std::vector<AssetWarning> warnings;
};

struct ConvertParams {
    std::string source_path;
    std::string dest_dir;
    std::string name;
    u32 max_triangles = 30000;
    std::optional<std::map<std::string, std::string>> textures; ///< slot -> .png / .jpg override
    bool generate_prefab = true;
    f32 target_height_meters = 0.0f;
    bool overwrite = false;
};

template <class T>
[[nodiscard]] Result<T> parse_params(std::string_view json, std::string_view tool) {
    T value{};
    if (auto ec = glz::read_json(value, json); ec) {
        return make_error(ErrorCode::ParseError,
                          "Failed to parse " + std::string(tool) + " parameters.",
                          glz::format_error(ec, json));
    }
    return value;
}

template <class T>
[[nodiscard]] Result<std::string> to_json(const T& value) {
    std::string out;
    if (glz::write_json(value, out)) {
        return make_error(ErrorCode::ParseError, "Failed to serialize MCP tool response.");
    }
    return out;
}

// ---- mcp_asset_validation.cpp ---------------------------------------------------------------

[[nodiscard]] Result<std::string> read_file(const fs::path& path);
/// The form stored in scene / material files: relative to the scene folder when possible.
[[nodiscard]] std::string scene_relative(const fs::path& resolved, const fs::path& scene_dir);
[[nodiscard]] fs::path base_dir(const fs::path& scene_dir);
/// Confines `path` (relative = to the scene folder) and requires one of `suffixes` both as given
/// and after links are resolved.
[[nodiscard]] Result<fs::path> checked_path(const McpEngineHooks& hooks,
                                            const fs::path& scene_dir,
                                            const std::string& path,
                                            std::initializer_list<std::string_view> suffixes,
                                            std::string_view what);
/// Relative input is stored as given; absolute input is rebased onto the scene folder.
[[nodiscard]] std::string stored_form(const std::string& input,
                                      const fs::path& resolved,
                                      const fs::path& scene_dir);
/// Strict RFC 4648: padded, no whitespace, unused bits zero. The size limit is checked before
/// anything is allocated.
[[nodiscard]] Result<std::string> decode_base64(std::string_view in, std::uintmax_t max_bytes);
/// Rejects bytes that are not what the name says: a decodable LDR image (a renamed .hdr decodes
/// too, so by magic) or, for .dds, a complete BC5 / BC7 DDS.
[[nodiscard]] Result<void> check_texture(std::string_view bytes, const std::string& name);
/// One safe file name: no separators, drive letters, "..", leading '.' or shell metacharacters.
[[nodiscard]] bool is_safe_file_name(std::string_view name);
[[nodiscard]] std::string percent_decode(std::string_view uri);
/// External file URIs (buffers, images) of a .gltf document or a .glb JSON chunk.
[[nodiscard]] Result<std::vector<std::string>> gltf_uris(const std::string& bytes, bool binary);

// ---- tool implementations (mcp_asset_import.cpp, mcp_asset_material.cpp) --------------------

[[nodiscard]] Result<std::string> import_asset(const McpEngineHooks& hooks,
                                               const fs::path& scene_dir,
                                               const ImportParams& p);
/// Item 195 (mcp_asset_condition.cpp).
[[nodiscard]] Result<std::string> condition_asset_tool(const McpEngineHooks& hooks, const fs::path& scene_dir,
                                                       std::string_view params_json);
[[nodiscard]] Result<std::string> convert_generated(const McpEngineHooks& hooks,
                                                    const fs::path& scene_dir,
                                                    const ConvertParams& p);
[[nodiscard]] Result<std::string> write_material(const McpEngineHooks& hooks,
                                                 const fs::path& scene_dir,
                                                 const MaterialParams& p);
[[nodiscard]] Result<std::string> apply_asset(const McpEngineHooks& hooks,
                                              const fs::path& scene_dir,
                                              ApplyParams p);

} // namespace yr::ai_bridge::asset_tools_detail

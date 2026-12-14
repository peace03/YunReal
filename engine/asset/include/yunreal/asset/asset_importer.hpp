#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace yr::asset {

/// What happens to glTF COLOR_0 in the processed mesh. Foliage reads COLOR_0 as wind weights
/// (R branch sway, G leaf flutter, B phase, A thickness), so scan colors (AO, tint) must not reach it.
enum class VertexColorMode : u8 {
    Keep,      ///< as authored
    Drop,      ///< removed: foliage falls back to procedural wind weights (height, axis distance)
    WindTree,  ///< replaced by tree wind weights: cards flutter with a per-card phase, wood sways
    WindPlant, ///< replaced by low-plant wind weights: everything sways with height
};

/// "keep" | "drop" | "wind_tree" | "wind_plant".
[[nodiscard]] Result<VertexColorMode> parse_vertex_color_mode(std::string_view text);

/// UV transform of one material, glTF KHR_texture_transform fields (rotation in radians).
struct MaterialUvTransform {
    std::array<f32, 2> offset{0.0f, 0.0f};
    std::array<f32, 2> scale{1.0f, 1.0f};
    f32 rotation = 0.0f;
};

/// Affine form u' = [0] u + [1] v + [4], v' = [2] u + [3] v + [5] (T * R * S, as glTF); error when
/// a value is not finite or a scale is 0.
[[nodiscard]] Result<std::array<f32, 6>> uv_transform_matrix(const MaterialUvTransform& t);

/// Optional mesh / material processing. Anything but the defaults makes the importer write a
/// processed `<prefab_name>.processed.glb` (geometry, tangents and baked texture transforms) next to
/// the prefab, plus merged RGBA textures, and point the prefab at it. Deterministic. With
/// align_bottom_pivot the processed mesh is moved so its base (XZ mean of the lowest 5 % of the
/// vertices, lowest Y) is the origin, as a foliage species mesh needs; the prefab then adds no pivot.
struct AssetProcessOptions {
    /// Only these glTF nodes are kept (e.g. one tree of a multi-variant file); empty = all.
    std::vector<std::string> include_nodes;
    /// Leaf-card thinning in card materials: share of cards (connected triangle islands) kept; 1 = off.
    f32 card_keep_ratio = 1.0f;
    /// > 0: keep exactly this many cards per card mesh instead of the ratio.
    u32 card_target_count = 0;
    /// Scale of each kept card about its centre; 0 = auto: sqrt(cards / kept), at most 3 (holds
    /// canopy coverage).
    f32 card_grow = 0.0f;
    u32 card_seed = 1;
    /// Materials whose primitives are leaf cards; empty = every alpha-tested (MASK) material after
    /// the alpha steps below.
    std::vector<std::string> card_materials;
    /// (0, 1]: meshoptimizer simplification of the other (solid) primitives to this share of their
    /// triangles; 1 = off.
    f32 simplify_ratio = 1.0f;
    /// Materials whose primitives are dropped (e.g. dead branches in a distant LOD).
    std::vector<std::string> exclude_materials;
    VertexColorMode vertex_colors = VertexColorMode::Keep;
    /// BLEND materials become alpha-tested MASK (foliage G-buffer + TAA alpha-to-coverage instead of
    /// the transparent forward pass). Materials that receive an alpha map always become MASK.
    bool alpha_to_mask = false;
    /// Cutoff of materials made MASK here. Texture mips keep coverage at 0.5 and the foliage
    /// alpha-to-coverage test reads alpha against 0.5 too, so another cutoff is folded into the
    /// written texture (alpha remapped so `alpha_cutoff` lands on 0.5) and the material says 0.5.
    f32 alpha_cutoff = 0.5f;
    /// Material name -> separate alpha (opacity) image, merged into the base color as RGBA PNG.
    /// Relative paths are relative to the source glTF folder.
    std::map<std::string, std::string> alpha_maps;
    /// Also find alpha maps next to each base color image by name (alpha_map_candidates).
    bool auto_alpha_maps = false;
    /// Material name -> glTF alphaMode written to the processed .glb ("OPAQUE" | "MASK" | "BLEND"),
    /// applied after the alpha steps above; MASK without a cutoff takes alpha_cutoff.
    std::map<std::string, std::string> material_alpha_modes;
    /// Material name -> UV transform baked into TEXCOORD_0 of its primitives (tangents follow), like
    /// the loader bakes KHR_texture_transform: e.g. one region of a texture atlas. Vertices shared
    /// with other materials are split, so only this material's primitives move.
    std::map<std::string, MaterialUvTransform> material_uv_transforms;
};

/// Sibling file names that may hold the separate alpha of the base color image `image_uri`
/// (e.g. `x_diff_2k.jpg` -> `x_alpha_2k.png`), most specific first; relative to the same folder.
[[nodiscard]] std::vector<std::string> alpha_map_candidates(std::string_view image_uri);

struct AssetImportOptions {
    std::string source_gltf_path;
    std::string output_dir;
    std::string prefab_name; // empty = source file stem
    f32 target_height_meters = 0.0f; // > 0: uniform scale so model height equals this; 0: keep scale 1
    bool align_bottom_pivot = true;  // min_y -> 0, XZ center -> 0
    bool generate_collider = true;
    std::string material_path; // MeshRenderer.material as written in the prefab; empty = none
    AssetProcessOptions process;
};

struct AssetImportReport {
    std::string source_path;
    std::string prefab_path;
    u32 mesh_count = 0;
    u64 vertex_count = 0;
    u64 triangle_count = 0;
    u32 material_count = 0;
    std::array<f32, 3> raw_bounds_min{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> raw_bounds_max{0.0f, 0.0f, 0.0f};
    f32 computed_scale = 1.0f;
    std::array<f32, 3> pivot_offset{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> collider_half_extents{0.0f, 0.0f, 0.0f};
    /// Collider child entity local position (meters); matches the mesh AABB center after pivot alignment.
    std::array<f32, 3> collider_center_offset{0.0f, 0.0f, 0.0f};
    /// Loader work done on the source (see SceneAsset): UV tangents, baked KHR_texture_transform.
    u32 uv_tangent_primitives = 0;
    u32 texture_transform_primitives = 0;
    /// Processing (AssetProcessOptions); empty / zero when nothing was processed.
    std::string processed_mesh_path; ///< the mesh the prefab references
    u64 processed_triangle_count = 0;
    u64 cards_before = 0;
    u64 cards_after = 0;
    f32 card_grow = 1.0f;
    u32 alpha_maps_merged = 0;
    u32 materials_made_mask = 0;
    /// Files this import wrote into output_dir (file names), the prefab and report included.
    std::vector<std::string> written_files;
    std::vector<std::string> warnings;
};

/// Imports a glTF/GLB: computes world AABB, meter-scale normalization, bottom pivot and box collider,
/// then writes `<prefab_name>.yun.prefab.json` and `import_report.json` (UTF-8, no BOM) into output_dir.
[[nodiscard]] Result<AssetImportReport> import_gltf_asset(const AssetImportOptions& opts);

/// Serializes the report as a JSON object string.
[[nodiscard]] std::string to_json(const AssetImportReport& report);

} // namespace yr::asset

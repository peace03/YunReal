#pragma once

// Mesh / material processing of the asset importer (AssetProcessOptions):
// asset_import_cards.cpp (geometry) and asset_import_process.cpp (textures, orchestration).

#include "yunreal/asset/asset_importer.hpp"
#include "yunreal/asset/mesh_loader.hpp"

#include <filesystem>
#include <utility>
#include <vector>

namespace yr::asset::import_detail {

/// Model-space frame of the whole asset (all instances): trunk base and extents.
struct ModelFrame {
    f32 base_x = 0.0f; ///< XZ mean of the lowest 5 % (by height) of the vertices
    f32 base_y = 0.0f; ///< lowest vertex
    f32 base_z = 0.0f;
    f32 height = 1.0f;
    f32 radius = 1.0f; ///< largest XZ distance from the base
};
[[nodiscard]] ModelFrame model_frame(const SceneAsset& scene);

/// Card islands of one submesh: triangles connected through shared (position-welded) vertices.
/// `of_triangle[t]` numbers islands by first appearance, so the numbering is deterministic.
struct Islands {
    std::vector<u32> of_triangle;
    u32 count = 0;
};
[[nodiscard]] Islands card_islands(const MeshAsset& mesh, const SubMesh& range);

/// Per mesh, per submesh flag.
using SubmeshFlags = std::vector<std::vector<bool>>;

/// Removes flagged submeshes (index ranges and their triangles).
void drop_submeshes(SceneAsset& scene, const SubmeshFlags& drop);

/// Keeps a seeded subset of all card islands of the model (meshes counted once) and scales each
/// kept card about its centre. Fills report.cards_before / cards_after / card_grow.
void thin_cards(SceneAsset& scene, const SubmeshFlags& is_card, const AssetProcessOptions& opts,
                AssetImportReport& report);

/// meshoptimizer simplification of the non-card submeshes to `ratio` of their triangles.
void simplify_solids(SceneAsset& scene, const SubmeshFlags& is_card, f32 ratio, AssetImportReport& report);

/// Replaces COLOR_0 with foliage wind weights (or drops it) according to `mode`.
void write_vertex_colors(SceneAsset& scene, const SubmeshFlags& is_card, VertexColorMode mode, u32 seed);

/// Deterministic hash in [0, 1) of (seed, n).
[[nodiscard]] f32 hash01(u64 seed, u64 n) noexcept;

/// AssetProcessOptions::material_alpha_modes / material_uv_transforms (asset_import_material.cpp).
[[nodiscard]] Result<void> apply_material_overrides(SceneAsset& scene, const AssetProcessOptions& opts,
                                                    AssetImportReport& report);

/// Files of the processed import, relative to output_dir, written by the importer.
struct OutputFile {
    std::string name;
    std::vector<u8> bytes;
};

/// True when `opts` asks for any processing (and a processed .glb must be written).
[[nodiscard]] bool process_requested(const AssetProcessOptions& opts) noexcept;

/// Runs every requested step on `scene` (loaded from `source_dir`) and returns the files to write:
/// merged textures, extracted embedded images and `<name>.processed.glb` (last). Texture URIs of the
/// processed .glb are relative to `output_dir`.
[[nodiscard]] Result<std::vector<OutputFile>> process_scene(SceneAsset& scene, const AssetImportOptions& opts,
                                                            const std::string& name,
                                                            const std::filesystem::path& source_dir,
                                                            const std::filesystem::path& output_dir,
                                                            AssetImportReport& report);

} // namespace yr::asset::import_detail

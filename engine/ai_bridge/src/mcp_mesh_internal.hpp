#pragma once

// Helpers shared by mesh.generate / mesh.lint (mcp_mesh_tools.cpp), the lint's render-quality
// metrics (mcp_mesh_quality.cpp) and mesh.shape_diff (mcp_shape_diff_tool.cpp).

#include "mcp_asset_internal.hpp"
#include "qa_gate.hpp"

#include "yunreal/asset/mesh_quality.hpp"
#include "yunreal/asset/mesh_recipe.hpp"

#include <chrono>

namespace yr::ai_bridge::mesh_tools_detail {

using namespace asset_tools_detail;

/// Largest .glb mesh.lint / mesh.shape_diff read back.
inline constexpr std::uintmax_t kMaxLintGlbBytes = 64u * 1024u * 1024u;

[[nodiscard]] f64 since(std::chrono::steady_clock::time_point start);

/// Parses (recipe_path confined to .json) and evaluates a recipe; `lint` merges lint options.
[[nodiscard]] Result<asset::MeshRecipeModel> build_model(const McpEngineHooks& hooks,
                                                         const fs::path& scene_dir,
                                                         const std::optional<glz::raw_json>& recipe,
                                                         const std::optional<std::string>& recipe_path,
                                                         const std::optional<glz::raw_json>& lint);

/// One welded part per placed glTF mesh, in world space, of a self-contained .glb. `quality`
/// (optional) receives the same placements unwelded, with their UVs.
[[nodiscard]] Result<std::vector<asset::PartMesh>> glb_parts(const fs::path& path, u64& triangles,
                                                             std::vector<asset::QualityMesh>* quality = nullptr);

/// Refuses oversized or deeply nested requests before glaze parses them.
[[nodiscard]] Result<void> check_request(std::string_view params_json);

// ---- mcp_mesh_quality.cpp ------------------------------------------------------------------

/// Gate failure of one lint / quality defect.
[[nodiscard]] qa_gate::GateFailure gate_failure(const asset::MeshLintDefect& d, const asset::MeshLintOptions& o,
                                               const asset::MeshQualityOptions& q);

/// Structured patches of the mesh.lint request that waive an intended defect: an allowed overlap
/// pair (penetration) or an anchored part (floating). Merged into the request's own lint options.
[[nodiscard]] std::vector<qa_gate::GatePatchOp> waiver_patches(const asset::MeshLintReport& report,
                                                               const std::optional<glz::raw_json>& lint);

struct QualityRun {
    asset::MeshQualityOptions options;
    asset::MeshQualityReport report;
};

/// Quality metrics of mesh.lint's `quality` object. Recipes default check_uv_overlap to false:
/// their box-projected UVs tile on purpose.
[[nodiscard]] Result<QualityRun> run_quality(std::span<const asset::QualityMesh> meshes,
                                             const glz::raw_json& quality_json, bool tiling_uvs);

/// Limit of a quality defect type under `o` (0 when the type is not a quality defect).
[[nodiscard]] std::optional<f64> quality_limit(std::string_view type, const asset::MeshQualityOptions& o);

/// Waivers raising the violated limits to the measured values (merged into /quality).
[[nodiscard]] std::vector<qa_gate::GatePatchOp> quality_patches(const asset::MeshQualityReport& report);

/// mesh.shape_diff (mcp_shape_diff_tool.cpp).
void register_shape_diff_tool(IMcpToolRegistry& registry, const McpEngineHooks& hooks,
                              std::function<std::filesystem::path()> scene_dir);

} // namespace yr::ai_bridge::mesh_tools_detail

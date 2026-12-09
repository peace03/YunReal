#pragma once

// Render-quality metrics of triangle meshes, complementing the mechanical lint (mesh_lint.hpp):
// unbevelled razor edges, shading pinches, sliver triangles, UV overlap and texel density spread.
// Pure CPU, no third-party geometry library.

#include "yunreal/asset/mesh_lint.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace yr::asset {

struct MeshRecipeModel;
struct MeshAsset;

/// One render mesh: vertices may be split at hard edges / UV seams (positions equal bit for bit
/// are welded for the topology metrics).
struct QualityMesh {
    std::string name;
    std::vector<std::array<f32, 3>> positions;
    std::vector<std::array<f32, 2>> uvs; ///< empty, or one per position
    std::vector<u32> indices;
};

struct MeshQualityOptions {
    /// A convex edge whose face normals turn by more than this is a razor edge (degrees).
    f64 razor_angle_deg = 100.0;
    /// Allowed razor edge length / total edge length.
    f64 max_razor_edge_ratio = 0.02;
    /// A triangle corner narrower than this is narrow (degrees).
    f64 pinch_angle_deg = 12.0;
    /// A vertex where at least this many narrow corners meet on a curved surface is a pinch.
    u32 pinch_min_narrow = 6;
    /// Narrow corners whose normals stay within this of their mean are flat (a cap fan): no pinch.
    f64 pinch_curvature_deg = 10.0;
    u32 max_shading_pinch_count = 0;
    /// A triangle whose longest edge squared over twice its area exceeds this is a sliver
    /// (equilateral = 1.155; the side of a 32-segment cylinder 10x taller than its radius ~ 51).
    f64 sliver_aspect = 100.0;
    f64 max_sliver_ratio = 0.05;
    /// false: UV overlap is measured but never a defect (tiling / box-projected UVs).
    bool check_uv_overlap = true;
    f64 max_uv_overlap_ratio = 0.01;
    /// Area-weighted coefficient of variation of sqrt(uv area / surface area).
    f64 max_texel_density_cv = 0.35;
    /// Cells along the longer side of each part's UV bounds for the overlap raster.
    u32 uv_grid = 256;
};

struct MeshQualityMetrics {
    f64 razor_edge_ratio = 0.0;
    u32 razor_edge_count = 0;
    u32 shading_pinch_count = 0;
    f64 sliver_ratio = 0.0;
    u32 sliver_count = 0;
    bool has_uv = false;
    std::optional<f64> uv_overlap_ratio;
    std::optional<f64> texel_density_cv;
    u64 triangle_count = 0;
    u64 edge_count = 0;
};

struct MeshQualityPart {
    std::string name;
    MeshQualityMetrics metrics;
};

/// Defect types: "razor_edge" (unit "ratio"), "shading_pinch" ("count"), "sliver" ("ratio"),
/// "uv_overlap" ("ratio"), "texel_density" ("cv"); `part` is the worst part.
struct MeshQualityReport {
    bool ok = true;
    MeshQualityMetrics total;
    std::vector<MeshQualityPart> parts;
    std::vector<MeshLintDefect> defects;
    f64 quality_ms = 0.0;
};

/// Measures every mesh and flags the asset-wide metrics above their limits. Fails only on invalid
/// input (bad indices, mismatched UV count, more than `max_triangles`, bad options).
[[nodiscard]] Result<MeshQualityReport> analyze_mesh_quality(std::span<const QualityMesh> meshes,
                                                             const MeshQualityOptions& options = {},
                                                             u64 max_triangles = 4'000'000);

/// Merges the JSON object `json` (keys of MeshQualityOptions) into `options`.
[[nodiscard]] Result<void> parse_mesh_quality_options(std::string_view json, MeshQualityOptions& options);

/// The render meshes a recipe exports (hard-edge split, box-projected UVs).
[[nodiscard]] std::vector<QualityMesh> quality_meshes_from_recipe(const MeshRecipeModel& model);

/// A loaded mesh placed by the column-major `world` matrix.
[[nodiscard]] QualityMesh quality_mesh_from_asset(std::string name, const MeshAsset& mesh,
                                                  const std::array<f32, 16>& world);

namespace quality_detail {

/// Per-mesh topology metrics (razor edges, pinches, slivers); exposed for the tests.
[[nodiscard]] MeshQualityMetrics geometry_metrics(const QualityMesh& mesh, const MeshQualityOptions& o,
                                                  f64& razor_length, f64& edge_length);

/// Overlapping / covered cells of the UV raster of one mesh.
[[nodiscard]] std::array<u64, 2> uv_overlap_cells(const QualityMesh& mesh, u32 grid);

} // namespace quality_detail

} // namespace yr::asset

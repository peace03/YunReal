#pragma once

// Item 211 (Phase E1): meshoptimizer measurements and opt-in optimizations on top of the existing
// loader / LOD / meshlet paths (which stay byte identical): vertex cache / overdraw / fetch
// analysis, attribute-aware automatic LODs with an independent error measurement, generic
// attribute simplification (skinned LODs feed pose displacements through it) and meshlet
// statistics including cone-culling rejection.

#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/asset/mesh_lod.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <span>
#include <vector>

namespace yr::asset {

struct MeshOrderStats {
    f32 acmr = 0.0f;      ///< transformed vertices per triangle (cache 16, FIFO); 0.5 ideal, 3 worst
    f32 atvr = 0.0f;      ///< transformed vertices per vertex; 1 ideal
    f32 overdraw = 0.0f;  ///< shaded / covered pixels over 6 orthographic views; 1 ideal
    f32 overfetch = 0.0f; ///< fetched bytes / vertex buffer bytes; 1 ideal
};

/// meshopt_analyzeVertexCache (cache 16, warp 0, primgroup 0), meshopt_analyzeOverdraw and
/// meshopt_analyzeVertexFetch over every index (submesh ranges concatenated).
[[nodiscard]] MeshOrderStats analyze_mesh_order(const MeshAsset& mesh);

/// The loader's ordering (vertex cache + overdraw per submesh, then fetch remap) applied to a copy,
/// without meshlets: the "after" of analyze_mesh_order on raw glTF order.
[[nodiscard]] MeshAsset optimize_mesh_order(const MeshAsset& mesh);

struct AutoLodDesc {
    std::array<f32, 2> ratios{0.5f, 0.25f}; ///< LOD1 / LOD2 triangle share of LOD0
    f32 normal_weight = 0.5f;               ///< simplifyWithAttributes weights (0 = position only)
    f32 uv_weight = 0.5f;
    u32 max_error_samples = 4096;           ///< LOD0 vertices sampled by the independent error
    bool measure = true;                    ///< independent vertex -> LOD surface distance
    /// > 0: error cap in bounding radius units. Each level stops at its ratio or where the error would
    /// pass the cap, whichever keeps more triangles (no permissive retry). 0 = ratios only.
    f32 max_error = 0.0f;
};

struct AutoLodLevel {
    u64 triangles = 0;
    f32 ratio = 1.0f;             ///< triangles / LOD0 triangles
    f32 meshopt_error = 0.0f;     ///< meshopt result error, relative to the mesh extents
    f32 error_radius = 0.0f;      ///< meshopt error in bounding radius units
    f32 measured_max = 0.0f;      ///< sampled LOD0 vertex -> nearest LOD triangle, max / radius
    f32 measured_mean = 0.0f;     ///< same, mean / radius
    bool permissive = false;      ///< attribute seams were relaxed to reach the ratio
};

struct AutoLodResult {
    MeshLods lods;                   ///< same layout as generate_mesh_lods (drop-in)
    std::vector<AutoLodLevel> levels; ///< LOD0, LOD1, LOD2
    f32 bounding_radius = 0.0f;
    f64 simplify_ms = 0.0;
    f64 measure_ms = 0.0;
};

/// Simplifies every submesh range to the target ratios with normals / UVs as attributes (borders
/// locked between submeshes). A level that misses its ratio by more than 5% is retried with
/// meshopt_SimplifyPermissive. Unlike generate_mesh_lods there is no triangle minimum and every
/// level is kept even when it saves little.
[[nodiscard]] AutoLodResult generate_auto_lods(const MeshAsset& mesh, const AutoLodDesc& desc = {});

struct QualityLodDesc {
    std::array<f32, 2> ratios{0.5f, 0.2f};       ///< LOD1 / LOD2 triangle share of LOD0
    /// Error caps in bounding radius units. At the runtime's switch distances (10 and 25 radii) one
    /// pixel of a 1080p, 55 degree view is about 0.0096 and 0.024 radii, so the defaults stay near 1 px.
    std::array<f32, 2> max_error{0.01f, 0.024f};
    f32 normal_weight = 1.0f;
    f32 uv_weight = 1.0f;     ///< times the reciprocal mean UV density of the submesh
    f32 crease_deg = 40.0f;   ///< normals closer than this at one position (same UV) are welded
    bool protect_creases = true; ///< false: only UV seams stop collapses; hard edges may move
    bool lock_border = false; ///< meshopt_SimplifyLockBorder: open edges never move
    bool prune = true;        ///< meshopt_SimplifyPrune: parts smaller than the error may disappear
};

struct QualityLods {
    std::array<MeshAsset, kMeshLodCount - 1u> meshes; ///< own vertices; same submeshes as the source
    std::array<AutoLodLevel, kMeshLodCount> levels;
    u64 welded_vertices = 0; ///< vertices left after the weld (seams and creases only)
    f32 bounding_radius = 0.0f;
};

/// Offline LODs for assets whose load-time LODs lose their shape (stored in the glTF as MSFT_lod).
/// Every level starts from LOD0: vertices are welded so that only UV seams and creases stay split,
/// those are protected (meshopt_SimplifyVertex_Protect with the permissive mode), then
/// meshopt_simplifyWithUpdate moves positions, normals and UVs together under an absolute error cap.
/// Tangents are rebuilt from the UVs. Vertex colors are not kept.
[[nodiscard]] QualityLods generate_quality_lods(const MeshAsset& mesh, const QualityLodDesc& desc = {});

/// Sampled one-sided distance from `positions` (every vertex referenced by `reference_indices`) to
/// the triangles of `lod_indices`, divided by `radius`: {max, mean}.
[[nodiscard]] std::array<f32, 2> measure_surface_distance(std::span<const std::array<f32, 3>> positions,
                                                          std::span<const u32> reference_indices,
                                                          std::span<const u32> lod_indices, f32 radius,
                                                          u32 max_samples = 4096);

/// Copy of `scene` whose meshes draw LOD `level` of `lods` (one AutoLodResult per mesh, same order):
/// same vertices, index buffer and submesh ranges rebuilt from the LOD ranges.
[[nodiscard]] SceneAsset make_lod_scene(const SceneAsset& scene, std::span<const AutoLodResult> lods, u32 level);

/// Binary glTF of `scene` (the importer's scene writer: materials verbatim, one node per instance).
[[nodiscard]] Result<std::vector<u8>> encode_scene_glb(const SceneAsset& scene);

struct AttributeSimplifyDesc {
    std::span<const std::array<f32, 3>> positions;
    std::span<const u32> indices;
    std::span<const f32> attributes;      ///< attribute_count floats per vertex (may be empty)
    std::span<const f32> attribute_weights; ///< attribute_count weights
    f32 target_ratio = 0.5f;
    bool permissive_fallback = true;
};

struct AttributeSimplifyResult {
    std::vector<u32> indices;
    f32 meshopt_error = 0.0f;
    bool permissive = false;
};

/// meshopt_simplifyWithAttributes on a bare position + attribute stream (<= 32 attributes) followed
/// by vertex cache optimization. Used for skinned LODs, where the attributes are the vertex
/// displacements of reference poses so collapses across bone weight boundaries cost what they
/// cost in those poses.
[[nodiscard]] AttributeSimplifyResult simplify_with_attributes(const AttributeSimplifyDesc& desc);

struct MeshletStatsDesc {
    u32 max_vertices = 64;
    u32 max_triangles = 124;
    f32 cone_weight = 0.5f;
    bool optimize = false; ///< spatial triangle sort before building + meshopt_optimizeMeshlet after
};

struct MeshletStats {
    u32 meshlets = 0;
    f32 avg_vertices = 0.0f;
    f32 avg_triangles = 0.0f;
    f32 cone_reject_rate = 0.0f; ///< meshlets rejected by their normal cone, mean over 26 view directions
    f32 vertex_refs_per_triangle = 0.0f;
    f64 build_ms = 0.0;
};

/// Builds meshlets like MeshletPipeline::build_meshlets and measures them; orthographic views from
/// the 26 directions of a 3x3x3 cube (cone apex test reduces to dot(view, axis) >= cutoff).
[[nodiscard]] MeshletStats analyze_meshlets(const MeshAsset& mesh, const MeshletStatsDesc& desc = {});

} // namespace yr::asset

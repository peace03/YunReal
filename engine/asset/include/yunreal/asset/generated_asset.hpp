#pragma once

// Offline bridge for generator output (TRELLIS.2 and the like): one high-poly PBR .glb becomes a
// budgeted .glb, BC5 / BC7 DDS textures and a .yun.mat.json. No network access happens here.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <string>
#include <vector>

namespace yr::asset {

inline constexpr u32 kDefaultGeneratedTriangleBudget = 30'000;
inline constexpr u32 kMinGeneratedTriangleBudget = 100;
inline constexpr u32 kMaxGeneratedTriangleBudget = 2'000'000;
inline constexpr u64 kMaxGeneratedInputBytes = 256ull * 1024ull * 1024ull;
inline constexpr u64 kMaxGeneratedTriangles = 4'000'000;
inline constexpr u32 kMaxGeneratedTextureExtent = 8192;

/// All paths are UTF-8. The five texture fields are optional PNG / JPEG files that replace (or
/// add) the texture of that slot; empty keeps what the .glb has.
struct GeneratedAssetOptions {
    std::string source_glb;
    std::string output_dir;
    std::string name; ///< output file stem; empty = source stem
    u32 max_triangles = kDefaultGeneratedTriangleBudget;
    std::string albedo;
    std::string normal;
    std::string metallic_roughness;
    std::string emissive;
    std::string occlusion;
    bool overwrite = false; ///< false: refuse when any output file already exists
    /// Also writes <name>.yun.prefab.json (mesh + material + box collider) and import_report.json.
    bool generate_prefab = true;
    f32 target_height_meters = 0.0f; ///< prefab scale; 0 keeps scale 1
};

struct GeneratedMeshStats {
    u64 triangles = 0;
    u64 vertices = 0;
    u64 boundary_edges = 0;     ///< position-welded edges used by one triangle
    u64 non_manifold_edges = 0; ///< position-welded edges used by more than two
    u64 degenerate_triangles = 0;
    bool watertight = false;
};

struct GeneratedTexture {
    std::string slot;
    std::string path; ///< relative to output_dir
    std::string format; ///< "BC7_SRGB" | "BC7_UNORM" | "BC5_UNORM"
    u32 width = 0;
    u32 height = 0;
    u32 mip_levels = 0;
    u64 dds_payload_bytes = 0;
    u64 rgba8_bytes = 0; ///< the same mip chain uncompressed
};

struct GeneratedAssetReport {
    std::string name;
    std::string mesh_path;     ///< relative to output_dir
    std::string material_path; ///< relative to output_dir
    std::string report_path;   ///< relative to output_dir
    std::string prefab_path;   ///< relative to output_dir; empty without generate_prefab
    u32 max_triangles = 0;
    bool budget_met = true;
    f32 simplify_error = 0.0f; ///< meshoptimizer result error, relative to the mesh extents
    bool generated_normals = false;
    bool generated_tangents = false;
    GeneratedMeshStats source;
    GeneratedMeshStats output;
    std::vector<GeneratedTexture> textures;
    std::vector<std::string> warnings;
};

/// Converts `source_glb` into `output_dir`: <name>.glb, <name>_<slot>.dds, <name>.yun.mat.json and
/// <name>.bridge_report.json (plus the prefab). The .glb must be self-contained (external PNG / JPEG next to it are
/// allowed), use one material and no WebP. Every output is written atomically and a failed call
/// removes the files it created.
[[nodiscard]] Result<GeneratedAssetReport> convert_generated_asset(const GeneratedAssetOptions& options);

[[nodiscard]] std::string to_json(const GeneratedAssetReport& report);

} // namespace yr::asset

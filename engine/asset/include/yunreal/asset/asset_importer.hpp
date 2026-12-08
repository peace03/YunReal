#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <string>
#include <vector>

namespace yr::asset {

struct AssetImportOptions {
    std::string source_gltf_path;
    std::string output_dir;
    std::string prefab_name; // empty = source file stem
    f32 target_height_meters = 0.0f; // > 0: uniform scale so model height equals this; 0: keep scale 1
    bool align_bottom_pivot = true;  // min_y -> 0, XZ center -> 0
    bool generate_collider = true;
    std::string material_path; // MeshRenderer.material as written in the prefab; empty = none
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
    std::vector<std::string> warnings;
};

/// Imports a glTF/GLB: computes world AABB, meter-scale normalization, bottom pivot and box collider,
/// then writes `<prefab_name>.yun.prefab.json` and `import_report.json` (UTF-8, no BOM) into output_dir.
[[nodiscard]] Result<AssetImportReport> import_gltf_asset(const AssetImportOptions& opts);

/// Serializes the report as a JSON object string.
[[nodiscard]] std::string to_json(const AssetImportReport& report);

} // namespace yr::asset

#pragma once

// Item 195 (Phase C2) Asset Conditioner: normalises an imported glTF/GLB for the engine and records
// where it came from. Steps: license gate (allow list) -> unit heuristic / target height -> pivot ->
// LOD chain (meshoptimizer, error per level) -> collision proxy (primitive fit, or V-HACD convex
// hull compound for dynamic bodies; triangle meshes only for static bodies) -> PBR range checks.
// Writes `<name>.entity.json` (scene entity snippet), `<name>.collision.glb` (hull compound, when
// used), `<name>.provenance.json` and `<name>.condition_report.json` into output_dir.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace yr::asset {

struct ConditionLicense {
    std::string spdx;       ///< CC0-1.0 | CC-BY-4.0 | MIT | Apache-2.0 | BSD-3-Clause | OFL-1.1 | self-generated
    std::string author;     ///< required for attribution licenses (CC-BY-4.0)
    std::string source_url;
    std::string title;
};

/// License ids the conditioner accepts (permissive / attribution only; no NC / ND / SA).
[[nodiscard]] bool license_allowed(std::string_view spdx) noexcept;

struct AssetConditionOptions {
    std::string source_path;
    std::string output_dir;
    std::string name;            ///< output base name; empty = source stem
    std::string reference_dir;   ///< paths in the entity snippet are relative to this (scene folder); empty = output_dir
    f32 target_height_m = 0.0f;  ///< > 0 overrides the unit heuristic
    std::string pivot = "bottom";    ///< bottom | center | origin
    std::string motion = "static";   ///< static | kinematic | dynamic
    std::string collider = "auto";   ///< auto | box | sphere | capsule | convex | decompose | mesh | none
    f32 max_primitive_ratio = 1.6f;  ///< auto: primitive volume / hull volume accepted up to this
    u32 max_hulls = 8;
    u32 max_hull_vertices = 32;
    u32 vhacd_resolution = 40000;
    f32 density_kg_m3 = 400.0f;      ///< dynamic mass = density * proxy volume (when mass_kg = 0)
    f32 mass_kg = 0.0f;
    bool lods = true;
    /// Item 211: also run the attribute-aware automatic LODs (50% / 25%) with the independent
    /// error measurement and report them in `auto_lod` (off = report unchanged).
    bool auto_lod = false;
    /// Phase H-d: trim_sheet.json. Set = also writes <name>.trim.glb with every face mapped to a
    /// strip at the sheet's texel density, and the entity uses it with the sheet's material.
    std::string trim_sheet;
    std::string trim_role = "auto"; ///< parts no rule matches ("auto" = strip by face height)
    std::vector<std::pair<std::string, std::string>> trim_part_roles; ///< (name part, role)
    ConditionLicense license;
};

struct ConditionLod {
    u64 triangles = 0;
    f32 target_error = 0.0f;
};

/// Item 211 automatic LOD level, summed over the unique meshes (errors: worst mesh).
struct ConditionAutoLod {
    u64 triangles = 0;
    f32 ratio = 1.0f;
    f32 error_radius = 0.0f;  ///< meshopt error / bounding radius
    f32 measured_max = 0.0f;  ///< sampled vertex -> LOD surface distance / bounding radius
    f32 measured_mean = 0.0f;
    u32 permissive_meshes = 0;
};

struct ConditionAutoLodReport {
    std::vector<ConditionAutoLod> levels; ///< LOD0, LOD1, LOD2
    f32 acmr = 0.0f;     ///< triangle-weighted mean over the meshes (loader order)
    f32 overdraw = 0.0f;
    f64 ms = 0.0;
};

struct MaterialFix {
    std::string material;
    std::string field;
    f32 before = 0.0f;
    f32 after = 0.0f;
};

/// Phase H-d trim mapping result (options.trim_sheet).
struct ConditionTrimReport {
    std::string mesh_path;
    std::string material;
    std::string sheet_license;
    f32 texels_per_meter = 0.0f;
    f32 density_min = 0.0f; ///< measured on the written mesh
    f32 density_max = 0.0f;
    u64 triangles = 0;
};

struct AssetConditionReport {
    std::string source_path;
    std::string unit;                 ///< meters | centimeters | millimeters | target
    f32 scale = 1.0f;
    std::array<f32, 3> pivot_offset{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> size_m{0.0f, 0.0f, 0.0f};
    u64 triangles = 0;
    std::vector<ConditionLod> lods;   ///< LOD0 (source), LOD1, LOD2 triangle totals
    std::optional<ConditionAutoLodReport> auto_lod; ///< item 211, only with options.auto_lod
    std::string collider_shape;       ///< box | sphere | capsule | convex | mesh | none
    std::array<f32, 3> collider_center{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> collider_half_extents{0.0f, 0.0f, 0.0f};
    f32 collider_radius = 0.0f;
    f32 collider_height = 0.0f;
    u32 hull_count = 0;
    f32 hull_volume_m3 = 0.0f;        ///< single convex hull of the model (reference volume)
    f32 mesh_volume_m3 = 0.0f;        ///< enclosed volume (closed meshes; reference when plausible)
    f32 proxy_volume_m3 = 0.0f;
    f32 fit_ratio = 0.0f;             ///< proxy / reference volume (mesh volume if closed, else hull)
    f32 mass_kg = 0.0f;
    f64 decompose_ms = 0.0;
    std::vector<MaterialFix> material_fixes;
    std::optional<ConditionTrimReport> trim; ///< Phase H-d, only with options.trim_sheet
    std::string entity_path;
    std::string collision_path;
    std::string provenance_path;
    std::vector<std::string> warnings;
};

[[nodiscard]] Result<AssetConditionReport> condition_asset(const AssetConditionOptions& opts);

/// Phase H-a: the conditioner for inputs that are not meshes (PBR map sets and HDRI environments):
/// the same license gate and provenance, plus range checks that only warn.
struct ImageSetConditionOptions {
    std::string output_dir;
    std::string name;
    /// role -> image file. Roles: albedo, normal, roughness, ao, displacement, arm (LDR) or hdri.
    std::vector<std::pair<std::string, std::string>> maps;
    ConditionLicense license;
};

struct ConditionImage {
    std::string role;
    u32 width = 0;
    u32 height = 0;
    f32 mean = 0.0f; ///< albedo: mean sRGB value (0-255); hdri: mean linear luminance
    f32 max = 0.0f;  ///< hdri: peak linear luminance
};

struct ImageSetReport {
    std::vector<ConditionImage> images;
    std::string provenance_path;
    std::vector<std::string> warnings;
};

[[nodiscard]] Result<ImageSetReport> condition_images(const ImageSetConditionOptions& opts);

[[nodiscard]] std::string to_json(const AssetConditionReport& report);

} // namespace yr::asset

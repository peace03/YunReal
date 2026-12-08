#pragma once

// Procedural hard-surface recipes: a JSON operation tree (primitives, transforms, CSG booleans)
// per named part, evaluated with elalish/manifold (Apache-2.0) into closed meshes, then exported
// as a binary glTF with hard-edge normals, box-projected UVs and tangents.
//
// Recipe (all lengths in meters, +Y up, rotations in degrees applied X then Y then Z):
//   {"segments": 32, "hard_angle_deg": 35, "uv_scale": 1,
//    "materials": {"stone": {"base_color": [r,g,b,a], "metallic": 0, "roughness": 0.9,
//                            "emissive": [r,g,b]}},
//    "lint": {MeshLintOptions keys},
//    "parts": [{"name": "post", "material": "stone", "shape": NODE}]}
//   NODE = {"op":"box","size":[x,y,z]} | {"op":"cylinder","radius":r,"height":h,
//          "radius_top":r2,"segments":n} | {"op":"cone","radius":r,"height":h} |
//          {"op":"sphere","radius":r,"segments":n}
//        | {"op":"translate","offset":[x,y,z],"children":[NODE...]}
//        | {"op":"rotate","degrees":[x,y,z],"children":[...]} | {"op":"scale","factor":s|[x,y,z],...}
//        | {"op":"union"|"difference"|"intersection","children":[...]}
//   Primitives are centered on the origin unless "center": false (then they start at y = 0;
//   boxes also at x = z = 0). Transform children are unioned; difference = first minus the rest.

#include "yunreal/asset/mesh_lint.hpp"
#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace yr::asset {

/// Denial-of-service bounds checked before anything expensive runs.
struct MeshRecipeLimits {
    u64 max_json_bytes = 1u << 20;
    u32 max_nodes = 4096;
    u32 max_depth = 32;
    u32 max_segments = 128;
    u32 max_parts = 128;
    /// Upper bound of the primitive triangles fed to the booleans and of the result.
    u64 max_triangles = 1'000'000;
    u64 max_output_bytes = 128u * 1024u * 1024u;
};

struct RecipeMaterial {
    std::string name;
    std::array<f32, 4> base_color{0.8f, 0.8f, 0.8f, 1.0f};
    f32 metallic = 0.0f;
    f32 roughness = 0.7f;
    std::array<f32, 3> emissive{0.0f, 0.0f, 0.0f};
};

struct MeshRecipeModel {
    std::vector<PartMesh> parts;
    std::vector<RecipeMaterial> materials;
    MeshLintOptions lint;
    f32 hard_angle_deg = 35.0f;
    /// Meters per UV tile of the box projection.
    f32 uv_scale = 1.0f;
    f64 build_ms = 0.0;
};

/// Deepest [ / { nesting of JSON text (outside strings), for refusing deep documents before a
/// recursive parser sees them.
[[nodiscard]] u32 json_nesting_depth(std::string_view json);

/// Parses and evaluates a recipe. Errors name the offending JSON location ("parts[2].shape...").
[[nodiscard]] Result<MeshRecipeModel> build_mesh_recipe(std::string_view json,
                                                        const MeshRecipeLimits& limits = {});

/// Render mesh of one part: vertices split where faces meet at more than `hard_angle_deg`,
/// angle-weighted smooth normals elsewhere, box-projected UVs (`uv_scale` meters per tile) and
/// unit tangents orthogonal to the normal with handedness w = +1 or -1.
[[nodiscard]] MeshAsset build_surface_mesh(const PartMesh& part, f32 hard_angle_deg, f32 uv_scale);

struct GlbExport {
    std::vector<u8> bytes;
    u64 triangle_count = 0;
    u64 vertex_count = 0;
    u32 mesh_count = 0;
    std::vector<std::string> skipped_parts; ///< empty parts (nothing to draw)
};

/// Binary glTF: one node + mesh per part, one primitive with that part's PBR material.
[[nodiscard]] Result<GlbExport> write_recipe_glb(const MeshRecipeModel& model,
                                                 u64 max_output_bytes = 128u * 1024u * 1024u);

} // namespace yr::asset

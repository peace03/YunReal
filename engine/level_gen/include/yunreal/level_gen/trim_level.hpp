#pragma once

// Phase H-d: trim-sheet visuals for a modular level. The layout and every collider stay as built by
// build_scene_document; only the visual boxes are replaced by one merged mesh whose faces are all
// mapped to one trim sheet (constant texel density), so the level shell is one draw, one material.

#include "yunreal/asset/trim_sheet.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/level_gen/types.hpp"

#include <string>

namespace yr::level_gen {

struct TrimSceneOptions {
    std::string mesh;         ///< MeshRenderer.mesh key of the written build_trim_mesh() .glb
    std::string material;     ///< the sheet's .yun.mat.json
    std::string albedo;       ///< sheet albedo / normal, reused by the wall-vent decals ("" = none)
    std::string normal;
    f32 decal_density = 0.0f; ///< 0-1: share of wall sides / floor cells that get deferred decals
    f32 surface_detail = 0.0f; ///< PostProcessVolume.surface_detail (macro variation, imperfections)
};

struct TrimSceneReport {
    u32 removed_mesh_entities = 0; ///< per-box visual entities the merged mesh replaces
    u32 decals = 0;
};

/// Walls, floors, ceilings, columns, props, door frames, baseboards, ceiling trim, pipes and vent
/// runs of `layout` as one mesh. Needs a strip for every role (floor_panel falls back to wall_panel).
[[nodiscard]] Result<asset::MeshAsset> build_trim_mesh(const LevelLayout& layout, const GeneratorConfig& config,
                                                       const asset::TrimSheet& sheet);

/// Swaps the visuals of a build_scene_document() result for the merged mesh and adds the optional
/// decals / surface finish. Colliders, lights, cameras and NavMesh entities are not touched.
[[nodiscard]] Result<TrimSceneReport> apply_trim_visuals(ecs::SceneDocument& doc, const LevelLayout& layout,
                                                         const asset::TrimSheet& sheet,
                                                         const TrimSceneOptions& options);

} // namespace yr::level_gen

#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/scene_codec.hpp"

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace yr::scene {

struct CheckpointInfo {
    std::string id;
    std::string label;
    usize byte_size = 0;
};

/// Bounded undo stack of scene JSON snapshots for AI-driven editing sessions.
class SceneCheckpointStack {
public:
    explicit SceneCheckpointStack(usize max_depth = 32) noexcept;

    /// Stores a snapshot, evicting the oldest one beyond max depth. Returns "cp_N".
    std::string push(std::string label, std::string scene_json);

    /// Returns the snapshot JSON for `id` (latest when empty) and drops every newer snapshot.
    /// The restored snapshot itself stays on the stack.
    [[nodiscard]] Result<std::string> rollback(std::string_view id_or_empty);

    [[nodiscard]] std::vector<CheckpointInfo> list() const;

private:
    struct Entry {
        std::string id;
        std::string label;
        std::string json;
    };
    std::vector<Entry> entries_;
    usize max_depth_;
    u64 next_id_ = 1;
};

/// World-space terrain surface height at (x, z); nullopt where no terrain covers the point.
using TerrainHeightFn = std::function<std::optional<f32>(f32 x, f32 z)>;

struct GroundedPlaceRequest {
    std::string entity_id;
    f32 x = 0.0f;
    f32 z = 0.0f;
    /// Adds a new entity with a default Transform when `entity_id` does not exist.
    bool create_if_missing = false;
    /// Rest on this entity's top face instead of searching for the highest support.
    std::optional<std::string> support_entity_id;
    f32 default_ground_y = 0.0f;
    bool avoid_overlap = false;
    /// Radial distance unit of the overlap-avoidance spiral search.
    f32 overlap_search_step = 0.25f;
    /// Where the entity's Transform pivot sits: "center" (default: the collider / unit-box centre,
    /// lifted by its half height) or "base" (meshes modelled standing on y = 0: scanned rocks,
    /// trees, props; the pivot goes onto the support itself).
    std::string pivot = "center";
    /// Slope footprint (m): the terrain support is the lowest of the centre and 8 points on this
    /// circle, so the downhill side of a wide prop does not float. 0 = the centre point only.
    f32 ground_radius_m = 0.0f;
    /// Burying depth (m) below the support (negative lifts).
    f32 sink_m = 0.0f;
};

struct GroundedPlaceResult {
    std::array<f32, 3> final_position{0.0f, 0.0f, 0.0f};
    std::optional<std::string> support_entity_id;
    bool shifted_for_overlap = false;
    /// True when the terrain surface is the support.
    bool on_terrain = false;
};

/// Moves (or creates) an entity so its bottom face centre rests on the highest support at (x, z):
/// entity box tops and the terrain surface. `default_ground_y` applies only where there is neither.
[[nodiscard]] Result<GroundedPlaceResult> place_grounded(ecs::SceneDocument& doc,
                                                         const GroundedPlaceRequest& req,
                                                         const TerrainHeightFn& terrain_height = {});

struct ScatterRequest {
    std::string id_prefix = "scatter";
    u32 count = 0;
    f32 min_x = 0.0f;
    f32 max_x = 0.0f;
    f32 min_z = 0.0f;
    f32 max_z = 0.0f;
    f32 min_spacing = 0.0f;
    u64 seed = 42;
    std::array<f32, 3> scale{1.0f, 1.0f, 1.0f};
    std::optional<std::string> prefab;
    f32 default_ground_y = 0.0f;
    u32 max_attempts_per_entity = 64;
};

/// Deterministically scatters `count` grounded entities ("<prefix>_<i>") honoring min spacing.
/// The document is left untouched on failure. Returns the created entity ids.
[[nodiscard]] Result<std::vector<std::string>> scatter_grounded(
    ecs::SceneDocument& doc, const ScatterRequest& req, const TerrainHeightFn& terrain_height = {});

/// Item 176 procedural decals for AI scenes (scene.add_decals): cracks, water stains, moss and
/// grime on rock, walls and paths without new geometry or textures.
struct DecalPlaceRequest {
    std::string kind;              ///< "crack" | "water_stain" | "moss" | "grime"
    std::string id_prefix;         ///< default "decal_<kind>"; ids get "_<i>"
    std::array<f32, 3> center{0.0f, 0.0f, 0.0f};
    /// Surface normal the decals face (projection along -normal). Absent: the terrain normal under
    /// each decal (terrain scatter), else straight up.
    std::optional<std::array<f32, 3>> normal;
    /// Wrap a mesh (rock, wall block) of these half extents around `center`: one decal per side
    /// (+X, -X, +Z, -Z) plus the top, each covering that face. Overrides count / radius.
    std::optional<std::array<f32, 3>> wrap_half_extents;
    u32 count = 1;                 ///< > 1: scatter on the terrain within radius_m of center
    f32 radius_m = 0.0f;
    f32 size_m = 1.5f;             ///< decal plane size
    f32 depth_m = 1.0f;            ///< projection depth (covers the surface relief)
    f32 size_jitter = 0.3f;        ///< +- share of size_m per decal
    /// Terrain scatter keeps points whose slope (deg from horizontal) is inside [min, max].
    f32 min_slope_deg = 0.0f;
    f32 max_slope_deg = 90.0f;
    f32 opacity = 1.0f;
    std::array<f32, 3> color{1.0f, 1.0f, 1.0f};
    f32 pattern_scale_m = 0.0f;    ///< 0 = per-kind default
    f32 fade_distance_m = 80.0f;
    u64 seed = 1;
};

/// Adds Decal entities (Transform + Decal) for `req`; the document is untouched on failure.
/// Returns the created ids (terrain scatter may create fewer than `count` on a slope filter).
[[nodiscard]] Result<std::vector<std::string>> add_decals(ecs::SceneDocument& doc, const DecalPlaceRequest& req,
                                                          const TerrainHeightFn& terrain_height = {});

} // namespace yr::scene

#pragma once

// Render-free camera framing and spatial diagnostics. Pure CPU geometry: world AABBs are
// projected through a pinhole camera, the camera position is tested against terrain height and
// other entity boxes. Nothing here renders or edits a scene; fixes are returned as poses.
//
// Camera convention (same as the engine Transform): YXZ Euler degrees, looks along -Z, +Y up,
// `fov_deg` is the vertical field of view.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/scene/scene_authoring.hpp"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace yr::scene {

inline constexpr usize kMaxFrameQaShots = 256;
inline constexpr usize kMaxFrameQaTargets = 64;
inline constexpr usize kMaxFrameQaObstacles = 8192;

struct FrameQaBox {
    std::string id;
    std::array<f32, 3> min{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> max{0.0f, 0.0f, 0.0f};
};

struct FrameQaPose {
    std::array<f32, 3> position{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> rotation_euler_deg{0.0f, 0.0f, 0.0f};
    f32 fov_deg = 60.0f;
    f32 near_plane = 0.1f;
};

struct FrameQaOptions {
    /// Radius (m) around the camera that must stay clear of terrain and other entities.
    f32 near_clearance = 0.3f;
    /// Required free border around every target, as a fraction of the frame size (0..0.5).
    f32 framing_margin = 0.05f;
    f32 aspect = 16.0f / 9.0f;
    f32 min_coverage = 0.04f; ///< target union box / frame area
    f32 max_coverage = 0.75f;
    f32 max_horizon_roll_deg = 3.0f;
    bool suggest = true;
};

struct FrameQaScene {
    std::vector<FrameQaBox> targets;
    /// Boxes the camera must not sink into (walls, props, the targets themselves).
    std::vector<FrameQaBox> obstacles;
    TerrainHeightFn terrain_height;
};

struct FrameQaShot {
    u32 index = 0;
    f32 screen_coverage = 0.0f;  ///< clamped union box area / frame area, 0..1
    f32 headroom = 0.0f;         ///< free frame height above the subjects (fraction, < 0 = cut off)
    f32 horizon_roll_deg = 0.0f;
    f32 min_edge_margin = 0.0f;  ///< smallest free border over all targets (fraction)
    f32 camera_clearance_m = 0.0f; ///< distance to the nearest terrain / box (capped at 99)
    bool passed = true;
};

struct FrameQaFailure {
    u32 shot = 0;
    std::string code; ///< target_out_of_frame | framing_margin | coverage_low | coverage_high |
                      ///< near_penetration_terrain | near_penetration_entity | horizon_roll
    std::string metric;
    f64 value = 0.0;
    f64 limit = 0.0;
    std::string target; ///< target / obstacle entity id when the failure is about one
};

/// Consecutive shots (inclusive) failing with the same code.
struct FrameQaSpan {
    u32 first = 0;
    u32 last = 0;
    std::string code;
    std::string target;
};

struct FrameQaFix {
    u32 shot = 0;
    FrameQaPose pose;
    bool resolved = false; ///< the fixed pose re-checked clean
};

struct FrameQaReport {
    bool passed = true;
    std::vector<FrameQaShot> shots;
    std::vector<FrameQaFailure> failures;
    std::vector<FrameQaSpan> out_of_frame_spans;
    std::vector<FrameQaSpan> near_penetration_spans;
    std::vector<FrameQaFix> fixes;
    f64 eval_ms = 0.0;
};

/// Diagnoses every pose; failing poses get a suggested fix when `options.suggest` is set.
[[nodiscard]] Result<FrameQaReport> run_frame_qa(const FrameQaScene& scene,
                                                 const std::vector<FrameQaPose>& poses,
                                                 const FrameQaOptions& options = {});

/// World AABB of an entity from its Transform (unit box scaled, rotation applied) or its Collider.
[[nodiscard]] std::optional<FrameQaBox> entity_world_box(const ecs::SceneEntityDesc& entity);

/// Target boxes: the named entities, or - when `target_ids` is empty - the main props (visible
/// MeshRenderer boxes without ground-sized slabs). Obstacles are every MeshRenderer / Collider box.
[[nodiscard]] Result<FrameQaScene> collect_frame_qa_scene(const ecs::SceneDocument& doc,
                                                          const std::vector<std::string>& target_ids,
                                                          TerrainHeightFn terrain_height = {});

struct FrameQaCameraRef {
    std::string entity; ///< camera entity id
    FrameQaPose pose;
};

/// The named camera entity, or (empty id) the primary one, else the first camera.
[[nodiscard]] Result<FrameQaCameraRef> find_frame_qa_camera(const ecs::SceneDocument& doc,
                                                            std::string_view entity_id);

} // namespace yr::scene

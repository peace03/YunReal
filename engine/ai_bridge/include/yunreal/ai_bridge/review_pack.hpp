#pragma once

#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <string>
#include <vector>

namespace yr::ai_bridge {

// Aggregate structs reflected by Glaze for the render.capture_review_pack report.

/// Camera pose in the engine Transform convention (YXZ Euler degrees, camera looks along -Z).
struct ReviewCameraPose {
    std::string name;
    std::array<f32, 3> position{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> rotation_euler_deg{0.0f, 0.0f, 0.0f};
};

struct ExposureStats {
    f64 mean_luma = 0.0;
    f64 p05_luma = 0.0;
    f64 median_luma = 0.0;
    f64 p95_luma = 0.0;
    f64 crushed_black_ratio = 0.0;
    f64 clipped_white_ratio = 0.0;
    std::vector<std::string> warnings;
};

struct ReviewViewResult {
    std::string name;
    ReviewCameraPose pose;
    std::vector<std::string> files;
    std::string analyzed_path;
    ExposureStats exposure;
    /// Non-empty when this view failed; the pack stops at the first failed view.
    std::string error;
};

struct ReviewPackReport {
    std::string output_dir;
    std::string report_path;
    /// True when each pose was pushed to the live camera through `patch_live_scene`.
    bool camera_applied = false;
    /// True when the camera's original Transform was patched back after capturing.
    bool camera_restored = false;
    /// Scene entity id of the camera that was posed (empty when camera_applied is false).
    std::string camera_entity;
    bool passed = true;
    std::vector<ReviewViewResult> views;
    /// The look the pack was rendered with (empty = the scene as authored).
    std::string look_preset;
    /// True when the live scene again equals its state before the look was applied.
    bool look_restored = true;
};

/// Default view set used when `views` is empty.
inline constexpr std::array<const char*, 6> kDefaultReviewViews{
    "hero", "orbit_front", "orbit_right", "orbit_back", "orbit_left", "top_down"};

/// Places each named view on the bounding sphere of [bounds_min, bounds_max], aimed at its centre.
/// Unknown view names are rejected with InvalidArgument.
[[nodiscard]] Result<std::vector<ReviewCameraPose>> compute_review_camera_poses(
    const std::array<f32, 3>& bounds_min,
    const std::array<f32, 3>& bounds_max,
    const std::vector<std::string>& views = {});

/// Rec.709 luma statistics and exposure warnings of a display-referred RGBA8 image.
[[nodiscard]] Result<ExposureStats> analyze_rgba8_exposure(const asset::ImageRgba8& image);

/// Registers `render.capture_review_pack` (uses the existing capture_aov / patch_live_scene hooks).
/// `world` must be the world `patch_live_scene` edits: the camera's original Transform is read
/// from it so the live camera can be restored after (or on failure during) the capture.
void register_review_pack_tool(IMcpToolRegistry& registry, ecs::World& world, McpEngineHooks hooks);

} // namespace yr::ai_bridge

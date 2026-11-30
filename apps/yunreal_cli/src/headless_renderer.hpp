#pragma once

#include "yunreal/ai_bridge/frame_report.hpp"
#include "yunreal/core/result.hpp"

#include <string>
#include <vector>

namespace yr::cli {

/// Renders a canonical `.yun.scene.json` file headlessly on the GPU and writes
/// one PNG per requested AOV (`lit`, `albedo`, `normal`, `roughness_metallic`,
/// `depth`, `wireframe`) plus `frame_report.json` into `req.output_dir`.
[[nodiscard]] yr::Result<std::vector<std::string>> render_scene_headless_aovs(
    const yr::ai_bridge::AovCaptureRequest& req,
    yr::ai_bridge::FrameReport* out_report = nullptr);

} // namespace yr::cli

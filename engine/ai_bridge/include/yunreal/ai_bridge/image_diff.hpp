#pragma once

#include "yunreal/ai_bridge/frame_report.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/core/result.hpp"

#include <string>

namespace yr::ai_bridge {

/// Computes SSIM, PSNR, and mean absolute error metrics between two RGBA8 images.
[[nodiscard]] Result<ImageDiffResult> compare_images_rgba8(const asset::ImageRgba8& candidate,
                                                           const asset::ImageRgba8& golden,
                                                           f64 ssim_threshold = 0.99);

/// Loads two PNG files and compares them against the given SSIM threshold.
[[nodiscard]] Result<ImageDiffResult> compare_png_files(const std::string& candidate_path,
                                                        const std::string& golden_path,
                                                        f64 ssim_threshold = 0.99);

} // namespace yr::ai_bridge

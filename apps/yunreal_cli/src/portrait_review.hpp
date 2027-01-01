#pragma once

#include <span>
#include <string_view>

namespace yr::cli {

/// `yunreal_cli portrait-review --views <views.json> --out <dir> [...]` (experiment E1): renders every view
/// headless to PNG and writes report.json with frame times, pass times, VRAM and validation errors.
/// Exit 0 ok, 1 error, 2 rendered with validation errors.
int handle_portrait_review(std::span<std::string_view> args);

} // namespace yr::cli

#pragma once

#include <span>
#include <string_view>

namespace yr::cli {

/// Phase H-a: `yunreal_cli polyhaven <search|fetch> ...` and `yunreal_cli polyhaven --clean-cache`
[[nodiscard]] int handle_polyhaven(std::span<std::string_view> args);

} // namespace yr::cli

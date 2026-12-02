#pragma once

#include <span>
#include <string_view>

namespace yr::cli {

/// `yunreal_cli asset import <gltf> --out <dir> ...`; returns a process exit code.
int handle_asset(std::span<std::string_view> args);

} // namespace yr::cli

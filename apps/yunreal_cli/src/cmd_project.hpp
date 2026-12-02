#pragma once

#include <span>
#include <string_view>

namespace yr::cli {

/// `yunreal_cli project new <dir> [--name <name>] [--engine-root <path>]`; returns a process exit code.
int handle_project(std::span<std::string_view> args);

} // namespace yr::cli

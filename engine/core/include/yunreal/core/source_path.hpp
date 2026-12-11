#pragma once

#include <filesystem>

namespace yr {

/// Absolute path of the source file a `__FILE__` names, for development fallbacks that find
/// shaders, schemas and samples next to the sources.
///
/// Builds through the shared compile cache (cmake/BuildCache.cmake) hand the compiler paths
/// relative to the build root, so `__FILE__` is relative there and an object file compiled in
/// one worktree is valid in every other. Such a path is resolved against this build's root; an
/// absolute `__FILE__` is returned as is. `file` is UTF-8 (/utf-8).
[[nodiscard]] std::filesystem::path source_path(const char* file);

} // namespace yr

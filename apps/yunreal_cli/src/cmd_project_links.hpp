#pragma once

#include <filesystem>

namespace yr::cli {

/// True if `path` itself is a junction or symbolic link (not followed).
[[nodiscard]] bool is_link(const std::filesystem::path& path);

/// Creates the directory junction `link` -> `target` (no administrator rights needed).
/// `link` must not exist; `target` must be an absolute directory path.
[[nodiscard]] bool create_junction(const std::filesystem::path& link, const std::filesystem::path& target);

/// Removes the junction or symbolic link `link` only, never anything in its target.
/// Returns false if `link` is not a link or cannot be removed.
[[nodiscard]] bool remove_link(const std::filesystem::path& link);

} // namespace yr::cli

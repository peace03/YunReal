#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace yr {

/// Resolves `candidate` and rejects it unless it stays inside one of `allowed_roots`.
/// Empty `allowed_roots` means unrestricted (returns the normalized candidate). Otherwise relative
/// paths resolve against `relative_base` (default: the first root) and the returned path is
/// absolute with `..`, symlinks and junctions resolved; callers must use that returned path.
[[nodiscard]] Result<std::filesystem::path> validate_path_within_roots(
    const std::filesystem::path& candidate,
    std::span<const std::filesystem::path> allowed_roots,
    const std::filesystem::path& relative_base = {});

/// Virtual filesystem with explicit project root and alias mounts (Phase 1).
class Vfs {
public:
    Vfs() = default;
    explicit Vfs(std::filesystem::path project_root);

    void set_project_root(std::filesystem::path root);
    [[nodiscard]] const std::filesystem::path& project_root() const noexcept;

    /// Mounts a logical alias prefix (e.g., "assets://" -> project_root/assets).
    void mount(std::string alias, std::filesystem::path target_dir);

    /// Resolves an alias or relative path to an absolute filesystem path.
    [[nodiscard]] Result<std::filesystem::path> resolve(std::string_view virtual_path) const;

    [[nodiscard]] bool exists(std::string_view virtual_path) const;
    [[nodiscard]] Result<std::string> read_text(std::string_view virtual_path) const;
    [[nodiscard]] Result<void> write_text(std::string_view virtual_path,
                                          std::string_view content) const;
    [[nodiscard]] Result<std::vector<u8>> read_binary(std::string_view virtual_path) const;
    [[nodiscard]] Result<void> write_binary(std::string_view virtual_path,
                                            const std::vector<u8>& bytes) const;

private:
    std::filesystem::path project_root_;
    std::unordered_map<std::string, std::filesystem::path> mounts_;
};

} // namespace yr

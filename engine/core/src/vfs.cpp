#include "yunreal/core/vfs.hpp"

#include <atomic>
#include <cctype>
#include <chrono>
#include <exception>
#include <fstream>
#include <system_error>

namespace yr {

namespace {

std::filesystem::path path_from_utf8(std::string_view utf8) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

std::string path_to_utf8(const std::filesystem::path& path) {
    const std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

bool is_within_root(const std::filesystem::path& candidate, const std::filesystem::path& base) {
    auto check_rel = [](const std::filesystem::path& c, const std::filesystem::path& b) {
        const std::filesystem::path rel = c.lexically_relative(b);
        if (rel.empty()) {
            return false;
        }
        return *rel.begin() != "..";
    };
    if (!check_rel(candidate, base)) {
        return false;
    }
    std::error_code ec_base;
    std::error_code ec_cand;
    const auto canon_base = std::filesystem::weakly_canonical(base, ec_base);
    const auto canon_cand = std::filesystem::weakly_canonical(candidate, ec_cand);
    if (!ec_base && !ec_cand && !check_rel(canon_cand, canon_base)) {
        return false;
    }
    return true;
}

std::string normalize_alias(std::string_view alias) {
    if (alias.ends_with("://")) {
        alias.remove_suffix(3);
    } else if (alias.ends_with(":/")) {
        alias.remove_suffix(2);
    } else if (alias.ends_with(':')) {
        alias.remove_suffix(1);
    }
    return std::string(alias);
}

bool is_windows_drive_path(std::string_view path) {
    if (path.size() >= 2 && std::isalpha(static_cast<unsigned char>(path[0])) && path[1] == ':') {
        if (path.size() == 2 || path[2] == '/' || path[2] == '\\') {
            return true;
        }
    }
    return false;
}

// Absolute, normalized, with the nearest existing ancestor canonicalized (follows links/junctions).
// Returns an empty path when the location cannot be verified, so callers fail closed.
std::filesystem::path resolve_for_containment(const std::filesystem::path& path) {
    std::error_code ec;
    const auto normal = std::filesystem::absolute(path, ec).lexically_normal();
    if (ec) {
        return {};
    }
    auto existing = normal;
    std::filesystem::path tail;
    // symlink_status (not exists) so that a dangling link counts as present and fails canonical().
    while (std::filesystem::symlink_status(existing, ec).type() ==
               std::filesystem::file_type::not_found &&
           existing.has_relative_path()) {
        tail = tail.empty() ? existing.filename() : existing.filename() / tail;
        existing = existing.parent_path();
    }
    const auto canon = std::filesystem::canonical(existing, ec);
    if (ec) {
        return {};
    }
    return (tail.empty() ? canon : canon / tail).lexically_normal();
}

} // namespace

Result<std::filesystem::path> validate_path_within_roots(
    const std::filesystem::path& candidate,
    std::span<const std::filesystem::path> allowed_roots,
    const std::filesystem::path& relative_base) {
    if (candidate.empty()) {
        return make_error(ErrorCode::InvalidArgument, "Path cannot be empty.");
    }
    if (allowed_roots.empty()) {
        return candidate.lexically_normal();
    }

    // operator/ keeps drive-relative and rooted-without-drive semantics; containment rejects them.
    const auto& base = relative_base.empty() ? allowed_roots.front() : relative_base;
    const auto resolved =
        resolve_for_containment(candidate.is_absolute() ? candidate : base / candidate);
    if (!resolved.empty()) {
        for (const auto& root : allowed_roots) {
            if (root.empty()) {
                continue;
            }
            const auto canon_root = resolve_for_containment(root);
            if (!canon_root.empty() && is_within_root(resolved, canon_root)) {
                return resolved;
            }
        }
    }
    return make_error(ErrorCode::InvalidArgument,
                      "Path is outside the allowed roots: " + path_to_utf8(candidate));
}

Result<void> write_file_atomic(const std::filesystem::path& target,
                               const std::function<void(std::ostream&)>& write) {
    // Removes the temp file on every exit before the rename succeeded. Declared before the
    // stream, so the stream is closed first (Windows cannot delete an open file).
    struct TempFile {
        std::filesystem::path path;
        bool owned = false;
        ~TempFile() {
            if (owned) {
                std::error_code ec;
                std::filesystem::remove(path, ec);
            }
        }
    };
    const auto failed = [&](const char* stage, const std::string& detail = {}) {
        return make_error(ErrorCode::IoError,
                          std::string("Failed to ") + stage + " file: " + path_to_utf8(target), detail);
    };
    try {
        // Unique name + noreplace: never writes into a file (or link) that is already there.
        static std::atomic<u64> counter{0};
        TempFile temp{target};
        temp.path += "." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
                     "-" + std::to_string(counter.fetch_add(1)) + ".tmp";

        std::ofstream file(temp.path, std::ios::out | std::ios::binary | std::ios::noreplace);
        if (!file.is_open()) {
            return failed("open");
        }
        temp.owned = true;
        write(file);
        file.flush();
        if (!file) {
            return failed("write");
        }
        file.close();
        if (!file) {
            return failed("close");
        }
        std::error_code ec;
        std::filesystem::rename(temp.path, target, ec);
        if (ec) {
            return failed("replace", ec.message());
        }
        temp.owned = false;
        return {};
    } catch (const std::exception& e) {
        return failed("write", e.what());
    }
}

Vfs::Vfs(std::filesystem::path project_root)
    : project_root_(std::move(project_root)) {
}

void Vfs::set_project_root(std::filesystem::path root) {
    project_root_ = std::move(root);
}

const std::filesystem::path& Vfs::project_root() const noexcept {
    return project_root_;
}

void Vfs::mount(std::string alias, std::filesystem::path target_dir) {
    std::string key = normalize_alias(alias);
    std::filesystem::path resolved_target = std::move(target_dir);
    if (resolved_target.is_relative() && !project_root_.empty()) {
        resolved_target = project_root_ / resolved_target;
    }
    mounts_[std::move(key)] = resolved_target.lexically_normal();
}

Result<std::filesystem::path> Vfs::resolve(std::string_view virtual_path) const {
    if (virtual_path.empty()) {
        return make_error(ErrorCode::InvalidArgument, "Virtual path cannot be empty.");
    }

    if (!is_windows_drive_path(virtual_path)) {
        auto pos_colon_slash = virtual_path.find("://");
        size_t prefix_len = 3;
        if (pos_colon_slash == std::string_view::npos) {
            pos_colon_slash = virtual_path.find(":/");
            prefix_len = 2;
        }

        if (pos_colon_slash != std::string_view::npos) {
            std::string alias_key = normalize_alias(virtual_path.substr(0, pos_colon_slash));
            auto it = mounts_.find(alias_key);
            if (it == mounts_.end()) {
                return make_error(ErrorCode::NotFound,
                                  "Unknown mount alias: " + alias_key);
            }
            std::string_view rel_sub = virtual_path.substr(pos_colon_slash + prefix_len);
            while (!rel_sub.empty() && (rel_sub.front() == '/' || rel_sub.front() == '\\')) {
                rel_sub.remove_prefix(1);
            }
            const std::filesystem::path rel_path = path_from_utf8(rel_sub);
            if (rel_path.is_absolute() || rel_path.has_root_name() || rel_path.has_root_directory()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "Virtual path cannot contain a root or drive prefix: " +
                                      std::string(virtual_path));
            }
            const std::filesystem::path base = it->second.lexically_normal();
            const std::filesystem::path candidate = (base / rel_path).lexically_normal();
            if (!is_within_root(candidate, base)) {
                return make_error(ErrorCode::InvalidArgument,
                                  "Virtual path escapes mount directory: " + std::string(virtual_path));
            }
            return candidate;
        }
    }

    const std::filesystem::path fs_path = path_from_utf8(virtual_path);
    if (fs_path.is_absolute()) {
        return fs_path.lexically_normal();
    }

    if (!project_root_.empty()) {
        const std::filesystem::path base = project_root_.lexically_normal();
        const std::filesystem::path candidate = (base / fs_path).lexically_normal();
        if (!is_within_root(candidate, base)) {
            return make_error(ErrorCode::InvalidArgument,
                              "Relative path escapes project root: " + std::string(virtual_path));
        }
        return candidate;
    }

    return fs_path.lexically_normal();
}

bool Vfs::exists(std::string_view virtual_path) const {
    auto resolved = resolve(virtual_path);
    if (!resolved) {
        return false;
    }
    std::error_code ec;
    return std::filesystem::exists(*resolved, ec);
}

Result<std::string> Vfs::read_text(std::string_view virtual_path) const {
    auto resolved = resolve(virtual_path);
    if (!resolved) {
        return std::unexpected(resolved.error());
    }

    std::ifstream file(*resolved, std::ios::in | std::ios::binary);
    if (!file.is_open()) {
        return make_error(ErrorCode::IoError,
                          "Failed to open file for reading: " + resolved->string());
    }

    std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return content;
}

Result<void> Vfs::write_text(std::string_view virtual_path, std::string_view content) const {
    auto resolved = resolve(virtual_path);
    if (!resolved) {
        return std::unexpected(resolved.error());
    }

    if (resolved->has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(resolved->parent_path(), ec);
        if (ec) {
            return make_error(ErrorCode::IoError,
                              "Failed to create directories for: " + resolved->string(),
                              ec.message());
        }
    }

    std::ofstream file(*resolved, std::ios::out | std::ios::trunc | std::ios::binary);
    if (!file.is_open()) {
        return make_error(ErrorCode::IoError,
                          "Failed to open file for writing: " + resolved->string());
    }

    file.write(content.data(), static_cast<std::streamsize>(content.size()));
    if (!file) {
        return make_error(ErrorCode::IoError,
                          "Failed to write text to file: " + resolved->string());
    }

    return {};
}

Result<std::vector<u8>> Vfs::read_binary(std::string_view virtual_path) const {
    auto resolved = resolve(virtual_path);
    if (!resolved) {
        return std::unexpected(resolved.error());
    }

    std::ifstream file(*resolved, std::ios::in | std::ios::binary);
    if (!file.is_open()) {
        return make_error(ErrorCode::IoError,
                          "Failed to open file for reading: " + resolved->string());
    }

    file.seekg(0, std::ios::end);
    const auto size = file.tellg();
    if (!file || size < 0) {
        return make_error(ErrorCode::IoError,
                          "Failed to determine readable file size for: " + path_to_utf8(*resolved));
    }
    std::error_code type_ec;
    if (std::filesystem::is_directory(*resolved, type_ec) ||
        (!std::filesystem::is_regular_file(*resolved, type_ec) && !type_ec)) {
        return make_error(ErrorCode::IoError,
                          "Path is not a regular file: " + path_to_utf8(*resolved));
    }
    file.seekg(0, std::ios::beg);

    std::vector<u8> bytes(static_cast<size_t>(size));
    if (size > 0) {
        file.read(reinterpret_cast<char*>(bytes.data()), size);
        if (!file) {
            return make_error(ErrorCode::IoError,
                              "Failed to read binary data from: " + resolved->string());
        }
    }

    return bytes;
}

Result<void> Vfs::write_binary(std::string_view virtual_path, const std::vector<u8>& bytes) const {
    auto resolved = resolve(virtual_path);
    if (!resolved) {
        return std::unexpected(resolved.error());
    }

    if (resolved->has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(resolved->parent_path(), ec);
        if (ec) {
            return make_error(ErrorCode::IoError,
                              "Failed to create directories for: " + path_to_utf8(*resolved),
                              ec.message());
        }
    }

    std::ofstream file(*resolved, std::ios::out | std::ios::trunc | std::ios::binary);
    if (!file.is_open()) {
        return make_error(ErrorCode::IoError,
                          "Failed to open file for writing: " + path_to_utf8(*resolved));
    }

    if (!bytes.empty()) {
        file.write(reinterpret_cast<const char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
        if (!file) {
            return make_error(ErrorCode::IoError,
                              "Failed to write binary data to: " + path_to_utf8(*resolved));
        }
    }

    return {};
}

} // namespace yr

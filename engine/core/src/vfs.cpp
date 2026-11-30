#include "yunreal/core/vfs.hpp"

#include <cctype>
#include <fstream>

namespace yr {

namespace {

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

} // namespace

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
            return (it->second / std::filesystem::path(rel_sub)).lexically_normal();
        }
    }

    std::filesystem::path fs_path(virtual_path);
    if (fs_path.is_absolute()) {
        return fs_path.lexically_normal();
    }

    if (!project_root_.empty()) {
        return (project_root_ / fs_path).lexically_normal();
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
    auto size = file.tellg();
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
                              "Failed to create directories for: " + resolved->string(),
                              ec.message());
        }
    }

    std::ofstream file(*resolved, std::ios::out | std::ios::trunc | std::ios::binary);
    if (!file.is_open()) {
        return make_error(ErrorCode::IoError,
                          "Failed to open file for writing: " + resolved->string());
    }

    if (!bytes.empty()) {
        file.write(reinterpret_cast<const char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
        if (!file) {
            return make_error(ErrorCode::IoError,
                              "Failed to write binary data to: " + resolved->string());
        }
    }

    return {};
}

} // namespace yr

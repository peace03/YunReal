#pragma once

// Output folder of the generated-asset bridge: confined names, atomic writes, cleanup on failure.

#include "generated_asset_internal.hpp"

#include "yunreal/core/vfs.hpp"

#include <array>
#include <ostream>
#include <span>

namespace yr::asset::generated_detail {

/// Removes the files this conversion created unless it finished.
struct CreatedFiles {
    std::vector<std::filesystem::path> paths;
    bool keep = false;
    ~CreatedFiles() {
        if (!keep) {
            for (const auto& p : paths) {
                std::error_code ec;
                std::filesystem::remove(p, ec);
            }
        }
    }
};

class OutputFolder {
public:
    OutputFolder(std::filesystem::path dir, bool overwrite) : dir_(std::move(dir)), overwrite_(overwrite) {}

    /// The path of `file_name` inside the folder; a link there (or an existing file without
    /// overwrite) is an error.
    [[nodiscard]] Result<std::filesystem::path> target(const std::string& file_name) const {
        const std::array<std::filesystem::path, 1> roots{dir_};
        const std::filesystem::path relative = from_utf8(file_name);
        auto resolved = validate_path_within_roots(relative, roots);
        if (!resolved) {
            return resolved;
        }
        std::error_code ec;
        if (std::filesystem::is_symlink(std::filesystem::symlink_status(dir_ / relative, ec))) {
            return make_error(ErrorCode::InvalidArgument, "Output file is a link: " + file_name);
        }
        if (!overwrite_ && std::filesystem::exists(*resolved, ec)) {
            return make_error(ErrorCode::AlreadyExists,
                              "Output exists (pass overwrite to replace it): " + file_name);
        }
        return resolved;
    }

    [[nodiscard]] Result<void> write(const std::string& file_name, std::span<const u8> bytes) {
        auto path = target(file_name);
        if (!path) {
            return std::unexpected(path.error());
        }
        std::error_code ec;
        const bool existed = std::filesystem::exists(*path, ec);
        auto written = write_file_atomic(*path, [&](std::ostream& out) {
            out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        });
        // ponytail: with overwrite, a later failure leaves replaced files in their new version.
        if (written && !existed) {
            created.paths.push_back(*path);
        }
        return written;
    }

    [[nodiscard]] Result<void> write(const std::string& file_name, std::string_view text) {
        return write(file_name, std::span(reinterpret_cast<const u8*>(text.data()), text.size()));
    }

    CreatedFiles created;

private:
    std::filesystem::path dir_;
    bool overwrite_ = false;
};

} // namespace yr::asset::generated_detail

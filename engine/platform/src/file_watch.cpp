#include "yunreal/platform/file_watch.hpp"

#include <chrono>
#include <filesystem>
#include <system_error>

namespace yr::platform {

namespace {

[[nodiscard]] std::filesystem::path path_from_utf8(const std::string& utf8) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

[[nodiscard]] i64 query_file_mtime_ns(const std::string& path) noexcept {
    try {
        const std::filesystem::path fs_path = path_from_utf8(path);
        std::error_code ec;
        if (!std::filesystem::is_regular_file(fs_path, ec) || ec) {
            return 0;
        }
        const auto ftime = std::filesystem::last_write_time(fs_path, ec);
        if (ec) {
            return 0;
        }
        const auto duration = ftime.time_since_epoch();
        const i64 ns = std::chrono::duration_cast<std::chrono::nanoseconds>(duration).count();
        return ns == 0 ? 1 : ns;
    } catch (...) {
        return 0;
    }
}

} // namespace

void FileWatcher::watch(const std::string& path) {
    tracked_mtimes_ns_[path] = query_file_mtime_ns(path);
}

void FileWatcher::unwatch(const std::string& path) {
    tracked_mtimes_ns_.erase(path);
}

std::vector<std::string> FileWatcher::poll_changes() {
    std::vector<std::string> changed;
    for (auto& [path, last_time] : tracked_mtimes_ns_) {
        const i64 current_time = query_file_mtime_ns(path);
        if (current_time == 0) {
            // Reset to missing so subsequent creation (even with an identical timestamp) triggers.
            if (last_time != 0) {
                last_time = 0;
            }
            continue;
        }
        if (current_time != last_time) {
            last_time = current_time;
            changed.push_back(path);
        }
    }
    return changed;
}

} // namespace yr::platform
